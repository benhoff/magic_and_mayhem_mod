#include "decisions.h"
static MnmDecisionState combat_decision_state;
static HANDLE combat_decision_file;
static unsigned combat_decision_failed;
static void (*combat_decision_route_request)(const unsigned*);
static void (*combat_decision_lower_observe)(unsigned,const unsigned*);
unsigned combat_decision_request_target=0x5128a0,combat_decision_request_continue=0x51a042;
unsigned combat_decision_reset_target=0x50ab30,combat_decision_reset_continue=0x51a571;
extern void combat_decision_request_entry(void),combat_decision_request_leave(void),combat_decision_reset_entry(void),combat_decision_reset_leave(void);
void combat_decision_observe(unsigned kind,const unsigned* registers){
    if((!combat_decision_file||!combat_decision_state.phase)&&!combat_decision_lower_observe&&
       (kind!=1||!combat_decision_route_request))return;
    u32 error=GetLastError();
    if(kind==1&&combat_decision_route_request)combat_decision_route_request(registers);
    if(combat_decision_lower_observe)combat_decision_lower_observe(kind,registers);
    if(combat_decision_file&&combat_decision_state.phase)mnm_decision_observe(&combat_decision_state,combat_trace_read,0,GetCurrentThreadId(),kind,registers);
    SetLastError(error);
}
static void combat_decisions_close(unsigned reason){
    combat_decision_state.phase=0;
    if(!combat_decision_file)return;
    unsigned footer[16]={3,combat_decision_state.total,combat_decision_state.world,reason,
        combat_decision_state.overflow,combat_decision_state.errors,combat_decision_state.foreign,
        combat_decision_failed,combat_decision_state.skipped,0,0,0,0,0,0,0};
    combat_discovery_write(&combat_decision_file,footer,16);
    if(combat_decision_file){CloseHandle(combat_decision_file);combat_decision_file=0;}
}
static int combat_decisions_open(void){
    char path[2048];unsigned n=GetEnvironmentVariableA("MNM_COMBAT_DECISIONS",path,sizeof(path));
    if(!n&&!combat_decision_route_request)return 1;if(n>=sizeof(path))return 0;
    const unsigned count=n?4:1;
    const unsigned sites[]={MNM_DECISION_REQUEST_SITE,0x51a03d,MNM_DECISION_RESET_SITE,0x51a400};
    const unsigned targets[]={(unsigned)&combat_decision_request_entry,(unsigned)&combat_decision_request_leave,(unsigned)&combat_decision_reset_entry,(unsigned)&combat_decision_reset_leave};
    const unsigned char expected[4][5]={{0xe8,0x63,0x88,0xff,0xff},{0x33,0xc9,0x83,0xf8,0x02},{0xe8,0x30,0x07,0xff,0xff},{0xe9,0x6c,0x01,0,0}};
    for(unsigned i=0;i<count;++i)if(!readable((void*)sites[i],5)||!equal((void*)sites[i],expected[i],5))return 0;
    if(n){
        combat_decision_file=CreateFileA(path,0x40000000,1,0,1,0x80,0);
        if(combat_decision_file==(HANDLE)-1){combat_decision_file=0;return 0;}
        const unsigned header[16]={0x434d4e4d,0x31305244,1,128,16384,1024,0x40209ca7,MNM_DECISION_REQUEST_SITE,MNM_DECISION_RESET_SITE,0x5128a0,0x50ab30,0x51a03d,0x51a400,0x51a042,0x51a571,0};
        if(!combat_discovery_write(&combat_decision_file,header,16))return 0;
    }
    /* All four spans belong to one original4KiB code page. Acquire/restore its
     * protection once: sequential per-site restoration would retain RWX. */
    unsigned old,restore;
    if(!VirtualProtect((void*)0x51a000,0x1000,0x40,&old)){combat_decision_failed=1;combat_decisions_close(3);return 0;}
    for(unsigned i=0;i<count;++i){
        *(unsigned char*)sites[i]=(i==0||i==2)?0xe8:0xe9;
        put((void*)(sites[i]+1),targets[i]-sites[i]-5);
    }
    int ok=FlushInstructionCache(GetCurrentProcess(),(void*)0x51a000,0x1000)!=0;
    if(!ok){
        for(unsigned i=0;i<count;++i)copy((void*)sites[i],expected[i],5);
        FlushInstructionCache(GetCurrentProcess(),(void*)0x51a000,0x1000);
    }
    if(!VirtualProtect((void*)0x51a000,0x1000,old,&restore))ok=0;
    if(!ok){combat_decision_failed=1;combat_decisions_close(3);}return ok;
}
static void combat_decisions_begin(void* object){
    if(!combat_decision_file||!combat_trace_file||!combat_capture_state.started||combat_capture_state.frames>=512)return;
    u32 error=GetLastError();
    if(object==(void*)0x6cbb78&&readable(object,8)&&get(object)==0x5c5dd8&&get((u8*)object+4)==2&&
       get((void*)0x6f34e0)==(u32)object&&!get((void*)0x68991c)&&!get((void*)0x6c4634)&&!*(u8*)0x6c4859)
        mnm_decision_begin(&combat_decision_state,combat_trace_read,0,GetCurrentThreadId(),combat_capture_state.epoch,combat_capture_state.frames);
    SetLastError(error);
}
static void combat_decisions_end(unsigned post_sequence){
    if(!combat_decision_file||!combat_decision_state.phase)return;
    u32 error=GetLastError();
    mnm_decision_end(&combat_decision_state,combat_trace_read,0,post_sequence);
    if(combat_decision_state.count&&!combat_discovery_write(&combat_decision_file,combat_decision_state.records[0],combat_decision_state.count*128))combat_decision_failed=1;
    combat_decision_state.count=0;
    if(combat_decision_state.errors||combat_decision_state.overflow||combat_decision_state.foreign||combat_decision_failed)combat_decisions_close(3);
    SetLastError(error);
}
