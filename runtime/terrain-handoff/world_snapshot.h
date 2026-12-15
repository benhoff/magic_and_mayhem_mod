/* Included in the terrain observer. The exact same World owner takes all
 * records and writes the commit trailer only after the original sorter. */
#include "../../protocols/include/mnm/world_terrain_snapshot_v1.h"
#include "../../protocols/include/mnm/world_terrain_assembly_v1.h"
#include "../../protocols/include/mnm/world_terrain_layout_v1.h"
#include "../../protocols/include/mnm/world_terrain_queue_shadow_v1.h"
#include "../../protocols/include/mnm/world_terrain_append_witness_v1.h"
#include "../../protocols/include/mnm/world_terrain_visits_v1.h"

#define WORLD_QUEUE 0x229u
#define WORLD_TOKEN_CAP 65536u

typedef u32 (__attribute__((thiscall)) *Append)(void*,u32,u32,u32,u32,u32,u32,u32,
                                               u32,u32,u32,u32,u32,u32,u32);
typedef struct PendingWorldPlan {
    u32 turn, reference, start, budget;
} PendingWorldPlan;

typedef struct WorldSnapshot {
    Grid grid;
    u8* packet;
    u32 receiver, map_bytes, light_bytes, light_serial, row_count, body_count;
    u32 frame_count, sprite_table, sprite_base, traversing, refused;
    u32 capture, plan_count, native_count, shadow_turn, shadow_tick, definitions;
    int shadow_reuse_only;
    u32 early_mode, early_count, early_picks;
    u32 visit_index, visit_rows, visit_revision, visit_status;
    int visit_scope, visit_attempted, visit_finished;
    PendingWorldPlan pending_plan;
} WorldSnapshot;

static HANDLE world_trace, world_assembly_trace, world_layout_trace;
static void assembly_reset(void);
static void queue_profile_begin(u32,u32);
static int queue_profile_scene_begin(u32);
static void queue_profile_scene_end(int,u32);
static void queue_profile_consume(u32);
static int queue_profile_phase_begin(u32,u32[2]);
static void queue_profile_phase_end(int,const u32[2],u32);
static void world_layout_begin(const WorldSnapshot*);
static int world_queue(u32,u32*,u32*);
static void world_receive_plan(WorldSnapshot*);
static int world_shadow_enabled(void);
static int world_shadow_can_assemble(void);
static int world_shadow_forward(void);
static int world_shadow_qualified(const u8*);
static int world_visit_forest(void);
static int world_visit_qualified(u32 revision,u32 art);
static u32 world_early_mode, world_early_tick;
static int world_early_visibility_fixture, world_early_done;
static char world_early_path[1024];
static void world_shadow_drop(const WorldSnapshot*);
static u32 queue_read(u32);
static void world_shadow_flags(const WorldSnapshot*);
static void world_shadow_finish(const WorldSnapshot*,const u8*,u32);
static void world_shadow_begin(const Grid*,u32,u32,u32,u32,u32,u32,u32,u32);
static u32 world_body_markers[MNM_WT_MAX_QUEUE];
static u32 world_count, world_attempts, world_tick, world_map_generation, world_first_tick;
static u32 world_frame_limit=MNM_WT_MAX_FRAMES, world_capture_base;
static WorldSnapshot world_snapshot;
static u32 world_tags[MNM_WT_MAX_QUEUE][3];
static int live_scene_producer_bypass_enabled;
static int live_scene_producer_bypass_begin(u32 receiver,u32 view,u32 scene_bytes);
static int live_scene_producer_bypass_direct_ready(void);
static void live_scene_producer_bypass_run_direct(u32 receiver);
static void live_scene_producer_bypass_after_traversal(u32 receiver);
#include "world_plan.h"
#include "world_early_append.h"
#include "live_scene_world.h"
#include "redcap_body_shadow.h"
static u8 reference_header[MNM_WT_HEADER];

static u32 world_token_keys[WORLD_TOKEN_CAP], world_token_ids[WORLD_TOKEN_CAP], world_next_token;

static void world_drop(void) {
    if (world_snapshot.early_mode==MNM_WAE_CONTINUOUS) {
        if (!world_snapshot.visit_finished) world_early_fail();
    } else if (world_snapshot.early_mode>=MNM_WAE_HOST && !world_early_done) world_early_fail();
    world_shadow_drop(&world_snapshot);
    if (world_snapshot.packet && world_snapshot.packet!=reference_header)
        HeapFree(GetProcessHeap(),0,world_snapshot.packet);
    if (world_plan && plan_read(MNM_WP_STATE)==MNM_WP_REPLY) plan_store(MNM_WP_STATE,MNM_WP_IDLE);
    zero((u8*)&world_snapshot,sizeof world_snapshot);
}

static void world_camera(u8* packet,u32 receiver,u32 viewport,u32 frames) {
    static const u8 camera_offsets[]={0x31,0x59,0x5d,0x61,0x6d,0x65,0x39,0x3d,
                                     0x11,0x15,0x41,0x45,0x49,0x4d,0x51,0x55};
    for (u32 i=0; i<sizeof(camera_offsets); ++i)
        put(packet+MNM_WT_CAMERA+4*i,word((void*)(receiver+camera_offsets[i])));
    put(packet+MNM_WT_CAMERA+64,word((void*)(MAP+0x7f0)));
    put(packet+MNM_WT_LIGHTING,word((void*)(receiver+0x71)));
    put(packet+MNM_WT_LIGHTING+4,word((void*)0x5e41ac));
    put(packet+MNM_WT_LIGHTING+8,word((void*)0x5e41b0)!=0);
    copy(packet+MNM_WT_VIEWPORT,(const u8*)viewport,16);
    put(packet+MNM_WT_FRAME_COUNT,frames);
}

static void world_pick(u8* pick,u32 receiver) {
    put(pick,word((void*)0x6c5488));
    put(pick+4,word((void*)0x6c5484));
    put(pick+8,word((void*)0x6cbb64));
    put(pick+12,word((void*)0x6c3750));
    put(pick+16,word((void*)(receiver+0x1ed)));
}

static void world_receive_plan(WorldSnapshot* frame) {
    u32 start[2];
    const int timed=queue_profile_phase_begin(frame->receiver+WORLD_QUEUE,start);
    world_plan_receive(frame);
    queue_profile_phase_end(timed,start,MNM_WQA_PROFILE_PLAN_PICKUP);
}

static void world_begin(u32 receiver,u32 viewport,u32 view) {
    if (!admit()) {
        if (GetCurrentThreadId()==owner) {
            native_rows=0;
            world_assets.queue=world_assets.count=0;
            body_asset_queue=body_asset_count=0;
        }
        return;
    }
    world_assets_finish();
    world_assets.queue=world_assets.count=0;
    redcap_count=redcap_loss=0;
    redcap_early_count=redcap_early_first_actor=0;
    native_rows=0;
    assembly_reset();
    world_drop();
    body_asset_queue=body_asset_count=0;
    if (!active || edit_depth) return;
    if (redcap_cache && view<4) body_asset_queue=receiver+WORLD_QUEUE;
    const u32 tick=word((void*)TICK);
    const int visit_profile=world_early_mode==MNM_WAE_CONTINUOUS && view==0;
    if (visit_profile) queue_profile_begin(receiver,tick);
    const int new_map=world_map_generation!=generation;
    const int capture=world_trace && (!world_assembly_trace || view==0) && tick>=world_first_tick &&
        world_count<world_frame_limit && world_attempts<world_frame_limit*4 &&
        (new_map || (world_tick!=tick && (!world_layout_trace || world_count-world_capture_base<MNM_WT_MAX_FRAMES)));
    const int plan=world_plan && view==0 && (plan_read(MNM_WP_READY)&MNM_WP_READY_BIT) &&
        plan_read(MNM_WP_STATE)==MNM_WP_IDLE &&
        (!world_automatic || (world_sources && __atomic_load_n(
            (u32*)(world_sources+MNM_TS_READY),__ATOMIC_ACQUIRE))) &&
        (!world_asset_plan || (published_light && assets_load(MNM_TA_READY) &&
                               assets_load(MNM_TA_GENERATION)==generation));
    const int assets=world_asset_mode && view==0 && assets_load(MNM_TS_READY);
    if (!capture && !plan && !assets) return;
    if (world_automatic) {
        const WorldPlanClock now=world_plan_clock();
        if (!now || !world_plan_time_left(now())) return;
    }
    Grid g;
    if (!grid(&g) || g.cells!=owned_cells || word((void*)(receiver+0x21))!=MAP ||
        word((void*)(receiver+0x31))!=view || !readable(viewport,16)) return;
    if (capture) {
        if (new_map) world_capture_base=world_count;
        world_map_generation=generation;
        world_tick=tick;
        ++world_attempts;
    }
    const u32 light_bytes=g.plane*((g.layers+1)/2), light=word((void*)WORLD_PUBLISHED_LIGHT);
    const u32 bag=word((void*)(receiver+0x2d));
    if (!readable(bag,16)) return;
    const u32 bag_header=word((void*)bag), table=word((void*)(bag+8)), images=word((void*)(bag+12));
    if (!readable(bag_header,16)) return;
    const u32 frame_count=word((void*)(bag_header+12));
    if (!frame_count || frame_count>4096 || !images || !readable(table,frame_count*4)) return;
    if (assets) {
        queue_profile_begin(receiver,tick);
        world_assets_begin(&g,receiver,receiver+WORLD_QUEUE,frame_count,table,images);
        world_shadow_begin(&g,receiver,viewport,tick,bag,frame_count,table,images,light);
    }
    if ((!capture && !plan) || !readable(light,light_bytes) ||
        (world_asset_plan && (world_assets.settings_changed || assets_load(MNM_TA_STATE)))) return;
    const int wants_reference=plan && !capture && (world_asset_plan || world_plan_map_mode==1 ||
        (world_plan_map_mode==2 && (((tick>>3)^(tick>>4))&1)));
    WorldPlanOverrides overrides={0};
    const u32 light_serial=wants_reference?publish_light(&g,tick,(const u8*)light):0;
    if (wants_reference && published_light)
        observe_light_publication(&g,tick,light_serial,(const u8*)light,MNM_PL_WORLD);
    const u32 light_payload=light_serial?MNM_WPR_LIGHT_REFERENCE_BYTES:light_bytes;
    const u32 reference=wants_reference?world_reference(&g,light_payload,
        world_plan+MNM_WP_HEADER+MNM_WT_HEADER+light_payload,
        plan_read(MNM_WP_READY)&MNM_WP_READY_SPARSE_FLAGS,&overrides):0;
    if ((world_automatic || world_asset_plan) && !reference) return;
    if (world_asset_plan && !light_serial) return;
    const u32 arm=reference?MNM_WPR_CACHED:wants_reference?MNM_WPR_FULL_FALLBACK:MNM_WPR_FULL;
    u8* packet;
    u32 map_bytes=0;
    if (reference) {
        packet=reference_header;
        zero(packet,MNM_WT_HEADER);
        put(packet+MNM_WPR_GENERATION,generation);
        put(packet+MNM_WPR_OVERRIDES,overrides.definitions);
        put(packet+MNM_WPR_SPARSE_FLAG_COUNT,overrides.flags);
    } else {
        const u32 count=grid_definition_count(&g,0), flag_bytes=(g.bytes/MNM_TH_CELL)*2;
        if (!count) return;
        map_bytes=grid_packet_size(&g,count,0);
        const u32 bound=MNM_WT_HEADER+map_bytes+light_bytes+(capture?(flag_bytes+
            MNM_WT_MAX_QUEUE*(2*MNM_WT_QUEUE_ROW+MNM_WT_BODY_ROW)+MNM_WT_TRAILER):0);
        if (bound>MNM_WT_MAX_RECORD) return;
        packet=HeapAlloc(GetProcessHeap(),8,bound);
        if (!packet) return;
        u8* map=packet+MNM_WT_HEADER;
        grid_payload(map,&g,count,0);
        copy(map,(const u8*)MNM_TH_MAGIC,8);
        put(map+8,MNM_TH_VERSION);
        put(map+MNM_TH_SIZE,map_bytes);
        put(map+MNM_TH_SEQUENCE,1);
        put(map+MNM_TH_GENERATION,generation);
        put(map+MNM_TH_KIND,MNM_TH_INITIALIZED);
        put(map+MNM_TH_TICK,tick);
        put(map+map_bytes-8,1);
        put(map+map_bytes-4,map_bytes);
        copy(map+map_bytes,(const u8*)light,light_bytes);
    }
    const int sparse=reference && overrides.sparse;
    const char* magic=sparse?MNM_WPR_SPARSE_MAGIC:
        reference?(light_serial?MNM_WPR_LIGHT_MAGIC:MNM_WPR_MAGIC):MNM_WT_MAGIC;
    copy(packet,(const u8*)magic,8);
    put(packet+8,sparse?MNM_WPR_SPARSE_VERSION:MNM_WT_VERSION);
    put(packet+MNM_WT_WORLD,capture?world_count+1:world_plan_turn+1);
    put(packet+MNM_WT_BUILD_ID,MNM_WT_BUILD);
    put(packet+MNM_WT_MAP_BYTES,map_bytes);
    put(packet+MNM_WT_LIGHT_BYTES,reference && light_serial?0:light_bytes);
    put(packet+MNM_WT_FLAG_COUNT,g.bytes/MNM_TH_CELL);
    put(packet+MNM_WT_MAP_REVISION,reference?reference:capture?world_count+1:world_plan_turn+1);
    world_camera(packet,receiver,viewport,frame_count);
    world_snapshot=(WorldSnapshot){.grid=g,.packet=packet,.receiver=receiver,.map_bytes=map_bytes,
        .light_bytes=light_bytes,.light_serial=reference?light_serial:0,.frame_count=frame_count,.sprite_table=table,.sprite_base=images,
        .traversing=1,.capture=capture};
    if (visit_profile && world_visit_forest()) {
        world_snapshot.visit_scope=1;
        if (plan && reference && world_visit_qualified(reference,live_scene_art(bag,frame_count))) {
            world_snapshot.visit_revision=reference;
            world_snapshot.visit_status=MNM_WQA_VISIT_NO_PLAN;
        } else world_snapshot.visit_status=MNM_WQA_VISIT_UNQUALIFIED;
    }
    const int visit_witness=world_snapshot.visit_revision && world_early_tick==tick &&
        world_early_path[0] && !world_early_done;
    if (world_shadow_can_assemble() && !world_shadow_forward() &&
        (!world_snapshot.visit_revision || visit_witness))
        world_shadow_begin(&g,receiver,viewport,tick,bag,frame_count,table,images,light);
    else world_layout_begin(&world_snapshot);
    if (plan) {
        if (!assets && !visit_profile) queue_profile_begin(receiver,tick);
        /* The view-zero caller has finished the viewport and light settings
         * here. Let original traversal begin while native prepares these rows. */
        const u32 previous_turn=world_plan_turn;
        world_plan_submit(&world_snapshot,reference,light,tick,arm);
        if (world_shadow_forward() && world_plan_turn!=previous_turn)
            world_shadow_begin(&g,receiver,viewport,tick,bag,frame_count,table,images,light);
        if (!world_asset_plan && !world_plan_wait_at_insertion) world_receive_plan(&world_snapshot);
    }
}

static u32 world_traverse(void* receiver,void* viewport,u32 original,u32 view) {
    const u32 incoming=GetLastError();
    const int profile_scene=queue_profile_scene_begin(view);
    const u32 scene_bytes=live_scene_publish((u32)receiver,(u32)viewport,view);
    queue_profile_scene_end(profile_scene,scene_bytes);
    const int producer_bypassed=live_scene_producer_bypass_begin((u32)receiver,view,scene_bytes);
    if (!producer_bypassed) world_begin((u32)receiver,(u32)viewport,view);
    u32 start[2];
    const int timed=queue_profile_phase_begin((u32)receiver+WORLD_QUEUE,start);
    SetLastError(incoming);
    u32 result=0u;
    if (producer_bypassed && live_scene_producer_bypass_direct_ready()) {
        live_scene_producer_bypass_run_direct((u32)receiver);
    } else {
        result=((Call1)original)(receiver,(u32)viewport);
    }
    const u32 outgoing=GetLastError();
    if (producer_bypassed) live_scene_producer_bypass_after_traversal((u32)receiver);
    queue_profile_phase_end(timed,start,MNM_WQA_PROFILE_TRAVERSAL);
    WorldSnapshot* frame=&world_snapshot;
    if ((frame->packet || frame->shadow_turn) && frame->receiver==(u32)receiver && GetCurrentThreadId()==owner) {
        frame->traversing=0;
        if (frame->shadow_turn && !frame->shadow_reuse_only) {
            Grid g;
            if (grid(&g) && same_grid(&g,&frame->grid)) world_shadow_flags(frame);
            else frame->refused=1;
        }
        if (frame->early_mode==MNM_WAE_HOST && frame->early_count!=frame->plan_count) world_early_fail();
        if (world_visit_committed(frame) && (frame->native_count!=frame->plan_count ||
            frame->visit_index!=world_visit_count() || frame->visit_rows!=world_visit_rows()))
            world_early_fail();
        if (frame->plan_count && frame->native_count!=frame->plan_count) plan_add(MNM_WP_REFUSED);
        if (frame->capture) {
            Grid g;
            if (grid(&g) && same_grid(&g,&frame->grid)) {
                u8* flags=frame->packet+MNM_WT_HEADER+frame->map_bytes+frame->light_bytes;
                for (u32 i=0; i<g.bytes/MNM_TH_CELL; ++i)
                    copy(flags+i*2,(const u8*)(g.cells+i*MNM_TH_CELL+8),2);
            } else frame->refused=1;
        }
    }
    SetLastError(outgoing);
    return result;
}
static u32 __attribute__((fastcall)) world_view0(void* r,void* ignored,void* v) {
    (void)ignored; return world_traverse(r,v,0x4f83f0,0);
}
static u32 __attribute__((fastcall)) world_view1(void* r,void* ignored,void* v) {
    (void)ignored; return world_traverse(r,v,0x4fbe00,1);
}
static u32 __attribute__((fastcall)) world_view2(void* r,void* ignored,void* v) {
    (void)ignored; return world_traverse(r,v,0x4fc3f0,2);
}
static u32 __attribute__((fastcall)) world_view3(void* r,void* ignored,void* v) {
    (void)ignored; return world_traverse(r,v,0x4fc930,3);
}

static u32 __attribute__((thiscall)) world_body(void* queue,u32 sprite,u32 x,u32 y,u32 z,
        u32 sx,u32 sy,u32 priority,u32 shade,u32 palette,u32 kind,u32 first,u32 cell,u32 prior,u32 special) {
    const u32 incoming=GetLastError();
    WorldSnapshot* frame=&world_snapshot;
    const int admitted=frame->packet && frame->traversing && kind==33 &&
                       (u32)queue==frame->receiver+WORLD_QUEUE && GetCurrentThreadId()==owner;
    if (admitted && frame->pending_plan.turn) world_receive_plan(frame);
    const int observe=admitted && frame->capture && !frame->refused;
    const u32 slot=observe?word((u8*)queue+8):0;
    u32 result;
    if (admitted && frame->early_mode>=MNM_WAE_HOST) world_early_fail();
    const int ordinary_plan=!world_early_mode || (world_early_mode==MNM_WAE_CONTINUOUS?
        !frame->visit_scope:world_early_done);
    if (admitted && ordinary_plan && world_native_append(frame,queue,sprite,x,y,z,sx,sy,priority,shade,palette,
                                       first,cell,prior,&result)) {
        SetLastError(incoming);
    } else {
        SetLastError(incoming);
        result=((Append)0x4ffd30)(queue,sprite,x,y,z,sx,sy,priority,shade,palette,kind,
                                 first,cell,prior,special);
        if (admitted && frame->early_mode==MNM_WAE_ORIGINAL) ++frame->early_count;
    }
    if (!observe) return result;
    const u32 outgoing=GetLastError();
    const u32 offset=cell-frame->grid.cells;
    if (result!=slot || word((u8*)queue+8)!=slot+1 || slot>=MNM_WT_MAX_QUEUE ||
        frame->body_count>=MNM_WT_MAX_QUEUE || offset>=frame->grid.bytes || offset%MNM_TH_CELL) {
        frame->refused=1;
    } else {
        const u32 view=word(frame->packet+MNM_WT_CAMERA);
        const u32 definition=half((void*)cell);
        const u32 frame_count=frame->frame_count;
        const u8* map=frame->packet+MNM_WT_HEADER;
        u32 frame_id=0;
        const int valid_definition=definition<word(map+MNM_TH_DEFINITIONS);
        if (valid_definition)
            frame_id=word((void*)(frame->grid.catalog+definition*CATALOG_STRIDE+0x84+view*4));
        if (frame_id>frame_count) frame_id=0;
        if (!valid_definition || frame_id==frame_count ||
            word((void*)(frame->sprite_table+frame_id*4))+frame->sprite_base!=sprite)
            frame->refused=1;
        else {
            if (world_assembly_trace) world_body_markers[frame->body_count]=(first&0xffff)|(prior<<16);
            u32* tag=world_tags[frame->body_count++];
            tag[0]=slot;
            tag[1]=offset/MNM_TH_CELL;
            tag[2]=frame_id;
        }
    }
    SetLastError(outgoing);
    return result;
}

static u32 world_token(u32 value) {
    if (!value) return 0;
    u32 slot=(value^(value>>16))*0x9e3779b1u & (WORLD_TOKEN_CAP-1);
    while (world_token_keys[slot] && world_token_keys[slot]!=value)
        slot=(slot+1)&(WORLD_TOKEN_CAP-1);
    if (!world_token_keys[slot]) {
        if (world_next_token>=WORLD_TOKEN_CAP-1) {
            world_snapshot.refused=1;
            return 0;
        }
        world_token_keys[slot]=value;
        world_token_ids[slot]=++world_next_token;
    }
    return world_token_ids[slot];
}
static void world_rows(u8* target,const u8* source,u32 count) {
    for (u32 i=0; i<count; ++i,target+=36,source+=36) {
        const u32 kind=word(source+24);
        for (u32 lane=0; lane<9; ++lane) {
            const u32 bits=word(source+lane*4);
            // Kind 9 overloads X and leaves Y untouched. The row tail is
            // untouched by the appender. Preserve equality in these lanes.
            const int opaque=lane==1 || lane==5 || lane==8 || (kind==9 && (lane==2 || lane==3));
            put(target+lane*4,opaque?world_token(bits):bits);
        }
    }
}
static int world_queue(u32 receiver,u32* base,u32* count) {
    if (!readable(receiver,24)) return 0;
    *base=word((void*)receiver);
    *count=word((void*)(receiver+8));
    return *count<=MNM_WT_MAX_QUEUE && *count<=word((void*)(receiver+12)) &&
           (!*count || readable(*base,*count*MNM_WT_QUEUE_ROW));
}
#include "world_assembly_shadow.h"
#include "world_layout_shadow.h"
#include "world_queue_live.h"
#include "world_queue_profile.h"
#include "world_queue_shadow.h"
#include "world_producer_guarded.h"

static u32 __attribute__((thiscall)) world_sort(void* queue) {
    if (wp_bypass.active && wp_bypass.queue==(u32)queue &&
        GetCurrentThreadId()==owner && word((void*)((u32)queue+8u))==0u)
        return 0;
    live_scene_before_sort((u32)queue);
    WorldSnapshot* frame=&world_snapshot;
    if (world_asset_mode && (u32)queue==world_assets.queue && GetCurrentThreadId()==owner) {
        const u32 incoming=GetLastError();
        u32 base,count;
        const u32 start=world_shadow_can_sort()?queue_cpu_time():0;
        const int request=frame->shadow_turn && world_queue((u32)queue,&base,&count) &&
                          world_shadow_before_sort(frame,base,count);
        const int bypassed=request && world_shadow_commit_sort(frame,base,count);
        if (request) world_drop();
        if (start) {
            const u32 done=queue_cpu_time();
            if (done) queue_add(MNM_WQ_CPU_100NS,done-start);
        }
        u32 sort_start[2],sort_end[2];
        const int measure_sort=!bypassed && queue_profile_owner==(u32)queue &&
            QueryPerformanceCounter(sort_start);
        SetLastError(incoming);
        const u32 result=bypassed?0:((Call0)0x4fff60)(queue);
        const u32 outgoing=GetLastError();
        const u32 sort_ticks=measure_sort && QueryPerformanceCounter(sort_end)?
            sort_end[0]-sort_start[0]:0;
        if (!world_queue((u32)queue,&world_assets.base,&world_assets.count)) world_assets.count=0;
        if (frame->shadow_turn) {
            world_shadow_sorted(frame,world_assets.base,world_assets.count);
            if (!assembly_queue) world_drop();
        }
        if (world_asset_plan && frame->pending_plan.turn) {
            u32 pickup[2];
            const int timed=queue_profile_phase_begin((u32)queue,pickup);
            world_asset_plan_pickup(frame,(u32)queue);
            queue_profile_phase_end(timed,pickup,MNM_WQA_PROFILE_PLAN_PICKUP);
        }
        queue_profile_sorted((u32)queue,world_assets.base,world_assets.count,request,bypassed,sort_ticks);
        SetLastError(outgoing);
        return result;
    }
    if ((!frame->packet || (u32)queue!=frame->receiver+WORLD_QUEUE) &&
        !(world_early_mode==MNM_WAE_CONTINUOUS && queue_profile_owner==(u32)queue))
        return ((Call0)0x4fff60)(queue);
    const u32 incoming=GetLastError();
    if (GetCurrentThreadId()!=owner) {
        SetLastError(incoming);
        return ((Call0)0x4fff60)(queue);
    }
    if (!frame->capture) {
        /* The paired fixture requests the original reverse visibility pass.
         * Its ordinary caller still clears the grid and applies all writes. */
        if (frame->early_mode && world_early_visibility_fixture &&
            (frame->early_mode!=MNM_WAE_CONTINUOUS || (frame->shadow_turn && frame->shadow_tick==world_early_tick)))
            put((void*)(MAP+0x66ca),1);
        u32 base,count;
        const u32 start=frame->shadow_turn?queue_cpu_time():0;
        const int observed=frame->shadow_turn && world_queue((u32)queue,&base,&count);
        const int reused=observed && world_shadow_reuse_order(frame,base,count);
        const int requested=reused || (observed && world_shadow_before_sort(frame,base,count));
        const int bypassed=reused ||
            (requested && !world_shadow_forward() && world_shadow_commit_sort(frame,base,count));
        if (requested && !reused) world_shadow_drop(frame);
        if (start) {
            const u32 done=queue_cpu_time();
            if (done) queue_add(MNM_WQ_CPU_100NS,done-start);
        }
        u32 sort_start[2],sort_end[2];
        const int measure_sort=!bypassed && queue_profile_owner==(u32)queue &&
            QueryPerformanceCounter(sort_start);
        SetLastError(incoming);
        const u32 result=bypassed?0:((Call0)0x4fff60)(queue);
        const u32 error=GetLastError();
        const u32 sort_ticks=measure_sort && QueryPerformanceCounter(sort_end)?
            sort_end[0]-sort_start[0]:0;
        // A complete plan enables the existing plan-backed raster stream.
        const int complete=!world_automatic || frame->native_count==frame->plan_count;
        if ((frame->native_count || frame->shadow_turn || queue_profile_owner==(u32)queue) &&
            world_queue((u32)queue,&base,&count)) {
            if (complete && frame->native_count) world_native_sorted((u32)queue,base,count,frame->native_count);
            if (!requested && frame->shadow_turn) world_shadow_sorted(frame,base,count);
            queue_profile_sorted((u32)queue,base,count,requested,bypassed,sort_ticks);
        } else {
            if (frame->early_mode==MNM_WAE_CONTINUOUS) world_early_fail();
            assembly_reset();
        }
        if (!assembly_queue && frame->early_mode!=MNM_WAE_CONTINUOUS) world_drop();
        SetLastError(error);
        return result;
    }
    Grid g;
    u32 base,count;
    u8* flags=frame->packet+MNM_WT_HEADER+frame->map_bytes+frame->light_bytes;
    u8* before=flags+frame->grid.bytes/MNM_TH_CELL*2;
    const int observe=!frame->refused && !frame->traversing && grid(&g) &&
                      same_grid(&g,&frame->grid) && world_queue((u32)queue,&base,&count);
    u32 layout_bytes=0;
    if (observe) {
        zero((u8*)world_token_keys,sizeof world_token_keys);
        world_next_token=0;
        world_rows(before,(const u8*)base,count);
        if (world_assembly_trace) assembly_begin(frame,base,count,before);
        if (world_layout_trace) layout_bytes=world_layout_encode(frame,before,base,count);
        world_pick(frame->packet+MNM_WT_PICK,frame->receiver);
    }
    const int candidate=observe && queue_prepare(frame,before,base,count,layout_bytes);
    const int bypassed=candidate && queue_cutover(base,count);
    SetLastError(incoming);
    const u32 result=bypassed?0:((Call0)0x4fff60)(queue);
    const u32 outgoing=GetLastError();
    u32 sorted_base,sorted_count;
    const int sorted_ok=world_queue((u32)queue,&sorted_base,&sorted_count);
    if (candidate && !bypassed) {
        if (sorted_ok && sorted_base==base && sorted_count==count) queue_observe_sort(base,count);
        else {queue_disabled=1; queue_add(MNM_WQ_MISMATCHED,1);}
    }
    if (frame->native_count && sorted_ok)
        world_native_sorted((u32)queue,sorted_base,sorted_count,frame->native_count);
    if (observe && sorted_ok && sorted_base==base && sorted_count==count) {
        u8* sorted=before+count*MNM_WT_QUEUE_ROW;
        u8* tags=sorted+count*MNM_WT_QUEUE_ROW;
        world_rows(sorted,(const u8*)sorted_base,count);
        for (u32 i=0; i<frame->body_count; ++i)
            for (u32 j=0; j<3; ++j) put(tags+i*MNM_WT_BODY_ROW+j*4,world_tags[i][j]);
        u8* end=tags+frame->body_count*MNM_WT_BODY_ROW;
        const u32 size=(u32)(end-frame->packet)+MNM_WT_TRAILER;
        put(frame->packet+MNM_WT_SIZE,size);
        put(frame->packet+MNM_WT_QUEUE_COUNT,count);
        put(frame->packet+MNM_WT_BODY_COUNT,frame->body_count);
        put(end,world_count+1);
        put(end+4,size);
        u32 written=0;
        if (!frame->refused) {
            if (!WriteFile(world_trace,frame->packet,size,&written,0) || written!=size)
                world_count=world_frame_limit;
            else {
                redcap_write(frame->packet,++world_count);
                if (layout_bytes && (!WriteFile(world_layout_trace,world_layout_packet,
                    layout_bytes,&written,0) || written!=layout_bytes))
                    world_frame_limit=world_count;
            }
        }
    }
    if (!assembly_queue) world_drop();
    SetLastError(outgoing);
    return result;
}

static int world_install(const char* path) {
    char selection[2];
    const int assembly=path && GetEnvironmentVariableA("MNM_LIVE_TERRAIN_WORLD_ASSEMBLY_SHADOW",
            selection,sizeof selection)==1 && selection[0]=='1';
    const int layout=assembly && GetEnvironmentVariableA("MNM_LIVE_TERRAIN_WORLD_LAYOUT_SHADOW",
            selection,sizeof selection)==1 && selection[0]=='1';
    static Site calls[]={
        {0x4fd112,0x4f83f0,(u32)world_view0,0},
        {0x4fd120,0x4fbe00,(u32)world_view1,0},
        {0x4fd12e,0x4fc3f0,(u32)world_view2,0},
        {0x4fd13c,0x4fc930,(u32)world_view3,0},
        {0x4fd3cc,0x4fff60,(u32)world_sort,0},
        {0x4f8bf0,0x4ffd30,(u32)world_body,0},
        {0x4f8d27,0x4ffd30,(u32)world_body,0},
        {0x4fd413,0x5015f0,(u32)assembly_visibility,0},
        {0x4fd4ab,0x5002a0,(u32)assembly_consumer,0},
        {0x4fd554,0x5002a0,(u32)assembly_consumer,0},
        {0x4f8741,0x4f8960,(u32)world_layout_visit,0},
        {0x4f87ce,0x4f8960,(u32)world_layout_visit,0},
    };
    /* The one-way route has no request or candidate to reconcile at append. */
    const int auto_shadow=(world_asset_mode && world_shadow_enabled()) || world_shadow_can_assemble();
    const int profile_only=queue_profile && !auto_shadow;
    const u32 skipped=world_asset_mode?((1u<<5)|(1u<<6)):0;
    const u32 count=sizeof(calls)/sizeof(calls[0])-
        (auto_shadow?0:profile_only?2:world_asset_mode?7:layout?0:assembly?2:5);
    u32 consumer=0x5002a0;
    if (auto_shadow || profile_only) {
        void* cadence=GetModuleHandleA("MnmEngineCadence.dll");
        u32 (*entry)(void)=cadence?(u32(*)(void))GetProcAddress(cadence,"EngineCadenceQueueEntryV1"):0;
        const u32 observed=entry?entry():0;
        if (observed) consumer=observed;
    }
    for (u32 i=0; i<count; ++i) {
        if (skipped & (1u<<i)) continue;
        const Site* call=calls+i;
        const u32 target=call->hook==(u32)assembly_consumer?consumer:call->original;
        if (!readable(call->address,5) || *(u8*)call->address!=0xe8 ||
            word((void*)(call->address+1))!=target-call->address-5) return 0;
    }
    HANDLE file=0, shadow=0, layout_file=0;
    if (path) {
        char first_tick[6];
        const u32 length=GetEnvironmentVariableA("MNM_LIVE_TERRAIN_WORLD_FIRST_TICK",first_tick,sizeof first_tick);
        if (length>=sizeof first_tick) return 0;
        for (u32 i=0;i<length;++i) {
            if (first_tick[i]<'0' || first_tick[i]>'9') return 0;
            world_first_tick=world_first_tick*10+(u32)(first_tick[i]-'0');
        }
        char flight_capture[2];
        if (GetEnvironmentVariableA("MNM_LIVE_TERRAIN_WORLD_FLIGHT_CAPTURE",flight_capture,
                                    sizeof flight_capture)==1 && flight_capture[0]=='1')
            world_frame_limit=MNM_OBS5_CAPTURE_FRAMES;
        file=CreateFileA(path,0x40000000,1,0,1,0x80,0);
        if (file==(HANDLE)-1) return 0;
        if (assembly) {
            shadow=world_observation_open(path,".assembly");
            if (!shadow) {CloseHandle(file); return 0;}
        }
    }
    if (layout) {
        layout_file=world_observation_open(path,".layout");
        if (!layout_file) {CloseHandle(file); CloseHandle(shadow); return 0;}
    }
    u32 prepared=0;
    for (;prepared<count;++prepared) {
        if (skipped & (1u<<prepared)) continue;
        if (!VirtualProtect((void*)calls[prepared].address,5,0x40,&calls[prepared].protection)) break;
    }
    const int early_installed=prepared==count && (!world_early_mode || world_early_install());
    if (early_installed) {
        assembly_consumer_entry=consumer;
        for (u32 i=0; i<count; ++i) {
            if (skipped & (1u<<i)) continue;
            const Site* call=calls+i;
            put((void*)(call->address+1),call->hook-call->address-5);
            FlushInstructionCache(GetCurrentProcess(),(void*)call->address,5);
        }
    }
    u32 unused;
    for (u32 i=prepared; i>0; --i) {
        if (skipped & (1u<<(i-1))) continue;
        VirtualProtect((void*)calls[i-1].address,5,calls[i-1].protection,&unused);
    }
    if (!early_installed) {
        if (file) CloseHandle(file);
        if (shadow) CloseHandle(shadow);
        if (layout_file) CloseHandle(layout_file);
        return 0;
    }
    world_trace=file;
    world_assembly_trace=shadow;
    world_layout_trace=layout_file;
    if (layout) world_frame_limit=MNM_WL_MAX_FRAMES;
    world_producer_bypass_install();
    return 1;
}
