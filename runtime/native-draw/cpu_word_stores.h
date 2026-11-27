#include "../../protocols/include/mnm/cpu_word_store_v1.h"

/* One checked lifetime lease for an ordered write-only plane update. A
 * refusal leaves both public and private storage and dirty state untouched. */
__declspec(dllexport) i32 WIN NativeDrawCpuStoreWordsV1(void* pixels,
 const struct MnmCpuWordStore* stores,u32 count){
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
 const u32 bytes=surface->pitch*surface->height;
 const uintptr_t start=(uintptr_t)stores,base=(uintptr_t)pixels,write=(uintptr_t)target;
 const u32 batch_bytes=count*sizeof(*stores);
 if(bytes<2 || (write&1) || start%_Alignof(struct MnmCpuWordStore) ||
    start>UINTPTR_MAX-batch_bytes ||
    base>UINTPTR_MAX-bytes || write>UINTPTR_MAX-bytes ||
    (start<base+bytes && base<start+batch_bytes) ||
    (start<write+bytes && write<start+batch_bytes))goto done;
 for(u32 i=0;i<count;++i){
  const u32 at=stores[i].offset;
  if((at&1) || at>bytes-2)goto done;
 }
 for(u32 i=0;i<count;++i){
  const u32 at=stores[i].offset;
  target[at/2]=stores[i].value;
  if(guarded)ns_guard_dirty(surface,at,2);
 }
 result=0;
done:SetLastError(error);return result;
}
