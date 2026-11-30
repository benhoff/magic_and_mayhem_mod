#include "hud_copy_call.h"
#include "world_source_copy.h"

u32 canvas_hud_copy_route(const struct MnmHudCopyCall*);
static u32 hud_copy_mode;
static const struct MnmHudCopyCall* hud_copy_reference;
static u32* hud_copy_reference_stats;
static u16 hud_copy_expected[MNM_HUD_COPY_MAX_WORDS];

static u32* hud_copy_stats(u32 route){
 if(route>=MNM_HUD_PROGRESS_MERGE)
  return (u32*)((u8*)channel+MNM_HUD_PROGRESS_STATS_AT)+(route-MNM_HUD_PROGRESS_MERGE)*MNM_HUD_COPY_STATS_WORDS;
 return (u32*)((u8*)channel+MNM_HUD_COPY_STATS_AT)+(route-1)*MNM_HUD_COPY_STATS_WORDS;
}

static void hud_copy_rows(u16* out,const u16* in,u32 in_pitch,u32 width,u32 height){
 for(u32 y=0;y<height;++y)
  mnm_world_source_copy((u8*)(out+y*width),(const u8*)(in+y*in_pitch),2*width,1);
}

static int hud_copy_validate(const u16* runs,u32 count,u32 w,u32 h){
 if(count>MNM_HUD_COPY_MAX_RUNS)return 0;
 u32 end=0;
 for(u32 i=0;i<count;++i,runs+=3){
  const u32 y=runs[0],x=runs[1],length=runs[2],offset=y*w+x;
  if(y>=h || x>=w || !length || length>w-x || offset<end)return 0;
  end=offset+length;
 }
 return 1;
}

static void hud_copy_apply(u16* out,u32 pitch,const u16* source,u32 source_pitch,const u16* runs,u32 count){
 for(u32 i=0;i<count;++i,runs+=3){
  const u32 y=runs[0],x=runs[1];
  mnm_world_source_copy((u8*)(out+y*pitch+x),(const u8*)(source+y*source_pitch+x),2*runs[2],1);
 }
}

i32 WIN SceneHudCopyV1(const struct MnmHudCopyCall* c,u32 phase){
 if(!channel || !hud_copy_mode)return 0;
 if(phase==HUD_COPY_ENQUEUE){
  if((c->route>MNM_HUD_COPY_CLASSES && c->route<=2*MNM_HUD_COPY_CLASSES) ||
     c->route==MNM_HUD_PROGRESS_DEFERRED_MERGE)
   ++hud_copy_stats(c->route)[MNM_HUD_COPY_ENQUEUES];
  return 0;
 }
 if(phase==HUD_COPY_COMPARE){
  if(__atomic_load_n(&owner,__ATOMIC_ACQUIRE)!=GetCurrentThreadId() || hud_copy_reference!=c)return 0;
  u32* stats=hud_copy_reference_stats;
  u32 differences=0;
  for(u32 y=0;y<c->height;++y)
   for(u32 x=0;x<c->width;++x)
    differences+=c->output[y*c->destination_pitch+x]!=hud_copy_expected[y*c->width+x];
  ++stats[MNM_HUD_COPY_COMPARES];
  stats[MNM_HUD_COPY_WORDS]+=c->width*c->height;
  stats[MNM_HUD_COPY_DIFFERENCES]+=differences;
  hud_copy_reference=0;
  return 0;
 }
 if(phase!=HUD_COPY_BEGIN || !c->input || !c->output ||
    !c->width || c->width>MNM_HUD_COPY_MAX_WIDTH || !c->height || c->height>MNM_HUD_COPY_MAX_HEIGHT ||
    c->source_pitch<c->width || c->destination_pitch<c->width)return 0;
 const u32 route=c->route?c->route:canvas_hud_copy_route(c);
 if(!route || route>MNM_HUD_PROGRESS_DISPLAY ||
    (route>=MNM_HUD_PROGRESS_MERGE &&
     (c->keyed || c->width>MNM_HUD_PROGRESS_WIDTH || c->height!=MNM_HUD_PROGRESS_HEIGHT)))return 0;
 const u32 thread=GetCurrentThreadId();
 __sync_bool_compare_and_swap(&owner,0,thread);
 if(owner!=thread)return 0;
 u32* stats=hud_copy_stats(route);
 ++stats[MNM_HUD_COPY_ATTEMPTS];
 if(!combat_ready() || card_pending || display_fade_reference.alias || hud_copy_reference)goto fallback;
 u32* meta=(u32*)((u8*)channel+MNM_HUD_COPY_META_AT);
 u16* source=(u16*)((u8*)channel+MNM_HUD_COPY_SOURCE_AT);
 const u16* runs=(const u16*)((u8*)channel+MNM_HUD_COPY_RUNS_AT);
 meta[MNM_HUD_COPY_WIDTH]=c->width;meta[MNM_HUD_COPY_HEIGHT]=c->height;meta[MNM_HUD_COPY_KEYED]=c->keyed;
 meta[MNM_HUD_COPY_KEY_LOW]=c->key_low;meta[MNM_HUD_COPY_KEY_HIGH]=c->key_high;
 if(c->keyed)hud_copy_rows(source,c->input,c->source_pitch,c->width,c->height);
 hud_meta()[MNM_HUD_COMMAND]=MNM_HUD_FINAL_COPY;
 ++stats[MNM_HUD_COPY_REQUESTS];
 if(!hud_reply(stats+MNM_HUD_COPY_TIMEOUTS))goto fallback;
 const u32 count=meta[MNM_HUD_COPY_RUN_COUNT];
 if(!hud_copy_validate(runs,count,c->width,c->height))goto fallback;
 stats[MNM_HUD_COPY_RUNS]+=count;
 const u16* input=c->keyed?source:c->input;
 const u32 input_pitch=c->keyed?c->width:c->source_pitch;
 if(hud_copy_mode==2){
  hud_copy_rows(hud_copy_expected,c->output,c->destination_pitch,c->width,c->height);
  hud_copy_apply(hud_copy_expected,c->width,input,input_pitch,runs,count);
  hud_copy_reference=c;
  hud_copy_reference_stats=stats;
  return 0;
 }
 hud_copy_apply(c->output,c->destination_pitch,input,input_pitch,runs,count);
 ++stats[MNM_HUD_COPY_COMMITS];
 return 1;
fallback:
 ++stats[MNM_HUD_COPY_FALLBACKS];
 return 0;
}
