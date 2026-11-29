#include "../../protocols/include/mnm/hud_composition_v6.h"

static struct NsObject* ns_combat_object(const void* alias) {
 for(struct NsState* s=ns_owned;s;s=s->next_owned){
  if(!s->lifetime_identity || s->bits!=16 ||
     s->masks[0]!=0xf800 || s->masks[1]!=0x07e0 || s->masks[2]!=31 ||
     s->history_stale || s->cpu_guard || s->cpu_guard_world ||
     s->dc || s->storage_dc || s->clipper)continue;
  for(u32 i=0;i<5;++i)
   if(alias==&s->aliases[i] && s->refs[i])return &s->aliases[i];
 }
 return 0;
}

/* The spell callback carries its original full Lock. The health rail uses
 * a fresh Lock on the stable offscreen destination after host composition. */
__declspec(dllexport) u32 WIN NativeDrawHudCombatPatchV6(const void* alias,const void* pixels,
 const u32* rect,u32* lease,const void* patch,u32* differences){
 struct NsLifeGuard lifetime __attribute__((cleanup(ns_life_guard_leave)))=ns_life_guard_enter();
 struct NsObject* object=ns_combat_object(alias);
 if(!object || !rect || !lease)return 0;
 struct NsState* s=object->state;
 i32 checked[4];
 if(!ns_rectangle(s,(const i32*)rect,checked))return 0;
 const u32 w=rect[2]-rect[0],h=rect[3]-rect[1];
 if(w>MNM_COMBAT_EDGE_MAX || h>MNM_COMBAT_EDGE_MAX)return 0;
 if(pixels){
  if(s->pixels!=pixels || s->lock_pointer!=pixels || s->locked!=1 ||
     s->lock_owner!=GetCurrentThreadId() || !s->lock_full)return 0;
 }else if(ns_borrowed(s))return 0;
 if(!patch){
  lease[0]=s->lifetime_identity;lease[1]=s->lock_serial;lease[2]=s->pitch;
  return 1;
 }
 if(lease[0]!=s->lifetime_identity || lease[1]!=s->lock_serial || lease[2]!=s->pitch)return 0;
 const u8* mask=(const u8*)patch+4;
 const u16* words=(const u16*)(mask+MNM_COMBAT_WORDS);
 u32 count=0;
 for(u32 i=0;i<w*h;++i){if(mask[i]>1)return 0;count+=mask[i];}
 if(count!=*(const u32*)patch)return 0;
 if(!pixels){
  u32 desc[31];desc[0]=object->kind==3?124:108;
  if(ns_lock(object,0,desc,differences?0x10:0,0))return 0;
 }
 u32 mismatch=0;
 for(u32 y=0;y<h;++y)for(u32 x=0;x<w;++x){
  const u32 index=y*w+x;
  if(!mask[index])continue;
  if(differences)mismatch+=ns_read(s,rect[0]+x,rect[1]+y)!=words[index];
  else ns_write(s,rect[0]+x,rect[1]+y,words[index]);
 }
 if(!pixels && ns_unlock(object,0))ExitProcess(126);
 if(differences)*differences=mismatch;
 return 1;
}

__declspec(dllexport) u32 WIN NativeDrawHudHealthInputV6(const void* alias,u16* output,u32* key){
 struct NsLifeGuard lifetime __attribute__((cleanup(ns_life_guard_leave)))=ns_life_guard_enter();
 struct NsObject* object=ns_combat_object(alias);
 if(!object || !output || !key)return 0;
 struct NsState* s=object->state;
 if(ns_borrowed(s) || s->width<MNM_HEALTH_SOURCE_WIDTH || s->height<MNM_HEALTH_WIDTH ||
    !s->key_set || s->key_low>s->key_high || s->key_high>65535)return 0;
 u32 desc[31];desc[0]=object->kind==3?124:108;
 if(ns_lock(object,0,desc,0x10,0))return 0;
 const u16* pixels=(const u16*)(s->pixels_alias?s->pixels_alias:s->pixels);
 for(u32 y=0;y<MNM_HEALTH_WIDTH;++y){
  const u16* row=pixels+y*(s->pitch/2);
  for(u32 x=0;x<MNM_HEALTH_SOURCE_WIDTH;++x)*output++=row[x];
 }
 key[0]=s->key_low;key[1]=s->key_high;
 if(ns_unlock(object,0))ExitProcess(126);
 return 1;
}
