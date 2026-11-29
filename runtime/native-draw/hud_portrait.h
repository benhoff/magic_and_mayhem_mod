#include "../../protocols/include/mnm/hud_composition_v5.h"

/* Claim a fresh write lease for the exact surface and pre-request generation.
 * The sorted sparse reply defines every store and carries no background pixels. */
__declspec(dllexport) u32 WIN NativeDrawHudPortraitV5(const void* alias,const void* pixels,
 u32 pitch,u32* serial,const u32* pairs,u32 count,u32* differences){
 struct NsLifeGuard lifetime __attribute__((cleanup(ns_life_guard_leave)))=ns_life_guard_enter();
 if(!pixels || !serial || count>MNM_PORTRAIT_STORES || (!pairs && count))return 0;
 for(struct NsState* s=ns_owned;s;s=s->next_owned){
  if(s->pixels!=pixels || s->pitch!=pitch || s->bits!=16 ||
     s->masks[0]!=0xf800 || s->masks[1]!=0x07e0 || s->masks[2]!=31 ||
     s->history_stale || s->cpu_guard || s->cpu_guard_world || ns_borrowed(s) || !s->lock_serial)continue;
  for(u32 i=0;i<5;++i){
   struct NsObject* object=&s->aliases[i];
   if(alias!=object || !s->refs[i])continue;
   if(!pairs){*serial=s->lock_serial;return 1;}
   if(s->lock_serial!=*serial)return 0;
   u32 prior=0;
   for(u32 j=0;j<count;++j){
    const u32 at=pairs[2*j];
    if((j && at<=prior) || (at&65535)>=s->width || (at>>16)>=s->height ||
       pairs[2*j+1]>65535)return 0;
    prior=at;
   }
   u32 desc[31];
   desc[0]=object->kind==3?124:108;
   if(ns_lock(object,0,desc,differences?0x10:0,0))return 0;
   u32 mismatches=0;
   for(u32 j=0;j<count;++j){
    const u32 at=pairs[2*j],x=at&65535,y=at>>16;
    if(differences)mismatches+=ns_read(s,x,y)!=pairs[2*j+1];
    else ns_write(s,x,y,pairs[2*j+1]);
   }
   if(ns_unlock(object,0))ExitProcess(126);
   if(differences)*differences=mismatches;
   return 1;
  }
 }
 return 0;
}
