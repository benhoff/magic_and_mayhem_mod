/* Native session policy: cooperate only inside the guarded original wait.
 * Forward the original clock; never synthesize timestamps or change its target. */
typedef u32 (WIN *PacerTickFn)(void);
static PacerTickFn pacer_original_tick;
#include "precise_clock.h"
static u32 pacer_enabled,pacer_yield_seen;
typedef void (WIN *PacerObserveFn)(u32 caller,u32 tick);
static PacerObserveFn pacer_observe;
static inline int pacer_observation_matches(const u8* first,const u8* last){
    const u8 a[8]={0xff,0xd6,0x2b,0x05,0x00,0x81,0x6e,0x00};
    const u8 b[7]={0xff,0xd6,0xa3,0x00,0x81,0x6e,0x00};
    return same(first,a,8)&&same(last,b,7);
}
static int pacer_entry_matches(const u8* load,const u8* loop,u32 current,u32 expected,u32 base){
    const u8 load_bytes[6]={0x8b,0x35,0x64,0x51,0x5c,0};
    const u8 loop_bytes[12]={0xff,0xd6,0x2b,0x05,0x00,0x81,0x6e,0x00,0x3b,0xc7,0x72,0xf4};
    return base==0x400000&&expected&&current==expected&&same(load,load_bytes,6)&&same(loop,loop_bytes,12);
}
static u32 pacer_read(u32 caller,int active){
    u32 error=GetLastError();
    if(pacer_enabled&&active&&caller==0x4e3f8b){
        if(!pacer_yield_seen){pacer_yield_seen=1;PACER_FIRST_YIELD(caller);}
        Sleep(0);
    }
    SetLastError(error);u32 tick=precise_clock_read(pacer_original_tick,pacer_precise_tick);
    if(pacer_observe&&active&&(caller==0x4e3f59||caller==0x4e3f97)){
        error=GetLastError();pacer_observe(caller,tick);SetLastError(error);
    }
    return tick;
}
#ifndef MNM_PACER_POLICY_TEST
#include "pacer_deadline.h"
static u32 *pacer_deadline_control;
static PacerDeadline pacer_deadline_state = {.poll_updates = PACER_DEADLINE_POLL_UPDATES};
static int pacer_active(void) {
    /* Lifetime flags are process-owned atomics; do not dereference mappings
     * concurrently unmapped during native cancellation/recovery. */
    return !__atomic_load_n(&command_application_closed,__ATOMIC_ACQUIRE)&&
        !__atomic_load_n(&command_channel_refused,__ATOMIC_ACQUIRE)&&
        !__atomic_load_n(&command_queue_failure,__ATOMIC_ACQUIRE)&&
        !__atomic_load_n(&command_queue_end,__ATOMIC_ACQUIRE)&&
        !__atomic_load_n(&command_worker_stop,__ATOMIC_ACQUIRE);
}
static u32 WIN pacer_tick(void) {
    return pacer_read((u32)__builtin_return_address(0),pacer_active());
}
static u32 WIN __attribute__((used,noinline)) pacer_deadline_dispatch(u32 caller, u32 period) {
    const int active = pacer_active();
    if (!active || period != PACER_DEADLINE_PERIOD_MS)
        return pacer_read(caller,active);
    u32 *control = pacer_deadline_control;
    if (caller == 0x4e3f59) {
        const u32 tick = pacer_read(caller,active);
        const int late = tick - *(const volatile u32 *)0x6e8100 > period;
        pacer_deadline_begin(&pacer_deadline_state, late);
        if (control && late)
            __atomic_add_fetch(control + MNM_PACER_DEADLINE_LATE_ENTRY, 1, __ATOMIC_RELAXED);
        return tick;
    }
    if (caller == 0x4e3f97 && control)
        __atomic_add_fetch(control + MNM_PACER_DEADLINE_COMMITS, 1, __ATOMIC_RELAXED);
    if (caller == 0x4e3f8b && pacer_deadline_allowed(&pacer_deadline_state) &&
        (!control || __atomic_load_n(control + MNM_PACER_DEADLINE_MODE, __ATOMIC_ACQUIRE) == 1))
        return pacer_deadline_read(&pacer_deadline_state, *(const volatile u32 *)0x6e8100, period, control);
    return pacer_read(caller,active);
}
static u32 WIN __attribute__((naked)) pacer_deadline_tick(void) {
    /* Capture the original return PC and period before the C ABI can use EDI. */
    __asm__("movl (%esp), %eax\n\t"
            "pushl %edi\n\t"
            "pushl %eax\n\t"
            "calll _pacer_deadline_dispatch@8\n\t"
            "retl");
}
static void pacer_deadline_close(void) {
    if (pacer_deadline_control) {
        UnmapViewOfFile(pacer_deadline_control);
        pacer_deadline_control = 0;
    }
}
static int pacer_deadline_open(const char *path) {
    HANDLE file = CreateFileA(path,0xc0000000,3,0,3,0x80,0);
    if (file == (HANDLE)-1)
        return 0;
    u32 high = 0;
    HANDLE mapping = 0;
    if (GetFileSize(file,&high) == MNM_PACER_DEADLINE_BYTES && !high)
        mapping = CreateFileMappingA(file,0,4,0,0,0);
    CloseHandle(file);
    if (!mapping)
        return 0;
    pacer_deadline_control = MapViewOfFile(mapping,2,0,0,MNM_PACER_DEADLINE_BYTES);
    CloseHandle(mapping);
    if (!pacer_deadline_control)
        return 0;
    const u32 *header = pacer_deadline_control;
    if (!same(header,MNM_PACER_DEADLINE_MAGIC,8) || header[2] != MNM_PACER_DEADLINE_VERSION ||
        header[3] != MNM_PACER_DEADLINE_BYTES || header[4] > 1 || header[5] || header[6] || header[7]) {
        pacer_deadline_close();
        return 0;
    }
    return 1;
}
static int pacer_install(u32 base){
    char option[8];u32 n=GetEnvironmentVariableA("MNM_RENDER_PACER_YIELD",option,sizeof(option));
    if(n&&(n!=1||option[0]!='1'))return 0;
    u32 clock_n=GetEnvironmentVariableA("MNM_RENDER_PRECISE_CLOCK",option,sizeof(option));
    if(clock_n&&(clock_n!=1||option[0]!='1'))return 0;
    u32 observe_n=GetEnvironmentVariableA("MNM_RENDER_PACER_OBSERVE",option,sizeof(option));
    if(observe_n&&(observe_n!=1||option[0]!='1'))return 0;
    char deadline_path[260];
    u32 deadline_n=GetEnvironmentVariableA("MNM_RENDER_PACER_DEADLINE",deadline_path,sizeof(deadline_path));
    const int deadline_auto=deadline_n==4 && same(deadline_path,"auto",4);
    char short_option[2];
    u32 short_n = GetEnvironmentVariableA("MNM_RENDER_PACER_SHORT_SLEEP", short_option, sizeof(short_option));
    if (short_n && (short_n != 1 || short_option[0] != '1' || !deadline_n || deadline_auto))
        return 0;
    if(deadline_n>=sizeof(deadline_path) || (deadline_n&&(n||!clock_n)))return 0;
    if(!n&&!clock_n&&!observe_n&&!deadline_n)return 1;
    if((n&&n!=1)||!command_channel||!command_queue||command_channel_refused)return 0;
    u32* slot=(u32*)0x5c5164;void* kernel=GetModuleHandleA("kernel32.dll");
    PacerTickFn original=(PacerTickFn)GetProcAddress(kernel,"GetTickCount");
    if(!readable((void*)0x4e3e5b,6)||!readable((void*)0x4e3f89,12)||!readable(slot,4)||
        !pacer_entry_matches((void*)0x4e3e5b,(void*)0x4e3f89,*slot,(u32)original,base))return 0;
    u32 protection,ignored;
    PacerTickFn fine=0;
    PacerObserveFn observe=0;
    if(observe_n){
        if(!readable((void*)0x4e3f57,8)||!readable((void*)0x4e3f95,7)||
           !pacer_observation_matches((void*)0x4e3f57,(void*)0x4e3f95))return 0;
        void* scene=GetModuleHandleA("MnmScene.dll");
        observe=scene?(PacerObserveFn)GetProcAddress(scene,"ScenePacerObservationV1"):0;
        if(!observe)return 0;
    }
    if(clock_n){
        void* winmm=GetModuleHandleA("winmm.dll");
        fine=winmm?(PacerTickFn)GetProcAddress(winmm,"timeGetTime"):0;
        if(!fine||!precise_clock_epoch_matches(original(),fine()))return 0;
    }
    if (deadline_n) {
        const int guarded = readable((const void*)0x6e8100,4) && readable((const void*)0x4e3f57,8) &&
            readable((const void*)0x4e3f95,7) && pacer_observation_matches((void*)0x4e3f57,(void*)0x4e3f95);
        if (!guarded && deadline_auto)
            deadline_n = 0;
        else if (!guarded || (!deadline_auto && !pacer_deadline_open(deadline_path)))
            return 0;
    }
    if(!VirtualProtect(slot,4,4,&protection)){
        pacer_deadline_close();return 0;
    }
    pacer_original_tick=original;pacer_precise_tick=fine;pacer_enabled=n!=0;pacer_observe=observe;
    pacer_deadline_state.short_sleep = short_n != 0;
    __atomic_store_n(slot,(u32)(deadline_n?pacer_deadline_tick:pacer_tick),__ATOMIC_RELEASE);
    VirtualProtect(slot,4,protection,&ignored);
    if(fine)PACER_PRECISE_CLOCK();
    return 1;
}
#endif
