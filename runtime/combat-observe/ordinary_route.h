/* Opt-in cached ordinary Move. The original caller owns budget debit, route
 * copy and markers. A declined request takes the same original CALL path. */
#include "../../protocols/include/mnm/ordinary_route_v1.h"
#include "../../protocols/include/mnm/terrain_handoff_ring.h"
#include "../../protocols/include/mnm/terrain_navigation_v1.h"
#include "../../protocols/include/mnm/world_continuous_checksum.h"
#include "ordinary_snapshot_copy.h"
#include "ordinary_deadline.h"
API int WIN QueryPerformanceCounter(void*);
API int WIN QueryPerformanceFrequency(void*);

extern void ordinary_route_call(void);
extern void ordinary_route_marker(void);
unsigned ordinary_route_original=0x54b800,ordinary_route_marker_continue=0x51335e;
enum { ORDINARY_CONTEXT=0x6c4bd0, ORDINARY_SHARED=0x6df188,
       ORDINARY_REQUEST=0x6df18c, ORDINARY_CACHE=0x6df184,
       ORDINARY_INITIALIZE=ORDINARY_CONTEXT+0x20c, ORDINARY_HEURISTIC=ORDINARY_CONTEXT+0x211,
       ORDINARY_BEST=ORDINARY_CONTEXT+0x215, ORDINARY_PRIORITY=ORDINARY_CONTEXT+0x265 };
typedef struct {
    unsigned ticket,object,epoch,generation,order,submission,cells,terrain,tick,owner,layers;
    unsigned args[7],start[3],shared,request,budget,remaining,reason,hash;
    unsigned predecessor,best,heuristic,priority,slot,late_retry;
    unsigned route[MNM_OR_ROUTE_BYTES/4];
} OrdinaryRoute;
static OrdinaryRoute ordinary_pending,ordinary_motion,ordinary_cached;
static unsigned* ordinary_channel;
static unsigned* ordinary_capture_timing;
static const u8* ordinary_terrain_ring;
static unsigned char* ordinary_check;
static HANDLE ordinary_log;
static unsigned ordinary_thread,ordinary_attempted,ordinary_events,ordinary_fault,ordinary_version;
static unsigned ordinary_actor_attempted[256],ordinary_epoch,ordinary_tick,ordinary_last_attempt;
static unsigned ordinary_frequency,ordinary_limit,ordinary_window;
static MnmOrdinaryDeadlines ordinary_deadlines;

static int ordinary_auto(void){return ordinary_version==MNM_OR_AUTOMATIC_VERSION;}
static unsigned ordinary_clock(void){
    unsigned value[2];
    return QueryPerformanceCounter(value)?(value[0]|1u):0;
}
static void ordinary_record_capture(unsigned order,unsigned bytes,const MnmSearchWorldTiming* timing,
                                    unsigned started,unsigned assembled,unsigned captured){
    if(!timing->cells_start||!timing->cells_end||!timing->catalog_end||!assembled||!captured)return;
    const unsigned total=captured-started;
    const unsigned cells=timing->cells_end-timing->cells_start;
    const unsigned catalog=timing->catalog_end-timing->cells_end;
    const unsigned checksum=captured-assembled;
    if(cells>total||catalog>total-cells||checksum>total-cells-catalog)return;
    unsigned* diagnostic=ordinary_capture_timing;
    const unsigned count=diagnostic[1];
    unsigned* row=diagnostic+MNM_OR_CAPTURE_TIMING_HEADER+count*MNM_OR_CAPTURE_TIMING_WORDS;
    row[OCT_ORDER]=order;
    row[OCT_BYTES]=bytes;
    row[OCT_TOTAL]=total;
    row[OCT_CELLS]=cells;
    row[OCT_CATALOG]=catalog;
    row[OCT_CHECKSUM]=checksum;
    row[OCT_OTHER]=total-cells-catalog-checksum;
    row[OCT_MISSED]=total>=ordinary_limit;
    __atomic_store_n(diagnostic+1,count+1,__ATOMIC_RELEASE);
}
static void ordinary_add(unsigned field,unsigned value){
    unsigned* word=ordinary_channel+field;
    *word=value>0xffffffffu-*word?0xffffffffu:*word+value;
}
static void ordinary_retire(void){
    ordinary_fault=1;
    combat_live_ordinary_tracking=0;
    if(ordinary_auto())ordinary_channel[OR_GAME_STATUS]|=OR_RETIRED;
}
static int ordinary_miss(unsigned order){
    ordinary_add(OR_MISSES,1);
    const unsigned missed_orders=mnm_ordinary_deadline_miss(&ordinary_deadlines,order);
    if(missed_orders>=MNM_OR_MISS_LIMIT)ordinary_retire();
    return missed_orders&&!ordinary_fault;
}
static int ordinary_route_read(void* context,u32 address,void* output,u32 bytes){
    (void)context;
    if(!address||address+bytes<address||!readable((void*)address,bytes))return 0;
    mnm_ordinary_snapshot_copy(output,(void*)address,bytes);
    return 1;
}
static int ordinary_cells_unchanged(unsigned address,const u8* output,const unsigned* start,unsigned layers){
    const unsigned side=MNM_ROUTE_WINDOW_SIDE,radius=MNM_ROUTE_WINDOW_RADIUS;
    const unsigned left=(start[0]+100-radius)%100,top=(start[1]+100-radius)%100;
    const unsigned first=side<100-left?side:100-left;
    const unsigned tail=side-first;
    if(!mnm_route_window_supported_depth(layers))return 0;
    const unsigned bytes=layers*10000*12;
    if(!address||address+bytes<address||!readable((void*)address,bytes))return 0;
    for(unsigned z=0;z<layers;++z)for(unsigned y=0;y<side;++y){
        const unsigned row=(top+y)%100;
        const u8* source=(void*)(address+12*(z*10000+row*100));
        if(!mnm_world_packet_equal_sse2(source+left*12,output,first*12)||
           (tail&&!mnm_world_packet_equal_sse2(source,output+first*12,tail*12)))return 0;
        output+=side*12;
    }
    return 1;
}
static unsigned ordinary_capture_cells(unsigned address,u8* output,const unsigned* start,unsigned layers){
    if(!mnm_route_window_supported_depth(layers))return 0;
    const unsigned bytes=layers*10000*12;
    if(!address||address+bytes<address||!readable((void*)address,bytes))return 0;
    const unsigned left=(start[0]+100-MNM_ROUTE_WINDOW_RADIUS)%100;
    const unsigned top=(start[1]+100-MNM_ROUTE_WINDOW_RADIUS)%100;
    return mnm_ordinary_copy_cell_window(output,(const u8*)address,left,top,layers);
}
static unsigned ordinary_terrain_reference(unsigned terrain,unsigned count,unsigned layers){
    const unsigned sequence=mnm_thr_committed(ordinary_terrain_ring);
    const u8* catalog=mnm_thr_catalog(ordinary_terrain_ring,sequence,100,100,layers,count);
    if(!catalog||!readable((void*)terrain,count*0x164))return 0;
    const u8* row=(void*)terrain;
    for(unsigned i=0;i<count;++i,row+=0x164,catalog+=MNM_TH_CATALOG){
        if(get(row+0x94)!=get(catalog+MNM_TH_CATALOG_CLASS)||
           ((row[0xb0]^catalog[MNM_TH_CATALOG_SUPPORT])&MNM_TNV_SUPPORT))return 0;
    }
    return mnm_thr_committed(ordinary_terrain_ring)==sequence?sequence:0;
}

static void ordinary_terrain_open(void){
    char path[2048],mode[2];
    // The compact wire remains opt-in pending live edited-map qualification.
    if(GetEnvironmentVariableA("MNM_NATIVE_ROUTE_CATALOG",mode,sizeof(mode))!=1||mode[0]!='1')return;
    const unsigned n=GetEnvironmentVariableA("MNM_LIVE_TERRAIN_RING",path,sizeof(path));
    if(!n||n>=sizeof(path))return;
    HANDLE file=CreateFileA(path,0x80000000,3,0,3,0x80,0);
    if(file==(HANDLE)-1)return;
    unsigned high=0;
    const unsigned size=GetFileSize(file,&high);
    HANDLE mapping=!high&&size==MNM_THR_BYTES?CreateFileMappingA(file,0,2,0,0,0):0;
    CloseHandle(file);
    if(!mapping)return;
    const u8* ring=MapViewOfFile(mapping,4,0,0,MNM_THR_BYTES);
    CloseHandle(mapping);
    if(!ring)return;
    if(!equal(ring,MNM_THR_MAGIC,8)||get(ring+8)!=MNM_THR_BYTES||get(ring+12)!=MNM_THR_STRIDE){
        UnmapViewOfFile((void*)ring);
        return;
    }
    ordinary_terrain_ring=ring;
}
static int ordinary_snapshot_unchanged(const OrdinaryRoute* route,const u8* packet,unsigned bytes){
    unsigned world[8];
    if(bytes<92||!mnm_combat_globals(combat_trace_read,0,world)||
       world[2]!=route->cells||world[4]!=get(packet+12)||world[5]!=get(packet+16)||
       world[6]!=route->layers||world[6]!=get(packet+20)||get((void*)0x6c54a0)!=get(packet+24)||
       get((void*)0x6c5c80)!=get(packet+28)||get((void*)0x6c007d)!=get(packet+52)||
       get((void*)0x5e15f0)!=get(packet+56))return 0;
    if(!readable((void*)route->object,0xd07))return 0;
    const unsigned type=get((void*)(route->object+0xa8)),profile=get((void*)(route->object+0xac));
    if(type>1024||!profile)return 0;
    const unsigned addresses[]={0x6cb942,0x6cb8c2,route->cells,route->terrain,route->object,
                                profile,0x6a5f80+type*0x5c9};
    unsigned offset=92;
    for(unsigned i=0;i<7;++i){
        const unsigned length=get(packet+64+i*4);
        if(length<4||length>bytes-offset)return 0;
        if(i==2){
            if(length!=MNM_ROUTE_WINDOW_SIDE*MNM_ROUTE_WINDOW_SIDE*route->layers*12||
               !ordinary_cells_unchanged(addresses[i],packet+offset,route->start,route->layers))return 0;
        }else if(i==3&&get(packet+4)==MNM_ROUTE_TERRAIN_REFERENCE_TAG){
            if(length!=MNM_ROUTE_TERRAIN_REFERENCE_BYTES||
               !get(packet+offset)||
               get(packet+offset)!=ordinary_terrain_reference(route->terrain,get(packet+offset+4),route->layers))return 0;
        }else if(!readable((void*)addresses[i],length)||
                 !mnm_world_packet_equal_sse2((void*)addresses[i],packet+offset,length))return 0;
        offset+=length;
    }
    return offset==bytes;
}
static int ordinary_in_range(const unsigned* start,const unsigned* goal){
    // An accepted route can contain 16 unit steps. The World wraps horizontally.
    for(unsigned axis=0;axis<2;++axis){
        if(start[axis]>=100)return 0;
        const unsigned delta=start[axis]>goal[axis]?start[axis]-goal[axis]:goal[axis]-start[axis];
        if(delta>16&&delta<100-16)return 0;
    }
    return 1;
}
static int ordinary_route_install(void);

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
    const MnmLiveActor* actor=combat_live_identity.actors+route->slot;
    return route->epoch==combat_live_identity.epoch&&route->generation==actor->generation&&
           route->order==actor->order&&actor->kind==2&&!actor->pending&&
           route->submission==actor->accepted_submission&&
           route->object==combat_live_identity.pool+route->slot*0xe4b&&
           route->cells==get((void*)0x6c54dc)&&route->terrain==get((void*)0x65660c)&&
           route->owner==get((void*)0x644520)&&route->layers==get((void*)0x6c549c);
}

/* The legacy receiver remains live after a real budget stop. Only its
 * checked, unchanged cache can authorize skipping a later lower call. */
static int ordinary_cache_key_matches(const OrdinaryRoute* route){
    return get((void*)ORDINARY_CACHE)==1&&*(u8*)ORDINARY_INITIALIZE==0&&
           equal((void*)0x6df190,route->args+3,12)&&
           get((void*)0x6df19c)==route->args[2]&&equal((void*)0x6df1a4,route->start,12);
}

static int ordinary_cache_matches(const OrdinaryRoute* route){
    return ordinary_cache_key_matches(route)&&
           get((void*)ORDINARY_BEST)==route->best&&get((void*)ORDINARY_HEURISTIC)==route->heuristic&&
           get((void*)ORDINARY_PRIORITY)==route->priority&&
           equal((void*)ORDINARY_CONTEXT,route->route,MNM_OR_ROUTE_BYTES);
}

static int ordinary_exhausted(const OrdinaryRoute* route){
    return ordinary_current(route)&&combat_live_identity.tick==route->tick&&
           get((void*)ORDINARY_SHARED)==0&&get((void*)ORDINARY_REQUEST)==route->request-route->budget;
}

/* A late reply can prove equality with the original exhausted cache on the
 * next tick. The current tick and every late terminal reply stay original. */
static int ordinary_late_reply_matches(const OrdinaryRoute* route,const unsigned* reply){
    return reply[OR_RESULT]==OR_PENDING&&!reply[OR_REMAINING]&&
           reply[OR_BEST_CELL]<route->layers*10000&&route->cells+12*reply[OR_BEST_CELL]==route->best&&
           reply[OR_HEURISTIC]==route->heuristic&&reply[OR_PRIORITY]==route->priority&&
           reply[OR_ROUTE_HASH]==route->hash&&
           equal(reply+MNM_OR_WORDS,route->route,MNM_OR_ROUTE_BYTES);
}

static void ordinary_event(unsigned kind,const OrdinaryRoute* r,const unsigned* position){
    if(!ordinary_log||ordinary_events==MNM_OR_EVENT_LIMIT)return;
    unsigned row[MNM_OR_EVENT_WORDS]={
        kind,++ordinary_events,r->ticket,r->epoch,r->generation,r->order,r->submission,
        r->slot,combat_live_identity.tick,r->args[3],r->args[4],r->args[5],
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
    if(!ordinary_channel||ordinary_fault)return;
    if(!combat_route_owned_world(object)){
        ordinary_motion.ticket=ordinary_cached.ticket=0;
        ordinary_window=0;
        return;
    }
    if(ordinary_auto()){
        if(!combat_live_sync())return;
        if(!combat_live_installed&&!combat_live_install()){ordinary_retire();return;}
        if(!(ordinary_channel[OR_GAME_STATUS]&OR_INSTALLED)){
            if(!ordinary_route_install()){ordinary_retire();return;}
            ordinary_channel[OR_GAME_STATUS]|=OR_INSTALLED;
        }
        if(!ordinary_window||ordinary_epoch!=combat_live_identity.epoch){
            ordinary_epoch=combat_live_identity.epoch;
            ordinary_last_attempt=combat_live_identity.serial;
            ordinary_cached.ticket=ordinary_motion.ticket=0;
        }
        ordinary_window=1;
    }
    ordinary_thread=GetCurrentThreadId();
}

static void ordinary_route_sample(void){
    ordinary_thread=0;
    ordinary_pending.ticket=0;
    if(ordinary_cached.ticket&&!ordinary_current(&ordinary_cached))ordinary_cached.ticket=0;
    OrdinaryRoute* r=&ordinary_motion;
    if(!r->ticket||!ordinary_log)return;
    unsigned shape[64];
    if(!ordinary_current(r)||mnm_combat_actor(combat_trace_read,0,combat_live_identity.pool,r->slot,shape)!=1||
       !shape[3]||(int)shape[4]<=0||shape[2]!=r->owner){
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
    const int automatic=ordinary_auto();
    if(!combat_live_installed||ordinary_fault||(!automatic&&!ordinary_log)||
       ordinary_thread!=GetCurrentThreadId())return 0;
    const OrdinaryRoute* cache=&ordinary_cached;
    const unsigned predecessor=cache->ticket;
    ordinary_cached.ticket=0;
    unsigned entry[7];
    unsigned slot=combat_live_slot;
    const unsigned stack=regs[3]+4;
    if(regs[6]!=ORDINARY_CONTEXT||!combat_trace_read(0,stack,entry,sizeof(entry))||
       entry[0]!=0x5131b8||entry[1]!=regs[2]||entry[2]!=1||entry[6]!=stack+56)return 0;
    const unsigned pool=combat_live_identity.pool;
    if(automatic){
        if(entry[1]<pool||(entry[1]-pool)%0xe4b||
           ordinary_tick==get((void*)0x6c4830))return 0;
        slot=(entry[1]-pool)/0xe4b;
        if(slot>=combat_live_rts[9])return 0;
        const MnmLiveActor* a=combat_live_identity.actors+slot;
        if(!a->accepted_submission||a->accepted_submission!=combat_live_player_moves[slot]||
           a->pending||a->kind!=2||a->order<=ordinary_last_attempt)return 0;
    }else if(entry[1]!=pool+slot*0xe4b)return 0;
    if(!combat_live_sync()||
       slot>=combat_live_rts[9]||entry[1]!=combat_live_identity.pool+slot*0xe4b)return 0;
    const MnmLiveActor* actor=combat_live_identity.actors+slot;
    if(!actor->order||actor->kind!=2||actor->pending||
       !actor->accepted_submission||!equal(entry+3,actor->xyz,12))return 0;
    if(automatic&&(actor->accepted_submission!=combat_live_player_moves[slot]||
       actor->order<=ordinary_last_attempt||combat_live_identity.tick==ordinary_tick))return 0;

    const unsigned init=*(u8*)ORDINARY_INITIALIZE;
    const int resumed_mode=ordinary_version>=MNM_OR_RESUMED_VERSION;
    if(init>1)return 0;
    if(init){
        if(get((void*)ORDINARY_CACHE)||
           actor->order==(automatic?ordinary_actor_attempted[slot]:ordinary_attempted))return 0;
    }else if(!resumed_mode||!predecessor||!ordinary_current(cache)||
             combat_live_identity.tick<=cache->tick||!equal(entry+1,cache->args+1,20)||
             !ordinary_cache_matches(cache))return 0;
    const unsigned shared=get((void*)ORDINARY_SHARED),request=get((void*)ORDINARY_REQUEST);
    const unsigned layers=get((void*)0x6c549c);
    unsigned budget,shape[64],owner=get((void*)0x644520),d03;
    if(owner>=8||(!init&&request!=cache->request-cache->budget)||
       !mnm_combat_word(combat_trace_read,0,entry[6],&budget)||!budget||budget>MNM_OR_MAX_BUDGET||
       (int)shared<=0||(int)request<=0||budget!=(shared<request?shared:request)||
       mnm_combat_actor(combat_trace_read,0,combat_live_identity.pool,slot,shape)!=1||
       (shape[1]!=17&&(!automatic||shape[1]!=10))||shape[2]!=owner||(int)shape[4]<=0||
       (shape[6]!=2&&!(automatic&&shape[1]==10&&shape[6]==1))||shape[7]<1||shape[7]>5||
       shape[50]||shape[52]>3||shape[53]||shape[54]||shape[55]||equal(entry+3,shape+8,12)||
       !mnm_combat_word(combat_trace_read,0,entry[1]+0xd03,&d03)||d03||
       !ordinary_writable(ORDINARY_CONTEXT,0x269)||!ordinary_writable(entry[6],4)||
       get((void*)0x6c5494)!=100||get((void*)0x6c5498)!=100||
       (automatic?!mnm_route_window_supported_depth(layers):layers!=MNM_ROUTE_WINDOW_MAX_LAYERS)||
       entry[3]>=100||entry[4]>=100||entry[5]>=layers||(!init&&!equal(shape+8,cache->start,12)))return 0;
    if(automatic&&!ordinary_in_range(shape+8,entry+3))return 0;

    unsigned* q=ordinary_channel;
    const unsigned previous=__atomic_load_n(q+OR_REQUEST,__ATOMIC_RELAXED);
    if(previous>=(automatic?0xffffffffu:resumed_mode?MNM_OR_RESUMED_REQUESTS:8)||(!init&&previous!=predecessor)||
       __atomic_load_n(q+OR_READY,__ATOMIC_ACQUIRE)!=1||
       __atomic_load_n(q+OR_REPLY,__ATOMIC_ACQUIRE)!=previous)return 0;
    if(!init&&cache->reason==OR_DEADLINE&&!ordinary_late_reply_matches(cache,q))return 0;
    u8* payload=(u8*)q+MNM_OR_WORLD_OFFSET;
    const unsigned started=automatic?ordinary_clock():0;
    if(automatic&&!started){ordinary_retire();return 0;}
    const MnmCombatRead read_world=automatic?ordinary_route_read:combat_trace_read;
    MnmSearchWorldTiming timing={ordinary_clock,0,0,0};
    const int profile=ordinary_capture_timing&&ordinary_capture_timing[1]<MNM_OR_CAPTURE_TIMING_LIMIT;
    const unsigned cap=automatic?MNM_OR_CAPTURE_TIMING_OFFSET-MNM_OR_WORLD_OFFSET:MNM_OR_WORLD_CAP;
    const unsigned bytes=mnm_search_world_capture(read_world,0,entry[1],entry+1,budget,payload,
        cap,automatic?ordinary_capture_cells:0,automatic?shape+8:0,
        automatic&&ordinary_terrain_ring?ordinary_terrain_reference:0,profile?&timing:0);
    if(automatic){
        ordinary_tick=combat_live_identity.tick;
        ordinary_actor_attempted[slot]=actor->order;
    }
    if(!bytes||get(payload+20)!=layers)return 0;
    const unsigned assembled=profile?ordinary_clock():0;
    q[OR_WORLD_HASH]=automatic?mnm_cont_crc32c(payload,bytes):combat_live_hash(payload,bytes);
    const unsigned captured=automatic?ordinary_clock():0;
    if(automatic){
        if(!captured){ordinary_retire();return 0;}
        ordinary_add(OR_CAPTURE_TICKS,captured-started);
        if(profile)ordinary_record_capture(actor->order,bytes,&timing,started,assembled,captured);
        if(captured-started>=ordinary_limit){ordinary_miss(actor->order);return 0;}
        q[OR_ACTOR]=slot;
    }
    OrdinaryRoute* r=&ordinary_pending;
    r->ticket=previous+1;r->object=entry[1];r->epoch=combat_live_identity.epoch;
    r->generation=actor->generation;r->order=actor->order;r->submission=actor->accepted_submission;
    r->cells=get((void*)0x6c54dc);r->terrain=get((void*)0x65660c);r->tick=combat_live_identity.tick;
    r->owner=owner;r->layers=layers;r->shared=shared;r->request=request;r->budget=budget;
    r->remaining=r->reason=r->hash=r->route[4]=r->late_retry=0;
    r->predecessor=init?0:predecessor;r->slot=slot;
    copy(r->args,entry,sizeof(entry));
    copy(r->start,shape+8,12);
    ordinary_attempted=r->order;
    q[OR_BYTES]=bytes;q[OR_EPOCH]=r->epoch;q[OR_GENERATION]=r->generation;
    q[OR_ORDER]=r->order;q[OR_SUBMISSION]=r->submission;q[OR_TICK]=r->tick;q[OR_BUDGET]=budget;
    if(resumed_mode){q[OR_INIT]=init;q[OR_PREVIOUS]=r->predecessor;}
    __atomic_store_n(q+OR_REQUEST,r->ticket,__ATOMIC_RELEASE);

    int late=0;
    if(automatic){
        unsigned now=captured;
        while(__atomic_load_n(q+OR_REPLY,__ATOMIC_ACQUIRE)!=r->ticket&&now&&now-started<ordinary_limit){
            Sleep(0);
            now=ordinary_clock();
        }
        now=ordinary_clock();
        if(now)ordinary_add(OR_WAIT_TICKS,now-captured);
        late=!now||now-started>=ordinary_limit;
    }else{
        const unsigned start=GetTickCount();
        unsigned sleeps=0;
        while(__atomic_load_n(q+OR_REPLY,__ATOMIC_ACQUIRE)!=r->ticket&&
              GetTickCount()-start<MNM_OR_WAIT_MS&&sleeps++<MNM_OR_WAIT_MS)Sleep(1);
        late=GetTickCount()-start>=MNM_OR_WAIT_MS;
    }
    if(__atomic_load_n(q+OR_REPLY,__ATOMIC_ACQUIRE)!=r->ticket||late){
        if(automatic)r->late_retry=ordinary_miss(r->order);
        r->reason=OR_DEADLINE;return 0;
    }
    if(q[OR_RESULT]==OR_DECLINED){mnm_ordinary_deadline_progress(&ordinary_deadlines);r->reason=OR_NO_ROUTE;return 0;}
    r->reason=OR_INVALID_REPLY;
    const unsigned remaining=q[OR_REMAINING],priority=q[OR_PRIORITY],hash=q[OR_ROUTE_HASH];
    const int pending=resumed_mode&&q[OR_RESULT]==OR_PENDING;
    if(pending){
        if(remaining||shared!=budget||request<=budget||q[OR_BEST_CELL]>=layers*10000)return 0;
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
        if(step[0]>=100||step[1]>=100||step[2]>=layers||step[3]>7||step[5]>1||step[6]>4)return 0;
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
    const unsigned checking=automatic?ordinary_clock():0;
    if(automatic&&!checking){ordinary_retire();return 0;}
    const int same_world=automatic?ordinary_snapshot_unchanged(r,payload,bytes):
        mnm_search_world(read_world,0,r->object,entry+1,budget,ordinary_check,MNM_OR_WORLD_CAP)==bytes&&
        equal(ordinary_check,payload,bytes);
    if(automatic){
        const unsigned checked=ordinary_clock();
        if(!checked){ordinary_retire();return 0;}
        ordinary_add(OR_CHECK_TICKS,checked-checking);
        if(checked-started>=ordinary_limit){ordinary_miss(r->order);r->reason=OR_DEADLINE;return 0;}
    }
    if(!same_world||!ordinary_writable(ORDINARY_CONTEXT,0x269)||!ordinary_writable(entry[6],4))return 0;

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
        if(ordinary_exhausted(r)&&ordinary_cache_matches(r)){
            copy(&ordinary_cached,r,sizeof(ordinary_cached));
            mnm_ordinary_deadline_progress(&ordinary_deadlines);
            ordinary_event(OR_CACHED,r,0);
        }else{
            r->reason=OR_CACHE_DISAGREES;
            ordinary_event(OR_FALLBACK,r,0);
        }
    }else if(r->reason){
        if(r->reason==OR_DEADLINE&&r->late_retry&&!ordinary_fault&&
           r->budget==r->shared&&r->request>r->budget&&
           ordinary_exhausted(r)&&ordinary_cache_key_matches(r)){
            copy(r->route,(void*)ORDINARY_CONTEXT,MNM_OR_ROUTE_BYTES);
            r->hash=combat_live_hash(r->route,MNM_OR_ROUTE_BYTES);
            r->best=get((void*)ORDINARY_BEST);
            r->heuristic=get((void*)ORDINARY_HEURISTIC);
            r->priority=get((void*)ORDINARY_PRIORITY);
            copy(&ordinary_cached,r,sizeof(ordinary_cached));
        }
        ordinary_event(OR_FALLBACK,r,0);
    }else if(get((void*)ORDINARY_SHARED)==r->shared-(r->budget-r->remaining)&&
            get((void*)ORDINARY_REQUEST)==r->request-(r->budget-r->remaining)&&
            get((void*)ORDINARY_CACHE)==0&&get((void*)(r->object+0xb8b))==1&&
            equal((void*)(r->object+0x96b),r->route,MNM_OR_ROUTE_BYTES)){
        ordinary_event(OR_COPIED,r,0);
        mnm_ordinary_deadline_progress(&ordinary_deadlines);
        if(ordinary_auto())ordinary_add(OR_DELIVERIES,1);
        if(ordinary_log)copy(&ordinary_motion,r,sizeof(ordinary_motion));
    }else{
        ordinary_retire();
        ordinary_event(OR_MISMATCH,r,0);
    }
    r->ticket=0;
    SetLastError(error);
}

static void ordinary_route_close(void){
    ordinary_thread=ordinary_pending.ticket=ordinary_motion.ticket=ordinary_cached.ticket=0;
    if(ordinary_channel)UnmapViewOfFile(ordinary_channel);
    ordinary_channel=ordinary_capture_timing=0;
    if(ordinary_terrain_ring)UnmapViewOfFile((void*)ordinary_terrain_ring);
    ordinary_terrain_ring=0;
    combat_live_ordinary_tracking=0;
    if(ordinary_check)HeapFree(GetProcessHeap(),0,ordinary_check);
    ordinary_check=0;
    if(ordinary_log){
        const unsigned footer[16]={OR_CLOSED,ordinary_events,ordinary_fault};
        combat_discovery_write(&ordinary_log,footer,16);
        if(ordinary_log)CloseHandle(ordinary_log);
        ordinary_log=0;
    }
}

static void ordinary_route_trace_end(unsigned reason){
    if(reason==2||!ordinary_auto())ordinary_route_close();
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
    if(n>=sizeof(path)||combat_search_file||move_search_probe)return 0;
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
    if(ordinary_auto()){
        unsigned a=1,b,c,d;
        __asm__("cpuid":"+a"(a),"=b"(b),"=c"(c),"=d"(d));
        if(!(c&(1u<<20))||!mnm_world_packet_sse2())goto fail;
        unsigned frequency[2];
        if(!QueryPerformanceFrequency(frequency)||frequency[1]||
           frequency[0]<1000000||frequency[0]>1000000000)goto fail;
        ordinary_frequency=frequency[0];
        ordinary_limit=(ordinary_frequency/1000)*(MNM_OR_AUTOMATIC_US/1000);
    }else if((ordinary_version!=MNM_OR_VERSION&&ordinary_version!=MNM_OR_RESUMED_VERSION)||
             !combat_live_file||combat_route_channel)goto fail;
    const unsigned header[MNM_OR_WORDS]={MNM_OR_MAGIC,ordinary_version,MNM_OR_SIZE,
                                        ordinary_auto()?MNM_OR_AUTOMATIC_SLOT:combat_live_slot,1};
    if(!equal(ordinary_channel,header,sizeof(header)))goto fail;
    if(!ordinary_auto()){
        ordinary_check=HeapAlloc(GetProcessHeap(),0,MNM_OR_WORLD_CAP);
        if(!ordinary_check)goto fail;
    }
    n=GetEnvironmentVariableA("MNM_ORDINARY_ROUTE_LOG",path,sizeof(path));
    if(ordinary_auto()&&!n){
        /* Fault the writable payload pages in before the first order. The
         * worker still waits for a ticket and only the game writes this span. */
        volatile u8* payload=(volatile u8*)ordinary_channel+MNM_OR_WORLD_OFFSET;
        for(unsigned offset=0;offset<MNM_OR_WORLD_CAP;offset+=4096)
            payload[offset]=payload[offset];
        payload[MNM_OR_WORLD_CAP-1]=payload[MNM_OR_WORLD_CAP-1];
        ordinary_terrain_open();
        char timing_mode[2];
        if(GetEnvironmentVariableA("MNM_ORDINARY_CAPTURE_TIMING",timing_mode,sizeof(timing_mode))==1&&timing_mode[0]=='1'){
            ordinary_capture_timing=ordinary_channel+MNM_OR_CAPTURE_TIMING_OFFSET/4;
            ordinary_capture_timing[0]=MNM_OR_CAPTURE_TIMING_MAGIC;
            ordinary_capture_timing[1]=0;
        }
        ordinary_channel[OR_GAME_CLOCK]=ordinary_frequency;
        ordinary_channel[OR_GAME_STATUS]=OR_MAPPED;
        combat_live_ordinary_tracking=1;
        return 1;
    }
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
