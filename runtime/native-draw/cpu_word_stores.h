#include "../../protocols/include/mnm/cpu_word_store_v1.h"

/* One checked lifetime lease for an ordered write-only plane update. A
 * refusal leaves both public and private storage and dirty state untouched. */
static __attribute__((always_inline)) inline i32 ns_store_words(void* pixels,
 const void* stores,u32 count,int wire){
 struct NsLifeGuard lifetime __attribute__((cleanup(ns_life_guard_leave)))=ns_life_guard_enter();
 const u32 error=GetLastError();
 i32 result=1;
 struct NsState* surface=ns_owned;
 while(surface && surface->pixels!=pixels)surface=surface->next_owned;
 if(!surface || !stores || !count || count>65536 || surface->bits!=16 ||
    surface->locked<=0 || surface->lock_owner!=GetCurrentThreadId() ||
    surface->dc || surface->storage_dc || surface->cpu_guard_world)goto done;

 const int guarded=surface->history_stale && ns_guard_enabled==3;
 if(guarded && (!surface->pixels_alias || !surface->cpu_dirty || !surface->cpu_guard))goto done;
 if(!guarded && surface->cpu_guard)goto done;
 u16* target=guarded?surface->pixels_alias:surface->pixels;
 const struct MnmCpuWordStore* local=stores;
 const u32* pairs=stores;
 const u32 bytes=surface->pitch*surface->height;
 const uintptr_t start=(uintptr_t)stores,base=(uintptr_t)pixels,write=(uintptr_t)target;
 const u32 batch_bytes=count*(wire?2*sizeof(*pairs):sizeof(*local));
 const u32 alignment=wire?_Alignof(u32):_Alignof(struct MnmCpuWordStore);
 if(bytes<2 || (write&1) || start%alignment ||
    start>UINTPTR_MAX-batch_bytes ||
    base>UINTPTR_MAX-bytes || write>UINTPTR_MAX-bytes ||
    (start<base+bytes && base<start+batch_bytes) ||
    (start<write+bytes && write<start+batch_bytes))goto done;
 for(u32 i=0;i<count;++i){
  const u32 at=wire?pairs[2*i]:local[i].offset;
  if((at&1) || at>bytes-2 || (wire && pairs[2*i+1]>65535))goto done;
 }
 for(u32 i=0;i<count;++i){
  const u32 at=wire?pairs[2*i]:local[i].offset;
  target[at/2]=wire?(u16)pairs[2*i+1]:local[i].value;
  if(guarded)ns_guard_dirty(surface,at,2);
 }
 result=0;
done:SetLastError(error);return result;
}

__declspec(dllexport) i32 WIN NativeDrawCpuStoreWordsV1(void* pixels,
 const struct MnmCpuWordStore* stores,u32 count){
 return ns_store_words(pixels,stores,count,0);
}

/* Borrow immutable, aligned little-endian offset/value pairs until return. */
__declspec(dllexport) i32 WIN NativeDrawCpuStoreWireWordsV1(void* pixels,
 const u32* pairs,u32 count){
 return ns_store_words(pixels,pairs,count,1);
}
