#pragma once
#include "../../protocols/include/mnm/hud_composition_v11.h"

/* Synchronous, process-local call between MnmDraw and MnmScene. The aliases,
 * plane pointers and this record never enter the host wire. */
struct MnmHudCopyCall {
 const void *source,*destination;
 const u16* input;
 u16* output;
 u32 source_pitch,destination_pitch,width,height,keyed,key_low,key_high,route;
};

enum { HUD_COPY_DISPLAY = 0x6a49e0 };
enum { HUD_COPY_BEGIN, HUD_COPY_COMPARE, HUD_COPY_ENQUEUE };

static inline u32 hud_copy_class(u32 caller,int enqueue){
 static const struct {u32 queued,keyed,opaque,role;} routes[]={
  {0x4d6b96,0x4d6ba4,0x4d6bc4,MNM_HUD_COPY_PORTRAIT},
  {0x4d6c0c,0x4d6c1c,0x4d6c3e,MNM_HUD_COPY_SPELLS},
  {0x4dca79,0x4dca86,0x4dcaa5,MNM_HUD_COPY_CHAT},
  {0x4db962,0,0x4db975,MNM_HUD_COPY_TOOLTIP},
  {0x4de897,0x4de8a4,0x4de8ba,MNM_HUD_COPY_LIMIT},
  {0x463dcd,0x463ddb,0x463dec,MNM_HUD_COPY_AUXILIARY},
  {0x4d97b3,0x4d97c0,0x4d97df,MNM_HUD_COPY_AUXILIARY},
  {0x4de1f7,0x4de204,0x4de21a,MNM_HUD_COPY_AUXILIARY},
 };
 for(u32 i=0;i<sizeof routes/sizeof *routes;++i)
  if(enqueue?caller==routes[i].queued:(caller==routes[i].opaque || (routes[i].keyed && caller==routes[i].keyed)))
   return 1+routes[i].role;
 return 0;
}


static inline u32 hud_progress_copy_class(u32 caller,u32 source,u32 destination,u32 rectangle){
 if(caller==0x4dc676 && destination==HUD_COPY_DISPLAY)
  return MNM_HUD_PROGRESS_DISPLAY;
 /* These wrappers and the advancing rectangle belong to the same original
  * loading progress object. The wrappers are pinned separately at enqueue. */
 if(source<0x4e || destination!=source-0x32 || rectangle!=source-0x4e)return 0;
 if(caller==0x4dc657)return MNM_HUD_PROGRESS_DEFERRED_MERGE;
 if(caller==0x4dc662)return MNM_HUD_PROGRESS_MERGE;
 return 0;
}
