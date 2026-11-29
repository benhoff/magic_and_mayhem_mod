#include "../../protocols/include/mnm/control_limit_v1.h"

static struct NsState* ns_control_limit_surface(const void* object, u32 width, u32 height) {
 for(struct NsState* s=ns_owned;s;s=s->next_owned){
  if(s->width!=width || s->height!=height || s->bits!=16 ||
     s->masks[0]!=0xf800 || s->masks[1]!=0x07e0 || s->masks[2]!=31)continue;
  for(u32 i=0;i<5;++i)if(object==&s->aliases[i] && s->refs[i])return s;
 }
 return 0;
}

__declspec(dllexport) u32 WIN NativeDrawControlLimitLockV1(const void* object,const void* pixels){
 struct NsLifeGuard lifetime __attribute__((cleanup(ns_life_guard_leave)))=ns_life_guard_enter();
 struct NsState* s=ns_control_limit_surface(object,MNM_CONTROL_LIMIT_WIDTH,MNM_CONTROL_LIMIT_HEIGHT);
 if(!s || s->pixels!=pixels || s->lock_pointer!=pixels || !s->lock_full ||
    s->lock_owner!=GetCurrentThreadId() || s->locked!=1 || s->pitch!=96 ||
    s->history_stale || s->cpu_guard || s->dc || s->storage_dc)return 0;
 return s->lock_serial;
}

/* The immediate consumer already uses the drawing provider's ordinary copy
 * transaction. Publish a complete CPU source while the exact unlocked
 * allocation is current, leaving destination history to that transaction.
 * The pilot accepts a native reply only if all compatibility words agree. */
__declspec(dllexport) u32 WIN NativeDrawControlLimitPublishV1(const void* source,
 const void* destination,const void* pixels,u32 serial,const u16* tile){
 struct NsLifeGuard lifetime __attribute__((cleanup(ns_life_guard_leave)))=ns_life_guard_enter();
 struct NsState* s=ns_control_limit_surface(source,MNM_CONTROL_LIMIT_WIDTH,MNM_CONTROL_LIMIT_HEIGHT);
 struct NsState* d=ns_control_limit_surface(destination,800,600);
 if(!tile || !serial || !s || !d || s->pixels!=pixels || s->lock_serial!=serial ||
    s->pitch!=96 || ns_borrowed(s) || ns_borrowed(d) || s->history_stale || s->cpu_guard ||
    !s->key_set || s->key_low!=31 || s->key_high!=31)return 0;
 for(u32 i=0;i<MNM_CONTROL_LIMIT_WORDS;++i)if(s->pixels[i]!=tile[i])return 0;
 for(u32 i=0;i<MNM_CONTROL_LIMIT_WORDS;++i)s->pixels[i]=tile[i];
 return 1;
}
