/* Included by world_snapshot.h after WorldSnapshot and its state. */
#include "../../protocols/include/mnm/ordinary_body_shadow_v6.h"
#include "../../protocols/include/mnm/ordinary_body_cache_v3.h"
#include "../../protocols/include/mnm/world_body_assets_v2.h"

static HANDLE redcap_trace;
static u32 body_shadow_families;
static u8* redcap_cache;
typedef struct {const u8* frames; u32 count;} BodyFamily;
static BodyFamily body_families[MNM_OBC_MAX_FAMILIES];
static u32 redcap_installed, redcap_early;
static u32 redcap_early_count, redcap_early_first_actor;
static u32 redcap_count, redcap_loss;
static u32 redcap_rows[MNM_RBS_MAX_BODIES][MNM_OBS6_ROW/4], redcap_live[MNM_OBS6_ROW/4];

static u32 body_asset_queue, body_asset_count;
static struct BodyAssetRow {
    u32 key, sprite, x, kind, family, frame, creature;
} body_asset_rows[256];
static u32 scene_body_rows[256][MNM_LSW_CREATURE_WORDS];

static const struct BodyAssetRow* body_asset_row(u32 thread,u32 queue,u32 row,u32 sprite,u32 kind,
                                                  int unique) {
    if (thread!=owner || !queue || queue!=body_asset_queue) return 0;
    const struct BodyAssetRow* found=0;
    u32 key=0, x=0;
    int checked=0;
    for (u32 i=0;i<body_asset_count;++i) {
        const struct BodyAssetRow* match=body_asset_rows+i;
        if (match->sprite!=sprite || match->kind!=kind) continue;
        if (!checked) {
            if (!readable(queue,16)) return 0;
            const u32 base=word((void*)queue), delta=row-base, count=word((void*)(queue+8));
            if (row<base || delta%MNM_WT_QUEUE_ROW || delta/MNM_WT_QUEUE_ROW>=count ||
                count>MNM_WT_MAX_QUEUE || !readable(row,28) ||
                word((void*)(row+4))!=sprite || word((void*)(row+24))!=kind) return 0;
            key=word((void*)row);
            x=word((void*)(row+8));
            checked=1;
        }
        // The original can change shade and palette after insertion and Y during raster dispatch.
        if (match->key!=key || match->x!=x) continue;
        if (found && (unique || found->family!=match->family || found->frame!=match->frame)) return 0;
        found=match;
    }
    return found;
}

__declspec(dllexport) int MnmOrdinaryBodyAssetFrame(u32 thread,u32 queue,u32 row,u32 sprite,u32 kind,
                                                 u32* family,u32* frame) {
    const struct BodyAssetRow* found=body_asset_row(thread,queue,row,sprite,kind,0);
    if (!found) return 0;
    *family=found->family;
    *frame=found->frame;
    return 1;
}

__declspec(dllexport) void MnmSceneCreatureDrawV1(u32 thread,u32 queue,u32 row,u32 sprite,u32 kind,
                                                  u32 sequence,u32 x,u32 y,u32 world_lo,u32 world_hi) {
    if (!live_scene_creature_packet || queue!=live_scene_creature_queue) return;
    const struct BodyAssetRow* found=body_asset_row(thread,queue,row,sprite,kind,1);
    if (!found || !found->creature) return;
    u32* pose=scene_body_rows[found->creature-1];
    const u32 slot=pose[MNM_LSC_SLOT];
    if (live_scene_allocations[slot]!=pose[MNM_LSC_ALLOCATION] ||
        live_scene_pool_bases[0]!=word((void*)live_scene_pools[0].manager)) return;
    const u32 base=word((void*)queue), count=word((void*)(queue+8));
    const u32 ordinal=(row-base)/MNM_WT_QUEUE_ROW;
    pose[MNM_LSC_RASTER_DELTA_X]=x-pose[MNM_LSC_X];
    pose[MNM_LSC_RASTER_DELTA_Y]=y-pose[MNM_LSC_Y];
    pose[MNM_LSC_TERRAIN_TIE]=0;
    for (u32 i=0;i<2;++i) {
        if (i?ordinal+1==count:!ordinal) continue;
        const u32 other=i?row+MNM_WT_QUEUE_ROW:row-MNM_WT_QUEUE_ROW;
        if (readable(other,28) && word((void*)other)==found->key &&
            word((void*)(other+24))==33) pose[MNM_LSC_TERRAIN_TIE]=1;
    }
    live_scene_append_creature(queue,pose,sequence,world_lo,world_hi);
}

/* Exclude the embedded palette pointer from the version-4 SPR frame bytes. */
static u32 redcap_frame_checksum(const u8* data,u32 size) {
    u32 hash=2166136261u;
    for (u32 i=0;i<size;++i) hash=(hash^(i>=28 && i<32?0:data[i]))*16777619u;
    return hash;
}

static int redcap_flying_family(u32 family) {
    return family==4 || family==6 || family==12 || family==15 || family==18;
}

static u32* redcap_prepare(void* queue,u32 actor,u32* sprite_frame,int* observed) {
    const WorldSnapshot* frame=&world_snapshot;
    const u32 pool=word((void*)0x6def58), capacity=word((void*)0x6def5c);
    if (!pool || actor<pool || actor>0xffffffffu-0xe4bu) return 0;
    const u32 slot=(actor-pool)/0xe4bu;
    if (slot>=capacity || slot>=256 || pool+slot*0xe4bu!=actor) return 0;
    if (!readable(actor,0xe4b)) return 0;
    const u32 family=word((void*)(actor+0xa8));
    if (family>=MNM_OBC_MAX_FAMILIES) return 0;
    const int flying_family=redcap_flying_family(family);
    const int shadow=redcap_trace && frame->capture && frame->traversing &&
        !redcap_loss && (body_shadow_families&(1u<<family)) && (u32)queue==frame->receiver+WORLD_QUEUE;
    if ((!shadow && !body_families[family].frames) || !owner || GetCurrentThreadId()!=owner ||
        (u32)queue<WORLD_QUEUE ||
        !word((void*)(actor+4)) || !word((void*)(actor+0xe4)) ||
        word((void*)(actor+0x855)) ||
        (word((void*)(actor+0x798)) && word((void*)(actor+0xa0))!=1)) return 0;
    const u32 action=word((void*)(actor+0x5fc));
    if (action==10 || action==20) return 0;
    const u32 motion=word((void*)(actor+0x618)), motion_variant=word((void*)(actor+0x610));
    const int route_motion=motion && !motion_variant;
    if (word((void*)actor)!=slot) return 0;
    const u32 type=word((void*)(actor+0xac)), display=word((void*)(actor+0xb4));
    const u32 resource=word((void*)(actor+0xcc));
    if (!readable(type,12) ||
        !readable(display,44) || word((void*)display) ||
        !readable(resource,0x114)) return 0;
    const u32 width=word((void*)(type+8)), scene=(u32)queue-WORLD_QUEUE;
    if (width!=1 && width!=2) return 0;
    if (!readable(scene,0x91)) return 0;
    const u32 view=word((void*)(scene+0x31));
    if (view>=4) return 0;
    const u32 facing=word((void*)(actor+0x608));
    const u32 clip_layer=word((void*)0x6c5c80);
    if (clip_layer>=32) return 0;
    u32 route=0;
    if (route_motion) {
        const u32 cursor=word((void*)(actor+0x977)), count=word((void*)(actor+0x97b));
        if (facing>=8 || count>16 || cursor>=count) return 0;
        route=actor+0x97f+cursor*28;
    }
    const u32 sprite=word((void*)(resource+0x110));
    if (!readable(sprite,16)) return 0;
    const u32 header=word((void*)sprite), table=word((void*)(sprite+8));
    const u32 images=word((void*)(sprite+12));
    if (!readable(header,16) || word((void*)(header+8))!=4) return 0;
    const u32 bound=word((void*)(header+12)), raw_frame=word((void*)(display+4));
    const u32 number=raw_frame>bound?0:raw_frame;
    if (bound>8192 || !table || number*4>0xffffffffu-table ||
        !readable(table+number*4,4)) return 0;
    const u32 offset=word((void*)(table+number*4));
    if (!images || offset>0xffffffffu-images) return 0;
    const u32 frame_address=images+offset;
    if ((*sprite_frame && *sprite_frame!=frame_address) || !readable(frame_address,40)) return 0;
    const u32 bytes=word((void*)frame_address);
    if (bytes<40 || bytes>128*1024 || !readable(frame_address,bytes)) return 0;
    const u32 ordinal=word((u8*)queue+8);
    if (ordinal>=MNM_WT_MAX_QUEUE || ordinal>=word((u8*)queue+12)) return 0;
    if (shadow && redcap_count==MNM_RBS_MAX_BODIES) {
        redcap_loss=1;
        return 0;
    }
    *observed=shadow;
    *sprite_frame=frame_address;
    u32* row=shadow?redcap_rows[redcap_count]:redcap_live;
    row[MNM_RBS_ORDINAL]=ordinal;
    row[MNM_RBS_ACTOR]=slot;
    row[MNM_OBS_FAMILY]=family;
    row[MNM_OBS3_WIDTH]=width;
    row[MNM_OBS3_FACING]=facing&7u;
    row[MNM_OBS5_ROUTE_MOTION]=(u32)route_motion;
    row[MNM_OBS5_AIRBORNE]=flying_family?word((void*)(actor+0x108)):0;
    row[MNM_OBS5_BEHAVIOR]=flying_family?word((void*)(actor+0x5ec)):0;
    row[MNM_OBS5_ACTION]=flying_family?action:0;
    row[MNM_OBS5_HEIGHT_DELTA]=flying_family?word((void*)(actor+0xb57)):0;
    row[MNM_OBS5_ART_VIEW]=width==2?word((void*)0x6e9850):0;
    row[MNM_OBS4_CLIP_LAYER]=clip_layer;
    for (u32 i=0;i<3;++i) {
        row[MNM_RBS_CELL+i]=word((void*)(actor+8+4*i));
        row[MNM_RBS_FINE+i]=word((void*)(actor+20+4*i));
        row[MNM_OBS4_ROUTE+i]=route_motion?word((void*)(route+4*i)):0;
    }
    row[MNM_RBS_RESIDUAL]=word((void*)(actor+0xb7b));
    row[MNM_RBS_RESIDUAL+1]=word((void*)(actor+0xb7f));
    row[MNM_RBS_ANCHOR]=word((void*)(scene+0x89));
    row[MNM_RBS_ANCHOR+1]=word((void*)(scene+0x8d));
    row[MNM_RBS_LAYER]=word((void*)(scene+0x85));
    row[MNM_RBS_SPR_FRAME]=number;
    row[MNM_RBS_SPR_BOUND]=bound;
    row[MNM_RBS_ANI_OFFSET]=word((void*)(display+8));
    row[MNM_RBS_ANI_OFFSET+1]=word((void*)(display+12));
    row[MNM_RBS_SPR_BYTES]=bytes;
    row[MNM_RBS_SPR_CHECKSUM]=redcap_frame_checksum((const u8*)frame_address,bytes);
    return row;
}

static int redcap_write_span(u32 address,u32 bytes) {
    u32 region[7];
    return address && VirtualQuery((void*)address,region,sizeof region)==sizeof region &&
        region[4]==0x1000 && !(region[5]&0x101) && (region[5]&0xcc) &&
        region[0]<=address && bytes<=region[3] && address-region[0]<=region[3]-bytes;
}

/* The original first unwraps each route axis relative to the actor, then
 * selects the cell nearer the viewer independently on each axis. */
static int redcap_depth_cell(int cell,int next,int limit,int far_corner) {
    const int delta=next-cell;
    if (delta>limit/2) next-=limit;
    if (delta< -limit/2) next+=limit;
    return (far_corner?next>cell:next<cell)?next:cell;
}

static u32 scene_body_pose(u32 queue,const u32* row,const u8* output,unsigned index) {
    const u32 family=row[MNM_OBS_FAMILY], slot=row[MNM_RBS_ACTOR];
    if (!live_scene_creature_packet || queue!=live_scene_creature_queue ||
        row[MNM_OBS3_WIDTH]!=1 || row[MNM_OBS5_ROUTE_MOTION] ||
        row[MNM_OBS5_AIRBORNE] || family==17) return 0;
    const u32 allocation=live_scene_creature_identity(queue,slot);
    if (!allocation) return 0;
    u32* pose=scene_body_rows[index];
    pose[MNM_LSC_SLOT]=slot;
    pose[MNM_LSC_ALLOCATION]=allocation;
    pose[MNM_LSC_FAMILY]=family;
    pose[MNM_LSC_FRAME]=row[MNM_RBS_SPR_FRAME];
    pose[MNM_LSC_KIND]=word(output+24);
    pose[MNM_LSC_X]=word(output+8);
    pose[MNM_LSC_Y]=word(output+12);
    pose[MNM_LSC_DEPTH]=word(output);
    copy((u8*)(pose+MNM_LSC_CELL_X),(const u8*)(row+MNM_RBS_CELL),3*4);
    copy((u8*)(pose+MNM_LSC_FINE_X),(const u8*)(row+MNM_RBS_FINE),3*4);
    copy((u8*)(pose+MNM_LSC_RESIDUAL_X),(const u8*)(row+MNM_RBS_RESIDUAL),2*4);
    copy((u8*)(pose+MNM_LSC_ANCHOR_X),(const u8*)(row+MNM_RBS_ANCHOR),2*4);
    pose[MNM_LSC_LAYER]=row[MNM_RBS_LAYER];
    copy((u8*)(pose+MNM_LSC_OFFSET_X),(const u8*)(row+MNM_RBS_ANI_OFFSET),2*4);
    pose[MNM_LSC_PRIORITY]=row[MNM_RBS_PRIORITY];
    return index+1;
}

typedef struct BodyPlacement {
    u32 depth_x, depth_y, depth_z, x, y, depth, clip_height;
} BodyPlacement;

static int redcap_placement(void* queue,const u32* row,BodyPlacement* placement) {
    if (!redcap_cache || !row) return 0;
    const u32 view=word((u8*)queue+20), family_id=row[MNM_OBS_FAMILY];
    const int flying_family=redcap_flying_family(family_id);
    if (view>=4 || view!=word((u8*)queue-WORLD_QUEUE+0x31)) return 0;
    const u32 frame=row[MNM_RBS_SPR_FRAME], x=row[MNM_RBS_CELL], y=row[MNM_RBS_CELL+1],
        z=row[MNM_RBS_CELL+2], width=row[MNM_OBS3_WIDTH];
    const u32 map_x=word((void*)(MAP+4)), map_y=word((void*)(MAP+8)), map_z=word((void*)(MAP+12));
    const BodyFamily* family=&body_families[family_id];
    if (frame>=family->count || x>=128 || y>=128 || map_x>128 || map_y>128 ||
        x>=map_x || y>=map_y || z>=map_z || z>=32 || row[MNM_RBS_LAYER]>=32) return 0;

    const int high_x=view==0 || view==3, high_y=view<2;
    int depth_x=(int)x, depth_y=(int)y;
    u32 depth_z=z;
    const u32 facing=row[MNM_OBS3_FACING];
    int dx=(int)(row[MNM_RBS_FINE]-x*32+row[MNM_RBS_RESIDUAL]);
    int dy=(int)(row[MNM_RBS_FINE+1]-y*32+row[MNM_RBS_RESIDUAL+1]);
    if (row[MNM_OBS5_ROUTE_MOTION]) {
        const u32 next_x=row[MNM_OBS4_ROUTE], next_y=row[MNM_OBS4_ROUTE+1], next_z=row[MNM_OBS4_ROUTE+2];
        if (next_x>=map_x || next_y>=map_y || next_z>=map_z || next_z>=32) return 0;
        static const int step_x[]={0,-32,-32,-32,0,32,32,32};
        static const int step_y[]={32,32,0,-32,-32,-32,0,32};
        dx=(int)((u32)dx+(u32)step_x[facing]);
        dy=(int)((u32)dy+(u32)step_y[facing]);
        depth_x=redcap_depth_cell((int)x,(int)next_x,(int)map_x,high_x);
        depth_y=redcap_depth_cell((int)y,(int)next_y,(int)map_y,high_y);
        if (next_z>depth_z) depth_z=next_z;
    }
    if (flying_family || row[MNM_OBS5_ROUTE_MOTION]) {
        if (dx< -(int)map_x*32 || dx>(int)map_x*32 ||
            dy< -(int)map_y*32 || dy>(int)map_y*32) return 0;
    } else if ((u32)dx>=width*32 || (u32)dy>=width*32) return 0;
    depth_x=(depth_x+(width==2 && high_x))*32+16;
    depth_y=(depth_y+(width==2 && high_y))*32+16;
    if (family_id==17) {
        const u32 relative_facing=(facing-2*view)&7u;
        if (relative_facing==0 || relative_facing==6) {
            static const int front_x[]={30,0,-30,30}, front_y[]={0,30,0,0};
            depth_x+=front_x[view];
            depth_y+=front_y[view];
        } else if (relative_facing==7) {
            static const int diagonal_x[]={32,-30,-30,32}, diagonal_y[]={30,32,-32,-30};
            depth_x+=diagonal_x[view];
            depth_y+=diagonal_y[view];
        }
    }
    const u8* asset=family->frames+frame*8;
    if (word(asset)!=row[MNM_RBS_SPR_BYTES] ||
        word(asset+4)!=row[MNM_RBS_SPR_CHECKSUM]) return 0;
    // Rotate into view zero's basis before looking up the host projection.
    const int projected_x=view==0?dx:view==1?dy:view==2?-dx:-dy;
    const int projected_y=view==0?dy:view==1?-dx:view==2?-dy:dx;
    const int sub_x=projected_x&31, sub_y=projected_y&31;
    const int tile_x=(projected_x-sub_x)/32, tile_y=(projected_y-sub_y)/32;
    const u8* entry=redcap_cache+MNM_OBC_HEADER+(sub_x*32+sub_y)*4;
    const int px=(short)half(entry)+32*(tile_x-tile_y);
    int py=(short)half(entry+2)+16*(tile_x+tile_y);
    if (projected_x+projected_y<0 && (projected_x+projected_y)%2) ++py;
    // The original visual service offsets wide sprites using the animation view.
    const u32 art_view=row[MNM_OBS5_ART_VIEW];
    if (art_view>=4) return 0;
    static const int art_x[]={0,32,0,-32}, art_y[]={0,-16,-32,-16};
    const u32 sx=row[MNM_RBS_ANCHOR]+(u32)(px+art_x[art_view])+row[MNM_RBS_ANI_OFFSET];
    const u32 sy=row[MNM_RBS_ANCHOR+1]+(u32)(py+art_y[art_view])+
        row[MNM_RBS_LAYER]*16-row[MNM_RBS_FINE+2]+row[MNM_RBS_ANI_OFFSET+1];
    const u32 height=depth_z*16*82/100;
    if (height!=word((void*)(0x6e818c+depth_z*16*4))) return 0;
    const int depth=(high_x?depth_x:-depth_x)+(high_y?depth_y:-depth_y);
    *placement=(BodyPlacement){(u32)depth_x,(u32)depth_y,depth_z*16,sx,sy,
        (u32)depth+height,(row[MNM_RBS_FINE+2]-16*row[MNM_OBS4_CLIP_LAYER])&0xffffu};
    return 1;
}

static int redcap_commit(void* queue,const u32* row,const BodyPlacement* placement,
                         u32 sprite,int shade,u32 kind,u32 flags,u32* result) {
    const int quantum=(int)word((void*)0x5e41ac);
    if (quantum<=0) return 0;
    if (shade!=-127) shade=shade/quantum*quantum;
    const u32 ordinal=row[MNM_RBS_ORDINAL], base=word(queue), target=word((u8*)queue+4);
    if (ordinal*36>0xffffffffu-base || target!=base+ordinal*36 ||
        target>0xffffffffu-36 || !redcap_write_span(target,36)) return 0;
    put((u8*)target,placement->depth+row[MNM_RBS_PRIORITY]);
    put((u8*)target+4,sprite);
    put((u8*)target+8,placement->x);
    put((u8*)target+12,placement->y);
    put((u8*)target+16,(u32)(unsigned short)shade);
    put((u8*)target+20,0);
    put((u8*)target+24,kind);
    put((u8*)target+28,placement->clip_height|(flags<<16));
    put((void*)0x6e8db0,word((void*)0x6e8db0)+1);
    put((u8*)queue+4,target+36);
    put((u8*)queue+8,ordinal+1);
    *result=ordinal;
    if ((u32)queue==body_asset_queue && kind>=3 && kind<=5 &&
        body_asset_count<sizeof body_asset_rows/sizeof *body_asset_rows) {
        const u32 index=body_asset_count++;
        const u32 creature=scene_body_pose((u32)queue,row,(const u8*)target,index);
        body_asset_rows[index]=(struct BodyAssetRow){
            word((void*)target),sprite,placement->x,kind,row[MNM_OBS_FAMILY],
            row[MNM_RBS_SPR_FRAME],creature};
    }
    return 1;
}

static void redcap_observe(void* queue,u32* row,u32 result,int native) {
    const u32 ordinal=row[MNM_RBS_ORDINAL];
    const u32 base=word(queue);
    if (result!=ordinal || word((u8*)queue+8)!=ordinal+1 ||
        !readable(base,(ordinal+1)*MNM_WT_QUEUE_ROW)) redcap_loss=1;
    else {
        const u8* original=(const u8*)base+ordinal*MNM_WT_QUEUE_ROW;
        row[MNM_RBS_DRAW]=word(original);
        for (u32 i=0;i<5;++i) row[MNM_RBS_DRAW+1+i]=word(original+8+4*i);
        row[MNM_RBS_NATIVE]=(u32)native;
        row[MNM_RBS_PACKED_FLAGS]=word(original+28);
        /* The owner lane is fixed zero for this ordinary body call. */
        if (row[MNM_RBS_DRAW+4]) redcap_loss=1;
        else ++redcap_count;
    }
}

static int redcap_ordinary_kind(u32 family,u32 kind) {
    return (kind>=3 && kind<=5) || (kind==31 && family!=13);
}

static int redcap_native_append(void* queue,const u32* args,const u32* row,u32* result) {
    const u32 kind=args[9];
    if (args[11] || !row || !redcap_ordinary_kind(row[MNM_OBS_FAMILY],kind)) return 0;
    BodyPlacement placement;
    if (!redcap_placement(queue,row,&placement) ||
        placement.depth_x!=args[1] || placement.depth_y!=args[2] ||
        placement.depth_z!=args[3] || placement.x!=args[4] || placement.y!=args[5] ||
        placement.clip_height!=(args[10]&0xffffu)) return 0;
    return redcap_commit(queue,row,&placement,args[0],(short)args[7],kind,args[12],result);
}

u32 redcap_append(void* queue,const u32* args,u32 actor) {
    const u32 incoming=GetLastError();
    int observed=0;
    u32 sprite=args[0];
    u32* row=!sprite || args[8]?0:redcap_prepare(queue,actor,&sprite,&observed);
    if (row) row[MNM_RBS_PRIORITY]=args[6];
    u32 result,outgoing=incoming;
    const int native=redcap_native_append(queue,args,row,&result);
    if (native) {
        put(redcap_cache+MNM_OBC_APPENDED,word(redcap_cache+MNM_OBC_APPENDED)+1);
    } else {
        if (redcap_cache && row)
            put(redcap_cache+MNM_OBC_FALLBACK,word(redcap_cache+MNM_OBC_FALLBACK)+1);
        SetLastError(incoming);
        result=((Append)0x4ffd30)(queue,args[0],args[1],args[2],args[3],
            args[4],args[5],args[6],args[7],args[8],args[9],args[10],args[11],args[12],args[13]);
        outgoing=GetLastError();
    }
    if (observed) redcap_observe(queue,row,result,native);
    SetLastError(outgoing);
    return result;
}

/* At the guarded CALL the actor is in the caller's local esp+0x1c,
 * beyond fourteen arguments and the saved return PC. */
__attribute__((naked)) static void redcap_body_entry(void) {
    __asm__("movl 88(%esp), %eax\n\t"
            "leal 4(%esp), %edx\n\t"
            "pushl %eax\n\t"
            "pushl %edx\n\t"
            "pushl %ecx\n\t"
            "call _redcap_append\n\t"
            "addl $12, %esp\n\t"
            "retl $56");
}

/* The body hook is after 51fa60 (draw history) and the jitter branch.
 * The original continuation consumes the row ordinal in EAX and queue in EDI. */
#define REDCAP_BODY_PREPARE 0x4fa55fu
#define REDCAP_EARLY_BODIES 2u
static int world_visit_forest(void);

static int redcap_early_body(EarlyAppendRegisters* saved) {
    if (GetCurrentThreadId()!=owner) return 0;
    const u32 actor=saved->edi;
    /* A later visit can submit the same slot again. Reserve the second
     * pre-pack insertion for a distinct body. */
    if ((redcap_early_count && actor==redcap_early_first_actor) ||
        actor!=word(saved->locals+0x1c) || !readable(actor,0xe4b) ||
        word((void*)(actor+0xa8))!=10 ||
        (word((void*)(actor+0x618)) && word((void*)(actor+0x610))) ||
        word((void*)(actor+0x798)) || half((const u8*)(actor+0xcfb))) return 0;
    const u32 animation=word((void*)(actor+0xbf3)), table=word((void*)(actor+0xcf7));
    if (animation>=30 || table>0xffffffffu-0x2d0 || !readable(table,0x2d0)) return 0;
    const u32 kind=word((void*)(table+4*animation));
    if (!redcap_ordinary_kind(10,kind)) return 0;
    void* queue=(void*)(saved->esi+WORLD_QUEUE);
    u32 sprite=0, ordinal;
    int observed=0;
    u32* row=redcap_prepare(queue,actor,&sprite,&observed);
    BodyPlacement placement;
    if (!row || row[MNM_OBS3_WIDTH]!=1 ||
        (row[MNM_OBS5_ROUTE_MOTION] && row[MNM_OBS4_ROUTE+2]!=row[MNM_RBS_CELL+2]) ||
        !redcap_placement(queue,row,&placement)) return 0;

    u8* locals=saved->locals;
    /* Check the same pose used by the already-executed history write and
     * supplementary draws. The new body still comes from the projected pose. */
    if (placement.x!=saved->ebx+word(locals+0x44) ||
        placement.y!=saved->ebp+word(locals+0x48) ||
        placement.clip_height!=word(locals+0x78) ||
        placement.depth_x!=word(locals+0x18) || placement.depth_y!=word(locals+0x14) ||
        placement.depth_z!=word(locals+0x20)) return 0;

    /* Committed visit ordering bias and lighting remain game inputs. */
    row[MNM_RBS_PRIORITY]=word((void*)(saved->esi+0x9d))+word(locals+0x10)+word(locals+0x74)+6;
    int shade=(int)(word(locals+0x68)+word((void*)(table+0x258+4*animation)));
    if (shade< -127) shade=-127;
    if (shade>127) shade=127;
    u32 flags=word((void*)(actor+0xcff));
    if (!flags) flags=0xffff8ad0u;
    if (!redcap_commit(queue,row,&placement,sprite,shade,kind,flags,&ordinal)) return 0;
    if (observed) redcap_observe(queue,row,ordinal,1);
    put(redcap_cache+MNM_OBC_APPENDED,word(redcap_cache+MNM_OBC_APPENDED)+1);
    put(redcap_cache+MNM_OBC3_EARLY_APPENDED,word(redcap_cache+MNM_OBC3_EARLY_APPENDED)+1);
    if (!redcap_early_count) redcap_early_first_actor=actor;
    ++redcap_early_count;
    put(locals+0x24,(u32)shade);
    put(locals+0x58,flags);
    saved->eax=ordinal;
    saved->edi=(u32)queue;
    saved->continuation=0x4fa622;
    return 1;
}

static int __attribute__((used,noinline)) redcap_early_append(EarlyAppendRegisters* saved) {
    const WorldSnapshot* frame=&world_snapshot;
    if (!redcap_early || redcap_early_count>=REDCAP_EARLY_BODIES || !frame->traversing ||
        frame->receiver!=saved->esi || !owner || word((void*)(saved->esi+0x31)) ||
        !world_visit_forest()) return 0;
    const u32 incoming=GetLastError();
    const int appended=redcap_early_body(saved);
    SetLastError(incoming);
    return appended;
}

static void __attribute__((naked)) redcap_early_entry(void) {
    __asm__ volatile(
        "pushfl\n\t"
        "pushal\n\t"
        "pushl %esp\n\t"
        "calll _redcap_early_append\n\t"
        "addl $4, %esp\n\t"
        "testl %eax, %eax\n\t"
        "jz 1f\n\t"
        "popal\n\t"
        "popfl\n\t"
        "retl\n"
        "1:\n\t"
        "popal\n\t"
        "popfl\n\t"
        "movl 0xcff(%edi), %eax\n\t"
        "retl");
}

static int redcap_install_early(void) {
    u8* site=(u8*)REDCAP_BODY_PREPARE;
    static const u8 original[]={0x8b,0x87,0xff,0x0c,0x00,0x00};
    u32 protection,unused;
    if (!readable(REDCAP_BODY_PREPARE,sizeof original) || !same(site,original,sizeof original) ||
        !VirtualProtect(site,sizeof original,0x40,&protection)) return 0;
    site[0]=0xe8;
    put(site+1,(u32)redcap_early_entry-REDCAP_BODY_PREPARE-5);
    site[5]=0x90;
    if (FlushInstructionCache(GetCurrentProcess(),site,sizeof original) &&
        VirtualProtect(site,sizeof original,protection,&unused)) return 1;
    copy(site,original,sizeof original);
    FlushInstructionCache(GetCurrentProcess(),site,sizeof original);
    VirtualProtect(site,sizeof original,protection,&unused);
    return 0;
}

static int redcap_patch_call(u32 address,u32 original_target,u32 replacement) {
    u8* site=(void*)address;
    const u32 original=original_target-address-5;
    if (!readable(address,5) || site[0]!=0xe8 || word(site+1)!=original) return 0;
    u32 protection,unused;
    if (!VirtualProtect(site,5,0x40,&protection)) return 0;
    put(site+1,replacement-address-5);
    if (!FlushInstructionCache(GetCurrentProcess(),site,5) ||
        !VirtualProtect(site,5,protection,&unused)) {
        put(site+1,original);
        FlushInstructionCache(GetCurrentProcess(),site,5);
        VirtualProtect(site,5,protection,&unused);
        return 0;
    }
    return 1;
}


static int redcap_install(void) {
    if (!redcap_installed)
        redcap_installed=(u32)redcap_patch_call(0x4fa61d,0x4ffd30,(u32)redcap_body_entry);
    return (int)redcap_installed;
}

#include "special_world_visuals.h"

static u32 body_family_mask(const char* variable) {
    char text[9];
    if (GetEnvironmentVariableA(variable,text,sizeof text)!=8) return 0;
    u32 mask=0;
    for (u32 i=0;i<8;++i) {
        const char c=text[i];
        if (c>='0' && c<='9') mask=(mask<<4)|(u32)(c-'0');
        else if (c>='a' && c<='f') mask=(mask<<4)|(u32)(c-'a'+10);
        else return 0;
    }
    return mask;
}

static int read_body_families(const u8* bytes,u32 size,u32 mask) {
    const u32 version=word(bytes+12);
    const int early=version==MNM_OBC3_VERSION && same(bytes,(const u8*)MNM_OBC3_MAGIC,8);
    if ((!early && (version!=MNM_OBC_VERSION || !same(bytes,(const u8*)MNM_OBC_MAGIC,8))) ||
        word(bytes+8)!=size || word(bytes+16)!=MNM_OBC_BUILD ||
        word(bytes+MNM_OBC_READY) || word(bytes+MNM_OBC_APPENDED) ||
        word(bytes+MNM_OBC_FALLBACK) || word(bytes+36)) return 0;
    const u32 count=word(bytes+20);
    if (!count || count>MNM_OBC_MAX_FAMILIES) return 0;
    const u32 start=MNM_OBC_FAMILIES+count*MNM_OBC_FAMILY_BYTES;
    if (start>=size || (size-start)%8) return 0;
    const u32 frame_count=(size-start)/8;
    BodyFamily parsed[MNM_OBC_MAX_FAMILIES];
    zero((u8*)parsed,sizeof parsed);
    u32 next=0, seen=0;
    for (u32 i=0;i<count;++i) {
        const u8* entry=bytes+MNM_OBC_FAMILIES+i*MNM_OBC_FAMILY_BYTES;
        const u32 family=word(entry), first=word(entry+4), frames=word(entry+8);
        if (family>=MNM_OBC_MAX_FAMILIES || (seen&(1u<<family)) ||
            first!=next || !frames || frames>MNM_OBC_MAX_FRAMES || frames>frame_count-next)
            return 0;
        seen|=1u<<family;
        if (mask&(1u<<family)) parsed[family]=(BodyFamily){bytes+start+8*first,frames};
        next+=frames;
    }
    if (next!=frame_count || !mask || (mask&seen)!=mask || !redcap_install()) return 0;
    if (early && (!(mask&(1u<<10)) || !redcap_install_early())) return 0;
    redcap_early=(u32)early;
    copy((u8*)body_families,(const u8*)parsed,sizeof parsed);
    return 1;
}

static void redcap_open_cache(const char* path) {
    const u32 mask=body_family_mask("MNM_REDCAP_BODY_FAMILIES");
    if (!mask) return;
    HANDLE file=CreateFileA(path,0xc0000000,3,0,3,0x80,0);
    if (file==(HANDLE)-1) return;
    const u32 size=GetFileSize(file,0);
    HANDLE mapping=size>=MNM_OBC_FAMILIES+MNM_OBC_FAMILY_BYTES+8 &&
        size<=MNM_OBC_FAMILIES+MNM_OBC_MAX_FAMILIES*(MNM_OBC_FAMILY_BYTES+MNM_OBC_MAX_FRAMES*8)?
        CreateFileMappingA(file,0,4,0,0,0):0;
    CloseHandle(file);
    if (!mapping) return;
    u8* bytes=MapViewOfFile(mapping,2,0,0,size);
    CloseHandle(mapping);
    if (!bytes) return;
    if (!read_body_families(bytes,size,mask)) {
        UnmapViewOfFile(bytes);
        return;
    }
    redcap_cache=bytes;
    world_special_install();
    put(bytes+MNM_OBC_READY,1);
}

static void redcap_write(const u8* world,u32 ordinal) {
    if (!redcap_trace || redcap_loss) return;
    const u32 size=MNM_RBS_HEADER+redcap_count*MNM_OBS6_ROW+MNM_RBS_TRAILER;
    u8 header[MNM_RBS_HEADER];
    copy(header,(const u8*)MNM_OBS6_MAGIC,8);
    put(header+8,size);
    put(header+12,MNM_OBS6_VERSION);
    put(header+16,MNM_RBS_BUILD);
    put(header+20,ordinal);
    const u8* map=world+MNM_WT_HEADER;
    put(header+24,word(map+MNM_TH_TICK));
    put(header+28,word(map+MNM_TH_GENERATION));
    put(header+32,word(world+MNM_WT_CAMERA));
    put(header+36,redcap_count);
    const u32 trailer[]={ordinal,size};
    u32 n=0;
    if (!WriteFile(redcap_trace,header,sizeof header,&n,0) || n!=sizeof header ||
        !WriteFile(redcap_trace,redcap_rows,redcap_count*MNM_OBS6_ROW,&n,0) || n!=redcap_count*MNM_OBS6_ROW ||
        !WriteFile(redcap_trace,trailer,sizeof trailer,&n,0) || n!=sizeof trailer) {
        CloseHandle(redcap_trace);
        redcap_trace=0;
    }
}
