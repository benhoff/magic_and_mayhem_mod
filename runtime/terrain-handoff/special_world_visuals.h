/* No-CD World cell visual leaves. The original cell producer still admits
 * actors/effects, supplies their current animation state, and queues the rows. */
typedef struct {u32 sprite,x,y;} WorldVisual;
typedef void (__attribute__((fastcall)) *WorldRelocate)(u32,u32*,u32*,u32*);
typedef void (__attribute__((thiscall)) *WorldAttachment)(u32,u32,WorldVisual*);
typedef void (__attribute__((thiscall)) *WorldEffect)(u32,WorldVisual*);

static u32 world_visual_word(u32 address) {
    return word((const void*)address);
}

#include "world_combat_depth.h"

static int world_visual_actor(u32 actor) {
    const u32 pool=world_visual_word(0x6def58), capacity=world_visual_word(0x6def5c);
    if (!pool || pool>0xffffffffu-256u*0xe4bu || actor<pool ||
        (actor-pool)%0xe4bu || capacity>256 || !readable(actor,0xe4b)) return 0;
    const u32 slot=(actor-pool)/0xe4bu;
    return slot<capacity && world_visual_word(actor)==slot && world_visual_word(actor+4);
}

static int world_visual_frame(u32 art,u32 frame,u32* sprite) {
    if (!readable(art,16)) return 0;
    const u32 header=world_visual_word(art), table=world_visual_word(art+8), data=world_visual_word(art+12);
    if (!table || !data || !readable(header,16)) return 0;
    const u32 last=world_visual_word(header+12);
    if (last>8192) return 0;
    if (frame>last) frame=0;
    if (frame*4>0xffffffffu-table || !readable(table+frame*4,4)) return 0;
    const u32 offset=world_visual_word(table+frame*4);
    if (offset>0xffffffffu-data || !readable(data+offset,40)) return 0;
    const u32 bytes=world_visual_word(data+offset);
    if (bytes<40 || bytes>128*1024 || !readable(data+offset,bytes)) return 0;
    *sprite=data+offset;
    return 1;
}

static int world_combat_depth(u32 actor,u32 point[3]) {
    if (!world_visual_actor(actor)) return 0;
    const u32 action=world_visual_word(actor+0x5fc), facing=world_visual_word(actor+0x608), view=world_visual_word(0x689961);
    const u32 width=world_visual_word(0x6c5494), height=world_visual_word(0x6c5498), layers=world_visual_word(0x6c549c);
    const u32 x=world_visual_word(actor+8),y=world_visual_word(actor+12);
    u32 depth_x=point[0]>>5,depth_y=point[1]>>5,depth_z=point[2]>>4;
    if ((action!=10 && action!=20) || facing>=8 || view>=4 || width>128 || height>128 || layers>32 ||
        x>=width || y>=height || depth_x>=width || depth_y>=height || depth_z>=layers) return 0;
    const u32 target=world_visual_word(actor+(action==10?0x64c:0x6a8));
    u32 target_layer=0xffffffffu;
    if (target<world_visual_word(0x6def5c)) {
        const u32 address=world_visual_word(0x6def58)+target*0xe4bu;
        if (!readable(address+16,4)) return 0;
        target_layer=world_visual_word(address+16);
        if (target_layer>=layers) return 0;
    }
    int next_x=(int)depth_x,next_y=(int)depth_y;
    redcap_combat_anchor(view,facing,(int)x,(int)y,(int)width,(int)height,target_layer,&next_x,&next_y,&depth_z);
    point[0]=(u32)(next_x*32+16);
    point[1]=(u32)(next_y*32+16);
    point[2]=depth_z;
    return 1;
}

static int world_attachment_visual(u32 actor,u32 index,WorldVisual* visual) {
    if (!world_visual_actor(actor) || index>=3 || world_visual_word(actor+0x778)!=1) return 0;
    const u32 history=actor+0x754+12*index;
    const u32 family=world_visual_word(actor+0xa8), frame=world_visual_word(history+8);
    if (family>=24) return 0;
    visual->x=world_visual_word(history);
    visual->y=world_visual_word(history+4);
    // The original keeps the caller's sprite lane for an absent history frame.
    if (frame==0xffffffffu) return 1;
    return world_visual_frame(0x6de0e8+36*family,frame,&visual->sprite)?2:0;
}

static int world_effect_visual(u32 entry,WorldVisual* visual) {
    if (!readable(entry,0x180)) return 0;
    const u32 type=world_visual_word(entry+0x28), reference=world_visual_word(entry+0x164);
    if (type!=2 && type!=5 && type!=8 && type!=13 && type!=19 && type!=30) return 0;
    if (!reference) {visual->sprite=visual->x=visual->y=0;return 1;}
    const u32 resource=world_visual_word(entry+0x17c);
    if (!readable(reference,16) || !readable(resource,0x114) ||
        !world_visual_frame(world_visual_word(resource+0x110),world_visual_word(reference+4),&visual->sprite)) return 0;
    visual->x=world_visual_word(reference+8);
    visual->y=world_visual_word(reference+12);
    return 1;
}


static u32 world_special_counts[3];

__declspec(dllexport) u32 MnmWorldSpecialVisualCount(u32 role) {
    return role<3 && GetCurrentThreadId()==owner?world_special_counts[role]:0;
}

static int world_special_ready(void) {
    return redcap_cache && active && owner && GetCurrentThreadId()==owner;
}

static void __attribute__((fastcall)) world_combat_hook(u32 actor,u32* x,u32* y,u32* z) {
    const u32 error=GetLastError();
    u32 point[]={*x,*y,*z};
    const int native=world_special_ready() && world_combat_depth(actor,point);
    SetLastError(error);
    if (!native) {
        ((WorldRelocate)0x4eadf0)(actor,x,y,z);
        return;
    }
    ++world_special_counts[0];
    *x=point[0];
    *y=point[1];
    *z=point[2];
}

static void __attribute__((thiscall)) world_attachment_hook(u32 actor,u32 index,WorldVisual* out) {
    const u32 error=GetLastError();
    WorldVisual next={0};
    const int native=world_special_ready()?world_attachment_visual(actor,index,&next):0;
    SetLastError(error);
    if (!native) {
        ((WorldAttachment)0x51faa0)(actor,index,out);
        return;
    }
    ++world_special_counts[1];
    out->x=next.x;
    out->y=next.y;
    if (native==2) out->sprite=next.sprite;
}

static void __attribute__((thiscall)) world_effect_hook(u32 entry,WorldVisual* out) {
    const u32 error=GetLastError();
    WorldVisual next={0};
    const int native=world_special_ready() && world_effect_visual(entry,&next);
    SetLastError(error);
    if (!native) {
        ((WorldEffect)0x487c40)(entry,out);
        return;
    }
    ++world_special_counts[2];
    *out=next;
}

/* This child append is separate from the three history draws. The original
 * appender supplies the sort key and the complete row consumed by the World. */
static int excalibur_frame(u32 actor,u32 sprite,u32* frame) {
    if (!world_visual_actor(actor) || world_visual_word(actor+0x7cd)!=1) return 0;
    const u32 display=world_visual_word(actor+0x7d9), resource=world_visual_word(actor+0x7f1);
    const u32 recipes=world_visual_word(0x6898d0), resources=world_visual_word(0x6894a0);
    if (!readable(display,16) || !readable(resource,0x114) ||
        !recipes || recipes>~0u-0x248 || !readable(recipes+0x244,4)) return 0;
    const u32 index=world_visual_word(recipes+0x244);
    if (!resources || index>255 || resources>~0u-index*0x114 || resource!=resources+index*0x114)
        return 0;
    const u32 art=world_visual_word(resource+0x110);
    if (!readable(art,16)) return 0;
    const u32 header=world_visual_word(art);
    if (!readable(header,16) || world_visual_word(header+8)!=4) return 0;
    *frame=world_visual_word(display+4);
    if (*frame>world_visual_word(header+12)) *frame=0;
    u32 resolved;
    return world_visual_frame(art,*frame,&resolved) && resolved==sprite;
}

__attribute__((used)) static u32 excalibur_append(void* queue,const u32* args,u32 actor) {
    const u32 incoming=GetLastError();
    const int tracking=(u32)queue==body_asset_queue && world_special_ready() && readable((u32)queue,16);
    const u32 ordinal=tracking?word((u8*)queue+8):0;
    SetLastError(incoming);
    const u32 result=((Append)0x4ffd30)(queue,args[0],args[1],args[2],args[3],
        args[4],args[5],args[6],args[7],args[8],args[9],args[10],args[11],args[12],args[13]);
    const u32 outgoing=GetLastError();
    if (tracking && ordinal<MNM_WT_MAX_QUEUE && ordinal==result && word((u8*)queue+8)==ordinal+1 &&
        args[9]==MNM_WB_EXCALIBUR_KIND &&
        body_asset_count<sizeof body_asset_rows/sizeof *body_asset_rows) {
        const u32 base=word(queue), delta=ordinal*MNM_WT_QUEUE_ROW;
        const u8* row=(const u8*)(base+delta);
        u32 frame;
        if (base<=~0u-delta && readable((u32)row,MNM_WT_QUEUE_ROW) &&
            word(row+4)==args[0] && word(row+24)==MNM_WB_EXCALIBUR_KIND &&
            excalibur_frame(actor,args[0],&frame)) {
            body_asset_rows[body_asset_count++]=(struct BodyAssetRow){
                word(row),args[0],word(row+8),MNM_WB_EXCALIBUR_KIND,MNM_WB_EXCALIBUR_SLOT,frame,0};
        }
    }
    SetLastError(outgoing);
    return result;
}

/* This CALL shares the World producer's actor local at caller esp+0x1c. */
__attribute__((naked)) static void excalibur_entry(void) {
    __asm__("movl 88(%esp), %eax\n\t"
            "leal 4(%esp), %edx\n\t"
            "pushl %eax\n\t"
            "pushl %edx\n\t"
            "pushl %ecx\n\t"
            "call _excalibur_append\n\t"
            "addl $12, %esp\n\t"
            "retl $56");
}

static void world_special_install(void) {
    redcap_patch_call(0x4fa102,0x4eadf0,(u32)world_combat_hook);
    redcap_patch_call(0x4fa87e,0x51faa0,(u32)world_attachment_hook);
    redcap_patch_call(0x4f90fb,0x487c40,(u32)world_effect_hook);
    redcap_patch_call(0x4f93b2,0x487c40,(u32)world_effect_hook);
    redcap_patch_call(MNM_WB_EXCALIBUR_APPEND,0x4ffd30,(u32)excalibur_entry);
}
