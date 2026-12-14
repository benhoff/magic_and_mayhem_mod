/* Compare complete original constructor allocations with cold/warm cache calls.
 * PE32 reserves its original addresses privately; only malloc is supplied. */
#include "../runtime/shadow/win32_min.h"
API u32 WIN GetFileSize(HANDLE,u32*);
API u32 WIN GetCurrentThreadId(void);
API HANDLE WIN GetStdHandle(u32);
API int WIN ReadFile(HANDLE,void*,u32,u32*,void*);
static u32 get(const void* p){const u8* b=p;return b[0]|(u32)b[1]<<8|(u32)b[2]<<16|(u32)b[3]<<24;}
static void put(void* p,u32 v){u8* b=p;for(u32 i=0;i<4;++i)b[i]=(u8)(v>>(i*8));}
static void copy(void* d,const void* s,u32 n){u8* a=d;const u8* b=s;while(n--)*a++=*b++;}
static int equal(const void* a,const void* b,u32 n){const u8* x=a;const u8* y=b;while(n--)if(*x++!=*y++)return 0;return 1;}
static int readable(const void* p,u32 n){u32 m[7];return VirtualQuery(p,m,28)==28&&m[4]==0x1000&&!(m[5]&0x101)&&n<=m[0]+m[3]-(u32)p;}
static void jump(u32 p,u32 target,u32 n){*(u8*)p=0xe9;put((void*)(p+1),target-p-5);for(u32 i=5;i<n;++i)((u8*)p)[i]=0x90;}
static void* trampoline(u32 p,u32 n,int unused){(void)unused;u8* code=VirtualAlloc(0,n+5,0x3000,0x40);if(!code)ExitProcess(90);copy(code,(void*)p,n);jump((u32)code+n,p+n,5);return code;}
#include "../runtime/menu/palette_cache.h"
int _fltused=0;
/* Reserve original addresses as part of this PE image before Wine maps NLS
 * files there. Fixture code/cache storage precede this exported BSS reserve. */
__declspec(dllexport) u8 original_address_reservation[0x300000];
static u32 allocated,calls,fail_next;
static void* allocate(u32 size){
 ++calls;allocated=size;if(fail_next){fail_next=0;return 0;}
 u8* raw=HeapAlloc(GetProcessHeap(),0,size+32);if(!raw)ExitProcess(91);
 for(u32 i=0;i<size+32;++i)raw[i]=0xa5;SetLastError(0x1234);return raw+16;
}
static void release(u32 p,u32 size){
 const u8* raw=(u8*)p-16;for(u32 i=0;i<16;++i)if(raw[i]!=0xa5||raw[16+size+i]!=0xa5)ExitProcess(92);
 HeapFree(GetProcessHeap(),0,(void*)raw);
}
static void real(u32 p,double v){copy((void*)p,&v,8);}
static void setup(u32 variant,u32 format,u8* rgb){
 for(u32 i=0;i<160;++i)((u8*)0x5f18d0)[i]=0;
 for(u32 base=0x5f18d0;base<=0x5f18f8;base+=40){put((void*)base,64+variant);put((void*)(base+4),48+variant);real(base+8,variant&1?1.:2.);real(base+16,2.);}
 put((void*)0x6e1f88,format);
 for(u32 i=0;i<768;++i)rgb[i]=(u8)(i*37+variant*19);
}
void start(void){
 u32 old;if(GetModuleHandleA(0)!=(void*)0x400000||
    !VirtualProtect((void*)0x580000,0x80000,0x40,&old)||
    !VirtualProtect((void*)0x6e0000,0x10000,0x40,&old))ExitProcess(96);
 char path[1024];u32 n=GetEnvironmentVariableA("MNM_PALETTE_TEST_IMAGE",path,sizeof(path));if(!n||n>=sizeof(path))ExitProcess(93);
 HANDLE file=CreateFileA(path,0x80000000,1,0,3,0x80,0);if(file==(HANDLE)-1)ExitProcess(94);
 u32 size=GetFileSize(file,0),read=0;u8* raw=HeapAlloc(GetProcessHeap(),0,size);
 if(!raw||!ReadFile(file,raw,size,&read,0)||read!=size)ExitProcess(95);CloseHandle(file);
 u32 pe=get(raw+60),sections=pe+24+(raw[pe+20]|(u32)raw[pe+21]<<8),number=raw[pe+6]|(u32)raw[pe+7]<<8;
 for(u32 i=0;i<number;++i){const u8* s=raw+sections+40*i;u32 rva=get(s+12),bytes=get(s+16),offset=get(s+20);if(rva+bytes>0x400000||offset+bytes>size)ExitProcess(97);
  for(u32 j=0;j<bytes;++j){u32 at=0x400000+rva+j;if((at>=0x580000&&at<0x600000)||(at>=0x6e0000&&at<0x6f0000))*(u8*)at=raw[offset+j];}}
 HeapFree(GetProcessHeap(),0,raw);
 char phase[8],lock[4];u32 phase_size=GetEnvironmentVariableA("MNM_PALETTE_TEST_PERSIST",phase,sizeof(phase));
 int persistence=phase_size==2&&(phase[0]=='w'||phase[0]=='r')&&(phase[1]=='0'||phase[1]=='1');
 int reading=persistence&&phase[0]=='r';HANDLE held=0;
 if(GetEnvironmentVariableA("MNM_PALETTE_TEST_LOCK",lock,sizeof(lock))==1&&lock[0]=='1'){
  char disk_path[1024];if(!GetEnvironmentVariableA("MNM_PALETTE_CACHE_FILE",disk_path,sizeof(disk_path)))ExitProcess(109);
  held=CreateFileA(disk_path,0xc0000000,0,0,3,0x80,0);if(held==(HANDLE)-1)ExitProcess(110);
 }
 const u32 sites[4]={0x582440,0x582a80,0x588730,0x588bf0};
 *(u8*)sites[3]^=1;if(palette_cache_install())ExitProcess(98);*(u8*)sites[3]^=1;
 for(u32 i=0;i<4;++i)if(*(u8*)sites[i]!=0x55)ExitProcess(99);
 if(!palette_cache_install())ExitProcess(100);
 jump(0x597880,(u32)&allocate,7);
 PaletteBuild cached[4]={palette_cache_0,palette_cache_1,palette_cache_2,palette_cache_3};
 u32 cases=0,bytes_compared=0;u8 rgb[768],profile[160],expected_profile[160],saved_rgb[768];
 for(u32 mode=0;mode<4;++mode)for(u32 count=2;count<=256;count*=2)for(u32 variant=0;variant<4;++variant)for(u32 format=0;format<2;++format){
  if(persistence&&mode/2!=(u32)(phase[1]-'0'))continue;
  setup(variant,format,rgb);copy(profile,(void*)0x5f18d0,160);copy(saved_rgb,rgb,768);
  u32 reference=0,miss=0,hit=0;SetLastError(0x5678);
  if(palette_original[mode](count,&reference,rgb)!=1||!reference)ExitProcess(101);
  u32 expected_bytes=allocated;copy(expected_profile,(void*)0x5f18d0,160);
  copy((void*)0x5f18d0,profile,160);copy(rgb,saved_rgb,768);u32 before=calls;
  if(reading){
   if(cached[mode](count,&hit,rgb)!=1||calls!=before+1||allocated!=expected_bytes||hit==reference)ExitProcess(111);
   if(!equal((void*)reference,(void*)hit,expected_bytes)||!equal((void*)0x5f18d0,expected_profile,160)||!equal(rgb,saved_rgb,768)||GetLastError()!=0x1234)ExitProcess(112);
   release(reference,expected_bytes);release(hit,expected_bytes);bytes_compared+=expected_bytes;++cases;continue;
  }
  if(cached[mode](count,&miss,rgb)!=1||calls!=before+1||allocated!=expected_bytes)ExitProcess(102);
  if(!equal((void*)reference,(void*)miss,expected_bytes)||!equal((void*)0x5f18d0,expected_profile,160)||!equal(rgb,saved_rgb,768)||GetLastError()!=0x1234)ExitProcess(103);
  copy((void*)0x5f18d0,profile,160);before=calls;u32 hits=palette_cache_hits;
  if(cached[mode](count,&hit,rgb)!=1||calls!=before+1||allocated!=expected_bytes||hit==reference||hit==miss||palette_cache_hits!=hits+1)ExitProcess(104);
  if(!equal((void*)reference,(void*)hit,expected_bytes)||!equal((void*)0x5f18d0,expected_profile,160)||GetLastError()!=0x1234)ExitProcess(105);
  release(reference,expected_bytes);release(miss,expected_bytes);release(hit,expected_bytes);bytes_compared+=2*expected_bytes;++cases;
 }
 /* Allocation failure on a warm key must publish null and leave power caches. */
 setup(3,1,rgb);copy(profile,(void*)0x5f18d0,160);u32 node=1,before=calls,hits=palette_cache_hits;fail_next=1;
 if(palette_cache_3(256,&node,rgb)||node||calls!=before+1||palette_cache_hits!=hits||!equal(profile,(void*)0x5f18d0,160))ExitProcess(106);
 before=calls;node=1;if(palette_cache_1(3,&node,rgb)||calls!=before)ExitProcess(107);
 if((!persistence&&!palette_cache_evictions)||palette_cache_bytes>PALETTE_CACHE_SLOTS*131084u)ExitProcess(108);
 u32 result[8]={cases,bytes_compared,palette_cache_hits,palette_cache_misses,palette_cache_evictions,palette_cache_bytes,palette_disk_loaded,palette_disk_writes},written=0;
 if(held)CloseHandle(held);
 WriteFile(GetStdHandle((u32)-11),result,sizeof(result),&written,0);palette_cache_close();ExitProcess(0);
}
