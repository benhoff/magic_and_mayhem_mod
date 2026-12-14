#include "rts-controls-freestanding32.h"
#include "../runtime/combat-observe/capture.h"
typedef unsigned char u8;typedef unsigned u32;typedef void* HANDLE;
static unsigned enabled=1,fail_protect,fail_flush,fail_open,fail_write,missing_world,fail_read,protects,flushes,opens,writes,closes,error_code=91;
static const unsigned pages[3]={0x512000,0x513000,0x54b000};static unsigned protection[3];
static int readable(const void* p,unsigned n){unsigned a=(unsigned)p;for(unsigned i=0;i<3;++i)if(a>=pages[i]&&a+n<=pages[i]+4096)return !fail_read;return 0;}
static int equal(const void* a,const void* b,unsigned n){return !memcmp(a,b,n);}
static void copy(void* a,const void* b,unsigned n){memcpy(a,b,n);}
static void put(void* p,unsigned n){memcpy(p,&n,4);}
static unsigned get(const void* p){unsigned n;memcpy(&n,p,4);return n;}
static unsigned GetLastError(void){return error_code;}static void SetLastError(unsigned n){error_code=n;}
static unsigned GetCurrentThreadId(void){return 7;}
static int text_equal(const char* a,const char* b){while(*a&&*a==*b){++a;++b;}return *a==*b;}
static unsigned GetEnvironmentVariableA(const char* key,char* out,unsigned n){
    if(!enabled)return 0;const char* value="fixture";
    if(text_equal(key,"MNM_COMBAT_SEARCH_SLOT"))value="5";
    if(text_equal(key,"MNM_COMBAT_SEARCH_WORLD")&&missing_world)return 0;
    unsigned size=0;while(value[size])++size;assert(size+1<n);memcpy(out,value,size+1);return size;
}
static HANDLE CreateFileA(const char* p,unsigned a,unsigned b,void* c,unsigned d,unsigned e,HANDLE f){(void)p;(void)a;(void)b;(void)c;(void)d;(void)e;(void)f;++opens;return opens==fail_open?(HANDLE)-1:(HANDLE)opens;}
static int CloseHandle(HANDLE h){assert(h==(HANDLE)1||h==(HANDLE)2);++closes;return 1;}
static HANDLE GetCurrentProcess(void){return (HANDLE)3;}
static int VirtualProtect(void* at,unsigned size,unsigned mode,unsigned* old){assert(size==4096);++protects;if(protects==fail_protect)return 0;for(unsigned i=0;i<3;++i)if((unsigned)at==pages[i]){*old=protection[i];protection[i]=mode;return 1;}assert(0);return 0;}
static int FlushInstructionCache(HANDLE h,const void* at,unsigned n){assert(h==(HANDLE)3&&n==4096);(void)at;++flushes;return flushes!=fail_flush;}
static void* VirtualAlloc(void* at,unsigned n,unsigned kind,unsigned mode){(void)at;(void)kind;(void)mode;static unsigned char bytes[32u*1024u*1024u];assert(n==sizeof(bytes));return bytes;}
static int WriteFile(HANDLE h,const void* p,unsigned n,unsigned* wrote,void* unused){(void)h;(void)p;(void)unused;*wrote=n;return 1;}
static int combat_discovery_write(HANDLE* h,const unsigned* words,unsigned count){assert(count==16);if(!*h)return 0;++writes;if(writes==fail_write){CloseHandle(*h);*h=0;return 0;}assert(words[0]==0x434d4e4d||words[0]==3);return 1;}
static MnmCombatCapture combat_capture_state;static void (*combat_decision_lower_observe)(unsigned,const unsigned*);
static int combat_trace_read(void* c,unsigned a,void* o,unsigned n){(void)c;(void)a;(void)o;(void)n;return 0;}
#include "../runtime/combat-observe/search_adapter.h"
void combat_search_search_entry(void){}void combat_search_search_leave(void){}void combat_search_coarse_entry(void){}void combat_search_coarse_leave(void){}void combat_search_legal(void){}void combat_search_adjust(void){}void combat_search_regions(void){}void combat_search_region_route(void){}void combat_search_stop(void){}
static unsigned checks;
#define CHECK(x) do{++checks;assert(x);}while(0)
static void reset(void){
    enabled=1;fail_protect=fail_flush=fail_open=fail_write=missing_world=fail_read=protects=flushes=opens=writes=closes=0;combat_search_file=combat_search_world_file=0;combat_search_io=0;
    for(unsigned i=0;i<3;++i)protection[i]=0x20;
    for(unsigned i=0;i<9;++i)memcpy((void*)combat_search_sites[i].address,combat_search_sites[i].bytes,combat_search_sites[i].length);
}
static void unchanged(void){for(unsigned i=0;i<9;++i)CHECK(!memcmp((void*)combat_search_sites[i].address,combat_search_sites[i].bytes,combat_search_sites[i].length));}
int main(void){
    for(unsigned i=0;i<3;++i)CHECK(mmap((void*)pages[i],4096,7,MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED_NOREPLACE,-1,0)==(void*)pages[i]);
    reset();CHECK(combat_search_open());CHECK(protects==6&&flushes==3&&opens==2&&writes==2);
    for(unsigned i=0;i<9;++i){const MnmSearchSite* p=combat_search_sites+i;CHECK(*(u8*)p->address==(i==2?0xe8:0xe9));CHECK(p->address+5+get((void*)(p->address+1))==p->target);for(unsigned j=5;j<p->length;++j)CHECK(*(u8*)(p->address+j)==0x90);}
    for(unsigned i=0;i<3;++i)CHECK(protection[i]==0x20);combat_search_close(2);CHECK(closes==2);
    reset();enabled=0;CHECK(combat_search_open()&&protects==0&&opens==0);unchanged();
    for(unsigned i=0;i<9;++i){reset();*(u8*)combat_search_sites[i].address=0x90;CHECK(!combat_search_open()&&protects==0&&opens==0);}
    for(unsigned i=1;i<=6;++i){reset();fail_protect=i;CHECK(!combat_search_open()&&!combat_search_file&&!combat_search_world_file);if(i<=3)unchanged();}
    for(unsigned i=1;i<=3;++i){reset();fail_flush=i;CHECK(!combat_search_open());unchanged();for(unsigned j=0;j<3;++j)CHECK(protection[j]==0x20);}
    for(unsigned i=1;i<=2;++i){reset();fail_open=i;CHECK(!combat_search_open());unchanged();reset();fail_write=i;CHECK(!combat_search_open());unchanged();}
    reset();missing_world=1;CHECK(!combat_search_open());unchanged();reset();fail_read=1;CHECK(!combat_search_open()&&opens==0);
    reset();*(u8*)combat_search_sites[2].address=0x90;
    CHECK(combat_search_install(1)&&protects==2&&flushes==1);
    for(unsigned i=0;i<9;++i){
        const MnmSearchSite* site=combat_search_sites+i;
        if(i==0||i==1||i==8)CHECK(*(u8*)site->address==0xe9&&site->address+5+get((void*)(site->address+1))==site->target);
        else CHECK(*(u8*)site->address==(i==2?0x90:site->bytes[0]));
    }
    for(unsigned i=0;i<3;++i)CHECK(protection[i]==0x20);
    reset();fail_flush=1;CHECK(!combat_search_install(1));unchanged();
    reset();*(u8*)combat_search_sites[8].address=0x90;CHECK(!combat_search_install(1)&&!protects);
    printf("{\"success\":true,\"checks\":%u,\"original_game_executed\":false}\n",checks);return 0;
}
