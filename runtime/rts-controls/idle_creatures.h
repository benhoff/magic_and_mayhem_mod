/* Included after controls helpers. Executed only on the World/input owner.
 * The menu DLL supplies its process-local mapping, never a host pointer.
 * No extra simulation tick, order submission or permanent actor reference. */
#include "../../protocols/include/mnm/idle_creatures_v1.h"
static u32 idle_ack,idle_outcome,idle_slot,idle_type,idle_heartbeat,idle_seen,idle_was_ready;
static u32 idle_epoch=1,idle_session,idle_owner=80;
static void idle_new_epoch(void){if(!++idle_epoch)idle_epoch=1;}
static void idle_feedback(u32* p){
    if(!mnm_idle_creatures_header(p))return;
    u32 host[7],seq=__atomic_load_n(p+4,__ATOMIC_ACQUIRE);
    if(seq&1)return;
    for(u32 i=0;i<7;++i)host[i]=__atomic_load_n(p+5+i,__ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if(seq!=__atomic_load_n(p+4,__ATOMIC_ACQUIRE))return;
    for(u32 i=12;i<16;++i)if(p[i])return;
    if(host[0]>1||host[5]||host[6])return;
    u32 now=GetTickCount();
    if(host[1]!=idle_heartbeat){idle_heartbeat=host[1];idle_seen=now;}
    int ready=host[0]&&host[1]&&now-idle_seen<=MNM_IDLE_CREATURES_LEASE_MS&&
        world()&&get((void*)0x6903e8)<=1&&capture();
    if((!ready&&idle_was_ready)||(ready&&(snapshot.session!=idle_session||snapshot.owner!=idle_owner)))idle_new_epoch();
    if(ready){idle_session=snapshot.session;idle_owner=snapshot.owner;}
    idle_was_ready=ready;
    u32 count=0;
    if(ready){
        u32 pool=get((void*)0x6def58);
        for(u32 i=0;i<snapshot.count;++i){
            MnmRtsActor* a=snapshot.actors+i;
            /* +fc participates in original51e530 mana production. Exclude any
             * producer even if behavior1 is momentarily reported. */
            a->idle=a->idle&&a->type<24&&!get((void*)(pool+i*0xe4b+0xfc));
            if(a->active&&a->health>0&&a->owner==snapshot.owner&&!a->wizard&&a->idle)++count;
        }
    }
    if(host[2]&&host[2]>idle_ack){
        idle_ack=host[2];idle_outcome=MNM_IDLE_UNAVAILABLE;idle_slot=idle_type=0;
        if(ready&&host[3]==idle_epoch&&host[4]==snapshot.owner){
            if(!count)idle_outcome=MNM_IDLE_EMPTY;
            else{
                copy(&candidate_policy,&policy,sizeof(policy));
                if(mnm_rts_apply(&candidate_policy,&snapshot,MNM_RTS_IDLE,0,0,now,
                                 RTS_DOUBLE_TAP_MS,0,&result)&&result.accepted&&result.selection_write){
                    for(u32 i=0;i<snapshot.count;++i)if(result.selection[i]){result.focus_slot=i;break;}
                    int applied=publish_result();
                    if(applied){
                        u32 pool=get((void*)0x6def58);
                        for(u32 i=0;i<snapshot.count;++i)
                            if((get((void*)(pool+i*0xe4b+0x68))!=0)!=(result.selection[i]!=0))applied=0;
                    }
                    if(applied){
                        copy(&policy,&candidate_policy,sizeof(policy));
                        idle_slot=result.focus_slot+1;idle_type=snapshot.actors[result.focus_slot].type;
                        idle_outcome=MNM_IDLE_FOUND;click_valid=click_released=0;
                    }else idle_outcome=MNM_IDLE_REFUSED;
                }else idle_outcome=MNM_IDLE_REFUSED;
            }
        }
    }
    u32 row[15]={ready,ready?idle_epoch:0,ready?snapshot.owner:0,count,
                 idle_ack,idle_outcome,idle_slot,idle_type,0,0,0,0,0,0,0};
    seq=__atomic_load_n(p+16,__ATOMIC_RELAXED);
    __atomic_store_n(p+16,seq+1,__ATOMIC_SEQ_CST);
    for(u32 i=0;i<15;++i)__atomic_store_n(p+17+i,row[i],__ATOMIC_RELAXED);
    __atomic_store_n(p+16,seq+2,__ATOMIC_RELEASE);
}
__declspec(dllexport) void WIN RtsIdleFeedbackV1(u32* words,u32 bytes){
    u32 error=GetLastError();
    if(enabled&&bytes==MNM_IDLE_CREATURES_BYTES&&words&&owner_thread&&owner_thread==GetCurrentThreadId())idle_feedback(words);
    SetLastError(error);
}
