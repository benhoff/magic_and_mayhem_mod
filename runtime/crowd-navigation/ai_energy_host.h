/* No-CD primary count-mode planner layer transport. */
#include "../../protocols/include/mnm/ai_energy_v1.h"

API HANDLE WIN CreateFileMappingA(HANDLE,void*,u32,u32,u32,const char*);
API void* WIN MapViewOfFile(HANDLE,u32,u32,u32,u32);
API int WIN UnmapViewOfFile(const void*);

static MnmAiEnergyV1* nav_energy_host;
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
    MnmAiEnergyV1* wire=MapViewOfFile(mapping,2,0,0,sizeof(*wire));
    CloseHandle(mapping);
    if(!wire)return;
    if(wire->magic!=MNM_AI_ENERGY_MAGIC||wire->version!=MNM_AI_ENERGY_VERSION||
       wire->bytes!=sizeof(*wire)||(wire->mode!=MNM_AI_ENERGY_APPLY&&wire->mode!=MNM_AI_ENERGY_SHADOW)||
       __atomic_load_n(&wire->ready,__ATOMIC_ACQUIRE)!=1||wire->request||wire->reply){
        UnmapViewOfFile(wire);
        return;
    }
    nav_energy_host=wire;
}

static void nav_energy_host_close(void) {
    if(nav_energy_host)UnmapViewOfFile(nav_energy_host);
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

/* Returns 1 for a committed layer, -1 for a whole-layer original shadow and
 * 0 when the existing row path should retain control. */
static int nav_energy_host_layer(u32* saved,u32 count,u16 status) {
    MnmAiEnergyV1* wire=nav_energy_host;
    if(!wire||nav_energy_host_failed||!nav_energy_host_thread||
       nav_energy_host_skip_slice||saved[1]!=saved[7]||GetCurrentThreadId()!=nav_energy_host_thread)return 0;
    if(nav_energy_host_waiting){
        /* Wait for the old buffer owner without consuming a second deadline.
         * Its score was abandoned when the original loop took over. */
        if(__atomic_load_n(&wire->reply,__ATOMIC_ACQUIRE)!=nav_energy_host_sequence)return 0;
        nav_energy_host_waiting=0;
    }
    u32 final_weights=0, begin[2], now[2];
    if(!nav_energy_host_prepare(wire,saved,count,&final_weights)){
        ++wire->refused;
        return 0;
    }
    if(nav_energy_host_sequence==0xffffffffu||!QueryPerformanceCounter(begin)){
        nav_energy_host_failed=1;
        return 0;
    }
    const u32 request=++nav_energy_host_sequence;
    __atomic_store_n(&wire->request,request,__ATOMIC_RELEASE);
    while(__atomic_load_n(&wire->reply,__ATOMIC_ACQUIRE)!=request){
        if(!QueryPerformanceCounter(now)){
            nav_energy_host_failed=1;
            return 0;
        }
        if(now[0]-begin[0]>=nav_energy_host_deadline){
            ++wire->timed_out;
            nav_energy_host_waiting=1;
            nav_energy_host_skip_slice=1;
            return 0;
        }
        __asm__ volatile("pause");
    }
    const u32 score=wire->score;
    if(wire->accepted!=1||wire->inexact>1||!mnm_energy_operand(score)){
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
