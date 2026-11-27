/* Opt-in diagnostics for the installed continuous World producer. All
 * addresses are read on its owning thread; the trace uses local source IDs. */
API HANDLE WIN GetCurrentThread(void);
API int WIN GetThreadTimes(HANDLE,void*,void*,void*,void*);

enum { QUEUE_PROBE_TIMING_CAP=512, QUEUE_PROBE_WAKE_CAP=4096, QUEUE_PROBE_ROWS=12320,
       QUEUE_PROBE_CALLS=24576, QUEUE_PROBE_FIRST=48 };
enum { PROBE_ENTER, PROBE_WALK, PROBE_RETURN, PROBE_PUBLISH, PROBE_ACK, PROBE_DONE,
       PROBE_STAGES };
struct QueueProbeClock { unsigned long long wall, kernel, user; };
struct QueueProbeTurn {
    u32 generation[2], tick, sequence, caller, flags, source_bytes, request_bytes;
    struct QueueProbeClock stage[PROBE_STAGES];
    struct QueueProbeClock adapters;
    u32 adapter_calls, reserved;
};
struct QueueProbeRow {
    u32 depth, source, x, y, offsets, kind, markers, tail;
    u32 height, origin, indexed, after_y, after_markers, changed;
    u32 packed_mask, packed_sources[3];
};
struct QueueProbeCall {
    u32 tag, caller, source, x, y, shade, ordinal, ax, record;
    u32 left, top, right, bottom;
};
static struct QueueProbeTurn queue_probe_turns[QUEUE_PROBE_WAKE_CAP];
static struct QueueProbeTurn* queue_probe_turn;
static struct QueueProbeRow queue_probe_rows[QUEUE_PROBE_ROWS];
static struct QueueProbeCall queue_probe_calls[QUEUE_PROBE_CALLS];
static u32 queue_probe_sources[65536], queue_probe_ids[65536];
static u32 queue_probe_wake, queue_probe_mode, queue_probe_count, queue_probe_errors, queue_probe_owner;
static int* queue_probe_control;
enum { QUEUE_PROBE_SCALAR = 8, QUEUE_PROBE_PALETTE = 16, QUEUE_PROBE_SPRITE = 32, QUEUE_PROBE_STATE = 64 };
static u32 queue_probe_capture, queue_probe_receiver, queue_probe_backing, queue_probe_row_count;
static u32 queue_probe_call_count, queue_probe_source_count, queue_probe_state[2][17];
static unsigned long long queue_probe_frequency;
static HANDLE queue_probe_file;

static int reply_wake_available(void);

static int queue_probe_open(void) {
    char mode[8];
    u32 length=GetEnvironmentVariableA("MNM_WORLD_QUEUE_PROBE",mode,sizeof(mode));
    if(!length)return 1;
    if(length==1 && mode[0]>='1' && mode[0]<='4')queue_probe_mode=mode[0]-'0';
    queue_probe_wake=(queue_probe_mode==1||queue_probe_mode==4) && reply_wake_available();
    if(!queue_probe_mode || !continuous_map || !continuous_resident ||
       !QueryPerformanceFrequency(&queue_probe_frequency) || !queue_probe_frequency)return 0;
    char equal[2], palette[2], sprite[2], state[2];
    const u32 equal_n=GetEnvironmentVariableA("MNM_WORLD_EQUAL_CONTROL",equal,sizeof(equal));
    const u32 palette_n=GetEnvironmentVariableA("MNM_WORLD_PALETTE_CONTROL",palette,sizeof(palette));
    const u32 sprite_n=GetEnvironmentVariableA("MNM_WORLD_SPRITE_CONTROL",sprite,sizeof(sprite));
    const u32 state_n=GetEnvironmentVariableA("MNM_WORLD_STATE_CONTROL",state,sizeof(state));
    const u32 controls=!!equal_n+!!palette_n+!!sprite_n+!!state_n;
    if(controls){
        if(queue_probe_mode!=4 || controls!=1)return 0;
        if(equal_n==1 && equal[0]=='1' && continuous_packet_sse2)
            queue_probe_control=&continuous_packet_sse2;
        else if(palette_n==1 && palette[0]=='1' && continuous_palette_sse2)
            queue_probe_control=&continuous_palette_sse2;
        else if(sprite_n==1 && sprite[0]=='1' && continuous_sprite_sse2)
            queue_probe_control=&continuous_sprite_sse2;
        else if(state_n==1 && state[0]=='1')
            queue_probe_control=&continuous_terrain_fused;
        else if(state_n==1 && state[0]=='2')
            queue_probe_control=&continuous_terrain_validation_reuse;
        else return 0;
    }
    char name[260];
    u32 i=0;
    while(directory[i]){name[i]=directory[i];++i;}
    const char* suffix="\\world-queue-probe.bin";
    while(*suffix)name[i++]=*suffix++;
    name[i]=0;
    queue_probe_file=CreateFileA(name,0x40000000,0,0,1,0x80,0);
    if(queue_probe_file==(HANDLE)-1){queue_probe_file=0;return 0;}
    return 1;
}
static int queue_probe_clock(struct QueueProbeClock* value) {
    unsigned long long created, ended;
    if(QueryPerformanceCounter(&value->wall) &&
       GetThreadTimes(GetCurrentThread(),&created,&ended,&value->kernel,&value->user))return 1;
    ++queue_probe_errors;
    return 0;
}
static void queue_probe_mark(u32 phase) {
    if(queue_probe_turn)queue_probe_clock(&queue_probe_turn->stage[phase]);
}
static int queue_probe_adapter_begin(struct QueueProbeClock* start) {
    return queue_probe_mode==3 && queue_probe_turn &&
        GetCurrentThreadId()==queue_probe_owner && queue_probe_clock(start);
}
static void queue_probe_adapter_end(const struct QueueProbeClock* start) {
    struct QueueProbeClock end;
    if(queue_probe_clock(&end)){
        queue_probe_turn->adapters.wall+=end.wall-start->wall;
        queue_probe_turn->adapters.kernel+=end.kernel-start->kernel;
        queue_probe_turn->adapters.user+=end.user-start->user;
        ++queue_probe_turn->adapter_calls;
    }
}
/* Version 5 mixes two sample rates with untimed controls in the same run.
 * Track only the outer adapter entry on the World owner thread. The C
 * body timestamp excludes the surrounding assembly and forwarded bodies. */
static u32 queue_probe_sample_mask,queue_probe_sample_seed,queue_probe_sample_depth;
static void queue_probe_walk(void){
    queue_probe_mark(PROBE_WALK);
    if(queue_probe_mode!=4||!queue_probe_turn)return;
    const u32 generation=queue_probe_turn->generation[0];
    const u32 mask=(generation&1)?((generation&2)?63:31):0;
    queue_probe_sample_seed=(generation^0x9e3779b9u)|1;
    __atomic_store_n(&queue_probe_sample_mask,mask,__ATOMIC_RELEASE);
}
static int queue_probe_sample_enter(u32 mask){
    if(GetCurrentThreadId()!=queue_probe_owner||queue_probe_sample_depth)return 0;
    queue_probe_sample_depth=1;
    ++queue_probe_turn->reserved; /* v5 eligible top-level entries */
    u32 seed=queue_probe_sample_seed;
    seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;
    queue_probe_sample_seed=seed;
    return (seed&mask)?1:2;
}
static int queue_probe_sample_clock(unsigned long long* value){
    if(QueryPerformanceCounter(value))return 1;
    ++queue_probe_errors;
    return 0;
}
/* The outer callback intervals retain the v6 layout. The v7 request
 * subdivision records the optional sprite and palette work inside it. */
struct TerrainProbeSample { unsigned long long marks[TERRAIN_MARKS]; u32 observed; };
struct TerrainProbeTurn {
    unsigned long long elapsed[3];
    u32 completed, missed;
    unsigned long long request_detail[3];
    u32 sprite_samples, palette_samples;
    unsigned long long caller_detail[2];
    u32 caller_samples, reserved;
};
static struct TerrainProbeTurn terrain_probe_turns[QUEUE_PROBE_WAKE_CAP];
static inline void terrain_probe_mark(struct TerrainProbeSample* sample,u32 mark){
    if(!sample)return;
    const u32 error=GetLastError();
    if(queue_probe_sample_clock(sample->marks+mark))sample->observed|=1u<<mark;
    SetLastError(error);
}
static void terrain_probe_finish(const struct TerrainProbeSample* sample){
    struct TerrainProbeTurn* turn=terrain_probe_turns+queue_probe_count;
    const u32 sprite_mask=(1u<<TERRAIN_SPRITE)|(1u<<TERRAIN_SPRITE_END);
    const u32 palette_mask=(1u<<TERRAIN_LOOKUP)|(1u<<TERRAIN_PACK)|(1u<<TERRAIN_PACK_END);
    const u32 caller_mask=((1u<<4)-1)<<TERRAIN_VALIDATION;
    const u32 sprite=sample->observed&sprite_mask, palette=sample->observed&palette_mask;
    const u32 caller=sample->observed&caller_mask;
    const unsigned long long* marks=sample->marks;
    if((sample->observed&15)!=15){++turn->missed;return;}
    for(u32 i=0;i<3;++i)
        if(marks[i]>marks[i+1]){++queue_probe_errors;return;}
    if((sprite && (sprite!=sprite_mask || marks[TERRAIN_SPRITE]<marks[TERRAIN_REQUEST] ||
                   marks[TERRAIN_SPRITE_END]<marks[TERRAIN_SPRITE] ||
                   marks[TERRAIN_SPRITE_END]>marks[TERRAIN_REQUEST_END])) ||
       (palette && (palette!=palette_mask || !sprite || marks[TERRAIN_LOOKUP]<marks[TERRAIN_SPRITE_END] ||
                    marks[TERRAIN_PACK]<marks[TERRAIN_LOOKUP] ||
                    marks[TERRAIN_PACK_END]<marks[TERRAIN_PACK] ||
                    marks[TERRAIN_PACK_END]>marks[TERRAIN_REQUEST_END])) ||
       (caller && (caller!=caller_mask || marks[TERRAIN_VALIDATION]<marks[TERRAIN_REQUEST_END] ||
                    marks[TERRAIN_VALIDATION_END]<marks[TERRAIN_VALIDATION] ||
                    marks[TERRAIN_WORKSPACE]<marks[TERRAIN_VALIDATION_END] ||
                    marks[TERRAIN_WORKSPACE_END]<marks[TERRAIN_WORKSPACE] ||
                    marks[TERRAIN_WORKSPACE_END]>marks[TERRAIN_EMIT]))){
        ++queue_probe_errors;return;
    }
    for(u32 i=0;i<3;++i)turn->elapsed[i]+=marks[i+1]-marks[i];
    if(sprite){
        turn->request_detail[0]+=marks[TERRAIN_SPRITE_END]-marks[TERRAIN_SPRITE];
        ++turn->sprite_samples;
    }
    if(palette){
        turn->request_detail[1]+=marks[TERRAIN_PACK]-marks[TERRAIN_LOOKUP];
        turn->request_detail[2]+=marks[TERRAIN_PACK_END]-marks[TERRAIN_PACK];
        ++turn->palette_samples;
    }
    if(caller){
        turn->caller_detail[0]+=marks[TERRAIN_VALIDATION_END]-marks[TERRAIN_VALIDATION];
        turn->caller_detail[1]+=marks[TERRAIN_WORKSPACE_END]-marks[TERRAIN_WORKSPACE];
        ++turn->caller_samples;
    }
    ++turn->completed;
}
static void queue_probe_sample_leave(unsigned long long end,unsigned long long start,int handled){
    unsigned long long empty_begin,empty_end;
    const u32 outgoing=GetLastError();
    if(!queue_probe_sample_clock(&empty_begin))return;
    SetLastError(outgoing);
    const u32 preserved=GetLastError();
    if(!queue_probe_sample_clock(&empty_end))return;
    SetLastError(preserved);
    if(end<start||empty_end<empty_begin){++queue_probe_errors;return;}
    struct QueueProbeTurn* turn=queue_probe_turn;
    turn->adapters.wall+=end-start;
    turn->adapters.kernel+=empty_end-empty_begin; /* v5 empty counter pairs */
    if(handled)turn->adapters.user+=end-start; /* v5 handled callback wall */
    ++turn->adapter_calls;
}
static u32 queue_probe_source(u32 address,int create) {
    if(!address)return 0;
    u32 i=(address*0x9e3779b1u>>16);
    while(queue_probe_sources[i] && queue_probe_sources[i]!=address)i=(i+1)&65535u;
    if(!queue_probe_sources[i] && create){
        queue_probe_sources[i]=address;
        queue_probe_ids[i]=++queue_probe_source_count;
    }
    return queue_probe_ids[i];
}
static void queue_probe_state_read(u32* out,u32 receiver) {
    out[0]=get((void*)(receiver+8));
    out[1]=get((void*)(receiver+12));
    out[2]=get((void*)(receiver+20));
    out[3]=!!get((void*)0x5e1404);
    out[4]=!!get((void*)0x6de6d5);
    out[5]=!!get((void*)0x6e1f24);
    out[6]=get((void*)0x6e1f70);
    u32 clip=get((void*)0x6c482c);
    if(!readable(clip,16)){++queue_probe_errors;return;}
    for(u32 i=0;i<4;++i)out[7+i]=get((void*)(clip+4*i));
    out[11]=get((void*)0x6e0008);out[12]=get((void*)0x6cbb6c);
    out[13]=get((void*)0x6a49b8);out[14]=get((void*)0x656618);
    out[15]=get((void*)(receiver+4))-get((void*)receiver);
    out[16]=!!get((void*)0x6de6e1);
}
static u32 queue_probe_final[2][3];
static void queue_probe_entry(u32* regs,u32 generation,u32 high) {
    if(!queue_probe_mode || high || (regs[9]!=0x4fd4b0 && regs[9]!=0x4fd559))return;
    /* The dense caller-state comparison measures the saved opening. */
    const int early=queue_probe_mode==2 || queue_probe_control==&continuous_terrain_fused ||
                    queue_probe_control==&continuous_terrain_validation_reuse;
    if(generation<(early?1u:QUEUE_PROBE_FIRST))return;
    u32 thread=GetCurrentThreadId();
    if(!queue_probe_owner)queue_probe_owner=thread;
    if(queue_probe_owner!=thread || queue_probe_turn){++queue_probe_errors;return;}
    if(queue_probe_mode!=2){
        if(queue_probe_count==((queue_probe_wake||queue_probe_mode==4)?QUEUE_PROBE_WAKE_CAP:QUEUE_PROBE_TIMING_CAP))return;
        queue_probe_turn=queue_probe_turns+queue_probe_count;
        queue_probe_turn->generation[0]=generation;
        queue_probe_turn->tick=get((void*)0x6c4830);
        queue_probe_turn->sequence=get((void*)(0x6cbb78+0xfd62));
        queue_probe_turn->caller=regs[9];
        if(queue_probe_control){
            /* Each eight consecutive generators cover both methods at each
             * sampling rate. Flip their order to vary engine tick phase. */
            const u32 scalar=((generation>>2)^(generation>>3)^(generation>>5))&1;
            if(scalar)queue_probe_turn->flags|=QUEUE_PROBE_SCALAR;
            if(queue_probe_control==&continuous_palette_sse2)queue_probe_turn->flags|=QUEUE_PROBE_PALETTE;
            if(queue_probe_control==&continuous_sprite_sse2)queue_probe_turn->flags|=QUEUE_PROBE_SPRITE;
            if(queue_probe_control==&continuous_terrain_fused || queue_probe_control==&continuous_terrain_validation_reuse)
                queue_probe_turn->flags|=QUEUE_PROBE_STATE;
            __atomic_store_n(queue_probe_control,!scalar,__ATOMIC_RELEASE);
        }
        queue_probe_mark(PROBE_ENTER);
        return;
    }
    if(queue_probe_capture || queue_probe_row_count || queue_probe_errors)return;
    u32 receiver=regs[6];
    if(!readable(receiver,24)){++queue_probe_errors;return;}
    u32 count=get((void*)(receiver+8)),base=get((void*)receiver);
    if(!count || count>QUEUE_PROBE_ROWS || count>get((void*)(receiver+12)) ||
       !readable(base,count*36)){++queue_probe_errors;return;}
    queue_probe_state_read(queue_probe_state[0],receiver);
    for(u32 j=0;j<3;++j)queue_probe_final[0][j]=get((void*)(0x6e8db0+4*j));
    for(u32 i=0;i<count;++i){
        u32 row=base+i*36;
        struct QueueProbeRow* out=queue_probe_rows+i;
        u32 source=get((void*)(row+4));
        out->depth=get((void*)row);out->source=queue_probe_source(source,1);
        out->x=get((void*)(row+8));out->y=get((void*)(row+12));out->offsets=get((void*)(row+16));
        out->kind=get((void*)(row+24));out->markers=get((void*)(row+28));out->tail=get((void*)(row+32));
        if(source && readable(source,32)){
            out->height=get((void*)(source+8));out->origin=get((void*)(source+16));
            out->indexed=get((void*)(source+28))!=0xffffffffu;
            if(out->kind==2){
                u32 frame=source, frames=queue_probe_state[0][16]?4:2;
                for(u32 j=1;j<frames;++j){
                    u32 length=get((void*)frame);
                    if(length<40 || length>1048576 || length>~0u-frame ||
                       !readable(frame+length,32)){++queue_probe_errors;return;}
                    frame+=length;
                    out->packed_sources[j-1]=queue_probe_source(frame,1);
                    if(get((void*)(frame+28))==0xffffffffu)out->packed_mask|=1u<<j;
                }
            }
        } else if(out->kind<=34){++queue_probe_errors;return;}
    }
    queue_probe_receiver=receiver;queue_probe_backing=base;queue_probe_row_count=count;
    queue_probe_capture=generation;
}
static void queue_probe_call(u32 tag,u32 caller,u32 address,u32 x,u32 y,u32 shade,u32 ordinal,
        u32 ax,u32 record,const u32* clip) {
    if(!queue_probe_capture || GetCurrentThreadId()!=queue_probe_owner)return;
    if(queue_probe_call_count==QUEUE_PROBE_CALLS){++queue_probe_errors;return;}
    struct QueueProbeCall* call=queue_probe_calls+queue_probe_call_count++;
    *call=(struct QueueProbeCall){tag,caller,queue_probe_source(address,0),
        x,y,shade,ordinal,ax,record,clip[0],clip[1],clip[2],clip[3]};
}
static void queue_probe_at_return(u32 receiver) {
    if(queue_probe_mode==4)__atomic_store_n(&queue_probe_sample_mask,0,__ATOMIC_RELEASE);
    queue_probe_mark(PROBE_RETURN);
    if(queue_probe_control)__atomic_store_n(queue_probe_control,1,__ATOMIC_RELEASE);
    if(!queue_probe_capture)return;
    if(receiver!=queue_probe_receiver || !readable(receiver,24) ||
       get((void*)receiver)!=queue_probe_backing ||
       !readable(queue_probe_backing,queue_probe_row_count*36)){++queue_probe_errors;queue_probe_capture=0;return;}
    queue_probe_state_read(queue_probe_state[1],receiver);
    for(u32 j=0;j<3;++j)queue_probe_final[1][j]=get((void*)(0x6e8db0+4*j));
    for(u32 i=0;i<queue_probe_row_count;++i){
        u32 row=queue_probe_backing+i*36;
        struct QueueProbeRow* out=queue_probe_rows+i;
        out->after_y=get((void*)(row+12));out->after_markers=get((void*)(row+28));
        out->changed=(out->depth!=get((void*)row))|
                     ((out->source!=queue_probe_source(get((void*)(row+4)),0))<<1)|
                     ((out->x!=get((void*)(row+8)))<<2)|
                     ((out->offsets!=get((void*)(row+16)))<<3)|
                     ((out->kind!=get((void*)(row+24)))<<4)|
                     ((out->tail!=get((void*)(row+32)))<<5);
    }
}
static u32 queue_probe_completed_capture;
static void queue_probe_done(void) {
    if(queue_probe_turn){
        queue_probe_mark(PROBE_DONE);
        ++queue_probe_count;
        queue_probe_turn=0;
    }
    if(queue_probe_capture){
        queue_probe_completed_capture=queue_probe_capture;
        queue_probe_capture=0;
    }
}
void canvas_queue_probe_close(void) {
    if(!queue_probe_file)return;
    u32 header[16]={0x4e4d4e4du,0x31305157u,queue_probe_mode==4?9:queue_probe_wake?4:3,queue_probe_mode,queue_probe_count,
        queue_probe_row_count,queue_probe_call_count,queue_probe_errors,
        (u32)queue_probe_frequency,(u32)(queue_probe_frequency>>32),
        queue_probe_completed_capture,!!queue_probe_turn,queue_probe_source_count,
        sizeof(struct QueueProbeTurn),sizeof(struct QueueProbeRow),sizeof(struct QueueProbeCall)};
    const u32 footer[4]={0x4e4d4e4du,0x444e4551u,header[4],header[10]};
    if(write(queue_probe_file,header,sizeof(header)) &&
       write(queue_probe_file,queue_probe_turns,queue_probe_count*sizeof(*queue_probe_turns)) &&
       (queue_probe_mode!=4 ||
        write(queue_probe_file,terrain_probe_turns,queue_probe_count*sizeof(*terrain_probe_turns))) &&
       write(queue_probe_file,queue_probe_state,sizeof(queue_probe_state)) &&
       write(queue_probe_file,queue_probe_final,sizeof(queue_probe_final)) &&
       write(queue_probe_file,queue_probe_rows,queue_probe_row_count*sizeof(*queue_probe_rows)) &&
       write(queue_probe_file,queue_probe_calls,queue_probe_call_count*sizeof(*queue_probe_calls)))
        write(queue_probe_file,footer,sizeof(footer));
    CloseHandle(queue_probe_file);queue_probe_file=0;
}
