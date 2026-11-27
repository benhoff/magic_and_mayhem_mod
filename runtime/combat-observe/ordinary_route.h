/* Opt-in cached ordinary Move. The original caller owns budget debit, route
 * copy and markers. A declined request takes the same original CALL path. */
#include "../../protocols/include/mnm/ordinary_route_v1.h"

extern void ordinary_route_call(void);
extern void ordinary_route_marker(void);
unsigned ordinary_route_original=0x54b800,ordinary_route_marker_continue=0x51335e;
enum { ORDINARY_CONTEXT=0x6c4bd0, ORDINARY_SHARED=0x6df188,
       ORDINARY_REQUEST=0x6df18c, ORDINARY_CACHE=0x6df184,
       ORDINARY_INITIALIZE=ORDINARY_CONTEXT+0x20c, ORDINARY_HEURISTIC=ORDINARY_CONTEXT+0x211,
       ORDINARY_BEST=ORDINARY_CONTEXT+0x215, ORDINARY_PRIORITY=ORDINARY_CONTEXT+0x265 };
typedef struct {
    unsigned ticket,object,epoch,generation,order,submission,cells,terrain,tick,owner;
    unsigned args[7],start[3],shared,request,budget,remaining,reason,hash;
    unsigned predecessor,best,heuristic,priority;
    unsigned route[MNM_OR_ROUTE_BYTES/4];
} OrdinaryRoute;
static OrdinaryRoute ordinary_pending,ordinary_motion,ordinary_cached;
static unsigned* ordinary_channel;
static unsigned char* ordinary_check;
static HANDLE ordinary_log;
static unsigned ordinary_thread,ordinary_attempted,ordinary_events,ordinary_fault,ordinary_version;

static int ordinary_writable(unsigned address,unsigned size){
    struct {void* base;void* allocation;unsigned protection,size,state,protect,type;} info;
    if(!VirtualQuery((void*)address,&info,sizeof(info)))return 0;
    const unsigned end=address+size,limit=(unsigned)info.base+info.size;
    const unsigned access=info.protect&255;
    return end>=address&&limit>=end&&info.state==0x1000&&!(info.protect&0x100)&&
           (access==4||access==8||access==0x40||access==0x80);
}

static int ordinary_current(const OrdinaryRoute* route){
    if(!combat_live_sync())return 0;
    const MnmLiveActor* actor=combat_live_identity.actors+combat_live_slot;
    return route->epoch==combat_live_identity.epoch&&route->generation==actor->generation&&
           route->order==actor->order&&actor->kind==2&&!actor->pending&&
           route->submission==actor->accepted_submission&&
           route->object==combat_live_identity.pool+combat_live_slot*0xe4b&&
           route->cells==get((void*)0x6c54dc)&&route->terrain==get((void*)0x65660c)&&
           route->owner==get((void*)0x644520);
}

/* The legacy receiver remains live after a real budget stop. Only its
 * checked, unchanged cache can authorize skipping a later lower call. */
static int ordinary_cache_matches(const OrdinaryRoute* route){
    return get((void*)ORDINARY_CACHE)==1&&*(u8*)ORDINARY_INITIALIZE==0&&
           equal((void*)0x6df190,route->args+3,12)&&
           get((void*)0x6df19c)==route->args[2]&&equal((void*)0x6df1a4,route->start,12)&&
           get((void*)ORDINARY_BEST)==route->best&&get((void*)ORDINARY_HEURISTIC)==route->heuristic&&
           get((void*)ORDINARY_PRIORITY)==route->priority&&
           equal((void*)ORDINARY_CONTEXT,route->route,MNM_OR_ROUTE_BYTES);
}

static void ordinary_event(unsigned kind,const OrdinaryRoute* r,const unsigned* position){
    if(!ordinary_log||ordinary_events==MNM_OR_EVENT_LIMIT)return;
    unsigned row[MNM_OR_EVENT_WORDS]={
        kind,++ordinary_events,r->ticket,r->epoch,r->generation,r->order,r->submission,
        combat_live_slot,combat_live_identity.tick,r->args[3],r->args[4],r->args[5],
        r->shared,r->request,r->budget,get((void*)ORDINARY_SHARED),get((void*)ORDINARY_REQUEST),
        r->remaining,r->reason,r->hash,r->route[4],get((void*)(r->object+0xb8b)),
        get((void*)ORDINARY_CACHE),position?position[0]:0,position?position[1]:0,position?position[2]:0,
        r->start[0],r->start[1],r->start[2],r->tick,r->predecessor,0
    };
    row[31]=combat_live_hash(row,31*4);
    if(!combat_discovery_write(&ordinary_log,row,MNM_OR_EVENT_WORDS))ordinary_fault=1;
}

static void ordinary_route_begin(void* object){
    ordinary_thread=0;
    ordinary_pending.ticket=0;
    if(!ordinary_channel)return;
    if(!combat_route_owned_world(object)){
        ordinary_motion.ticket=ordinary_cached.ticket=0;
        return;
    }
    ordinary_thread=GetCurrentThreadId();
}

static void ordinary_route_sample(void){
    ordinary_thread=0;
    ordinary_pending.ticket=0;
    if(ordinary_cached.ticket&&!ordinary_current(&ordinary_cached))ordinary_cached.ticket=0;
    OrdinaryRoute* r=&ordinary_motion;
    if(!r->ticket)return;
    unsigned shape[64];
    if(!ordinary_current(r)||mnm_combat_actor(combat_trace_read,0,combat_live_identity.pool,combat_live_slot,shape)!=1||
       shape[1]!=17||!shape[3]||(int)shape[4]<=0||shape[2]!=r->owner){
        r->ticket=0;
        return;
    }
    if(equal(shape+8,r->start,12))return;
    for(unsigned i=0;i<r->route[4];++i){
        if(!equal(shape+8,r->route+5+i*7,12))continue;
        ordinary_event(OR_MOVED,r,shape+8);
        r->ticket=0;
        return;
    }
}

static int ordinary_route_search(const unsigned* regs){
    if(!combat_live_installed||ordinary_fault||!ordinary_log||
       ordinary_thread!=GetCurrentThreadId())return 0;
    const OrdinaryRoute* cache=&ordinary_cached;
    const unsigned predecessor=cache->ticket;
    ordinary_cached.ticket=0;
    unsigned entry[7];
    const unsigned stack=regs[3]+4;
    if(regs[6]!=ORDINARY_CONTEXT||!combat_trace_read(0,stack,entry,sizeof(entry))||
       entry[0]!=0x5131b8||entry[1]!=regs[2]||entry[2]!=1||entry[6]!=stack+56||
       entry[1]!=combat_live_identity.pool+combat_live_slot*0xe4b||!combat_live_sync()||
       combat_live_slot>=combat_live_rts[9]||entry[1]!=combat_live_identity.pool+combat_live_slot*0xe4b)return 0;
    const MnmLiveActor* actor=combat_live_identity.actors+combat_live_slot;
    if(!actor->order||actor->kind!=2||actor->pending||
       !actor->accepted_submission||!equal(entry+3,actor->xyz,12))return 0;

    const unsigned init=*(u8*)ORDINARY_INITIALIZE;
    const int resumed_mode=ordinary_version==MNM_OR_RESUMED_VERSION;
    if(init>1)return 0;
    if(init){
        if(get((void*)ORDINARY_CACHE)||actor->order==ordinary_attempted)return 0;
    }else if(!resumed_mode||!predecessor||!ordinary_current(cache)||
             combat_live_identity.tick<=cache->tick||!equal(entry+1,cache->args+1,20)||
             !ordinary_cache_matches(cache))return 0;
    const unsigned shared=get((void*)ORDINARY_SHARED),request=get((void*)ORDINARY_REQUEST);
    unsigned budget,shape[64],owner=get((void*)0x644520),d03;
    if(owner>=8||(!init&&request!=cache->request-cache->budget)||
       !mnm_combat_word(combat_trace_read,0,entry[6],&budget)||!budget||budget>MNM_OR_MAX_BUDGET||
       (int)shared<=0||(int)request<=0||budget!=(shared<request?shared:request)||
       mnm_combat_actor(combat_trace_read,0,combat_live_identity.pool,combat_live_slot,shape)!=1||
       shape[1]!=17||shape[2]!=owner||(int)shape[4]<=0||shape[6]!=2||shape[7]<1||shape[7]>5||
       shape[50]||shape[52]>3||shape[53]||shape[54]||shape[55]||equal(entry+3,shape+8,12)||
       !mnm_combat_word(combat_trace_read,0,entry[1]+0xd03,&d03)||d03||
       !ordinary_writable(ORDINARY_CONTEXT,0x269)||!ordinary_writable(entry[6],4)||
       get((void*)0x6c5494)!=100||get((void*)0x6c5498)!=100||get((void*)0x6c549c)!=25||
       entry[3]>=100||entry[4]>=100||entry[5]>=25||(!init&&!equal(shape+8,cache->start,12)))return 0;

    unsigned* q=ordinary_channel;
    const unsigned previous=__atomic_load_n(q+OR_REQUEST,__ATOMIC_RELAXED);
    if(previous>=(resumed_mode?MNM_OR_RESUMED_REQUESTS:8)||(!init&&previous!=predecessor)||
       __atomic_load_n(q+OR_READY,__ATOMIC_ACQUIRE)!=1||
       __atomic_load_n(q+OR_REPLY,__ATOMIC_ACQUIRE)!=previous)return 0;
    u8* payload=(u8*)q+MNM_OR_WORLD_OFFSET;
    const unsigned bytes=mnm_search_world(combat_trace_read,0,entry[1],entry+1,budget,
                                          payload,MNM_OR_WORLD_CAP);
    if(!bytes)return 0;
    OrdinaryRoute* r=&ordinary_pending;
    r->ticket=previous+1;r->object=entry[1];r->epoch=combat_live_identity.epoch;
    r->generation=actor->generation;r->order=actor->order;r->submission=actor->accepted_submission;
    r->cells=get((void*)0x6c54dc);r->terrain=get((void*)0x65660c);r->tick=combat_live_identity.tick;
    r->owner=owner;r->shared=shared;r->request=request;r->budget=budget;
    r->remaining=r->reason=r->hash=r->route[4]=0;
    r->predecessor=init?0:predecessor;
    copy(r->args,entry,sizeof(entry));
    copy(r->start,shape+8,12);
    ordinary_attempted=r->order;
    q[OR_BYTES]=bytes;q[OR_EPOCH]=r->epoch;q[OR_GENERATION]=r->generation;
    q[OR_ORDER]=r->order;q[OR_SUBMISSION]=r->submission;q[OR_TICK]=r->tick;q[OR_BUDGET]=budget;
    q[OR_WORLD_HASH]=combat_live_hash(payload,bytes);
    if(resumed_mode){q[OR_INIT]=init;q[OR_PREVIOUS]=r->predecessor;}
    __atomic_store_n(q+OR_REQUEST,r->ticket,__ATOMIC_RELEASE);

    const unsigned start=GetTickCount();
    unsigned sleeps=0;
    while(__atomic_load_n(q+OR_REPLY,__ATOMIC_ACQUIRE)!=r->ticket&&
          GetTickCount()-start<MNM_OR_WAIT_MS&&sleeps++<MNM_OR_WAIT_MS)Sleep(1);
    if(__atomic_load_n(q+OR_REPLY,__ATOMIC_ACQUIRE)!=r->ticket||GetTickCount()-start>=MNM_OR_WAIT_MS){
        r->reason=OR_DEADLINE;return 0;
    }
    if(q[OR_RESULT]==OR_DECLINED){r->reason=OR_NO_ROUTE;return 0;}
    r->reason=OR_INVALID_REPLY;
    const unsigned remaining=q[OR_REMAINING],priority=q[OR_PRIORITY],hash=q[OR_ROUTE_HASH];
    const int pending=resumed_mode&&q[OR_RESULT]==OR_PENDING;
    if(pending){
        if(remaining||shared!=budget||request<=budget||q[OR_BEST_CELL]>=250000)return 0;
    }else if(q[OR_RESULT]!=OR_COMPLETE||!remaining||remaining>=budget)return 0;
    const unsigned goal=entry[3]+100*entry[4]+10000*entry[5];
    if(resumed_mode&&!pending&&(q[OR_BEST_CELL]!=goal||q[OR_HEURISTIC]))return 0;
    copy(r->route,q+MNM_OR_WORDS,MNM_OR_ROUTE_BYTES);
    const unsigned count=r->route[4];
    if(count>16||r->route[3]||!equal(r->route,entry+3,12)||
       (!pending&&(!count||!equal(r->route+5+(count-1)*7,entry+3,12)))||
       combat_live_hash(r->route,MNM_OR_ROUTE_BYTES)!=hash)return 0;
    for(unsigned i=0;i<count;++i){
        const unsigned* step=r->route+5+7*i;
        if(step[0]>=100||step[1]>=100||step[2]>=25||step[3]>7||step[5]>1||step[6]>4)return 0;
    }
    r->reason=OR_STALE;
    unsigned arguments[7];
    if(!ordinary_current(r)||combat_live_identity.tick!=r->tick||
       !combat_trace_read(0,stack,arguments,sizeof(arguments))||!equal(entry,arguments,sizeof(entry))||
       get((void*)entry[6])!=budget||get((void*)ORDINARY_SHARED)!=shared||
       get((void*)ORDINARY_REQUEST)!=request||
       (init?(get((void*)ORDINARY_CACHE)||*(u8*)ORDINARY_INITIALIZE!=1):!ordinary_cache_matches(cache)))return 0;

    r->remaining=remaining;r->hash=hash;r->priority=priority;
    r->heuristic=pending?q[OR_HEURISTIC]:0;
    r->best=r->cells+12*(pending?q[OR_BEST_CELL]:goal);
    if(pending){
        r->reason=OR_EXPECT_CACHE;
        return 0;
    }
    if(mnm_search_world(combat_trace_read,0,r->object,entry+1,budget,ordinary_check,MNM_OR_WORLD_CAP)!=bytes||
       !equal(ordinary_check,payload,bytes)||!ordinary_writable(ORDINARY_CONTEXT,0x269)||
       !ordinary_writable(entry[6],4))return 0;

    /* Only a terminal result is ever written. The next legacy search
     * initializes and clears its own containers in its normal entry path. */
    copy((void*)ORDINARY_CONTEXT,r->route,MNM_OR_ROUTE_BYTES);
    *(u8*)ORDINARY_INITIALIZE=1;
    put((void*)ORDINARY_HEURISTIC,r->heuristic);
    put((void*)ORDINARY_BEST,r->best);
    put((void*)ORDINARY_PRIORITY,r->priority);
    put((void*)entry[6],remaining);
    r->reason=0;
    ordinary_event(OR_OFFERED,r,r->start);
    return 1;
}

int ordinary_route_try(const unsigned* regs){
    if(!ordinary_channel)return 0;
    const unsigned error=GetLastError();
    const int result=ordinary_route_search(regs);
    SetLastError(error);
    return result;
}

void ordinary_route_caller_return(const unsigned* regs){
    OrdinaryRoute* r=&ordinary_pending;
    if(!r->ticket||r->object!=regs[2]||ordinary_thread!=GetCurrentThreadId())return;
    const unsigned error=GetLastError();
    if(r->reason==OR_EXPECT_CACHE){
        if(ordinary_current(r)&&combat_live_identity.tick==r->tick&&
           get((void*)ORDINARY_SHARED)==0&&get((void*)ORDINARY_REQUEST)==r->request-r->budget&&
           ordinary_cache_matches(r)){
            copy(&ordinary_cached,r,sizeof(ordinary_cached));
            ordinary_event(OR_CACHED,r,0);
        }else{
            r->reason=OR_CACHE_DISAGREES;
            ordinary_event(OR_FALLBACK,r,0);
        }
    }else if(r->reason){
        ordinary_event(OR_FALLBACK,r,0);
    }else if(get((void*)ORDINARY_SHARED)==r->shared-(r->budget-r->remaining)&&
            get((void*)ORDINARY_REQUEST)==r->request-(r->budget-r->remaining)&&
            get((void*)ORDINARY_CACHE)==0&&get((void*)(r->object+0xb8b))==1&&
            equal((void*)(r->object+0x96b),r->route,MNM_OR_ROUTE_BYTES)){
        ordinary_event(OR_COPIED,r,0);
        copy(&ordinary_motion,r,sizeof(ordinary_motion));
    }else{
        ordinary_fault=1;
        ordinary_event(OR_MISMATCH,r,0);
    }
    r->ticket=0;
    SetLastError(error);
}

static void ordinary_route_close(void){
    ordinary_thread=ordinary_pending.ticket=ordinary_motion.ticket=ordinary_cached.ticket=0;
    if(ordinary_channel)UnmapViewOfFile(ordinary_channel);
    ordinary_channel=0;
    if(ordinary_check)HeapFree(GetProcessHeap(),0,ordinary_check);
    ordinary_check=0;
    if(ordinary_log){
        const unsigned footer[16]={OR_CLOSED,ordinary_events,ordinary_fault};
        combat_discovery_write(&ordinary_log,footer,16);
        if(ordinary_log)CloseHandle(ordinary_log);
        ordinary_log=0;
    }
}

static int ordinary_route_install(void){
    if(!combat_search_sites_match(1))return 0;
    const unsigned addresses[]={0x5131b3,0x513354},sizes[]={5,10};
    const unsigned targets[]={(unsigned)&ordinary_route_call,(unsigned)&ordinary_route_marker};
    const u8 original[2][10]={{0xe8,0x48,0x86,0x03,0x00},{0xc7,0x85,0x9c,6,0,0,0,0,0,0}};
    for(unsigned i=0;i<2;++i)
        if(!readable((void*)addresses[i],sizes[i])||!equal((void*)addresses[i],original[i],sizes[i]))return 0;
    unsigned old,discard;
    if(!VirtualProtect((void*)0x513000,4096,0x40,&old))return 0;
    for(unsigned i=0;i<2;++i){
        u8* p=(u8*)addresses[i];
        *p=i?0xe9:0xe8;put(p+1,targets[i]-addresses[i]-5);
        for(unsigned j=5;j<sizes[i];++j)p[j]=0x90;
    }
    const int ok=FlushInstructionCache(GetCurrentProcess(),(void*)0x513000,4096);
    if(!ok){
        for(unsigned i=0;i<2;++i)copy((void*)addresses[i],original[i],sizes[i]);
        FlushInstructionCache(GetCurrentProcess(),(void*)0x513000,4096);
    }
    return VirtualProtect((void*)0x513000,4096,old,&discard)&&ok;
}

static int ordinary_route_open(void){
    char path[2048];
    unsigned n=GetEnvironmentVariableA("MNM_ORDINARY_ROUTE_CHANNEL",path,sizeof(path));
    if(!n)return 1;
    if(n>=sizeof(path)||!combat_live_file||combat_route_channel||combat_search_file||move_search_probe)return 0;
    HANDLE file=CreateFileA(path,0xc0000000,3,0,3,0x80,0);
    if(file==(HANDLE)-1)return 0;
    unsigned high=0;
    const unsigned bytes=GetFileSize(file,&high);
    HANDLE mapping=!high&&bytes==MNM_OR_SIZE?CreateFileMappingA(file,0,4,0,0,0):0;
    CloseHandle(file);
    if(!mapping)return 0;
    ordinary_channel=MapViewOfFile(mapping,2,0,0,MNM_OR_SIZE);
    CloseHandle(mapping);
    if(!ordinary_channel)return 0;
    ordinary_version=ordinary_channel[OR_VERSION];
    if(ordinary_version!=MNM_OR_VERSION&&ordinary_version!=MNM_OR_RESUMED_VERSION)goto fail;
    const unsigned header[MNM_OR_WORDS]={MNM_OR_MAGIC,ordinary_version,MNM_OR_SIZE,combat_live_slot,1};
    if(!equal(ordinary_channel,header,sizeof(header)))goto fail;
    ordinary_check=HeapAlloc(GetProcessHeap(),0,MNM_OR_WORLD_CAP);
    if(!ordinary_check)goto fail;
    n=GetEnvironmentVariableA("MNM_ORDINARY_ROUTE_LOG",path,sizeof(path));
    if(!n||n>=sizeof(path))goto fail;
    ordinary_log=CreateFileA(path,0x40000000,1,0,1,0x80,0);
    if(ordinary_log==(HANDLE)-1){ordinary_log=0;goto fail;}
    const unsigned wire[16]={0x4f4d4e4d,ordinary_version==MNM_OR_RESUMED_VERSION?0x32304452:0x31304452,
                             ordinary_version,MNM_OR_EVENT_WORDS,combat_live_slot,MNM_OR_WAIT_MS,0x40209ca7};
    if(!combat_discovery_write(&ordinary_log,wire,16)||!ordinary_route_install())goto fail;
    return 1;
fail:
    ordinary_fault=1;
    ordinary_route_close();
    return 0;
}
