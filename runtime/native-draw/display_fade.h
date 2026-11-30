#include "../../protocols/include/mnm/hud_composition_v9.h"

static u32 ns_fade_display(const void* alias,const void* pixels,
 u16* words,u32* lease,u32 operation,u32* differences,int legacy){
 struct NsLifeGuard lifetime __attribute__((cleanup(ns_life_guard_leave)))=ns_life_guard_enter();
 if(!alias || !pixels || !words || !lease || operation>MNM_FADE_COMPARE || (operation==MNM_FADE_COMPARE && !differences))return 0;
 for(struct NsState* s=ns_owned;s;s=s->next_owned){
  if(s->pixels!=pixels)continue;
  u32 i=0;while(i<5 && alias!=&s->aliases[i])++i;
  const u32 row_words=s->width&~1u;
  const u32 format=legacy?0:lease[3];
  if(i==5 || !s->refs[i] || !s->lifetime_identity || !row_words || !s->height ||
     row_words>MNM_DISPLAY_FADE_WORDS/s->height || s->bits!=16 ||
     s->pitch<2*s->width || (s->pitch&1) ||
     (legacy && (s->width!=MNM_DISPLAY_FADE_WIDTH || s->height!=MNM_DISPLAY_FADE_HEIGHT ||
                 s->pitch!=2*MNM_DISPLAY_FADE_WIDTH)) ||
     format>1 || s->masks[0]!=(format?0x7c00:0xf800) ||
     s->masks[1]!=(format?0x03e0:0x07e0) || s->masks[2]!=31 ||
     s->history_stale || s->cpu_guard || s->cpu_guard_world || s->dc || s->storage_dc ||
     s->locked!=1 || !s->lock_full || s->lock_owner!=GetCurrentThreadId() ||
     s->lock_pointer!=pixels)return 0;
  const u32 count=row_words*s->height;
  if(!legacy && lease[2]!=count)return 0;
  if(operation==MNM_FADE_SNAPSHOT){
   lease[0]=s->lifetime_identity;lease[1]=s->lock_serial;
   ns_copy_word_rows(words,count,s->pixels,count,count,1);
  }else{
   if(lease[0]!=s->lifetime_identity || lease[1]!=s->lock_serial)return 0;
   if(operation==MNM_FADE_COMMIT){
    ns_copy_word_rows(s->pixels,count,words,count,count,1);
   }else{
    u32 mismatch=0;
    for(u32 j=0;j<count;++j)mismatch+=s->pixels[j]!=words[j];
    *differences=mismatch;
   }
  }
  return 1;
 }
 return 0;
}


__declspec(dllexport) u32 WIN NativeDrawDisplayFadeV1(const void* alias,const void* pixels,
 u16* words,u32* lease,u32 operation,u32* differences){
 return ns_fade_display(alias,pixels,words,lease,operation,differences,1);
}

__declspec(dllexport) u32 WIN NativeDrawDisplayFadeV2(const void* alias,const void* pixels,
 u16* words,u32* lease,u32 operation,u32* differences){
 return ns_fade_display(alias,pixels,words,lease,operation,differences,0);
}
