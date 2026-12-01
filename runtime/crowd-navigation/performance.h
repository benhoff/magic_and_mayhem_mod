/* Optional bounded profiling, composed with the existing navigation tick hook.
 * No tick IO, allocations, pacing changes or simulation writes. */
API int WIN QueryPerformanceCounter(void*);
API int WIN QueryPerformanceFrequency(void*);
API HANDLE WIN GetCurrentThread(void);
API int WIN GetThreadTimes(HANDLE,void*,void*,void*,void*);
#define NAV_PERF_LIMIT 32768u
#define NAV_PERF_EVALUATOR_LIMIT 65536u
static HANDLE nav_perf_file;
static u32 nav_perf_control,nav_perf_stages,nav_perf_detail,nav_perf_early,nav_perf_evaluator,nav_perf_setup;
static u32 nav_perf_primary,nav_perf_callback_target,nav_perf_callback_pending,nav_perf_fp_control;
static u32 nav_perf_limit;
static u32 nav_perf_stage_active __asm__("mnm_nav_stage_active") __attribute__((used));
static u32 (*nav_perf_rows)[24],nav_perf_count,nav_perf_dropped,nav_perf_foreign,nav_perf_failed,nav_perf_owner;
static u32 nav_perf_frequency[2],nav_perf_calls[4];
static u32 nav_perf_population=UINT32_MAX,nav_perf_population_age;
static int nav_perf_clock(u32* value){
    if(QueryPerformanceCounter(value))return 1;
    ++nav_perf_failed;return 0;
}
static int nav_perf_start(u32* start){return nav_perf_file&&!nav_perf_control&&nav_perf_clock(start);}
#include "ai_energy.h"
static void nav_perf_record(u32 kind,const u32* start){
    if(!nav_perf_file)return;
    u32 end[2];if(!nav_perf_clock(end))return;
    u32 tid=GetCurrentThreadId();
    if(kind!=4){
        u32 expected=0;__atomic_compare_exchange_n(&nav_perf_owner,&expected,tid,0,__ATOMIC_RELAXED,__ATOMIC_RELAXED);
        if(tid!=__atomic_load_n(&nav_perf_owner,__ATOMIC_RELAXED)){__atomic_add_fetch(&nav_perf_foreign,1,__ATOMIC_RELAXED);return;}
    }
    if(nav_perf_count==nav_perf_limit){++nav_perf_dropped;return;}
    u32* row=nav_perf_rows[nav_perf_count];for(u32 i=0;i<24;++i)row[i]=0;
    row[0]=++nav_perf_count;row[1]=kind;row[2]=get((void*)0x6c4830);row[3]=kind==4?0:tid;
    row[4]=start[0];row[5]=start[1];row[6]=end[0];row[7]=end[1];
    if(kind==3||kind==5||kind>=6){
        u32 creation[2],exit[2];
        if(!GetThreadTimes(GetCurrentThread(),creation,exit,row+8,row+10))++nav_perf_failed;
        if(kind==5||(kind==3&&(!nav_perf_population_age++||nav_perf_population_age%20==0))){
            u32 slots=get((void*)0x6df180),pool=get((void*)0x6def58);nav_perf_population=UINT32_MAX;
            if(slots<=256&&readable((void*)pool,slots*0xe4b)){
                nav_perf_population=0;
                for(u32 i=0;i<slots;++i){u8* p=(void*)(pool+i*0xe4b);
                    nav_perf_population+=!!get(p+4)&&(int)get(p+0xe4)>0;}
            }
        }
    }
    row[12]=get((void*)0x6df180);row[13]=crowd_tracking?crowd_last_request.count:0;
    if(row[13]<=MNM_CROWD_MAX_ACTORS)for(u32 i=0;i<row[13];++i)row[14]+=!!crowd_progress[i].order;
    for(u32 i=0;i<4;++i)row[15+i]=nav_perf_calls[i];
    row[19]=nav_perf_population;
    row[20]=get((void*)0x6cbb78+0xfd62);
    row[21]=crowd_enabled|(yield_enabled<<1)|(nav_perf_control<<2)|(nav_perf_stages<<3)|(world()?16:0)|(nav_perf_stage_active?32:0);row[22]=GetTickCount();
    if(kind==36)row[23]=get((void*)0x6e1f64); /* Notional (0) or real-time (1) AI. */
    if(kind>=53&&kind<=56)row[23]=nav_perf_callback_target;
    if(kind==57)row[23]=nav_perf_fp_control;
    if(nav_energy_trial&&kind==5){
        nav_energy_window^=1;
        nav_energy_start=row[2];
        nav_energy_arm=0;
    }
    if(nav_energy_trial&&kind==42&&nav_perf_primary){
        row[15]=nav_energy_eligible;row[16]=nav_energy_applied;
        row[17]=nav_energy_refused;row[18]=nav_energy_disputed;
        row[23]=nav_energy_mode;
    }
    if(kind==37)row[23]=get((void*)0x5e15f4); /* Allocation reread for the second context. */
}
#include "stages.h"
static void nav_perf_world_advanced(void){
    if(nav_perf_early&&nav_perf_stage_active)nav_stage_observe(26);
}
static char nav_energy_result_path[2048];
static void nav_energy_start_live(void){
    char active[2];
    if(GetEnvironmentVariableA("MNM_CAMPAIGN_AI_ACTIVE",active,2)!=1||active[0]!='1')return;
    u32 a,b,c,d;
    __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(1));
    if(!(d&(1u<<26)))return;
    for(u32 i=NAV_ENERGY_DETAIL_FIRST;i<NAV_ENERGY_EVALUATOR_FIRST;++i)
        if(!same(nav_detail_sites[i].site,nav_detail_sites[i].bytes,nav_detail_sites[i].size))return;
    const u32 path=GetEnvironmentVariableA("MNM_CAMPAIGN_AI_RESULT",nav_energy_result_path,
                                          sizeof(nav_energy_result_path));
    if(path>=sizeof(nav_energy_result_path))nav_energy_result_path[0]=0;
#ifdef _WIN32
    nav_energy_host_open();
    for(u32 i=NAV_EARLY_DETAIL_FIRST;i<NAV_EVAL_DETAIL_FIRST;++i){
        if(nav_detail_enabled(i)&&!same(nav_detail_sites[i].site,nav_detail_sites[i].bytes,nav_detail_sites[i].size)){
            nav_energy_host_close();
            nav_energy_host=0;
            break;
        }
    }
    if(nav_energy_host_evaluator){
        for(u32 i=NAV_ENERGY_EVALUATOR_FIRST;i<NAV_DETAIL_COUNT;++i){
            if(same(nav_detail_sites[i].site,nav_detail_sites[i].bytes,nav_detail_sites[i].size))continue;
            nav_energy_host_close();
            nav_energy_host=0;
            break;
        }
    }
    /* The host enables the planner context thunks. No timing
     * sites or profiling keys are installed on this launch. */
    if(nav_energy_host)nav_perf_stage_active=1;
#endif
    nav_energy_live=1;
    nav_energy_mode=1;
    nav_energy_arm=1;
}

static void nav_energy_close_live(void){
    if(!nav_energy_live||!nav_energy_result_path[0])return;
    HANDLE file=CreateFileA(nav_energy_result_path,0x40000000,0,0,1,0x80,0);
    if(file==(HANDLE)-1)return;
    u32 result[]={0x414d4e4d,0x31304549,nav_energy_proven,nav_energy_applied,
                  nav_energy_refused,nav_energy_disputed}; /* MNMAIE01 */
    u32 written=0;
    WriteFile(file,result,sizeof(result),&written,0);
    CloseHandle(file);
}

static int nav_perf_configure(void){
    char path[2048];u32 n=GetEnvironmentVariableA("MNM_NAV_PERFORMANCE_TRACE",path,sizeof(path));
    if(!n){nav_energy_start_live();return 1;}
    char control[2];u32 control_n=GetEnvironmentVariableA("MNM_NAV_PERFORMANCE_CONTROL_ACTIVE",control,2);
    if(control_n&&(control_n!=1||control[0]!='1'))return 0;
    nav_perf_control=!!control_n;
    char stage[2];u32 stage_n=GetEnvironmentVariableA("MNM_NAV_PERFORMANCE_STAGES_ACTIVE",stage,2);
    if(stage_n&&(stage_n!=1||stage[0]!='1'))return 0;
    nav_perf_stages=!!stage_n;nav_perf_stage_active=0;
    char early[2];
    const u32 early_n=GetEnvironmentVariableA("MNM_NAV_EARLY_PROFILE",early,2);
    if(early_n&&(!nav_perf_stages||early_n!=1||early[0]!='1'))return 0;
    nav_perf_early=!!early_n;
    char evaluator[2];
    const u32 evaluator_n=GetEnvironmentVariableA("MNM_NAV_EVALUATOR_PROFILE",evaluator,2);
    if(evaluator_n&&(!nav_perf_early||evaluator_n!=1||evaluator[0]!='1'))return 0;
    nav_perf_evaluator=!!evaluator_n;
    char energy[2];
    const u32 energy_n=GetEnvironmentVariableA("MNM_AI_ENERGY_TRIAL",energy,2);
    if(energy_n&&(!nav_perf_evaluator||energy_n!=1||energy[0]!='1'))return 0;
    nav_energy_trial=!!energy_n;
    char queue_probe[2];
    nav_perf_detail=nav_perf_stages &&
        GetEnvironmentVariableA("MNM_WORLD_QUEUE_PROBE",queue_probe,2)==1 && queue_probe[0]=='4';
    char setup[2];
    const u32 setup_n=GetEnvironmentVariableA("MNM_NAV_SETUP_PROFILE",setup,2);
    if(setup_n&&(!nav_perf_stages||nav_perf_detail||nav_perf_early||setup_n!=1||setup[0]!='1'))return 0;
    nav_perf_setup=!!setup_n;
    if(nav_perf_stages&&(nav_perf_control||!nav_stage_guards()))return 0;
    if(selection_only||(nav_perf_control&&(crowd_enabled||yield_enabled)))return 0;
    for(u32 i=0;i<sizeof(bindings)/sizeof(*bindings);++i)if(bindings[i][0]==122||(nav_perf_stages&&bindings[i][0]==123))return 0;
    const u8 sequence[]={0x89,0xbe,0x62,0xfd,0,0},tick[]={0xa3,0x30,0x48,0x6c,0};
    u32 a,b,c,d;__asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(1));
    if(n>=sizeof(path)||!(d&(1u<<25))||(nav_energy_trial&&!(d&(1u<<26)))||!same(0x46b45f,sequence,6)||!same(0x46b496,tick,5)||
       !QueryPerformanceFrequency(nav_perf_frequency)||(!nav_perf_frequency[0]&&!nav_perf_frequency[1]))return 0;
    nav_perf_limit=nav_perf_evaluator?NAV_PERF_EVALUATOR_LIMIT:NAV_PERF_LIMIT;
    nav_perf_rows=VirtualAlloc(0,nav_perf_limit*96,0x3000,4);if(!nav_perf_rows)return 0;
    nav_perf_file=CreateFileA(path,0x40000000,0,0,1,0x80,0);
    if(nav_perf_file==(HANDLE)-1){nav_perf_file=0;return 0;}
    u32 header[16]={0x4e4d4e4d,0x31304650,nav_perf_setup?13:nav_energy_trial?12:nav_perf_evaluator?11:nav_perf_early?7:nav_perf_detail?6:nav_perf_stages?3:1,96,nav_perf_frequency[0],nav_perf_frequency[1],nav_perf_limit,
                   crowd_enabled|(yield_enabled<<1)|(nav_perf_control<<2)|(nav_perf_stages<<3)},wrote=0; /* MNMNPF01 */
    if(!WriteFile(nav_perf_file,header,64,&wrote,0)||wrote!=64){CloseHandle(nav_perf_file);nav_perf_file=0;return 0;}
    for(u32 i=0;i<128;++i){u32 start[2];if(nav_perf_start(start))nav_perf_record(4,start);}
    return 1;
}
static void nav_perf_close(void){
    if(!nav_perf_file)return;
    u32 bytes=nav_perf_count*96,wrote=0;
    if(WriteFile(nav_perf_file,nav_perf_rows,bytes,&wrote,0)&&wrote==bytes){
        u32 footer[8]={0x4e4d4e4d,0x444e4550,nav_perf_count,nav_perf_dropped,nav_perf_foreign,nav_perf_failed,nav_perf_owner,0}; /* MNMNPEND */
        WriteFile(nav_perf_file,footer,32,&wrote,0);
    }
    CloseHandle(nav_perf_file);nav_perf_file=0;
}
static void nav_perf_sequence(void) __asm__("mnm_nav_perf_sequence") __attribute__((used));
static const u32 nav_perf_resume __asm__("mnm_nav_perf_resume") __attribute__((used))=0x46b465;
static void __attribute__((naked)) nav_perf_sequence_entry(void){
    __asm__ volatile(
        "movl %edi,0xfd62(%esi)\n pushfl\n pushal\n movl %esp,%ebx\n"
        "subl $271,%esp\n andl $-16,%esp\n fnsave (%esp)\n"
        "movups %xmm0,112(%esp)\n movups %xmm1,128(%esp)\n movups %xmm2,144(%esp)\n movups %xmm3,160(%esp)\n"
        "movups %xmm4,176(%esp)\n movups %xmm5,192(%esp)\n movups %xmm6,208(%esp)\n movups %xmm7,224(%esp)\n stmxcsr 240(%esp)\n cld\n"
        "call mnm_nav_perf_sequence\n frstor (%esp)\n ldmxcsr 240(%esp)\n"
        "movups 112(%esp),%xmm0\n movups 128(%esp),%xmm1\n movups 144(%esp),%xmm2\n movups 160(%esp),%xmm3\n"
        "movups 176(%esp),%xmm4\n movups 192(%esp),%xmm5\n movups 208(%esp),%xmm6\n movups 224(%esp),%xmm7\n"
        "movl %ebx,%esp\n popal\n popfl\n jmp *mnm_nav_perf_resume\n");
}
static void nav_perf_sequence(void){
    u32 error=GetLastError(),start[2];if(nav_perf_start(start))nav_perf_record(3,start);SetLastError(error);
}
