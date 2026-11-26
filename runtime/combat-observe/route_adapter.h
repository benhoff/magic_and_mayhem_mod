#include "route_application.h"
#include "../../protocols/include/mnm/combat_route_v1.h"

API void WIN Sleep(u32);
API int WIN HeapFree(HANDLE,u32,void*);

static unsigned* combat_route_channel;
static unsigned combat_route_thread, combat_route_last_tick, combat_route_applied_order;
static unsigned combat_route_attempted, combat_route_world, combat_route_map, combat_route_slot;
static unsigned combat_route_order_floor;
static unsigned char* combat_route_check;
static MnmCombatRouteApplication combat_route_application;

static int combat_route_owned_world(void* object) {
    return object==(void*)0x6cbb78&&readable(object,0x1031b)&&get(object)==0x5c5dd8&&
        get((u8*)object+4)==2&&get((void*)0x6f34e0)==(u32)object&&
        get((void*)0x689920)==5&&!get((void*)0x68991c)&&!get((void*)0x6c4634)&&
        !*(u8*)0x6c4859&&!((u8*)object)[0x100a0]&&!((u8*)object)[0x100a1];
}

static void combat_route_end(void) {
    __atomic_store_n(&combat_route_thread,0,__ATOMIC_RELEASE);
}

static void combat_route_begin(void* object) {
    if(!combat_route_channel||!combat_live_route_tracking)return;
    const unsigned map=get((void*)0x6c54dc);
    if(!combat_route_owned_world(object)||!map||!combat_live_sync()){
        combat_route_world=0;
        return;
    }
    if(!combat_route_world||map!=combat_route_map){
        combat_route_attempted=0;
        /* A new or interrupted World must witness a new accepted order. */
        combat_route_order_floor=combat_live_identity.serial;
    }
    combat_route_world=1;
    combat_route_map=map;
    if(!combat_live_installed&&!combat_live_install()){
        combat_live_route_tracking=0;
        return;
    }
    combat_route_channel[MNM_CR_GAME_STATUS]|=MNM_CR_WORLD;
    __atomic_store_n(&combat_route_thread,GetCurrentThreadId(),__ATOMIC_RELEASE);
}

static int combat_route_sample(unsigned object, unsigned* source, unsigned* enemy, unsigned* globals) {
    const unsigned slot=combat_route_slot;
    if(combat_live_error||combat_live_foreign||!combat_route_owned_world((void*)0x6cbb78)||!combat_live_sync()||
       !mnm_live_attack(&combat_live_identity,slot))
        return 0;
    const MnmLiveActor* actor=combat_live_identity.actors+slot;
    if(actor->order<=combat_route_order_floor||actor->order==combat_route_applied_order||
       !mnm_combat_globals(combat_trace_read,0,globals)||combat_route_map!=globals[2]||
       globals[0]!=combat_live_identity.pool||slot>=globals[1]||actor->target>=globals[1]||
       object!=globals[0]+slot*0xe4b||
       mnm_combat_actor(combat_trace_read,0,globals[0],slot,source)<=0||
       mnm_combat_actor(combat_trace_read,0,globals[0],actor->target,enemy)<=0)
        return 0;
    const unsigned* binding=combat_live_bindings[slot];
    if((int)source[4]<=0||source[1]!=17||source[14]!=3||source[17]!=actor->target||source[2]>=8||
       source[2]!=get((void*)0x644520)||source[2]!=binding[0]||
       source[5]!=binding[1]||source[1]!=binding[2]||
       source[50]||source[52]>3||source[53]||source[54]||source[55]||
       (int)enemy[4]<=0||enemy[2]>=8||enemy[2]==source[2]||
       enemy[2]!=binding[3]||enemy[5]!=binding[4]||enemy[1]!=binding[5]||
       enemy[29]||enemy[34]||enemy[35]||enemy[50]||enemy[52]>3||
       enemy[53]||enemy[54]||enemy[55])
        return 0;
    unsigned char relation=255;
    return combat_trace_read(0,0x643a80+source[2]*340+0x18+enemy[2],&relation,1)&&!relation;
}

static void combat_route_request(const unsigned* registers) {
    if(__atomic_load_n(&combat_route_thread,__ATOMIC_ACQUIRE)!=GetCurrentThreadId())return;
    unsigned* channel=combat_route_channel;
    const unsigned object=registers[6];
    if(object!=combat_live_identity.pool+combat_route_slot*0xe4b)return;
    channel[MNM_CR_GAME_STATUS]|=MNM_CR_SELECTED_CALL;
    if(mnm_live_attack(&combat_live_identity,combat_route_slot))
        channel[MNM_CR_GAME_STATUS]|=MNM_CR_ACCEPTED_ATTACK;
    const unsigned previous=__atomic_load_n(channel+MNM_CR_REQUEST,__ATOMIC_RELAXED);
    if(previous==~0u||__atomic_load_n(channel+MNM_CR_REPLY,__ATOMIC_ACQUIRE)!=previous)return;
    const unsigned tick=get((void*)0x6c4830);
    if(combat_route_attempted&&tick-combat_route_last_tick<MNM_CR_TICK_INTERVAL)return;

    const unsigned args_address=registers[3]+8;
    unsigned original[5],source[64],enemy[64],globals[8];
    if(!combat_trace_read(0,args_address,original,sizeof(original))||
       original[3]!=1||original[4]!=1||
       !combat_route_sample(object,source,enemy,globals))return;
    channel[MNM_CR_GAME_STATUS]|=MNM_CR_ELIGIBLE;
    combat_route_attempted=1;
    combat_route_last_tick=tick;
    unsigned char* payload=(unsigned char*)(channel+MNM_CR_HEADER_WORDS);
    /* MNMWLD01 follows the lower search ABI: actor, mode, XYZ. */
    const unsigned search_args[]={object,original[3],original[0],original[1],original[2]};
    unsigned bytes=mnm_search_world(combat_trace_read,0,object,search_args,MNM_CR_BUDGET,payload,MNM_CR_CAPACITY);
    if(!bytes){++channel[MNM_CR_REJECTED];return;}

    MnmCombatRouteObservation observation={globals[2],previous+1,{globals[4],globals[5],globals[6]},{0},{0}};
    for(unsigned i=0;i<6;++i){
        observation.source_pose[i]=source[8+i];
        observation.target_pose[i]=enemy[8+i];
    }
    const unsigned slot=combat_route_slot;
    const unsigned ticket=mnm_combat_route_observe(&combat_route_application,&combat_live_identity,slot,&observation);
    if(!ticket)return;
    const MnmCombatRouteBinding* binding=&combat_route_application.binding;
    channel[MNM_CR_PAYLOAD]=bytes;
    channel[MNM_CR_EPOCH]=binding->epoch;
    channel[MNM_CR_ORDER]=binding->order;
    channel[MNM_CR_ACTOR_GENERATION]=binding->actor_generation;
    channel[MNM_CR_TARGET]=binding->target;
    channel[MNM_CR_TARGET_GENERATION]=binding->target_generation;
    channel[MNM_CR_X]=enemy[8];
    channel[MNM_CR_Y]=enemy[9];
    channel[MNM_CR_Z]=enemy[10];
    channel[MNM_CR_WIDTH]=enemy[6];
    channel[MNM_CR_HEIGHT]=enemy[7];
    channel[MNM_CR_FINE]=enemy[13];
    __atomic_store_n(channel+MNM_CR_REQUEST,observation.revision,__ATOMIC_RELEASE);
    const unsigned start=GetTickCount();
    unsigned waiting=0;
    while(__atomic_load_n(channel+MNM_CR_REPLY,__ATOMIC_ACQUIRE)!=observation.revision){
        if(GetTickCount()-start>=MNM_CR_WAIT_MS||waiting++>=MNM_CR_WAIT_MS){
            ++channel[MNM_CR_TIMED_OUT];
            return;
        }
        Sleep(1);
    }
    if(GetTickCount()-start>=MNM_CR_WAIT_MS){++channel[MNM_CR_TIMED_OUT];return;}
    if(channel[MNM_CR_RESULT]==MNM_CR_HOLD){++channel[MNM_CR_HOLDS];return;}
    if(channel[MNM_CR_RESULT]!=MNM_CR_APPROACH||channel[MNM_CR_PATH_NODES]<2||
       channel[MNM_CR_WORK]>MNM_CR_BUDGET){
        ++channel[MNM_CR_REJECTED];
        return;
    }
    unsigned after_source[64],after_enemy[64],after_globals[8],arguments[5];
    if(!combat_route_sample(object,after_source,after_enemy,after_globals)||
       !equal(source,after_source,sizeof(source))||!equal(enemy,after_enemy,sizeof(enemy))||
       !equal(globals,after_globals,sizeof(globals))||
       mnm_search_world(combat_trace_read,0,object,search_args,MNM_CR_BUDGET,
                        combat_route_check,MNM_CR_CAPACITY)!=bytes||
       !equal(payload,combat_route_check,bytes)||
       !combat_trace_read(0,args_address,arguments,sizeof(arguments))||
       !mnm_combat_route_offer(&combat_route_application,ticket,original,channel+MNM_CR_GOAL_X)||
       !mnm_combat_route_apply(&combat_route_application,&combat_live_identity,slot,&observation,arguments)){
        ++channel[MNM_CR_REJECTED];
        return;
    }
    for(unsigned i=0;i<3;++i)put((void*)(args_address+i*4),arguments[i]);
    combat_route_applied_order=binding->order;
    channel[MNM_CR_APPLIED_REQUEST]=observation.revision;
    channel[MNM_CR_APPLIED_TICK]=tick;
    ++channel[MNM_CR_APPLIED];
}

static void combat_route_close(void) {
    combat_route_end();
    combat_live_route_tracking=0;
    combat_decision_route_request=0;
    if(combat_route_channel)UnmapViewOfFile(combat_route_channel);
    combat_route_channel=0;
    if(combat_route_check)HeapFree(GetProcessHeap(),0,combat_route_check);
    combat_route_check=0;
}

static int __attribute__((noinline)) combat_route_open(void) {
    char path[2048];
    const unsigned length=GetEnvironmentVariableA("MNM_COMBAT_ROUTE_CHANNEL",path,sizeof(path));
    if(!length||length>=sizeof(path))return 0;
    HANDLE file=CreateFileA(path,0xc0000000,3,0,3,0x80,0);
    if(file==(HANDLE)-1)return 0;
    unsigned high=0;
    HANDLE mapping=GetFileSize(file,&high)==MNM_CR_BYTES&&!high?
        CreateFileMappingA(file,0,4,0,0,0):0;
    CloseHandle(file);
    if(!mapping)return 0;
    unsigned* channel=MapViewOfFile(mapping,2,0,0,MNM_CR_BYTES);
    CloseHandle(mapping);
    if(!channel)return 0;
    if(channel[MNM_CR_SIGNATURE]!=MNM_CR_MAGIC||channel[MNM_CR_SCHEMA]!=MNM_CR_VERSION||
       channel[MNM_CR_LENGTH]!=MNM_CR_BYTES||channel[MNM_CR_ACTOR]>=256||
       __atomic_load_n(channel+MNM_CR_READY,__ATOMIC_ACQUIRE)!=1||
       channel[MNM_CR_REQUEST]||channel[MNM_CR_REPLY]){
        UnmapViewOfFile(channel);
        return 0;
    }
    combat_route_check=HeapAlloc(GetProcessHeap(),0,MNM_CR_CAPACITY);
    if(!combat_route_check){UnmapViewOfFile(channel);return 0;}
    combat_route_channel=channel;
    channel[MNM_CR_GAME_STATUS]=MNM_CR_MAPPED;
    combat_route_slot=channel[MNM_CR_ACTOR];
    combat_live_route_tracking=1;
    combat_decision_route_request=combat_route_request;
    return 1;
}
