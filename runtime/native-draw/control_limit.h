#include "../../protocols/include/mnm/control_limit_v2.h"

static struct NsState* ns_control_limit_surface(const void* object, u32 width, u32 height) {
 for(struct NsState* s=ns_owned;s;s=s->next_owned){
  if(s->width!=width || s->height!=height || s->bits!=16 ||
     s->masks[0]!=0xf800 || s->masks[1]!=0x07e0 || s->masks[2]!=31)continue;
  for(u32 i=0;i<5;++i)if(object==&s->aliases[i] && s->refs[i])return s;
 }
 return 0;
}

/* Validate the current native operands before the engine's Lock. After Lock,
 * verify the same aliases and take the complete host tile in one write pass. */
__declspec(dllexport) u32 WIN NativeDrawControlLimitCommitV2(const void* source,
 const void* unlock,const void* destination,const void* pixels,const u16* tile){
 struct NsLifeGuard lifetime __attribute__((cleanup(ns_life_guard_leave)))=ns_life_guard_enter();
 struct NsState* s=ns_control_limit_surface(source,MNM_CONTROL_LIMIT_WIDTH,MNM_CONTROL_LIMIT_HEIGHT);
 struct NsState* d=ns_control_limit_surface(destination,800,600);
 if(!s || !d || ns_borrowed(d) ||
    s!=ns_control_limit_surface(unlock,MNM_CONTROL_LIMIT_WIDTH,MNM_CONTROL_LIMIT_HEIGHT) ||
    s->pitch!=96 || s->history_stale || s->cpu_guard || s->dc || s->storage_dc ||
    !s->key_set || s->key_low!=31 || s->key_high!=31)return 0;
 if(!tile)return !pixels && !ns_borrowed(s);
 if(!pixels || s->pixels!=pixels || s->lock_pointer!=pixels || !s->lock_full ||
    s->lock_owner!=GetCurrentThreadId() || s->locked!=1)return 0;
 for(u32 i=0;i<MNM_CONTROL_LIMIT_WORDS;++i)s->pixels[i]=tile[i];
 return 1;
}
