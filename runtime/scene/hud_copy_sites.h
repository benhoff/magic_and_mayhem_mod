#include "hud_copy_call.h"

static volatile u32 hud_copy_active;

static u32 hud_copy_execution(const struct Frame* f){
 if(f->tag!=7 && f->tag!=8 && f->tag!=33 && f->tag!=38)return 0;
 const u32 progress=hud_progress_copy_class(f->caller,f->ecx,f->args[0],f->args[1]);
 if(progress)return progress;
 return f->args[0]==HUD_COPY_DISPLAY?hud_copy_class(f->caller,0):0;
}

u32 canvas_hud_copy_route(const struct MnmHudCopyCall* c){
 if(!__atomic_load_n(&hud_copy_active,__ATOMIC_ACQUIRE))return 0;
 const u32 thread=GetCurrentThreadId();
 for(u32 i=0;i<MAX_FRAMES;++i){
  const struct Frame* f=&frames[i];
  const u32 sp=__atomic_load_n(&f->sp,__ATOMIC_ACQUIRE);
  if(!sp || sp==~0u || !f->hud_copy_route || (f->owner && f->owner!=thread) ||
     __atomic_load_n(&f->sp,__ATOMIC_ACQUIRE)!=sp || !readable(f->ecx,12) || !readable(f->args[0],12))continue;
  if(get((void*)(f->ecx+8))!=(u32)c->source ||
     get((void*)(f->args[0]+8))!=(u32)c->destination)continue;
  return f->hud_copy_route;
 }
 return 0;
}
