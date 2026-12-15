/* Generation and destination are borrowed from the resident producer. The
 * terrain owner writes the record; the native source queue reads before ACK. */
#include "../../protocols/include/mnm/live_scene_world_v1.h"

static u8* live_scene_channel;
static u32 live_scene_queue, live_scene_shadow_remaining;
static int live_scene_forest_present, live_scene_pe32_draw_bypass;
static u32 live_scene_presort_serial, live_scene_presort_count;
static u8 live_scene_presort_rows[MNM_LSW_SHADOW_ROWS*MNM_LSW_SHADOW_ROW];

static void live_scene_open(char* name,u32 length,u32 capacity) {
    char setting[3];
    if (GetEnvironmentVariableA(MNM_LSW_SHADOW,setting,sizeof setting)==1 && setting[0]=='1') {
        const u32 digits=GetEnvironmentVariableA(MNM_LSW_COMPARE_FRAMES,setting,sizeof setting);
        u32 frames=0;
        if (!digits || digits>=sizeof setting) return;
        for (u32 i=0;i<digits;++i) {
            if (setting[i]<'0' || setting[i]>'9') return;
            frames=frames*10+(u32)(setting[i]-'0');
        }
        if (!frames || frames>MNM_LSW_SHADOW_FRAMES) return;
        live_scene_shadow_remaining=frames;
    }
    const int cell_creatures=GetEnvironmentVariableA(MNM_LSW_CELL_CREATURES,setting,sizeof setting)==1 &&
        (setting[0]>='1' && setting[0]<='5') && live_scene_shadow_remaining;
    const char cell_mode=cell_creatures?setting[0]:0;
    const int forest_present=!live_scene_shadow_remaining &&
        GetEnvironmentVariableA(MNM_LSW_FOREST_PRESENT,setting,sizeof setting)==1 && setting[0]=='1';
    const u32 extent=forest_present?MNM_LSW_EXTENSIBLE_BYTES:
        cell_mode=='5'?MNM_LSW_SHADOW_CLIP_WITNESS_BYTES:
        cell_mode=='4'?MNM_LSW_MIXED_SHADOW_BYTES:
        cell_mode=='3'?MNM_LSW_PARTICLE_SHADOW_BYTES:
        cell_mode=='2'?MNM_LSW_OWNER_ICON_SHADOW_BYTES:
        cell_creatures?MNM_LSW_CELL_CREATURE_SHADOW_BYTES:
        live_scene_shadow_remaining?MNM_LSW_SHADOW_BYTES:MNM_LSW_BYTES;
    if (sizeof(MNM_LSW_SUFFIX)>capacity-length) return;
    copy(name+length,MNM_LSW_SUFFIX,sizeof(MNM_LSW_SUFFIX));
    HANDLE f=CreateFileA(name,0xc0000000,3,0,3,0x80,0);
    name[length]=0;
    if (f==(HANDLE)-1) return;
    u32 high=0;
    HANDLE map=GetFileSize(f,&high)==extent && !high
        ? CreateFileMappingA(f,0,4,0,0,0) : 0;
    CloseHandle(f);
    if (!map) return;
    u8* channel=MapViewOfFile(map,2|4,0,0,extent);
    CloseHandle(map);
    if (!channel) return;
    if (!continuous_equal(channel,(const u8*)MNM_LSW_MAGIC,8) ||
        get(channel+8)!=MNM_LSW_VERSION || get(channel+MNM_LSW_BUILD_AT)!=MNM_LSW_BUILD ||
        get(channel+MNM_LSW_SESSION)!=continuous_nonce_low ||
        get(channel+MNM_LSW_SESSION+4)!=continuous_nonce_high ||
        get(channel+MNM_LSW_SERIAL)!=0) {
        UnmapViewOfFile(channel);
        return;
    }
    live_scene_forest_present=forest_present;
    if (forest_present &&
        GetEnvironmentVariableA(MNM_LSW_PE32_DRAW_BYPASS,setting,sizeof setting)==1 &&
        setting[0]=='1') {
        char compare_setting[8];
        const u32 cmp_len=GetEnvironmentVariableA(MNM_LSW_COMPARE_FRAMES,compare_setting,sizeof compare_setting);
        if (!cmp_len || (cmp_len==1 && compare_setting[0]=='0'))
            live_scene_pe32_draw_bypass=1;
    }
    live_scene_channel=channel;
}

__declspec(dllexport) u8* SceneLiveWorldTargetV1(u32 thread,u32 queue,u32* words,u32 size) {
    if (!live_scene_channel || stopped || raster_world_open || size!=16 ||
        thread!=GetCurrentThreadId() ||
        continuous_load(continuous_slot(),0)!=MNM_CONT_WRITING) return 0;
    /* The prior HUD or dialogue can still be bound before traversal.
     * V19 and later take its destination from the matching World queue entry. */
    struct Surface* target=live_scene_forest_present?0:bound();
    if (!live_scene_forest_present && !target) return 0;
    live_scene_queue=queue;
    live_scene_presort_serial=0;
    words[0]=continuous_generation_low;
    words[1]=continuous_generation_high;
    words[2]=target?target->width:0;
    words[3]=target?target->height:0;
    return live_scene_channel;
}

static int live_scene_rows(u32 queue,u32* base,u32* count) {
    if (!readable(queue,24)) return 0;
    *base=get((void*)queue);
    *count=get((void*)(queue+8));
    return *count<=MNM_LSW_SHADOW_ROWS && *count<=get((void*)(queue+12)) &&
        (!*count || readable(*base,*count*36));
}

static u8* live_scene_copy_rows(u8* out,u32 base,u32 count) {
    for (u32 i=0;i<count;++i,out+=MNM_LSW_SHADOW_ROW) {
        const u8* row=(const u8*)(base+i*36);
        const u32 kind=get(row+24);
        put(out,get(row));
        /* Kind 9 overloads X and leaves Y untouched. Neither is an anchor. */
        put(out+4,kind==9?0:get(row+8));
        put(out+8,kind==9?0:get(row+12));
        put(out+12,kind);
    }
    return out;
}

__declspec(dllexport) void SceneLiveWorldPresortV1(u32 queue) {
    const u8* packet=live_scene_channel;
    if (!packet || !live_scene_shadow_remaining || queue!=live_scene_queue ||
        get(packet+MNM_LSW_STATUS)) return;
    const u32 version=get(packet+8);
    if (version!=MNM_LSW_MIXED_VERSION && version!=MNM_LSW_SHADOW_CLIP_VERSION) return;
    const u32 serial=__atomic_load_n((const u32*)(packet+MNM_LSW_SERIAL),__ATOMIC_ACQUIRE);
    u32 base,count;
    if (!serial || serial&1 || !live_scene_rows(queue,&base,&count)) return;
    live_scene_copy_rows(live_scene_presort_rows,base,count);
    live_scene_presort_count=count;
    live_scene_presort_serial=serial;
}

static void live_scene_witness(u32 queue) {
    u8* packet=live_scene_channel;
    const u32 version=get(packet+8);
    const int shadow_clip=version==MNM_LSW_SHADOW_CLIP_VERSION;
    const int mixed=shadow_clip || version==MNM_LSW_MIXED_VERSION;
    const int particles=mixed || version==MNM_LSW_PARTICLE_VERSION;
    const int icons=particles || version==MNM_LSW_OWNER_ICON_VERSION;
    const int cell_creatures=icons || version==MNM_LSW_CELL_CREATURE_VERSION;
    const u32 limit=shadow_clip?MNM_LSW_SHADOW_CLIP_BYTES:
        mixed?MNM_LSW_MIXED_BYTES:
        particles?MNM_LSW_PARTICLE_BYTES:
        icons?MNM_LSW_OWNER_ICON_BYTES:
        cell_creatures?MNM_LSW_CELL_CREATURE_BYTES:MNM_LSW_BYTES;
    if (!live_scene_shadow_remaining || (!cell_creatures && version!=MNM_LSW_VERSION) ||
        get(packet+MNM_LSW_STATUS)) return;
    const u32 size=get(packet+MNM_LSW_BYTES_AT);
    u32 base,count;
    if (size<MNM_LSW_HEADER || size>limit || !live_scene_rows(queue,&base,&count)) return;
    /* View-zero receiver and ground fields from the pinned No-CD traversal. */
    const u32 receiver=queue-0x229;
    const u32 mouse=receiver+0x91, depth=receiver+0x1ed;
    if (!readable(mouse,8) || !readable(depth,4)) return;
    u32* serial=(u32*)(packet+MNM_LSW_SERIAL);
    const u32 prior=__atomic_load_n(serial,__ATOMIC_RELAXED);
    if (!prior || prior&1 || prior>=0xfffffffeu ||
        (mixed && (prior!=live_scene_presort_serial || count!=live_scene_presort_count))) return;
    __atomic_store_n(serial,prior+1,__ATOMIC_SEQ_CST);
    u8* witness=packet+size;
    put(witness+4*MNM_LSW_SHADOW_COUNT,count);
    put(witness+4*MNM_LSW_SHADOW_MOUSE_X,get((void*)mouse));
    put(witness+4*MNM_LSW_SHADOW_MOUSE_Y,get((void*)(mouse+4)));
    put(witness+4*MNM_LSW_SHADOW_PICK_X,get((void*)0x6c5488));
    put(witness+4*MNM_LSW_SHADOW_PICK_Y,get((void*)0x6c5484));
    put(witness+4*MNM_LSW_SHADOW_PICK_Z,get((void*)0x6cbb64));
    put(witness+4*MNM_LSW_SHADOW_PICK_DEPTH,get((void*)depth));
    u8* out=live_scene_copy_rows(witness+MNM_LSW_SHADOW_HEADER,base,count);
    if (mixed) {
        copy(out,live_scene_presort_rows,count*MNM_LSW_SHADOW_ROW);
        out+=count*MNM_LSW_SHADOW_ROW;
    }
    put(packet+8,shadow_clip?MNM_LSW_SHADOW_CLIP_WITNESS_VERSION:
        mixed?MNM_LSW_MIXED_SHADOW_VERSION:
        particles?MNM_LSW_PARTICLE_SHADOW_VERSION:
        icons?MNM_LSW_OWNER_ICON_SHADOW_VERSION:
        cell_creatures?MNM_LSW_CELL_CREATURE_SHADOW_VERSION:MNM_LSW_SHADOW_VERSION);
    put(packet+MNM_LSW_BYTES_AT,(u32)(out-packet));
    __atomic_store_n(serial,prior+2,__ATOMIC_RELEASE);
    --live_scene_shadow_remaining;
}

/* NoCD 004fd35e uses the picker result after traversal. Only publish a
 * pool slot that still agrees with this World, never a pointer or draw row. */
static int live_scene_pointer_hits(u8* packet) {
    const u32 size=get(packet+MNM_LSW_BYTES_AT);
    if (size<MNM_LSW_HEADER+8 || size>MNM_LSW_EXTENSIBLE_BYTES ||
        get(packet+size-4)!=~0u || get(packet+size-8)!=~0u) return 0;
    /* Artifact shade is set during the cell visit, before the final
     * hit-class choice. The traversal clears this candidate at 4fcf96. */
    const u32 item=get((void*)0x6dbea4);
    u32 artifact=0;
    if (item) {
        const u32 base=get((void*)0x6b1248);
        if (!base || item<base || (item-base)%0x7e) return 0;
        const u32 index=(item-base)/0x7e;
        if (index>=MNM_LSW_ARTIFACTS || index>=get((void*)0x6b124c) ||
            !readable(item,8) || get((void*)item)!=index || !get((void*)(item+4))) return 0;
        artifact=index+1;
    }
    put(packet+size-8,artifact);
    if (get((void*)0x6a5134)!=2 || get((void*)0x6903e8)==3) {
        put(packet+size-4,0);
        return 1;
    }
    const u32 pool=get((void*)0x6def58),capacity=get((void*)0x6def5c),hit=get((void*)0x656600);
    if (!pool || capacity>MNM_LSW_ACTORS || hit<pool || (hit-pool)%0xe4b) return 0;
    const u32 slot=(hit-pool)/0xe4b;
    if (slot>=capacity || !readable(hit,0x178) || get((void*)hit)!=slot || !get((void*)(hit+4)))
        return 0;
    const u32 count=get(packet+MNM_LSW_ENTITIES);
    if (count>(size-MNM_LSW_HEADER-8)/MNM_LSW_ENTITY_BYTES) return 0;
    const u8* row=packet+MNM_LSW_HEADER;
    for (u32 i=0;i<count;++i,row+=MNM_LSW_ENTITY_BYTES) {
        if (get(row+MNM_LSW_ENTITY_FAMILY) || get(row+MNM_LSW_ENTITY_SLOT)!=slot) continue;
        if (get(row+MNM_LSW_ENTITY_TYPE)!=get((void*)(hit+0xa8)) ||
            get(row+MNM_LSW_ENTITY_OWNER)!=get((void*)(hit+0x174))) return 0;
        put(packet+size-4,slot+1);
        return 1;
    }
    return 0;
}

static int live_scene_pe32_bypass_ready(u32 queue,const struct Surface* target) {
    if (!live_scene_pe32_draw_bypass || !live_scene_channel || !target ||
        !mnm_world_batch_extent(target->width,target->height,target->stride))
        return 0;
    static const u8 rng_prologue[10]={0x8b,0x01,0x56,0x8b,0x14,0x85,0x40,0xb9,0x5e,0x00};
    if (!readable(0x54e200u,sizeof rng_prologue) ||
        !continuous_equal((const u8*)0x54e200u,rng_prologue,sizeof rng_prologue))
        return 0;
    if (!readable(0x6e1f24u,4) || get((void*)0x6e1f24u) ||
        !readable(0x6e1f88u,4) || get((void*)0x6e1f88u))
        return 0;
    if (!readable(queue,24)) return 0;
    const u32 base=get((void*)queue), count=get((void*)(queue+8)), cap=get((void*)(queue+12));
    if (count>cap || count>MNM_WORLD_BATCH_MAX || (count && !readable(base,count*36)))
        return 0;
    const u8* packet=live_scene_channel;
    const u32 serial=__atomic_load_n((const u32*)(packet+MNM_LSW_SERIAL),__ATOMIC_ACQUIRE);
    if (!serial || (serial&1) ||
        get(packet+8)!=MNM_LSW_EXTENSIBLE_VERSION ||
        get(packet+MNM_LSW_STATUS)!=0 ||
        get(packet+MNM_LSW_BYTES_AT)<MNM_LSW_HEADER ||
        get(packet+MNM_LSW_WORLD)!=continuous_generation_low ||
        get(packet+MNM_LSW_WORLD+4)!=continuous_generation_high ||
        get(packet+MNM_LSW_SURFACE)!=target->width ||
        get(packet+MNM_LSW_SURFACE+4)!=target->height)
        return 0;
    return 1;
}

/* SM12 exact kind-8 particle-RNG parity scan: the only non-rendering state
 * write inside 0x5002a0 across all 17 particle/trail vtables is 0x6574c8 via
 * 0x54e200 for three vtables when owner actor is sighted by localPlayer
 * (0x644520 < 8) and bank header frameCount != 0:
 * - 0x5c74e4 (Flies,   0x5492b0): owner at obj+0x1c, bank 0x6f2150, 1 draw
 * - 0x5c74fc (Cure,    0x549730): owner at obj+0x10, bank 0x6f2268, 1 draw
 *   plus 2nd draw when ((r & 0x7fffffff) % 100) > 50
 * - 0x5c7514 (Subvert, 0x549ba0): owner at obj+0x10, bank 0x6f21e8, 1 draw
 *   plus 2nd draw when ((r & 0x7fffffff) % 100) > 50 */
static void live_scene_pe32_kind8_rng(u32 queue) {
    if (!readable(0x644520u,4)) return;
    const u32 local_player=get((void*)0x644520u);
    if (local_player>=8u) return;
    const u32 base=get((void*)queue), count=get((void*)(queue+8));
    typedef u32 (__attribute__((thiscall)) *RngNext)(u32);
    const RngNext rng_next=(RngNext)0x54e200u;
    for (u32 i=0;i<count;++i) {
        const u8* row=(const u8*)(base+i*36u);
        if (get(row+24)!=8u) continue;
        const u32 obj=get(row+4);
        if (!readable(obj,0x20u)) continue;
        const u32 vtbl=get((void*)obj);
        u32 bank_global=0, owner_off=0;
        int gated_two_draw=0;
        if (vtbl==0x5c74e4u) { bank_global=0x6f2150u; owner_off=0x1cu; }
        else if (vtbl==0x5c74fcu) { bank_global=0x6f2268u; owner_off=0x10u; gated_two_draw=1; }
        else if (vtbl==0x5c7514u) { bank_global=0x6f21e8u; owner_off=0x10u; gated_two_draw=1; }
        else continue;
        if (!readable(bank_global,4)) continue;
        const u32 bank_hdr=get((void*)bank_global);
        if (!bank_hdr || !readable(bank_hdr,16) || !get((void*)(bank_hdr+12))) continue;
        const u32 owner=get((void*)(obj+owner_off));
        if (!owner || !readable(owner+0x24u+local_player*4u,4) ||
            !get((void*)(owner+0x24u+local_player*4u))) continue;
        const u32 r=rng_next(0x6574c8u);
        if (gated_two_draw && ((r & 0x7fffffffu) % 100u) > 50u)
            rng_next(0x6574c8u);
    }
}

/* Non-consuming peek to confirm SM14 zero-queue producer bypass before skipping Lock. */
static int live_scene_pe32_producer_bypass_peek(u32 queue) {
    typedef u32 (__attribute__((stdcall)) *ProducerBypassFn)(u32);
    static ProducerBypassFn fn;
    static int checked;
    if (!checked) {
        checked = 1;
        HANDLE mod = GetModuleHandleA("MnmTerrainHandoff.dll");
        if (mod) fn = (ProducerBypassFn)GetProcAddress(mod, "TerrainHandoffProducerBypassPeekV1");
    }
    return fn && fn(queue) ? 1 : 0;
}

/* Query MnmTerrainHandoff.dll to confirm SM14 zero-queue PE32 producer/sort/
 * sweep bypass ran for this World (returns 1 only when queue.count == 0). */
static int live_scene_pe32_producer_bypassed(u32 queue) {
    typedef u32 (__attribute__((stdcall)) *ProducerBypassFn)(u32);
    static ProducerBypassFn fn;
    static int checked;
    if (!checked) {
        checked = 1;
        HANDLE mod = GetModuleHandleA("MnmTerrainHandoff.dll");
        if (mod) fn = (ProducerBypassFn)GetProcAddress(mod, "TerrainHandoffProducerBypassV1");
    }
    return fn && fn(queue) ? 1 : 0;
}

static void live_scene_enter_target(u32 queue,struct Surface* target) {
    if (!live_scene_queue) return;
    if (queue!=live_scene_queue || live_scene_forest_present) {
        u8* packet=live_scene_channel;
        u32* serial=(u32*)(packet+MNM_LSW_SERIAL);
        const u32 prior=__atomic_load_n(serial,__ATOMIC_RELAXED);
        if (!(prior&1) && prior<0xfffffffeu) {
            __atomic_store_n(serial,prior+1,__ATOMIC_SEQ_CST);
            struct Surface* resolved=queue==live_scene_queue?target:0;
            if (!resolved || get(packet+8)!=MNM_LSW_EXTENSIBLE_VERSION ||
                get(packet+MNM_LSW_WORLD)!=continuous_generation_low ||
                get(packet+MNM_LSW_WORLD+4)!=continuous_generation_high ||
                (!get(packet+MNM_LSW_STATUS) && !live_scene_pointer_hits(packet))) {
                put(packet+MNM_LSW_BYTES_AT,0);
                put(packet+MNM_LSW_STATUS,MNM_LSW_QUEUE_MISMATCH);
            } else {
                put(packet+MNM_LSW_SURFACE,resolved->width);
                put(packet+MNM_LSW_SURFACE+4,resolved->height);
            }
            __atomic_store_n(serial,prior+2,__ATOMIC_RELEASE);
        }
    } else live_scene_witness(queue);
    live_scene_queue=0;
}

static void live_scene_enter(u32 queue) {
    live_scene_enter_target(queue,bound());
}
