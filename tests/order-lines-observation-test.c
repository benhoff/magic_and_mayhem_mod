/* Private i386 address space. Explicit projection peer; no original game. */
#include "rts-controls-freestanding32.h"
#include "../runtime/shadow/win32_min.h"
#define THIS __attribute__((thiscall))
static u32 get(const void* p){const u8* b=p;return b[0]|(u32)b[1]<<8|(u32)b[2]<<16|(u32)b[3]<<24;}
static void put(void* p,u32 n){u8* b=p;for(u32 i=0;i<4;++i)b[i]=n>>(i*8);}
static void copy(void* out,const void* in,u32 n){memcpy(out,in,n);}
static int equal(const void* a,const void* b,u32 n){return !memcmp(a,b,n);}
static int readable(const void* p,u32 n){u32 a=(u32)p;return a>=0x400000&&a<=0x900000&&n<=0x900000-a;}
API u32 WIN GetFileSize(HANDLE,u32*);
API HANDLE WIN CreateFileMappingA(HANDLE,void*,u32,u32,u32,const char*);
API void* WIN MapViewOfFile(HANDLE,u32,u32,u32,u32);
API int WIN UnmapViewOfFile(void*);
API u32 WIN GetCurrentThreadId(void);
static u32 error_code=91,thread_id=7;
u32 WIN GetLastError(void){return error_code;}
void WIN SetLastError(u32 n){error_code=n;}
u32 WIN GetCurrentThreadId(void){return thread_id;}
#include "../runtime/menu/order_lines.h"
static u32 frames[MNM_ORDER_FRAMES_WORDS]={MNM_ORDER_LINES_MAGIC0,MNM_ORDER_FRAMES_MAGIC1,2,MNM_ORDER_FRAMES_BYTES,MNM_ORDER_FRAMES_SLOTS,MNM_ORDER_FRAME_BYTES};
static u32* words=frames+MNM_ORDER_FRAMES_HEADER+MNM_ORDER_FRAME_WORDS;
static u32 checks,mutate;
#define CHECK(v) do{assert(v);++checks;}while(0)
static u8* actor(u32 slot){return (void*)(0x800000+slot*0xe4b);}
static void THIS project(void* camera,u32 x,u32 y,u32 z,void* out){
 (void)camera;put(out,x+y);put((u8*)out+4,y-z);
 if(mutate){put((void*)mutate,get((void*)mutate)+1);mutate=0;}
 error_code=17;
}
static u32 checksum(void){u32 sum=0;for(u32 i=0x400000;i<0x900000;++i)sum=sum*33+*(u8*)i;return sum;}
static void sample(u32 ready,u32 n){
 u32 before=checksum(),seq=words[4];error_code=91;order_lines_sample((void*)0x6cbb78,1,0,77,0);
 CHECK(words[4]==seq+2&&words[5]==ready&&words[7]==n&&error_code==91);
 if(!mutate)CHECK(checksum()==before);
 if(!ready)for(u32 i=5;i<MNM_ORDER_FRAME_WORDS;++i)CHECK(!words[i]);
}
static void field(u32 address,u32 value,u32 ready,u32 n){u32 old=get((void*)address);put((void*)address,value);sample(ready,n);put((void*)address,old);sample(1,1);}
int main(void){
 CHECK(mmap((void*)0x400000,0x500000,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED_NOREPLACE,-1,0)==(void*)0x400000);
 for(u32 slot=0;slot<MNM_ORDER_FRAMES_SLOTS;++slot){u32* f=frames+MNM_ORDER_FRAMES_HEADER+slot*MNM_ORDER_FRAME_WORDS;
  f[0]=MNM_ORDER_LINES_MAGIC0;f[1]=MNM_ORDER_FRAME_MAGIC1;f[2]=2;f[3]=MNM_ORDER_FRAME_BYTES;}
 order_lines_words=frames;order_lines_opened=1;order_lines_project=project;
 put((void*)0x6cbb78,0x5c5dd8);put((void*)0x6cbb7c,2);put((void*)0x6f34e0,0x6cbb78);put((void*)0x689920,5);
 put((void*)0x6def58,0x800000);put((void*)0x6def5c,256);put((void*)0x6df180,2);
 put((void*)0x689955,0x770000);put((void*)0x770004,16);put((void*)0x770008,16);put((void*)0x77000c,4);
 put((void*)0x689949,640);put((void*)0x68994d,400);put((void*)0x689981,640);put((void*)0x689985,400);
 for(u32 i=0;i<256;++i){u8* p=actor(i);put(p,i);put(p+4,1);put(p+0xe4,50);put(p+0xa8,1);put(p+0x68,1);put(p+0x5ec,2);put(p+0x906,0xffffffffu);put(p+0x14,100);put(p+0x18,100);put(p+0x96b,5);put(p+0x96f,6);}
 put(actor(1)+0x174,1);put(actor(1)+0x24,1);sample(1,1);
 CHECK(words[36]==1&&words[37]==MNM_ORDER_LINE_MOVE&&words[38]==200&&words[39]==100&&words[40]==384&&words[41]==208);
 field((u32)actor(0)+0x68,0,1,0);field((u32)actor(0)+0x70,1,1,1);
 field((u32)actor(0)+0x174,1,1,0);field((u32)actor(0)+4,0,1,0);field((u32)actor(0)+0xe4,0,1,0);
 field((u32)actor(0)+0xa8,27,1,0);field((u32)actor(0)+0x14,512,1,0);field((u32)actor(0)+0x96b,16,1,0);
 field((u32)actor(0)+0x5ec,0,1,0);field((u32)actor(0)+0x906,2,1,0);
 put(actor(0)+0x64c,1);put(actor(0)+0x5ec,3);sample(1,1);CHECK(words[37]==MNM_ORDER_LINE_ATTACK);
 field((u32)actor(1)+0x24,0,1,0);field((u32)actor(1)+4,0,1,0);field((u32)actor(0)+0x64c,0,1,0);
 put(actor(0)+0x5ec,1);put(actor(0)+0x906,1);sample(1,1);CHECK(words[37]==MNM_ORDER_LINE_FOLLOW);
 put(actor(0)+0x5ec,2);put(actor(0)+0x906,0xffffffffu);
 field(0x644520,8,0,0);field(0x6def5c,257,0,0);field(0x6df180,257,0,0);field(0x6def58,0,0,0);
 field(0x689955,0,0,0);field(0x770004,0,0,0);field(0x689961,4,0,0);field(0x689981,639,0,0);
 field(0x6f34e0,0,0,0);field(0x689920,4,0,0);field(0x68991c,1,0,0);field(0x6c4634,1,0,0);field(0x6903e8,2,0,0);
 *(u8*)0x6c4859=1;sample(0,0);*(u8*)0x6c4859=0;sample(1,1);
 /* A changed snapshot is discarded, including previously projected rows. */
 const u32 mutations[]={0x689969,0x6c4830,(u32)actor(0)+0x68,(u32)actor(1)+0x14};
 for(u32 i=0;i<4;++i){u32 address=mutations[i],old=get((void*)address);mutate=address;u32 seq=words[4];order_lines_sample((void*)0x6cbb78,1,0,77,0);CHECK(words[4]==seq+2&&!words[5]&&!words[7]);put((void*)address,old);sample(1,1);}
 put((void*)0x6df180,256);put(actor(1)+0x174,0);sample(1,256);CHECK(words[36+255*6]==256);
 put((void*)0x6df180,0);sample(1,0);for(u32 i=36;i<MNM_ORDER_FRAME_WORDS;++i)CHECK(!words[i]);
 u32 seq=words[4];thread_id=8;order_lines_sample((void*)0x6cbb78,1,0,77,0);CHECK(words[4]==seq&&error_code==91);
 CHECK(mnm_order_frame_header(words));words[2]=3;CHECK(!mnm_order_frame_header(words));
 thread_id=7;words[2]=2;
 seq=words[4];CHECK(!MenuOrderLinesFrameV2(8,1,0,77,0)&&words[4]==seq);
 CHECK(!MenuOrderLinesFrameV2(7,0,0,77,0)&&words[4]==seq);
 CHECK(!MenuOrderLinesFrameV2(7,1,0,0,0)&&words[4]==seq);
 CHECK(MenuOrderLinesFrameV2(7,1,0,77,0)&&words[29]==1&&words[31]==77);
 CHECK(MenuOrderLinesFrameV2(7,1,2,77,8)&&words[29]==1&&words[30]==2&&words[31]==77&&words[32]==8);
 printf("{\"success\":true,\"checks\":%u,\"original_game_executed\":false}\n",checks);return 0;
}

u32 WIN GetEnvironmentVariableA(const char* n,char* p,u32 size){(void)n;(void)p;(void)size;return 0;}
HANDLE WIN CreateFileA(const char* p,u32 a,u32 b,void* c,u32 d,u32 e,HANDLE f){(void)p;(void)a;(void)b;(void)c;(void)d;(void)e;(void)f;return (HANDLE)-1;}
u32 WIN GetFileSize(HANDLE p,u32* h){(void)p;*h=0;return 0;}
HANDLE WIN CreateFileMappingA(HANDLE p,void* a,u32 b,u32 c,u32 d,const char* e){(void)p;(void)a;(void)b;(void)c;(void)d;(void)e;return 0;}
void* WIN MapViewOfFile(HANDLE p,u32 a,u32 b,u32 c,u32 d){(void)p;(void)a;(void)b;(void)c;(void)d;return 0;}
int WIN CloseHandle(HANDLE p){(void)p;return 1;}
int WIN UnmapViewOfFile(void* p){(void)p;return 1;}
