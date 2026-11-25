/* Producer calls are serialized by the game tracker. Drains run only after
 * release, with their own nonblocking guard. Queue storage owns every byte. */
#include "../../protocols/include/mnm/render_command_ring.h"
#define COMMAND_QUEUE_CAPACITY (32u*1024u*1024u)
/* Power-of-two capacity divides 2^32, so physical offsets remain continuous
 * across unsigned cursor rollover. Occupancy never exceeds this capacity. */
_Static_assert((COMMAND_QUEUE_CAPACITY&(COMMAND_QUEUE_CAPACITY-1u))==0 && COMMAND_QUEUE_CAPACITY<0x80000000u,"Queue cursor distance");
static struct mnm_ring_writer command_ring;
static u8* command_queue;
static u32 command_queue_written,command_queue_read,command_queue_end,command_queue_failure;
static volatile i32 command_queue_draining;
/* Only successful worker creation enables deferred callback publication.
 * Keep ownership through failed/timed-out joins; teardown retains storage. */
static u32 command_publication_worker_active;
static u32 command_queue_peak,command_queue_full,command_queue_blocked;
/* First refused append, published with the sticky failure for worker logging. */
static u32 command_queue_overflow[6];
/* Only the drain guard owns deadline state. No clock or peer wait in append. */
static u32 command_queue_timeout,command_queue_armed,command_queue_since,command_queue_ack,command_queue_timed_out;
/* Suspend/VM pause can stop both peers. A watchdog that did not run cannot
 * attribute that interval to a stalled reader. Give the resumed peer one full
 * no-progress budget; regularly polled stalls still expire normally. */
#define COMMAND_SCHEDULING_GAP_MS 1000u
static u32 command_queue_polled;
static u32 command_queue_rechecked_progress,command_queue_rechecked_idle,command_queue_deadline[8];
static void command_queue_configure(void){
    char value[16];u32 n=GetEnvironmentVariableA("MNM_RENDER_CONTINUOUS",value,sizeof(value));
    if(n!=1 || value[0]!='1')return;
    command_queue_timeout=5000;
    n=GetEnvironmentVariableA("MNM_RENDER_STALL_TIMEOUT_MS",value,sizeof(value));
    if(!n || n>=sizeof(value))return;
    u32 timeout=0;for(u32 i=0;i<n;++i){if(value[i]<'0' || value[i]>'9' || timeout>5000)return;timeout=timeout*10+(u32)(value[i]-'0');}
    if(timeout>=10 && timeout<=5000)command_queue_timeout=timeout;
}
static void command_queue_peak_update(u32 pending){
    u32 old=__atomic_load_n(&command_queue_peak,__ATOMIC_RELAXED);
    while(pending>old && !__atomic_compare_exchange_n(&command_queue_peak,&old,pending,0,__ATOMIC_RELAXED,__ATOMIC_RELAXED)){}
}
static void command_queue_refuse(u32 reason){
    u32 empty=0;__atomic_compare_exchange_n(&command_queue_failure,&empty,reason,0,__ATOMIC_RELEASE,__ATOMIC_RELAXED);
}
static int command_queue_append(const void* a,u32 an,const void* b,u32 bn,const void* c,u32 cn){
    if(__atomic_load_n(&command_queue_failure,__ATOMIC_ACQUIRE) || __atomic_load_n(&command_queue_end,__ATOMIC_ACQUIRE))return 0;
    if(!mnm_ring_identity(command_ring.map,command_ring.session) || mnm_ring_load(command_ring.map+6)!=1){
        command_queue_refuse(MNM_RENDER_COMMANDS_V2_REASON_INVALID);return 0;
    }
    if(mnm_ring_load(command_ring.map+8)){
        command_queue_refuse(MNM_RENDER_COMMANDS_V2_REASON_CANCELLED);return 0;
    }
    u32 read=__atomic_load_n(&command_queue_read,__ATOMIC_ACQUIRE),written=command_queue_written;
    u32 remaining=COMMAND_QUEUE_CAPACITY-(written-read);
    if(an>remaining || bn>remaining-an || cn>remaining-an-bn){
        command_queue_overflow[0]=an;command_queue_overflow[1]=bn;command_queue_overflow[2]=cn;
        command_queue_overflow[3]=written-read;command_queue_overflow[4]=written;command_queue_overflow[5]=read;
        command_queue_refuse(MNM_RENDER_COMMANDS_V2_REASON_OVERFLOW);return 0;
    }
    const void* parts[3]={a,b,c};u32 sizes[3]={an,bn,cn};
    for(u32 i=0;i<3;++i)if(sizes[i]){
        u32 offset=written%COMMAND_QUEUE_CAPACITY,first=COMMAND_QUEUE_CAPACITY-offset;if(first>sizes[i])first=sizes[i];
        copy(command_queue+offset,parts[i],first);copy(command_queue,(const u8*)parts[i]+first,sizes[i]-first);written+=sizes[i];
    }
    command_queue_peak_update(written-read);
    __atomic_store_n(&command_queue_written,written,__ATOMIC_RELEASE);
    /* A sleeping publication worker compares this cursor before waiting.
     * Notify after owned bytes are visible; callbacks never wait for the peer. */
    if(an || bn || cn){u32 error=GetLastError();WakeByAddressAll(&command_queue_written);SetLastError(error);}
    return 1;
}
static int command_queue_watch(void){
    /* Validate even when no bytes remain queued: an idle producer still owns
     * cancellation, monotonic ACKs and the outstanding ring bytes. */
    if(mnm_ring_identity(command_ring.map,command_ring.session) && mnm_ring_load(command_ring.map+6)==2 &&
       __atomic_load_n(&command_queue_end,__ATOMIC_ACQUIRE) && command_queue_read==__atomic_load_n(&command_queue_written,__ATOMIC_ACQUIRE))return 0;
    if(!mnm_ring_writer_valid(&command_ring)){
        u32 reason=mnm_ring_identity(command_ring.map,command_ring.session) && mnm_ring_load(command_ring.map+6)==3?
            mnm_ring_load(command_ring.map+7):MNM_RENDER_COMMANDS_V2_REASON_INVALID;
        command_queue_refuse(reason?reason:MNM_RENDER_COMMANDS_V2_REASON_INVALID);return 0;
    }
    if(!command_queue_timeout)return 1;
    u32 now=GetTickCount(),ack=command_ring.acknowledged;
    int pending=command_queue_read!=__atomic_load_n(&command_queue_written,__ATOMIC_ACQUIRE) || command_ring.published!=ack;
    if(!pending){command_queue_armed=0;return 1;}
    u32 gap=now-command_queue_polled;command_queue_polled=now;
    if(!command_queue_armed || ack!=command_queue_ack || gap>=COMMAND_SCHEDULING_GAP_MS){
        command_queue_armed=1;command_queue_since=now;command_queue_ack=ack;return 1;
    }
    if(now-command_queue_since>=command_queue_timeout){
        /* The worker may have been descheduled after writer_valid sampled the
         * peer. Revalidate at the deadline: an old ACK must not turn already
         * consumed bytes or actual peer progress into a stalled-reader fault.
         * Producer traffic alone never renews the peer deadline. */
        command_queue_deadline[0]=command_queue_since;command_queue_deadline[1]=now;
        command_queue_deadline[2]=ack;
        if(!mnm_ring_writer_valid(&command_ring)){
            u32 reason=mnm_ring_identity(command_ring.map,command_ring.session) && mnm_ring_load(command_ring.map+6)==3?
                mnm_ring_load(command_ring.map+7):MNM_RENDER_COMMANDS_V2_REASON_INVALID;
            command_queue_refuse(reason?reason:MNM_RENDER_COMMANDS_V2_REASON_INVALID);return 0;
        }
        ack=command_ring.acknowledged;
        command_queue_deadline[3]=ack;command_queue_deadline[4]=command_ring.published;
        command_queue_deadline[5]=__atomic_load_n(&command_queue_read,__ATOMIC_ACQUIRE);
        command_queue_deadline[6]=__atomic_load_n(&command_queue_written,__ATOMIC_ACQUIRE);
        if(command_queue_deadline[5]==command_queue_deadline[6] && command_ring.published==ack){
            ++command_queue_rechecked_idle;command_queue_armed=0;return 1;
        }
        if(ack!=command_queue_ack){
            ++command_queue_rechecked_progress;command_queue_since=GetTickCount();command_queue_ack=ack;return 1;
        }
        __atomic_store_n(&command_queue_timed_out,1,__ATOMIC_RELEASE);
        command_queue_refuse(MNM_RENDER_COMMANDS_V2_REASON_INTERRUPTED);
        mnm_ring_fail(&command_ring,MNM_RENDER_COMMANDS_V2_REASON_INTERRUPTED);return 0;
    }
    return 1;
}
static void command_queue_drain(void){
    u32 failure=__atomic_load_n(&command_queue_failure,__ATOMIC_ACQUIRE);
    if(failure){mnm_ring_fail(&command_ring,failure);return;}
    if(!command_queue_watch()){failure=__atomic_load_n(&command_queue_failure,__ATOMIC_ACQUIRE);if(failure)mnm_ring_fail(&command_ring,failure);return;}
    __atomic_store_n(&command_queue_blocked,0,__ATOMIC_RELEASE);
    u32 budget=1024u*1024u;
    while(budget){
        u32 read=command_queue_read,written=__atomic_load_n(&command_queue_written,__ATOMIC_ACQUIRE);
        if(read==written)break;
        u32 offset=read%COMMAND_QUEUE_CAPACITY,count=written-read;
        if(count>65536)count=65536;
        if(count>COMMAND_QUEUE_CAPACITY-offset)count=COMMAND_QUEUE_CAPACITY-offset;
        if(count>budget)count=budget;
        int result=mnm_ring_write(&command_ring,command_queue+offset,count);
        if(result<=0){
            if(result<0)command_queue_refuse(MNM_RENDER_COMMANDS_V2_REASON_INVALID);
            else {__atomic_store_n(&command_queue_blocked,1,__ATOMIC_RELEASE);
                if(command_queue_full!=0xffffffffu)__atomic_add_fetch(&command_queue_full,1,__ATOMIC_RELAXED);}
            return;
        }
        __atomic_store_n(&command_queue_read,read+count,__ATOMIC_RELEASE);budget-=count;
    }
    if(__atomic_load_n(&command_queue_end,__ATOMIC_ACQUIRE) && command_queue_read==__atomic_load_n(&command_queue_written,__ATOMIC_ACQUIRE))mnm_ring_end(&command_ring);
}
#ifdef MNM_RENDER_SELFTEST
/* A callback-only simulated publication stall. The real worker remains free
 * to drain; arm/disarm surrounds just the fixture's hooked Unlock. */
static u32 command_publication_probe_thread,command_publication_probe_calls;
static void command_publication_trace_for_test(u32);
#endif
static void command_channel_pump(void){
#ifdef MNM_RENDER_SELFTEST
    command_publication_trace_for_test(GetCurrentThreadId());
    if(__atomic_load_n(&command_publication_probe_thread,__ATOMIC_ACQUIRE)==GetCurrentThreadId()){
        __atomic_add_fetch(&command_publication_probe_calls,1,__ATOMIC_RELAXED);Sleep(100);
    }
#endif
    if(!__sync_bool_compare_and_swap(&command_queue_draining,0,1))return;
    u32 error=GetLastError();if(command_queue)command_queue_drain();SetLastError(error);__sync_lock_release(&command_queue_draining);
}
static inline void command_channel_after_tracker(void){
    /* Mapped transport may fault or stall despite a bounded byte budget. An
     * active worker must own this work rather than the drawing copy lease.
     * Finite/no-worker fixtures retain their synchronous publication policy. */
    if(!__atomic_load_n(&command_publication_worker_active,__ATOMIC_ACQUIRE))command_channel_pump();
}
