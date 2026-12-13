/* Synthetic PE32 address space and API/service peers; no original execution. */
#define _GNU_SOURCE
#ifdef MNM_RTS_FREESTANDING32
#include "rts-controls-freestanding32.h"
#else
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#endif
/* File-backed workers are absent in this synthetic installer fixture. */
#ifndef _WIN32
#include "../runtime/shadow/win32_min.h"
static HANDLE WIN CreateFileMappingA(HANDLE file,void* security,u32 protection,u32 high,u32 low,const char* name){
    (void)file;(void)security;(void)protection;(void)high;(void)low;(void)name;return 0;
}
static void* WIN MapViewOfFile(HANDLE file,u32 access,u32 high,u32 low,u32 size){
    (void)file;(void)access;(void)high;(void)low;(void)size;return 0;
}
static int WIN UnmapViewOfFile(const void* view){(void)view;return 0;}
static u32 WIN SetFilePointer(HANDLE file,i32 offset,i32* high,u32 method){
    (void)file;(void)offset;(void)high;(void)method;return -1u;
}
#endif
#include "../runtime/rts-controls/bridge.c"
static unsigned perf_requested,perf_clock,perf_control_requested,perf_stage_requested,perf_early_requested,perf_evaluator_requested,perf_energy_requested;
static unsigned owner_task_requested, formation_requested, proposals_requested, general_evaluator_requested, wizard_availability_requested, flush_refused_site;
static unsigned wizard_features_requested, general_candidates_requested, wizard_execution_requested, regional_threat_requested, candidate_scoring_requested, summon_candidate_requested, task_valuation_requested, group_execution_requested, actor_support_requested, owner_snapshot_requested;
static u8 perf_trace_bytes[64+65536*96+32];
static unsigned perf_trace_size,perf_trace_closed;
static u32 perf_memory[65536][24];
static unsigned checks,error_value,thread_id=1,clock_value,protect_calls,deny_protect;
static unsigned fallback_count,mouse_count,focus_count,spell_count,command_count,project_count;
static unsigned last_key[4],last_mouse[11],last_focus;
static unsigned char last_command[21];
static const char* activation_mode="1";
static const char* crowd_activation_mode="";
static const char* yield_activation_mode="";
static const char* hold_activation_mode="";
static unsigned yield_trace_requested;
static unsigned crowd_trace_requested,crowd_trace_size,crowd_trace_fail,crowd_trace_closed;
static u8 crowd_trace_bytes[16384];
static void* menu_key_peer;
static void* menu_mouse_peer;
static const void* command_readable;
#define CHECK(v) do {assert(v);++checks;} while(0)
void* WIN GetModuleHandleA(const char* name){(void)name;return (void*)0x400000;}
void* WIN GetProcAddress(void* module,const char* name){
    (void)module;
    if(!strcmp(name,"MenuWorldKeyV1"))return menu_key_peer;
    if(!strcmp(name,"MenuWorldMouseV1"))return menu_mouse_peer;
    return 0;
}
u32 WIN GetLastError(void){return error_value;}
void WIN SetLastError(u32 n){error_value=n;}
u32 WIN GetCurrentThreadId(void){return thread_id;}
u32 WIN GetTickCount(void){return clock_value;}
HANDLE WIN GetCurrentThread(void){return (HANDLE)-2;}
int WIN QueryPerformanceFrequency(void* p){u32* out=p;out[0]=1000000;out[1]=0;return 1;}
int WIN QueryPerformanceCounter(void* p){u32* out=p;out[0]=++perf_clock;out[1]=0;return 1;}
int WIN GetThreadTimes(HANDLE h,void* c,void* e,void* k,void* u){
    (void)h;memset(c,0,8);memset(e,0,8);memset(k,0,8);memset(u,0,8);*(u32*)u=perf_clock*10;return 1;
}
u32 WIN GetEnvironmentVariableA(const char* name,char* value,u32 size){
    if(!strcmp(name,"MNM_NAV_PERFORMANCE_STAGES_ACTIVE")){
        if(!perf_stage_requested)return 0;if(size<2)return 2;value[0]='1';value[1]=0;return 1;
    }
    if(!strcmp(name,"MNM_NAV_PERFORMANCE_CONTROL_ACTIVE")){
        if(!perf_control_requested)return 0;if(size<2)return 2;value[0]='1';value[1]=0;return 1;
    }
    if(!strcmp(name,"MNM_NAV_PERFORMANCE_TRACE")){
        if(!perf_requested)return 0;const char path[]="synthetic.perf";
        if(size<sizeof(path))return sizeof(path);memcpy(value,path,sizeof(path));return sizeof(path)-1;
    }
    if(!strcmp(name,"MNM_NAV_EARLY_PROFILE")){
        if(!perf_early_requested)return 0;if(size<2)return 2;value[0]='1';value[1]=0;return 1;
    }
    if(!strcmp(name,"MNM_NAV_EVALUATOR_PROFILE")){
        if(!perf_evaluator_requested)return 0;if(size<2)return 2;value[0]='1';value[1]=0;return 1;
    }
    if(!strcmp(name,"MNM_AI_ENERGY_TRIAL")){
        if(!perf_energy_requested)return 0;if(size<2)return 2;value[0]='1';value[1]=0;return 1;
    }
    if(!strcmp(name,"MNM_CAMPAIGN_AI_ACTIVE")||
       !strcmp(name,"MNM_ENEMY_TASK_SELECTION_RESULT"))return 0;
    if(!strcmp(name,"MNM_ENEMY_TASK_SELECTION_ACTIVE")){
        if(!owner_task_requested)return 0;
        CHECK(size>=2);value[0]='1';value[1]=0;return 1;
    }
    if(!strcmp(name,"MNM_FRIENDLY_SOURCE_FORMATION_ACTIVE")){
        if(!formation_requested)return 0;
        CHECK(size>=2);value[0]='1';value[1]=0;return 1;
    }
    if(!strcmp(name,"MNM_FRIENDLY_SOURCE_PROPOSALS_ACTIVE")){
        if(!proposals_requested)return 0;
        CHECK(size>=2);value[0]='1';value[1]=0;return 1;
    }
    if(!strcmp(name,"MNM_CANDIDATE_SCORING_ACTIVE")){
        if(!candidate_scoring_requested)return 0;
        CHECK(size>=2);value[0]='1';value[1]=0;return 1;
    }

    if(!strcmp(name,"MNM_REGIONAL_THREAT_SUPPORT_ACTIVE")){
        if(!regional_threat_requested)return 0;
        CHECK(size>=2);value[0]='1';value[1]=0;return 1;
    }
    if(!strcmp(name,"MNM_WIZARD_TASK_EXECUTION_ACTIVE")){
        if(!wizard_execution_requested)return 0;
        CHECK(size>=2);value[0]='1';value[1]=0;return 1;
    }
    if(!strcmp(name,"MNM_GENERAL_QUEUE_CANDIDATES_ACTIVE")){
        if(!general_candidates_requested)return 0;
        CHECK(size>=2);value[0]='1';value[1]=0;return 1;
    }
    if(!strcmp(name,"MNM_GENERAL_QUEUE_EVALUATOR_ACTIVE")){
        if(!general_evaluator_requested)return 0;
        CHECK(size>=2);value[0]='1';value[1]=0;return 1;
    }
    if(!strcmp(name,"MNM_SUMMON_CANDIDATE_ACTIVE")){
        if(!summon_candidate_requested)return 0;
        CHECK(size>=2);value[0]='1';value[1]=0;return 1;
    }
    if(!strcmp(name,"MNM_TASK_VALUATION_ACTIVE")){
        if(!task_valuation_requested)return 0;
        CHECK(size>=2);value[0]='1';value[1]=0;return 1;
    }
    if(!strcmp(name,"MNM_OWNER_SNAPSHOT_ACTIVE")){
        if(!owner_snapshot_requested)return 0;
        CHECK(size>=2);value[0]='1';value[1]=0;return 1;
    }
    if(!strcmp(name,"MNM_ACTOR_REGIONAL_SUPPORT_ACTIVE")){
        if(!actor_support_requested)return 0;
        CHECK(size>=2);value[0]='1';value[1]=0;return 1;
    }
    if(!strcmp(name,"MNM_GROUP_TASK_EXECUTION_ACTIVE")){
        if(!group_execution_requested)return 0;
        CHECK(size>=2);value[0]='1';value[1]=0;return 1;
    }
    if(!strcmp(name,"MNM_WIZARD_SPELL_AVAILABILITY_ACTIVE")){
        if(!wizard_availability_requested)return 0;
        CHECK(size>=2);value[0]='1';value[1]=0;return 1;
    }
    for(u32 i=0;i<WIZARD_FEATURE_SITES;++i)if(!strcmp(name,wizard_feature_sites[i].active)){
        if(!(wizard_features_requested&(1u<<i)))return 0;
        CHECK(size>=2);value[0]='1';value[1]=0;return 1;
    }
    if(!strcmp(name,"MNM_WORLD_QUEUE_PROBE"))return 0;
    if(!strcmp(name,"MNM_CROWD_TRACE_INPUT"))return 0;
    if(!strcmp(name,"MNM_CROWD_HOLD_ACTIVE")){
        u32 n=0;while(hold_activation_mode[n])++n;
        if(size<=n)return n+1;memcpy(value,hold_activation_mode,n+1);return n;
    }
    if(!strcmp(name,"MNM_CROWD_HOLD_TRACE"))return 0;
    if(!strcmp(name,"MNM_CROWD_ADMISSION_TRACE"))return 0;
    if(!strcmp(name,"MNM_CROWD_YIELD_ACTIVE")){u32 n=0;while(yield_activation_mode[n])++n;
        if(size<=n)return n+1;memcpy(value,yield_activation_mode,n+1);return n;}
    if(!strcmp(name,"MNM_CROWD_YIELD_TRACE")){if(!yield_trace_requested)return 0;
        const char path[]="synthetic.trace";if(size<sizeof(path))return sizeof(path);memcpy(value,path,sizeof(path));return sizeof(path)-1;}
    if(!strcmp(name,"MNM_CROWD_NAVIGATION_ACTIVE")) {
        unsigned n=0;while(crowd_activation_mode[n])++n;
        if(size<=n)return n+1;
        memcpy(value,crowd_activation_mode,n+1);return n;
    }
    if(!strcmp(name,"MNM_CROWD_NAVIGATION_TRACE")) {
        if(!crowd_trace_requested)return 0;
        const char path[]="synthetic.trace";
        if(size<sizeof(path))return sizeof(path);
        memcpy(value,path,sizeof(path));return sizeof(path)-1;
    }
    if(!strcmp(name,MNM_COMBAT_CROWD_ENV))return 0;
    if(strcmp(name,"MNM_RTS_CONTROLS_ACTIVE"))return 0;
    CHECK(size>=10);
    unsigned n=0;do{value[n]=activation_mode[n];}while(activation_mode[n++]);return n-1;
}
HANDLE WIN CreateFileA(const char* p,u32 a,u32 s,void* security,u32 creation,u32 flags,HANDLE template){
    (void)a;(void)s;(void)security;(void)creation;(void)flags;(void)template;
    if(perf_requested&&!strcmp(p,"synthetic.perf"))return (HANDLE)2;
    return crowd_trace_requested&&!strcmp(p,"synthetic.trace")?(HANDLE)1:(HANDLE)-1;
}
int WIN WriteFile(HANDLE h,const void* p,u32 n,u32* wrote,void* async){
    (void)async;if(h==(HANDLE)2){if(n>sizeof(perf_trace_bytes)-perf_trace_size)return 0;memcpy(perf_trace_bytes+perf_trace_size,p,n);perf_trace_size+=n;*wrote=n;return 1;}
    if(h!=(HANDLE)1||crowd_trace_fail||n>sizeof(crowd_trace_bytes)-crowd_trace_size)return 0;
    memcpy(crowd_trace_bytes+crowd_trace_size,p,n);crowd_trace_size+=n;*wrote=n;return 1;
}
int WIN CloseHandle(HANDLE h){if(h==(HANDLE)2){++perf_trace_closed;return 1;}++crowd_trace_closed;return 1;}
u32 WIN VirtualQuery(const void* p,void* out,u32 size){
    struct Region {void* base;void* allocation;u32 protection,size,state,protect,type;};
    if(p==command_readable||(p&&p==yield_own_command)){struct Region value={(void*)p,(void*)p,0x40,21,0x1000,0x40,0};memcpy(out,&value,sizeof(value));return sizeof(value);}
    if((u32)p<0x400000||(u32)p>=0x800000||size!=sizeof(struct Region))return 0;
    struct Region value={(void*)0x400000,(void*)0x400000,0x40,0x400000,0x1000,0x40,0};
    memcpy(out,&value,sizeof(value));return sizeof(value);
}
static u32 track_protections,protection_pages[32],protection_values[32],protection_count;
int WIN VirtualProtect(void* p,u32 size,u32 protection,u32* old){
    (void)size;if(++protect_calls==deny_protect)return 0;
    *old=0x40;
    if(track_protections){
        u32 page=(u32)p&~4095u,i=0;while(i<protection_count&&protection_pages[i]!=page)++i;
        CHECK(i<32);if(i==protection_count){protection_pages[i]=page;protection_values[i]=0x20;++protection_count;}
        *old=protection_values[i];protection_values[i]=protection;
    }
    return 1;
}
void* WIN VirtualAlloc(void* address,u32 size,u32 allocation,u32 protection){
    (void)address;(void)allocation;(void)protection;if(size==sizeof(perf_memory)||size==32768u*96)return perf_memory;CHECK(size==12);return (void*)0x790000;
}
HANDLE WIN GetCurrentProcess(void){return (void*)1;}
int WIN FlushInstructionCache(HANDLE p,const void* at,u32 size){
    (void)p;(void)size;
    if(flush_refused_site&&(u32)at==flush_refused_site){
        flush_refused_site=0;return 0;
    }
    return 1;
}
static short WIN polling(int vk){return vk==16||vk==17||vk==18?((short*)0x780000)[vk]:0;}
static u32 THIS fallback(void* p,u32 w,u32 m,u32 vk,u32 lp){
    CHECK(p==(void*)0x6cbb78);last_key[0]=w;last_key[1]=m;last_key[2]=vk;last_key[3]=lp;
    ++fallback_count;SetLastError(0x88);return 777;
}
static unsigned menu_key_calls;
static u32 THIS menu_key_callback(void* p,u32 w,u32 m,u32 vk,u32 lp){
    ++menu_key_calls;return fallback(p,w,m,vk,lp);
}
static u32 THIS mouse_peer(void* p,u32 a,u32 b,u32 c,u32 d,u32 e,u32 f,
                           u32 g,u32 h,u32 shift,u32 control,u32 alt){
    CHECK(p==(void*)0x689930);u32 values[]={a,b,c,d,e,f,g,h,shift,control,alt};
    memcpy(last_mouse,values,sizeof(values));++mouse_count;SetLastError(0x88);return 99;
}
static void THIS select_peer(void* value){u8* p=value;put(p+0x68,1);put((void*)0x6e984c,get((void*)0x6e984c)+1);put((void*)0x6903e8,1);}
static void THIS deselect_peer(void* value){u8* p=value;put(p+0x68,0);put(p+0x70,0);put((void*)0x6e984c,get((void*)0x6e984c)-1);put((void*)0x6903e8,get((void*)0x6e984c)!=0);}
static void THIS focus_peer(void* camera,void* actor){CHECK(camera==(void*)0x689930);++focus_count;last_focus=get(actor);}
static void THIS position_peer(void* camera,u32 x,u32 y,u32 z){
    CHECK(camera==(void*)0x689930);put((u8*)camera+0x39,x/32);put((u8*)camera+0x3d,y/32);
    put((u8*)camera+0x41,z/16);++focus_count;
}
static void THIS project_peer(void* camera,u32 x,u32 y,u32 z,void* out){
    CHECK(camera==(void*)0x689930);(void)z;++project_count;
    put(out,x);put((u8*)out+4,y);
}
static u32 THIS spell_peer(void* bar,u32 slot){CHECK(bar==(void*)0x6a2dd0);put((u8*)bar+0x1908,slot);++spell_count;return 0;}
static void THIS command_peer(void* manager,const void* command){
    CHECK(manager==(void*)0x6a2898);memcpy(last_command,command,21);++command_count;
}
static void jump_peer(u32 address,void* peer){*(u8*)address=0xe9;put((void*)(address+1),(u32)peer-address-5);}
static u8* actor(unsigned slot){return (u8*)(0x720000+slot*0xe4b);}
static void anchors(void){
    const u32 sites[]={0x46c070,0x4fdad0,0x5073d0,0x5074f0,0x4f7ae0,0x4f7a20,0x4d4d60,0x537bd0,0x5060a0};
    const u8 bytes[][8]={{0x83,0xec,0x14,0x53,0x55,0x56,0x8b,0x74},
      {0x81,0xec,0x30,1,0,0,0x53,0x55},{0x57,0x8b,0xf9,0x8b,0x8f,0xa8,0,0},
      {0x53,0x57,0x8b,0xf9,0x33,0xdb,0x39,0x5f},{0x57,0x8b,0x7c,0x24,8,0x85,0xff,0x74},
      {0x55,0x8b,0x44,0x24,8,0x56,0x8b,0x74},{0x83,0xec,0x14,0x55,0x56,0x8b,0xf1,0x57},
      {0x8b,0x41,0x34,0x85,0xc0,0x75,4,0x33},{0x6a,0xff,0x68,0x1b,0x24,0x5c,0,0}};
    for(unsigned i=0;i<9;++i)memcpy((void*)sites[i],bytes[i],i==8?7:8);
    const u8 projection[]={0x51,0x8b,0x41,0x51,0x53,0x99,0x55,0x56};
    memcpy((void*)0x4f80f0,projection,8);
    put((void*)0x5c5dec,0x46c070);put((void*)0x5c6a54,0x4fdad0);
}
static u32 press(u32 vk,u32 mods,int repeat){
    for(unsigned i=0;i<3;++i)((short*)0x780000)[16+i]=(mods&(1u<<i))?(short)0x8000:0;
    error_value=0x77;
    return ((KeyFn)get((void*)0x5c5dec))((void*)0x6cbb78,123,mods&4?0x104:0x100,vk,repeat?0x40000000:0);
}
#ifdef MNM_RTS_ORIGINAL_SELECTION
#include "original-selection.h"
static unsigned team_calls;
static u32 THIS constructor_peer(void* p){(void)p;return 0;}
static u32 THIS player_peer(void* p,u32 owner){(void)p;(void)owner;return 0x77b000;}
static void THIS notify_peer(void* p){(void)p;}
static void THIS prepare_peer(void* p,u32 actor_id){(void)p;(void)actor_id;}
static void THIS team_peer(void* p,u32 actor_id){(void)p;(void)actor_id;++team_calls;}
static void original_selection(void) {
    memcpy((void*)0x4fdad0,original_region,sizeof(original_region));
    memcpy((void*)0x4f80f0,original_project,sizeof(original_project));
    jump_peer(0x5024c0,&constructor_peer);jump_peer(0x466870,&player_peer);
    jump_peer(0x509bd0,&notify_peer);jump_peer(0x570da0,&prepare_peer);jump_peer(0x52ada0,&team_peer);
    put((void*)0x689920,5);put((void*)0x6a5134,2);put((void*)0x656600,(u32)actor(1));
    u8* camera=(void*)0x689930;
    put(camera+0x39,8);put(camera+0x3d,8);put(camera+0x41,0);
    put(camera+0x45,0);put(camera+0x49,0);put(camera+0x4d,0);
    typedef void (THIS *Project)(void*,u32,u32,u32,void*);
    const int dx[]={32,32,-32,-32},dy[]={16,-16,-16,16};
    for(unsigned size=0;size<2;++size) {
        u32 width=size?640:800,height=size?480:600;
        put(camera+0x19,width);put(camera+0x1d,height);put(camera+0x51,width);put(camera+0x55,height);
        for(unsigned view=0;view<4;++view) {
            put(camera+0x31,view);u32 point[2];
            ((Project)0x4f80f0)(camera,272,272,0,point);
            CHECK(point[0]==width/2&&point[1]==height/2);
            ((Project)0x4f80f0)(camera,304,272,16,point);
            CHECK(point[0]==width/2+(u32)dx[view]&&point[1]==height/2+(u32)dy[view]-16);
            put(camera+0x39,15);
            ((Project)0x4f80f0)(camera,16,272,0,point);
            CHECK(point[0]==width/2+(u32)dx[view]&&point[1]==height/2+(u32)dy[view]);
            put(camera+0x39,8);
        }
    }
    put(camera+0x31,0);put(camera+0x91,320);put(camera+0x95,240);
    for(unsigned i=0;i<6;++i) {put(actor(i)+0x68,i==1);put(actor(i)+0x70,0);put(actor(i)+20,272);put(actor(i)+24,272);put(actor(i)+28,0);}
    put((void*)0x6e984c,1);put((void*)0x6903e8,1);new_session();
    /* Actual original Region modifier branch, with explicit service peers. */
    mouse(camera,1,320,240,0,0,0,0,0,0,1,0);
    CHECK(!get(actor(1)+0x68)&&get((void*)0x6e984c)==0);
    /* Original mode zero ignores the modifier, selecting the clicked actor. */
    mouse(camera,2,320,240,0,0,0,0,0,0,1,0);
    mouse(camera,1,320,240,0,0,0,0,0,0,1,0);
    CHECK(get(actor(1)+0x68)&&get((void*)0x6e984c)==1);
    mouse(camera,1,320,240,0,0,0,0,0,1,0,0);
    CHECK(!get(actor(1)+0x68));
    put(actor(2)+20,500);put(actor(2)+24,32); /* Offscreen after toroidal projection. */
    put(actor(4)+20,300);put((void*)0x6903e8,1);
    clock_value=3000;mouse(camera,1,320,240,0,0,0,0,0,0,0,0);
    mouse(camera,2,320,240,0,0,0,0,0,0,0,0);
    clock_value=3200;mouse(camera,1,320,240,0,0,0,0,0,0,0,0);
    CHECK(get(actor(1)+0x68)&&get(actor(4)+0x68)&&!get(actor(2)+0x68)&&!get(actor(0)+0x68));
    CHECK(team_calls==0&&get(actor(1)+0x8e9)==2&&get(actor(4)+0x8e9)==7);
}
#endif
static void proposals_hook_test(void) {
    activation_mode="1";
    proposals_requested=1;
    for(u32 i=0;i<FRIENDLY_PROPOSAL_SITES;++i)
        copy((void*)friendly_proposal_sites[i].address,friendly_proposal_sites[i].bytes,
             friendly_proposal_sites[i].size);
    for(u32 i=0;i<FRIENDLY_PROPOSAL_SITES;++i){
        const u32 site=friendly_proposal_sites[i].address;
        key_installed=0;anchors();
        *(u8*)site=0xcc;
        CHECK(install()&&!friendly_proposals_enabled&&*(u8*)site==0xcc);
        copy((void*)site,friendly_proposal_sites[i].bytes,friendly_proposal_sites[i].size);
        key_installed=0;anchors();
        flush_refused_site=site;
        CHECK(!install()&&!flush_refused_site);
        for(u32 j=0;j<FRIENDLY_PROPOSAL_SITES;++j)
            CHECK(same(friendly_proposal_sites[j].address,friendly_proposal_sites[j].bytes,
                       friendly_proposal_sites[j].size));
    }
    anchors();CHECK(install()&&enabled&&friendly_proposals_enabled);
    for(u32 i=0;i<FRIENDLY_PROPOSAL_SITES;++i){
        const u32 site=friendly_proposal_sites[i].address;
        CHECK(*(u8*)site==0xe9);
        CHECK(get((void*)(site+1))+site+5==(u32)friendly_proposal_sites[i].entry);
        copy((void*)site,friendly_proposal_sites[i].bytes,friendly_proposal_sites[i].size);
    }
    proposals_requested=0;
}

static void general_evaluator_hook_test(void) {
    activation_mode="1";
    general_evaluator_requested=1;
    copy((void*)GENERAL_EVALUATOR_SITE,general_evaluator_bytes,sizeof(general_evaluator_bytes));
    copy((void*)GENERAL_EVALUATOR_CLEANUP,general_cleanup_bytes,sizeof(general_cleanup_bytes));

    key_installed=0;anchors();
    *(u8*)GENERAL_EVALUATOR_SITE=0xcc;
    CHECK(install()&&!general_evaluator_enabled&&*(u8*)GENERAL_EVALUATOR_SITE==0xcc);
    copy((void*)GENERAL_EVALUATOR_SITE,general_evaluator_bytes,sizeof(general_evaluator_bytes));

    key_installed=0;anchors();
    *(u8*)GENERAL_EVALUATOR_CLEANUP=0xcc;
    CHECK(install()&&!general_evaluator_enabled&&*(u8*)GENERAL_EVALUATOR_CLEANUP==0xcc);
    CHECK(same(GENERAL_EVALUATOR_SITE,general_evaluator_bytes,sizeof(general_evaluator_bytes)));
    copy((void*)GENERAL_EVALUATOR_CLEANUP,general_cleanup_bytes,sizeof(general_cleanup_bytes));

    key_installed=0;anchors();
    flush_refused_site=GENERAL_EVALUATOR_SITE;
    CHECK(!install()&&!flush_refused_site);
    CHECK(same(GENERAL_EVALUATOR_SITE,general_evaluator_bytes,sizeof(general_evaluator_bytes)));
    CHECK(same(GENERAL_EVALUATOR_CLEANUP,general_cleanup_bytes,sizeof(general_cleanup_bytes)));

    anchors();CHECK(install()&&enabled&&general_evaluator_enabled);
    CHECK(*(u8*)GENERAL_EVALUATOR_SITE==0xe9&&*(u8*)(GENERAL_EVALUATOR_SITE+5)==0x90);
    CHECK(get((void*)(GENERAL_EVALUATOR_SITE+1))+GENERAL_EVALUATOR_SITE+5==(u32)&general_evaluator_entry);
    CHECK(same(GENERAL_EVALUATOR_CLEANUP,general_cleanup_bytes,sizeof(general_cleanup_bytes)));
    copy((void*)GENERAL_EVALUATOR_SITE,general_evaluator_bytes,sizeof(general_evaluator_bytes));
    general_evaluator_requested=0;
}

static void wizard_availability_hook_test(void) {
    activation_mode="1";
    wizard_availability_requested=1;
    key_installed=0;anchors();
    *(u8*)WIZARD_AVAILABILITY_SITE=0xcc;
    CHECK(install()&&!wizard_availability_enabled&&*(u8*)WIZARD_AVAILABILITY_SITE==0xcc);

    key_installed=0;anchors();
    copy((void*)WIZARD_AVAILABILITY_SITE,wizard_availability_bytes,sizeof(wizard_availability_bytes));
    flush_refused_site=WIZARD_AVAILABILITY_SITE;
    CHECK(!install()&&!flush_refused_site);
    CHECK(same(WIZARD_AVAILABILITY_SITE,wizard_availability_bytes,sizeof(wizard_availability_bytes)));

    anchors();CHECK(install()&&enabled&&wizard_availability_enabled);
    CHECK(*(u8*)WIZARD_AVAILABILITY_SITE==0xe9&&*(u8*)(WIZARD_AVAILABILITY_SITE+7)==0x90);
    CHECK(get((void*)(WIZARD_AVAILABILITY_SITE+1))+WIZARD_AVAILABILITY_SITE+5==(u32)&wizard_availability_entry);
    copy((void*)WIZARD_AVAILABILITY_SITE,wizard_availability_bytes,sizeof(wizard_availability_bytes));
    wizard_availability_requested=0;
}

static void summon_candidate_hook_test(void) {
    activation_mode="1";
    summon_candidate_requested=0;
    key_installed=0;anchors();
    copy((void*)SUMMON_CANDIDATE_SITE,summon_candidate_bytes,sizeof(summon_candidate_bytes));
    CHECK(install()&&!summon_candidate_enabled);
    CHECK(same(SUMMON_CANDIDATE_SITE,summon_candidate_bytes,sizeof(summon_candidate_bytes)));
    summon_candidate_requested=1;
    key_installed=0;anchors();
    *(u8*)SUMMON_CANDIDATE_SITE=0xcc;
    CHECK(install()&&!summon_candidate_enabled&&*(u8*)SUMMON_CANDIDATE_SITE==0xcc);

    key_installed=0;anchors();
    copy((void*)SUMMON_CANDIDATE_SITE,summon_candidate_bytes,sizeof(summon_candidate_bytes));
    flush_refused_site=SUMMON_CANDIDATE_SITE;
    CHECK(!install()&&!flush_refused_site);
    CHECK(same(SUMMON_CANDIDATE_SITE,summon_candidate_bytes,sizeof(summon_candidate_bytes)));

    anchors();CHECK(install()&&enabled&&summon_candidate_enabled);
    CHECK(*(u8*)SUMMON_CANDIDATE_SITE==0xe9&&*(u8*)(SUMMON_CANDIDATE_SITE+5)==0x90);
    CHECK(get((void*)(SUMMON_CANDIDATE_SITE+1))+SUMMON_CANDIDATE_SITE+5==(u32)&summon_candidate_entry);
    copy((void*)SUMMON_CANDIDATE_SITE,summon_candidate_bytes,sizeof(summon_candidate_bytes));
    summon_candidate_requested=0;
}

static void task_valuation_hook_test(void) {
    activation_mode="1";
    task_valuation_requested=0;
    key_installed=0;anchors();
    copy((void*)TASK_VALUATION_SITE,task_valuation_bytes,sizeof(task_valuation_bytes));
    CHECK(install()&&!task_valuation_enabled);
    CHECK(same(TASK_VALUATION_SITE,task_valuation_bytes,sizeof(task_valuation_bytes)));
    task_valuation_requested=1;
    key_installed=0;anchors();
    *(u8*)TASK_VALUATION_SITE=0xcc;
    CHECK(install()&&!task_valuation_enabled&&*(u8*)TASK_VALUATION_SITE==0xcc);

    key_installed=0;anchors();
    copy((void*)TASK_VALUATION_SITE,task_valuation_bytes,sizeof(task_valuation_bytes));
    flush_refused_site=TASK_VALUATION_SITE;
    CHECK(!install()&&!flush_refused_site);
    CHECK(same(TASK_VALUATION_SITE,task_valuation_bytes,sizeof(task_valuation_bytes)));

    anchors();CHECK(install()&&enabled&&task_valuation_enabled);
    CHECK(*(u8*)TASK_VALUATION_SITE==0xe9&&*(u8*)(TASK_VALUATION_SITE+5)==0x90);
    CHECK(get((void*)(TASK_VALUATION_SITE+1))+TASK_VALUATION_SITE+5==(u32)&task_valuation_entry);
    copy((void*)TASK_VALUATION_SITE,task_valuation_bytes,sizeof(task_valuation_bytes));
    task_valuation_requested=0;
}

static void owner_snapshot_hook_test(void) {
    const u32 sites[] = {OWNER_SNAPSHOT_REFRESH_SITE, OWNER_SNAPSHOT_SWAP_SITE};
    const u8* bytes[] = {owner_snapshot_refresh_bytes, owner_snapshot_swap_bytes};
    const u32 sizes[] = {sizeof(owner_snapshot_refresh_bytes), sizeof(owner_snapshot_swap_bytes)};
    const u32 targets[] = {(u32)&owner_snapshot_refresh_entry, (u32)&owner_snapshot_swap_entry};
    activation_mode="1";
    owner_snapshot_requested=0;
    for (u32 i=0;i<2;++i) copy((void*)sites[i],bytes[i],sizes[i]);
    key_installed=0;anchors();
    CHECK(install()&&!owner_snapshot_enabled);
    for (u32 i=0;i<2;++i) CHECK(same(sites[i],bytes[i],sizes[i]));
    owner_snapshot_requested=1;
    for (u32 i=0;i<2;++i) {
        key_installed=0;anchors();
        *(u8*)sites[i]=0xcc;
        CHECK(install()&&!owner_snapshot_enabled&&*(u8*)sites[i]==0xcc);
        CHECK(same(sites[1-i],bytes[1-i],sizes[1-i]));
        copy((void*)sites[i],bytes[i],sizes[i]);
        key_installed=0;anchors();
        flush_refused_site=sites[i];
        CHECK(!install()&&!flush_refused_site);
        for (u32 j=0;j<2;++j) CHECK(same(sites[j],bytes[j],sizes[j]));
    }
    anchors();CHECK(install()&&enabled&&owner_snapshot_enabled);
    CHECK(*(u8*)(sites[0]+5)==0x90);
    for (u32 i=0;i<2;++i) {
        CHECK(*(u8*)sites[i]==0xe9);
        CHECK(get((void*)(sites[i]+1))+sites[i]+5==targets[i]);
        copy((void*)sites[i],bytes[i],sizes[i]);
    }
    owner_snapshot_requested=0;
}

static void actor_support_hook_test(void) {
    activation_mode="1";
    actor_support_requested=0;
    key_installed=0;anchors();
    copy((void*)ACTOR_SUPPORT_SITE,actor_support_bytes,sizeof(actor_support_bytes));
    CHECK(install()&&!actor_support_enabled);
    CHECK(same(ACTOR_SUPPORT_SITE,actor_support_bytes,sizeof(actor_support_bytes)));
    actor_support_requested=1;
    key_installed=0;anchors();
    *(u8*)ACTOR_SUPPORT_SITE=0xcc;
    CHECK(install()&&!actor_support_enabled&&*(u8*)ACTOR_SUPPORT_SITE==0xcc);

    key_installed=0;anchors();
    copy((void*)ACTOR_SUPPORT_SITE,actor_support_bytes,sizeof(actor_support_bytes));
    flush_refused_site=ACTOR_SUPPORT_SITE;
    CHECK(!install()&&!flush_refused_site);
    CHECK(same(ACTOR_SUPPORT_SITE,actor_support_bytes,sizeof(actor_support_bytes)));

    anchors();CHECK(install()&&enabled&&actor_support_enabled);
    CHECK(*(u8*)ACTOR_SUPPORT_SITE==0xe9);
    CHECK(get((void*)(ACTOR_SUPPORT_SITE+1))+ACTOR_SUPPORT_SITE+5==(u32)&actor_support_entry);
    copy((void*)ACTOR_SUPPORT_SITE,actor_support_bytes,sizeof(actor_support_bytes));
    actor_support_requested=0;
}

static void group_execution_hook_test(void) {
    const u32 sites[] = {KIND12_EXECUTION_SLOT, KIND13_EXECUTION_SLOT};
    const u8* bytes[] = {kind12_execution_bytes, kind13_execution_bytes};
    activation_mode="1";
    for (u32 i=0;i<2;++i) copy((void*)sites[i],bytes[i],4);
    group_execution_requested=0;
    key_installed=0;anchors();
    CHECK(install()&&!group_execution_enabled);
    for (u32 i=0;i<2;++i) CHECK(same(sites[i],bytes[i],4));
    group_execution_requested=1;
    for (u32 i=0;i<2;++i) {
        key_installed=0;anchors();
        put((void*)sites[i],0xcafebabe);
        CHECK(install()&&!group_execution_enabled&&get((void*)sites[i])==0xcafebabe);
        CHECK(same(sites[1-i],bytes[1-i],4));
        copy((void*)sites[i],bytes[i],4);
        key_installed=0;anchors();
        flush_refused_site=sites[i];
        CHECK(!install()&&!flush_refused_site);
        for (u32 j=0;j<2;++j) CHECK(same(sites[j],bytes[j],4));
    }
    anchors();CHECK(install()&&enabled&&group_execution_enabled);
    CHECK(get((void*)sites[0])==(u32)&kind12_execution_entry);
    CHECK(get((void*)sites[1])==(u32)&kind13_execution_entry);
    for (u32 i=0;i<2;++i) copy((void*)sites[i],bytes[i],4);
    group_execution_requested=0;
}

static void candidate_scoring_hook_test(void) {
    activation_mode="1";
    candidate_scoring_requested=1;
    for(u32 i=0;i<CANDIDATE_SCORING_SITES;++i)
        copy((void*)candidate_scoring_sites[i].address,candidate_scoring_sites[i].bytes,candidate_scoring_sites[i].size);
    for(u32 i=0;i<CANDIDATE_SCORING_SITES;++i){
        const u32 site=candidate_scoring_sites[i].address;
        key_installed=0;anchors();
        *(u8*)site=0xcc;
        CHECK(install()&&!candidate_scoring_enabled&&*(u8*)site==0xcc);
        copy((void*)site,candidate_scoring_sites[i].bytes,candidate_scoring_sites[i].size);
        for(u32 j=0;j<CANDIDATE_SCORING_SITES;++j)
            if(j!=i)CHECK(same(candidate_scoring_sites[j].address,candidate_scoring_sites[j].bytes,candidate_scoring_sites[j].size));

        key_installed=0;anchors();
        flush_refused_site=site;
        CHECK(!install()&&!flush_refused_site);
        for(u32 j=0;j<CANDIDATE_SCORING_SITES;++j)
            CHECK(same(candidate_scoring_sites[j].address,candidate_scoring_sites[j].bytes,candidate_scoring_sites[j].size));
    }
    anchors();CHECK(install()&&enabled&&candidate_scoring_enabled);
    for(u32 i=0;i<CANDIDATE_SCORING_SITES;++i){
        const u32 site=candidate_scoring_sites[i].address;
        CHECK(*(u8*)site==0xe9);
        CHECK(get((void*)(site+1))+site+5==(u32)candidate_scoring_sites[i].entry);
        copy((void*)site,candidate_scoring_sites[i].bytes,candidate_scoring_sites[i].size);
    }
    candidate_scoring_requested=0;
}

static void regional_threat_hook_test(void) {
    activation_mode="1";
    regional_threat_requested=1;
    for(u32 i=0;i<REGIONAL_THREAT_SITES;++i)
        copy((void*)regional_threat_sites[i].address,regional_threat_sites[i].bytes,regional_threat_sites[i].size);
    for(u32 i=0;i<REGIONAL_THREAT_SITES;++i){
        const u32 site=regional_threat_sites[i].address;
        key_installed=0;anchors();
        *(u8*)site=0xcc;
        CHECK(install()&&!regional_threat_enabled&&*(u8*)site==0xcc);
        copy((void*)site,regional_threat_sites[i].bytes,regional_threat_sites[i].size);
        for(u32 j=0;j<REGIONAL_THREAT_SITES;++j)
            if(j!=i)CHECK(same(regional_threat_sites[j].address,regional_threat_sites[j].bytes,regional_threat_sites[j].size));

        key_installed=0;anchors();
        flush_refused_site=site;
        CHECK(!install()&&!flush_refused_site);
        for(u32 j=0;j<REGIONAL_THREAT_SITES;++j)
            CHECK(same(regional_threat_sites[j].address,regional_threat_sites[j].bytes,regional_threat_sites[j].size));
    }
    anchors();CHECK(install()&&enabled&&regional_threat_enabled&&!owner_scheduler_enabled);
    for(u32 i=0;i<REGIONAL_THREAT_SITES;++i){
        const u32 site=regional_threat_sites[i].address;
        CHECK(*(u8*)site==0xe9);
        CHECK(get((void*)(site+1))+site+5==(u32)regional_threat_sites[i].entry);
        copy((void*)site,regional_threat_sites[i].bytes,regional_threat_sites[i].size);
    }
    regional_threat_requested=0;
}

static void wizard_execution_hook_test(void) {
    activation_mode="1";
    wizard_execution_requested=1;
    for(u32 i=0;i<WIZARD_EXECUTION_SITES;++i)
        copy((void*)wizard_execution_sites[i].address,wizard_execution_sites[i].bytes,wizard_execution_sites[i].size);
    for(u32 i=0;i<WIZARD_EXECUTION_SITES;++i){
        const u32 site=wizard_execution_sites[i].address;
        key_installed=0;anchors();
        *(u8*)site=0xcc;
        CHECK(install()&&!wizard_execution_enabled&&*(u8*)site==0xcc);
        copy((void*)site,wizard_execution_sites[i].bytes,wizard_execution_sites[i].size);
        for(u32 j=0;j<WIZARD_EXECUTION_SITES;++j)
            if(j!=i)CHECK(same(wizard_execution_sites[j].address,wizard_execution_sites[j].bytes,wizard_execution_sites[j].size));

        key_installed=0;anchors();
        flush_refused_site=site;
        CHECK(!install()&&!flush_refused_site);
        for(u32 j=0;j<WIZARD_EXECUTION_SITES;++j)
            CHECK(same(wizard_execution_sites[j].address,wizard_execution_sites[j].bytes,wizard_execution_sites[j].size));
    }
    anchors();CHECK(install()&&enabled&&wizard_execution_enabled&&!spell_readiness_enabled);
    for(u32 i=0;i<WIZARD_EXECUTION_SITES;++i){
        const u32 site=wizard_execution_sites[i].address;
        CHECK(*(u8*)site==0xe9);
        CHECK(get((void*)(site+1))+site+5==(u32)wizard_execution_sites[i].entry);
        copy((void*)site,wizard_execution_sites[i].bytes,wizard_execution_sites[i].size);
    }
    wizard_execution_requested=0;
}

static void general_candidates_hook_test(void) {
    activation_mode="1";
    general_candidates_requested=1;
    for(u32 i=0;i<GENERAL_CANDIDATE_SITES;++i)
        copy((void*)general_candidate_sites[i].address,general_candidate_sites[i].bytes,general_candidate_sites[i].size);

    for(u32 i=0;i<GENERAL_CANDIDATE_SITES;++i){
        const u32 site=general_candidate_sites[i].address;
        key_installed=0;anchors();
        *(u8*)site=0xcc;
        CHECK(install()&&!general_candidates_enabled&&*(u8*)site==0xcc);
        copy((void*)site,general_candidate_sites[i].bytes,general_candidate_sites[i].size);

        key_installed=0;anchors();
        flush_refused_site=site;
        CHECK(!install()&&!flush_refused_site);
        for(u32 j=0;j<GENERAL_CANDIDATE_SITES;++j)
            CHECK(same(general_candidate_sites[j].address,general_candidate_sites[j].bytes,general_candidate_sites[j].size));
    }
    anchors();CHECK(install()&&enabled&&general_candidates_enabled);
    for(u32 i=0;i<GENERAL_CANDIDATE_SITES;++i){
        const u32 site=general_candidate_sites[i].address;
        CHECK(*(u8*)site==0xe9);
        CHECK(get((void*)(site+1))+site+5==(u32)general_candidate_sites[i].entry);
        copy((void*)site,general_candidate_sites[i].bytes,general_candidate_sites[i].size);
    }
    general_candidates_requested=0;
}

static void wizard_features_hook_test(void) {
    activation_mode="1";
    for(u32 i=0;i<WIZARD_FEATURE_SITES;++i)
        copy((void*)wizard_feature_sites[i].address,wizard_feature_sites[i].bytes,wizard_feature_sites[i].size);

    for(u32 i=0;i<WIZARD_FEATURE_SITES;++i){
        const u32 site=wizard_feature_sites[i].address;
        wizard_features_requested=1u<<i;
        key_installed=0;anchors();
        *(u8*)site=0xcc;
        CHECK(install()&&!wizard_features_enabled[i]&&*(u8*)site==0xcc);
        copy((void*)site,wizard_feature_sites[i].bytes,wizard_feature_sites[i].size);

        key_installed=0;anchors();
        CHECK(install()&&enabled&&wizard_features_enabled[i]&&!wizard_features_enabled[1-i]);
        CHECK(*(u8*)site==0xe9);
        CHECK(get((void*)(site+1))+site+5==(u32)wizard_feature_sites[i].entry);
        copy((void*)site,wizard_feature_sites[i].bytes,wizard_feature_sites[i].size);
    }

    wizard_features_requested=3;
    for(u32 i=0;i<WIZARD_FEATURE_SITES;++i){
        key_installed=0;anchors();
        flush_refused_site=wizard_feature_sites[i].address;
        CHECK(!install()&&!flush_refused_site);
        for(u32 j=0;j<WIZARD_FEATURE_SITES;++j)
            CHECK(same(wizard_feature_sites[j].address,wizard_feature_sites[j].bytes,wizard_feature_sites[j].size));
    }
    wizard_features_requested=0;
}

static void formation_hook_test(void) {
    activation_mode="1";
    formation_requested=1;
    key_installed=0;anchors();
    *(u8*)FRIENDLY_FORMATION_SITE=0xcc;
    CHECK(install()&&!friendly_formation_enabled&&*(u8*)FRIENDLY_FORMATION_SITE==0xcc);

    key_installed=0;anchors();
    copy((void*)FRIENDLY_FORMATION_SITE,friendly_formation_bytes,sizeof(friendly_formation_bytes));
    flush_refused_site=FRIENDLY_FORMATION_SITE;
    CHECK(!install()&&!flush_refused_site);
    CHECK(same(FRIENDLY_FORMATION_SITE,friendly_formation_bytes,sizeof(friendly_formation_bytes)));

    anchors();CHECK(install()&&enabled&&friendly_formation_enabled);
    CHECK(*(u8*)FRIENDLY_FORMATION_SITE==0xe9);
    CHECK(get((void*)(FRIENDLY_FORMATION_SITE+1))+FRIENDLY_FORMATION_SITE+5==(u32)&friendly_formation_entry);
    copy((void*)FRIENDLY_FORMATION_SITE,friendly_formation_bytes,sizeof(friendly_formation_bytes));
    formation_requested=0;
}

static void owner_task_hook_test(void) {
    activation_mode="1";
    owner_task_requested=1;
    key_installed=0;anchors();
    *(u8*)OWNER_TASK_CALL=0xcc;
    CHECK(install()&&!owner_task_enabled&&*(u8*)OWNER_TASK_CALL==0xcc);

    const u32 sites[]={OWNER_TASK_CALL,OWNER_TASK_SPLIT_CALL,OWNER_TASK_MERGE_CALL};
    const u8* bytes[]={owner_task_call_bytes,owner_task_split_call_bytes,owner_task_merge_call_bytes};
    for(u32 i=0;i<3;++i)copy((void*)sites[i],bytes[i],5);
    for(u32 i=0;i<3;++i){
        key_installed=0;anchors();
        flush_refused_site=sites[i];
        CHECK(!install()&&!flush_refused_site);
        for(u32 j=0;j<3;++j)CHECK(same(sites[j],bytes[j],5));
    }

    *(u8*)OWNER_TASK_MERGE_CALL=0xcc;
    anchors();CHECK(install()&&enabled&&owner_task_enabled&&owner_task_split_enabled);
    CHECK(!owner_task_merge_enabled&&*(u8*)OWNER_TASK_MERGE_CALL==0xcc);
    for(u32 i=0;i<3;++i)copy((void*)sites[i],bytes[i],5);
    key_installed=0;anchors();
    CHECK(install()&&enabled&&owner_task_enabled&&owner_task_split_enabled&&owner_task_merge_enabled);
    for(u32 i=0;i<3;++i)CHECK(get((void*)(sites[i]+1))+sites[i]+5==(u32)&owner_task_entry);

    u8* brain=(void*)0x740000;
    u8* source=(void*)0x760000;
    put((void*)0x689920,5);put(source+0x35,(u32)actor(2));
    put(source+0x89,3);put(actor(2)+0x174,4);put(actor(2)+0xe4,10);
    put((void*)0x644520,0);put((void*)0x6e1f64,0);
    brain[TASK_RESET]=1;
    unsigned short saved, admitted=0x023f, refused=0x037f;
    __asm__ volatile("fnstcw %0\n\tfldcw %1" : "=m"(saved) : "m"(admitted));
    CHECK(owner_task_admitted(brain,source));
    *(u8*)(0x643a80+0x18+4)=1;
    CHECK(!owner_task_admitted(brain,source));
    *(u8*)(0x643a80+0x18+4)=0;
    put((void*)0x6e1f64,1);CHECK(!owner_task_admitted(brain,source));
    put((void*)0x6e1f64,0);
    __asm__ volatile("fldcw %0" : : "m"(refused));
    CHECK(!owner_task_admitted(brain,source));
    __asm__ volatile("fldcw %0" : : "m"(saved));
}
#ifndef MNM_RTS_TEST_MAIN
#define MNM_RTS_TEST_MAIN main
#endif
int MNM_RTS_TEST_MAIN(void){
    CHECK(mmap((void*)0x400000,0x400000,PROT_READ|PROT_WRITE|PROT_EXEC,
               MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED_NOREPLACE,-1,0)==(void*)0x400000);
    anchors();*(u8*)0x4d4d60=0xcc;CHECK(!install());CHECK(get((void*)0x5c5dec)==0x46c070);
    anchors();protect_calls=0;deny_protect=2;CHECK(!install());
    CHECK(get((void*)0x5c5dec)==0x46c070&&get((void*)0x5c6a54)==0x4fdad0);
    anchors();protect_calls=deny_protect=0;CHECK(install()&&enabled);
    CHECK(get((void*)0x5c5dec)==(u32)&RtsControlsWorldKeyV1&&get((void*)0x5c6a54)==(u32)&mouse);
    jump_peer(0x46c070,&fallback);jump_peer(0x4fdad0,&mouse_peer);
    jump_peer(0x5073d0,&select_peer);jump_peer(0x5074f0,&deselect_peer);
    jump_peer(0x4f7ae0,&focus_peer);jump_peer(0x4f7a20,&position_peer);
    jump_peer(0x4f80f0,&project_peer);
    jump_peer(0x4d4d60,&spell_peer);jump_peer(0x537bd0,&command_peer);
    const u8 reset_tail[]={0x83,0xc4,8,0xb8,0x34,0x12,0,0,0xc2,4,0};memcpy((void*)0x5060a7,reset_tail,sizeof(reset_tail));
    put((void*)0x6f34e0,0x6cbb78);put((void*)0x6cbb7c,2);put((void*)0x689920,5);
    put((void*)0x5c5290,(u32)&polling);put((void*)0x6def58,0x720000);
    put((void*)0x6def5c,6);put((void*)0x6df180,6);
    /* The exported peer is observational, including before owner adoption and
     * reset-counter initialization. Refusal never changes caller output. */
    u32 identity[MNM_RTS_IDENTITY_WORDS],saved_counters[256];
    memcpy(saved_counters,generations,sizeof(generations));
    u32 saved_session=session,saved_owner=owner_thread,saved_pool=last_pool,saved_tick=last_tick;
    error_value=0x123456;
    CHECK(RtsIdentityObservationV1(identity,sizeof(identity))==sizeof(identity));
    CHECK(identity[0]==MNM_RTS_IDENTITY_MAGIC0&&identity[1]==MNM_RTS_IDENTITY_MAGIC1&&identity[2]==1&&identity[3]==sizeof(identity));
    CHECK(identity[4]==1&&identity[5]==session&&identity[6]==saved_owner&&identity[7]==0x720000&&identity[9]==6&&identity[10]==6);
    for(unsigned i=11;i<16;++i)CHECK(identity[i]==0);
    CHECK(!memcmp(identity+16,generations,sizeof(generations))&&!memcmp(saved_counters,generations,sizeof(generations)));
    CHECK(owner_thread==saved_owner&&last_pool==saved_pool&&last_tick==saved_tick&&session==saved_session&&error_value==0x123456);
    CHECK(!RtsIdentityObservationV1(identity,sizeof(identity)-4)&&!RtsIdentityObservationV1(0,sizeof(identity)));
    owner_thread=thread_id+1;CHECK(!RtsIdentityObservationV1(identity,sizeof(identity)));owner_thread=saved_owner;
    put((void*)0x6def5c,257);CHECK(!RtsIdentityObservationV1(identity,sizeof(identity)));put((void*)0x6def5c,6);
    CHECK(error_value==0x123456);
    put((void*)0x689955,0x770000);put((void*)0x770004,16);put((void*)0x770008,16);put((void*)0x77000c,4);
    put((void*)0x6c5494,16);put((void*)0x6c5498,16);
    for(unsigned i=0;i<6;++i){
        u8* p=actor(i);put(p,i);put(p+4,1);put(p+0xe4,100);put(p+0xa8,i?14:0);
        put(p+0x8e9,UINT32_MAX);put(p+0x906,UINT32_MAX);put(p+0x5ec,1);
        u32 list=0x760000+i*64;put(p+0x8f9,list);put((void*)(list+4),list+16);put((void*)(list+16),list+16);
        put(p+0xac,0x761000);
    }
    put(actor(3)+0x174,1);put(actor(4)+0x906,0);put(actor(5)+0xe4,0);
    CHECK(press(112,0,0)==0&&get(actor(0)+0x68)==1&&error_value==0x77);
    clock_value=100;CHECK(press(112,0,1)==0&&focus_count==0);
    CHECK(press(112,0,0)==0&&focus_count==1&&last_focus==0);
    CHECK(press(113,0,0)==0&&get(actor(1)+0x68)==1);
    CHECK(press(113,1,0)==0&&get(actor(1)+0x68)&&get(actor(2)+0x68)&&!get(actor(4)+0x68));
    CHECK(press(49,1,0)==0&&get(actor(1)+0x8e9)==1&&get(actor(2)+0x8e9)==1);
    put(actor(2)+0x68,0);CHECK(press(49,3,0)==0&&get(actor(1)+0x8e9)==UINT32_MAX&&get(actor(2)+0x8e9)==1);
    CHECK(press(49,0,0)==0&&get(actor(2)+0x68));clock_value=200;
    CHECK(press(49,0,0)==0&&last_focus==2);
    CHECK(press(115,0,0)==0&&last_focus==2&&error_value==0x77);
    u32 old_group=get(actor(2)+0x8e9);thread_id=2;
    CHECK(press(50,2,0)==777&&get(actor(2)+0x8e9)==old_group);thread_id=1;
    unsigned old_fallback=fallback_count;put((void*)0x6c4634,1);
    CHECK(press(112,0,0)==777&&fallback_count==old_fallback+1);put((void*)0x6c4634,0);
    CHECK(press(81,0,0)==777&&last_key[0]==123&&last_key[1]==0x100&&last_key[2]==81&&error_value==0x88);
    put((void*)(0x6a2dd0+0x1518),2);put((void*)(0x6a2dd0+0x18ec),(u32)actor(0));
    put((void*)(0x6a2dd0+0x1908),UINT32_MAX);
    CHECK(press(81,4,0)==0&&spell_count==1);
    CHECK(press(81,4,0)==0&&spell_count==1); /* already targeted */
    CHECK(press(87,4,1)==0&&spell_count==1);
    CHECK(press(87,4,0)==0&&spell_count==2);
    put((void*)(0x6a2dd0+0xc6+0x1b5),1);
    CHECK(press(87,4,0)==777&&spell_count==2); /* inventory item is not a spell */
    put((void*)(0x689930+0x39),5);put((void*)(0x689930+0x3d),7);
    CHECK(press(116,2,0)==0&&camera_saved[0]);put((void*)(0x689930+0x39),1);
    CHECK(press(116,4,0)==0&&get((void*)(0x689930+0x39))==5);
    unsigned generation=generations[2];CHECK(((ResetFn)0x5060a0)(actor(2),2)==0x1234);
    CHECK(generations[2]==generation+1);
    ((ResetFn)0x5060a0)(actor(0),0);CHECK(!camera_saved[0]);
    u32 session_before=session;put((void*)0x6c4830,10);CHECK(capture());put((void*)0x6c4830,1);
    CHECK(capture()&&session!=session_before);
    put((void*)(0x6a2898+0x28),1);put((void*)(0x6a2898+0x30),1);put((void*)(0x6a2898+0x34),1);
    put((void*)(0x6a2898+0x24),0x775000);put((void*)0x775000,0x776000);
    put((void*)0x775004,4096);put((void*)0x775008,0x777000);put((void*)0x77500c,0);
    put(actor(2)+8,4);put(actor(2)+12,8);put(actor(2)+16,1);
    CHECK(press(83,0,0)==0&&command_count==1&&get(last_command+4)==5&&get(last_command+8)==21);
    CHECK(last_command[12]==2&&last_command[13]==4&&last_command[15]==8&&last_command[17]==1);
    put((void*)0x775004,0);CHECK(press(83,0,0)==777&&command_count==1);
    MouseFn callback=(MouseFn)get((void*)0x5c6a54);
    CHECK(callback((void*)0x689930,1,2,3,4,5,6,7,8,0,1,0)==99&&last_mouse[8]==1);
    CHECK(callback((void*)0x689930,4,2,3,4,5,6,7,8,0,1,0)==99&&last_mouse[8]==0);
    CHECK(last_mouse[0]==4&&last_mouse[1]==2&&last_mouse[9]==1&&mouse_count==2);
    /* Callback-time screen filter, timed press/release pairs and exact actor
     * identity. Existing selection's first actor and team do not seed type. */
    put((void*)(0x689930+0x11),0);put((void*)(0x689930+0x15),0);
    put((void*)(0x689930+0x19),800);put((void*)(0x689930+0x1d),500);
    put((void*)(0x689930+0x51),800);put((void*)(0x689930+0x55),500);
    put((void*)(0x689930+0x91),100);put((void*)(0x689930+0x95),100);
    put((void*)0x6a5134,2);put((void*)0x656600,(u32)actor(1));
    put((void*)0x6903e8,1);
    for(unsigned i=0;i<6;++i){put(actor(i)+20,100+i*20);put(actor(i)+24,100);put(actor(i)+0x68,i==0);}
    put(actor(2)+20,800); /* Half-open right edge is offscreen. */
    put(actor(4)+20,799);put(actor(4)+24,499);
    put(actor(1)+0x8e9,2);put(actor(4)+0x8e9,7);
    clock_value=1000;
    CHECK(callback((void*)0x689930,1,100,100,0,0,0,0,0,0,0,0)==99&&click_valid);
    CHECK(last_mouse[0]==1&&get((void*)0x6df17c)==1);
    callback((void*)0x689930,2,100,100,0,0,0,0,0,0,0,0);
    clock_value=1200;
    CHECK(callback((void*)0x689930,1,100,100,0,0,0,0,0,0,0,0)==99&&last_mouse[0]==0);
    CHECK(get(actor(1)+0x68)&&get(actor(4)+0x68)&&!get(actor(2)+0x68)&&!get(actor(0)+0x68));
    CHECK(get(actor(1)+0x8e9)==2&&get(actor(4)+0x8e9)==7&&project_count==4);
    /* Without release, on stale picking, or during casting, don't type-select. */
    clock_value=1400;callback((void*)0x689930,1,100,100,0,0,0,0,0,0,0,0);
    clock_value=1500;callback((void*)0x689930,1,100,100,0,0,0,0,0,0,0,0);
    CHECK(last_mouse[0]==1&&project_count==4);
    callback((void*)0x689930,2,100,100,0,0,0,0,0,0,0,0);
    callback((void*)0x689930,0x10,110,100,0,0,0,0,0,0,0,0); /* drag */
    CHECK(!click_valid);
    callback((void*)0x689930,1,100,100,0,0,0,0,0,0,0,0);
    callback((void*)0x689930,2,100,100,0,0,0,0,0,0,0,0);
    put((void*)(0x689930+0x31),1); /* rotation between clicks */
    callback((void*)0x689930,1,100,100,0,0,0,0,0,0,0,0);
    CHECK(last_mouse[0]==1&&project_count==4);
    callback((void*)0x689930,2,100,100,0,0,0,0,0,0,0,0);
    put((void*)0x656600,(u32)actor(4)); /* different actor of same type */
    callback((void*)0x689930,1,100,100,0,0,0,0,0,0,0,0);
    CHECK(last_mouse[0]==1&&project_count==4);
    callback((void*)0x689930,2,100,100,0,0,0,0,0,0,0,0);
    clock_value+=401;callback((void*)0x689930,1,100,100,0,0,0,0,0,0,0,0);
    CHECK(last_mouse[0]==1&&project_count==4); /* timeout */
    callback((void*)0x689930,0x40,100,100,0,0,0,0,0,0,0,0);CHECK(!click_valid);
    callback((void*)0x689930,1,101,100,0,0,0,0,0,0,0,0);CHECK(!click_valid); /* stale hit point */
    put((void*)0x6903e8,2);
    callback((void*)0x689930,1,100,100,0,0,0,0,0,0,1,0);
    CHECK(last_mouse[8]==0&&last_mouse[9]==1&&!click_valid); /* spell modifier */
    put((void*)0x6903e8,1);
    callback((void*)0x689930,5,100,100,0,0,0,0,0,0,1,0);
    CHECK(last_mouse[8]==0&&last_mouse[0]==5); /* simultaneous force attack */
    selection_only=1;CHECK(press(112,0,0)==777);selection_only=0;
    put((void*)0x689920,3);CHECK(callback((void*)0x689930,1,2,3,4,5,6,7,8,0,1,0)==99&&last_mouse[8]==0);
#ifdef MNM_RTS_ORIGINAL_SELECTION
    original_selection();
#endif
    key_installed=0;activation_mode="selection";anchors();protect_calls=deny_protect=0;
    put((void*)0x5c5dec,(u32)&menu_key_callback);
    CHECK(!install()); /* Unknown callback refuses. */
    menu_key_peer=(void*)&menu_key_callback;
    put((void*)0x5c6a54,(u32)&mouse_peer);
    CHECK(!install()&&get((void*)0x5c6a54)==(u32)&mouse_peer);
    menu_mouse_peer=(void*)&mouse_peer;
    CHECK(install()&&enabled&&selection_only);
    unsigned mouse_before=mouse_count;
    CHECK(callback((void*)0x689930,0x10,2,3,4,5,6,7,8,0,1,0)==99);
    CHECK(mouse_count==mouse_before+1&&last_mouse[0]==0x10&&last_mouse[9]==1&&error_value==0x88);
    unsigned peer_before=menu_key_calls;
    CHECK(press(123,0,0)==777&&menu_key_calls==peer_before+1&&error_value==0x88);
    CHECK(!install()); /* Reinitialization cannot create a callback cycle. */
    jump_peer(0x46c070,&fallback);CHECK(press(112,0,0)==777);
    activation_mode="bad";CHECK(!install());
    proposals_hook_test();
    formation_hook_test();
    general_evaluator_hook_test();
    wizard_availability_hook_test();
    summon_candidate_hook_test();
    task_valuation_hook_test();
    group_execution_hook_test();
    actor_support_hook_test();
    owner_snapshot_hook_test();
    wizard_features_hook_test();
    general_candidates_hook_test();
    wizard_execution_hook_test();
    regional_threat_hook_test();
    candidate_scoring_hook_test();
    owner_task_hook_test();
#ifdef MNM_RTS_ORIGINAL_SELECTION
    printf("{\"success\":true,\"checks\":%u,\"scope\":\"original Region/projection with explicit service peers; no live game\"}\n",checks);
#else
    printf("{\"success\":true,\"checks\":%u,\"scope\":\"synthetic adapter only\"}\n",checks);
#endif
    return 0;
}
