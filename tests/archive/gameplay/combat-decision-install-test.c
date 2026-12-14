#include "rts-controls-freestanding32.h"
#include "../runtime/combat-observe/capture.h"
typedef unsigned char u8;typedef unsigned u32;typedef void* HANDLE;
#define WIN __attribute__((stdcall))
static unsigned enabled=1,fail_mode,protects,flushes,opens,writes,closes,protection=0x20,error_code=91;
static int readable(const void* p,unsigned n){return (unsigned)p>=0x51a000&&(unsigned)p+n<=0x51b000&&fail_mode!=8;}
static int equal(const void* a,const void* b,unsigned n){return !memcmp(a,b,n);}
static void copy(void* a,const void* b,unsigned n){memcpy(a,b,n);}
static void put(void* p,unsigned v){memcpy(p,&v,4);}
static unsigned get(const void* p){unsigned v;memcpy(&v,p,4);return v;}
static unsigned GetLastError(void){return error_code;}
static void SetLastError(unsigned n){error_code=n;}
static unsigned GetCurrentThreadId(void){return 7;}
static unsigned GetEnvironmentVariableA(const char* key,char* out,unsigned n){(void)key;if(!enabled)return 0;assert(n>7);memcpy(out,"fixture",8);return 7;}
static HANDLE CreateFileA(const char* path,unsigned a,unsigned b,void* c,unsigned d,unsigned e,HANDLE f){(void)path;(void)a;(void)b;(void)c;(void)d;(void)e;(void)f;++opens;return fail_mode==3?(HANDLE)-1:(HANDLE)1;}
static int CloseHandle(HANDLE h){assert(h==(HANDLE)1);++closes;return 1;}
static HANDLE GetCurrentProcess(void){return (HANDLE)2;}
static int VirtualProtect(void* at,unsigned bytes,unsigned mode,unsigned* old){
    assert((unsigned)at==0x51a000&&bytes==0x1000);++protects;
    if((fail_mode==4&&protects==1)||(fail_mode==6&&protects==2))return 0;
    *old=protection;protection=mode;return 1;
}
static int FlushInstructionCache(HANDLE h,const void* at,unsigned n){assert(h==(HANDLE)2&&(unsigned)at==0x51a000&&n==0x1000);++flushes;return fail_mode!=5;}
static int combat_discovery_write(HANDLE* h,const unsigned* words,unsigned count){
    if(!*h)return 0;assert(count==16);++writes;
    if(fail_mode==7){CloseHandle(*h);*h=0;return 0;}
    assert(words[0]==0x434d4e4d||words[0]==3);return 1;
}
static MnmCombatCapture combat_capture_state;static HANDLE combat_trace_file;
static int combat_trace_read(void* context,unsigned at,void* out,unsigned n){(void)context;(void)at;(void)out;(void)n;return 0;}
#include "../runtime/combat-observe/decisions_adapter.h"
void combat_decision_request_entry(void){}void combat_decision_request_leave(void){}
void combat_decision_reset_entry(void){}void combat_decision_reset_leave(void){}
void combat_decision_failure(void){}
static int route_request(const unsigned* registers){return registers[2]==3;}
static int route_recover(const unsigned* registers){return registers[2]==7;}
static const unsigned char failure_branch[]={0x0f,0x85,0x93,0x03,0,0};
static const unsigned char wait_end[]={
    0x8b,0x85,0x88,0x06,0,0,0xc7,0x85,0x94,0x06,0,0,0,0,0,0,
    0x85,0xc0,0x74,0x27,0x8b,0x4c,0x24,0x30,0x3b,0xc8,0x74,0x05,
    0x83,0xf9,0x02,0x75,0x1a,0xc7,0x85,0x6c,0x06,0,0,0x0a,0,0,0,
    0x33,0xc0,0x5f,0x5e,0x5d,0x5b,0x83,0xc4,0x6c,0xc3
};

static const unsigned sites[]={0x51a038,0x51a03d,0x51a3fb,0x51a400};
static const unsigned char original[4][5]={{0xe8,0x63,0x88,0xff,0xff},{0x33,0xc9,0x83,0xf8,2},{0xe8,0x30,7,0xff,0xff},{0xe9,0x6c,1,0,0}};
static unsigned checks;
#define CHECK(x) do{++checks;assert(x);}while(0)
static void setup(unsigned fail){
    enabled=1;fail_mode=fail;protects=flushes=opens=writes=closes=0;protection=0x20;combat_decision_file=0;combat_decision_failed=0;
    combat_decision_route_request=0;combat_decision_route_recover=0;
    for(unsigned i=0;i<4;++i)memcpy((void*)sites[i],original[i],5);
    memcpy((void*)0x51a060,failure_branch,sizeof(failure_branch));
    memcpy((void*)0x51a571,wait_end,sizeof(wait_end));
}
static void unchanged(void){for(unsigned i=0;i<4;++i)CHECK(!memcmp((void*)sites[i],original[i],5));}
int main(void){
    CHECK(mmap((void*)0x51a000,4096,7,MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED_NOREPLACE,-1,0)==(void*)0x51a000);
    setup(0);CHECK(combat_decisions_open());CHECK(protects==2&&flushes==1&&protection==0x20);CHECK(opens==1&&writes==1);
    unsigned destinations[]={(unsigned)&combat_decision_request_entry,(unsigned)&combat_decision_request_leave,(unsigned)&combat_decision_reset_entry,(unsigned)&combat_decision_reset_leave};
    for(unsigned i=0;i<4;++i){CHECK(*(u8*)sites[i]==((i==0||i==2)?0xe8:0xe9));CHECK(sites[i]+5+get((void*)(sites[i]+1))==destinations[i]);}
    combat_decisions_close(2);CHECK(closes==1);
    setup(0);enabled=0;CHECK(combat_decisions_open()&&opens==0&&protects==0);unchanged();
    setup(1);*(u8*)sites[1]=0x90;CHECK(!combat_decisions_open()&&protects==0&&opens==0);
    setup(2);*(u8*)sites[0]=0xe9;CHECK(!combat_decisions_open()&&protects==0&&opens==0);
    for(unsigned failure=3;failure<=8;++failure){
        setup(failure);CHECK(!combat_decisions_open());CHECK(!combat_decision_file);
        if(failure!=6)unchanged();
        if(failure==5)CHECK(protects==2&&flushes==2&&protection==0x20);
        if(failure==6)CHECK(combat_decision_failed&&protects==2);
        if(failure==7||failure==8)CHECK(protects==0);
    }
    setup(0);enabled=0;
    combat_decision_route_request=route_request;
    CHECK(combat_decisions_open()&&*(u8*)0x51a038==0xe8&&opens==0);
    CHECK(!memcmp((void*)0x51a060,failure_branch,sizeof(failure_branch)));
    setup(0);enabled=0;
    combat_decision_route_request=route_request;combat_decision_route_recover=route_recover;
    CHECK(combat_decisions_open()&&opens==0);
    CHECK(*(u8*)0x51a060==0xe9&&*(u8*)0x51a065==0x90&&
          0x51a065+get((void*)0x51a061)==(unsigned)&combat_decision_failure);
    unsigned registers[8]={0,0,7};
    CHECK(combat_decision_recover(registers)&&GetLastError()==91);
    registers[7]=1;CHECK(!combat_decision_recover(registers));
    registers[2]=3;
    CHECK(combat_decision_observe(1,registers)&&GetLastError()==91);
    CHECK(!combat_decision_observe(2,registers)&&GetLastError()==91);
    setup(0);
    combat_decision_route_request=route_request;combat_decision_route_recover=route_recover;
    *(u8*)0x51a593=0x90;
    CHECK(!combat_decisions_open()&&protects==0&&opens==0);unchanged();
    setup(0);
    combat_decision_route_request=route_request;combat_decision_route_recover=route_recover;
    *(u8*)0x51a065=1;
    CHECK(!combat_decisions_open()&&protects==0&&opens==0);unchanged();
    setup(5);
    combat_decision_route_request=route_request;combat_decision_route_recover=route_recover;
    CHECK(!combat_decisions_open());unchanged();
    CHECK(!memcmp((void*)0x51a060,failure_branch,sizeof(failure_branch)));
    printf("{\"success\":true,\"checks\":%u,\"original_game_executed\":false}\n",checks);return 0;
}
