/* A turn leases the private channel until the worker observes completion.
 * Only the guarded sorter mode waits, and only after original qualification. */
static u32 shadow_samples,shadow_generation,shadow_map_samples,shadow_tick;
static u32 shadow_layout_bytes;
static int shadow_refresh_order;

static int world_shadow_ready_order(void) {
    return queue_channel && word(queue_channel+MNM_WQ_MODE)==MNM_WQA_AUTO_READY;
}

static int world_shadow_forward(void) {
    return world_shadow_ready_order() ||
        (queue_channel && word(queue_channel+MNM_WQ_MODE)==MNM_WQA_AUTO_FORWARD);
}

static u32 world_shadow_request_limit(void) {
    return world_shadow_ready_order()?MNM_WQA_READY_REQUEST_LIMIT:MNM_WT_MAX_RECORD;
}

static int world_shadow_can_assemble(void) {
    return world_shadow_forward() ||
        (queue_channel && word(queue_channel+MNM_WQ_MODE)==MNM_WQA_AUTO_ASSEMBLE);
}

static int world_shadow_can_sort(void) {
    return world_shadow_can_assemble() ||
        (queue_channel && word(queue_channel+MNM_WQ_MODE)==MNM_WQA_AUTO_SORT);
}

static int world_shadow_enabled(void) {
    return world_shadow_can_sort() ||
        (queue_channel && word(queue_channel+MNM_WQ_MODE)==MNM_WQA_AUTO);
}

static void world_shadow_traffic(u32 bytes) {
    const u32 previous=queue_read(MNM_WQ_TRAFFIC);
    queue_write(MNM_WQ_TRAFFIC,bytes>~previous?0xffffffffu:previous+bytes);
}

static void world_shadow_drop(const WorldSnapshot* frame) {
    if (!frame->shadow_turn) return;
    const u32 state=queue_read(MNM_WQ_STATE);
    if (state!=MNM_WQA_INPUT && state!=MNM_WQA_SORT_INPUT) return;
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
    if (!world_shadow_enabled() || !published_light) return;
    if (!world_shadow_can_sort() && (shadow_samples==MNM_WQA_SAMPLES ||
        (generation==shadow_generation && (shadow_map_samples==MNM_WQA_MAP_SAMPLES || tick==shadow_tick)))) return;
    if (!queue_read(MNM_WQ_READY) || queue_read(MNM_WQ_STATE)!=MNM_WQ_IDLE) {
        if (world_shadow_can_sort()) queue_add(MNM_WQ_UNAVAILABLE,1);
        return;
    }
    u8* prefix=queue_channel+MNM_WQ_DATA;
    const u32 turn=queue_read(MNM_WQ_TURN)+1;
    const u32 art=live_scene_art(bag,frames);
    u32 revision,bytes;
    if (!art) return;
    if (world_shadow_forward()) {
        const u8* submitted=world_plan+MNM_WP_HEADER;
        if (!world_snapshot.light_serial ||
            word(submitted+MNM_WPR_LIGHT_SERIAL)!=world_snapshot.light_serial) return;
        revision=word(submitted+MNM_WT_MAP_REVISION);
        bytes=word(world_plan+MNM_WP_REQUEST_BYTES);
        const u32 flags=(grid->bytes/MNM_TH_CELL+3)/4;
        if (bytes>world_shadow_request_limit()-MNM_WQA_HEADER-flags) return;
        copy(prefix,submitted,bytes);
    } else {
        const u32 light_bytes=grid->plane*((grid->layers+1)/2);
        if (!readable(light,light_bytes)) return;
        u8* flags=prefix+MNM_WT_HEADER+MNM_WPR_LIGHT_REFERENCE_BYTES;
        WorldPlanOverrides overrides={0};
        revision=world_reference(grid,MNM_WPR_LIGHT_REFERENCE_BYTES,flags,1,&overrides);
        if (!revision) return;
        const u32 serial=publish_light(grid,tick,(const u8*)light);
        if (!serial) return;
        const u32 cells=grid->bytes/MNM_TH_CELL;
        bytes=MNM_WT_HEADER+MNM_WPR_LIGHT_REFERENCE_BYTES+
            (overrides.sparse?overrides.flags*MNM_WPR_SPARSE_FLAG_BYTES:cells*MNM_WPR_FLAG_BYTES)+
            overrides.definitions*MNM_WPR_OVERRIDE_BYTES;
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
    }
    put(prefix+MNM_WT_WORLD,turn);
    const u8* map=ring+MNM_THR_HEADER+((revision-1)%MNM_THR_SLOTS)*MNM_THR_STRIDE;
    if (!world_snapshot.packet)
        world_snapshot=(WorldSnapshot){.grid=*grid,.receiver=receiver,.frame_count=frames,
            .sprite_table=table,.sprite_base=images,.traversing=1};
    world_snapshot.shadow_turn=turn;
    world_snapshot.shadow_tick=tick;
    world_snapshot.definitions=word(map+MNM_TH_DEFINITIONS);
    const int reuse_only=world_shadow_ready_order() && !shadow_refresh_order &&
        queue_read(MNM_WQ_COMMIT) && world_shadow_qualified(prefix) &&
        word(queue_channel+MNM_WQA_READY_GENERATION)==generation &&
        word(queue_channel+MNM_WQA_READY_REVISION)==revision &&
        word(queue_channel+MNM_WQA_READY_ART)==art;
    world_snapshot.shadow_reuse_only=reuse_only;
    if (!reuse_only) world_layout_begin(&world_snapshot);
    if (!reuse_only && !world_layout_base) {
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
    if (world_shadow_forward()) put(queue_channel+MNM_WQA_PLAN_TURN,world_plan_turn);
    queue_add(MNM_WQ_REQUESTS,1);
    world_shadow_traffic(bytes);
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

/* Qualification binds to the original map generation and exact ring
 * revision. A new revision must supply its own original consumer witness. */
static int world_shadow_qualified(const u8* prefix) {
    return world_shadow_can_sort() && !queue_read(MNM_WQ_OBSERVATION_FAILED) &&
        queue_read(MNM_WQ_OBSERVED_MAP)==generation &&
        queue_read(MNM_WQA_QUALIFIED_REVISION)==word(prefix+MNM_WT_MAP_REVISION);
}

static int world_visit_forest(void) {
    static const u8 forest[]="Realms\\Celtic\\Forest";
    return same((const u8*)MAP_LABEL,forest,sizeof forest);
}

static int world_visit_qualified(u32 revision,u32 art) {
    /* IDLE releases the exact art and original consumer proof together. */
    return art && queue_read(MNM_WQ_READY) &&
        queue_read(MNM_WQ_STATE)==MNM_WQ_IDLE &&
        !queue_read(MNM_WQ_OBSERVATION_FAILED) &&
        queue_read(MNM_WQ_OBSERVED_MAP)==generation &&
        queue_read(MNM_WQA_QUALIFIED_REVISION)==revision && queue_read(MNM_WQA_QUALIFIED_ART)==art;
}

static int world_early_qualified(const WorldSnapshot* frame) {
    if (!frame->shadow_turn || !frame->light_serial || !queue_read(MNM_WQ_READY) ||
        (world_early_tick && frame->shadow_tick!=world_early_tick) ||
        (!frame->pending_plan.turn && !frame->plan_count) ||
        queue_read(MNM_WQ_STATE)!=MNM_WQA_INPUT ||
        !world_visit_forest()) return 0;
    const u8* prefix=queue_channel+MNM_WQ_DATA;
    const u32 revision=word(prefix+MNM_WT_MAP_REVISION);
    return world_shadow_qualified(prefix) && mnm_thr_committed(ring)==revision &&
        revision==word(frame->packet+MNM_WT_MAP_REVISION) &&
        same(prefix+MNM_WT_CAMERA,frame->packet+MNM_WT_CAMERA,MNM_WT_PICK-MNM_WT_CAMERA) &&
        frame->shadow_tick==word((const void*)TICK) &&
        frame->light_serial==word(prefix+MNM_WPR_LIGHT_SERIAL) &&
        frame->light_serial==__atomic_load_n(published_light+MNM_PL_SERIAL,__ATOMIC_ACQUIRE);
}

/* Sort compares only the exact signed depth vector in insertion order.
 * A match allows current raw rows, including current opaque lanes, to use
 * the previously assembled order. The owner holds INPUT throughout. */
static int world_shadow_reuse_order(const WorldSnapshot* frame,u32 base,u32 count) {
    if (!frame->shadow_reuse_only || queue_read(MNM_WQ_STATE)!=MNM_WQA_INPUT ||
        !queue_read(MNM_WQ_READY) || frame->refused || frame->traversing ||
        !frame->plan_count || frame->native_count!=frame->plan_count || !count) return 0;
    const u8* prefix=queue_channel+MNM_WQ_DATA;
    const u32 basis=queue_read(MNM_WQ_COMMIT);
    const u32 revision=word(prefix+MNM_WT_MAP_REVISION);
    if (!basis || basis>=frame->shadow_turn || word(queue_channel+MNM_WQ_COUNT)!=count ||
        word(queue_channel+MNM_WQA_READY_GENERATION)!=generation ||
        word(queue_channel+MNM_WQA_READY_REVISION)!=revision ||
        word(queue_channel+MNM_WQA_READY_ART)!=word(queue_channel+MNM_WQ_ART) ||
        !world_shadow_qualified(prefix) || mnm_thr_committed(ring)!=revision ||
        frame->shadow_tick!=word((const void*)TICK) ||
        frame->light_serial!=__atomic_load_n(published_light+MNM_PL_SERIAL,__ATOMIC_ACQUIRE) ||
        !queue_stage_permutation(base,count,queue_channel+MNM_WQA_READY_DEPTH)) return 0;
    copy((u8*)base,queue_candidate,count*MNM_WT_QUEUE_ROW);
    queue_add(MNM_WQ_BYPASSED,1);
    queue_write(MNM_WQ_STATE,MNM_WQA_REUSED);
    return 1;
}

static int world_shadow_before_sort(const WorldSnapshot* frame,u32 base,u32 count) {
    if (frame->shadow_reuse_only) {
        shadow_refresh_order=1;
        return 0;
    }
    if (frame->refused || frame->traversing || !count) return 0;
    u8* suffix=world_shadow_suffix();
    u8* before=suffix+MNM_WQA_HEADER+world_shadow_flag_bytes(frame);
    const int qualified=!frame->early_mode && !frame->visit_scope &&
        world_shadow_qualified(queue_channel+MNM_WQ_DATA);
    const int compact=qualified && world_shadow_can_assemble();
    const int forward=compact && world_shadow_forward();
    if (compact && (!frame->plan_count || frame->native_count!=frame->plan_count)) return 0;
    const u32 witness=forward?0:count*(compact?4:MNM_WT_QUEUE_ROW);
    const u32 reserve=qualified?witness:2*witness;
    const u32 fixed=(u32)(before-(queue_channel+MNM_WQ_DATA));
    if (fixed>world_shadow_request_limit()) return 0;
    const u32 room=world_shadow_request_limit()-fixed;
    if (reserve>room) return 0;
    zero((u8*)world_token_keys,sizeof world_token_keys);
    world_next_token=0;
    if (compact && !forward) {
        /* The recovered sorter reads only depth keys. The original short
         * witness validates the reconstructed key at every insertion slot. */
        for (u32 i=0;i<count;++i)
            put(before+i*4,word((const void*)(base+i*MNM_WT_QUEUE_ROW)));
    } else if (!forward) {
        world_rows(before,(const u8*)base,count);
    }
    shadow_layout_bytes=world_layout_encode(frame,compact?0:before,base,count);
    if (!shadow_layout_bytes || shadow_layout_bytes>room-reserve || frame->refused) {
        shadow_layout_bytes=0;
        return 0;
    }
    zero(suffix,MNM_WQA_HEADER);
    put(suffix+8,1);
    put(suffix+MNM_WQA_ROWS,count);
    put(suffix+MNM_WQA_LAYOUT_BYTES,shadow_layout_bytes);
    world_pick(suffix+MNM_WQA_PICK,frame->receiver);
    if (!qualified) {
        copy(suffix,(const u8*)MNM_WQA_MAGIC,8);
        assembly_begin(frame,base,count,before);
        return 0;
    }

    const u32 extent=(u32)(before-suffix)+witness+shadow_layout_bytes;
    if (extent+word(queue_channel+MNM_WQ_REQUEST_BYTES)>world_shadow_request_limit()) return 0;
    copy(suffix,(const u8*)(forward?MNM_WQA_FORWARD_MAGIC:compact?MNM_WQA_ASSEMBLE_MAGIC:MNM_WQA_SORT_MAGIC),8);
    copy(before+witness,world_layout_packet,shadow_layout_bytes);
    put(suffix+MNM_WQA_SIZE,extent);
    put(queue_channel+MNM_WQA_OBSERVATION_BYTES,extent);
    put(queue_channel+MNM_WQ_MOUSE_X,word((void*)(frame->receiver+0x91)));
    put(queue_channel+MNM_WQ_MOUSE_Y,word((void*)(frame->receiver+0x95)));
    world_shadow_traffic(extent);
    if (forward) {
        shadow_refresh_order=0;
        queue_write(MNM_WQ_STATE,MNM_WQA_FORWARD_INPUT);
    }
    return 1;
}

static int world_shadow_commit_sort(const WorldSnapshot* frame,u32 base,u32 count) {
    u32 frequency[2],start[2],now[2];
    if (!queue_read(MNM_WQ_READY) || !QueryPerformanceFrequency(frequency) ||
        frequency[1] || frequency[0]<1000000 || !QueryPerformanceCounter(start)) return 0;
    const u32 ticks_per_us=frequency[0]/1000000;
    const u32 budget=ticks_per_us*MNM_WQA_SORT_WAIT_US;
    queue_write(MNM_WQ_STATE,MNM_WQA_SORT_INPUT);
    do {
        if (!QueryPerformanceCounter(now)) return 0;
        if (now[0]-start[0]>=budget) break;
        if (queue_read(MNM_WQ_COMMIT)==frame->shadow_turn) break;
        if (!queue_read(MNM_WQ_READY)) break;
        Sleep(0);
    } while (1);
    const u32 elapsed=now[0]-start[0];
    queue_add(MNM_WQA_WAIT_US,elapsed/ticks_per_us);
    if (elapsed>=budget) {
        queue_add(MNM_WQ_TIMED_OUT,1);
        return 0;
    }
    if (queue_read(MNM_WQ_COMMIT)!=frame->shadow_turn || queue_read(MNM_WQ_COUNT)!=count) return 0;
    world_shadow_traffic(count*4);
    u32 current_base,current_count;
    const u8* prefix=queue_channel+MNM_WQ_DATA;
    if (!world_queue(frame->receiver+WORLD_QUEUE,&current_base,&current_count) ||
        current_base!=base || current_count!=count || !queue_stage_permutation(base,count,0) ||
        !queue_read(MNM_WQ_READY) || !world_shadow_qualified(prefix) ||
        word(queue_channel+MNM_WQ_GENERATION)!=generation ||
        frame->shadow_tick!=word((const void*)TICK) ||
        word(prefix+MNM_WT_MAP_REVISION)!=mnm_thr_committed(ring) ||
        word(prefix+MNM_WPR_LIGHT_SERIAL)!=__atomic_load_n(published_light+MNM_PL_SERIAL,__ATOMIC_ACQUIRE) ||
        !QueryPerformanceCounter(now) || now[0]-start[0]>=budget) return 0;

    /* This is the complete commit. The original visibility and consumer
     * follow through the caller with the same raw rows and original writes. */
    copy((u8*)base,queue_candidate,count*MNM_WT_QUEUE_ROW);
    queue_add(MNM_WQ_BYPASSED,1);
    queue_write(MNM_WQ_STATE,MNM_WQA_SORTED);
    return 1;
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
    if (prefix+extent+bytes>world_shadow_request_limit()) return;
    copy(suffix+extent,assembly,bytes);
    put(suffix+MNM_WQA_SIZE,extent+bytes);
    put(suffix+MNM_WQA_ASSEMBLY_BYTES,bytes);
    put(queue_channel+MNM_WQA_OBSERVATION_BYTES,extent+bytes);
    world_shadow_traffic(extent+bytes);
    if (frame->early_mode) {
        typedef u32 (WIN *ActiveWorld)(u32,u32*,u32);
        HANDLE scene=GetModuleHandleA("MnmScene.dll");
        ActiveWorld identity=scene?(ActiveWorld)GetProcAddress(scene,"SceneNextWorldFrameV1"):0;
        u32 header[MNM_WAE_HEADER/4]={0}, written;
        if (!identity || !identity(owner,header+MNM_WAE_RESIDENT_GENERATION/4,16)) world_early_fail();
        copy((u8*)header,(const u8*)MNM_WAE_MAGIC,8);
        header[MNM_WAE_ARM/4]=frame->early_mode;
        header[MNM_WAE_COUNT/4]=frame->early_count;
        header[MNM_WAE_PICKS/4]=frame->early_picks;
        header[MNM_WAE_BYPASSES/4]=frame->early_mode>=MNM_WAE_HOST?frame->early_count:0;
        header[MNM_WAE_TICK/4]=frame->shadow_tick;
        header[MNM_WAE_QUEUE_TURN/4]=frame->shadow_turn;
        header[MNM_WAE_PLAN_TURN/4]=world_plan_turn;
        header[MNM_WAE_PREFIX_BYTES/4]=prefix;
        header[MNM_WAE_OBSERVATION_BYTES/4]=extent+bytes;
        header[MNM_WAE_MAP_GENERATION/4]=generation;
        HANDLE out=CreateFileA(world_early_path,0x40000000,1,0,1,0x80,0);
        if (out==(HANDLE)-1) world_early_fail();
        const int okay=WriteFile(out,header,sizeof header,&written,0) && written==sizeof header &&
            WriteFile(out,queue_channel+MNM_WQ_DATA,prefix+extent+bytes,&written,0) &&
            written==prefix+extent+bytes;
        if (!CloseHandle(out) || !okay) world_early_fail();
        world_early_done=1;
    }
    queue_write(MNM_WQ_STATE,MNM_WQA_COMPLETE);
}
