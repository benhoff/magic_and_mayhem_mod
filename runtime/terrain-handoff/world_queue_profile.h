/* Optional engine-thread measurements on the direct terrain route. */
API int WIN QueryPerformanceCounter(void*);
API int WIN QueryPerformanceFrequency(void*);

static u32* queue_profile;
#define QUEUE_PROFILE_HEADER_WORDS 8u
static u32 queue_profile_row_bytes;
static u32 queue_profile_owner,queue_profile_base,queue_profile_wait,queue_profile_bytes,queue_profile_cpu;
static u32 queue_profile_scene_clock[2],queue_profile_scene_cpu,queue_profile_scene_ticks,queue_profile_scene_bytes;
static int queue_profile_scene_timed;

static void queue_profile_open(const char* path) {
    u32 frequency[2];
    if (!QueryPerformanceFrequency(frequency)) return;
    HANDLE file=CreateFileA(path,0xc0000000,1,0,1,0x80,0);
    if (file==(HANDLE)-1) return;
    const int visits=world_early_mode==MNM_WAE_CONTINUOUS;
    queue_profile_row_bytes=visits?MNM_WQA_VISIT_PROFILE_BYTES:MNM_WQA_PROFILE_ROW_BYTES;
    const u32 extent=QUEUE_PROFILE_HEADER_WORDS*4+MNM_WQA_PROFILE_LIMIT*queue_profile_row_bytes;
    HANDLE mapping=CreateFileMappingA(file,0,4,0,extent,0);
    CloseHandle(file);
    if (!mapping) return;
    queue_profile=MapViewOfFile(mapping,2,0,0,extent);
    CloseHandle(mapping);
    if (!queue_profile) return;
    copy((u8*)queue_profile,(const u8*)(visits?MNM_WQA_VISIT_PROFILE_MAGIC:MNM_WQA_PROFILE_MAGIC),8);
    queue_profile[2]=queue_profile_row_bytes;
    queue_profile[3]=queue_channel?queue_read(MNM_WQ_MODE):0;
    queue_profile[4]=frequency[0];
    queue_profile[5]=frequency[1];
}

static void queue_profile_close(void) {
    if (queue_profile) UnmapViewOfFile(queue_profile);
    queue_profile=0;
}

static u32* queue_profile_next(void) {
    return queue_profile+QUEUE_PROFILE_HEADER_WORDS+queue_profile[6]*(queue_profile_row_bytes/4);
}

static int queue_profile_scene_begin(u32 view) {
    if (view || !queue_profile || GetCurrentThreadId()!=owner) return 0;
    queue_profile_scene_timed=0;
    if (!QueryPerformanceCounter(queue_profile_scene_clock)) return 0;
    queue_profile_scene_cpu=queue_cpu_time();
    return 1;
}

static void queue_profile_scene_end(int started,u32 bytes) {
    u32 end[2];
    if (!started || !QueryPerformanceCounter(end)) return;
    queue_profile_scene_ticks=end[0]-queue_profile_scene_clock[0];
    queue_profile_scene_bytes=bytes;
    queue_profile_scene_timed=1;
}

static int queue_profile_phase_begin(u32 queue,u32 start[2]) {
    return queue_profile_owner==queue && GetCurrentThreadId()==owner && QueryPerformanceCounter(start);
}

static void queue_profile_phase_end(int timed,const u32 start[2],u32 lane) {
    u32 end[2];
    if (timed && QueryPerformanceCounter(end)) queue_profile_next()[lane]=end[0]-start[0];
}

static void queue_profile_begin(u32 receiver,u32 tick) {
    queue_profile_owner=0;
    if (!queue_profile) return;
    if (queue_profile[6]==MNM_WQA_PROFILE_LIMIT) {
        ++queue_profile[7];
        return;
    }
    u32* sample=queue_profile_next();
    if (!queue_profile_scene_timed) return;
    sample[MNM_WQA_PROFILE_TRAVERSAL]=0;
    sample[MNM_WQA_PROFILE_PLAN_PICKUP]=0;
    sample[MNM_WQA_PROFILE_VISIBILITY]=0;
    sample[9]=queue_profile_scene_clock[0];
    sample[10]=queue_profile_scene_clock[1];
    sample[19]=queue_profile_scene_ticks;
    sample[20]=queue_profile_scene_bytes;
    queue_profile_cpu=queue_profile_scene_cpu;
    sample[0]=generation;
    sample[1]=mnm_thr_committed(ring);
    sample[2]=tick;
    sample[3]=word((const void*)(receiver+0x39));
    sample[4]=word((const void*)(receiver+0x3d));
    sample[5]=word((const void*)(receiver+0x11));
    sample[6]=word((const void*)(receiver+0x15));
    sample[8]=queue_channel && queue_read(MNM_WQ_READY)?MNM_WQA_PROFILE_READY:0;
    queue_profile_wait=queue_channel?queue_read(MNM_WQA_WAIT_US):0;
    queue_profile_bytes=queue_channel?queue_read(MNM_WQ_TRAFFIC):0;
    queue_profile_base=0;
    queue_profile_owner=receiver+WORLD_QUEUE;
}

static void queue_profile_sorted(u32 queue,u32 base,u32 count,int requested,int sorted,u32 sort_ticks) {
    if (queue_profile_owner!=queue) return;
    u32* sample=queue_profile_next();
    sample[7]=count;
    if (requested) sample[8]|=MNM_WQA_PROFILE_REQUESTED;
    if (sorted) sample[8]|=MNM_WQA_PROFILE_COMMITTED;
    sample[16]=sort_ticks;
    sample[17]=sample[18]=0;
    if (queue_profile_row_bytes==MNM_WQA_VISIT_PROFILE_BYTES) {
        const WorldSnapshot* frame=&world_snapshot;
        sample[MNM_WQA_PROFILE_VISIT_STATUS]=frame->receiver+WORLD_QUEUE==queue?
            frame->visit_status:MNM_WQA_VISIT_NO_INPUT;
    }
    const u8* row=(const u8*)base;
    u32 previous_key=0;
    int previous_terrain=0;
    for (u32 i=0;i<count;++i,row+=MNM_WT_QUEUE_ROW) {
        const u32 kind=word(row+24),key=word(row);
        const int terrain=(kind==31 || kind==33) && word(row+20)!=0;
        sample[17]+=!terrain;
        sample[18]+=i && key==previous_key && terrain!=previous_terrain;
        previous_key=key;
        previous_terrain=terrain;
    }
    queue_profile_base=base;
}

static void queue_profile_consume(u32 queue) {
    if (queue_profile_owner!=queue || GetCurrentThreadId()!=owner) return;
    queue_profile_owner=0;
    u32 base,count,now[2];
    u32* sample=queue_profile_next();
    if (!queue_profile_base || !world_queue(queue,&base,&count) || base!=queue_profile_base ||
        count!=sample[7] || !QueryPerformanceCounter(now)) return;
    const u32 cpu=queue_cpu_time();
    sample[11]=now[0]-sample[9];
    sample[12]=cpu-queue_profile_cpu;
    sample[13]=queue_channel?queue_read(MNM_WQA_WAIT_US)-queue_profile_wait:0;
    sample[14]=queue_channel?queue_read(MNM_WQ_TRAFFIC)-queue_profile_bytes:0;
    /* Compare workload without publishing the raw pointer lanes. */
    u32 hash=2166136261u;
    const u8* row=(const u8*)base;
    for (u32 i=0;i<count;++i,row+=MNM_WT_QUEUE_ROW) {
        hash=(hash^word(row))*16777619u;
        hash=(hash^word(row+24))*16777619u;
        hash=(hash^word(row+28))*16777619u;
    }
    sample[15]=hash;
    if (queue_profile_row_bytes==MNM_WQA_VISIT_PROFILE_BYTES) {
        const WorldSnapshot* frame=&world_snapshot;
        const int done=frame->receiver+WORLD_QUEUE==queue && frame->visit_finished;
        if (done) sample[MNM_WQA_PROFILE_VISIT_STATUS]=MNM_WQA_VISIT_COMPLETE;
        sample[MNM_WQA_PROFILE_VISITS]=done?frame->visit_index:0;
        sample[MNM_WQA_PROFILE_VISIT_APPENDS]=done?frame->early_count:0;
        sample[MNM_WQA_PROFILE_VISIT_BYTES]=done?MNM_WPV_HEADER+frame->visit_index*MNM_WPV_VISIT_BYTES+
            frame->early_count*MNM_WPV_ROW_BYTES:0;
    }
    __atomic_store_n(queue_profile+6,queue_profile[6]+1,__ATOMIC_RELEASE);
}
