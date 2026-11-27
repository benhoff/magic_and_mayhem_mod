/* Optional one-shot idle yield, NoCD40209ca7 only. Native policy owns geometry
 * and limits; this binding owns eligibility, identities and ordinary commands. */
#include "../../game/navigation/idle_yield.h"
static u32 yield_intent[256],yield_intent_tick[256],yield_global_intent;
static const void* yield_own_command;
static void yield_zero(void* p,u32 n){volatile u8* v=p;for(u32 i=0;i<n;++i)v[i]=0;}
static MnmIdleYieldState yield_state;
static void yield_reset(void){yield_zero(yield_intent_tick,sizeof(yield_intent_tick));yield_zero(&yield_state,sizeof(yield_state));}
static void yield_command(void*,const void*) __asm__("mnm_yield_command") __attribute__((used));
static const u32 yield_command_resume __asm__("mnm_yield_command_resume") __attribute__((used))=0x537bd5;
static void __attribute__((naked)) yield_command_entry(void) {
    __asm__ volatile(
        "movl 0x34(%ecx),%eax\n testl %eax,%eax\n"
        "pushfl\n pushal\n movl %esp,%ebx\n"
        "subl $271,%esp\n andl $-16,%esp\n fnsave (%esp)\n"
        "movups %xmm0,112(%esp)\n movups %xmm1,128(%esp)\n"
        "movups %xmm2,144(%esp)\n movups %xmm3,160(%esp)\n"
        "movups %xmm4,176(%esp)\n movups %xmm5,192(%esp)\n"
        "movups %xmm6,208(%esp)\n movups %xmm7,224(%esp)\n stmxcsr 240(%esp)\n cld\n"
        "pushl 40(%ebx)\n pushl 24(%ebx)\n call mnm_yield_command\n addl $8,%esp\n"
        "frstor (%esp)\n ldmxcsr 240(%esp)\n"
        "movups 112(%esp),%xmm0\n movups 128(%esp),%xmm1\n"
        "movups 144(%esp),%xmm2\n movups 160(%esp),%xmm3\n"
        "movups 176(%esp),%xmm4\n movups 192(%esp),%xmm5\n"
        "movups 208(%esp),%xmm6\n movups 224(%esp),%xmm7\n"
        "movl %ebx,%esp\n popal\n popfl\n jmp *mnm_yield_command_resume\n");
}
static void yield_command(void* manager,const void* value) {
    u32 error=GetLastError();const u8* c=value;
    if(crowd_combat_observer&&(!yield_own_command||value!=yield_own_command)&&manager==(void*)0x6a2898)
        crowd_combat_observer(manager,value,0);
    if((yield_enabled||hold_enabled)&&owner_thread&&manager==(void*)0x6a2898&&owner_thread!=GetCurrentThreadId()){
        __sync_lock_test_and_set(&hold_enabled,0);
        __sync_lock_test_and_set(&yield_enabled,0);SetLastError(error);return;
    }
    if(hold_enabled&&manager==(void*)0x6a2898&&owner_thread==GetCurrentThreadId())
        hold_command(c);
    if(yield_enabled&&value!=yield_own_command&&manager==(void*)0x6a2898&&
       owner_thread==GetCurrentThreadId()) {
        if(!readable(c,13)||get(c+8)<13||get(c+8)>1048576)++yield_global_intent;
        else {
            u32 op=get(c+4);
            if(op==5||op==6||op==7||op==10||op==11||op==12||op==13){
                ++yield_intent[c[12]];yield_intent_tick[c[12]]=get((void*)0x6c4830);
            }else ++yield_global_intent; /* Unknown/nested/cast input wins conservatively. */
        }
        yield_state.watching=0;
    }
    SetLastError(error);
}
#include "yield_trace.h"
static int yield_idle(u32 slot) {
    if(slot>=snapshot.count)return 0;
    const MnmRtsActor* a=snapshot.actors+slot;
    if(!a->active||a->health<=0||a->owner!=snapshot.owner||a->wizard||a->type>=24||a->selected||!a->idle)return 0;
    u8* p=(void*)(get((void*)0x6def58)+slot*0xe4b);
    u8* queue=(void*)get(p+0x8f9);
    return !get(p+0xfc)&&readable(queue,12)&&!get(queue+8)&&get(p+0x64c)==UINT32_MAX&&
        get(p+0x6a8)==UINT32_MAX&&crowd_equal(crowd_cell(p+8),crowd_cell(p+0x96b));
}
typedef struct {MnmCrowdCell from;u32 slot;u8 parameters[22];} YieldProvider;
static int yield_admit(void* context,uint32_t index,MnmCrowdCell q) {
    (void)index;YieldProvider* y=context;
    typedef u32 (THIS *Legal)(void*,int,int,int,const void*);
    typedef u32 (THIS *Occupancy)(void*,int,int,int,u32,const void*);
    typedef u32 (THIS *Line)(void*,int,int,int,int,int,int,const void*);
    if(nav_perf_file)++nav_perf_calls[0];
    if(!((Legal)0x4f4900)((void*)0x6c5490,q.x,q.y,q.z,y->parameters))return 0;
    if(nav_perf_file)++nav_perf_calls[1];
    if(!((Occupancy)0x4f47d0)((void*)0x6c5490,q.x,q.y,q.z,y->slot,y->parameters))return 0;
    if(nav_perf_file)++nav_perf_calls[2];
    return ((Line)0x4f4ba0)((void*)0x6c5490,y->from.x,y->from.y,y->from.z,q.x,q.y,q.z,y->parameters);
}
/* No direct actor writes. Publication either appends one normal move record or
 * disables further yielding after any unexpected producer result. */
static int yield_submit(u32 slot,MnmCrowdCell q) {
    CrowdBuffer before,after;
    if(!yield_enabled||!crowd_buffer(&before)||before.size-before.used<21||
       !crowd_writable(before.write,21)||!crowd_writable(before.node,16)||
       !crowd_writable(before.header+16,4))return 0;
    u8 c[21]={0};put(c+4,5);put(c+8,21);c[12]=(u8)slot;
    c[13]=(u8)q.x;c[14]=(u8)(q.x>>8);c[15]=(u8)q.y;c[16]=(u8)(q.y>>8);c[17]=(u8)q.z;c[18]=(u8)(q.z>>8);
    typedef void (THIS *Submit)(void*,const void*);
    yield_own_command=c;((Submit)0x537bd0)((void*)0x6a2898,c);yield_own_command=0;
    int ok=crowd_buffer(&after)&&after.node==before.node&&after.header==before.header&&
        after.cursor==before.cursor&&after.table==before.table&&after.size==before.size&&
        after.write==before.write+21&&after.used==before.used+21&&after.commands==before.commands+1;
    if(ok)for(u32 i=0;i<21;++i)if(*(u8*)(before.write+i)!=c[i]){ok=0;break;}
    if(!ok)yield_enabled=0;
    else {
        /* Publish only the verified append, outside the player click stream. */
        if(crowd_combat_yield_observer)crowd_combat_yield_observer((const void*)before.write);
        if(nav_perf_file)++nav_perf_calls[3];
    }
    return ok;
}
static int yield_held_blocker(u32 slot,u32 pool) {
    return hold_enabled&&crowd_holds[slot].state==HOLD_ARRIVED&&
           hold_check(slot,(const u8*)(pool+slot*0xe4b));
}

static int yield_route_unchanged(const u8* mover,const MnmIdleYieldRequest* r,u32 cursor) {
    u32 count=get(mover+0x97b),now=get(mover+0x977);
    if(count>16||now>=count)return 0;
    if(!r->approach_count)return crowd_equal(crowd_cell(mover+0x97f+now*28),r->next);
    if(now!=cursor||r->approach_count>count-now)return 0;
    for(u32 i=0;i<r->approach_count;++i)
        if(!crowd_equal(crowd_cell(mover+0x97f+(now+i)*28),r->approach[i]))return 0;
    for(u32 i=0;i<=r->blocked_step;++i){
        u32 contact[CROWD_WORDS];
        crowd_occupants(contact,r->mover.slot,r->approach[i],r->dimensions,r->mover.width,r->mover.height);
        if(i<r->blocked_step&&contact[32]!=4)return 0;
        if(i==r->blocked_step&&(contact[32]!=5||contact[37]!=r->blocker.slot))return 0;
    }
    return 1;
}

static int yield_consider(u32 index,u8* mover,const u32* contact,
                          const MnmCrowdCell* approach,u32 count,u32 blocked) {
    if(!yield_enabled||contact[32]!=5||contact[39]!=snapshot.owner)return 0;
    u32 slot=contact[37],tick=get((void*)0x6c4830);
    if(!yield_idle(slot)||tick<yield_intent_tick[slot]||tick-yield_intent_tick[slot]<10)return 0;
    if(count&&yield_state.session==session&&yield_state.order==crowd_last_request.order&&
       tick>=yield_state.tick&&(yield_state.used[slot/32]&(1u<<(slot%32))))return 0;
    for(u32 i=0;i<crowd_last_request.count;++i)if(crowd_last_request.actors[i].slot==slot)return 0;
    if(get(mover+0x5ec)!=2)return 0;
    u8* blocker=(void*)(get((void*)0x6def58)+slot*0xe4b);
    u32 pool=get((void*)0x6def58),profile=get(blocker+0xac),mover_profile=get(mover+0xac);
    u32 cursor=get(mover+0x977);
    if(count&&!yield_held_blocker(slot,pool))return 0;
    YieldProvider provider={0};provider.slot=slot;provider.from=crowd_cell(blocker+8);
    if(!crowd_profile(blocker,provider.parameters))return 0;
    MnmIdleYieldRequest r;yield_zero(&r,sizeof(r));r.session=session;r.order=crowd_last_request.order;r.tick=tick;
    r.eligible=1;r.intent=yield_intent[slot]^yield_global_intent;r.dimensions=crowd_last_request.dimensions;
    r.mover=crowd_last_request.actors[index];r.mover.position=crowd_cell(mover+8);
    r.mover.original_goal=crowd_last_plan.goals[index];r.next=crowd_cell((const u8*)(contact+34));
    r.approach_count=count;r.blocked_step=blocked;
    for(u32 i=0;i<count;++i)r.approach[i]=approach[i];
    r.blocker=(MnmCrowdActor){slot,generations[slot],get(provider.parameters+4),get(provider.parameters),provider.from,provider.from};
    r.mover_fine=crowd_cell(mover+20);r.blocker_fine=crowd_cell(blocker+20);
    r.forbidden_count=crowd_last_request.count;
    for(u32 i=0;i<r.forbidden_count;++i){r.forbidden[i]=crowd_last_request.actors[i];r.forbidden[i].position=crowd_last_plan.goals[i];}
    MnmIdleYieldState candidate;copy(&candidate,&yield_state,sizeof(candidate));MnmIdleYieldPlan plan;
    mnm_idle_yield_plan(&candidate,&r,yield_admit,&provider,&plan);
    if(plan.ready){
        /* Helpers are synchronous. Recheck ownership, generation, profile,
         * queue, intent and pose immediately before the original append. */
        u8 parameters[22];
        MnmCrowdCell dimensions;
        if(!yield_enabled||!world()||get((void*)0x6def58)!=pool||!capture()||session!=r.session||
           !snapshot.actors[r.mover.slot].active||snapshot.actors[r.mover.slot].health<=0||
           snapshot.actors[r.mover.slot].owner!=snapshot.owner||
           get((void*)0x644520)!=crowd_last_owner||get((void*)0x6c54dc)!=crowd_last_cells||
           get((void*)0x65660c)!=crowd_last_terrain||!crowd_map(&dimensions)||
           !crowd_equal(dimensions,r.dimensions)||get(blocker+0xac)!=profile||
           get(mover+0xac)!=mover_profile||generations[r.mover.slot]!=r.mover.generation||
           !crowd_equal(crowd_cell(mover+20),r.mover_fine)||
           !crowd_equal(crowd_cell(mover+8),r.mover.position)||
           !yield_route_unchanged(mover,&r,cursor)||
           !crowd_equal(crowd_cell(mover+0x96b),r.mover.original_goal)||get(mover+0x5ec)!=2||
           !yield_idle(slot)||generations[slot]!=r.blocker.generation||
           (count&&!yield_held_blocker(slot,pool))||
           (yield_intent[slot]^yield_global_intent)!=r.intent||!crowd_profile(blocker,parameters)||
           !crowd_equal(crowd_cell(blocker+8),provider.from)||
           !crowd_equal(crowd_cell(blocker+20),r.blocker_fine))return 1;
        for(u32 i=0;i<22;++i)if(parameters[i]!=provider.parameters[i])return 1;
        if(!yield_submit(slot,plan.goal)){yield_log(2,&r,&plan,candidate.attempts);
            copy(&yield_state,&candidate,sizeof(candidate));return 1;}
        yield_log(1,&r,&plan,candidate.attempts);
    }
    if(!plan.ready&&candidate.attempts!=yield_state.attempts)yield_log(3,&r,&plan,candidate.attempts);
    copy(&yield_state,&candidate,sizeof(candidate));return 1;
}


static int yield_route_near_hold(const MnmCrowdActor* mover,const MnmCrowdCell* points,
                                u32 length,MnmCrowdCell dimensions) {
    u32 pool=get((void*)0x6def58); /* Validated by this update's capture. */
    for(u32 word=0;word<8;++word) {
        u32 slots=hold_arrived_slots[word];
        while(slots) {
            u32 slot=word*32+(u32)__builtin_ctz(slots);
            slots&=slots-1;
            if(slot==mover->slot||slot>=snapshot.count||crowd_holds[slot].state!=HOLD_ARRIVED||
               !snapshot.actors[slot].active||snapshot.actors[slot].health<=0)continue;
            /* Use the live cell so the existing occupancy checks can still
             * invalidate a hold whose actor has been displaced. */
            MnmCrowdCell at=crowd_cell((const u8*)(pool+slot*0xe4b+8));
            for(u32 i=0;i<length;++i)
                if(mnm_crowd_overlap(points[i],mover->width,mover->height,
                                     at,2,5,dimensions))return 1; /* Maximum admitted footprint. */
        }
    }
    return 0;
}

/* Only an already held ally can step aside for an approaching group. A
 * different or ambiguous occupant ends the scan at the first blocked point. */
static int yield_held_approach(u32 index,u8* mover,int* map_checked) {
    if(get(mover+0x5ec)!=2)return 0;
    u32 cursor=get(mover+0x977),count=get(mover+0x97b);
    if(count>16||cursor>=count)return 0;
    if(*map_checked<0)return 0;
    const MnmCrowdCell d=crowd_last_request.dimensions;
    const MnmCrowdActor* actor=crowd_last_request.actors+index;
    MnmCrowdCell points[MNM_YIELD_ROUTE_PREFIX],from=crowd_cell(mover+8);
    u32 length=0;
    while(length<MNM_YIELD_ROUTE_PREFIX&&cursor+length<count){
        MnmCrowdCell next=crowd_cell(mover+0x97f+(cursor+length)*28);
        if(!mnm_idle_yield_step(from,next,d)||next.z+(int)actor->height>d.z)break;
        points[length++]=next;
        from=next;
    }
    if(!length||!yield_route_near_hold(actor,points,length,d))return 0;
    if(!*map_checked){
        MnmCrowdCell dimensions;
        *map_checked=crowd_map(&dimensions)&&crowd_equal(dimensions,d)?1:-1;
    }
    if(*map_checked<0)return 0;
    for(u32 i=0;i<length;++i){
        u32 contact[CROWD_WORDS];
        crowd_occupants(contact,actor->slot,points[i],d,actor->width,actor->height);
        if(contact[32]==4)continue;
        if(contact[32]!=5)return 0;
        copy(contact+34,points+i,12);
        return yield_consider(index,mover,contact,points,length,i);
    }
    return 0;
}
