/* Exact original constructor outputs, keyed by source bytes, complete authored
 * profile inputs, count, output colour format and x87 control word. Every hit
 * uses the original allocator and a fresh node. No cached game pointer escapes.
 * Four constructors only: normal/tinted WORD and normal/tinted DWORD tables.
 * Other modes, including source-mutating metal palettes, always run original. */
#define PALETTE_CACHE_SLOTS 128
typedef u32 (__attribute__((fastcall))*PaletteBuild)(u32,u32*,const u8*);
struct PaletteCacheKey {u32 mode,count,format,cw;u8 profile[160],rgb[768];};
struct PaletteCacheEntry {struct PaletteCacheKey key;u8* data;u8 powers[16];u32 bytes;};
static struct PaletteCacheEntry palette_cache[PALETTE_CACHE_SLOTS];
static PaletteBuild palette_original[4];
static volatile u32 palette_cache_busy;
static u32 palette_cache_next,palette_cache_hits,palette_cache_misses,palette_cache_evictions,palette_cache_bytes;
#include "palette_cache_store.h"
static int palette_cache_overlap(u32 a,u32 n,u32 b,u32 size){return a<b+size&&b<a+n;}
static u32 palette_cache_build(u32 mode,u32 count,u32* slot,const u8* rgb){
 u32 error=GetLastError();u16 cw;__asm__ __volatile__("fnstcw %0":"=m"(cw));
 if(count<2||count>256||(count&(count-1))||(cw&63)!=63||!readable(rgb,768)||!readable(slot,4)||
    palette_cache_overlap((u32)slot,4,(u32)rgb,768)||
    palette_cache_overlap((u32)rgb,768,0x5f18d0,160)||palette_cache_overlap((u32)slot,4,0x5f18d0,160)||
    palette_cache_overlap((u32)slot,4,0x6e1f88,4)||!__sync_bool_compare_and_swap(&palette_cache_busy,0,1)){
  SetLastError(error);return palette_original[mode](count,slot,rgb);
 }
 struct PaletteCacheKey key;key.mode=mode;key.count=count;key.format=get((void*)0x6e1f88);key.cw=cw;
 copy(key.profile,(void*)0x5f18d0,160);copy(key.rgb,rgb,768);
 /* These two pairs are results, never inputs to these four constructors. */
 for(u32 i=24;i<40;++i)key.profile[i]=0;
 for(u32 i=64;i<80;++i)key.profile[i]=0;
 const u32 allocated=mode<2?count*512-496:(count/2)*1024+16;
 const u32 bytes=allocated-4,powers=(mode&1)?0x5f1910:0x5f18e8;
 for(u32 i=0;i<PALETTE_CACHE_SLOTS;++i){struct PaletteCacheEntry* cached=palette_cache+i;
  if(cached->data&&equal(&key,&cached->key,sizeof(key))){
   SetLastError(error);u32 node=((u32(*)(u32))0x597880)(allocated);error=GetLastError();*slot=node;
   if(node){copy((void*)node,cached->data,bytes);copy((void*)powers,cached->powers,16);++palette_cache_hits;}
   __sync_lock_release(&palette_cache_busy);SetLastError(error);return node?1:0;
  }
 }
 ++palette_cache_misses;SetLastError(error);u32 result=palette_original[mode](count,slot,rgb);error=GetLastError();
 if(result&&*slot&&readable((void*)*slot,bytes)){
  u8* data=HeapAlloc(GetProcessHeap(),0,bytes);
  if(data){copy(data,(void*)*slot,bytes);u32 index=palette_cache_next++%PALETTE_CACHE_SLOTS;struct PaletteCacheEntry* cached=palette_cache+index;
   if(cached->data){palette_cache_bytes-=cached->bytes;HeapFree(GetProcessHeap(),0,cached->data);++palette_cache_evictions;}
   copy(&cached->key,&key,sizeof(key));copy(cached->powers,(void*)powers,16);cached->bytes=bytes;cached->data=data;palette_cache_bytes+=bytes;
   palette_disk_save(index,cached);
  }
 }
 __sync_lock_release(&palette_cache_busy);SetLastError(error);return result;
}
#define PALETTE_CACHE_ENTRY(n) static u32 __attribute__((fastcall)) palette_cache_##n(u32 count,u32* slot,const u8* rgb){return palette_cache_build(n,count,slot,rgb);}
PALETTE_CACHE_ENTRY(0)
PALETTE_CACHE_ENTRY(1)
PALETTE_CACHE_ENTRY(2)
PALETTE_CACHE_ENTRY(3)
static int palette_cache_install(void){
 char flag[8];if(GetEnvironmentVariableA("MNM_NATIVE_ONLY",flag,sizeof(flag))!=1||flag[0]!='1')return 0;
 if(GetEnvironmentVariableA("MNM_PALETTE_CACHE_BASELINE",flag,sizeof(flag)))return 0;
 const u32 sites[4]={0x582440,0x582a80,0x588730,0x588bf0};
 void* hooks[4]={palette_cache_0,palette_cache_1,palette_cache_2,palette_cache_3};
 const u8 start[9]={0x55,0x8b,0xec,0x83,0xe4,0xf8,0x83,0xec,0x34};
 const u8 allocator[]={0x53,0x8b,0x0d,0x94,0x20,0x5f,0};
 if(!readable((void*)0x597880,sizeof(allocator))||!equal((void*)0x597880,allocator,sizeof(allocator)))return 0;
 for(u32 i=0;i<4;++i){u8 bytes[9];copy(bytes,start,9);if(i>=2)bytes[8]=0x2c;
  if(!readable((void*)sites[i],9)||!equal((void*)sites[i],bytes,9))return 0;
 }
 for(u32 i=0;i<4;++i){palette_original[i]=(PaletteBuild)trampoline(sites[i],9,0);if(!palette_original[i])return 0;}
 u32 old,ignored;if(!VirtualProtect((void*)0x582000,0x7000,0x40,&old))return 0;
 for(u32 i=0;i<4;++i)jump(sites[i],(u32)hooks[i],9);
 if(!VirtualProtect((void*)0x582000,0x7000,old,&ignored)||!FlushInstructionCache(GetCurrentProcess(),(void*)0x582000,0x7000))ExitProcess(123);
 palette_disk_open();
 return 1;
}
static void palette_cache_close(void){
 palette_disk_close();
 for(u32 i=0;i<PALETTE_CACHE_SLOTS;++i)if(palette_cache[i].data){HeapFree(GetProcessHeap(),0,palette_cache[i].data);palette_cache[i].data=0;}
}
