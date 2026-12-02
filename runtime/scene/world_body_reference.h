/* Included after batch and continuous transport helpers. The renderer consumes
 * the original raster descriptor with an asset ID in place of source bytes. */
#include "../../protocols/include/mnm/live_scene_world_v1.h"

static u32 world_body_queue;
static int (*world_body_frame)(u32,u32,u32,u32,u32,u32*,u32*);
static void (*world_scene_creature)(u32,u32,u32,u32,u32,u32,u32,u32,u32,u32);
static u32 world_body_palette_crcs[MNM_WB_MAX_PALETTES];

static void world_body_references_begin(u32 queue) {
    if (!world_body_assets || queue_probe_mode || pal_file || caller_state_file) return;
    if (!world_body_frame) {
        HANDLE observer=GetModuleHandleA("MnmTerrainHandoff.dll");
        if (!observer) return;
        world_body_frame=(int(*)(u32,u32,u32,u32,u32,u32*,u32*))
            GetProcAddress(observer,"MnmOrdinaryBodyAssetFrame");
        char flag[2];
        if (GetEnvironmentVariableA(MNM_LSW_CREATURE_BATCH,flag,sizeof flag))
            world_scene_creature=(void(*)(u32,u32,u32,u32,u32,u32,u32,u32,u32,u32))
                GetProcAddress(observer,"MnmSceneCreatureDrawV1");
    }
    world_body_queue=queue;
}

static const u8* world_body_palette(u32 sprite,i32 shade,u32 ordinal,u32 frame_base,u32 frame_end) {
    if (ordinal>18) return 0;
    u32 node=get((void*)(sprite+28));
    for (u32 i=0;i<=ordinal;++i) {
        if ((!node || node<frame_base || node>frame_end || 12>frame_end-node) &&
            !mnm_readable_window(node,12,&frame_base,&frame_end)) return 0;
        if (i<ordinal) node=get((void*)node);
    }
    const u32 shift=get((void*)(node+4)), neutral=get((void*)(node+8));
    if (shift>7 || neutral>127) return 0;
    shade>>=shift;
    if (shade<0 && shift) ++shade;
    const i32 table=(i32)neutral+shade;
    if (table<0 || table>254) return 0;
    const u32 offset=12+(u32)table*MNM_WB_PALETTE_BYTES;
    if (offset>~0u-node ||
        !mnm_readable_in_window(node+offset,MNM_WB_PALETTE_BYTES,frame_base,frame_end)) return 0;
    return (const u8*)(node+offset);
}

static int world_body_palette_slot(const u8* palette,u32 crc) {
    u32* count_word=(u32*)(world_body_assets+MNM_WB_PALETTE_COUNT);
    const u32 count=__atomic_load_n(count_word,__ATOMIC_RELAXED);
    u8* entries=world_body_assets+MNM_WB_PALETTES;
    if (count>MNM_WB_MAX_PALETTES) return -1;
    for (u32 i=0;i<count;++i)
        if (world_body_palette_crcs[i]==crc &&
            continuous_equal(entries+i*MNM_WB_PALETTE_BYTES,palette,MNM_WB_PALETTE_BYTES)) return i;
    if (count==MNM_WB_MAX_PALETTES) return -1;
    copy(entries+count*MNM_WB_PALETTE_BYTES,palette,MNM_WB_PALETTE_BYTES);
    world_body_palette_crcs[count]=crc;
    __atomic_store_n(count_word,count+1,__ATOMIC_RELEASE);
    return count;
}

/* The pinned loader at 0x49cabe binds sprites\EFFECTS<n>.spr into
 * global[0x6de4dc], indexed by n with stride 36. Resolve the actual frame
 * pointer in the installed object's directory before trusting catalog bytes. */
static int world_effect_asset_frame(u32 sprite,u32 caller,u32 blend,u32 backend,u32* slot,u32* frame) {
    const u32 sheets=get((void*)0x6de4dc);
    if (sheets<4 || sheets>~0u-4u*36 || !readable(sheets-4,4u+4u*36)) return 0;
    const u32 loaded=get((void*)(sheets-4));
    for (u32 sheet=1;sheet<=MNM_WB_EFFECT_SHEETS && sheet<loaded;++sheet) {
        const u32 family=MNM_WB_EFFECT_FIRST+sheet-1;
        if (!mnm_world_effect_asset_route(family,caller,blend,backend)) continue;
        const u32 count=get(world_body_assets+MNM_WB_FAMILIES+family*MNM_WB_FAMILY_BYTES+4);
        if (!count || count>MNM_WB_MAX_FRAMES) continue;
        const u32 object=sheets+sheet*36;
        const u32 data=get((void*)(object+12)), table=get((void*)(object+8));
        const u32 header=get((void*)object);
        if (sprite<data || !readable(header,24) || get((void*)header)!=0x00525053 ||
            get((void*)(header+8))!=4 || get((void*)(header+12))!=count) continue;
        const u32 bytes=get((void*)(header+4));
        if (bytes<24 || header>~0u-bytes || data<header || data>header+bytes ||
            sprite>=header+bytes || table<header || table>data || data-table!=count*4 ||
            !readable(table,count*4)) continue;
        // Stock tables are ascending. Even if changed, a hit must be an exact pointer match.
        const u32 offset=sprite-data;
        u32 first=0, last=count;
        while (first<last) {
            const u32 mid=first+(last-first)/2;
            const u32 current=get((void*)(table+mid*4));
            if (current==offset) {
                *slot=family;
                *frame=mid;
                return 1;
            }
            if (current<offset) first=mid+1;
            else last=mid;
        }
    }
    return 0;
}

static int world_body_reference_emit(const struct Frame* f,u32* regs,u32 thread,u8* fx) {
    const int opaque=f->tag==13 || f->tag==14;
    const u32 blend=f->tag==20?2:f->tag==18?1:f->tag==19?4:0;
    const u32 backend=f->tag==20?6:f->tag==18?4:f->tag==19?5:opaque?1:0;
    const int quarter=f->tag==20 && f->caller==MNM_WB_QUARTER_CALL;
    const int half=f->tag==18 && f->caller==MNM_WB_HALF_CALL;
    const int three_quarter=f->tag==19 && f->caller==MNM_WB_THREE_QUARTER_CALL;
    const int excalibur=opaque && f->caller==MNM_WB_EXCALIBUR_CALL;
    const int effect_wrapper=mnm_world_effect_asset_route(MNM_WB_EFFECT_FIRST,f->caller,blend,backend);
    if ((!quarter && !half && !three_quarter && !excalibur && !effect_wrapper) || !world_body_assets ||
        !thread || thread!=batch_owner ||
        !batch_guard_open || batch_count>=MNM_WORLD_BATCH_MAX || !world_body_queue) return 0;
    struct Surface* s=bound();
    if (!batch_identity(s)) return 0;
    u32 family=0, frame=0;
    /* The indexed primary call receives frame, x, y, shade and palette on the
     * stack. The blended entries use ECX/EDX and three arguments. */
    const u32 sprite=opaque?f->args[0]:f->ecx;
    const u32 x=opaque?f->args[1]:f->edx;
    const u32 y=f->args[opaque?2:0];
    const u32 shade=f->args[opaque?3:1];
    const u32 palette_ordinal=f->args[opaque?4:2];
    const u32 kind=excalibur?MNM_WB_EXCALIBUR_KIND:quarter?3:half?4:5;
    const int body=!effect_wrapper && world_body_frame &&
        world_body_frame(thread,world_body_queue,regs[1],sprite,kind,&family,&frame);
    if (body) {
        if (excalibur ? family!=MNM_WB_EXCALIBUR_SLOT : family>=MNM_WB_EFFECT_FIRST) return 0;
    } else if ((!effect_wrapper && !half) ||
               !world_effect_asset_frame(sprite,f->caller,blend,backend,&family,&frame)) {
        return 0;
    }
    const u32 view=excalibur?get((void*)0x689961):0;
    if (view>=4) return 0;
    const u8* frames=world_body_assets+MNM_WB_FAMILIES+family*MNM_WB_FAMILY_BYTES;
    const u32 first=get(frames), count=get(frames+4), total=get(world_body_assets+20);
    if (first>=total || count>total-first || frame>=count) return 0;
    const u32 ordinal=first+frame;
    const u8* entry=world_body_assets+MNM_WB_FRAMES+ordinal*MNM_WB_FRAME_BYTES;
    const u32 offset=get(entry), size=get(entry+4);
    u32 begin,end;
    if (size<40 || size>MNM_WB_MAX_FRAME_BYTES || offset<MNM_WB_DATA || offset>MNM_WB_BYTES-size ||
        !mnm_readable_window(sprite,40,&begin,&end) || get((void*)sprite)!=size ||
        get((void*)(sprite+28))==0xffffffffu || !mnm_readable_in_window(sprite,size,begin,end))
        return 0;
    const u8* canonical=world_body_assets+offset;
    const u8* original=(const u8*)sprite;
    if (!continuous_equal(canonical,original,28) || !continuous_equal(canonical+32,original+32,size-32))
        return 0;
    u32 r[24]={0};
    r[2]=MNM_PRODUCER_RASTER;
    extent(r,s);
    clip(r);
    r[8]=x;
    r[9]=y;
    r[14]=blend;
    r[15]=backend;
    r[16]=shade;
    r[17]=1;
    r[19]=size;
    r[20]=MNM_WB_PALETTE_BYTES;
    r[22]=f->caller;
    MnmWorldGenericState effect_copy_state;
    const int effect_copy=effect_wrapper && opaque;
    if (effect_copy) {
        const MnmWorldGenericInput input={canonical,size,sprite,s->pixels,r[12],r[13],s->stride,
            f->tag-13,1,(i32)r[10],(i32)r[11],(i32)x,(i32)y};
        if (mnm_world_generic_prepare(&input,(const u32*)0x5f1e50,fx,&effect_copy_state) ||
            effect_copy_state.eax) return 0;
    }
    const u8* colours=world_body_palette(sprite,(i32)shade,palette_ordinal,begin,end);
    if (!colours) return 0;
    const u32 crc=mnm_cont_crc32c(colours,MNM_WB_PALETTE_BYTES);
    const int palette=world_body_palette_slot(colours,crc);
    if (palette<0) return 0;
    const u32 source=MNM_WB_REFERENCE|((u32)palette<<MNM_WB_PALETTE_SHIFT)|ordinal|
        (view<<MNM_WB_EXCALIBUR_VIEW_SHIFT);
    while (__sync_lock_test_and_set(&continuous_emit_lock,1)) {}
    const int emitted=continuous_append_raster_reference(r,source,size+MNM_WB_PALETTE_BYTES,thread);
    __sync_lock_release(&continuous_emit_lock);
    if (!emitted) return 0;
    if (!batch_accept_digest(r,s,hooks[f->tag].address,get(entry+8)^crc)) {fail(42,f->tag);ExitProcess(95);}
    if (body && !excalibur && world_scene_creature)
        world_scene_creature(thread,world_body_queue,regs[1],sprite,kind,r[1],x,y,
                             continuous_generation_low,continuous_generation_high);
    ++s->dirty;
    if (effect_copy)
        mnm_world_generic_commit(&effect_copy_state,(u32*)0x5f1e50,regs,fx);
    else regs[7]=0;
    return 1;
}
