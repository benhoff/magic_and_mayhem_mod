#include "hud_copy_call.h"
int canvas_producers_display_transition(const u32*);
static u32 (WIN *display_fade_lease)(const void*,const void*,u16*,u32*,u32,u32*);
static u32 display_fade_mode;
static struct {
 const void *alias,*pixels;
 u32 lease[4];
} display_fade_reference;

static u32* display_fade_stats(void){return (u32*)((u8*)channel+MNM_DISPLAY_FADE_STATS_AT);}
static u16* display_fade_words(void){return (u16*)((u8*)channel+MNM_DISPLAY_FADE_DATA_AT);}

/* Called from the display fade splice after the game's Lock and CPU-history
 * admission. A comparison continues through the intact original loop. */
i32 WIN SceneDisplayFadeV1(const void* alias,const void* pixels,const u32* caller){
 if(!channel || !display_fade_mode || !display_fade_lease ||
    !canvas_producers_display_transition(caller))return 0;
 const u32 thread=GetCurrentThreadId();
 u32* stats=display_fade_stats();
 ++stats[MNM_FADE_ATTEMPTS];
 __sync_bool_compare_and_swap(&owner,0,thread);
 if(thread!=owner || display_fade_reference.alias || !combat_ready())goto fallback;
 const u32 width=memory(HUD_COPY_DISPLAY+16),height=memory(HUD_COPY_DISPLAY+20);
 if(width<2 || width>MNM_DISPLAY_FADE_WIDTH || !height || height>MNM_DISPLAY_FADE_HEIGHT)goto fallback;
 u32 lease[4]={0,0,(width&~1u)*height,memory(0x6e1f88)!=0};
 if(!display_fade_lease(alias,pixels,display_fade_words(),lease,MNM_FADE_SNAPSHOT,0))goto fallback;
 u32* layout=(u32*)((u8*)channel+MNM_HUD_FADE_LAYOUT_AT);
 layout[0]=lease[2];layout[1]=lease[3];
 hud_meta()[MNM_HUD_COMMAND]=MNM_HUD_DISPLAY_FADE;
 ++stats[MNM_FADE_REQUESTS];
 if(!hud_reply(stats+MNM_FADE_TIMEOUTS))goto fallback;
 if(display_fade_mode==2){
  display_fade_reference.alias=alias;display_fade_reference.pixels=pixels;
  for(u32 i=0;i<4;++i)display_fade_reference.lease[i]=lease[i];
  return -1;
 }
 if(!display_fade_lease(alias,pixels,display_fade_words(),lease,MNM_FADE_COMMIT,0))goto fallback;
 ++stats[MNM_FADE_COMMITS];
 return 1;
fallback:
 ++stats[MNM_FADE_FALLBACKS];
 return 0;
}

void WIN SceneDisplayFadeCompareV1(void){
 if(!display_fade_reference.alias || owner!=GetCurrentThreadId())return;
 u32* stats=display_fade_stats();
 u32 differences;
 if(display_fade_lease(display_fade_reference.alias,display_fade_reference.pixels,
                       display_fade_words(),display_fade_reference.lease,MNM_FADE_COMPARE,&differences)){
  ++stats[MNM_FADE_COMPARES];
  stats[MNM_FADE_COMPARED_WORDS]+=display_fade_reference.lease[2];
  stats[MNM_FADE_DIFFERENCES]+=differences;
 }else ++stats[MNM_FADE_FALLBACKS];
 display_fade_reference.alias=0;
}
