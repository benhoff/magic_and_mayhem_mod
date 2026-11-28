#include "route_application.h"
#include "../../game/combat-approach/attacker_scope.h"

API void WIN Sleep(u32);
API int WIN HeapFree(HANDLE,u32,void*);

static unsigned* combat_route_channel;
typedef struct {
    unsigned slot, generation, attack_order, type, profile, width, height;
    unsigned used, move_order, move_submission, start, last_progress, fine[3];
} MnmCombatDeparture;
typedef struct {
    unsigned slot, cohort_order, last_tick, attempted, applied_order;
    unsigned epoch, generation, target, target_generation, target_pose[6];
    unsigned goal[3], width, height;
    unsigned recovery_count, recovery_tick;
    unsigned failed_goal[3], failed_goal_valid;
    unsigned reservation_replanned;
    unsigned space_waits, waiting_for_space, staged_for_space, staging_for_space;
    unsigned capacity_approach_tick;
    MnmCombatDeparture departure;
} MnmCombatRouteMember;
enum { MNM_CR_REPAIR_TICKS = 2 * MNM_CR_TICK_INTERVAL, MNM_CR_MAX_SPACE_WAITS = 6,
       MNM_CR_DEPARTURE_TICKS = 64, MNM_CR_DEPARTURE_STALL = 32 };
enum { MNM_CR_DEPARTURE_NONE, MNM_CR_DEPARTURE_HOLD, MNM_CR_DEPARTURE_CLEAR };
static MnmCombatRouteMember combat_route_members[MNM_CR_MAX_LARGE_GROUP];
static struct {
    unsigned object, tick, goal[3];
} combat_route_last_request;
static MnmCombatGroupLayout combat_route_layout;
static unsigned combat_route_thread, combat_route_world, combat_route_map;
static unsigned combat_route_count, combat_route_auto, combat_route_group_tick, combat_route_group_attempted;
static unsigned combat_route_order_floor;
static unsigned char* combat_route_check;
static MnmCombatRouteApplication combat_route_application;
static MnmCombatAttackBatch combat_route_batch;
static unsigned combat_route_batch_map, combat_route_batch_floor;
static struct {
    unsigned depth, invalid, epoch, target, count;
    unsigned slots[MNM_CR_MAX_LARGE_GROUP];
} combat_route_click;

static void combat_route_record(unsigned kind,unsigned slot,unsigned target) {
    if(!combat_route_click.depth||combat_route_click.invalid)return;
    const unsigned count=combat_route_click.count;
    if(kind!=1||count>=combat_route_layout.capacity||(count&&target!=combat_route_click.target)) {
        combat_route_click.invalid=1;
        return;
    }
    combat_route_click.target=target;
    combat_route_click.slots[combat_route_click.count++]=slot;
}

void WIN MenuCombatAttackClickV1(unsigned begin) {
    if(!combat_route_auto||!combat_live_installed)return;
    const unsigned error=GetLastError();
    if(combat_live_thread==GetCurrentThreadId()) {
        if(begin){
            combat_route_channel[MNM_CR_GAME_STATUS]|=MNM_CR_CLICK_OBSERVED;
            combat_route_click.invalid=combat_route_click.depth++!=0;
            combat_route_click.epoch=combat_live_identity.epoch;
            combat_route_click.count=0;
        }else if(combat_route_click.depth&&!--combat_route_click.depth&&
                 !combat_route_click.invalid&&combat_route_click.epoch==combat_live_identity.epoch){
            if(mnm_combat_attack_batch(&combat_route_batch,&combat_live_identity,combat_route_click.slots,
                                       combat_route_click.count,combat_route_click.target,
                                       combat_route_layout.capacity)){
                combat_route_batch_map=get((void*)0x6c54dc);
                combat_route_batch_floor=combat_live_identity.serial;
                combat_route_channel[MNM_CR_GAME_STATUS]|=MNM_CR_BATCH_BOUND;
            }
        }
    }
    SetLastError(error);
}

/* The game's request fields may change only while the worker is caught up.
 * Replacing the roster also retires the old per-member route reservations. */
static void combat_route_adopt(void) {
    if(!combat_route_batch.count)return;
    unsigned* channel=combat_route_channel;
    if(__atomic_load_n(channel+MNM_CR_REPLY,__ATOMIC_ACQUIRE)!=
       __atomic_load_n(channel+MNM_CR_REQUEST,__ATOMIC_RELAXED))return;
    if(combat_route_batch_map!=get((void*)0x6c54dc)||
       combat_route_batch.epoch!=combat_live_identity.epoch){
        combat_route_batch.count=0;
        channel[MNM_CR_GAME_STATUS]|=MNM_CR_BATCH_RETIRED;
        return;
    }
    unsigned orders[MNM_CR_MAX_LARGE_GROUP];
    const int ready=mnm_combat_attack_ready(&combat_route_batch,&combat_live_identity,
                                           combat_route_batch_floor,orders);
    if(!ready)return;
    if(ready>0){
        combat_route_count=combat_route_batch.count;
        for(unsigned i=MNM_CR_GROUP_SLOTS;i<combat_route_layout.words;++i)channel[i]=0;
        channel[MNM_CR_GROUP_COUNT]=combat_route_count;
        for(unsigned i=0;i<combat_route_count;++i){
            const unsigned slot=combat_route_batch.members[i].slot;
            MnmCombatRouteMember* member=combat_route_members+i;
            /* Keep the larger member reset freestanding in the PE32 bridge. */
            volatile unsigned char* clear=(volatile unsigned char*)member;
            for(unsigned j=0;j<sizeof(*member);++j)clear[j]=0;
            member->slot=slot;
            member->cohort_order=orders[i];
            channel[MNM_CR_GROUP_SLOTS+i]=slot;
        }
    }else channel[MNM_CR_GAME_STATUS]|=MNM_CR_BATCH_RETIRED;
    combat_route_batch.count=0;
}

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
        for(unsigned i=0;i<combat_route_count;++i)combat_route_members[i].attempted=0;
        combat_route_group_attempted=0;
        if(combat_route_auto)combat_route_count=0;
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

static int combat_route_actor(const MnmCombatRouteMember* member, unsigned* source, unsigned* enemy,
                              const unsigned* globals, int require_visible) {
    const unsigned slot=member->slot;
    if(!mnm_live_attack(&combat_live_identity,slot)||slot>=globals[1])return 0;
    const MnmLiveActor* actor=combat_live_identity.actors+slot;
    if((member->cohort_order?actor->order!=member->cohort_order:actor->order<=combat_route_order_floor)||
       actor->target>=globals[1]||
       mnm_combat_actor(combat_trace_read,0,globals[0],slot,source)<=0||
       mnm_combat_actor(combat_trace_read,0,globals[0],actor->target,enemy)<=0)
        return 0;
    const unsigned* binding=combat_live_bindings[slot];
    const enum MnmCombatAttackerScope scope=combat_route_layout.capacity==MNM_CR_MAX_LARGE_GROUP?
        MNM_COMBAT_ORDINARY_GROUND_MELEE:MNM_COMBAT_CROCODILES;
    const struct MnmCombatGroundProfile profile={source[1],source[6],source[7],source[50],source[52]};
    if((int)source[4]<=0||!mnm_combat_ground_profile_supported(scope,profile)||source[14]!=3||
       source[17]!=actor->target||source[2]>=8||
       source[2]!=get((void*)0x644520)||source[2]!=binding[0]||
       source[5]!=binding[1]||source[1]!=binding[2]||
       source[53]||source[54]||source[55]||
       (int)enemy[4]<=0||enemy[2]>=8||enemy[2]==source[2]||
       enemy[2]!=binding[3]||enemy[5]!=binding[4]||enemy[1]!=binding[5]||
       enemy[50]||enemy[52]>3||enemy[53]||enemy[54]||enemy[55])
        return 0;
    if(enemy[29]||enemy[34]){
        if(!combat_route_auto||(enemy[14]!=2&&enemy[14]!=3)||
           enemy[25]>16||enemy[24]>enemy[25]||enemy[35]>1||
           (enemy[35]&&!enemy[29]))return 0;
    }else if(enemy[35])return 0;
    /* Match the recovered original route decision's per-owner target access. */
    unsigned visible;
    if(require_visible&&combat_route_auto&&(!mnm_combat_word(combat_trace_read,0,
        globals[0]+actor->target*0xe4b+0x24+source[2]*4,&visible)||!visible))return 0;
    unsigned char relation=255;
    return combat_trace_read(0,0x643a80+source[2]*340+0x18+enemy[2],&relation,1)&&!relation;
}

static int combat_route_idle_action(const unsigned* source) {
    return !source[15]&&source[16]==15&&!source[34]&&!source[35]&&
        !source[36]&&source[38]<=1&&
        !source[59]&&!source[60]&&!source[61];
}

static int combat_route_stationary_phase(const unsigned* source,unsigned phase,unsigned mode) {
    return combat_route_idle_action(source)&&source[24]==source[25]&&source[25]<=16&&
        source[39]==phase&&source[40]==mode;
}

static int combat_route_stage_neighbor(const unsigned* source,const unsigned* goal,const unsigned* extent) {
    return mnm_combat_route_adjacent_pose(source+8,goal,extent)&&
        ((source[8]==goal[0])!=(source[9]==goal[1]));
}

static int combat_route_same_reservation(const MnmCombatRouteMember* member,const MnmLiveActor* actor,
                                         const unsigned* source) {
    return member->epoch==combat_live_identity.epoch&&member->generation==actor->generation&&
        member->target==actor->target&&member->target_generation==actor->target_generation&&
        member->width==source[6]&&member->height==source[7];
}

static int combat_route_stage_leg(const MnmCombatRouteMember* member,const unsigned* source) {
    return member->staging_for_space&&source[25]<=16&&source[24]<source[25]&&
        mnm_combat_route_equal(member->goal,source+21,3);
}

static int combat_route_overlaps_reservation(const MnmCombatRouteMember* member,
                                             const unsigned* source,const unsigned* extent) {
    if(member->goal[2]>=extent[2]||source[10]>=extent[2]||
       member->goal[2]+member->height<=source[10]||source[10]+source[7]<=member->goal[2])
        return 0;
    for(unsigned axis=0;axis<2;++axis){
        if(member->goal[axis]>=extent[axis]||source[8+axis]>=extent[axis])return 0;
        const unsigned offset=(member->goal[axis]+extent[axis]-source[8+axis])%extent[axis];
        if(offset>=source[6]&&extent[axis]-offset>=member->width)return 0;
    }
    return 1;
}

/* A repair can search for alternatives around any overlapping peer. A wait
 * can remember a departing body only after a certificate and a sole match. */
static const MnmCombatRouteMember* combat_route_overlapping_peer(const MnmCombatRouteMember* member,
                                                                 const unsigned* globals,unsigned* body) {
    const MnmCombatRouteMember* blocker=0;
    for(unsigned i=0;i<combat_route_count;++i){
        const MnmCombatRouteMember* peer=combat_route_members+i;
        unsigned source[64],enemy[64];
        if(peer==member||!combat_route_actor(peer,source,enemy,globals,1)||
           !combat_route_overlaps_reservation(member,source,globals+4))continue;
        if(!body)return peer;
        if(blocker)return 0;
        blocker=peer;
        for(unsigned j=0;j<64;++j)body[j]=source[j];
    }
    return blocker;
}

static int combat_route_partial_reservation(const MnmCombatRouteMember* member,
                                            const unsigned* source,const unsigned* enemy) {
    return source[24]&&source[24]<source[25]&&source[25]<=16&&source[39]==1&&source[40]==1&&
        combat_route_idle_action(source)&&mnm_combat_route_equal(member->target_pose,enemy+8,6)&&
        mnm_combat_route_equal(member->goal,source+21,3)&&!mnm_combat_route_equal(member->goal,source+8,3);
}

static void combat_route_remember_blocker(MnmCombatRouteMember* member,const unsigned* globals) {
    MnmCombatDeparture* d=&member->departure;
    if(d->used)return;
    unsigned body[64];
    const MnmCombatRouteMember* blocker=combat_route_overlapping_peer(member,globals,body);
    if(!blocker){d->generation=0;return;}
    const MnmLiveActor* actor=combat_live_identity.actors+blocker->slot;
    *d=(MnmCombatDeparture){.slot=blocker->slot,.generation=actor->generation,.attack_order=actor->order,
        .type=body[1],.profile=body[5],.width=body[6],.height=body[7],.last_progress=globals[3]};
}

/* The Move changes intent immediately. The same lifetime still occupies the
 * old anchor until a settled actor footprint proves clearance. */
static int combat_route_departure_body(const MnmCombatDeparture* d,const unsigned* globals,
                                        unsigned* body,unsigned* order,unsigned* submission) {
    const MnmLiveActor* actor=combat_live_identity.actors+d->slot;
    *order=0;
    *submission=0;
    if(actor->generation!=d->generation||d->slot>=globals[1])return 0;
    if(actor->kind==1&&actor->order==d->attack_order&&actor->pending&&actor->pending_kind==2&&!d->move_order){
        *submission=actor->pending;
    }else if(actor->kind==2&&actor->order>d->attack_order&&(!d->move_order||actor->order==d->move_order)&&
             (!actor->pending||(actor->pending==d->move_submission&&actor->pending_kind==2))){
        *order=actor->order;
        *submission=actor->accepted_submission?actor->accepted_submission:actor->pending;
    }else return 0;
    if(d->move_submission&&*submission!=d->move_submission)return 0;
    return mnm_combat_actor(combat_trace_read,0,globals[0],d->slot,body)>0&&
        body[2]==get((void*)0x644520)&&(int)body[4]>0&&body[1]==d->type&&body[5]==d->profile&&
        body[6]==d->width&&body[7]==d->height&&!body[50]&&!body[53]&&!body[54]&&!body[55]&&
        body[8]<globals[4]&&body[9]<globals[5]&&body[10]<globals[6]&&body[10]+body[7]<=globals[6]&&
        body[14]==(*order?2u:3u);
}

static unsigned combat_route_departure(MnmCombatRouteMember* member,const unsigned* globals) {
    MnmCombatDeparture* d=&member->departure;
    const unsigned tick=globals[3];
    unsigned body[64],order,submission;
    if(!d->generation||!combat_route_departure_body(d,globals,body,&order,&submission))
        return MNM_CR_DEPARTURE_NONE;
    if(!d->used){
        if(tick-d->last_progress>=MNM_CR_TICK_INTERVAL||
           !combat_route_overlaps_reservation(member,body,globals+4))return MNM_CR_DEPARTURE_NONE;
        d->used=1;
        d->start=d->last_progress=tick;
        for(unsigned i=0;i<3;++i)d->fine[i]=body[11+i];
    }
    if(tick-d->start>=MNM_CR_DEPARTURE_TICKS||tick-d->last_progress>=MNM_CR_DEPARTURE_STALL)
        return MNM_CR_DEPARTURE_NONE;
    d->move_order=order;
    d->move_submission=submission;
    if(!mnm_combat_route_equal(d->fine,body+11,3)){
        for(unsigned i=0;i<3;++i)d->fine[i]=body[11+i];
        d->last_progress=tick;
    }
    return combat_route_overlaps_reservation(member,body,globals+4)?MNM_CR_DEPARTURE_HOLD:MNM_CR_DEPARTURE_CLEAR;
}

static const unsigned* combat_route_excluded_goal(const MnmCombatRouteMember* member,unsigned order) {
    return member->applied_order==order?member->goal:member->failed_goal;
}

/* Describe the current reservation using the accepted order and actual engine
 * destination. Automatic V4 can also replace an occupied fighting cell. */
static unsigned combat_route_member_kind(const MnmCombatRouteMember* member,
                                         const unsigned* source, const unsigned* enemy,
                                         const unsigned* globals, unsigned current) {
    const MnmLiveActor* actor=combat_live_identity.actors+member->slot;
    if(member->applied_order!=actor->order){
        if(combat_route_stage_leg(member,source)&&combat_route_same_reservation(member,actor,source))
            return member->slot==current?MNM_CR_GROUP_ABSENT:MNM_CR_GROUP_STAGE_PIN;
        if(member->slot!=current)return MNM_CR_GROUP_PEER;
        if(member->failed_goal_valid&&globals[3]-member->recovery_tick<MNM_CR_REPAIR_TICKS)
            return MNM_CR_GROUP_REPAIR;
        if(combat_route_layout.capacity==MNM_CR_MAX_LARGE_GROUP&&member->space_waits&&
           !member->staged_for_space&&combat_route_stationary_phase(source,1,1))
            return MNM_CR_GROUP_WAITING;
        return MNM_CR_GROUP_PEER;
    }
    const int moved=!mnm_combat_route_equal(member->target_pose,enemy+8,3);
    const int target_near=combat_route_auto?
        mnm_combat_route_adjacent_pose(member->target_pose,enemy+8,globals+4):
        mnm_combat_route_equal(member->target_pose,enemy+8,6);
    if(!combat_route_same_reservation(member,actor,source))
        return MNM_CR_GROUP_ABSENT;
    if(!target_near||!mnm_combat_route_equal(member->goal,source+21,3))
        return combat_route_auto&&moved?MNM_CR_GROUP_PEER:MNM_CR_GROUP_ABSENT;
    if(member->slot!=current)return MNM_CR_GROUP_PIN;
    if(combat_route_auto&&combat_route_layout.capacity==MNM_CR_MAX_LARGE_GROUP&&
       !member->reservation_replanned&&combat_route_partial_reservation(member,source,enemy)&&
       combat_route_overlapping_peer(member,globals,0))
        return MNM_CR_GROUP_OCCUPIED_REPAIR;
    if((combat_route_auto&&moved)||(source[25]&&source[25]<=16&&source[24]<=source[25]&&
       !mnm_combat_route_equal(member->goal,source+8,3)))return MNM_CR_GROUP_CONTINUE;
    return MNM_CR_GROUP_ABSENT;
}

static int combat_route_sample(unsigned object, const MnmCombatRouteMember* member,
                               unsigned* source, unsigned* enemy, unsigned* globals) {
    if(combat_live_error||combat_live_foreign||!combat_route_owned_world((void*)0x6cbb78)||
       !combat_live_sync()||!mnm_combat_globals(combat_trace_read,0,globals)||
       combat_route_map!=globals[2]||globals[0]!=combat_live_identity.pool||
       object!=globals[0]+member->slot*0xe4b||!combat_route_actor(member,source,enemy,globals,1))
        return 0;
    if(combat_route_count==1)return combat_live_identity.actors[member->slot].order!=member->applied_order;
    return combat_route_member_kind(member,source,enemy,globals,member->slot)!=MNM_CR_GROUP_ABSENT;
}

/* Encode only peers with the same accepted target and current pose. Repeating the
 * serialization before application binds peer lifetimes, footprints and
 * profiles as well as the primary MNMWLD01 to the synchronous call. */
static int __attribute__((noinline)) combat_route_group(unsigned current,const unsigned* enemy,const unsigned* globals,
                                            unsigned* rows,unsigned char* payload,int departure_clear) {
    const MnmLiveActor* active=combat_live_identity.actors+current;
    unsigned members=0;
    for(unsigned i=0;i<combat_route_count;++i){
        const MnmCombatRouteMember* member=combat_route_members+i;
        const MnmLiveActor* actor=combat_live_identity.actors+member->slot;
        unsigned* row=rows+i*MNM_CR_GROUP_ROW_WORDS;
        unsigned char* body=payload+i*MNM_CR_ACTOR_BYTES;
        for(unsigned j=0;j<MNM_CR_GROUP_ROW_WORDS;++j)row[j]=0;
        for(unsigned j=0;j<MNM_CR_ACTOR_BYTES;++j)body[j]=0;
        if(actor->target!=active->target||actor->target_generation!=active->target_generation)continue;
        unsigned source[64],target[64];
        if(!combat_route_actor(member,source,target,globals,1))continue;
        if(!mnm_combat_route_equal(enemy,target,64))return 0;
        const unsigned kind=departure_clear&&member->slot==current?MNM_CR_GROUP_DEPARTURE_CONTINUE:
            combat_route_member_kind(member,source,enemy,globals,current);
        if(kind==MNM_CR_GROUP_ABSENT)continue;
        row[MNM_CR_GROUP_GENERATION]=actor->generation;
        row[MNM_CR_GROUP_ORDER]=actor->order;
        row[MNM_CR_GROUP_KIND]=kind;
        if(kind==MNM_CR_GROUP_PEER||kind==MNM_CR_GROUP_REPAIR||
           kind==MNM_CR_GROUP_OCCUPIED_REPAIR||kind==MNM_CR_GROUP_WAITING){
            const unsigned object=globals[0]+member->slot*0xe4b;
            if(!mnm_search_world_actor(combat_trace_read,0,object,body))return 0;
            const unsigned* goal=source+8;
            if(kind==MNM_CR_GROUP_REPAIR||kind==MNM_CR_GROUP_OCCUPIED_REPAIR)
                goal=combat_route_excluded_goal(member,actor->order);
            for(unsigned j=0;j<3;++j)row[MNM_CR_GROUP_X+j]=goal[j];
            row[MNM_CR_GROUP_TOKEN]=object;
        }else{
            row[MNM_CR_GROUP_X]=member->goal[0];
            row[MNM_CR_GROUP_Y]=member->goal[1];
            row[MNM_CR_GROUP_Z]=member->goal[2];
        }
        row[MNM_CR_GROUP_WIDTH]=source[6];
        row[MNM_CR_GROUP_HEIGHT]=source[7];
        ++members;
    }
    return members>=(departure_clear?1u:2u);
}

static int combat_route_request(const unsigned* registers) {
    if(__atomic_load_n(&combat_route_thread,__ATOMIC_ACQUIRE)!=GetCurrentThreadId())return 0;
    combat_route_last_request.object=0;
    unsigned* channel=combat_route_channel;
    const unsigned previous=__atomic_load_n(channel+MNM_CR_REQUEST,__ATOMIC_RELAXED);
    if(combat_route_auto)combat_route_adopt();
    const unsigned object=registers[6];
    unsigned index=0;
    while(index<combat_route_count&&object!=combat_live_identity.pool+combat_route_members[index].slot*0xe4b)
        ++index;
    if(index==combat_route_count)return 0;
    MnmCombatRouteMember* member=combat_route_members+index;
    const int was_waiting=member->waiting_for_space;
    member->waiting_for_space=0;
    const unsigned slot=member->slot;
    const int group=combat_route_count>1;
    channel[MNM_CR_GAME_STATUS]|=MNM_CR_SELECTED_CALL;
    if(mnm_live_attack(&combat_live_identity,slot))
        channel[MNM_CR_GAME_STATUS]|=MNM_CR_ACCEPTED_ATTACK;
    const unsigned tick=get((void*)0x6c4830);
    const unsigned args_address=registers[3]+8;
    unsigned original[5],source[64],enemy[64],globals[8];
    if(!combat_trace_read(0,args_address,original,sizeof(original))||
       original[3]>1||original[4]!=1)return 0;
    const int retry_approach=original[3]==0;
    const unsigned approach_tick=member->capacity_approach_tick;
    if(retry_approach){
        /* A forwarded search may start pursuing the original goal. Keep this
         * authorization only when every request still uses the reserved cell. */
        member->capacity_approach_tick=0;
        if(!combat_route_auto||combat_route_layout.capacity!=MNM_CR_MAX_LARGE_GROUP||
           !approach_tick||tick-approach_tick>=MNM_CR_TICK_INTERVAL||object!=registers[2])return 0;
    }
    if(!retry_approach&&combat_route_layout.capacity==MNM_CR_MAX_LARGE_GROUP){
        /* Same-thread entry is the source of the arguments the original
         * search saw, including a request the planner could not replace. */
        combat_route_last_request.object=object;
        combat_route_last_request.tick=tick;
        for(unsigned i=0;i<3;++i)combat_route_last_request.goal[i]=original[i];
    }
    unsigned departure=MNM_CR_DEPARTURE_NONE;
    int sampled=0;
    if(was_waiting&&member->departure.generation&&!retry_approach&&object==registers[2]&&
       combat_route_auto&&combat_route_layout.capacity==MNM_CR_MAX_LARGE_GROUP){
        unsigned local_phase;
        sampled=combat_route_sample(object,member,source,enemy,globals);
        if(sampled&&member->applied_order==combat_live_identity.actors[slot].order&&
           combat_route_same_reservation(member,combat_live_identity.actors+slot,source)&&
           combat_route_partial_reservation(member,source,enemy)&&
           mnm_combat_word(combat_trace_read,0,registers[3]+28+0x30,&local_phase)&&local_phase==1)
            departure=combat_route_departure(member,globals);
        if(departure==MNM_CR_DEPARTURE_HOLD){
            member->waiting_for_space=1;
            combat_route_last_request.object=0;
            channel[MNM_CR_GAME_STATUS]|=MNM_CR_WAITED_FOR_DEPARTURE;
            return 1;
        }
    }
    const int departure_clear=departure==MNM_CR_DEPARTURE_CLEAR;
    if(member->departure.used&&!departure_clear)member->departure.generation=0;
    if(previous==~0u||__atomic_load_n(channel+MNM_CR_REPLY,__ATOMIC_ACQUIRE)!=previous)return 0;
    if((member->attempted&&!was_waiting&&!retry_approach&&tick-member->last_tick<MNM_CR_TICK_INTERVAL)||
       (group&&combat_route_group_attempted&&tick==combat_route_group_tick))return 0;

    if(!sampled&&!combat_route_sample(object,member,source,enemy,globals))return 0;
    if(!combat_route_stage_leg(member,source))member->staging_for_space=0;
    const unsigned kind=departure_clear?MNM_CR_GROUP_DEPARTURE_CONTINUE:
        group?combat_route_member_kind(member,source,enemy,globals,slot):MNM_CR_GROUP_PEER;
    const int continuation=kind==MNM_CR_GROUP_CONTINUE||departure_clear;
    const int reservation_repair=kind==MNM_CR_GROUP_OCCUPIED_REPAIR;
    if(reservation_repair){
        unsigned local_phase;
        if(retry_approach||object!=registers[2]||
           !mnm_combat_word(combat_trace_read,0,registers[3]+28+0x30,&local_phase)||local_phase!=1)
            return 0;
    }
    if(retry_approach){
        unsigned local_phase;
        /* The first segment was refused. Certify the endpoint for the original
         * phase-2 search while it still owns the installed, unstarted route. */
        if(!continuation||!combat_route_idle_action(source)||source[24]||!source[29]||
           source[39]!=2||source[40]||!mnm_combat_route_equal(member->target_pose,enemy+8,6)||
           !mnm_combat_route_equal(original,enemy+8,3)||
           !mnm_combat_word(combat_trace_read,0,registers[3]+28+0x30,&local_phase)||local_phase!=2)
            return 0;
    }
    const int moved_goal=continuation&&combat_route_auto&&
        !mnm_combat_route_equal(member->target_pose,enemy+8,3);
    channel[MNM_CR_GAME_STATUS]|=MNM_CR_ELIGIBLE;
    member->attempted=1;
    member->last_tick=tick;
    combat_route_group_attempted=1;
    combat_route_group_tick=tick;
    unsigned char* payload=(unsigned char*)(channel+(group?combat_route_layout.words:MNM_CR_HEADER_WORDS));
    const unsigned trailer=group?combat_route_count*MNM_CR_ACTOR_BYTES:0;
    /* MNMWLD01 follows the lower search ABI: actor, mode, XYZ. */
    const unsigned search_args[]={object,original[3],original[0],original[1],original[2]};
    const unsigned budget=group?(unsigned)MNM_CR_GROUP_BUDGET:(unsigned)MNM_CR_BUDGET;
    const unsigned bytes=mnm_search_world(combat_trace_read,0,object,search_args,budget,payload,MNM_CR_CAPACITY-trailer);
    unsigned* rows=channel+combat_route_layout.rows;
    if(!bytes||(group&&!combat_route_group(slot,enemy,globals,rows,payload+bytes,departure_clear))){
        ++channel[MNM_CR_REJECTED];
        return 0;
    }

    MnmCombatRouteObservation observation={globals[2],previous+1,{globals[4],globals[5],globals[6]},{0},{0}};
    for(unsigned i=0;i<6;++i){
        observation.source_pose[i]=source[8+i];
        observation.target_pose[i]=enemy[8+i];
    }
    const unsigned ticket=mnm_combat_route_observe(&combat_route_application,&combat_live_identity,slot,&observation);
    if(!ticket)return 0;
    const MnmCombatRouteBinding* binding=&combat_route_application.binding;
    channel[MNM_CR_ACTOR]=slot;
    channel[MNM_CR_PAYLOAD]=bytes+trailer;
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
            return 0;
        }
        Sleep(1);
    }
    if(GetTickCount()-start>=MNM_CR_WAIT_MS){++channel[MNM_CR_TIMED_OUT];return 0;}
    /* A declined recertification leaves this original request intact.
     * A later guarded request can acquire a new goal on the same Attack. */
    if(moved_goal&&channel[MNM_CR_RESULT]==MNM_CR_DECLINED)member->applied_order=0;
    if(channel[MNM_CR_RESULT]==MNM_CR_HOLD){++channel[MNM_CR_HOLDS];return 0;}
    const int wait_for_space=channel[MNM_CR_RESULT]==MNM_CR_WAIT_SPACE;
    const int approach=channel[MNM_CR_RESULT]==MNM_CR_APPROACH;
    const int stage=channel[MNM_CR_RESULT]==MNM_CR_STAGE;
    if((!wait_for_space&&!approach&&!stage)||(approach&&channel[MNM_CR_PATH_NODES]<2)||
       (continuation&&!mnm_combat_route_equal(channel+MNM_CR_GOAL_X,member->goal,3))||
       (approach&&(kind==MNM_CR_GROUP_REPAIR||reservation_repair)&&mnm_combat_route_equal(channel+MNM_CR_GOAL_X,
        combat_route_excluded_goal(member,binding->order),3))||
       channel[MNM_CR_WORK]>budget){
        ++channel[MNM_CR_REJECTED];
        return 0;
    }
    if(wait_for_space||stage){
        unsigned local_phase;
        /* The entry frame still contains a return PC and five arguments.
         * The saved ESP is one word below that frame because of PUSHFD. */
        const unsigned* goal=channel+MNM_CR_GOAL_X;
        const unsigned nodes=channel[MNM_CR_PATH_NODES];
        const int bad_shape=stage?
            kind!=MNM_CR_GROUP_WAITING||nodes!=2||!combat_route_stage_neighbor(source,goal,globals+4):
            member->space_waits>=MNM_CR_MAX_SPACE_WAITS||nodes||goal[0]||goal[1]||goal[2];
        if(combat_route_layout.capacity!=MNM_CR_MAX_LARGE_GROUP||continuation||
           object!=registers[2]||bad_shape||(!reservation_repair&&!combat_route_stationary_phase(source,1,1))||
           !mnm_combat_word(combat_trace_read,0,registers[3]+28+0x30,&local_phase)||local_phase!=1){
            ++channel[MNM_CR_REJECTED];
            return 0;
        }
    }
    unsigned after_source[64],after_enemy[64],after_globals[8],arguments[5];
    if(!combat_route_sample(object,member,after_source,after_enemy,after_globals)||
       !equal(source,after_source,sizeof(source))||!equal(enemy,after_enemy,sizeof(enemy))||
       !equal(globals,after_globals,sizeof(globals))||
       mnm_search_world(combat_trace_read,0,object,search_args,budget,
                        combat_route_check,MNM_CR_CAPACITY-trailer)!=bytes){
        ++channel[MNM_CR_REJECTED];
        return 0;
    }
    unsigned after_rows[MNM_CR_GROUP_ROW_WORDS*MNM_CR_MAX_LARGE_GROUP];
    if((group&&(!combat_route_group(slot,after_enemy,after_globals,after_rows,combat_route_check+bytes,departure_clear)||
                !mnm_combat_route_equal(rows,after_rows,combat_route_count*MNM_CR_GROUP_ROW_WORDS)))||
       !equal(payload,combat_route_check,bytes+trailer)||
       !combat_trace_read(0,args_address,arguments,sizeof(arguments))){
        ++channel[MNM_CR_REJECTED];
        return 0;
    }
    if(departure_clear){
        MnmCombatDeparture* d=&member->departure;
        unsigned body[64],order,submission;
        if(!combat_route_departure_body(d,after_globals,body,&order,&submission)||order!=d->move_order||
           combat_route_overlaps_reservation(member,body,after_globals+4)){
            ++channel[MNM_CR_REJECTED];
            return 0;
        }
    }
    if(wait_for_space){
        if(!mnm_combat_route_equal(original,arguments,5)||
           mnm_combat_route_observe(&combat_route_application,&combat_live_identity,slot,&observation)!=ticket){
            ++channel[MNM_CR_REJECTED];
            return 0;
        }
        ++member->space_waits;
        if(reservation_repair)combat_route_remember_blocker(member,globals);
        member->waiting_for_space=1;
        combat_route_last_request.object=0;
        channel[MNM_CR_GAME_STATUS]|=MNM_CR_WAITED_FOR_SPACE;
        return 1;
    }
    if(departure_clear&&mnm_combat_route_equal(original,channel+MNM_CR_GOAL_X,3)){
        /* The original search can already request the held cell. Complete the
         * certified handoff without rewriting its unchanged arguments. */
        if(!mnm_combat_route_equal(original,arguments,5)||
           mnm_combat_route_observe(&combat_route_application,&combat_live_identity,slot,&observation)!=ticket){
            ++channel[MNM_CR_REJECTED];
            return 0;
        }
    }else{
        if(!mnm_combat_route_offer(&combat_route_application,ticket,original,channel+MNM_CR_GOAL_X)||
           !mnm_combat_route_apply(&combat_route_application,&combat_live_identity,slot,&observation,arguments)){
            ++channel[MNM_CR_REJECTED];
            return 0;
        }
        for(unsigned i=0;i<3;++i){
            put((void*)(args_address+i*4),arguments[i]);
            if(combat_route_last_request.object==object)combat_route_last_request.goal[i]=arguments[i];
        }
    }
    if(retry_approach)member->capacity_approach_tick=approach_tick;
    if(departure_clear){
        member->departure.generation=0;
        member->capacity_approach_tick=tick;
        channel[MNM_CR_GAME_STATUS]|=MNM_CR_APPLIED_DEPARTURE_CONTINUATION;
    }
    if(!stage)member->applied_order=binding->order;
    if(group&&continuation&&combat_route_auto)
        for(unsigned i=0;i<6;++i)member->target_pose[i]=enemy[8+i];
    if(group&&!continuation){
        member->epoch=binding->epoch;
        member->generation=binding->actor_generation;
        member->target=binding->target;
        member->target_generation=binding->target_generation;
        member->width=source[6];
        member->height=source[7];
        for(unsigned i=0;i<6;++i)member->target_pose[i]=enemy[8+i];
        for(unsigned i=0;i<3;++i)member->goal[i]=arguments[i];
        if(stage){
            member->staged_for_space=1;
            member->staging_for_space=1;
            member->waiting_for_space=1;
            channel[MNM_CR_GAME_STATUS]|=MNM_CR_STAGED_FOR_SPACE;
            return 0;
        }
        if(reservation_repair)member->reservation_replanned=1;
        member->capacity_approach_tick=member->space_waits&&!reservation_repair?tick:0;
        unsigned* receipt=channel+combat_route_layout.receipts+index*MNM_CR_GROUP_RECEIPT_WORDS;
        receipt[0]=binding->order;
        for(unsigned i=0;i<3;++i)receipt[1+i]=arguments[i];
        receipt[4]=tick;
        receipt[5]=channel[combat_route_layout.holding];
    }
    channel[MNM_CR_APPLIED_REQUEST]=observation.revision;
    channel[MNM_CR_APPLIED_TICK]=tick;
    ++channel[MNM_CR_APPLIED];
    return 0;
}

/* Phase 1 has no pending search after a result-0 continuation. Restore only the
 * phase cleared by this branch. The original epilogue sets its ten-World delay. */
static int combat_route_recover(const unsigned* registers) {
    if(__atomic_load_n(&combat_route_thread,__ATOMIC_ACQUIRE)!=GetCurrentThreadId()||
       combat_live_error||combat_live_foreign||!combat_route_owned_world((void*)0x6cbb78)||
       !combat_live_sync())return 0;
    unsigned globals[8],phase;
    if(!mnm_combat_globals(combat_trace_read,0,globals)||globals[0]!=combat_live_identity.pool||
       globals[2]!=combat_route_map||
       !mnm_combat_word(combat_trace_read,0,registers[3]+4+0x30,&phase)||phase!=1)return 0;
    const unsigned object=registers[2];
    unsigned index=0;
    while(index<combat_route_count&&object!=globals[0]+combat_route_members[index].slot*0xe4b)
        ++index;
    if(index==combat_route_count)return 0;
    MnmCombatRouteMember* member=combat_route_members+index;
    unsigned source[64],enemy[64];
    /* The original continuation can resume at cooldown 1 and can search toward
     * the last known destination. The V4 planner still requires sight. */
    if(member->recovery_count>=3||
       (member->recovery_count&&globals[3]-member->recovery_tick<9)||
       !combat_route_actor(member,source,enemy,globals,0)||
       source[25]||!combat_route_stationary_phase(source,0,0))return 0;
    ++member->recovery_count;
    member->recovery_tick=globals[3];
    const unsigned* goal=combat_route_last_request.goal;
    member->failed_goal_valid=combat_route_last_request.object==object&&
        combat_route_last_request.tick==globals[3]&&goal[0]<globals[4]&&goal[1]<globals[5]&&
        goal[2]<globals[6]&&goal[2]+source[7]<=globals[6];
    if(member->failed_goal_valid)
        for(unsigned i=0;i<3;++i)member->failed_goal[i]=goal[i];
    combat_route_last_request.object=0;
    /* Ask the V4 planner for a fresh standing position on the next eligible
     * continuation. A failed leg no longer reserves its old destination. */
    member->applied_order=0;
    member->staging_for_space=0;
    member->attempted=0;
    put((void*)(object+0x688),phase);
    return 1;
}

static void combat_route_close(void) {
    combat_route_end();
    combat_live_route_tracking=0;
    combat_live_attack_record=0;
    combat_live_attack_accepted=0;
    combat_route_auto=combat_route_batch.count=0;
    combat_decision_route_request=0;
    combat_decision_route_recover=0;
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
    const unsigned size=GetFileSize(file,&high);
    const int large=size==MNM_CR_LARGE_GROUP_BYTES;
    const int group=large||size==MNM_CR_GROUP_BYTES;
    const MnmCombatGroupLayout layout=mnm_combat_group_layout(large?MNM_CR_MAX_LARGE_GROUP:MNM_CR_MAX_GROUP);
    HANDLE mapping=!high&&(size==MNM_CR_BYTES||group)?
        CreateFileMappingA(file,0,4,0,0,0):0;
    CloseHandle(file);
    if(!mapping)return 0;
    unsigned* channel=MapViewOfFile(mapping,2,0,0,size);
    CloseHandle(mapping);
    if(!channel)return 0;
    const int automatic=large||(group&&channel[MNM_CR_SCHEMA]==MNM_CR_V3);
    const unsigned schema=large?MNM_CR_V4:automatic?MNM_CR_V3:group?MNM_CR_V2:MNM_CR_VERSION;
    if(channel[MNM_CR_SIGNATURE]!=MNM_CR_MAGIC||channel[MNM_CR_SCHEMA]!=schema||
       automatic!=(combat_live_shared_submit()==2)||
       channel[MNM_CR_LENGTH]!=size||channel[MNM_CR_ACTOR]>=256||
       __atomic_load_n(channel+MNM_CR_READY,__ATOMIC_ACQUIRE)!=1||
       channel[MNM_CR_REQUEST]||channel[MNM_CR_REPLY]){
        UnmapViewOfFile(channel);
        return 0;
    }
    unsigned count=1;
    if(automatic){
        if(channel[MNM_CR_ACTOR]||channel[MNM_CR_GROUP_COUNT]){
            UnmapViewOfFile(channel);return 0;
        }
        for(unsigned i=0;i<layout.capacity;++i)if(channel[MNM_CR_GROUP_SLOTS+i]){
            UnmapViewOfFile(channel);return 0;
        }
        count=0;
    }else if(group){
        count=channel[MNM_CR_GROUP_COUNT];
        if(channel[MNM_CR_ACTOR]||count<2||count>layout.capacity){UnmapViewOfFile(channel);return 0;}
        for(unsigned i=0;i<count;++i){
            const unsigned slot=channel[MNM_CR_GROUP_SLOTS+i];
            if(slot>=256||(i&&slot<=channel[MNM_CR_GROUP_SLOTS+i-1])){
                UnmapViewOfFile(channel);
                return 0;
            }
            combat_route_members[i].slot=slot;
        }
    }else combat_route_members[0].slot=channel[MNM_CR_ACTOR];
    combat_route_check=HeapAlloc(GetProcessHeap(),0,MNM_CR_CAPACITY);
    if(!combat_route_check){UnmapViewOfFile(channel);return 0;}
    combat_route_channel=channel;
    channel[MNM_CR_GAME_STATUS]=MNM_CR_MAPPED;
    combat_route_count=count;
    combat_route_layout=layout;
    combat_route_auto=automatic;
    combat_live_attack_record=automatic?combat_route_record:0;
    combat_live_attack_accepted=automatic?combat_route_adopt:0;
    combat_live_route_tracking=1;
    combat_decision_route_request=combat_route_request;
    combat_decision_route_recover=large?combat_route_recover:0;
    return 1;
}
