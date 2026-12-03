/* Included by the view-zero World owner after the snapshot helpers. */
#include "../../protocols/include/mnm/world_terrain_queue_v1.h"

typedef struct QueueFileTime {u32 low,high;} QueueFileTime;
API int WIN GetThreadTimes(HANDLE,QueueFileTime*,QueueFileTime*,QueueFileTime*,QueueFileTime*);

static u8 *queue_channel,*queue_candidate;
static u8 queue_seen[MNM_WT_MAX_QUEUE];
static u32 queue_matched_generation,queue_disabled;

static u32 queue_read(u32 offset) {
    return __atomic_load_n((u32*)(queue_channel+offset),__ATOMIC_ACQUIRE);
}
static void queue_write(u32 offset,u32 value) {
    __atomic_store_n((u32*)(queue_channel+offset),value,__ATOMIC_RELEASE);
}
static void queue_add(u32 offset,u32 value) {
    __atomic_add_fetch((u32*)(queue_channel+offset),value,__ATOMIC_RELAXED);
}
static int queue_transition(u32 from,u32 to) {
    return __atomic_compare_exchange_n((u32*)(queue_channel+MNM_WQ_STATE),&from,to,0,
                                       __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
}

static void world_close_queue(void) {
    if (queue_channel) UnmapViewOfFile(queue_channel);
    if (queue_candidate) HeapFree(GetProcessHeap(),0,queue_candidate);
    queue_channel=queue_candidate=0;
}

static int world_open_queue(const char* path) {
    HANDLE file=CreateFileA(path,0xc0000000,3,0,3,0x80,0);
    if (file==(HANDLE)-1) return 0;
    HANDLE mapping=GetFileSize(file,0)==MNM_WQ_BYTES?CreateFileMappingA(file,0,4,0,0,0):0;
    CloseHandle(file);
    if (!mapping) return 0;
    queue_channel=MapViewOfFile(mapping,2,0,0,MNM_WQ_BYTES);
    CloseHandle(mapping);
    if (!queue_channel) return 0;
    const u32 mode=word(queue_channel+MNM_WQ_MODE);
    if (!same(queue_channel,(const u8*)MNM_WQ_MAGIC,8) || word(queue_channel+8)!=MNM_WQ_BYTES ||
        (mode!=MNM_WQ_SHADOW && mode!=MNM_WQ_SORT && mode!=MNM_WQA_AUTO &&
         mode!=MNM_WQA_AUTO_SORT && mode!=MNM_WQA_AUTO_ASSEMBLE && mode!=MNM_WQA_AUTO_FORWARD &&
         mode!=MNM_WQA_AUTO_READY) || queue_read(MNM_WQ_STATE)!=MNM_WQ_IDLE ||
        queue_read(MNM_WQ_TURN)) {
        world_close_queue();
        return 0;
    }
    if (mode==MNM_WQA_AUTO) return 1;
    queue_candidate=HeapAlloc(GetProcessHeap(),0,MNM_WT_MAX_QUEUE*MNM_WT_QUEUE_ROW);
    if (!queue_candidate) {world_close_queue(); return 0;}
    return 1;
}

static u32 queue_cpu_time(void) {
    QueueFileTime created,exited,kernel={0},user={0};
    if (!GetThreadTimes((HANDLE)-2,&created,&exited,&kernel,&user)) return 0;
    return kernel.low+user.low;
}

/* Stage only local raw rows. The reply cannot supply any of their lanes. */
static int queue_stage_permutation(u32 base,u32 count,const u8* expected_depths) {
    zero(queue_seen,count);
    int previous=0;
    for (u32 i=0;i<count;++i) {
        const u32 slot=word(queue_channel+MNM_WQ_REPLY_DATA+i*4);
        if (slot>=count || queue_seen[slot]) return 0;
        const u8* row=(const u8*)(base+slot*MNM_WT_QUEUE_ROW);
        const int key=(int)word(row);
        if ((i && previous>key) || (expected_depths && word(row)!=word(expected_depths+slot*4))) return 0;
        previous=key;
        queue_seen[slot]=1;
        copy(queue_candidate+i*MNM_WT_QUEUE_ROW,row,MNM_WT_QUEUE_ROW);
    }
    return 1;
}

/* The normalized input is immutable until the worker publishes or releases
 * cancellation. PE32 never exports or accepts stored pointer lanes. */
static int queue_prepare(const WorldSnapshot* frame,const u8* before,u32 base,u32 count,u32 layout_bytes) {
    if (!queue_channel) return 0;
    if (queue_disabled || !queue_read(MNM_WQ_READY) || queue_read(MNM_WQ_STATE)!=MNM_WQ_IDLE) {
        queue_add(MNM_WQ_UNAVAILABLE,1);
        return 0;
    }
    if (!frame->body_count || !count || world_asset_mode || world_plan ||
        (world_layout_trace && !layout_bytes)) {
        queue_add(MNM_WQ_REFUSED,1);
        return 0;
    }
    const u32 start=queue_cpu_time();
    const u32 bag=word((void*)(frame->receiver+0x2d));
    const u32 art=readable(bag,16)?live_scene_art(bag,frame->frame_count):0;
    if (!art) {queue_add(MNM_WQ_REFUSED,1); return 0;}
    const u32 prefix=(u32)(before-frame->packet)+count*MNM_WT_QUEUE_ROW;
    const u32 tags=layout_bytes?0:frame->body_count;
    const u32 bytes=prefix+tags*MNM_WQ_TAG+MNM_WT_TRAILER;
    if (bytes+layout_bytes>MNM_WT_MAX_RECORD) {queue_add(MNM_WQ_REFUSED,1); return 0;}
    u8* data=queue_channel+MNM_WQ_DATA;
    copy(data,frame->packet,prefix);
    put(data+MNM_WT_SIZE,bytes);
    put(data+MNM_WT_QUEUE_COUNT,count);
    put(data+MNM_WT_BODY_COUNT,tags);
    u8* tag=data+prefix;
    for (u32 i=0;i<tags;++i,tag+=MNM_WQ_TAG) {
        for (u32 n=0;n<3;++n) put(tag+n*4,world_tags[i][n]);
        put(tag+12,world_body_markers[i]);
    }
    put(tag,word(data+MNM_WT_WORLD));
    put(tag+4,bytes);
    if (layout_bytes) copy(data+bytes,world_layout_packet,layout_bytes);
    const u32 turn=queue_read(MNM_WQ_TURN)+1;
    put(queue_channel+MNM_WQ_TURN,turn);
    put(queue_channel+MNM_WQ_ART,art);
    put(queue_channel+MNM_WQ_REQUEST_BYTES,bytes);
    put(queue_channel+MNM_WQ_LAYOUT_BYTES,layout_bytes);
    put(queue_channel+MNM_WQ_MOUSE_X,word((void*)(frame->receiver+0x91)));
    put(queue_channel+MNM_WQ_MOUSE_Y,word((void*)(frame->receiver+0x95)));
    put(queue_channel+MNM_WQ_GENERATION,generation);
    queue_add(MNM_WQ_REQUESTS,1);
    queue_add(MNM_WQ_TRAFFIC,bytes+layout_bytes);
    const u32 wait=GetTickCount();
    queue_write(MNM_WQ_STATE,MNM_WQ_REQUEST);
    while (queue_read(MNM_WQ_STATE)!=MNM_WQ_REPLY && queue_read(MNM_WQ_READY) &&
           GetTickCount()-wait<MNM_WQ_WAIT_LIMIT) Sleep(1);
    const u32 elapsed=GetTickCount()-wait;
    queue_add(MNM_WQ_WAIT_MS,elapsed);
    int admitted=0;
    if (queue_read(MNM_WQ_STATE)==MNM_WQ_REPLY) {
        u32 current_base,current_count;
        if (elapsed<MNM_WQ_WAIT_LIMIT && queue_read(MNM_WQ_READY) &&
            word(queue_channel+MNM_WQ_COMMIT)==turn && word(queue_channel+MNM_WQ_COUNT)==count &&
            generation==word(queue_channel+MNM_WQ_GENERATION) &&
            world_queue(frame->receiver+WORLD_QUEUE,&current_base,&current_count) &&
            current_base==base && current_count==count) {
            queue_add(MNM_WQ_TRAFFIC,count*4);
            admitted=queue_stage_permutation(base,count,0);
        }
        queue_write(MNM_WQ_STATE,MNM_WQ_IDLE);
    } else {
        /* Idle is safe for an unclaimed request. A worker with a lease must
         * release cancellation before another World may use the mapping. */
        if (!queue_transition(MNM_WQ_REQUEST,MNM_WQ_IDLE) &&
            !queue_transition(MNM_WQ_WORKING,MNM_WQ_CANCELLED))
            queue_transition(MNM_WQ_REPLY,MNM_WQ_IDLE);
    }
    if (!admitted) queue_add(elapsed>=MNM_WQ_WAIT_LIMIT?MNM_WQ_TIMED_OUT:MNM_WQ_REFUSED,1);
    const u32 done=queue_cpu_time();
    if (start && done) queue_add(MNM_WQ_CPU_100NS,done-start);
    return admitted;
}

static int queue_cutover(u32 base,u32 count) {
    if (word(queue_channel+MNM_WQ_MODE)!=MNM_WQ_SORT || !queue_read(MNM_WQ_READY) ||
        queue_matched_generation!=generation || queue_read(MNM_WQ_OBSERVATION_FAILED) ||
        queue_read(MNM_WQ_OBSERVED_MAP)!=generation) return 0;
    /* All rows and their raw lanes were validated and staged. Nothing below
     * this point calls a fallible renderer or re-enters the original sorter. */
    const u32 start=queue_cpu_time();
    copy((u8*)base,queue_candidate,count*MNM_WT_QUEUE_ROW);
    const u32 done=queue_cpu_time();
    if (start && done) queue_add(MNM_WQ_CPU_100NS,done-start);
    queue_add(MNM_WQ_BYPASSED,1);
    return 1;
}

static void queue_observe_sort(u32 base,u32 count) {
    if (same((const u8*)base,queue_candidate,count*MNM_WT_QUEUE_ROW)) {
        queue_matched_generation=generation;
        queue_add(MNM_WQ_MATCHED,1);
    } else {
        queue_disabled=1;
        queue_add(MNM_WQ_MISMATCHED,1);
    }
}
