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

static void world_special_install(void) {
    redcap_patch_call(0x4fa102,0x4eadf0,(u32)world_combat_hook);
    redcap_patch_call(0x4fa87e,0x51faa0,(u32)world_attachment_hook);
    redcap_patch_call(0x4f90fb,0x487c40,(u32)world_effect_hook);
    redcap_patch_call(0x4f93b2,0x487c40,(u32)world_effect_hook);
}
