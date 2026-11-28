#include "../runtime/shadow/win32_min.h"
static u32 sleeps,clock_calls,sleep_amount,deadline_wake;
static void test_sleep(u32 ms){if(ms!=sleep_amount||GetLastError()!=(ms?0x88:0x77))ExitProcess(11);++sleeps;SetLastError(0x99);}
static u32 WIN test_tick(void){if(GetLastError()!=0x77)ExitProcess(12);++clock_calls;SetLastError(0x88);return 0xabcdef01;}
static u32 observations;
static void WIN test_observe(u32 caller,u32 tick){if((caller!=0x4e3f59&&caller!=0x4e3f97)||tick!=0xabcdef01||GetLastError()!=0x88)ExitProcess(13);++observations;SetLastError(0x55);}
static int same(const void* a,const void* b,u32 n){const u8* x=a;const u8* y=b;while(n--)if(*x++!=*y++)return 0;return 1;}
#define MNM_PACER_POLICY_TEST
#define PACER_FIRST_YIELD(caller) ((void)(caller))
#define Sleep test_sleep
#include "../runtime/render/pacer_yield.h"
#include "../runtime/render/pacer_deadline.h"
static u32 WIN test_deadline_clock(void){
    if(GetLastError()!=0x77)ExitProcess(19);
    SetLastError(0x88);
    return ++clock_calls==1?130:deadline_wake;
}
void start(void){
    u8 load[6]={0x8b,0x35,0x64,0x51,0x5c,0};
    u8 loop[12]={0xff,0xd6,0x2b,0x05,0x00,0x81,0x6e,0x00,0x3b,0xc7,0x72,0xf4};
    if(!pacer_entry_matches(load,loop,0x1234,0x1234,0x400000))ExitProcess(1);
    for(u32 i=0;i<6;++i){load[i]^=1;if(pacer_entry_matches(load,loop,0x1234,0x1234,0x400000))ExitProcess(2);load[i]^=1;}
    for(u32 i=0;i<12;++i){loop[i]^=1;if(pacer_entry_matches(load,loop,0x1234,0x1234,0x400000))ExitProcess(3);loop[i]^=1;}
    if(pacer_entry_matches(load,loop,0x1235,0x1234,0x400000)||pacer_entry_matches(load,loop,0,0,0x400000)||pacer_entry_matches(load,loop,0x1234,0x1234,0x410000))ExitProcess(4);
    if(!precise_clock_epoch_matches(0,0))ExitProcess(7);
    pacer_original_tick=test_tick;
    for(u32 mode=0;mode<4;++mode){pacer_enabled=mode!=0;SetLastError(0x77);
        u32 result=pacer_read(mode==2?0x4e3f7f:0x4e3f8b,mode!=1);
        if(result!=0xabcdef01||GetLastError()!=0x88)ExitProcess(5);
    }
    if(sleeps!=1||clock_calls!=4||!pacer_yield_seen)ExitProcess(6);
    u8 first[8]={0xff,0xd6,0x2b,0x05,0x00,0x81,0x6e,0x00},last[7]={0xff,0xd6,0xa3,0x00,0x81,0x6e,0x00};
    if(!pacer_observation_matches(first,last))ExitProcess(14);
    for(u32 i=0;i<8;++i){first[i]^=1;if(pacer_observation_matches(first,last))ExitProcess(15);first[i]^=1;}
    for(u32 i=0;i<7;++i){last[i]^=1;if(pacer_observation_matches(first,last))ExitProcess(16);last[i]^=1;}
    pacer_enabled=0;pacer_observe=test_observe;
    const u32 callers[4]={0x4e3f59,0x4e3f97,0x4e3f8b,0x4e3f59};
    for(u32 i=0;i<4;++i){SetLastError(0x77);if(pacer_read(callers[i],i!=3)!=0xabcdef01||GetLastError()!=0x88)ExitProcess(17);}
    if(observations!=2||clock_calls!=8||sleeps!=1)ExitProcess(18);
    if(pacer_deadline_sleep_ms(130,100,50,0)!=15 || pacer_deadline_sleep_ms(145,100,50,0) ||
       pacer_deadline_sleep_ms(150,100,50,0) || pacer_deadline_sleep_ms(151,100,50,0) ||
       pacer_deadline_sleep_ms(130,100,40,0) || pacer_deadline_sleep_ms(99,100,50,0) ||
       pacer_deadline_sleep_ms(4,0xfffffffau,50,0)!=35)ExitProcess(20);
    static u32 control[MNM_PACER_DEADLINE_BYTES / 4];
    PacerDeadline state={0};
    pacer_original_tick=test_deadline_clock;
    sleep_amount=15;
    const u32 wakes[]={150,151,145,156,148,153};
    for(u32 i=0;i<6;++i){
        clock_calls=0;
        deadline_wake=wakes[i];
        SetLastError(0x77);
        const u32 result=pacer_deadline_read(&state,100,50,control);
        const u32 *observation=control+MNM_PACER_DEADLINE_HEADER_WORDS+i*MNM_PACER_DEADLINE_SAMPLE_WORDS;
        if(result!=deadline_wake || GetLastError()!=0x88 || clock_calls!=2 || !state.attempted ||
           control[MNM_PACER_DEADLINE_SLEEPS]!=i+1 || state.polling!=(i==5) ||
           observation[0]!=145 || observation[1]!=deadline_wake || observation[2]!=150)ExitProcess(21);
    }
    clock_calls=0;
    state.attempted=0;
    SetLastError(0x77);
    if(pacer_deadline_read(&state,100,40,control)!=130 || GetLastError()!=0x88 || clock_calls!=1 ||
       sleeps!=7 || control[MNM_PACER_DEADLINE_SLEEPS]!=6 || !state.attempted)ExitProcess(22);
    /* A late wake 32 sleeps ago is outside the fallback window. */
    state=(PacerDeadline){.late_wakes=0x80000001};
    clock_calls=0;
    SetLastError(0x77);
    if(pacer_deadline_read(&state,100,50,0)!=153 || state.polling || state.late_wakes!=3)ExitProcess(23);
    state.attempted=1;
    pacer_deadline_begin(&state,1);
    if(!pacer_deadline_allowed(&state))ExitProcess(24);
    pacer_deadline_begin(&state,0);
    pacer_deadline_begin(&state,1);
    if(pacer_deadline_allowed(&state))ExitProcess(25);
    for(u32 i=0;i<PACER_DEADLINE_POLL_UPDATES;++i){
        pacer_deadline_begin(&state,0);
        if(pacer_deadline_allowed(&state))ExitProcess(26);
    }
    for(u32 i=0;i<8;++i)pacer_deadline_begin(&state,0);
    if(!pacer_deadline_allowed(&state))ExitProcess(27);
    state.polling=1;
    pacer_deadline_begin(&state,0);
    if(pacer_deadline_allowed(&state))ExitProcess(28);
    if (pacer_deadline_sleep_ms(135,100,50,1)!=4 || pacer_deadline_sleep_ms(136,100,50,1) ||
        pacer_deadline_sleep_ms(151,100,50,1) || pacer_deadline_sleep_ms(130,100,49,1) ||
        pacer_deadline_sleep_ms(4,0xfffffffau,50,1)!=4)ExitProcess(29);
    clock_calls=0;
    sleep_amount=4;
    deadline_wake=134;
    state=(PacerDeadline){.short_sleep=1};
    SetLastError(0x77);
    if (pacer_deadline_read(&state,100,50,control)!=134 || GetLastError()!=0x88 ||
        clock_calls!=2 || !state.attempted || sleeps!=9 ||
        control[MNM_PACER_DEADLINE_SLEEPS]!=7)ExitProcess(30);
    const u32 *short_observation=control+MNM_PACER_DEADLINE_HEADER_WORDS+6*MNM_PACER_DEADLINE_SAMPLE_WORDS;
    if (short_observation[0]!=134 || short_observation[1]!=134 || short_observation[2]!=150)ExitProcess(31);
    ExitProcess(0);
}
