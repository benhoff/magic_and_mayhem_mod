/* Included by the bounded view-zero observer. */
typedef struct WorldLayoutVisit {
    u32 cell, begin, end;
} WorldLayoutVisit;

static u8* world_layout_packet;
static u32 world_layout_base, world_layout_capacity, world_layout_count;
static u32 world_layout_tails[MNM_WT_MAX_QUEUE];
static WorldLayoutVisit world_layout_visits[MNM_WL_MAX_VISITS];

static void world_layout_begin(const WorldSnapshot* frame) {
    world_layout_base=world_layout_count=0;
    if ((!world_layout_trace || !frame->capture) && !frame->shadow_turn) return;
    const u32 queue=frame->receiver+WORLD_QUEUE;
    u32 base,count;
    if (!world_queue(queue,&base,&count)) return;
    const u32 capacity=word((void*)(queue+12));
    if (!capacity || capacity>MNM_WT_MAX_QUEUE || !readable(base,capacity*MNM_WT_QUEUE_ROW)) return;
    if (!world_layout_packet)
        world_layout_packet=HeapAlloc(GetProcessHeap(),0,MNM_WL_LIMIT);
    if (!world_layout_packet) return;
    for (u32 i=0;i<capacity;++i)
        world_layout_tails[i]=word((void*)(base+i*MNM_WT_QUEUE_ROW+32));
    world_layout_base=base;
    world_layout_capacity=capacity;
}

static u32 __attribute__((thiscall)) world_layout_visit(void* receiver) {
    const u32 incoming=GetLastError();
    WorldSnapshot* frame=&world_snapshot;
    const int owns_visit=(world_layout_base || frame->visit_revision) && frame->traversing &&
        frame->receiver==(u32)receiver && GetCurrentThreadId()==owner;
    const int observe=owns_visit && world_layout_base;
    const u32 queue=(u32)receiver+WORLD_QUEUE;
    WorldLayoutVisit visit={0};
    if (owns_visit) {
        visit.cell=word((void*)((u32)receiver+0x79));
        if (observe) visit.begin=word((void*)(queue+8));
        world_visit_admit(frame,visit.cell);
    }
    const u32 visit_index=frame->visit_index;
    SetLastError(incoming);
    const u32 result=((Call0)0x4f8960)(receiver);
    if (owns_visit && world_visit_committed(frame) && frame->visit_index!=visit_index+1)
        world_early_fail();
    if (observe) {
        visit.end=word((void*)(queue+8));
        if (world_layout_count>=MNM_WL_MAX_VISITS || visit.begin>visit.end ||
            visit.end>world_layout_capacity || word((void*)queue)!=world_layout_base ||
            (world_layout_count && visit.begin!=world_layout_visits[world_layout_count-1].end))
            world_layout_base=0;
        else
            world_layout_visits[world_layout_count++]=visit;
    }
    return result;
}

/* The producer's leading kind 31/33 rows carry the visited cell in lane 5.
 * The legacy rows use zero owner. Reject an unfamiliar owner or a terrain
 * row after the first legacy row in a visit. */
static u32 world_layout_terrain_prefix(const WorldLayoutVisit* visit,u32 base) {
    u32 end=visit->begin;
    for (u32 slot=visit->begin;slot<visit->end;++slot) {
        const u8* row=(const u8*)(base+slot*MNM_WT_QUEUE_ROW);
        const u32 kind=word(row+24),cell=word(row+20);
        if (!cell) continue;
        if (end!=slot || cell!=visit->cell || (kind!=31 && kind!=33)) return MNM_WA_ABSENT;
        ++end;
    }
    return end;
}

static void world_layout_legacy(u8* out,const u8* before,u32 base,u32 first,u32 count) {
    if (!count) return;
    const u32 offset=first*MNM_WT_QUEUE_ROW;
    if (before) copy(out,before+offset,count*MNM_WT_QUEUE_ROW);
    else world_rows(out,(const u8*)base+offset,count);
}

static u32 world_layout_encode(const WorldSnapshot* frame,const u8* before,u32 base,u32 count) {
    if (base!=world_layout_base || !world_layout_count || count>world_layout_capacity ||
        world_layout_visits[world_layout_count-1].end>count) return 0;
    u8* header=world_layout_packet;
    const u32 prefix=world_layout_visits[0].begin;
    const u32 payload=MNM_WL_HEADER+world_layout_count*MNM_WL_VISIT+(frame->frame_count+count)*4;
    if (payload+count*MNM_WT_QUEUE_ROW+MNM_WL_TRAILER>MNM_WL_LIMIT) return 0;
    u8* visits=header+MNM_WL_HEADER;
    u8* frames=visits+world_layout_count*MNM_WL_VISIT;
    u8* tails=frames+frame->frame_count*4;
    u8* rows=tails+count*4;
    u32 legacy=prefix;
    world_layout_legacy(rows,before,base,0,prefix);
    for (u32 i=0;i<world_layout_count;++i) {
        const WorldLayoutVisit* visit=world_layout_visits+i;
        const u32 cell=visit->cell-frame->grid.cells;
        if (cell>=frame->grid.bytes || cell%MNM_TH_CELL) return 0;
        const u32 first=world_layout_terrain_prefix(visit,base);
        if (first==MNM_WA_ABSENT) return 0;
        const u32 n=visit->end-first;
        world_layout_legacy(rows+legacy*MNM_WT_QUEUE_ROW,before,base,first,n);
        legacy+=n;
        put(visits,cell/MNM_TH_CELL);
        put(visits+4,world_token(visit->cell));
        put(visits+8,legacy);
        visits+=MNM_WL_VISIT;
    }
    const u32 after=world_layout_visits[world_layout_count-1].end;
    world_layout_legacy(rows+legacy*MNM_WT_QUEUE_ROW,before,base,after,count-after);
    legacy+=count-after;
    for (u32 i=0;i<frame->frame_count;++i)
        put(frames+i*4,world_token(frame->sprite_base+word((void*)(frame->sprite_table+i*4))));
    for (u32 i=0;i<count;++i) {
        if (world_layout_tails[i]!=word((void*)(base+i*MNM_WT_QUEUE_ROW+32))) return 0;
        put(tails+i*4,world_token(world_layout_tails[i]));
    }
    const u32 world=frame->shadow_turn?frame->shadow_turn:word(frame->packet+MNM_WT_WORLD);
    const u32 bytes=payload+legacy*MNM_WT_QUEUE_ROW+MNM_WL_TRAILER;
    copy(header,(const u8*)MNM_WL_MAGIC,8);
    put(header+8,1);
    put(header+MNM_WL_SIZE,bytes);
    put(header+MNM_WL_WORLD,world);
    put(header+MNM_WL_TICK,frame->shadow_turn?frame->shadow_tick:word(frame->packet+MNM_WT_HEADER+MNM_TH_TICK));
    put(header+MNM_WL_ROWS,count);
    put(header+MNM_WL_VISITS,world_layout_count);
    put(header+MNM_WL_FRAMES,frame->frame_count);
    put(header+MNM_WL_LEGACY,legacy);
    put(header+MNM_WL_PREFIX,prefix);
    put(header+bytes-MNM_WL_TRAILER,world);
    put(header+bytes-4,bytes);
    return bytes;
}
