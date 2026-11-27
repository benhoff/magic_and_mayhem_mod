#ifndef MNM_LIVE_IDENTITY_H
#define MNM_LIVE_IDENTITY_H
/* Owned observation counters, not original embedded handles. Pure bookkeeping;
 * callers supply verified reset/activation/order-commit events and snapshots. */
typedef unsigned MnmLiveWord;
typedef struct {
    MnmLiveWord generation,reset,order,kind,target,target_generation,pending,accepted_submission;
    MnmLiveWord pending_kind,pending_target,pending_xyz[3],xyz[3];
} MnmLiveActor;
typedef struct {
    MnmLiveWord epoch,rts_session,pool,tick,serial,submitted,failed;
    MnmLiveActor actors[256];
} MnmLiveIdentity;
static unsigned mnm_live_next(MnmLiveIdentity* s,unsigned* n){if(*n==0xffffffffu){s->failed=1;return 0;}return ++*n;}
static void mnm_live_cancel(MnmLiveActor* a){a->kind=a->target=a->target_generation=a->pending=a->accepted_submission=0;}
static unsigned mnm_live_sync(MnmLiveIdentity* s,unsigned session,unsigned pool,unsigned tick,const unsigned* reset){
    if(!session||!pool||s->failed){s->failed=1;return 0;}
    const unsigned changed=!s->epoch||s->rts_session!=session||s->pool!=pool||tick<s->tick;
    if(changed){mnm_live_next(s,&s->epoch);for(unsigned i=0;i<256;++i)mnm_live_cancel(s->actors+i);}
    s->rts_session=session;s->pool=pool;s->tick=tick;
    for(unsigned i=0;i<256;++i){MnmLiveActor* a=s->actors+i;
        if(!a->generation||a->reset!=reset[i]){mnm_live_next(s,&a->generation);mnm_live_cancel(a);}
        a->reset=reset[i];
    }return changed;
}
static void mnm_live_birth(MnmLiveIdentity* s,unsigned slot){
    if(slot>=256){s->failed=1;return;}MnmLiveActor* a=s->actors+slot;mnm_live_next(s,&a->generation);mnm_live_cancel(a);
}
static void mnm_live_submit(MnmLiveIdentity* s,unsigned slot,unsigned kind,unsigned target,const unsigned* xyz){
    const unsigned serial=mnm_live_next(s,&s->submitted);
    if(slot>=256||kind<1||kind>3||(kind==1&&target>=256)){for(unsigned i=0;i<256;++i){s->actors[i].pending=serial;s->actors[i].pending_kind=0;}return;}
    MnmLiveActor* a=s->actors+slot;a->pending=serial;a->pending_kind=kind;a->pending_target=target;
    for(unsigned i=0;i<3;++i)a->pending_xyz[i]=xyz?xyz[i]:0;
}
/* Crowd spreading changes an already submitted Move inside its checked
 * queue span. It must never replace the identity or intent of a newer order. */
static inline int mnm_live_rewrite_move(MnmLiveIdentity* s,unsigned slot,
                                        const unsigned before[3],const unsigned after[3]){
    if(slot>=256||s->failed)return 0;
    MnmLiveActor* a=s->actors+slot;
    if(!a->pending||a->pending_kind!=2)return 0;
    for(unsigned i=0;i<3;++i)if(a->pending_xyz[i]!=before[i])return 0;
    for(unsigned i=0;i<3;++i)a->pending_xyz[i]=after[i];
    return 1;
}
static void mnm_live_commit(MnmLiveIdentity* s,unsigned slot,unsigned kind,unsigned target,const unsigned* xyz){
    if(slot>=256||kind<1||kind>3||(kind==1&&target>=256)){s->failed=1;return;}
    MnmLiveActor* a=s->actors+slot;unsigned match=a->pending_kind==kind;
    if(kind==1)match=match&&a->pending_target==target;
    else for(unsigned i=0;i<3;++i)if(!xyz||a->pending_xyz[i]!=xyz[i])match=0;
    a->order=mnm_live_next(s,&s->serial);a->kind=kind;a->target=kind==1?target:0;
    a->target_generation=kind==1?s->actors[target].generation:0;
    for(unsigned i=0;i<3;++i)a->xyz[i]=xyz?xyz[i]:0;
    a->accepted_submission=match?a->pending:0;
    if(match)a->pending=0;
}
static unsigned mnm_live_attack(const MnmLiveIdentity* s,unsigned slot){
    if(slot>=256||s->failed)return 0;const MnmLiveActor* a=s->actors+slot;
    return a->generation&&a->order&&a->kind==1&&!a->pending&&a->target<256&&
        a->target_generation==s->actors[a->target].generation;
}
static void mnm_live_death(MnmLiveIdentity* s,unsigned slot){
    if(slot>=256){s->failed=1;return;}
    mnm_live_cancel(s->actors+slot);
    for(unsigned i=0;i<256;++i)if(s->actors[i].kind==1&&s->actors[i].target==slot)mnm_live_cancel(s->actors+i);
}
#endif
