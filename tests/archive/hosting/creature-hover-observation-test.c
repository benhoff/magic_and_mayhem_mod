/* Private i386 address-space controls, no original game or rendering executed. */
#include "rts-controls-freestanding32.h"
#include "../runtime/shadow/win32_min.h"
static u32 get(const void* p){const u8* b=p;return b[0]|(u32)b[1]<<8|(u32)b[2]<<16|(u32)b[3]<<24;}
static void put(void* p,u32 n){u8* b=p;for(u32 i=0;i<4;++i)b[i]=n>>(i*8);}
static void copy(void* out,const void* in,u32 n){memcpy(out,in,n);}
static int readable(const void* p,u32 n){u32 a=(u32)p;return a>=0x400000&&a<=0x800000&&n<=0x800000-a;}
API u32 WIN GetFileSize(HANDLE,u32*);
API HANDLE WIN CreateFileMappingA(HANDLE,void*,u32,u32,u32,const char*);
API void* WIN MapViewOfFile(HANDLE,u32,u32,u32,u32);
API int WIN UnmapViewOfFile(void*);
#include "../runtime/menu/creature_hover.h"
static u32 words[16]={MNM_CREATURE_HOVER_MAGIC0,MNM_CREATURE_HOVER_MAGIC1,1,64};
static u32 checks;
#define CHECK(v) do{assert(v);++checks;}while(0)
static u32 checksum(void){u32 sum=0;for(u32 i=0x400000;i<0x800000;++i)sum=sum*33+*(u8*)i;return sum;}
static void sample(int ready){
    u32 before=checksum(),sequence=words[4];creature_hover_sample((void*)0x6cbb78);
    CHECK(words[5]==(u32)ready&&words[4]==sequence+2&&checksum()==before);
    if(!ready)for(u32 i=5;i<16;++i)CHECK(!words[i]);
}
static void field(u32 address,u32 value){u32 before=get((void*)address);put((void*)address,value);sample(0);put((void*)address,before);sample(1);}
int main(void){
    CHECK(mmap((void*)0x400000,0x400000,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED_NOREPLACE,-1,0)==(void*)0x400000);
    creature_hover_words=words;
    put((void*)0x6cbb78,0x5c5dd8);put((void*)0x6cbb7c,2);put((void*)0x6f34e0,0x6cbb78);
    put((void*)0x6def58,0x720000);put((void*)0x6def5c,2);put((void*)0x656600,0x720e4b);
    put((void*)0x720e4b,1);put((void*)0x720e4f,1);put((void*)0x720f2f,50);
    put((void*)0x720ef3,14);put((void*)0x720fbf,1);put((void*)0x6a5134,2);
    put((void*)0x689949,800);put((void*)0x68994d,500);put((void*)0x6899c1,400);put((void*)0x6899c5,300);
    sample(1);CHECK(words[7]==2&&words[8]==14&&words[9]==1&&words[10]==400&&words[11]==300);
    field(0x6f34e0,0);field(0x6cbb78,0);field(0x6cbb7c,3);field(0x68991c,1);
    field(0x6c4634,1);field(0x6903e8,2);field(0x6a5134,1);
    field(0x6def58,0);field(0x6def5c,257);field(0x656600,0x720001);field(0x656600,0x800000);
    field(0x720e4b,3);field(0x720e4f,0);field(0x720f2f,0);field(0x720f2f,0xffffffff);
    field(0x720ef3,27);field(0x720fbf,0);field(0x644520,80);
    field(0x6899c1,800);field(0x6899c5,500);
    *(u8*)0x6c4859=1;sample(0);*(u8*)0x6c4859=0;sample(1);
    CHECK(mnm_creature_hover_header(words));words[2]=2;CHECK(!mnm_creature_hover_header(words));
    printf("{\"success\":true,\"checks\":%u,\"original_game_executed\":false}\n",checks);return 0;
}
