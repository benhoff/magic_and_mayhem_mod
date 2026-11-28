/* Production route admission with an authored World and a synchronous worker reply. */
#include "rts-controls-freestanding32.h"
#include "../runtime/combat-observe/live_identity.h"
#include "../protocols/include/mnm/combat_route_v2.h"

#define API extern
#define WIN __attribute__((stdcall))
typedef unsigned u32;
typedef unsigned char u8;
typedef void* HANDLE;
HANDLE CreateFileA(const char*,unsigned,unsigned,void*,unsigned,unsigned,HANDLE);
HANDLE CreateFileMappingA(HANDLE,void*,unsigned,unsigned,unsigned,const char*);
unsigned GetEnvironmentVariableA(const char*,char*,unsigned);
unsigned GetFileSize(HANDLE,unsigned*);
int CloseHandle(HANDLE);
void* MapViewOfFile(HANDLE,unsigned,unsigned,unsigned,unsigned);
int UnmapViewOfFile(const void*);
HANDLE GetProcessHeap(void);
void* HeapAlloc(HANDLE,unsigned,unsigned);

enum { caller=5, peer=9, target=2, pool=0x700000, cells=0x760000,
       world_clock=0x6c4830, object=pool+caller*0xe4b };
static unsigned clock_ms, reply_kind, stale_peer, bad_reply, checks;
static unsigned request_mode, approach_goal;
static unsigned words[MNM_CR_LARGE_GROUP_BYTES/4], stable[64*256];
static unsigned char comparison[MNM_CR_CAPACITY];
static MnmLiveIdentity combat_live_identity;
static unsigned combat_live_bindings[256][6];
static unsigned combat_live_route_tracking, combat_live_thread;
static unsigned combat_live_error, combat_live_foreign, combat_live_installed;
static void (*combat_live_attack_record)(unsigned,unsigned,unsigned);
static void (*combat_live_attack_accepted)(void);
static int (*combat_decision_route_request)(const unsigned*);
static int (*combat_decision_route_recover)(const unsigned*);
static unsigned GetCurrentThreadId(void){return 7;}
static unsigned GetLastError(void){return 0;}
static void SetLastError(unsigned error){(void)error;}
static unsigned GetTickCount(void){return clock_ms;}
static int combat_live_sync(void){return !combat_live_identity.failed;}
static int combat_live_install(void){return 1;}
static int combat_live_shared_submit(void){return 2;}
static int readable(const void* p,unsigned n){(void)p;(void)n;return 1;}
static int equal(const void* a,const void* b,unsigned n){return !memcmp(a,b,n);}
static void put(void* p,unsigned v){memcpy(p,&v,4);}
static unsigned get(const void* p){unsigned v;memcpy(&v,p,4);return v;}
static int combat_trace_read(void* ctx,unsigned addr,void* out,unsigned n){
    (void)ctx;memcpy(out,(const void*)addr,n);return 1;
}
static int mnm_combat_word(int(*read)(void*,unsigned,void*,unsigned),void* ctx,unsigned addr,unsigned* out){
    return read(ctx,addr,out,4);
}
static int mnm_combat_actor(int(*read)(void*,unsigned,void*,unsigned),void* ctx,unsigned base,unsigned slot,unsigned* out){
    (void)read;(void)ctx;assert(base==pool&&slot<256);memcpy(out,stable+64*slot,64*4);return 1;
}
static int mnm_combat_globals(int(*read)(void*,unsigned,void*,unsigned),void* ctx,unsigned* out){
    (void)read;(void)ctx;
    const unsigned globals[]={pool,256,cells,get((void*)world_clock),12,12,6,6};
    memcpy(out,globals,sizeof(globals));return 1;
}
static unsigned mnm_search_world(int(*read)(void*,unsigned,void*,unsigned),void* ctx,
                                 unsigned actor,const unsigned* args,unsigned budget,void* out,unsigned size){
    (void)read;(void)ctx;
    assert(actor==object&&args[0]==object&&args[1]<=1&&budget==MNM_CR_GROUP_BUDGET&&size>128);
    request_mode=args[1];
    memcpy(out,args,5*4);return 5*4;
}
static int mnm_search_world_actor(int(*read)(void*,unsigned,void*,unsigned),void* ctx,unsigned actor,void* out){
    (void)read;(void)ctx;memcpy(out,&actor,4);return 1;
}
void WIN Sleep(u32 ms){
    clock_ms+=ms;
    if(!reply_kind)return;
    if(stale_peer==1)mnm_live_submit(&combat_live_identity,peer,2,0,0);
    if(stale_peer==2)++stable[64*peer+8];
    words[MNM_CR_RESULT]=reply_kind==~0u?MNM_CR_DECLINED:reply_kind;
    words[MNM_CR_GOAL_X]=bad_reply?9:0;
    words[MNM_CR_GOAL_Y]=words[MNM_CR_GOAL_Z]=0;
    words[MNM_CR_PATH_NODES]=0;
    words[MNM_CR_WORK]=1;
    if(reply_kind==MNM_CR_APPROACH){
        words[MNM_CR_GOAL_X]=bad_reply?8:approach_goal;words[MNM_CR_GOAL_Y]=5;words[MNM_CR_GOAL_Z]=1;
        words[MNM_CR_PATH_NODES]=4;
    }
    if(reply_kind==MNM_CR_STAGE){
        words[MNM_CR_GOAL_X]=bad_reply==1?3:2;
        words[MNM_CR_GOAL_Y]=bad_reply==2?5:4;
        words[MNM_CR_GOAL_Z]=bad_reply==3?2:1;
        words[MNM_CR_PATH_NODES]=bad_reply==4?3:2;
    }
    words[MNM_CR_REPLY]=words[MNM_CR_REQUEST];
}
#include "../runtime/combat-observe/route_adapter.h"

#define CHECK(value) do { ++checks; assert(value); } while (0)
static unsigned frame[32], registers[8];
static void setup(void){
    unsigned reset[256]={0};
    memset(&combat_live_identity,0,sizeof(combat_live_identity));
    mnm_live_sync(&combat_live_identity,1,pool,10,reset);
    const unsigned participants[]={caller,peer};
    unsigned* enemy=stable+64*target;
    memset(stable,0,sizeof(stable));
    enemy[1]=17;enemy[2]=1;enemy[4]=100;enemy[5]=0x780000;
    enemy[6]=2;enemy[7]=2;enemy[8]=6;enemy[9]=6;enemy[10]=1;enemy[52]=1;
    for(unsigned i=0;i<2;++i){
        const unsigned slot=participants[i];
        mnm_live_commit(&combat_live_identity,slot,1,target,0);
        unsigned* actor=stable+64*slot;
        actor[1]=17;actor[4]=100;actor[5]=0x780000;actor[6]=2;actor[7]=2;
        actor[8]=2+i*2;actor[9]=4;actor[10]=1;actor[14]=3;actor[16]=15;actor[17]=target;
        actor[39]=1;actor[40]=1;actor[52]=1;
        const unsigned bindings[]={0,0x780000,17,1,0x780000,17};
        memcpy(combat_live_bindings[slot],bindings,sizeof(bindings));
        combat_route_members[i]=(MnmCombatRouteMember){.slot=slot,.cohort_order=i+1};
    }
    MnmCombatRouteMember* pin=combat_route_members+1;
    pin->applied_order=pin->cohort_order;pin->epoch=1;pin->generation=1;pin->target=target;
    pin->target_generation=1;pin->width=2;pin->height=2;
    memcpy(pin->target_pose,enemy+8,sizeof(pin->target_pose));
    const unsigned goal[]={4,4,1};
    memcpy(pin->goal,goal,sizeof(goal));memcpy(stable+64*peer+21,goal,sizeof(goal));
    memset(words,0,sizeof(words));
    memset(&combat_route_application,0,sizeof(combat_route_application));
    combat_route_thread=7;combat_route_map=cells;combat_route_count=2;combat_route_auto=1;
    combat_route_group_attempted=0;combat_route_batch.count=0;
    combat_route_layout=mnm_combat_group_layout(MNM_CR_MAX_LARGE_GROUP);
    combat_route_channel=words;combat_route_check=comparison;
    put((void*)0x6cbb78,0x5c5dd8);
    put((void*)0x6cbb7c,2);put((void*)0x6f34e0,0x6cbb78);put((void*)0x689920,5);
    put((void*)(pool+target*0xe4b+0x24),1);
    put((void*)world_clock,10);
    const unsigned args[]={6,5,1,1,1};
    memcpy(frame+2,args,sizeof(args));frame[19]=1;
    registers[2]=registers[6]=object;
    registers[3]=(unsigned)frame;
    clock_ms=stale_peer=bad_reply=0;reply_kind=MNM_CR_WAIT_SPACE;approach_goal=7;
}

static void waited_before_stage(void) {
    setup();
    stable[64*caller+8]=1;
    CHECK(combat_route_request(registers));
    put((void*)world_clock,20);
    reply_kind=MNM_CR_STAGE;
}

static void stage_checks(void) {
    MnmCombatRouteMember* member=combat_route_members;
    unsigned* actor=stable+64*caller;
    unsigned* enemy=stable+64*target;
    unsigned globals[]={pool,256,cells,20,12,12,6,6};

    setup();actor[8]=1;reply_kind=MNM_CR_STAGE;
    CHECK(!combat_route_request(registers)&&!member->staged_for_space&&frame[2]==6);
    waited_before_stage();
    CHECK(!combat_route_request(registers)&&member->staged_for_space&&member->staging_for_space);
    CHECK(frame[2]==2&&frame[3]==4&&frame[4]==1&&frame[5]==1&&frame[6]==1);
    CHECK(words[combat_route_layout.rows]==MNM_CR_GROUP_WAITING);
    CHECK(words[MNM_CR_GAME_STATUS]&MNM_CR_STAGED_FOR_SPACE);
    CHECK(!words[MNM_CR_APPLIED]&&!words[combat_route_layout.receipts]&&!member->applied_order);
    CHECK(member->space_waits==1&&mnm_live_attack(&combat_live_identity,caller));
    memcpy(actor+21,member->goal,sizeof(member->goal));
    actor[25]=1;
    CHECK(combat_route_member_kind(member,actor,enemy,globals,peer)==MNM_CR_GROUP_STAGE_PIN);
    CHECK(combat_route_member_kind(member,actor,enemy,globals,caller)==MNM_CR_GROUP_ABSENT);
    ++actor[21];
    CHECK(combat_route_member_kind(member,actor,enemy,globals,peer)==MNM_CR_GROUP_PEER);
    --actor[21];
    actor[24]=actor[25];actor[8]=2;
    CHECK(combat_route_member_kind(member,actor,enemy,globals,peer)==MNM_CR_GROUP_PEER);
    put((void*)world_clock,30);
    reply_kind=MNM_CR_APPROACH;
    CHECK(!combat_route_request(registers)&&words[MNM_CR_APPLIED]==1);
    CHECK(frame[2]==7&&frame[3]==5&&frame[4]==1&&words[combat_route_layout.receipts]==member->cohort_order);
    CHECK(member->applied_order==member->cohort_order&&!member->staging_for_space);

    waited_before_stage();
    CHECK(!combat_route_request(registers)&&member->staged_for_space);
    put((void*)world_clock,30);
    actor[8]=2;frame[2]=6;
    CHECK(!combat_route_request(registers)&&frame[2]==6&&
          words[combat_route_layout.rows]==MNM_CR_GROUP_PEER);
    for(unsigned invalid=1;invalid<=4;++invalid){
        waited_before_stage();bad_reply=invalid;
        CHECK(!combat_route_request(registers)&&!member->staged_for_space&&frame[2]==6);
    }
    waited_before_stage();frame[19]=2;
    CHECK(!combat_route_request(registers)&&!member->staged_for_space&&frame[2]==6);
    waited_before_stage();stale_peer=1;
    CHECK(!combat_route_request(registers)&&!member->staged_for_space&&frame[2]==6);
    waited_before_stage();mnm_live_submit(&combat_live_identity,caller,3,0,0);
    CHECK(!combat_route_request(registers)&&!member->staged_for_space&&words[MNM_CR_REQUEST]==1);
}

static void phase_two_arguments(unsigned tick) {
    const unsigned arguments[]={6,6,1,0,1};
    memcpy(frame+2,arguments,sizeof(arguments));
    put((void*)world_clock,tick);
}

static void fighting_route_after_wait(void) {
    setup();
    CHECK(combat_route_request(registers));
    put((void*)world_clock,20);
    reply_kind=MNM_CR_APPROACH;
    CHECK(!combat_route_request(registers)&&words[MNM_CR_APPLIED]==1);
    MnmCombatRouteMember* member=combat_route_members;
    unsigned* actor=stable+64*caller;
    memcpy(actor+21,member->goal,sizeof(member->goal));
    actor[25]=4;actor[29]=1;actor[39]=2;actor[40]=0;
    frame[19]=2;
    phase_two_arguments(21);
}

static void phase_two_checks(void) {
    MnmCombatRouteMember* member=combat_route_members;
    unsigned* actor=stable+64*caller;
    unsigned* enemy=stable+64*target;
    fighting_route_after_wait();
    CHECK(!combat_route_request(registers)&&request_mode==0&&frame[2]==7&&frame[3]==5);
    CHECK(frame[5]==0&&frame[6]==1&&words[combat_route_layout.rows]==MNM_CR_GROUP_CONTINUE);
    phase_two_arguments(22);
    CHECK(!combat_route_request(registers)&&frame[2]==7&&frame[3]==5&&words[MNM_CR_APPLIED]==3);
    CHECK(words[combat_route_layout.receipts]==member->cohort_order&&
          words[combat_route_layout.receipts+4]==20);
    phase_two_arguments(22);
    CHECK(!combat_route_request(registers)&&frame[2]==6&&words[MNM_CR_APPLIED]==3);

    fighting_route_after_wait();reply_kind=~0u;
    CHECK(!combat_route_request(registers)&&frame[2]==6&&words[MNM_CR_REQUEST]==3&&words[MNM_CR_APPLIED]==1);
    phase_two_arguments(22);reply_kind=MNM_CR_APPROACH;
    CHECK(!combat_route_request(registers)&&frame[2]==6&&words[MNM_CR_REQUEST]==3);
    fighting_route_after_wait();bad_reply=1;
    CHECK(!combat_route_request(registers)&&frame[2]==6&&words[MNM_CR_APPLIED]==1);
    fighting_route_after_wait();++enemy[8];++frame[2];
    CHECK(!combat_route_request(registers)&&frame[2]==7&&words[MNM_CR_REQUEST]==2);
    fighting_route_after_wait();++enemy[13];
    CHECK(!combat_route_request(registers)&&frame[2]==6&&words[MNM_CR_REQUEST]==2);
    fighting_route_after_wait();++actor[21];
    CHECK(!combat_route_request(registers)&&frame[2]==6&&words[MNM_CR_REQUEST]==2);
    fighting_route_after_wait();actor[24]=1;
    CHECK(!combat_route_request(registers)&&frame[2]==6&&words[MNM_CR_REQUEST]==2);
    fighting_route_after_wait();actor[34]=1;
    CHECK(!combat_route_request(registers)&&frame[2]==6&&words[MNM_CR_REQUEST]==2);
    fighting_route_after_wait();frame[19]=1;
    CHECK(!combat_route_request(registers)&&frame[2]==6&&words[MNM_CR_REQUEST]==2);
    fighting_route_after_wait();mnm_live_submit(&combat_live_identity,caller,3,0,0);
    CHECK(!combat_route_request(registers)&&frame[2]==6&&words[MNM_CR_REQUEST]==2);
    fighting_route_after_wait();mnm_live_submit(&combat_live_identity,caller,1,peer,0);
    CHECK(!combat_route_request(registers)&&frame[2]==6&&words[MNM_CR_REQUEST]==2);
    fighting_route_after_wait();phase_two_arguments(20+MNM_CR_TICK_INTERVAL);
    CHECK(!combat_route_request(registers)&&frame[2]==6&&words[MNM_CR_REQUEST]==2);
    fighting_route_after_wait();member->capacity_approach_tick=0;
    CHECK(!combat_route_request(registers)&&frame[2]==6&&words[MNM_CR_REQUEST]==2);
}

static void occupied_reservation(void) {
    setup();
    reply_kind=MNM_CR_APPROACH;
    approach_goal=8;
    CHECK(!combat_route_request(registers)&&frame[2]==8&&words[MNM_CR_APPLIED]==1);
    MnmCombatRouteMember* member=combat_route_members;
    unsigned* actor=stable+64*caller;
    unsigned* ally=stable+64*peer;
    memcpy(actor+21,member->goal,sizeof(member->goal));
    actor[24]=2;
    actor[25]=4;
    actor[29]=1;
    ally[8]=9;
    ally[9]=6;
    frame[2]=6;
    put((void*)world_clock,30);
    approach_goal=7;
}

static void reservation_repair_checks(void) {
    MnmCombatRouteMember* member=combat_route_members;
    unsigned* actor=stable+64*caller;
    unsigned* ally=stable+64*peer;
    occupied_reservation();
    member->space_waits=1;
    member->capacity_approach_tick=10;
    CHECK(!combat_route_request(registers)&&frame[2]==7&&words[MNM_CR_APPLIED]==2);
    const unsigned row=combat_route_layout.rows;
    const unsigned receipt=combat_route_layout.receipts;
    CHECK(words[row+MNM_CR_GROUP_KIND]==MNM_CR_GROUP_OCCUPIED_REPAIR);
    CHECK(words[row+MNM_CR_GROUP_X]==8&&words[row+MNM_CR_GROUP_Y]==5&&words[row+MNM_CR_GROUP_Z]==1);
    CHECK(words[row+MNM_CR_GROUP_TOKEN]==object&&request_mode==1);
    CHECK(words[receipt]==member->cohort_order&&words[receipt+1]==7&&words[receipt+4]==30);
    CHECK(member->goal[0]==7&&member->reservation_replanned&&!member->capacity_approach_tick);
    CHECK(combat_route_members[1].applied_order==2&&mnm_live_attack(&combat_live_identity,caller));
    const unsigned globals[]={pool,256,cells,30,12,12,6,6};
    CHECK(combat_route_member_kind(member,actor,stable+64*target,globals,peer)==MNM_CR_GROUP_ABSENT);
    memcpy(actor+21,member->goal,sizeof(member->goal));
    CHECK(combat_route_member_kind(member,actor,stable+64*target,globals,peer)==MNM_CR_GROUP_PIN);
    ally[8]=8;
    frame[2]=6;
    put((void*)world_clock,50);
    approach_goal=8;
    CHECK(!combat_route_request(registers)&&frame[2]==6&&words[MNM_CR_APPLIED]==2);
    CHECK(words[row+MNM_CR_GROUP_KIND]==MNM_CR_GROUP_CONTINUE);

    occupied_reservation();approach_goal=8;
    CHECK(!combat_route_request(registers)&&frame[2]==6&&words[MNM_CR_APPLIED]==1);
    CHECK(member->goal[0]==8&&!member->reservation_replanned);
    occupied_reservation();reply_kind=~0u;
    CHECK(!combat_route_request(registers)&&frame[2]==6&&member->goal[0]==8&&!member->reservation_replanned);
    occupied_reservation();reply_kind=0;
    CHECK(!combat_route_request(registers)&&frame[2]==6&&member->goal[0]==8&&!member->reservation_replanned);
    occupied_reservation();stale_peer=1;
    CHECK(!combat_route_request(registers)&&frame[2]==6&&member->goal[0]==8&&!member->reservation_replanned);
    occupied_reservation();stale_peer=2;
    CHECK(!combat_route_request(registers)&&frame[2]==6&&member->goal[0]==8&&!member->reservation_replanned);
    occupied_reservation();member->goal[0]=actor[21]=11;ally[8]=0;
    CHECK(!combat_route_request(registers)&&frame[2]==7&&member->reservation_replanned);
    CHECK(words[row+MNM_CR_GROUP_KIND]==MNM_CR_GROUP_OCCUPIED_REPAIR&&words[row+MNM_CR_GROUP_X]==11);
    occupied_reservation();combat_route_layout=mnm_combat_group_layout(MNM_CR_MAX_GROUP);
    CHECK(combat_route_member_kind(member,actor,stable+64*target,globals,caller)==MNM_CR_GROUP_CONTINUE);
    occupied_reservation();ally[10]=3;
    CHECK(!combat_route_request(registers)&&frame[2]==6&&words[row+MNM_CR_GROUP_KIND]==MNM_CR_GROUP_CONTINUE);
    occupied_reservation();ally[8]=10;
    CHECK(!combat_route_request(registers)&&frame[2]==6&&words[row+MNM_CR_GROUP_KIND]==MNM_CR_GROUP_CONTINUE);
    occupied_reservation();actor[24]=0;
    CHECK(!combat_route_request(registers)&&frame[2]==6&&words[row+MNM_CR_GROUP_KIND]==MNM_CR_GROUP_CONTINUE);
    occupied_reservation();actor[24]=actor[25];
    CHECK(!combat_route_request(registers)&&frame[2]==6&&words[row+MNM_CR_GROUP_KIND]==MNM_CR_GROUP_CONTINUE);
    occupied_reservation();frame[19]=2;
    CHECK(!combat_route_request(registers)&&frame[2]==6&&words[MNM_CR_REQUEST]==1);
    occupied_reservation();++stable[64*target+13];
    CHECK(!combat_route_request(registers)&&frame[2]==6&&words[row+MNM_CR_GROUP_KIND]==MNM_CR_GROUP_CONTINUE);
    occupied_reservation();mnm_live_submit(&combat_live_identity,caller,3,0,0);
    CHECK(!combat_route_request(registers)&&frame[2]==6&&words[MNM_CR_REQUEST]==1);
    occupied_reservation();mnm_live_submit(&combat_live_identity,caller,1,peer,0);
    CHECK(!combat_route_request(registers)&&frame[2]==6&&words[MNM_CR_REQUEST]==1);
}

static void occupied_reservation_wait_checks(void) {
    MnmCombatRouteMember* member=combat_route_members;
    unsigned* actor=stable+64*caller;
    unsigned* ally=stable+64*peer;
    occupied_reservation();
    const unsigned row=combat_route_layout.rows;
    const unsigned receipt=combat_route_layout.receipts;
    reply_kind=MNM_CR_WAIT_SPACE;
    CHECK(combat_route_request(registers)&&words[row]==MNM_CR_GROUP_OCCUPIED_REPAIR);
    CHECK(words[receipt]==member->cohort_order&&words[receipt+1]==8&&words[MNM_CR_APPLIED]==1);
    CHECK(frame[2]==6&&member->goal[0]==8&&actor[24]==2&&actor[25]==4);
    CHECK(member->waiting_for_space&&member->space_waits==1&&mnm_live_attack(&combat_live_identity,caller));
    CHECK(!member->reservation_replanned&&!combat_route_last_request.object);
    put((void*)world_clock,40);
    CHECK(combat_route_request(registers)&&member->space_waits==2);
    put((void*)world_clock,50);
    ally[8]=10;
    approach_goal=8;
    reply_kind=MNM_CR_APPROACH;
    CHECK(!combat_route_request(registers)&&words[row]==MNM_CR_GROUP_CONTINUE);
    CHECK(frame[2]==8&&words[MNM_CR_APPLIED]==2&&words[receipt]==member->cohort_order);
    CHECK(!member->waiting_for_space&&!member->reservation_replanned);

    occupied_reservation();reply_kind=MNM_CR_WAIT_SPACE;member->space_waits=MNM_CR_MAX_SPACE_WAITS;
    CHECK(!combat_route_request(registers)&&frame[2]==6&&!member->waiting_for_space);
    CHECK(member->space_waits==MNM_CR_MAX_SPACE_WAITS);
    occupied_reservation();reply_kind=MNM_CR_WAIT_SPACE;bad_reply=1;
    CHECK(!combat_route_request(registers)&&frame[2]==6&&!member->space_waits);
    occupied_reservation();reply_kind=MNM_CR_WAIT_SPACE;stale_peer=2;
    CHECK(!combat_route_request(registers)&&frame[2]==6&&!member->space_waits);
    occupied_reservation();reply_kind=MNM_CR_WAIT_SPACE;actor[24]=0;
    CHECK(!combat_route_request(registers)&&frame[2]==6&&!member->space_waits);
}

static void wait_before_departure(void) {
    occupied_reservation();
    reply_kind=MNM_CR_WAIT_SPACE;
    CHECK(combat_route_request(registers));
    CHECK(combat_route_members[0].departure.slot==peer&&combat_route_members[0].departure.attack_order==2);
}

static void move_blocker(void) {
    const unsigned goal[]={11,4,1};
    mnm_live_commit(&combat_live_identity,peer,2,0,goal);
    stable[64*peer+14]=2;
}

static void departure_checks(void) {
    MnmCombatRouteMember* member=combat_route_members;
    unsigned* ally=stable+64*peer;
    wait_before_departure();move_blocker();
    const unsigned old_order=member->applied_order;
    const unsigned replies=words[MNM_CR_REQUEST];
    const unsigned ticks[]={39,48,57,66,75,84};
    for(unsigned i=0;i<sizeof(ticks)/sizeof(ticks[0]);++i){
        put((void*)world_clock,ticks[i]);
        if(i>=3)ally[11]+=2;
        CHECK(combat_route_request(registers)&&member->waiting_for_space);
        CHECK(words[MNM_CR_REQUEST]==replies&&member->space_waits==1&&frame[2]==6);
    }
    CHECK(words[MNM_CR_GAME_STATUS]&MNM_CR_WAITED_FOR_DEPARTURE);
    CHECK(member->departure.start==39&&member->departure.last_progress==84);
    put((void*)world_clock,93);ally[8]=10;
    approach_goal=8;reply_kind=MNM_CR_APPROACH;
    CHECK(!combat_route_request(registers)&&frame[2]==8&&words[MNM_CR_APPLIED]==2);
    CHECK(words[combat_route_layout.rows]==MNM_CR_GROUP_DEPARTURE_CONTINUE);
    CHECK(words[combat_route_layout.rows+MNM_CR_GROUP_ROW_WORDS]==MNM_CR_GROUP_ABSENT);
    CHECK(member->applied_order==old_order&&member->capacity_approach_tick==93);
    CHECK(!member->departure.generation&&member->departure.used);
    CHECK(words[MNM_CR_GAME_STATUS]&MNM_CR_APPLIED_DEPARTURE_CONTINUATION);

    wait_before_departure();move_blocker();
    put((void*)world_clock,39);CHECK(combat_route_request(registers));
    put((void*)world_clock,48);ally[8]=10;
    approach_goal=8;reply_kind=MNM_CR_APPROACH;
    frame[2]=8;frame[3]=5;
    CHECK(!combat_route_request(registers)&&frame[2]==8&&frame[3]==5&&frame[4]==1);
    CHECK(words[MNM_CR_APPLIED]==2&&words[MNM_CR_APPLIED_REQUEST]==3);
    CHECK(words[MNM_CR_GAME_STATUS]&MNM_CR_APPLIED_DEPARTURE_CONTINUATION);
    CHECK(member->capacity_approach_tick==48&&!member->departure.generation&&member->departure.used);

    wait_before_departure();move_blocker();
    put((void*)world_clock,39);CHECK(combat_route_request(registers));
    put((void*)world_clock,71);CHECK(!combat_route_request(registers)&&!member->waiting_for_space&&!member->departure.generation);
    CHECK(frame[2]==6&&words[MNM_CR_REQUEST]==2);

    wait_before_departure();move_blocker();
    for(unsigned tick=39;tick<103;tick+=9){
        ++ally[11];put((void*)world_clock,tick);CHECK(combat_route_request(registers));
    }
    put((void*)world_clock,103);++ally[11];
    CHECK(!combat_route_request(registers)&&!member->waiting_for_space&&!member->departure.generation);

    wait_before_departure();
    const unsigned move[]={11,4,1};
    mnm_live_submit(&combat_live_identity,peer,2,0,move);
    put((void*)world_clock,39);CHECK(combat_route_request(registers)&&member->departure.move_submission);
    move_blocker();put((void*)world_clock,48);
    CHECK(combat_route_request(registers)&&member->departure.move_order==combat_live_identity.actors[peer].order);
    mnm_live_submit(&combat_live_identity,peer,2,0,move);
    put((void*)world_clock,57);CHECK(!combat_route_request(registers)&&!member->departure.generation);

    wait_before_departure();move_blocker();mnm_live_birth(&combat_live_identity,peer);
    put((void*)world_clock,39);CHECK(!combat_route_request(registers)&&!member->departure.used);
    wait_before_departure();move_blocker();mnm_live_submit(&combat_live_identity,caller,3,0,0);
    put((void*)world_clock,39);CHECK(!combat_route_request(registers)&&!member->departure.used);
    wait_before_departure();move_blocker();++stable[64*target+13];
    put((void*)world_clock,39);CHECK(!combat_route_request(registers)&&!member->departure.used);
    wait_before_departure();move_blocker();
    put((void*)world_clock,39);CHECK(combat_route_request(registers));
    put((void*)world_clock,48);ally[8]=10;
    approach_goal=8;reply_kind=MNM_CR_APPROACH;stale_peer=1;
    CHECK(!combat_route_request(registers)&&frame[2]==6&&words[MNM_CR_APPLIED]==1);
}

int main(void){
    CHECK(mmap((void*)0x600000,0x200000,3,MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED_NOREPLACE,-1,0)==(void*)0x600000);
    setup();
    for(unsigned i=0;i<MNM_CR_MAX_SPACE_WAITS;++i){
        put((void*)world_clock,10+i*10);
        CHECK(combat_route_request(registers));
        CHECK(combat_route_members[0].space_waits==i+1);
        CHECK(combat_route_members[0].recovery_count==0&&combat_route_members[1].applied_order==2);
        CHECK(frame[2]==6&&frame[3]==5&&frame[4]==1);
    }
    CHECK(words[MNM_CR_GAME_STATUS]&MNM_CR_WAITED_FOR_SPACE);
    put((void*)world_clock,70);
    CHECK(!combat_route_request(registers)&&!combat_route_members[0].waiting_for_space);
    CHECK(combat_route_members[0].space_waits==MNM_CR_MAX_SPACE_WAITS);
    setup();
    CHECK(combat_route_request(registers));
    put((void*)world_clock,20);
    reply_kind=MNM_CR_APPROACH;
    CHECK(!combat_route_request(registers)&&!combat_route_members[0].waiting_for_space);
    CHECK(frame[2]==7&&frame[3]==5&&frame[4]==1&&words[MNM_CR_APPLIED]==1);
    unsigned* actor=stable+64*caller;
    /* The engine retains a consumed path's count and cursor until replacement. */
    setup();actor[24]=actor[25]=5;
    CHECK(combat_route_request(registers)&&combat_route_members[0].waiting_for_space);
    setup();actor[24]=4;actor[25]=5;
    CHECK(!combat_route_request(registers)&&!combat_route_members[0].space_waits);
    setup();actor[24]=actor[25]=17;
    CHECK(!combat_route_request(registers)&&!combat_route_members[0].space_waits);
    setup();actor[24]=actor[25]=5;actor[34]=1;
    CHECK(!combat_route_request(registers)&&!combat_route_members[0].space_waits);
    setup();stale_peer=1;
    CHECK(!combat_route_request(registers)&&!combat_route_members[0].space_waits);
    setup();mnm_live_submit(&combat_live_identity,caller,3,0,0);
    CHECK(!combat_route_request(registers)&&words[MNM_CR_REQUEST]==0);
    setup();CHECK(combat_route_request(registers));
    put((void*)world_clock,20);put((void*)(pool+target*0xe4b+0x24),0);
    CHECK(!combat_route_request(registers)&&words[MNM_CR_REQUEST]==1);
    CHECK(!combat_route_members[0].waiting_for_space);
    setup();CHECK(combat_route_request(registers));
    put((void*)world_clock,20);mnm_live_birth(&combat_live_identity,target);
    CHECK(!combat_route_request(registers)&&words[MNM_CR_REQUEST]==1);
    setup();frame[19]=2;
    CHECK(!combat_route_request(registers)&&!combat_route_members[0].space_waits);
    setup();bad_reply=1;
    CHECK(!combat_route_request(registers)&&!combat_route_members[0].space_waits);
    setup();reply_kind=0;
    CHECK(!combat_route_request(registers)&&words[MNM_CR_TIMED_OUT]==1);
    stage_checks();
    phase_two_checks();
    reservation_repair_checks();
    occupied_reservation_wait_checks();
    departure_checks();
    printf("{\"success\":true,\"checks\":%u,\"original_game_executed\":false}\n",checks);
    return 0;
}
