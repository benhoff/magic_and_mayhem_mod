#include "../../protocols/include/mnm/hud_composition_v9.h"

__declspec(dllexport) u32 WIN NativeDrawDisplayFadeV1(const void* alias,const void* pixels,
 u16* words,u32* lease,u32 operation,u32* differences){
 struct NsLifeGuard lifetime __attribute__((cleanup(ns_life_guard_leave)))=ns_life_guard_enter();
 if(!alias || !pixels || !words || !lease || operation>MNM_FADE_COMPARE || (operation==MNM_FADE_COMPARE && !differences))return 0;
 for(struct NsState* s=ns_owned;s;s=s->next_owned){
  if(s->pixels!=pixels)continue;
  u32 i=0;while(i<5 && alias!=&s->aliases[i])++i;
  if(i==5 || !s->refs[i] || !s->lifetime_identity ||
     s->width!=MNM_DISPLAY_FADE_WIDTH || s->height!=MNM_DISPLAY_FADE_HEIGHT ||
     s->pitch!=2*MNM_DISPLAY_FADE_WIDTH || s->bits!=16 ||
     s->masks[0]!=0xf800 || s->masks[1]!=0x07e0 || s->masks[2]!=31 ||
     s->history_stale || s->cpu_guard || s->cpu_guard_world || s->dc || s->storage_dc ||
     s->locked!=1 || !s->lock_full || s->lock_owner!=GetCurrentThreadId() ||
     s->lock_pointer!=pixels)return 0;
  if(operation==MNM_FADE_SNAPSHOT){
   lease[0]=s->lifetime_identity;lease[1]=s->lock_serial;
   ns_copy_word_rows(words,s->width,s->pixels,s->width,s->width,s->height);
  }else{
   if(lease[0]!=s->lifetime_identity || lease[1]!=s->lock_serial)return 0;
   if(operation==MNM_FADE_COMMIT){
    ns_copy_word_rows(s->pixels,s->width,words,s->width,s->width,s->height);
   }else{
    u32 mismatch=0;
    for(u32 j=0;j<MNM_DISPLAY_FADE_WORDS;++j)mismatch+=s->pixels[j]!=words[j];
    *differences=mismatch;
   }
  }
  return 1;
 }
 return 0;
}
