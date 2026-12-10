/* Included after the existing bounded terrain snapshot helpers. */
static u8* assembly_record;
static u8* assembly_cursor;
static u32 assembly_queue, assembly_count, assembly_base;
static u32 assembly_owners[MNM_WT_MAX_QUEUE];
static u8* assembly_owner_rows[MNM_WT_MAX_QUEUE];
static u32 assembly_mode;
static u32 assembly_consumer_entry=0x5002a0;

static void assembly_reset(void) {
    assembly_queue=0;
    assembly_mode=0;
    assembly_cursor=0;
}

static HANDLE world_observation_open(const char* path,const char* suffix) {
    char name[1024];
    u32 at=0;
    while (path[at] && at<sizeof(name)-16) {
        name[at]=path[at];
        ++at;
    }
    if (path[at]) return 0;
    while (*suffix) name[at++]=*suffix++;
    name[at]=0;
    HANDLE file=CreateFileA(name,0x40000000,1,0,1,0x80,0);
    return file==(HANDLE)-1?0:file;
}

static void assembly_begin(const WorldSnapshot* frame,u32 base,u32 count,const u8* before) {
    assembly_reset();
    if (!count || (!frame->shadow_turn && (!world_assembly_trace || !frame->body_count))) return;
    if (!assembly_record) {
        assembly_record=HeapAlloc(GetProcessHeap(),0,MNM_WA_LIMIT);
        if (!assembly_record) return;
    }
    zero(assembly_record,MNM_WA_HEADER);
    copy(assembly_record,(const u8*)MNM_WA_MAGIC,8);
    put(assembly_record+8,1);
    put(assembly_record+MNM_WA_WORLD,frame->shadow_turn?frame->shadow_turn:world_count+1);
    put(assembly_record+MNM_WA_TICK,frame->shadow_turn?frame->shadow_tick:word(frame->packet+MNM_WT_HEADER+MNM_TH_TICK));
    put(assembly_record+MNM_WA_ROWS,count);
    put(assembly_record+MNM_WA_BODIES,frame->body_count);
    put(assembly_record+MNM_WA_MOUSE_X,word((const void*)(frame->receiver+0x91)));
    put(assembly_record+MNM_WA_MOUSE_Y,word((const void*)(frame->receiver+0x95)));
    assembly_cursor=assembly_record+MNM_WA_HEADER;
    for (u32 i=0;i<frame->body_count;++i) {
        if (world_tags[i][0]>=count) {assembly_reset(); return;}
        const u8* row=before+world_tags[i][0]*MNM_WT_QUEUE_ROW;
        put(assembly_cursor,word(row+4));
        put(assembly_cursor+4,word(row+20));
        put(assembly_cursor+8,world_body_markers[i]);
        put(assembly_cursor+12,word(row+32));
        assembly_cursor+=MNM_WA_BINDING;
    }
    assembly_base=base;
    assembly_count=count;
    assembly_queue=frame->receiver+WORLD_QUEUE;
}

/* Resolve the same three terrain roles using the bound view-zero bag. */
static u32 assembly_role(const WorldSnapshot* frame,u32 cell,u32 sprite) {
    const u32 definition=half((const void*)cell);
    const u32 definitions=frame->shadow_turn?frame->definitions:word(frame->packet+MNM_WT_HEADER+MNM_TH_DEFINITIONS);
    if (definition>=definitions) return MNM_WA_ABSENT;
    const u8* art=(const u8*)(frame->grid.catalog+definition*CATALOG_STRIDE);
    if (!readable((u32)art,CATALOG_STRIDE)) return MNM_WA_ABSENT;
    const u32 offsets[]={0x84,0xd0,0xe0};
    for (u32 i=0;i<3;++i) {
        u32 index=word(art+offsets[i]);
        if (index>frame->frame_count) index=0;
        if (!readable(frame->sprite_table+index*4,4)) return MNM_WA_ABSENT;
        if (frame->sprite_base+word((const void*)(frame->sprite_table+index*4))==sprite)
            return i+1;
    }
    return 0;
}

static int assembly_mask(u8* out,u32 sprite,u32 kind,u32* extent) {
    *extent=0;
    put(out+24,MNM_WA_ABSENT);
    if (kind==1 || kind==8 || kind==9 || !sprite) return 1;
    if (!readable(sprite,40)) return 0;
    const u32 size=word((const void*)sprite), cover=word((const void*)(sprite+32));
    const u32 test=word((const void*)(sprite+36));
    if (!test || test>=size) return 1;
    if (size>1024*1024 || cover>size || size-cover<4 || !readable(sprite,size)) return 0;
    const u8* header=(const u8*)(sprite+cover);
    const u32 rows=header[1], bytes=rows*4;
    if (bytes>size-cover-4 || bytes>size-test) return 0;
    put(out+16,word((const void*)(sprite+12))+header[2]);
    put(out+20,word((const void*)(sprite+16))+header[3]);
    put(out+24,rows);
    for (u32 i=0;i<rows;++i) {
        put(out+MNM_WA_VIS_ROW+i*8,word((const void*)(sprite+test+i*4)));
        put(out+MNM_WA_VIS_ROW+i*8+4,word(header+4+i*4));
    }
    *extent=bytes*2;
    return 1;
}

static int assembly_capture_visibility(void) {
    const WorldSnapshot* frame=&world_snapshot;
    u32 base,count;
    if (!world_queue(assembly_queue,&base,&count) || base!=assembly_base || count!=assembly_count ||
        !word((const void*)(assembly_queue+16)) || word((const void*)0x689961) ||
        word((const void*)0x68995d)!=word((const void*)(frame->receiver+0x2d))) return 0;
    u8* inputs=assembly_cursor;
    /* The original reverse pass skips slot zero. Its input remains the first
     * consumer row but needs no visibility planes or owner record. */
    for (u32 i=0;i<count;++i) {
        const u8* row=(const u8*)(base+i*MNM_WT_QUEUE_ROW);
        u8* out=assembly_cursor;
        if ((u32)(out-assembly_record)>MNM_WA_LIMIT-MNM_WA_VIS_ROW-255*8) return 0;
        zero(out,MNM_WA_VIS_ROW);
        put(out,MNM_WA_ABSENT);
        put(out+24,MNM_WA_ABSENT);
        assembly_owners[i]=0;
        assembly_owner_rows[i]=out;
        u32 extent=0;
        if (i) {
            const u32 sprite=word(row+4), cell=word(row+20), kind=word(row+24);
            if (cell) {
                const u32 offset=cell-frame->grid.cells;
                if (offset>=frame->grid.bytes || offset%MNM_TH_CELL || !readable(cell,MNM_TH_CELL)) return 0;
                const u32 role=assembly_role(frame,cell,sprite);
                if (role==MNM_WA_ABSENT) return 0;
                put(out,offset/MNM_TH_CELL);
                put(out+4,role);
                put(out+8,word((const void*)(cell+8)));
                assembly_owners[i]=cell;
            }
            if (!assembly_mask(out,sprite,kind,&extent)) return 0;
        }
        assembly_cursor+=MNM_WA_VIS_ROW+extent;
    }
    put(assembly_record+MNM_WA_INPUT_BYTES,(u32)(assembly_cursor-inputs));
    assembly_mode=word((const void*)0x6de6d5)?2:1;
    return 1;
}

static u32 __attribute__((thiscall)) assembly_visibility(void* queue) {
    const u32 incoming=GetLastError();
    if (assembly_queue==(u32)queue && GetCurrentThreadId()==owner) {
        if (!assembly_capture_visibility()) assembly_reset();
    }
    u32 start[2];
    const int timed=queue_profile_phase_begin((u32)queue,start);
    SetLastError(incoming);
    const u32 result=((Call0)0x5015f0)(queue);
    const u32 outgoing=GetLastError();
    queue_profile_phase_end(timed,start,MNM_WQA_PROFILE_VISIBILITY);
    SetLastError(outgoing);
    return result;
}

static u32 __attribute__((thiscall)) assembly_consumer(void* queue) {
    const u32 incoming=GetLastError();
    if (assembly_queue==(u32)queue && GetCurrentThreadId()==owner) {
        const u32 ordinal=world_snapshot.shadow_turn?world_snapshot.shadow_turn:world_count;
        u32 base,count;
        if (world_queue(assembly_queue,&base,&count) && base==assembly_base && count==assembly_count &&
            word(assembly_record+MNM_WA_WORLD)==ordinal &&
            (u32)(assembly_cursor-assembly_record)+count*MNM_WT_QUEUE_ROW+MNM_WA_TRAILER<=MNM_WA_LIMIT) {
            if (assembly_mode)
                for (u32 i=0;i<count;++i)
                    if (assembly_owners[i]) put(assembly_owner_rows[i]+12,word((const void*)(assembly_owners[i]+8)));
            world_rows(assembly_cursor,(const u8*)base,count);
            u8* end=assembly_cursor+count*MNM_WT_QUEUE_ROW;
            const u32 size=(u32)(end-assembly_record)+MNM_WA_TRAILER;
            put(assembly_record+MNM_WA_MODE,assembly_mode);
            put(assembly_record+MNM_WA_SIZE,size);
            put(end,ordinal);
            put(end+4,size);
            if (world_snapshot.shadow_turn) world_shadow_finish(&world_snapshot,assembly_record,size);
            else {
                u32 written=0;
                if (!WriteFile(world_assembly_trace,assembly_record,size,&written,0) || written!=size)
                    world_frame_limit=world_count;
            }
        }
        assembly_reset();
        if (world_snapshot.early_mode!=MNM_WAE_CONTINUOUS) world_drop();
    }
    world_visit_finish(&world_snapshot,(u32)queue);
    queue_profile_consume((u32)queue);
    SetLastError(incoming);
    /* Keep the original return address for the resident consumer-entry probe. */
    __attribute__((musttail)) return ((Call0)assembly_consumer_entry)(queue);
}
