#include "../../protocols/include/mnm/hud_composition_v10.h"

static u32 ns_chat_console_tile(const void* source,const void* unlock,const void* pixels,
 const u16* tile,u32* differences,u32* identity,u32 background){
 if(background>MNM_CARD_BACKGROUND_FILL)return 0;
 const u32 width=background==MNM_CARD_BACKGROUND_FILL?MNM_CARD_FILL_WIDTH:MNM_CARD_WIDTH;
 const u32 height=background==MNM_CARD_BACKGROUND_FILL?MNM_CARD_FILL_HEIGHT:MNM_CARD_HEIGHT;
 struct NsLifeGuard lifetime __attribute__((cleanup(ns_life_guard_leave)))=ns_life_guard_enter();
 struct NsState* s=ns_control_limit_surface(source,width,height);
 if(!s || !identity || !s->lifetime_identity || s!=ns_control_limit_surface(unlock,width,height) ||
    s->pitch!=width*2 || s->history_stale || s->cpu_guard || s->cpu_guard_world ||
    s->dc || s->storage_dc || s->clipper)return 0;
 if(!tile){
  if(pixels || ns_borrowed(s))return 0;
  *identity=s->lifetime_identity;
  return 1;
 }
 if(*identity!=s->lifetime_identity)return 0;
 if(differences){
  if(pixels || ns_borrowed(s))return 0;
  struct NsObject* alias=(struct NsObject*)source;
  u32 desc[31];desc[0]=alias->kind==3?124:108;
  if(ns_lock(alias,0,desc,0x10,0))return 0;
  u32 mismatch=0;
  for(u32 i=0;i<width*height;++i)mismatch+=s->pixels[i]!=tile[i];
  if(ns_unlock(alias,0))ExitProcess(126);
  *differences=mismatch;
  return 1;
 }
 if(!pixels || s->pixels!=pixels || s->lock_pointer!=pixels || !s->lock_full ||
    s->lock_owner!=GetCurrentThreadId() || s->locked!=1)return 0;
 ns_copy_word_rows(s->pixels,width,tile,width,width,height);
 return 1;
}


__declspec(dllexport) u32 WIN NativeDrawChatConsoleV7(const void* source,
 const void* unlock,const void* pixels,const u16* tile,u32* differences,u32* identity){
 return ns_chat_console_tile(source,unlock,pixels,tile,differences,identity,MNM_CARD_BACKGROUND_PCX);
}

__declspec(dllexport) u32 WIN NativeDrawChatConsoleV10(const void* source,
 const void* unlock,const void* pixels,const u16* tile,u32* differences,u32* identity,u32 background){
 return ns_chat_console_tile(source,unlock,pixels,tile,differences,identity,background);
}
