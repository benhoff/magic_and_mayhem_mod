/* The owner samples a bounded number of complete view-zero Worlds. Host
 * work runs under a read lease. No phase waits on the engine thread. */
static u32 shadow_samples,shadow_generation,shadow_map_samples,shadow_tick;
static u32 shadow_layout_bytes;

static int world_shadow_enabled(void) {
    return queue_channel && word(queue_channel+MNM_WQ_MODE)==MNM_WQA_AUTO;
}

static void world_shadow_drop(const WorldSnapshot* frame) {
    if (!frame->shadow_turn) return;
    const u32 state=queue_read(MNM_WQ_STATE);
    if (state!=MNM_WQA_INPUT) return;
    queue_add(MNM_WQA_DROPPED,1);
    queue_write(MNM_WQ_STATE,MNM_WQA_DROP);
}

static u8* world_shadow_suffix(void) {
    return queue_channel+MNM_WQ_DATA+word(queue_channel+MNM_WQ_REQUEST_BYTES);
}

static u32 world_shadow_flag_bytes(const WorldSnapshot* frame) {
    return (frame->grid.bytes/MNM_TH_CELL+3)/4;
}

static void world_shadow_begin(const Grid* grid,u32 receiver,u32 viewport,u32 tick,
        u32 bag,u32 frames,u32 table,u32 images,u32 light) {
    if (!world_shadow_enabled() || !published_light || shadow_samples==MNM_WQA_SAMPLES ||
        (generation==shadow_generation && (shadow_map_samples==MNM_WQA_MAP_SAMPLES || tick==shadow_tick)) ||
        !queue_read(MNM_WQ_READY) || queue_read(MNM_WQ_STATE)!=MNM_WQ_IDLE) return;
    const u32 light_bytes=grid->plane*((grid->layers+1)/2);
    if (!readable(light,light_bytes)) return;
    u8* prefix=queue_channel+MNM_WQ_DATA;
    u8* flags=prefix+MNM_WT_HEADER+MNM_WPR_LIGHT_REFERENCE_BYTES;
    WorldPlanOverrides overrides={0};
    const u32 revision=world_reference(grid,MNM_WPR_LIGHT_REFERENCE_BYTES,flags,1,&overrides);
    if (!revision) return;
    const u32 serial=publish_light(grid,tick,(const u8*)light);
    const u32 art=live_scene_art(bag,frames);
    if (!serial || !art) return;
    const u32 cells=grid->bytes/MNM_TH_CELL;
    const u32 bytes=MNM_WT_HEADER+MNM_WPR_LIGHT_REFERENCE_BYTES+
        (overrides.sparse?overrides.flags*MNM_WPR_SPARSE_FLAG_BYTES:cells*MNM_WPR_FLAG_BYTES)+
        overrides.definitions*MNM_WPR_OVERRIDE_BYTES;
    const u32 turn=queue_read(MNM_WQ_TURN)+1;
    zero(prefix,MNM_WT_HEADER);
    copy(prefix,(const u8*)(overrides.sparse?MNM_WPR_SPARSE_MAGIC:MNM_WPR_LIGHT_MAGIC),8);
    put(prefix+8,overrides.sparse?MNM_WPR_SPARSE_VERSION:MNM_WT_VERSION);
    put(prefix+MNM_WT_SIZE,bytes);
    put(prefix+MNM_WT_WORLD,turn);
    put(prefix+MNM_WT_BUILD_ID,MNM_WT_BUILD);
    put(prefix+MNM_WT_FLAG_COUNT,cells);
    put(prefix+MNM_WT_MAP_REVISION,revision);
    put(prefix+MNM_WPR_GENERATION,generation);
    put(prefix+MNM_WPR_OVERRIDES,overrides.definitions);
    put(prefix+MNM_WPR_SPARSE_FLAG_COUNT,overrides.flags);
    put(prefix+MNM_WPR_LIGHT_SERIAL,serial);
    world_camera(prefix,receiver,viewport,frames);
    const u8* map=ring+MNM_THR_HEADER+((revision-1)%MNM_THR_SLOTS)*MNM_THR_STRIDE;
    world_snapshot=(WorldSnapshot){.grid=*grid,.receiver=receiver,.frame_count=frames,
        .sprite_table=table,.sprite_base=images,.traversing=1,.shadow_turn=turn,
        .shadow_tick=tick,.definitions=word(map+MNM_TH_DEFINITIONS)};
    world_layout_begin(&world_snapshot);
    if (!world_layout_base) {
        world_snapshot.shadow_turn=0;
        return;
    }
    if (generation!=shadow_generation) shadow_map_samples=0;
    shadow_generation=generation;
    shadow_tick=tick;
    ++shadow_map_samples;
    ++shadow_samples;
    shadow_layout_bytes=0;
    put(queue_channel+MNM_WQ_TURN,turn);
    put(queue_channel+MNM_WQ_REQUEST_BYTES,bytes);
    put(queue_channel+MNM_WQ_ART,art);
    put(queue_channel+MNM_WQ_GENERATION,generation);
    put(queue_channel+MNM_WQA_TICK,tick);
    queue_add(MNM_WQ_REQUESTS,1);
    queue_add(MNM_WQ_TRAFFIC,bytes);
    queue_write(MNM_WQ_STATE,MNM_WQA_INPUT);
}

static void world_shadow_flags(const WorldSnapshot* frame) {
    u8* flags=world_shadow_suffix()+MNM_WQA_HEADER;
    const u8* cell=(const u8*)frame->grid.cells;
    zero(flags,world_shadow_flag_bytes(frame));
    for (u32 i=0;i<frame->grid.bytes/MNM_TH_CELL;++i,cell+=MNM_TH_CELL) {
        const u32 live=half(cell+8);
        flags[i/4]|=(((live>>2)&1)|((live>>14)&2))<<(i%4*2);
    }
}

static void world_shadow_before_sort(const WorldSnapshot* frame,u32 base,u32 count) {
    if (frame->refused || frame->traversing || !count) return;
    u8* suffix=world_shadow_suffix();
    u8* before=suffix+MNM_WQA_HEADER+world_shadow_flag_bytes(frame);
    zero((u8*)world_token_keys,sizeof world_token_keys);
    world_next_token=0;
    world_rows(before,(const u8*)base,count);
    shadow_layout_bytes=world_layout_encode(frame,before,base,count);
    if (!shadow_layout_bytes || frame->refused) return;
    zero(suffix,MNM_WQA_HEADER);
    copy(suffix,(const u8*)MNM_WQA_MAGIC,8);
    put(suffix+8,1);
    put(suffix+MNM_WQA_ROWS,count);
    put(suffix+MNM_WQA_LAYOUT_BYTES,shadow_layout_bytes);
    world_pick(suffix+MNM_WQA_PICK,frame->receiver);
    assembly_begin(frame,base,count,before);
}

static void world_shadow_sorted(const WorldSnapshot* frame,u32 base,u32 count) {
    if (!shadow_layout_bytes || assembly_base!=base || assembly_count!=count || !assembly_queue) {
        assembly_reset();
        return;
    }
    u8* suffix=world_shadow_suffix();
    u8* after=suffix+MNM_WQA_HEADER+world_shadow_flag_bytes(frame)+count*MNM_WT_QUEUE_ROW;
    world_rows(after,(const u8*)base,count);
    copy(after+count*MNM_WT_QUEUE_ROW,world_layout_packet,shadow_layout_bytes);
}

/* Called at consumer entry after the original visibility pass and before any
 * draw. The worker compares the owned snapshots after this commit. */
static void world_shadow_finish(const WorldSnapshot* frame,const u8* assembly,u32 bytes) {
    if (!shadow_layout_bytes || frame->refused || !queue_read(MNM_WQ_READY)) return;
    u8* suffix=world_shadow_suffix();
    const u32 prefix=word(queue_channel+MNM_WQ_REQUEST_BYTES);
    const u32 extent=MNM_WQA_HEADER+world_shadow_flag_bytes(frame)+
        word(suffix+MNM_WQA_ROWS)*2*MNM_WT_QUEUE_ROW+shadow_layout_bytes;
    if (prefix+extent+bytes>MNM_WT_MAX_RECORD) return;
    copy(suffix+extent,assembly,bytes);
    put(suffix+MNM_WQA_SIZE,extent+bytes);
    put(suffix+MNM_WQA_ASSEMBLY_BYTES,bytes);
    put(queue_channel+MNM_WQA_OBSERVATION_BYTES,extent+bytes);
    queue_add(MNM_WQ_TRAFFIC,extent+bytes);
    queue_write(MNM_WQ_STATE,MNM_WQA_COMPLETE);
}
