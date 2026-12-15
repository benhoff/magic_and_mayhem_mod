/* No-CD campaign shortcut adapter. UI and original simulation stay active. */
#include "../shadow/win32_min.h"
#include "../../game/input/rts_controls.h"
API u32 WIN GetCurrentThreadId(void);
API u32 WIN GetTickCount(void);
API void* WIN GetProcAddress(void*,const char*);
#define THIS __attribute__((thiscall))
typedef u32 (THIS *KeyFn)(void*,u32,u32,u32,u32);
static KeyFn original_key=(KeyFn)0x46c070;
static u32 key_installed;
typedef u32 (THIS *MouseFn)(void*,u32,u32,u32,u32,u32,u32,u32,u32,u32,u32,u32);
static MouseFn original_mouse=(MouseFn)0x4fdad0;
typedef void (THIS *ActorFn)(void*);
typedef u32 (THIS *ResetFn)(void*,u32);
typedef short (WIN *KeyStateFn)(int);
static MnmRtsState policy;
static MnmRtsState candidate_policy;
static MnmRtsSnapshot snapshot;
static MnmRtsResult result;
static u32 generations[256],session=1,owner_thread,last_pool,last_tick,enabled;
static u32 selection_only;
/* Numeric identity, no retained actor pointer. Camera changes invalidate taps. */
static u32 click_valid,click_released,click_slot,click_generation,click_owner,click_type;
static u32 click_time,click_x,click_y,click_camera[14];
static ResetFn original_reset;
static u32 camera_saved[4],camera_positions[4][6],camera_sessions[4];
#include "settings.h"
static u32 get(const void* value) {
    const u8* p=value; return p[0]|(u32)p[1]<<8|(u32)p[2]<<16|(u32)p[3]<<24;
}
static void put(void* value,u32 n) {
    u8* p=value; p[0]=n;p[1]=n>>8;p[2]=n>>16;p[3]=n>>24;
}
static void copy(void* destination,const void* source,u32 n) {
    u8* out=destination;const u8* in=source;
    for(u32 i=0;i<n;++i)out[i]=in[i];
}
static int readable(const void* p,u32 n) {
    struct {void* base;void* allocation;u32 protection,size,state,protect,type;} info;
    u32 at=(u32)p,end=at+n;
    if(!at||end<at)return 0;
    while(at<end) {
        if(!VirtualQuery((void*)at,&info,sizeof(info))||info.state!=0x1000||
            (info.protect&0x101))return 0;
        u32 next=(u32)info.base+info.size;if(next<=at)return 0;at=next;
    }return 1;
}
static int same(u32 at,const u8* bytes,u32 n) {
    if(!readable((void*)at,n))return 0;
    for(u32 i=0;i<n;++i)if(*(u8*)(at+i)!=bytes[i])return 0;
    return 1;
}
static void crowd_forget(void);
static void yield_reset(void);
static void pf_reset_session(void);
static void new_session(void) {
    crowd_forget();yield_reset();pf_reset_session();
    if(!++session)session=1;
    mnm_rts_reset(&policy);
    click_valid=click_released=0;
    for(u32 i=0;i<4;++i)camera_saved[i]=0;
}
static int local_world_allowing_dialogue(u32 context) {
    return enabled&&readable((void*)0x6cbb78,0x1031b)&&
        get((void*)0x6f34e0)==0x6cbb78&&get((void*)0x6cbb7c)==2&&
        get((void*)0x689920)==context&&!get((void*)0x68991c)&&
        !get((void*)0x6c4634)&&!*(u8*)0x6c485a;
}
static int local_world(u32 context) {
    return local_world_allowing_dialogue(context)&&!*(u8*)0x6c4859;
}
static int world(void) { return local_world(5); }
static int summon_quick_world(void) { return local_world(1); }
static int owned_thread(void) {
    u32 tid=GetCurrentThreadId();
    __sync_bool_compare_and_swap(&owner_thread,0,tid);
    return owner_thread==tid;
}
static int capture(void) {
    u32 capacity=get((void*)0x6def5c),count=get((void*)0x6df180);
    u32 pool=get((void*)0x6def58),owner=get((void*)0x644520),tick=get((void*)0x6c4830);
    if(!capacity||capacity>256||count>capacity||owner>=80||
        !readable((void*)pool,capacity*0xe4b))return 0;
    if(pool!=last_pool||tick<last_tick){new_session();last_pool=pool;}
    last_tick=tick;snapshot.count=count;snapshot.owner=owner;snapshot.session=session;
    for(u32 i=0;i<count;++i) {
        u8* p=(void*)(pool+i*0xe4b);
        if(get(p)!=i)return 0;
        if(!generations[i])generations[i]=1;
        MnmRtsActor* a=snapshot.actors+i;
        a->slot=i;a->generation=generations[i];a->active=get(p+4);
        a->health=(int)get(p+0xe4);a->type=get(p+0xa8);a->owner=get(p+0x174);
        if(a->active&&a->type>27)return 0;
        if(a->type==22||a->type==27)a->health=0; /* Original primary selection excludes these. */
        a->selected=get(p+0x68);a->group=a->active?get(p+0x8e9):UINT32_MAX;
        a->wizard=a->type==0;
        a->idle=get(p+0x5ec)==1&&get(p+0x906)==UINT32_MAX&&
            !p[0x901]&&!get(p+0x698)&&!get(p+0x618)&&!get(p+0x664);
        if(a->active&&(a->group>9&&a->group!=UINT32_MAX))return 0;
    }return 1;
}
/* Selection helper dependencies must still belong to this live actor. */
static int selection_ready(u8* p) {
    u8* list=(void*)get(p+0x8f9);u8* profile=(void*)get(p+0xac);
    if(!readable(profile,4)||!readable(list,12)||get(list+8)>16)return 0;
    u8* sentinel=(void*)get(list+4);
    if(!readable(sentinel,12))return 0;
    u8* node=(void*)get(sentinel);u32 seen=0;
    while(node!=sentinel) {
        if(++seen>16||!readable(node,44))return 0;
        node=(void*)get(node);
    }return 1;
}
static int camera_ready(void) {
    u8* map=(void*)get((void*)0x689955);
    return readable(map,16)&&get(map+4)>0&&get(map+4)<=256&&
        get(map+8)>0&&get(map+8)<=256&&get(map+12)>0&&get(map+12)<=256&&
        get((void*)0x6c5494)>0&&get((void*)0x6c5498)>0;
}
static int publish_result(void) {
    u32 pool=get((void*)0x6def58);
    /* Preflight the complete operation before invoking any original helper. */
    for(u32 i=0;i<snapshot.count;++i) {
        u8* p=(void*)(pool+i*0xe4b);
        if(result.selection_write&&
           (get(p+0x68)!=result.selection[i]||get(p+0x70))&&!selection_ready(p))return 0;
    }
    if(result.focus_slot!=UINT32_MAX&&!camera_ready())return 0;
    if(result.selection_write) {
        for(u32 i=0;i<snapshot.count;++i) {
            u8* p=(void*)(pool+i*0xe4b);
            if((get(p+0x68)||get(p+0x70))&&!result.selection[i])((ActorFn)0x5074f0)(p);
        }
        for(u32 i=0;i<snapshot.count;++i) {
            u8* p=(void*)(pool+i*0xe4b);
            if(result.selection[i]&&!get(p+0x68))((ActorFn)0x5073d0)(p);
        }
        put((void*)0x6df17c,1);
    }
    for(u32 i=0;i<snapshot.count;++i)if(result.group_write[i])
        put((void*)(pool+i*0xe4b+0x8e9),result.groups[i]);
    if(result.focus_slot!=UINT32_MAX) {
        typedef void (THIS *FocusFn)(void*,void*);
        ((FocusFn)0x4f7ae0)((void*)0x689930,(void*)(pool+result.focus_slot*0xe4b));
    }
    return 1;
}
static int apply(u32 action,u32 argument,int additive,u32 now,int repeat) {
    copy(&candidate_policy,&policy,sizeof(policy));
    if(!capture()||!mnm_rts_apply(&candidate_policy,&snapshot,action,argument,additive,now,
                                RTS_DOUBLE_TAP_MS,repeat,&result))return 0;
    if(!result.accepted)return 1;
    if(!publish_result())return 0;
    copy(&policy,&candidate_policy,sizeof(policy));
    return 1;
}
static int near_click(u32 x,u32 y) {
    return x+4u-click_x<=8u && y+4u-click_y<=8u;
}
static void camera_signature(u32* out) {
    const u32 offsets[]={0x11,0x15,0x19,0x1d,0x31,0x39,0x3d,0x41,
                         0x45,0x49,0x4d,0x61,0x65,0x6d};
    for(u32 i=0;i<14;++i)out[i]=get((u8*)0x689930+offsets[i]);
}
static int viewport(u32 x,u32 y) {
    u8* camera=(void*)0x689930;
    return (int)x>=(int)get(camera+0x11)&&(int)y>=(int)get(camera+0x15)&&
           (int)x<(int)get(camera+0x19)&&(int)y<(int)get(camera+0x1d);
}
#include "../crowd-navigation/adapter.h"
#include "owner_selector_guest.h"
#include "owner_task_hook.h"
#include "hostile_candidate_hook.h"
#include "hostile_preparation.h"
#include "hostile_target_probes.h"
#include "hostile_winner_save.h"
#include "hostile_task_replacement.h"
#include "hostile_task_install.h"
#include "hostile_memory_grouping.h"
#include "hostile_initial_groups.h"
#include "hostile_task_execution.h"
#include "hostile_task_retirement.h"
#include "creature_memory.h"
#include "owner_count_slice_guest.h"
#include "owner_scheduler.h"
#include "task_target_refresh.h"
#include "spell_readiness.h"
#include "kind13_candidate.h"
#include "source_queue.h"
#include "wizard_spell_availability.h"
#include "general_queue_evaluator.h"
#include "friendly_source_commit.h"
#include "friendly_source_formation.h"
#include "friendly_source_proposals.h"
#include "wizard_probed_candidates.h"
#include "wizard_candidate_features.h"
#include "general_queue_candidates.h"
#include "wizard_task_execution.h"
#include "regional_threat_support.h"
#include "actor_regional_support.h"
#include "owner_snapshot.h"
#include "candidate_scoring_hook.h"
#include "summon_candidate.h"
#include "summon_cast_guest.h"
#include "summon_readiness_guest.h"
#include "owner_kind6_guest.h"
#include "summon_lineage.h"
#include "task_valuation.h"
#include "group_task_execution.h"
#include "pathfinding_guest.h"
static int clicked_actor(u32 x,u32 y,u32* slot,int host_synced) {
    u8* camera=(void*)0x689930;
    /* Picking globals are render-owned: require the callback's current point,
     * class and exact live pool identity, rather than treating any old hit as a
     * current click. When host picking just synchronized 0x656600/0x6a5134
     * synchronously for this click, trust the freshly synced pick instead of
     * comparing against PE32's last traversal mouse coordinate. */
    if(get((void*)0x6903e8)>1||get((void*)0x6a5134)!=2||
       (!host_synced&&(get(camera+0x91)!=x||get(camera+0x95)!=y))||!viewport(x,y)||!capture())return 0;
    u32 pool=get((void*)0x6def58),actor=get((void*)0x656600);
    if(actor<pool||(actor-pool)%0xe4b)return 0;
    *slot=(actor-pool)/0xe4b;
    return *slot<snapshot.count&&snapshot.actors[*slot].active&&
        snapshot.actors[*slot].health>0&&snapshot.actors[*slot].owner==snapshot.owner;
}
static int visible_type(u32 slot) {
    if(!camera_ready())return 0;
    u8* camera=(void*)0x689930;
    if(get(camera+0x31)>3||(int)get(camera+0x51)<=0||(int)get(camera+0x55)<=0)return 0;
    u8 visible[256];u32 pool=get((void*)0x6def58);
    for(u32 i=0;i<256;++i)((volatile u8*)visible)[i]=0;
    typedef void (THIS *ProjectFn)(void*,u32,u32,u32,void*);
    for(u32 i=0;i<snapshot.count;++i) {
        const MnmRtsActor* a=snapshot.actors+i;
        if(!a->active||a->health<=0||a->owner!=snapshot.owner)continue;
        u8* p=(void*)(pool+i*0xe4b);u32 point[2];
        /* Current fine XYZ, including flight/movement; never cached +754/+758.
         * 4f80f0 handles all four views and toroidal map seams. */
        ((ProjectFn)0x4f80f0)(camera,get(p+20),get(p+24),get(p+28),point);
        visible[i]=viewport(point[0],point[1]);
    }
    return mnm_rts_visible_type(&snapshot,slot,visible,&result)&&publish_result();
}
/* Stop is an ordinary move to the actor's current cell through the existing
 * command producer. Original delivery clears queued orders/follow and retains
 * movement admission and simulation scheduling. No new stance or AI rule. */
static int stop_selection(void) {
    if(!capture())return 0;
    u32 pool=get((void*)0x6def58);
    u32 selected=0;
    for(u32 i=0;i<snapshot.count;++i) {
        MnmRtsActor* a=snapshot.actors+i;
        if(!a->active||a->health<=0||a->owner!=snapshot.owner||!a->selected)continue;
        ++selected;
        u8* p=(void*)(pool+i*0xe4b);
        for(u32 k=0;k<3;++k)if(get(p+8+4*k)>65535)return 0;
    }
    if(!selected)return 1;
    u8* manager=(void*)0x6a2898;
    u32 capacity=get(manager+0x28),cursor=get(manager+0x30),base=get(manager+0x24);
    if(!get(manager+0x34)||!capacity||capacity>65536||cursor>capacity)return 0;
    u32 index=(cursor?cursor:capacity)-1;
    if(index>(UINT32_MAX-base)/21)return 0;
    u8* node=(void*)(base+index*21);
    if(!readable(node,21)||get(node+12)>get(node+4)||
       get(node+4)-get(node+12)<selected*21||
       !readable((void*)get(node+8),selected*21)||!readable((void*)get(node),20))return 0;
    typedef void (THIS *SubmitFn)(void*,const void*);
    for(u32 i=0;i<snapshot.count;++i) {
        MnmRtsActor* a=snapshot.actors+i;
        if(!a->active||a->health<=0||a->owner!=snapshot.owner||!a->selected)continue;
        u8* p=(void*)(pool+i*0xe4b);u8 command[21]={0};
        put(command+4,5);put(command+8,sizeof(command));command[12]=(u8)i;
        for(u32 k=0;k<3;++k) {
            u32 n=get(p+8+4*k);command[13+k*2]=n;command[14+k*2]=n>>8;
        }
        command[19]=0;command[20]=0;
        ((SubmitFn)0x537bd0)((void*)0x6a2898,command);
    }return 1;
}
static int spell_slot(u32 slot) {
    u8* bar=(void*)0x6a2dd0;
    if(!capture()||!readable(bar,0x1925)||get(bar+0x1518)>26||slot>=get(bar+0x1518))return 0;
    u8* actor=(void*)get(bar+0x18ec);u32 pool=get((void*)0x6def58);
    if(!readable(actor,0xe4b))return 0;
    u32 index=get(actor);
    if(index>=snapshot.count||actor!=(u8*)(pool+index*0xe4b)||
       !snapshot.actors[index].active||snapshot.actors[index].health<=0||
       !snapshot.actors[index].wizard||snapshot.actors[index].owner!=snapshot.owner||
       get(bar+slot*0xc6+0x1b5)!=0)return 0; /* Inventory slots use another command. */
    if(get(bar+0x1908)!=slot) {
        typedef u32 (THIS *SlotFn)(void*,u32);
        ((SlotFn)0x4d4d60)(bar,slot);
    }return 1;
}
static u32 THIS key(void* object,u32 window,u32 message,u32 vk,u32 lp) {
    u32 error=GetLastError();
    click_valid=click_released=0;
    if(selection_only){SetLastError(error);return original_key(object,window,message,vk,lp);}
    /* F11 markers and optional F12 stage toggles are reserved only in explicit
     * measurement sessions, including key-up.
     * Input-only control sessions use these two CPU/counter boundary samples. */
    if(nav_perf_file&&(vk==122||(nav_perf_stages&&vk==123))&&object==(void*)0x6cbb78&&world()&&owned_thread()&&
       (message==0x100||message==0x101||message==0x104||message==0x105)){
        KeyStateFn polling=(KeyStateFn)get((void*)0x5c5290);
        if(polling(16)>=0&&polling(17)>=0&&polling(18)>=0){
            if((message==0x100||message==0x104)&&!(lp&0x40000000u)){
                u32 start[2];if(vk==123)nav_perf_stage_active^=1;
                if(nav_perf_clock(start))nav_perf_record(vk==123?9:5,start);
            }
            SetLastError(error);return 1;
        }
    }
    if(object!=(void*)0x6cbb78||!world()||!owned_thread()||
       (message!=0x100&&message!=0x104)) {
        if(!world())new_session();
        SetLastError(error);return original_key(object,window,message,vk,lp);
    }
    KeyStateFn polling=(KeyStateFn)get((void*)0x5c5290);
    u32 mods=(polling(16)<0?1u:0u)|(polling(17)<0?2u:0u)|(polling(18)<0?4u:0u);
    int repeat=(lp&0x40000000u)!=0;u32 now=GetTickCount();int handled=0;
    if(vk>=48&&vk<=57&&mods<=4) {
        u32 action=mods==2?MNM_RTS_GROUP_SAVE:mods==1?MNM_RTS_GROUP_ADD:
            mods==3?MNM_RTS_GROUP_REMOVE:MNM_RTS_GROUP_RECALL;
        handled=apply(action,vk-48,0,now,repeat);
        if(handled&&mods==4&&!repeat)handled=apply(MNM_RTS_FOCUS,0,0,now,0);
    } else if(vk>=116&&vk<=119&&(mods==2||mods==4)) {
        u32 slot=vk-116;
        handled=capture()&&camera_ready();
        if(handled&&!repeat) {
            if(mods==2) {
                for(u32 i=0;i<6;++i)camera_positions[slot][i]=get((void*)(0x689930+0x39+i*4));
                camera_saved[slot]=1;camera_sessions[slot]=session;
            } else if(camera_saved[slot]&&camera_sessions[slot]==session) {
                typedef void (THIS *PositionFn)(void*,u32,u32,u32);
                u32* p=camera_positions[slot];
                ((PositionFn)0x4f7a20)((void*)0x689930,p[0]*32+p[3],p[1]*32+p[4],p[2]*16+p[5]);
            }
        }
    } else {
        for(u32 i=0;i<sizeof(bindings)/sizeof(*bindings);++i) {
            const u32* b=bindings[i];if(vk!=b[0]||mods!=b[1])continue;
            if(repeat){handled=1;break;}
            if(b[2]==11) {
                SetLastError(error);return original_key(object,window,0x100,27,lp);
            }
            handled=b[2]==12?spell_slot(b[3]):b[2]==13?stop_selection():apply(b[2],b[3],0,now,0);
            break;
        }
    }
    if(handled){SetLastError(error);return 0;}
    policy.last_valid=0;
    SetLastError(error);return original_key(object,window,message,vk,lp);
}
u32 THIS RtsControlsWorldKeyV1(void* object,u32 window,u32 message,u32 vk,u32 lp){
    return key(object,window,message,vk,lp);
}

typedef void (WIN *CombatAttackClick)(u32);
static CombatAttackClick combat_attack_click;
typedef u32 (WIN *HostPickSyncFn)(void);
static HostPickSyncFn host_pick_sync_fn;

static int sync_host_pick_before_mouse(void) {
    if(!host_pick_sync_fn) {
        void* mod=GetModuleHandleA("MnmTerrainHandoff.dll");
        if(mod) host_pick_sync_fn=(HostPickSyncFn)GetProcAddress(mod,"TerrainHandoffSyncHostPickV1");
    }
    return host_pick_sync_fn ? (int)host_pick_sync_fn() : 0;
}

/* Preserve all eleven original mouse arguments, including modifier words.
 * The first word carries button edge flags; only left selection is extended. */
static u32 THIS mouse_impl(void* object,u32 a,u32 b,u32 c,u32 d,u32 e,u32 f,
                      u32 g,u32 h,u32 shift,u32 control,u32 alt) {
    u32 error=GetLastError();
    int host_synced=0;
    if(object==(void*)0x689930&&(world()||summon_quick_world())&&owned_thread()) {
        if(a&0x7fu) host_synced=sync_host_pick_before_mouse();
    }
    if(object==(void*)0x689930&&world()&&owned_thread()) {
        if(a&3u){policy.cycle_valid=0;policy.last_valid=0;}
        if(a&0x6cu || (click_valid&&!near_click(b,c)))click_valid=click_released=0;
        if((a&2u)&&click_valid)click_released=1;
        if((a&1u)&&!(a&12u)) {
            u32 slot=0,now=GetTickCount(),camera[14];camera_signature(camera);
            if(!shift&&!control&&!alt&&clicked_actor(b,c,&slot,host_synced)) {
                int twice=click_valid&&click_released&&slot==click_slot&&
                    generations[slot]==click_generation&&snapshot.owner==click_owner&&
                    snapshot.actors[slot].type==click_type&&
                    now-click_time<=RTS_DOUBLE_TAP_MS;
                if(RTS_DOUBLE_TAP_MS==0)twice=0;
                for(u32 i=0;i<14;++i)if(camera[i]!=click_camera[i])twice=0;
                click_valid=0;
                if(twice&&visible_type(slot)) {
                    /* Forward once, suppressing only this handled left edge. */
                    a&=~3u;
                } else {
                    click_valid=1;click_released=0;click_slot=slot;
                    click_generation=generations[slot];click_owner=snapshot.owner;
                    click_type=snapshot.actors[slot].type;
                    click_time=now;click_x=b;click_y=c;copy(click_camera,camera,sizeof(camera));
                    /* The original calls team selection on another click of an
                     * already-selected actor. Keep this first click singular;
                     * our timed second click supplies visible-type selection. */
                    put((void*)0x6df17c,1);
                }
            } else click_valid=click_released=0;
        }
        if(RTS_CTRL_ADDITIVE&&(a&3u)&&!(a&12u)&&control&&!alt&&get((void*)0x6903e8)<=1)shift=1;
    } else click_valid=click_released=0;
    CrowdFrame crowd;
    int spreading=object==(void*)0x689930&&crowd_begin(&crowd,a,b,c,shift,control,alt);
    int observing=combat_attack_click&&a==4&&!shift&&!control&&!alt&&
        object==(void*)0x689930&&world()&&owned_thread()&&viewport(b,c);
    if(crowd_enabled&&(a&4u))crowd_tracking=0;
    if(observing)combat_attack_click(1);
    SetLastError(error);
    u32 returned=original_mouse(object,a,b,c,d,e,f,g,h,shift,control,alt);
    u32 original_error=GetLastError();
    if(observing)combat_attack_click(0);
    if(spreading)crowd_finish(&crowd);
    SetLastError(original_error);return returned;
}
static u32 THIS mouse(void* object,u32 a,u32 b,u32 c,u32 d,u32 e,u32 f,u32 g,u32 h,u32 shift,u32 control,u32 alt) {
    u32 error=GetLastError(),start[2];int measuring=nav_perf_start(start);SetLastError(error);
    u32 returned=mouse_impl(object,a,b,c,d,e,f,g,h,shift,control,alt);error=GetLastError();
    if(measuring)nav_perf_record(2,start);SetLastError(error);return returned;
}
static u32 THIS reset_actor(void* actor,u32 slot) {
    u32 error=GetLastError();
    click_valid=click_released=0;
    if(slot<256){if(!++generations[slot])generations[slot]=1;if(!slot)new_session();}
    SetLastError(error);return original_reset(actor,slot);
}
static void hud_group1_bypass_install(void);
static int install(void) {
    if(key_installed)return 0;
    char activation[16];u32 n=GetEnvironmentVariableA("MNM_RTS_CONTROLS_ACTIVE",activation,sizeof(activation));
    if(!n)return 1;
    const char mode[]="selection";selection_only=n==9;
    if(selection_only)for(u32 i=0;i<9;++i)if(activation[i]!=mode[i])return 0;
    if((!selection_only&&(n!=1||activation[0]!='1'))||(u32)GetModuleHandleA(0)!=0x400000||!crowd_configure()||!nav_perf_configure())return 0;
    owner_task_configure();
    if (owner_task_enabled) selector_open();
    hostile_candidate_configure();
    hostile_features_configure();
    hostile_preparation_configure();
    hostile_probes_configure();
    hostile_winner_configure();
    hostile_replacement_configure();
    hostile_install_configure();
    hostile_grouping_configure();
    hostile_initial_groups_configure();
    hostile_execution_configure();
    hostile_retirement_configure();
    creature_memory_configure();
    owner_scheduler_configure();
    task_target_refresh_configure();
    spell_readiness_configure();
    wizard_availability_configure();
    kind13_candidate_configure();
    source_queue_configure();
    friendly_commit_configure();
    friendly_formation_configure();
    friendly_proposals_configure();
    general_evaluator_configure();
    wizard_candidates_configure();
    wizard_features_configure();
    general_candidates_configure();
    wizard_execution_configure();
    regional_threat_configure();
    candidate_scoring_configure();
    summon_candidate_configure();
    task_valuation_configure();
    group_execution_configure();
    actor_support_configure();
    owner_snapshot_configure();
    const struct {u32 at;u8 bytes[8];u32 size;} guards[]={
        {0x46c070,{0x83,0xec,0x14,0x53,0x55,0x56,0x8b,0x74},8},
        {0x4fdad0,{0x81,0xec,0x30,1,0,0,0x53,0x55},8},
        {0x5073d0,{0x57,0x8b,0xf9,0x8b,0x8f,0xa8,0,0},8},
        {0x5074f0,{0x53,0x57,0x8b,0xf9,0x33,0xdb,0x39,0x5f},8},
        {0x4f7ae0,{0x57,0x8b,0x7c,0x24,8,0x85,0xff,0x74},8},
        {0x4f7a20,{0x55,0x8b,0x44,0x24,8,0x56,0x8b,0x74},8},
        {0x4f80f0,{0x51,0x8b,0x41,0x51,0x53,0x99,0x55,0x56},8},
        {0x4d4d60,{0x83,0xec,0x14,0x55,0x56,0x8b,0xf1,0x57},8},
        {0x537bd0,{0x8b,0x41,0x34,0x85,0xc0,0x75,4,0x33},8},
        {0x5060a0,{0x6a,0xff,0x68,0x1b,0x24,0x5c,0},7}
    };
    for(u32 i=0;i<sizeof(guards)/sizeof(*guards);++i)
        if(!same(guards[i].at,guards[i].bytes,guards[i].size))return 0;
    if(hold_enabled&&!same(0x518585,hold_call_bytes,sizeof(hold_call_bytes)))return 0;
    if(!readable((void*)0x5c5dec,4))return 0;
    u32 previous_key=get((void*)0x5c5dec);
    if(previous_key!=0x46c070){
        void* peer=GetModuleHandleA("MnmMenu.dll");
        void* entry=peer?GetProcAddress(peer,"MenuWorldKeyV1"):0;
        if(!entry||previous_key!=(u32)entry)return 0;
    }
    if(!readable((void*)0x5c6a54,4))return 0;
    u32 previous_mouse=get((void*)0x5c6a54);
    if(previous_mouse!=0x4fdad0){
        void* peer=GetModuleHandleA("MnmMenu.dll");
        void* entry=peer?GetProcAddress(peer,"MenuWorldMouseV1"):0;
        if(!entry||previous_mouse!=(u32)entry)return 0;
    }
    u8* trampoline=VirtualAlloc(0,12,0x3000,0x40);if(!trampoline)return 0;
    for(u32 i=0;i<7;++i)trampoline[i]=*(u8*)(0x5060a0+i);
    trampoline[7]=0xe9;put(trampoline+8,0x5060a7-(u32)trampoline-12);
    if(!FlushInstructionCache(GetCurrentProcess(),trampoline,12))return 0;
    original_reset=(ResetFn)trampoline;
    enum { base_sites = 40 + CREATURE_MEMORY_SITES + WIZARD_CANDIDATE_SITES + FRIENDLY_PROPOSAL_SITES + WIZARD_FEATURE_SITES + GENERAL_CANDIDATE_SITES + WIZARD_EXECUTION_SITES + REGIONAL_THREAT_SITES + CANDIDATE_SCORING_SITES + 1 };
#define WIZARD_ACTOR_ADDRESS(spell, site) site,
#define WIZARD_ACTOR_SIZE(spell, site) sizeof(actor_execution_bytes),
#define WIZARD_ACTOR_ACTIVE(spell, site) wizard_execution_enabled,
    const u32 sites[]={0x5c5dec,0x5c6a54,0x5060a0,0x46b496,0x537bd0,0x46b45f,0x46b74f,0x4fd4ab,0x4fd554,0x557403,0x4fd4b0,0x4fd559,0x557408,0x518585,OWNER_TASK_CALL,HOSTILE_CANDIDATE_SITE,HOSTILE_PREPARATION_SLOT,HOSTILE_GROUPING_SITE,HOSTILE_WINNER_SLOT,HOSTILE_REPLACEMENT_SITE,HOSTILE_PROBES_SLOT,HOSTILE_PROBES_EXIT,HOSTILE_INSTALL_CALL,HOSTILE_INITIAL_GROUPS_SITE,HOSTILE_EXECUTION_SLOT,HOSTILE_RETIREMENT_SITE,MEMORY_CACHE_SITE,MEMORY_MARK_SITE,MEMORY_SIGHT_SITE,MEMORY_MATCH_SITE,MEMORY_AGE_SITE,OWNER_SCHEDULER_SITE,TASK_TARGET_REFRESH_SITE,SPELL_READINESS_SITE,KIND13_CANDIDATE_SLOT,KIND13_SEARCH_EXIT,SOURCE_ADMISSION_SITE,SOURCE_MAINTENANCE_SITE,FRIENDLY_SPLIT_SITE,FRIENDLY_MERGE_SITE,KIND8_SELECT_SITE,KIND8_GRANT_SITE,KIND8_RESULT_SITE,KIND9_GRANT_SITE,KIND9_RESULT_SITE,OWNER_TASK_SPLIT_CALL,OWNER_TASK_MERGE_CALL,FRIENDLY_FORMATION_SITE,FRIENDLY_PROPOSAL_SHORTLIST_SITE,FRIENDLY_PROPOSAL_SPLIT_SITE,FRIENDLY_PROPOSAL_COMBINE_SITE,GENERAL_EVALUATOR_SITE,WIZARD_AVAILABILITY_SITE,KIND8_FEATURE_SITE,KIND9_FEATURE_SITE,KIND5_INTERACTION_SITE,KIND5_PUBLISH_SITE,KIND12_RANK_SITE,KIND12_FEATURE_SITE,KIND14_RESULT_SITE,KIND14_FEATURE_SITE,KIND5_RESULT_SITE,KIND12_RESULT_SITE,WIZARD_ACTOR_EXECUTION_SITES(WIZARD_ACTOR_ADDRESS) SPHERE_EXECUTION_SITE,REGIONAL_THREAT_SITE,REGIONAL_SUPPORT_SITE,CANDIDATE_SCORE_SITE,CANDIDATE_WEIGHT_SITE,SUMMON_CANDIDATE_SITE,TASK_VALUATION_SITE,KIND12_EXECUTION_SLOT,KIND13_EXECUTION_SLOT,ACTOR_SUPPORT_SITE,OWNER_SNAPSHOT_REFRESH_SITE,OWNER_SNAPSHOT_SWAP_SITE},sizes[]={4,4,7,5,5,6,5,5,5,5,5,5,6,5,5,5,4,sizeof(hostile_grouping_bytes),4,sizeof(hostile_replacement_bytes),4,sizeof(hostile_probes_exit_bytes),5,sizeof(hostile_initial_groups_bytes),4,sizeof(hostile_retirement_bytes),sizeof(memory_cache_bytes),sizeof(memory_mark_bytes),sizeof(memory_sight_bytes),sizeof(memory_match_bytes),sizeof(memory_age_bytes),sizeof(owner_scheduler_bytes),sizeof(task_target_refresh_bytes),sizeof(spell_readiness_bytes),sizeof(kind13_candidate_slot_bytes),sizeof(kind13_search_exit_bytes),sizeof(source_admission_bytes),sizeof(source_maintenance_bytes),sizeof(friendly_split_bytes),sizeof(friendly_merge_bytes),sizeof(kind8_select_bytes),sizeof(kind8_grant_bytes),sizeof(kind8_result_bytes),sizeof(kind9_grant_bytes),sizeof(kind9_result_bytes),sizeof(owner_task_split_call_bytes),sizeof(owner_task_merge_call_bytes),sizeof(friendly_formation_bytes),sizeof(friendly_proposal_shortlist_bytes),sizeof(friendly_proposal_split_bytes),sizeof(friendly_proposal_combine_bytes),sizeof(general_evaluator_bytes),sizeof(wizard_availability_bytes),sizeof(kind8_feature_bytes),sizeof(kind9_feature_bytes),sizeof(kind5_interaction_bytes),sizeof(kind5_publish_bytes),sizeof(kind12_rank_bytes),sizeof(kind12_feature_bytes),sizeof(kind14_result_bytes),sizeof(kind14_feature_bytes),sizeof(kind5_result_bytes),sizeof(kind12_result_bytes),WIZARD_ACTOR_EXECUTION_SITES(WIZARD_ACTOR_SIZE) sizeof(sphere_execution_bytes),sizeof(regional_threat_bytes),sizeof(regional_support_bytes),sizeof(candidate_score_bytes),sizeof(candidate_weight_bytes),sizeof(summon_candidate_bytes),sizeof(task_valuation_bytes),sizeof(kind12_execution_bytes),sizeof(kind13_execution_bytes),sizeof(actor_support_bytes),sizeof(owner_snapshot_refresh_bytes),sizeof(owner_snapshot_swap_bytes)};
    u32 old[base_sites+NAV_DETAIL_COUNT],restore,total=base_sites,active[]={1,1,1,crowd_enabled||(nav_perf_file&&!nav_perf_control),yield_enabled||hold_enabled||crowd_combat_handoff,nav_perf_file&&!nav_perf_control,nav_perf_stages,nav_perf_stages,nav_perf_stages,nav_perf_stages,nav_perf_stages,nav_perf_stages,nav_perf_stages,hold_enabled,owner_task_enabled,hostile_candidate_enabled,hostile_preparation_enabled,hostile_grouping_enabled,hostile_winner_enabled,hostile_replacement_enabled,hostile_probes_enabled,hostile_probes_enabled,hostile_install_enabled,hostile_initial_groups_enabled,hostile_execution_enabled,hostile_retirement_enabled,creature_memory_enabled,creature_memory_enabled,creature_memory_enabled,creature_memory_enabled,creature_memory_enabled,owner_scheduler_enabled,task_target_refresh_enabled,spell_readiness_enabled,kind13_candidate_enabled,kind13_candidate_enabled,source_admission_enabled,source_maintenance_enabled,friendly_commit_enabled,friendly_commit_enabled,kind8_candidate_enabled,kind8_candidate_enabled,kind8_candidate_enabled,kind9_candidate_enabled,kind9_candidate_enabled,owner_task_split_enabled,owner_task_merge_enabled,friendly_formation_enabled,friendly_proposals_enabled,friendly_proposals_enabled,friendly_proposals_enabled,general_evaluator_enabled,wizard_availability_enabled,wizard_features_enabled[0],wizard_features_enabled[1],general_candidates_enabled,general_candidates_enabled,general_candidates_enabled,general_candidates_enabled,general_candidates_enabled,general_candidates_enabled,general_candidates_enabled,general_candidates_enabled,WIZARD_ACTOR_EXECUTION_SITES(WIZARD_ACTOR_ACTIVE) wizard_execution_enabled,regional_threat_enabled,regional_threat_enabled,candidate_scoring_enabled,candidate_scoring_enabled,summon_candidate_enabled,task_valuation_enabled,group_execution_enabled,group_execution_enabled,actor_support_enabled,owner_snapshot_enabled,owner_snapshot_enabled};
#undef WIZARD_ACTOR_ADDRESS
#undef WIZARD_ACTOR_SIZE
#undef WIZARD_ACTOR_ACTIVE
    _Static_assert(NAV_DETAIL_COUNT <= 256, "detail hook indices fit in a byte");
    static u8 details[NAV_DETAIL_COUNT];
    u32 detail_count=0;
    for(u32 i=0;i<NAV_DETAIL_COUNT;++i)if(nav_detail_enabled(i))details[detail_count++]=i;
    total+=detail_count;
    for(u32 i=0;i<total;++i){
        u32 address=i<base_sites?sites[i]:nav_detail_sites[details[i-base_sites]].site;
        u32 extent=i<base_sites?sizes[i]:nav_detail_sites[details[i-base_sites]].size;
        if((i>=base_sites||active[i])&&!VirtualProtect((void*)address,extent,0x40,old+i)){
            for(u32 j=i;j--;){
                if(j>=base_sites)VirtualProtect((void*)nav_detail_sites[details[j-base_sites]].site,nav_detail_sites[details[j-base_sites]].size,old[j],&restore);
                else if(active[j])VirtualProtect((void*)sites[j],sizes[j],old[j],&restore);
            }
            return 0;
        }
    }
    original_key=(KeyFn)previous_key;original_mouse=(MouseFn)previous_mouse;
    put((void*)sites[0],(u32)&RtsControlsWorldKeyV1);put((void*)sites[1],(u32)&mouse);
    *(u8*)sites[2]=0xe9;put((void*)(sites[2]+1),(u32)&reset_actor-sites[2]-5);
    *(u8*)(sites[2]+5)=*(u8*)(sites[2]+6)=0x90;
    if(active[3]){*(u8*)sites[3]=0xe9;put((void*)(sites[3]+1),(u32)&crowd_tick_entry-sites[3]-5);}
    if(active[4]){*(u8*)sites[4]=0xe9;put((void*)(sites[4]+1),(u32)&yield_command_entry-sites[4]-5);}
    if(owner_task_enabled)
        put((void*)(OWNER_TASK_CALL+1),(u32)&owner_task_entry-OWNER_TASK_CALL-5);
    if(owner_task_split_enabled)
        put((void*)(OWNER_TASK_SPLIT_CALL+1),(u32)&owner_task_entry-OWNER_TASK_SPLIT_CALL-5);
    if(owner_task_merge_enabled)
        put((void*)(OWNER_TASK_MERGE_CALL+1),(u32)&owner_task_entry-OWNER_TASK_MERGE_CALL-5);
    if(hostile_candidate_enabled){
        *(u8*)HOSTILE_CANDIDATE_SITE=0xe9;
        put((void*)(HOSTILE_CANDIDATE_SITE+1),(u32)&hostile_candidate_entry-HOSTILE_CANDIDATE_SITE-5);
    }
    if(hostile_winner_enabled)
        put((void*)HOSTILE_WINNER_SLOT,(u32)&hostile_winner_entry);
    if(hostile_preparation_enabled)
        put((void*)HOSTILE_PREPARATION_SLOT,(u32)&hostile_preparation_entry);
    if(hostile_grouping_enabled){
        *(u8*)HOSTILE_GROUPING_SITE=0xe9;
        put((void*)(HOSTILE_GROUPING_SITE+1),(u32)&hostile_grouping_entry-HOSTILE_GROUPING_SITE-5);
        for(u32 i=5;i<sizeof(hostile_grouping_bytes);++i)*(u8*)(HOSTILE_GROUPING_SITE+i)=0x90;
    }
    if(hostile_replacement_enabled){
        *(u8*)HOSTILE_REPLACEMENT_SITE=0xe9;
        put((void*)(HOSTILE_REPLACEMENT_SITE+1),(u32)&hostile_replacement_entry-HOSTILE_REPLACEMENT_SITE-5);
    }
    if(hostile_probes_enabled){
        put((void*)HOSTILE_PROBES_SLOT,(u32)&hostile_probes_entry);
        *(u8*)HOSTILE_PROBES_EXIT=0xe9;
        put((void*)(HOSTILE_PROBES_EXIT+1),(u32)&hostile_probes_exit-HOSTILE_PROBES_EXIT-5);
        *(u8*)(HOSTILE_PROBES_EXIT+5)=0x90;
    }
    if(hostile_install_enabled)
        put((void*)(HOSTILE_INSTALL_CALL+1),(u32)&hostile_install_entry-HOSTILE_INSTALL_CALL-5);
    if(hostile_execution_enabled)put((void*)HOSTILE_EXECUTION_SLOT,(u32)&hostile_execution_entry);
    if(hostile_initial_groups_enabled){
        *(u8*)HOSTILE_INITIAL_GROUPS_SITE=0xe9;
        put((void*)(HOSTILE_INITIAL_GROUPS_SITE+1),(u32)&hostile_initial_groups_entry-HOSTILE_INITIAL_GROUPS_SITE-5);
        for(u32 i=5;i<sizeof(hostile_initial_groups_bytes);++i)*(u8*)(HOSTILE_INITIAL_GROUPS_SITE+i)=0x90;
    }
    if(hostile_retirement_enabled){
        *(u8*)HOSTILE_RETIREMENT_SITE=0xe9;
        put((void*)(HOSTILE_RETIREMENT_SITE+1),(u32)&hostile_retirement_entry-HOSTILE_RETIREMENT_SITE-5);
        for(u32 i=5;i<sizeof(hostile_retirement_bytes);++i)*(u8*)(HOSTILE_RETIREMENT_SITE+i)=0x90;
    }
    if(creature_memory_enabled)for(u32 i=0;i<CREATURE_MEMORY_SITES;++i){
        const u32 site=creature_memory_sites[i].address;
        *(u8*)site=0xe9;
        put((void*)(site+1),(u32)creature_memory_sites[i].entry-site-5);
        for(u32 j=5;j<creature_memory_sites[i].size;++j)*(u8*)(site+j)=0x90;
    }
    for(u32 i=0;i<WIZARD_CANDIDATE_SITES;++i)if(wizard_candidate_site_enabled(i)){
        const u32 site=wizard_candidate_sites[i].address;
        *(u8*)site=0xe9;
        put((void*)(site+1),(u32)wizard_candidate_sites[i].entry-site-5);
        for(u32 j=5;j<wizard_candidate_sites[i].size;++j)*(u8*)(site+j)=0x90;
    }
    if(regional_threat_enabled)for(u32 i=0;i<REGIONAL_THREAT_SITES;++i){
        const u32 site=regional_threat_sites[i].address;
        *(u8*)site=0xe9;
        put((void*)(site+1),(u32)regional_threat_sites[i].entry-site-5);
        for(u32 j=5;j<regional_threat_sites[i].size;++j)*(u8*)(site+j)=0x90;
    }
    if(candidate_scoring_enabled)for(u32 i=0;i<CANDIDATE_SCORING_SITES;++i){
        const u32 site=candidate_scoring_sites[i].address;
        *(u8*)site=0xe9;
        put((void*)(site+1),(u32)candidate_scoring_sites[i].entry-site-5);
        for(u32 j=5;j<candidate_scoring_sites[i].size;++j)*(u8*)(site+j)=0x90;
    }
    if(wizard_execution_enabled)for(u32 i=0;i<WIZARD_EXECUTION_SITES;++i){
        const u32 site=wizard_execution_sites[i].address;
        *(u8*)site=0xe9;
        put((void*)(site+1),(u32)wizard_execution_sites[i].entry-site-5);
        for(u32 j=5;j<wizard_execution_sites[i].size;++j)*(u8*)(site+j)=0x90;
    }
    if(general_candidates_enabled)for(u32 i=0;i<GENERAL_CANDIDATE_SITES;++i){
        const u32 site=general_candidate_sites[i].address;
        *(u8*)site=0xe9;
        put((void*)(site+1),(u32)general_candidate_sites[i].entry-site-5);
        for(u32 j=5;j<general_candidate_sites[i].size;++j)*(u8*)(site+j)=0x90;
    }
    for(u32 i=0;i<WIZARD_FEATURE_SITES;++i)if(wizard_features_enabled[i]){
        const u32 site=wizard_feature_sites[i].address;
        *(u8*)site=0xe9;
        put((void*)(site+1),(u32)wizard_feature_sites[i].entry-site-5);
        for(u32 j=5;j<wizard_feature_sites[i].size;++j)*(u8*)(site+j)=0x90;
    }
    if(friendly_proposals_enabled)for(u32 i=0;i<FRIENDLY_PROPOSAL_SITES;++i){
        const u32 site=friendly_proposal_sites[i].address;
        *(u8*)site=0xe9;
        put((void*)(site+1),(u32)friendly_proposal_sites[i].entry-site-5);
        for(u32 j=5;j<friendly_proposal_sites[i].size;++j)*(u8*)(site+j)=0x90;
    }
    if(general_evaluator_enabled){
        *(u8*)GENERAL_EVALUATOR_SITE=0xe9;
        put((void*)(GENERAL_EVALUATOR_SITE+1),(u32)&general_evaluator_entry-GENERAL_EVALUATOR_SITE-5);
        *(u8*)(GENERAL_EVALUATOR_SITE+5)=0x90;
    }
    if(friendly_formation_enabled){
        *(u8*)FRIENDLY_FORMATION_SITE=0xe9;
        put((void*)(FRIENDLY_FORMATION_SITE+1),(u32)&friendly_formation_entry-FRIENDLY_FORMATION_SITE-5);
    }
    if(friendly_commit_enabled){
        *(u8*)FRIENDLY_SPLIT_SITE=0xe9;
        put((void*)(FRIENDLY_SPLIT_SITE+1),(u32)&friendly_split_entry-FRIENDLY_SPLIT_SITE-5);
        *(u8*)FRIENDLY_MERGE_SITE=0xe9;
        put((void*)(FRIENDLY_MERGE_SITE+1),(u32)&friendly_merge_entry-FRIENDLY_MERGE_SITE-5);
    }
    if(source_admission_enabled){
        *(u8*)SOURCE_ADMISSION_SITE=0xe9;
        put((void*)(SOURCE_ADMISSION_SITE+1),(u32)&source_admission_entry-SOURCE_ADMISSION_SITE-5);
    }
    if(source_maintenance_enabled){
        *(u8*)SOURCE_MAINTENANCE_SITE=0xe9;
        put((void*)(SOURCE_MAINTENANCE_SITE+1),(u32)&source_maintenance_entry-SOURCE_MAINTENANCE_SITE-5);
        *(u8*)(SOURCE_MAINTENANCE_SITE+5)=0x90;
    }
    if(kind13_candidate_enabled){
        *(u8*)KIND13_SEARCH_EXIT=0xe9;
        put((void*)(KIND13_SEARCH_EXIT+1),(u32)&kind13_candidate_search_exit-KIND13_SEARCH_EXIT-5);
        *(u8*)(KIND13_SEARCH_EXIT+5)=0x90;
        put((void*)KIND13_CANDIDATE_SLOT,(u32)&kind13_candidate_entry);
    }
    if(group_execution_enabled){
        put((void*)KIND12_EXECUTION_SLOT,(u32)&kind12_execution_entry);
        put((void*)KIND13_EXECUTION_SLOT,(u32)&kind13_execution_entry);
    }
    if(wizard_availability_enabled){
        *(u8*)WIZARD_AVAILABILITY_SITE=0xe9;
        put((void*)(WIZARD_AVAILABILITY_SITE+1),(u32)&wizard_availability_entry-WIZARD_AVAILABILITY_SITE-5);
        for(u32 i=5;i<sizeof(wizard_availability_bytes);++i)*(u8*)(WIZARD_AVAILABILITY_SITE+i)=0x90;
    }
    if(summon_candidate_enabled){
        *(u8*)SUMMON_CANDIDATE_SITE=0xe9;
        put((void*)(SUMMON_CANDIDATE_SITE+1),(u32)&summon_candidate_entry-SUMMON_CANDIDATE_SITE-5);
        for(u32 i=5;i<sizeof(summon_candidate_bytes);++i)*(u8*)(SUMMON_CANDIDATE_SITE+i)=0x90;
    }
    if(task_valuation_enabled){
        *(u8*)TASK_VALUATION_SITE=0xe9;
        put((void*)(TASK_VALUATION_SITE+1),(u32)&task_valuation_entry-TASK_VALUATION_SITE-5);
        for(u32 i=5;i<sizeof(task_valuation_bytes);++i)*(u8*)(TASK_VALUATION_SITE+i)=0x90;
    }
    if(actor_support_enabled){
        *(u8*)ACTOR_SUPPORT_SITE=0xe9;
        put((void*)(ACTOR_SUPPORT_SITE+1),(u32)&actor_support_entry-ACTOR_SUPPORT_SITE-5);
    }
    if(owner_snapshot_enabled){
        *(u8*)OWNER_SNAPSHOT_REFRESH_SITE=0xe9;
        put((void*)(OWNER_SNAPSHOT_REFRESH_SITE+1),(u32)&owner_snapshot_refresh_entry-OWNER_SNAPSHOT_REFRESH_SITE-5);
        *(u8*)(OWNER_SNAPSHOT_REFRESH_SITE+5)=0x90;
        *(u8*)OWNER_SNAPSHOT_SWAP_SITE=0xe9;
        put((void*)(OWNER_SNAPSHOT_SWAP_SITE+1),(u32)&owner_snapshot_swap_entry-OWNER_SNAPSHOT_SWAP_SITE-5);
    }
    if(spell_readiness_enabled){
        *(u8*)SPELL_READINESS_SITE=0xe9;
        put((void*)(SPELL_READINESS_SITE+1),(u32)&spell_readiness_entry-SPELL_READINESS_SITE-5);
    }
    if(task_target_refresh_enabled){
        *(u8*)TASK_TARGET_REFRESH_SITE=0xe9;
        put((void*)(TASK_TARGET_REFRESH_SITE+1),(u32)&task_target_refresh_entry-TASK_TARGET_REFRESH_SITE-5);
    }
    if(owner_scheduler_enabled){
        *(u8*)OWNER_SCHEDULER_SITE=0xe9;
        put((void*)(OWNER_SCHEDULER_SITE+1),(u32)&owner_scheduler_entry-OWNER_SCHEDULER_SITE-5);
        *(u8*)(OWNER_SCHEDULER_SITE+5)=0x90;
    }
    if(active[13])put((void*)(sites[13]+1),(u32)&hold_entry-sites[13]-5);
    if(active[5]){*(u8*)sites[5]=0xe9;put((void*)(sites[5]+1),(u32)&nav_perf_sequence_entry-sites[5]-5);*(u8*)(sites[5]+5)=0x90;}
    void(*stage_entries[])(void)={nav_entry_animation,nav_entry_queue,nav_entry_queue,nav_entry_pacer,nav_entry_queue_return,nav_entry_queue_alternate_return,nav_entry_pacer_return};
    if(nav_perf_stages)for(u32 i=0;i<7;++i){*(u8*)sites[6+i]=i<4?0xe8:0xe9;put((void*)(sites[6+i]+1),(u32)stage_entries[i]-sites[6+i]-5);if(sizes[6+i]==6)*(u8*)(sites[6+i]+5)=0x90;}
    for(u32 index=0;index<detail_count;++index){
        const u32 i=details[index];
        u32 site=nav_detail_sites[i].site;
        *(u8*)site=nav_detail_sites[i].opcode;
        put((void*)(site+1),(u32)nav_detail_entries[i]-site-5);
        for(u32 j=5;j<nav_detail_sites[i].size;++j)*(u8*)(site+j)=0x90;
    }
    int ok=FlushInstructionCache(GetCurrentProcess(),(void*)sites[2],7)&&
        (!active[3]||FlushInstructionCache(GetCurrentProcess(),(void*)sites[3],5))&&
        (!active[4]||FlushInstructionCache(GetCurrentProcess(),(void*)sites[4],5))&&
        (!owner_task_enabled||FlushInstructionCache(GetCurrentProcess(),(void*)OWNER_TASK_CALL,5))&&
        (!owner_task_split_enabled||FlushInstructionCache(GetCurrentProcess(),(void*)OWNER_TASK_SPLIT_CALL,5))&&
        (!owner_task_merge_enabled||FlushInstructionCache(GetCurrentProcess(),(void*)OWNER_TASK_MERGE_CALL,5))&&
        (!hostile_candidate_enabled||FlushInstructionCache(GetCurrentProcess(),(void*)HOSTILE_CANDIDATE_SITE,5))&&
        (!hostile_grouping_enabled||FlushInstructionCache(GetCurrentProcess(),(void*)HOSTILE_GROUPING_SITE,sizeof(hostile_grouping_bytes)))&&
        (!hostile_replacement_enabled||FlushInstructionCache(GetCurrentProcess(),(void*)HOSTILE_REPLACEMENT_SITE,sizeof(hostile_replacement_bytes)))&&
        (!hostile_probes_enabled||FlushInstructionCache(GetCurrentProcess(),(void*)HOSTILE_PROBES_EXIT,sizeof(hostile_probes_exit_bytes)))&&
        (!hostile_install_enabled||FlushInstructionCache(GetCurrentProcess(),(void*)HOSTILE_INSTALL_CALL,5))&&
        (!hostile_initial_groups_enabled||FlushInstructionCache(GetCurrentProcess(),(void*)HOSTILE_INITIAL_GROUPS_SITE,sizeof(hostile_initial_groups_bytes)))&&
        (!hostile_retirement_enabled||FlushInstructionCache(GetCurrentProcess(),(void*)HOSTILE_RETIREMENT_SITE,sizeof(hostile_retirement_bytes)))&&
        (!general_evaluator_enabled||FlushInstructionCache(GetCurrentProcess(),(void*)GENERAL_EVALUATOR_SITE,sizeof(general_evaluator_bytes)))&&
        (!friendly_formation_enabled||FlushInstructionCache(GetCurrentProcess(),(void*)FRIENDLY_FORMATION_SITE,sizeof(friendly_formation_bytes)))&&
        (!friendly_commit_enabled||(FlushInstructionCache(GetCurrentProcess(),(void*)FRIENDLY_SPLIT_SITE,sizeof(friendly_split_bytes))&&
            FlushInstructionCache(GetCurrentProcess(),(void*)FRIENDLY_MERGE_SITE,sizeof(friendly_merge_bytes))))&&
        (!source_admission_enabled||FlushInstructionCache(GetCurrentProcess(),(void*)SOURCE_ADMISSION_SITE,sizeof(source_admission_bytes)))&&
        (!source_maintenance_enabled||FlushInstructionCache(GetCurrentProcess(),(void*)SOURCE_MAINTENANCE_SITE,sizeof(source_maintenance_bytes)))&&
        (!kind13_candidate_enabled||FlushInstructionCache(GetCurrentProcess(),(void*)KIND13_SEARCH_EXIT,sizeof(kind13_search_exit_bytes)))&&
        (!wizard_availability_enabled||FlushInstructionCache(GetCurrentProcess(),(void*)WIZARD_AVAILABILITY_SITE,sizeof(wizard_availability_bytes)))&&
        (!summon_candidate_enabled||FlushInstructionCache(GetCurrentProcess(),(void*)SUMMON_CANDIDATE_SITE,sizeof(summon_candidate_bytes)))&&
        (!group_execution_enabled||
            (FlushInstructionCache(GetCurrentProcess(),(void*)KIND12_EXECUTION_SLOT,sizeof(kind12_execution_bytes))&&
             FlushInstructionCache(GetCurrentProcess(),(void*)KIND13_EXECUTION_SLOT,sizeof(kind13_execution_bytes))))&&
        (!task_valuation_enabled||FlushInstructionCache(GetCurrentProcess(),(void*)TASK_VALUATION_SITE,sizeof(task_valuation_bytes)))&&
        (!actor_support_enabled||FlushInstructionCache(GetCurrentProcess(),(void*)ACTOR_SUPPORT_SITE,sizeof(actor_support_bytes)))&&
        (!owner_snapshot_enabled||
            (FlushInstructionCache(GetCurrentProcess(),(void*)OWNER_SNAPSHOT_REFRESH_SITE,sizeof(owner_snapshot_refresh_bytes))&&
             FlushInstructionCache(GetCurrentProcess(),(void*)OWNER_SNAPSHOT_SWAP_SITE,sizeof(owner_snapshot_swap_bytes))))&&
        (!spell_readiness_enabled||FlushInstructionCache(GetCurrentProcess(),(void*)SPELL_READINESS_SITE,sizeof(spell_readiness_bytes)))&&
        (!task_target_refresh_enabled||FlushInstructionCache(GetCurrentProcess(),(void*)TASK_TARGET_REFRESH_SITE,sizeof(task_target_refresh_bytes)))&&
        (!owner_scheduler_enabled||FlushInstructionCache(GetCurrentProcess(),(void*)OWNER_SCHEDULER_SITE,sizeof(owner_scheduler_bytes)))&&
        (!active[13]||FlushInstructionCache(GetCurrentProcess(),(void*)sites[13],5))&&
        (!active[5]||FlushInstructionCache(GetCurrentProcess(),(void*)sites[5],6));
    if(creature_memory_enabled)for(u32 i=0;i<CREATURE_MEMORY_SITES;++i)
        if(!FlushInstructionCache(GetCurrentProcess(),(void*)creature_memory_sites[i].address,creature_memory_sites[i].size))ok=0;
    if(nav_perf_stages)for(u32 i=0;i<7;++i)if(!FlushInstructionCache(GetCurrentProcess(),(void*)sites[6+i],sizes[6+i]))ok=0;
    for(u32 index=0;index<detail_count;++index){
        const u32 i=details[index];
        if(!FlushInstructionCache(GetCurrentProcess(),(void*)nav_detail_sites[i].site,nav_detail_sites[i].size))ok=0;
    }
    for(u32 i=0;i<WIZARD_CANDIDATE_SITES;++i)
        if(wizard_candidate_site_enabled(i)&&!FlushInstructionCache(GetCurrentProcess(),
            (void*)wizard_candidate_sites[i].address,wizard_candidate_sites[i].size))ok=0;
    if(friendly_proposals_enabled)for(u32 i=0;i<FRIENDLY_PROPOSAL_SITES;++i)
        if(!FlushInstructionCache(GetCurrentProcess(),(void*)friendly_proposal_sites[i].address,friendly_proposal_sites[i].size))ok=0;
    for(u32 i=0;i<WIZARD_FEATURE_SITES;++i)
        if(wizard_features_enabled[i]&&!FlushInstructionCache(GetCurrentProcess(),
            (void*)wizard_feature_sites[i].address,wizard_feature_sites[i].size))ok=0;
    if(general_candidates_enabled)for(u32 i=0;i<GENERAL_CANDIDATE_SITES;++i)
        if(!FlushInstructionCache(GetCurrentProcess(),(void*)general_candidate_sites[i].address,
                                  general_candidate_sites[i].size))ok=0;
    if(wizard_execution_enabled)for(u32 i=0;i<WIZARD_EXECUTION_SITES;++i)
        if(!FlushInstructionCache(GetCurrentProcess(),(void*)wizard_execution_sites[i].address,
                                  wizard_execution_sites[i].size))ok=0;
    if(regional_threat_enabled)for(u32 i=0;i<REGIONAL_THREAT_SITES;++i)
        if(!FlushInstructionCache(GetCurrentProcess(),(void*)regional_threat_sites[i].address,
                                  regional_threat_sites[i].size))ok=0;
    if(candidate_scoring_enabled)for(u32 i=0;i<CANDIDATE_SCORING_SITES;++i)
        if(!FlushInstructionCache(GetCurrentProcess(),(void*)candidate_scoring_sites[i].address,
                                  candidate_scoring_sites[i].size))ok=0;
    if(!ok) {
        if(regional_threat_enabled)for(u32 i=0;i<REGIONAL_THREAT_SITES;++i){
            const u32 site=regional_threat_sites[i].address,size=regional_threat_sites[i].size;
            copy((void*)site,regional_threat_sites[i].bytes,size);
            FlushInstructionCache(GetCurrentProcess(),(void*)site,size);
        }
        if(candidate_scoring_enabled)for(u32 i=0;i<CANDIDATE_SCORING_SITES;++i){
            const u32 site=candidate_scoring_sites[i].address,size=candidate_scoring_sites[i].size;
            copy((void*)site,candidate_scoring_sites[i].bytes,size);
            FlushInstructionCache(GetCurrentProcess(),(void*)site,size);
        }
        if(wizard_execution_enabled)for(u32 i=0;i<WIZARD_EXECUTION_SITES;++i){
            const u32 site=wizard_execution_sites[i].address,size=wizard_execution_sites[i].size;
            copy((void*)site,wizard_execution_sites[i].bytes,size);
            FlushInstructionCache(GetCurrentProcess(),(void*)site,size);
        }
        if(general_candidates_enabled)for(u32 i=0;i<GENERAL_CANDIDATE_SITES;++i){
            const u32 site=general_candidate_sites[i].address,size=general_candidate_sites[i].size;
            copy((void*)site,general_candidate_sites[i].bytes,size);
            FlushInstructionCache(GetCurrentProcess(),(void*)site,size);
        }
        for(u32 i=0;i<WIZARD_FEATURE_SITES;++i)if(wizard_features_enabled[i]){
            const u32 site=wizard_feature_sites[i].address,size=wizard_feature_sites[i].size;
            copy((void*)site,wizard_feature_sites[i].bytes,size);
            FlushInstructionCache(GetCurrentProcess(),(void*)site,size);
        }
        if(general_evaluator_enabled){
            copy((void*)GENERAL_EVALUATOR_SITE,general_evaluator_bytes,sizeof(general_evaluator_bytes));
            FlushInstructionCache(GetCurrentProcess(),(void*)GENERAL_EVALUATOR_SITE,sizeof(general_evaluator_bytes));
        }
        if(friendly_proposals_enabled)for(u32 i=0;i<FRIENDLY_PROPOSAL_SITES;++i){
            const u32 site=friendly_proposal_sites[i].address,size=friendly_proposal_sites[i].size;
            copy((void*)site,friendly_proposal_sites[i].bytes,size);
            FlushInstructionCache(GetCurrentProcess(),(void*)site,size);
        }
        for(u32 i=0;i<WIZARD_CANDIDATE_SITES;++i)if(wizard_candidate_site_enabled(i)){
            const u32 site=wizard_candidate_sites[i].address,size=wizard_candidate_sites[i].size;
            copy((void*)site,wizard_candidate_sites[i].bytes,size);
            FlushInstructionCache(GetCurrentProcess(),(void*)site,size);
        }
        if(friendly_formation_enabled){
            copy((void*)FRIENDLY_FORMATION_SITE,friendly_formation_bytes,sizeof(friendly_formation_bytes));
            FlushInstructionCache(GetCurrentProcess(),(void*)FRIENDLY_FORMATION_SITE,sizeof(friendly_formation_bytes));
        }
        if(friendly_commit_enabled){
            copy((void*)FRIENDLY_SPLIT_SITE,friendly_split_bytes,sizeof(friendly_split_bytes));
            copy((void*)FRIENDLY_MERGE_SITE,friendly_merge_bytes,sizeof(friendly_merge_bytes));
            FlushInstructionCache(GetCurrentProcess(),(void*)FRIENDLY_SPLIT_SITE,sizeof(friendly_split_bytes));
            FlushInstructionCache(GetCurrentProcess(),(void*)FRIENDLY_MERGE_SITE,sizeof(friendly_merge_bytes));
        }
        if(source_admission_enabled){
            copy((void*)SOURCE_ADMISSION_SITE,source_admission_bytes,sizeof(source_admission_bytes));
            FlushInstructionCache(GetCurrentProcess(),(void*)SOURCE_ADMISSION_SITE,sizeof(source_admission_bytes));
        }
        if(source_maintenance_enabled){
            copy((void*)SOURCE_MAINTENANCE_SITE,source_maintenance_bytes,sizeof(source_maintenance_bytes));
            FlushInstructionCache(GetCurrentProcess(),(void*)SOURCE_MAINTENANCE_SITE,sizeof(source_maintenance_bytes));
        }
        if(kind13_candidate_enabled){
            copy((void*)KIND13_CANDIDATE_SLOT,kind13_candidate_slot_bytes,sizeof(kind13_candidate_slot_bytes));
            copy((void*)KIND13_SEARCH_EXIT,kind13_search_exit_bytes,sizeof(kind13_search_exit_bytes));
            FlushInstructionCache(GetCurrentProcess(),(void*)KIND13_SEARCH_EXIT,sizeof(kind13_search_exit_bytes));
        }
        if(wizard_availability_enabled){
            copy((void*)WIZARD_AVAILABILITY_SITE,wizard_availability_bytes,sizeof(wizard_availability_bytes));
            FlushInstructionCache(GetCurrentProcess(),(void*)WIZARD_AVAILABILITY_SITE,sizeof(wizard_availability_bytes));
        }
        if(summon_candidate_enabled){
            copy((void*)SUMMON_CANDIDATE_SITE,summon_candidate_bytes,sizeof(summon_candidate_bytes));
            FlushInstructionCache(GetCurrentProcess(),(void*)SUMMON_CANDIDATE_SITE,sizeof(summon_candidate_bytes));
        }
        if(group_execution_enabled){
            copy((void*)KIND12_EXECUTION_SLOT,kind12_execution_bytes,sizeof(kind12_execution_bytes));
            copy((void*)KIND13_EXECUTION_SLOT,kind13_execution_bytes,sizeof(kind13_execution_bytes));
            FlushInstructionCache(GetCurrentProcess(),(void*)KIND12_EXECUTION_SLOT,sizeof(kind12_execution_bytes));
            FlushInstructionCache(GetCurrentProcess(),(void*)KIND13_EXECUTION_SLOT,sizeof(kind13_execution_bytes));
        }
        if(task_valuation_enabled){
            copy((void*)TASK_VALUATION_SITE,task_valuation_bytes,sizeof(task_valuation_bytes));
            FlushInstructionCache(GetCurrentProcess(),(void*)TASK_VALUATION_SITE,sizeof(task_valuation_bytes));
        }
        if(actor_support_enabled){
            copy((void*)ACTOR_SUPPORT_SITE,actor_support_bytes,sizeof(actor_support_bytes));
            FlushInstructionCache(GetCurrentProcess(),(void*)ACTOR_SUPPORT_SITE,sizeof(actor_support_bytes));
        }
        if(owner_snapshot_enabled){
            copy((void*)OWNER_SNAPSHOT_REFRESH_SITE,owner_snapshot_refresh_bytes,sizeof(owner_snapshot_refresh_bytes));
            copy((void*)OWNER_SNAPSHOT_SWAP_SITE,owner_snapshot_swap_bytes,sizeof(owner_snapshot_swap_bytes));
            FlushInstructionCache(GetCurrentProcess(),(void*)OWNER_SNAPSHOT_REFRESH_SITE,sizeof(owner_snapshot_refresh_bytes));
            FlushInstructionCache(GetCurrentProcess(),(void*)OWNER_SNAPSHOT_SWAP_SITE,sizeof(owner_snapshot_swap_bytes));
        }
        if(spell_readiness_enabled){
            copy((void*)SPELL_READINESS_SITE,spell_readiness_bytes,sizeof(spell_readiness_bytes));
            FlushInstructionCache(GetCurrentProcess(),(void*)SPELL_READINESS_SITE,sizeof(spell_readiness_bytes));
        }
        if(task_target_refresh_enabled){
            copy((void*)TASK_TARGET_REFRESH_SITE,task_target_refresh_bytes,sizeof(task_target_refresh_bytes));
            FlushInstructionCache(GetCurrentProcess(),(void*)TASK_TARGET_REFRESH_SITE,sizeof(task_target_refresh_bytes));
        }
        if(owner_scheduler_enabled){
            copy((void*)OWNER_SCHEDULER_SITE,owner_scheduler_bytes,sizeof(owner_scheduler_bytes));
            FlushInstructionCache(GetCurrentProcess(),(void*)OWNER_SCHEDULER_SITE,sizeof(owner_scheduler_bytes));
        }
        if(creature_memory_enabled)for(u32 i=0;i<CREATURE_MEMORY_SITES;++i){
            const u32 site=creature_memory_sites[i].address,size=creature_memory_sites[i].size;
            copy((void*)site,creature_memory_sites[i].bytes,size);
            FlushInstructionCache(GetCurrentProcess(),(void*)site,size);
        }
        if(hostile_retirement_enabled){
            copy((void*)HOSTILE_RETIREMENT_SITE,hostile_retirement_bytes,sizeof(hostile_retirement_bytes));
            FlushInstructionCache(GetCurrentProcess(),(void*)HOSTILE_RETIREMENT_SITE,sizeof(hostile_retirement_bytes));
        }
        if(hostile_execution_enabled)put((void*)HOSTILE_EXECUTION_SLOT,HOSTILE_EXECUTION_ORIGINAL);
        if(hostile_initial_groups_enabled){
            copy((void*)HOSTILE_INITIAL_GROUPS_SITE,hostile_initial_groups_bytes,sizeof(hostile_initial_groups_bytes));
            FlushInstructionCache(GetCurrentProcess(),(void*)HOSTILE_INITIAL_GROUPS_SITE,sizeof(hostile_initial_groups_bytes));
        }
        if(hostile_install_enabled){
            copy((void*)HOSTILE_INSTALL_CALL,hostile_install_call_bytes,sizeof(hostile_install_call_bytes));
            FlushInstructionCache(GetCurrentProcess(),(void*)HOSTILE_INSTALL_CALL,5);
        }
        if(hostile_probes_enabled){
            put((void*)HOSTILE_PROBES_SLOT,HOSTILE_PROBES_ORIGINAL);
            copy((void*)HOSTILE_PROBES_EXIT,hostile_probes_exit_bytes,sizeof(hostile_probes_exit_bytes));
            FlushInstructionCache(GetCurrentProcess(),(void*)HOSTILE_PROBES_EXIT,sizeof(hostile_probes_exit_bytes));
        }
        if(hostile_replacement_enabled){
            copy((void*)HOSTILE_REPLACEMENT_SITE,hostile_replacement_bytes,sizeof(hostile_replacement_bytes));
            FlushInstructionCache(GetCurrentProcess(),(void*)HOSTILE_REPLACEMENT_SITE,sizeof(hostile_replacement_bytes));
        }
        if(hostile_grouping_enabled){
            copy((void*)HOSTILE_GROUPING_SITE,hostile_grouping_bytes,sizeof(hostile_grouping_bytes));
            FlushInstructionCache(GetCurrentProcess(),(void*)HOSTILE_GROUPING_SITE,sizeof(hostile_grouping_bytes));
        }
        if(hostile_winner_enabled)
            put((void*)HOSTILE_WINNER_SLOT,HOSTILE_WINNER_ORIGINAL);
        if(hostile_preparation_enabled)
            put((void*)HOSTILE_PREPARATION_SLOT,HOSTILE_PREPARATION_ORIGINAL);
        if(owner_task_merge_enabled){
            copy((void*)OWNER_TASK_MERGE_CALL,owner_task_merge_call_bytes,sizeof(owner_task_merge_call_bytes));
            FlushInstructionCache(GetCurrentProcess(),(void*)OWNER_TASK_MERGE_CALL,5);
        }
        if(owner_task_split_enabled){
            copy((void*)OWNER_TASK_SPLIT_CALL,owner_task_split_call_bytes,sizeof(owner_task_split_call_bytes));
            FlushInstructionCache(GetCurrentProcess(),(void*)OWNER_TASK_SPLIT_CALL,5);
        }
        if(owner_task_enabled){
            copy((void*)OWNER_TASK_CALL,owner_task_call_bytes,sizeof(owner_task_call_bytes));
            FlushInstructionCache(GetCurrentProcess(),(void*)OWNER_TASK_CALL,5);
        }
        if(hostile_candidate_enabled){
            copy((void*)HOSTILE_CANDIDATE_SITE,hostile_candidate_bytes,sizeof(hostile_candidate_bytes));
            FlushInstructionCache(GetCurrentProcess(),(void*)HOSTILE_CANDIDATE_SITE,5);
        }
        for(u32 index=0;index<detail_count;++index){
        const u32 i=details[index];
            const u32 site=nav_detail_sites[i].site,size=nav_detail_sites[i].size;
            copy((void*)site,nav_detail_sites[i].bytes,size);FlushInstructionCache(GetCurrentProcess(),(void*)site,size);
        }
        if(active[4]){const u8 bytes[]={0x8b,0x41,0x34,0x85,0xc0};copy((void*)sites[4],bytes,5);
            FlushInstructionCache(GetCurrentProcess(),(void*)sites[4],5);}
        if(active[13]){copy((void*)sites[13],hold_call_bytes,5);FlushInstructionCache(GetCurrentProcess(),(void*)sites[13],5);}
        if(active[5]){const u8 bytes[]={0x89,0xbe,0x62,0xfd,0,0};copy((void*)sites[5],bytes,6);FlushInstructionCache(GetCurrentProcess(),(void*)sites[5],6);}
        if(nav_perf_stages)for(u32 i=0;i<7;++i){copy((void*)sites[6+i],i<4?nav_stage_sites[i].bytes:nav_stage_returns[i-4].bytes,sizes[6+i]);FlushInstructionCache(GetCurrentProcess(),(void*)sites[6+i],sizes[6+i]);}
        put((void*)sites[0],previous_key);put((void*)sites[1],previous_mouse);
        for(u32 i=0;i<7;++i)*(u8*)(sites[2]+i)=trampoline[i];
        if(active[3]){const u8 bytes[]={0xa3,0x30,0x48,0x6c,0};copy((void*)sites[3],bytes,5);
            FlushInstructionCache(GetCurrentProcess(),(void*)sites[3],5);}
        FlushInstructionCache(GetCurrentProcess(),(void*)sites[2],7);
    }
    int restored=1;
    /* Overlapping sites can share a page: unwind nested protections in reverse. */
    for(u32 i=total;i--;){
        if(i>=base_sites){
            if(!VirtualProtect((void*)nav_detail_sites[details[i-base_sites]].site,nav_detail_sites[details[i-base_sites]].size,old[i],&restore))restored=0;
        }else if(active[i]&&!VirtualProtect((void*)sites[i],sizes[i],old[i],&restore))restored=0;
    }
    enabled=ok&&restored;
    key_installed=ok;
    if (enabled) {
        summon_ready_install();
        kind6_install();
        hud_group1_bypass_install();
        pf_open();
        pf_install_hooks();
        pf_install_eval_hooks(!kind6_installed && !hostile_probes_enabled,
                              !kind8_candidate_enabled,
                              !kind9_candidate_enabled,
                              !kind13_candidate_enabled);
        if (!summon_lineage_open())
            summon_lineage_path[0] = 0;
    }
    /* Keep the DLL loaded if a protection restore fails after hook publication.
     * Disabled handlers forward the original path; no dangling hook addresses. */
    return ok;
}
#include "idle_creatures.h"
#include "hud_actions.h"
#include "../../protocols/include/mnm/rts_identity_v1.h"
/* Read-only access to the existing reset counters. No capture(), owner/thread
 * adoption, generation initialization, helper calls or simulation writes. */
__declspec(dllexport) u32 WIN RtsIdentityObservationV1(u32* out,u32 bytes) {
    u32 error=GetLastError(),tid=GetCurrentThreadId();
    if(!out||bytes!=MNM_RTS_IDENTITY_BYTES||!key_installed||!enabled||
       (owner_thread&&owner_thread!=tid)){SetLastError(error);return 0;}
    u32 pool=get((void*)0x6def58),capacity=get((void*)0x6def5c),bound=get((void*)0x6df180);
    if(!pool||!capacity||capacity>256||bound>capacity){SetLastError(error);return 0;}
    for(u32 i=0;i<MNM_RTS_IDENTITY_WORDS;++i)out[i]=0;
    out[0]=MNM_RTS_IDENTITY_MAGIC0;out[1]=MNM_RTS_IDENTITY_MAGIC1;out[2]=1;out[3]=bytes;
    out[4]=1;out[5]=session;out[6]=owner_thread;out[7]=pool;out[8]=get((void*)0x6c4830);
    out[9]=capacity;out[10]=bound;for(u32 i=0;i<256;++i)out[16+i]=generations[i];
    SetLastError(error);return bytes;
}
/* The menu can use the installed submit thunk after both DLLs initialize.
 * Verify the exact owned jump before admitting the peer. */
__declspec(dllexport) u32 WIN RtsCombatSubmitOwnerV1(void) {
    u32 error=GetLastError(),ok=0;
    const u8* site=(void*)0x537bd0;
    if(crowd_combat_handoff&&enabled&&key_installed&&readable(site,5)&&
       site[0]==0xe9&&0x537bd5+get(site+1)==(u32)&yield_command_entry) {
        void* menu=GetModuleHandleA("MnmMenu.dll");
        if(menu) {
            CrowdCombatOrderObserver submit=(CrowdCombatOrderObserver)GetProcAddress(menu,MNM_COMBAT_ORDER_OBSERVER);
            CombatAttackClick click=crowd_combat_handoff==2?
                (CombatAttackClick)GetProcAddress(menu,MNM_COMBAT_ATTACK_CLICK):0;
            CrowdCombatYieldObserver yield_move=yield_enabled?
                (CrowdCombatYieldObserver)GetProcAddress(menu,MNM_COMBAT_YIELD_OBSERVER):0;
            if(submit&&(click||crowd_combat_handoff==1)&&(!yield_enabled||yield_move)) {
                crowd_combat_observer=submit;
                crowd_combat_yield_observer=yield_move;
                combat_attack_click=click;
                ok=1;
            }
        }
    }
    SetLastError(error);
    return ok;
}
__declspec(dllexport) void RtsControlsAnchor(void){}
int WIN DllMain(void* dll,u32 reason,void* reserved) {
    (void)dll;(void)reserved;u32 error=GetLastError();
    if(reason==0){
#ifdef _WIN32
        nav_energy_host_close();
        pf_close();
#endif
        crowd_close();nav_perf_close();nav_energy_close_live();selector_close();owner_task_close();hostile_features_close();hostile_candidate_close();hostile_preparation_close();hostile_grouping_close();hostile_winner_close();hostile_replacement_close();hostile_probes_close();hostile_install_close();hostile_initial_groups_close();hostile_execution_close();hostile_retirement_close();creature_memory_close();owner_scheduler_close();task_target_refresh_close();spell_readiness_close();wizard_availability_close();kind13_candidate_close();source_queue_close();friendly_commit_close();friendly_formation_close();friendly_proposals_close();general_evaluator_close();wizard_candidates_close();wizard_features_close();general_candidates_close();wizard_execution_close();regional_threat_close();candidate_scoring_close();summon_lineage_close();kind6_close();summon_ready_close();summon_cast_close();summon_candidate_close();task_valuation_close();group_execution_close();actor_support_close();owner_snapshot_close();}
    int ok=reason!=1||install();SetLastError(error);return ok;
}
