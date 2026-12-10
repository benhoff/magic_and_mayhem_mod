/* Included by the pinned legacy World adapter. Queue pointers remain local. */
#include "../../protocols/include/mnm/world_terrain_plan_v1.h"
#include "../../protocols/include/mnm/world_terrain_plan_reference_v1.h"
#include "../../protocols/include/mnm/world_terrain_draws_v1.h"
#include "world_plan_budget.h"
#include "world_plan_overrides.h"
_Static_assert(MNM_TS_ROWS+MNM_WT_MAX_QUEUE*4==MNM_TS_DATA,"Terrain source plan row extent");

API u32 WIN GetTickCount(void);
API void WIN Sleep(u32);

typedef u32 (WIN *WorldPlanClock)(void);

static WorldPlanClock world_plan_clock(void) {
    /* The pinned pacer reads this IAT slot. The resident renderer can install
     * a more precise implementation with the same clock epoch. */
    return (WorldPlanClock)word((const void*)0x5c5164);
}

static u32 world_plan_time_left(u32 now) {
    return world_plan_wait_budget(now, word((const void*)0x6e8100),
                                  word((const void*)0x6dbe95));
}

#define WORLD_SIGNATURE_SLOTS 32768u
static u8* world_plan;
static u8* world_sources;
static u8* world_draws;
static u8* world_forward_draws;
#include "world_terrain_assets.h"
static u32 world_draw_stride;
static int world_asset_plan;
static u32 world_plan_turn, world_plan_generation, world_plan_reference;
static int world_automatic;
static int world_plan_wait_at_insertion;
static u32 world_plan_map_mode;
static u32 native_queue, native_base, native_rows;
static u32 native_sorted[MNM_WT_MAX_QUEUE], native_matches[MNM_WT_MAX_QUEUE];
static u32 native_sources[MNM_WT_MAX_QUEUE];
static u32 native_signatures[MNM_WT_MAX_QUEUE][7];
static u32 native_index[WORLD_SIGNATURE_SLOTS];

static u32* plan_atomic(u32 at) { return (u32*)(world_plan+at); }
static u32 plan_read(u32 at) { return __atomic_load_n(plan_atomic(at),__ATOMIC_ACQUIRE); }
static void plan_add(u32 at) { __atomic_add_fetch(plan_atomic(at),1,__ATOMIC_RELAXED); }
static void plan_store(u32 at,u32 value) { __atomic_store_n(plan_atomic(at),value,__ATOMIC_RELEASE); }

/* Compare view-0 art and capture changes against this exact map record. */
static u32 world_reference(const Grid* grid,u32 light_payload,u8* flags,
                           int sparse,WorldPlanOverrides* overrides) {
    const u32 committed=mnm_thr_committed(ring);
    if (!committed || committed!=sequence) return 0;
    const u8* record=ring+MNM_THR_HEADER+((committed-1)%MNM_THR_SLOTS)*MNM_THR_STRIDE;
    const u32 count=word(record+MNM_TH_DEFINITIONS), size=word(record+MNM_TH_SIZE);
    const u32 kind=word(record+MNM_TH_KIND), label_bytes=word(record+MNM_TH_LABEL_LENGTH);
    const u32 before=word(record+MNM_TH_BEFORE_BYTES);
    const u8* catalog=mnm_thr_catalog(ring,committed,grid->width,grid->height,grid->layers,count);
    if (!catalog || word(record+MNM_TH_GENERATION)!=generation ||
        (before!=(mnm_th_has_before(kind)?grid->bytes:0)) ||
        size!=grid_packet_size(grid,count,before!=0) ||
        label_bytes>MNM_TH_LABEL ||
        !same(record+MNM_TH_HEADER,(void*)MAP_LABEL,label_bytes) ||
        (label_bytes<MNM_TH_LABEL && *(const u8*)(MAP_LABEL+label_bytes)) ||
        !readable(grid->catalog,count*CATALOG_STRIDE)) return 0;
    const u32 cells=grid->bytes/MNM_TH_CELL;
    if (MNM_WT_HEADER+light_payload+cells*MNM_WPR_FLAG_BYTES+
        MNM_WPR_MAX_OVERRIDES*MNM_WPR_OVERRIDE_BYTES>MNM_WP_BYTES-MNM_WP_HEADER) return 0;
    for (u32 i=0;i<count;++i) {
        const u8* live=(const u8*)(grid->catalog+i*CATALOG_STRIDE);
        const u8* cached=catalog+i*MNM_TH_CATALOG;
        if (word(live+0x84)!=word(cached+32) || word(live+0xd0)!=word(cached+48) ||
            word(live+0xe0)!=word(cached+64)) return 0;
    }
    const u8* cached_cells=catalog+count*MNM_TH_CATALOG+before;
    if (!world_plan_collect_overrides((const u8*)grid->cells,cached_cells,cells,count,
            sparse,flags,overrides)) return 0;
    return committed;
}

static void world_plan_submit(WorldSnapshot* frame,u32 reference,u32 light,u32 tick,u32 arm) {
    if (!world_plan || !(plan_read(MNM_WP_READY)&MNM_WP_READY_BIT) ||
        plan_read(MNM_WP_STATE)!=MNM_WP_IDLE) return;
    if (world_plan_turn==0xffffffffu) {plan_store(MNM_WP_STATE,MNM_WP_RETIRED); return;}
    const WorldPlanClock now=world_automatic?world_plan_clock():GetTickCount;
    if (!now) return;
    u32 start=world_automatic?now():0;
    const u32 limit=world_automatic?world_plan_time_left(start):world_plan_turn==0?500:80;
    if (!limit) return;
    const u32 prefix=MNM_WT_HEADER+frame->map_bytes;
    const u32 light_payload=frame->light_serial?MNM_WPR_LIGHT_REFERENCE_BYTES:frame->light_bytes;
    const u32 flag_bytes=word(frame->packet+8)==MNM_WPR_SPARSE_VERSION
        ? word(frame->packet+MNM_WPR_SPARSE_FLAG_COUNT)*MNM_WPR_SPARSE_FLAG_BYTES
        : frame->grid.bytes/MNM_TH_CELL*MNM_WPR_FLAG_BYTES;
    const u32 bytes=prefix+light_payload+
                    (reference?flag_bytes+
                        word(frame->packet+MNM_WPR_OVERRIDES)*MNM_WPR_OVERRIDE_BYTES:0);
    u8* request=world_plan+MNM_WP_HEADER;
    if (reference) {
        copy(request,frame->packet,MNM_WT_HEADER);
        if (frame->light_serial) put(request+MNM_WPR_LIGHT_SERIAL,frame->light_serial);
        else copy(request+MNM_WT_HEADER,(const u8*)light,frame->light_bytes);
    } else copy(request,frame->packet,bytes);
    put(request+MNM_WT_SIZE,bytes);
    if (reference && bytes<=MNM_WPV_OFFSET-MNM_WP_HEADER &&
        (frame->visit_revision || (world_early_mode==MNM_WAE_VISIT && !world_early_done &&
                                   (!world_early_tick || tick==world_early_tick))))
        arm|=MNM_WPV_REQUEST_V1;
    if (world_automatic && (u32)(now()-start)>=limit) return;
    put(world_plan+MNM_WP_TURN,++world_plan_turn);
    put(world_plan+MNM_WP_REQUEST_BYTES,bytes);
    put(world_plan+MNM_WPR_TICK,tick);
    put(world_plan+MNM_WPR_ARM,arm);
    if (!world_asset_plan && world_sources && __atomic_load_n((u32*)(world_sources+MNM_TS_READY),__ATOMIC_ACQUIRE)) {
        world_source_settings();
        put(world_sources+MNM_TS_REQUEST,world_plan_turn);
    }
    plan_store(MNM_WP_STATE,MNM_WP_REQUEST);
    if (world_asset_plan) {
        frame->pending_plan=(PendingWorldPlan){.turn=world_plan_turn,.reference=reference};
        return;
    }
    if (world_automatic && (world_plan_generation!=generation ||
        (reference && reference!=world_plan_reference))) {
        /* Warm the native map and assets off the critical path. Traversal and
         * sorting keep their original route until a new World requests a
         * fresh, fully synchronized plan. */
        world_plan_generation=generation;
        world_plan_reference=reference;
        return;
    }
    frame->pending_plan=(PendingWorldPlan){world_plan_turn,reference,
                                          world_automatic?start:now(),limit};
}

static void world_plan_receive(WorldSnapshot* frame) {
    const PendingWorldPlan pending=frame->pending_plan;
    frame->pending_plan.turn=0;
    if (!pending.turn || pending.turn!=world_plan_turn ||
        word(world_plan+MNM_WPR_TICK)!=word((void*)TICK)) return;
    const WorldPlanClock now=world_automatic?world_plan_clock():GetTickCount;
    if (!now) return;
    while (plan_read(MNM_WP_STATE)==MNM_WP_REQUEST) {
        if (!(plan_read(MNM_WP_READY)&MNM_WP_READY_BIT)) {
            plan_add(MNM_WP_TIMED_OUT);
            plan_store(MNM_WP_STATE,MNM_WP_RETIRED);
            return;
        }
        if ((u32)(now()-pending.start)>=pending.budget) {
            plan_add(MNM_WP_TIMED_OUT);
            /* Leave the in-flight bytes alone. A later World can reclaim the
             * reply, but this traversal must use its original appender. */
            if (!world_automatic) plan_store(MNM_WP_STATE,MNM_WP_RETIRED);
            return;
        }
        Sleep(1);
    }
    if (plan_read(MNM_WP_STATE)!=MNM_WP_REPLY) return;
    if (world_automatic && (u32)(now()-pending.start)>=pending.budget) {
        plan_add(MNM_WP_TIMED_OUT);
        return;
    }
    const u32 count=word(world_plan+MNM_WP_COUNT);
    if (word(world_plan+MNM_WP_COMMIT)!=pending.turn || count>MNM_WT_MAX_QUEUE ||
        (pending.reference && mnm_thr_committed(ring)!=pending.reference)) {
        plan_add(MNM_WP_REFUSED);
        plan_store(MNM_WP_STATE,MNM_WP_RETIRED);
        return;
    }
    if (world_draw_stride==MNM_TD_PLAN_ROW_BYTES &&
        (__atomic_load_n((u32*)(world_draws+MNM_TD_TURN),__ATOMIC_ACQUIRE)!=pending.turn ||
         word(world_draws+MNM_TD_COUNT)!=count)) return;
    frame->plan_count=count;
    if (!count) plan_add(MNM_WP_REFUSED);
}

/* Install only the caller-owned row. The physical slot's last DWORD stays in place. */
static void world_write_terrain_row(void* queue,u32 target,u32 slot,const u32 fields[7],u32 markers) {
    for (u32 i=0;i<7;++i) put((u8*)target+i*4,fields[i]);
    put((u8*)target+28,markers);
    put((void*)0x6e8db0,word((void*)0x6e8db0)+1);
    put((u8*)queue+4,target+MNM_WT_QUEUE_ROW);
    put((u8*)queue+8,slot+1);
}

static int world_native_append(WorldSnapshot* frame,void* queue,u32 sprite,u32 x,u32 y,u32 z,
                               u32 sx,u32 sy,u32 priority,u32 shade,u32 palette,u32 first,
                               u32 cell,u32 prior,u32* result) {
    if (!frame->plan_count) return 0;
    const u32 number=frame->native_count, offset=cell-frame->grid.cells;
    if (number>=frame->plan_count || offset>=frame->grid.bytes || offset%MNM_TH_CELL)
        goto refuse;
    const u32 ordinal=offset/MNM_TH_CELL;
    const int plan_reference=world_draw_stride==MNM_TD_PLAN_ROW_BYTES;
    const u8* row=plan_reference?world_draws+MNM_TD_ROWS+number*MNM_TD_PLAN_ROW_BYTES:
                                world_plan+MNM_WP_HEADER+number*MNM_WP_ROW;
    u32 art,key,packed,source=0;
    if (plan_reference) {
        /* The PE32 producer still owns the compatibility row and picking.
         * Reconcile its original arguments with the shared renderer plan. */
        if ((i32)z<0 || word((u8*)queue+20)!=0 || word(row+MNM_TD_PLAN_CELL)!=ordinal ||
            word(row+4)!=sx || word(row+8)!=sy)
            goto refuse;
        const u32 height=z>=500?(u32)((i32)(z*82u)/100):word((const void*)(0x6e818cu+z*4));
        key=x+y+height+priority;
        if (word(row+MNM_TD_PLAN_KEY)!=key) goto refuse;
        art=word(row+MNM_TD_PLAN_FRAME);
        packed=word(row+MNM_TD_PLAN_STYLE);
        source=word(row);
    } else {
        if (word(row)!=ordinal || word(row+24)!=x || word(row+28)!=y ||
            word(row+32)!=z || word(row+36)!=priority || word(row+12)!=sx || word(row+16)!=sy)
            goto refuse;
        art=word(row+4);
        key=word(row+8);
        packed=word(row+20);
        if (world_sources && word(world_sources+MNM_TS_REPLY)==world_plan_turn)
            source=word(world_sources+MNM_TS_ROWS+number*4);
    }
    const int quantum=(int)word(frame->packet+MNM_WT_LIGHTING+4);
    const int raw=(short)shade;
    if (art>=frame->frame_count || word((void*)(frame->sprite_table+art*4))+frame->sprite_base!=sprite ||
        (packed>>16)!=(palette&0xffff) || quantum<=0 ||
        (short)packed!=(raw==-127?raw:raw/quantum*quantum))
        goto refuse;
    const u32 slot=word((u8*)queue+8);
    const u32 target=word((u8*)queue+4);
    if (slot>=word((u8*)queue+12) || slot>=MNM_WT_MAX_QUEUE ||
        target!=word(queue)+slot*MNM_WT_QUEUE_ROW)
        goto refuse;
    native_sources[number]=source;
    u32* signature=native_signatures[number];
    signature[0]=key; signature[1]=sprite;
    signature[2]=sx; signature[3]=sy;
    signature[4]=packed; signature[5]=cell; signature[6]=33;
    /* Only the original caller's compatibility row is written here.
     * Its entire body payload (depth, anchors, shade, palette, frame)
     * comes from the native plan. The previous physical tail stays put. */
    world_write_terrain_row(queue,target,slot,signature,(first&0xffff)|(prior<<16));
    if (!number && frame->light_serial)
        MnmPublishedLightUsedV1(MNM_PL_WORLD,frame->light_serial,frame->light_bytes-MNM_WPR_LIGHT_REFERENCE_BYTES);
    frame->native_count=number+1;
    *result=slot;
    plan_add(MNM_WP_APPENDED);
    return 1;

refuse:
    frame->plan_count=0;
    plan_add(MNM_WP_REFUSED);
    return 0;
}

static u32 world_signature(const void* row) {
    u32 hash=2166136261u;
    for (u32 i=0;i<7;++i) hash=(hash^word((const u8*)row+i*4))*16777619u;
    return hash&(WORLD_SIGNATURE_SLOTS-1);
}

static void world_native_sorted(u32 queue,u32 base,u32 count,u32 bodies) {
    if (!bodies) return;
    zero((u8*)native_index,sizeof native_index);
    zero((u8*)native_matches,bodies*sizeof(u32));
    zero((u8*)native_sorted,count*sizeof(u32));
    for (u32 i=0;i<bodies;++i) {
        const u32* body=native_signatures[i];
        u32 slot=world_signature(body);
        while (native_index[slot]) {
            if (same((const u8*)body,(const u8*)native_signatures[native_index[slot]-1],28)) break;
            slot=(slot+1)&(WORLD_SIGNATURE_SLOTS-1);
        }
        if (native_index[slot]) native_matches[native_index[slot]-1]=2;
        else native_index[slot]=i+1;
    }
    for (u32 i=0;i<count;++i) {
        const u8* row=(const u8*)base+i*MNM_WT_QUEUE_ROW;
        if (word(row+24)!=33) continue;
        u32 slot=world_signature(row);
        while (native_index[slot]) {
            const u32 id=native_index[slot];
            if (same(row,(const u8*)native_signatures[id-1],28)) {
                native_sorted[i]=id;
                ++native_matches[id-1];
                break;
            }
            slot=(slot+1)&(WORLD_SIGNATURE_SLOTS-1);
        }
    }
    if (world_forward_draws) {
        u8* slots=world_forward_draws+MNM_TF_GUEST_SLOTS;
        zero(slots,bodies*4);
        for (u32 i=0;i<count;++i) {
            const u32 id=native_sorted[i];
            if (id && native_matches[id-1]==1) put(slots+(id-1)*4,i+1);
        }
        put(world_forward_draws+MNM_TF_GUEST_ROWS,count);
        __atomic_store_n((u32*)world_forward_draws,world_plan_turn,__ATOMIC_RELEASE);
    }
    native_queue=queue;
    native_base=base;
    native_rows=count;
}

/* ESI at the checked direct-world raster continuation identifies the actual
 * legacy row. Identical child/body rows are deliberately left on the normal
 * route. Scene passes its already-checked World owner. */
static u32 world_native_row(u32 thread,u32 queue,u32 row,u32 sprite) {
    const u32 delta=row-native_base;
    if (!world_plan || thread!=owner || queue!=native_queue || !native_rows ||
        delta%MNM_WT_QUEUE_ROW || delta/MNM_WT_QUEUE_ROW>=native_rows) return 0;
    const u32 id=native_sorted[delta/MNM_WT_QUEUE_ROW];
    if (!id || native_matches[id-1]!=1 || word((void*)(row+24))!=33 ||
        word((void*)(row+4))!=sprite) return 0;
    return id;
}

/* The fallback decision is made once, after the original sort and before
 * any draw from this World. Never wait on REQUEST and never bind an older turn. */
static void world_asset_plan_pickup(WorldSnapshot* frame,u32 queue) {
    const PendingWorldPlan pending=frame->pending_plan;
    frame->pending_plan.turn=0;
    if (!pending.turn || !world_assets.count) return;
    if (plan_read(MNM_WP_STATE)!=MNM_WP_REPLY) {
        plan_add(MNM_WP_TIMED_OUT);
        return;
    }
    const u32 count=word(world_plan+MNM_WP_COUNT);
    const u8* request=world_plan+MNM_WP_HEADER;
    if (!count || count>MNM_TD_MAX_ROWS || pending.turn!=world_plan_turn ||
        word(world_plan+MNM_WP_COMMIT)!=pending.turn ||
        word(world_draws+MNM_TD_TURN)!=pending.turn ||
        word(world_draws+MNM_TD_COUNT)!=count ||
        word(request+MNM_WPR_GENERATION)!=generation ||
        assets_load(MNM_TA_GENERATION)!=generation ||
        word(world_plan+MNM_WPR_TICK)!=word((const void*)TICK) ||
        mnm_thr_committed(ring)!=pending.reference ||
        !frame->light_serial ||
        frame->light_serial!=__atomic_load_n(published_light+MNM_PL_SERIAL,__ATOMIC_ACQUIRE))
        goto refuse;
    for (u32 i=0;i<count;++i) {
        const u8* body=world_draws+MNM_TD_ROWS+i*MNM_TD_PLAN_ROW_BYTES;
        const u32 art=word(body+MNM_TD_PLAN_FRAME), cell=word(body+MNM_TD_PLAN_CELL);
        if (art>=world_assets.frame_count || cell>=world_assets.grid.bytes/MNM_TH_CELL) goto refuse;
        u32* row=native_signatures[i];
        row[0]=word(body+MNM_TD_PLAN_KEY);
        row[1]=world_assets.sprite_base+word((const void*)(world_assets.sprite_table+art*4));
        row[2]=word(body+4);
        row[3]=word(body+8);
        row[4]=word(body+MNM_TD_PLAN_STYLE);
        row[5]=world_assets.grid.cells+cell*MNM_TH_CELL;
        row[6]=33;
        native_sources[i]=word(body);
    }
    world_native_sorted(queue,world_assets.base,world_assets.count,count);
    for (u32 i=0;i<count;++i) {
        if (native_matches[i]!=1) goto refuse;
    }
    u32 rank=0;
    for (u32 i=0;i<native_rows;++i) {
        const u32 id=native_sorted[i];
        if (!id) continue;
        put(world_draws+MNM_TD_ORDER+rank*4,id);
        put(world_draws+MNM_TD_RANK+(id-1)*4,++rank);
    }
    MnmPublishedLightUsedV1(MNM_PL_WORLD,frame->light_serial,frame->light_bytes-MNM_WPR_LIGHT_REFERENCE_BYTES);
    return;
refuse:
    native_rows=0;
    plan_add(MNM_WP_REFUSED);
}

__declspec(dllexport) int MnmTerrainNativeRow(u32 thread,u32 queue,u32 row,u32 sprite,u32 reused) {
    if (world_asset_mode && !world_asset_plan) return world_asset_row(thread,queue,row,sprite);
    if (!world_native_row(thread,queue,row,sprite))
        return world_asset_mode && world_asset_row(thread,queue,row,sprite);
    if (reused) plan_add(MNM_WP_REFERENCED);
    if (reused==MNM_TS_ACCEPT_PREPARED && world_sources)
        __atomic_add_fetch((u32*)(world_sources+MNM_TS_PREPARED_DRAWS),1,__ATOMIC_RELAXED);
    return 1;
}

static const u8* world_native_source(u32 thread,u32 queue,u32 row,u32 sprite,
        u32 nonce_low,u32 nonce_high,u32 style,u32* handle,u32 placement[4]) {
    if (!world_sources || word(world_sources+MNM_TS_NONCE)!=nonce_low ||
        word(world_sources+MNM_TS_NONCE+4)!=nonce_high) return 0;
    u32 at=0, id=0, cell=0;
    int clipped=0, refreshed=0;
    const u8* native=0;
    if (!world_asset_mode || world_asset_plan) id=world_native_row(thread,queue,row,sprite);
    if (world_asset_mode && !id) {
        if (!world_asset_row(thread,queue,row,sprite)) return 0;
        at=world_asset_handle(row,style,sprite,&cell);
    } else {
        if (!id) return 0;
        if (world_asset_plan && (style==MNM_TD_BLACK_STYLE || (style>>16)<2)) return 0;
        refreshed=style!=MNM_TD_BLACK_STYLE && (style&MNM_TS_BLUE_STYLE);
        if (refreshed && (world_draw_stride!=MNM_TD_PLAN_ROW_BYTES ||
                         ((style&~MNM_TS_BLUE_STYLE)>>16)!=3 ||
                         (style&0xffff)==MNM_TD_BLACK_SHADE)) return 0;
        clipped=world_draw_stride==MNM_TD_PLAN_ROW_BYTES && (style>>16)<2;
        if (world_draws && __atomic_load_n((u32*)(world_draws+MNM_TD_TURN),__ATOMIC_ACQUIRE)==world_plan_turn) {
            const u32 count=word(world_draws+MNM_TD_COUNT);
            if (count<=MNM_TD_MAX_ROWS && id<=count)
                native=world_draws+MNM_TD_ROWS+(id-1)*world_draw_stride;
        }
        if (clipped || refreshed) {
            if (!native) return 0;
            const u32 row_style=word(native+MNM_TD_PLAN_STYLE);
            if (clipped ? (row_style&0xffff)!=MNM_TD_BLACK_SHADE
                        : row_style!=((1u<<16)|(style&0xffff))) return 0;
        }
        at=clipped || refreshed?word(native+MNM_TD_PLAN_CLIPPED):native_sources[id-1];
    }
    const u32 used=__atomic_load_n((u32*)(world_sources+MNM_TS_USED),__ATOMIC_ACQUIRE);
    if (at<MNM_TS_DATA || (at&3) || used>MNM_TS_BYTES || at>used || used-at<MNM_TS_ENTRY) return 0;
    const u8* entry=world_sources+at;
    const u32 size=word(entry);
    if (size<40 || size>MNM_TS_FRAME_MAX || size+MNM_TS_PALETTE>used-at-MNM_TS_ENTRY ||
        word(entry+12)!=style) return 0;
    const u32 rows=word(entry+MNM_TS_PREPARED_ROWS);
    if (rows && (rows>MNM_TS_MAX_ROWS || rows!=word(entry+MNM_TS_ENTRY+8) ||
        rows*MNM_TS_RUN_BYTES>used-at-MNM_TS_ENTRY-size-MNM_TS_PALETTE)) return 0;
    *handle=at;
    if (placement && world_asset_mode && !id) {
        placement[0]=0;
        placement[1]=cell;
        placement[2]=world_assets.extent;
        placement[3]=world_assets.start;
    } else if (placement && native && (clipped || refreshed || word(native)==at)) {
        placement[0]=world_plan_turn;
        placement[1]=id;
        placement[2]=word(native+4);
        placement[3]=word(native+8);
    }
    return entry;
}

__declspec(dllexport) const u8* MnmTerrainNativeSource(u32 thread,u32 queue,u32 row,u32 sprite,
        u32 nonce_low,u32 nonce_high,u32 style,u32* handle) {
    return world_native_source(thread,queue,row,sprite,nonce_low,nonce_high,style,handle,0);
}

__declspec(dllexport) const u8* MnmTerrainNativeSourceV2(u32 thread,u32 queue,u32 row,u32 sprite,
        u32 nonce_low,u32 nonce_high,u32 style,u32* handle,u32 placement[4]) {
    return world_native_source(thread,queue,row,sprite,nonce_low,nonce_high,style,handle,placement);
}

static int world_draws_assembled;

/* The scene bridge asks only after the existing V2 source/row checks. */
__declspec(dllexport) u32 MnmTerrainNativeRankV1(u32 turn,u32 id) {
    if (!world_draws_assembled || !turn || turn!=world_plan_turn ||
        __atomic_load_n((u32*)(world_draws+MNM_TD_TURN),__ATOMIC_ACQUIRE)!=turn)
        return 0;
    const u32 count=word(world_draws+MNM_TD_COUNT);
    if (!id || id>count || count>MNM_TD_MAX_ROWS) return 0;
    const u32 rank=word(world_draws+MNM_TD_RANK+(id-1)*4);
    return rank && rank<=count && word(world_draws+MNM_TD_ORDER+(rank-1)*4)==id?rank:0;
}

static void world_open_sources(const char* path) {
    HANDLE file=CreateFileA(path,0xc0000000,3,0,3,0x80,0);
    if (file==(HANDLE)-1) return;
    const u32 size=GetFileSize(file,0);
    const int forward=size==MNM_TD_FORWARD_BYTES;
    const int assembled=forward || size==MNM_TD_ASSEMBLED_BYTES;
    const int ready=size==MNM_TA_PLAN_BYTES;
    const int plan_reference=assembled || size==MNM_TD_PLAN_BYTES;
    const int asset_reference=ready || size==MNM_TA_BYTES;
    HANDLE mapping=(size==MNM_TS_BYTES || size==MNM_TD_BYTES || plan_reference || asset_reference)
        ?CreateFileMappingA(file,0,4,0,0,0):0;
    CloseHandle(file);
    if (!mapping) return;
    u8* channel=MapViewOfFile(mapping,2,0,0,size);
    CloseHandle(mapping);
    if (!channel) return;
    if (!same(channel,(const u8*)MNM_TS_MAGIC,8) || word(channel+8)!=size ||
        (asset_reference && !same(channel+MNM_TS_BYTES,(const u8*)MNM_TA_MAGIC,8)) ||
        (ready && !same(channel+MNM_TA_PLAN_OFFSET,(const u8*)MNM_TA_PLAN_MAGIC,8)) ||
        ((size==MNM_TD_BYTES || plan_reference) && !same(channel+MNM_TD_OFFSET,
             (const u8*)(forward?MNM_TD_FORWARD_MAGIC:assembled?MNM_TD_ASSEMBLED_MAGIC:
                            plan_reference?MNM_TD_PLAN_MAGIC:MNM_TD_MAGIC),8))) {
        UnmapViewOfFile(channel);
        return;
    }
    world_sources=channel;
    world_asset_mode=asset_reference;
    world_asset_plan=ready;
    world_draws_assembled=assembled || ready;
    if (forward) world_forward_draws=channel+MNM_TF_OFFSET;
    if (size==MNM_TD_BYTES || plan_reference || ready) {
        world_draws=channel+(ready?MNM_TA_PLAN_OFFSET:MNM_TD_OFFSET);
        world_draw_stride=(plan_reference || ready)?MNM_TD_PLAN_ROW_BYTES:MNM_TD_ROW_BYTES;
    }
}

static int world_open_plan(const char* path) {
    HANDLE file=CreateFileA(path,0xc0000000,3,0,3,0x80,0);
    if (file==(HANDLE)-1) return 0;
    HANDLE mapping=GetFileSize(file,0)==MNM_WP_BYTES?CreateFileMappingA(file,0,4,0,0,0):0;
    CloseHandle(file);
    if (!mapping) return 0;
    u8* channel=MapViewOfFile(mapping,2,0,0,MNM_WP_BYTES);
    CloseHandle(mapping);
    if (!channel) return 0;
    if (!same(channel,(const u8*)MNM_WP_MAGIC,8) || word(channel+8)!=MNM_WP_BYTES ||
        word(channel+MNM_WP_STATE) || word(channel+MNM_WP_TURN)) {
        UnmapViewOfFile(channel);
        return 0;
    }
    world_plan=channel;
    return 1;
}

static void world_close_plan(void) {
    if (world_plan) {
        plan_store(MNM_WP_STATE,MNM_WP_RETIRED);
        UnmapViewOfFile(world_plan);
        world_plan=0;
    }
    if (world_sources) {
        UnmapViewOfFile(world_sources);
        world_sources=0;
        world_draws=0;
        world_asset_mode=world_asset_plan=0;
    }
}
