/* No-CD primary count-mode planner layer transport. */
#include "../../protocols/include/mnm/ai_energy_trace_v1.h"
#include "../../protocols/include/mnm/ai_evaluator_v1.h"
#include "../../protocols/include/mnm/ai_request_wake_v1.h"

API HANDLE WIN CreateFileMappingA(HANDLE,void*,u32,u32,u32,const char*);
API void* WIN MapViewOfFile(HANDLE,u32,u32,u32,u32);
API int WIN UnmapViewOfFile(const void*);
API u32 WIN SetFilePointer(HANDLE,i32,i32*,u32);

static MnmAiEnergyV1* nav_energy_host;
static HANDLE nav_energy_request_wake;
static int nav_energy_request_wake_open(char* path,u32 length,u32 capacity) {
    static const char suffix[]=MNM_AI_WAKE_SUFFIX;
    if(length+sizeof(suffix)>capacity)return 0;
    for(u32 i=0;i<sizeof(suffix);++i)path[length+i]=suffix[i];
    HANDLE handle=CreateFileA(path,0x40000000,3,0,3,0x80,0);
    if(handle==(HANDLE)-1)return 0;
    nav_energy_request_wake=handle;
    return 1;
}

static int nav_energy_request_notify(u32 request) {
    const u32 error=GetLastError();
    u32 written=0;
    const int notified=SetFilePointer(nav_energy_request_wake,MNM_AI_WAKE_HINT_OFFSET,0,0)==MNM_AI_WAKE_HINT_OFFSET &&
        WriteFile(nav_energy_request_wake,&request,sizeof(request),&written,0) && written==sizeof(request);
    SetLastError(error);
    return notified;
}
static MnmAiEnergyTraceV1* nav_energy_host_trace;
static MnmAiEvaluatorV1* nav_energy_host_evaluator;
static u32 nav_energy_host_thread, nav_energy_host_failed, nav_energy_host_sequence;
static u32 nav_energy_host_waiting, nav_energy_host_skip_slice;
static u32 nav_energy_host_deadline, nav_energy_host_expected;
static u16 nav_energy_host_exceptions, nav_energy_host_precision_flag;
static u32 nav_energy_host_precision_known;
static u32 nav_energy_host_pending __asm__("mnm_energy_host_pending") __attribute__((used));

static void __attribute__((noinline)) nav_energy_host_open(void) {
    char path[2048];
    const u32 length=GetEnvironmentVariableA("MNM_PRIMARY_AI_CHANNEL",path,sizeof(path));
    if(!length||length>=sizeof(path))return;
    u32 frequency[2];
    if(!QueryPerformanceFrequency(frequency)||frequency[1]||frequency[0]<2000)return;
    nav_energy_host_deadline=frequency[0]/(1000000u/MNM_AI_ENERGY_WAIT_US);
    HANDLE file=CreateFileA(path,0xc0000000u,3,0,3,0x80,0);
    if(file==(HANDLE)-1)return;
    HANDLE mapping=CreateFileMappingA(file,0,4,0,0,0);
    CloseHandle(file);
    if(!mapping)return;
    char trace_flag[2];
    const int tracing=GetEnvironmentVariableA("MNM_PRIMARY_AI_TRACE_ACTIVE",trace_flag,sizeof(trace_flag))==1&&
                      trace_flag[0]=='1';
    char eval_flag[2];
    const int evaluating=GetEnvironmentVariableA("MNM_PRIMARY_AI_EVALUATOR_ACTIVE",eval_flag,sizeof(eval_flag))==1&&
                         eval_flag[0]=='1';
    if(tracing&&evaluating){CloseHandle(mapping);return;}
    const u32 extent=sizeof(MnmAiEnergyV1)+(tracing?MNM_AI_TRACE_BYTES:evaluating?MNM_AI_EVAL_BYTES:0);
    MnmAiEnergyV1* wire=MapViewOfFile(mapping,2,0,0,extent);
    CloseHandle(mapping);
    if(!wire)return;
    if(wire->magic!=MNM_AI_ENERGY_MAGIC||wire->version!=MNM_AI_ENERGY_VERSION||
       wire->bytes!=sizeof(*wire)||(wire->mode!=MNM_AI_ENERGY_APPLY&&wire->mode!=MNM_AI_ENERGY_SHADOW)||
       __atomic_load_n(&wire->ready,__ATOMIC_ACQUIRE)!=1||wire->request||wire->reply){
        UnmapViewOfFile(wire);
        return;
    }
    if(tracing){
        MnmAiEnergyTraceV1* trace=(void*)(wire+1);
        if(trace->magic!=MNM_AI_TRACE_MAGIC||trace->version!=MNM_AI_TRACE_VERSION||
           trace->bytes!=MNM_AI_TRACE_BYTES||trace->capacity!=MNM_AI_TRACE_ROWS||
           trace->model_capacity!=MNM_AI_TRACE_MODELS||trace->guest_count){
            UnmapViewOfFile(wire);
            return;
        }
        trace->guest_frequency=frequency[0];
        nav_energy_host_trace=trace;
    }
    if(evaluating){
        MnmAiEvaluatorV1* evaluator=(void*)(wire+1);
        if(evaluator->magic!=MNM_AI_EVAL_MAGIC||evaluator->version!=MNM_AI_EVAL_VERSION||
           evaluator->bytes!=MNM_AI_EVAL_BYTES||
           (evaluator->mode!=MNM_AI_EVAL_SHADOW&&evaluator->mode!=MNM_AI_EVAL_APPLY)){
            UnmapViewOfFile(wire);
            return;
        }
        nav_energy_host_evaluator=evaluator;
    }
    char wake_flag[2];
    if(GetEnvironmentVariableA("MNM_PRIMARY_AI_WAKE_ACTIVE",wake_flag,sizeof(wake_flag))==1&&wake_flag[0]=='1'&&
       (!evaluating||!nav_energy_request_wake_open(path,length,sizeof(path)))){
        UnmapViewOfFile(wire);
        nav_energy_host_evaluator=0;
        return;
    }
    nav_energy_host=wire;
}

static void nav_energy_host_close(void) {
    if(nav_energy_host)UnmapViewOfFile(nav_energy_host);
    if(nav_energy_request_wake)CloseHandle(nav_energy_request_wake);
    nav_energy_request_wake=0;
    nav_energy_host_trace=0;
    nav_energy_host_evaluator=0;
}

static u16 nav_energy_host_precision(void) {
    /* Calibrate the guest's precision flag with the same masked 53-bit mode.
     * A full x87 save protects registers, tag word, control and prior status. */
    struct {u32 words[27];} saved;
    const u16 control=0x023f;
    const u32 three=0x40400000u;
    u16 status;
    __asm__ volatile("fnsave %1; fldcw %2; fld1; fdivs %3; fstp %%st(0); fnstsw %0; frstor %1"
                     :"=m"(status),"=m"(saved):"m"(control),"m"(three):"memory");
    return status&0x20;
}

static int nav_energy_host_prepare(MnmAiEnergyV1* wire, const u32* saved, u32 count,
                                   u32* final_weights) {
    const u32 first=saved[7], rows=saved[0];
    const u32 bytes=count*4;
    if(first!=saved[1]||get((void*)saved[4])||!readable((void*)first,bytes)||
       !readable((void*)rows,count*16))return 0;
    copy(wire->values,(void*)first,bytes);
    for(u32 i=0;i<count;++i){
        const u32 address=get((void*)(rows+i*16));
        const u32 end=get((void*)(rows+i*16+4));
        if(end-address!=bytes||!readable((void*)address,bytes)||
           (i==0&&address!=saved[6]))return 0;
        copy(wire->matrix+i*count,(void*)address,bytes);
        *final_weights=end;
    }
    wire->dimension=count;
    return 1;
}

static int nav_energy_host_exchange(MnmAiEnergyV1* wire, MnmAiEnergyTraceV1* trace,
                                    MnmAiEnergyTraceRowV1* sample, u32 prepare_start) {
    u32 begin[2],now[2];
    if(nav_energy_host_sequence==0xffffffffu||!QueryPerformanceCounter(begin)){
        nav_energy_host_failed=1;
        return 0;
    }
    const u32 request=++nav_energy_host_sequence;
    if(sample){
        sample->tick=get((void*)0x6c4830);
        sample->prepare_ticks=begin[0]-prepare_start;
        sample->pickup_ticks=MNM_AI_TRACE_UNSEEN;
        trace->guest_count=request;
    }
    __atomic_store_n(&wire->request,request,__ATOMIC_RELEASE);
    if(nav_energy_request_wake&&!nav_energy_request_notify(request)){
        nav_energy_host_failed=1;
        return 0;
    }
    while(__atomic_load_n(&wire->reply,__ATOMIC_ACQUIRE)!=request){
        if(!QueryPerformanceCounter(now)){
            if(sample)sample->outcome=MNM_AI_TRACE_CLOCK_ERROR;
            nav_energy_host_failed=1;
            return 0;
        }
        const u32 elapsed=now[0]-begin[0];
        if(sample&&sample->pickup_ticks==MNM_AI_TRACE_UNSEEN&&
           __atomic_load_n(&trace->picked_ordinal,__ATOMIC_ACQUIRE)==request)
            sample->pickup_ticks=elapsed;
        if(elapsed>=nav_energy_host_deadline){
            if(sample){
                sample->wait_ticks=elapsed;
                sample->outcome=MNM_AI_TRACE_TIMEOUT;
            }
            ++wire->timed_out;
            nav_energy_host_waiting=1;
            nav_energy_host_skip_slice=1;
            return 0;
        }
        __asm__ volatile("pause");
    }
    if(sample)
        sample->wait_ticks=QueryPerformanceCounter(now)?now[0]-begin[0]:MNM_AI_TRACE_UNSEEN;
    return 1;
}

static int nav_energy_host_ready(void) {
    MnmAiEnergyV1* wire=nav_energy_host;
    if(!wire||nav_energy_host_failed||!nav_energy_host_thread||
       nav_energy_host_skip_slice||GetCurrentThreadId()!=nav_energy_host_thread)return 0;
    if(nav_energy_host_waiting){
        if(__atomic_load_n(&wire->reply,__ATOMIC_ACQUIRE)!=nav_energy_host_sequence)return 0;
        nav_energy_host_waiting=0;
    }
    return 1;
}

/* Returns 1 for a committed layer, -1 for a whole-layer original shadow and
 * 0 when the existing row path should retain control. */
static int nav_energy_host_layer(u32* saved,u32 count,u16 status) {
    MnmAiEnergyV1* wire=nav_energy_host;
    if(nav_energy_host_evaluator||saved[1]!=saved[7]||!nav_energy_host_ready())return 0;
    u32 final_weights=0;
    MnmAiEnergyTraceV1* trace=nav_energy_host_trace;
    MnmAiEnergyTraceRowV1* sample=trace&&nav_energy_host_sequence<MNM_AI_TRACE_ROWS
        ?trace->rows+nav_energy_host_sequence:0;
    u32 prepare_start[2];
    if(sample&&!QueryPerformanceCounter(prepare_start))sample=0;
    if(!nav_energy_host_prepare(wire,saved,count,&final_weights)){
        if(trace)++trace->prepare_refused;
        ++wire->refused;
        return 0;
    }
    if(!nav_energy_host_exchange(wire,trace,sample,sample?prepare_start[0]:0))return 0;
    const u32 score=wire->score;
    if(wire->accepted!=1||wire->inexact>1||!mnm_energy_operand(score)){
        if(sample)sample->outcome=MNM_AI_TRACE_REFUSED;
        ++wire->refused;
        return 0;
    }
    if(wire->inexact&&!nav_energy_host_precision_known){
        nav_energy_host_precision_flag=nav_energy_host_precision();
        nav_energy_host_precision_known=1;
    }
    const u16 precision=wire->inexact?nav_energy_host_precision_flag:0;
    if(wire->mode==MNM_AI_ENERGY_SHADOW||wire->matched<MNM_AI_ENERGY_MATCHES){
        nav_energy_host_expected=score;
        nav_energy_host_exceptions=(status&0x3f)|precision;
        nav_energy_host_pending=1;
        if(sample)sample->outcome=MNM_AI_TRACE_SHADOW;
        return -1;
    }
    if(precision&&!(status&0x20)){
        const u32 three=0x40400000u;
        __asm__ volatile("fld1; fdivs %0; fstp %%st(0)"::"m"(three):"st");
    }
    put((void*)saved[4],score);
    saved[6]=final_weights;
    saved[7]=saved[5]+4;
    saved[0]+=(count-1)*16;
    saved[1]=saved[5];
    ++wire->applied;
    if(sample)sample->outcome=MNM_AI_TRACE_APPLIED;
    return 1;
}

static void nav_energy_host_compare(u32 score) __asm__("mnm_energy_host_compare") __attribute__((used));
static void nav_energy_host_compare(u32 score) {
    u16 status;
    __asm__ volatile("fnstsw %0":"=m"(status));
    if(score!=nav_energy_host_expected||(status&0x3f)!=nav_energy_host_exceptions){
        ++nav_energy_host->disagreed;
        nav_energy_host_failed=1;
    }else{
        ++nav_energy_host->matched;
    }
    nav_energy_host_pending=0;
}
