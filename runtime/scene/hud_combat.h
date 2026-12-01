#include "world_generic_state.h"
#include "hud_spell_cache.h"

static u32 (WIN *combat_patch)(const void*,const void*,const u32*,u32*,const void*,u32*);
static u32 (WIN *health_input)(const void*,u16*,u32*);
static u32 spell_mode,health_mode,mana_mode;
static struct MnmSpellPatchCache spell_cache;
static struct CombatDraw {
 u32 alias,pixels,rect[4],lease[3],layers,variant,badge;
 MnmWorldWordState word;
} combat_reference;
static u32 combat_reference_command;

static u32* combat_stats(u32 command){
 if(command==MNM_HUD_PORTRAIT_MANA)return (u32*)((u8*)channel+MNM_COMBAT_MANA_STATS_AT);
 return (u32*)((u8*)channel+MNM_COMBAT_STATS_AT)+(command-MNM_HUD_SPELL_SLOT)*MNM_COMBAT_STATS_WORDS;
}
static u32* badge_stats(void){return (u32*)((u8*)channel+MNM_COMBAT_BADGE_STATS_AT);}
static void combat_extra_count(u32 count){*(u32*)((u8*)channel+MNM_COMBAT_EXTRA_AT)=count;}
static u32* combat_meta(void){return (u32*)((u8*)channel+MNM_COMBAT_META_AT);}
static void* combat_reply(void){return (u8*)channel+MNM_COMBAT_REPLY_AT;}
static int combat_ready(void){
 return owner==GetCurrentThreadId() && !active && !tooltip_reference && !portrait_reference &&
        !combat_reference_command && hud_idle();
}
static void combat_record_variant(u32 command,u32 variant,u32* stats){
 if(command==MNM_HUD_SPELL_SLOT){
  stats[MNM_COMBAT_GRAY_OR_GAIN]+=variant==2;
 }else if(command==MNM_HUD_PORTRAIT_HEALTH){
  stats[MNM_COMBAT_GRAY_OR_GAIN]+=variant==MNM_HEALTH_GAIN;
  stats[MNM_COMBAT_HEALTH_LOSSES]+=variant==MNM_HEALTH_LOSS;
 }
}
static int combat_send(u32 command,u32 mode,struct CombatDraw* draw,u32* stats){
 struct MnmSpellPaintKey key;
 int cacheable=0;
 const void* patch=0;
 if(command==MNM_HUD_SPELL_SLOT && mode==1){
  const struct MnmSpellPaint paint={
   {draw->rect[0],draw->rect[1],draw->rect[2],draw->rect[3]},draw->layers,draw->badge,
   (u8*)channel+MNM_COMBAT_SOURCE_AT,(u8*)channel+MNM_COMBAT_EXTRA_FRAMES_AT};
  cacheable=mnm_spell_paint_key(&paint,&key);
  if(cacheable)patch=mnm_spell_cache_find(&spell_cache,&key);
 }
 const int fresh=patch==0;
 if(fresh){
  hud_meta()[MNM_HUD_COMMAND]=command;
  ++stats[MNM_COMBAT_REQUESTS];
  if(!hud_reply(stats+MNM_COMBAT_TIMEOUTS))return 5;
  patch=combat_reply();
 }
 if(mode==2){
  bytes_copy(&combat_reference,draw,sizeof *draw);
  combat_reference_command=command;
  return 0;
 }
 if(!combat_patch((void*)draw->alias,(void*)draw->pixels,draw->rect,draw->lease,patch,0))return 6;
 if(cacheable && fresh)mnm_spell_cache_store(&spell_cache,&key,patch,bytes_copy);
 ++stats[MNM_COMBAT_COMMITS];
 stats[MNM_COMBAT_NATIVE_LAYERS]+=draw->layers+draw->badge;
 if(draw->badge){
  ++badge_stats()[MNM_COMBAT_BADGE_COMMITS];
  badge_stats()[MNM_COMBAT_BADGE_SKIPPED_DIGITS]+=draw->badge;
 }
 combat_record_variant(command,draw->variant,stats);
 return 0;
}

static int combat_spell_plan(const u32* saved,const u8* fx,u32 slot,struct CombatDraw* draw){
 const u32 state=memory(slot+0x39),overlay=memory(slot+0x3d),asset=memory(slot+0x55);
 const u32 gray=overlay==2;
 if(state>2 || overlay>2 || !readable(asset,16))return 0;
 if(gray && ((memory(0x6e1f7c)&65535)!=0xf800 || (memory(0x6e1f7e)&65535)!=0x07e0 ||
             (memory(0x6e1f80)&65535)!=31))return 0;
 u32 frame_ids[3]={memory(slot+0x59+(gray?0:4*state)),overlay==1?memory(slot+0x69):0xffffffffu,memory(slot+0x65)};
 if(frame_ids[0]==0xffffffffu)frame_ids[0]=memory(slot+0x59);
 const u32 atlas=memory(asset);
 if(!readable(atlas,24) || memory(atlas)!=0x00525053 || memory(atlas+8)!=4 || memory(atlas+16))return 0;
 const u32 bytes=memory(atlas+4),count=memory(atlas+12);
 if(!count || count>2048 || bytes>4*1024*1024 || bytes<24+4*count+48 ||
    !readable(atlas,bytes) || memory(asset+8)!=atlas+24 || memory(asset+12)!=atlas+24+4*count)return 0;
 const u32 backend=memory(0x6903dc),base=24+4*count;
 u32 before[16];
 bytes_copy(before,(const void*)0x5f1e50,sizeof before);
 bytes_copy(draw->word.backend.words,before,sizeof before);
 for(u32 i=0;i<3;++i){
  u32 id=frame_ids[i];
  if(id==0xffffffffu)continue;
  if(id>=count)return 0;
  const u32 offset=memory(atlas+24+4*id);
  if(offset>bytes-base-48)return 0;
  const u32 frame=atlas+base+offset,length=memory(frame);
  if(length<48 || length>MNM_COMBAT_FRAME_BYTES || length>bytes-base-offset ||
     !memory(frame+4) || !memory(frame+8) || memory(frame+4)>128 || memory(frame+8)>128 ||
     memory(frame+28)!=0xffffffffu)return 0;
  if(!gray){
   const MnmWordBackendInput input={(void*)frame,length,frame,draw->pixels,draw->rect[2],draw->rect[3],
       draw->lease[2]/2,backend-0x400000,(i32)draw->rect[0],(i32)draw->rect[1],(i32)saved[1],(i32)saved[4]};
   if(mnm_world_word_prepare(&input,before,fx,&draw->word))return 0;
   bytes_copy(before,draw->word.backend.words,sizeof before);
  }
  u8* record=(u8*)channel+MNM_COMBAT_SOURCE_AT+draw->layers*MNM_COMBAT_FRAME_RECORD;
  const u32 header[]={length,saved[1],saved[4],gray?MNM_COMBAT_FRAME_GRAYSCALE:MNM_COMBAT_FRAME_COLOUR},zero=0;
  bytes_copy(record,header,sizeof header);
  bytes_copy(record+16,(const void*)frame,length);
  bytes_copy(record+16+28,&zero,4);
  ++draw->layers;
 }
 return draw->layers!=0;
}

struct CombatAtlas {u32 count,table,base,extent,palette_node,palette;};
static int combat_extra_atlas(u32 asset,u32 count,u32 indexed,struct CombatAtlas* out){
 const u32 atlas=memory(asset);
 if(!readable(atlas,24) || memory(atlas)!=0x00525053 || memory(atlas+8)!=4 ||
    memory(atlas+12)!=count || memory(atlas+16)!=indexed)return 0;
 const u32 bytes=memory(atlas+4),table=24+768*indexed,start=table+4*count;
 if(bytes<start+48 || bytes>4*1024*1024 || !readable(atlas,bytes) ||
    memory(asset+8)!=atlas+table || memory(asset+12)!=atlas+start)return 0;
 u32 node=0,palette=0;
 if(indexed){
  /* The original mana calls pass shade and palette ordinal zero. */
  node=memory(asset+16);
  if(!readable(node,12) || memory(node+4)>7 || memory(node+8)>127)return 0;
  const u32 offset=12+memory(node+8)*MNM_COMBAT_MANA_PALETTE_BYTES;
  if(node>~0u-offset || !readable(node+offset,MNM_COMBAT_MANA_PALETTE_BYTES))return 0;
  palette=node+offset;
 }
 *out=(struct CombatAtlas){count,atlas+table,atlas+start,bytes-start,node,palette};
 return 1;
}

static int combat_extra_frame(const struct CombatAtlas* atlas,u32 id,i32 x,i32 y,
 const u8* fx,struct CombatDraw* draw,u32 index,u32 selector,const u32 raster_y[2]){
 if(id>=atlas->count || index>=MNM_COMBAT_MANA_MAX)return 0;
 const u32 offset=memory(atlas->table+4*id);
 if(offset>atlas->extent-48)return 0;
 const u32 frame=atlas->base+offset,length=memory(frame),w=memory(frame+4),h=memory(frame+8);
 if(length<48 || length>MNM_COMBAT_EXTRA_FRAME_BYTES || length>atlas->extent-offset ||
    !w || w>128 || !h || h>128 || memory(frame+28)!=(selector?atlas->palette_node:0xffffffffu))return 0;
 /* Prove that the smaller patch discards none of the original paint. The
  * raster model still uses the clip the game installed during its Lock. */
 const long long top=(long long)y-(i32)memory(frame+16);
 if((draw->rect[1]!=raster_y[0] && top<draw->rect[1]) ||
    (draw->rect[3]!=raster_y[1] && top+h>draw->rect[3]))return 0;
 if(selector){
  const u32 backend=memory(0x6c4e3c);
  if(backend!=0x5947b2 && backend!=0x59521a)return 0;
  const MnmWorldGenericInput input={(const u8*)frame,length,frame,draw->pixels,
      draw->rect[2],raster_y[1],draw->lease[2]/2,backend==0x59521a,1,
      (i32)draw->rect[0],(i32)raster_y[0],x,y};
  MnmWorldGenericState state;
  if(mnm_world_generic_prepare(&input,draw->word.backend.words,fx,&state) || (state.eax&65535))return 0;
  bytes_copy(draw->word.backend.words,state.words,sizeof state.words);
  draw->word.positive|=state.clear_c1;
 }else{
  const MnmWordBackendInput input={(const u8*)frame,length,frame,draw->pixels,draw->rect[2],raster_y[1],
      draw->lease[2]/2,memory(0x6903dc)-0x400000,(i32)draw->rect[0],(i32)raster_y[0],x,y};
  u32 before[16];
  bytes_copy(before,draw->word.backend.words,sizeof before);
  const u32 positive=draw->word.positive;
  if(mnm_world_word_prepare(&input,before,fx,&draw->word))return 0;
  draw->word.positive|=positive;
 }
 u8* record=(u8*)channel+MNM_COMBAT_EXTRA_FRAMES_AT+index*MNM_COMBAT_EXTRA_FRAME_RECORD;
 const u32 header[]={length,(u32)x,(u32)y,selector},zero=0;
 bytes_copy(record,header,sizeof header);
 bytes_copy(record+16,(const void*)frame,length);
 bytes_copy(record+16+28,&zero,4);
 return 1;
}

static int combat_spell_badge(const u32* saved,const u8* fx,u32 slot,struct CombatDraw* draw){
 const i32 count=(i32)memory(slot+0x7a);
 if(draw->variant==2 || count<=1 || !memory(0x6593e0))return 1;
 struct CombatAtlas atlas;
 if(!combat_extra_atlas(0x6593e0,38,0,&atlas))return 0;
 char digits[MNM_COMBAT_BADGE_MAX];
 const u32 n=(u32)(decimal(digits,(u32)count)-digits);
 const u32 raster_y[]={draw->rect[1],draw->rect[3]};
 for(u32 i=0;i<n;++i){
  const long long x=(long long)(i32)saved[1]+15+5*i,y=(long long)(i32)saved[4]+5;
  if(x<-4096 || x>4096 || y<-4096 || y>4096 ||
     !combat_extra_frame(&atlas,(u32)(digits[i]-' '),(i32)x,(i32)y,fx,draw,i,0,raster_y))return 0;
 }
 draw->badge=n;
 ++badge_stats()[MNM_COMBAT_BADGE_PLANS];
 return 1;
}

int hud_spell_slot(u32* saved,u8* fx){
 const u32 last_error=GetLastError();
 const u32 command=MNM_HUD_SPELL_SLOT,slot=saved[2];
 u32* stats=combat_stats(command);
 ++stats[MNM_COMBAT_ATTEMPTS];
 u32 refusal=1;
 if(!combat_ready() || memory(0x6e1f88))goto fallback;
 refusal=2;
 if(!readable(slot,0xc6) || memory(slot)!=0x5c6e4c || memory(slot+0x3d)>2)goto fallback;
 const u32 wrapper=memory(slot+0x31);
 if(!readable(wrapper,0x28))goto fallback;
 struct CombatDraw draw={0};
 draw.alias=memory(wrapper+4);draw.pixels=saved[15];
 draw.variant=memory(slot+0x3d);
 draw.rect[0]=memory(0x6e0008);draw.rect[1]=memory(0x6cbb6c);
 draw.rect[2]=memory(0x6a49b8);draw.rect[3]=memory(0x656618);
 refusal=3;
 if(!draw.pixels || draw.pixels!=memory(0x658174) ||
    !combat_patch((void*)draw.alias,(void*)draw.pixels,draw.rect,draw.lease,0,0) ||
    (draw.lease[2]&1) || draw.lease[2]/2!=memory(0x6a2dc8))goto fallback;
 refusal=4;
 if(!combat_spell_plan(saved,fx,slot,&draw) || !combat_spell_badge(saved,fx,slot,&draw))goto fallback;
 u32* meta=combat_meta();
 bytes_copy(meta,draw.rect,sizeof draw.rect);
 meta[MNM_COMBAT_COUNT]=draw.layers;
 combat_extra_count(draw.badge);
 refusal=combat_send(command,spell_mode,&draw,stats);
 if(refusal)goto fallback;
 if(spell_mode!=2){
  bytes_copy((void*)0x5f1e50,draw.word.backend.words,sizeof draw.word.backend.words);
  if(draw.word.positive)fx[3]&=(u8)~2u;
 }
 SetLastError(last_error);return spell_mode==2?0:draw.variant==2?2:1;
fallback:
 stats[MNM_COMBAT_REFUSAL]=refusal;
 ++stats[MNM_COMBAT_FALLBACKS];
 SetLastError(last_error);return 0;
}

int hud_mana(u32* saved,u8* fx){
 const u32 last_error=GetLastError(),command=MNM_HUD_PORTRAIT_MANA,portrait=saved[1];
 u32* stats=combat_stats(command);
 ++stats[MNM_COMBAT_ATTEMPTS];
 u32 refusal=1;
 if(!combat_ready() || memory(0x6e1f88))goto fallback;
 const u32 low=saved[13],high=saved[14];
 refusal=2;
 if(low>high || high>MNM_COMBAT_MANA_MAX || !readable(portrait,0x1f3) ||
    memory(portrait)!=0x5c6e38)goto fallback;
 const u32 previous_low=memory(portrait+0xdb),previous_high=memory(portrait+0xdf);
 if(previous_low>MNM_COMBAT_MANA_MAX || previous_high>MNM_COMBAT_MANA_MAX)goto fallback;
 const u32 starts[]={previous_low,low,high}, ends[]={low,high,previous_high};
 if(previous_low>=low && low==high && high>=previous_high){SetLastError(last_error);return 0;}
 struct CombatDraw draw={0};
 draw.alias=memory(0x6a4646);draw.pixels=saved[15];
 enum { MANA_X=82, MANA_Y=10 };
 draw.rect[0]=memory(0x6e0008);draw.rect[2]=memory(0x6a49b8);
 const u32 raster_y[]={memory(0x6cbb6c),memory(0x656618)};
 draw.rect[1]=raster_y[0]<MANA_Y?MANA_Y:raster_y[0];
 const u32 bottom=raster_y[1];
 if(draw.rect[1]>=bottom || bottom>2048)goto fallback;
 draw.rect[3]=bottom-draw.rect[1]>MNM_COMBAT_EDGE_MAX?draw.rect[1]+MNM_COMBAT_EDGE_MAX:bottom;
 refusal=3;
 if(!draw.pixels || draw.pixels!=memory(0x658174) ||
    !combat_patch((void*)draw.alias,(void*)draw.pixels,draw.rect,draw.lease,0,0) ||
    (draw.lease[2]&1) || draw.lease[2]/2!=memory(0x6a2dc8))goto fallback;
 refusal=4;
 bytes_copy(draw.word.backend.words,(const void*)0x5f1e50,sizeof draw.word.backend.words);
 for(u32 band=0;band<MNM_COMBAT_MANA_BANDS;++band){
  if(starts[band]>=ends[band])continue;
  struct CombatAtlas atlas;
  if(!combat_extra_atlas(portrait+0x5b+36*band,MNM_COMBAT_MANA_MAX,1,&atlas))goto fallback;
  bytes_copy((u8*)channel+MNM_COMBAT_MANA_PALETTES_AT+MNM_COMBAT_MANA_PALETTE_BYTES*band,
             (const void*)atlas.palette,MNM_COMBAT_MANA_PALETTE_BYTES);
  for(u32 i=starts[band];i<ends[band];++i){
   if(!combat_extra_frame(&atlas,i,MANA_X,MANA_Y,fx,&draw,draw.layers,band+1,raster_y))goto fallback;
   ++draw.layers;
  }
 }
 u32* meta=combat_meta();
 bytes_copy(meta,draw.rect,sizeof draw.rect);
 meta[MNM_COMBAT_COUNT]=0;
 combat_extra_count(draw.layers);
 refusal=combat_send(command,mana_mode,&draw,stats);
 if(refusal)goto fallback;
 if(mana_mode!=2){
  bytes_copy((void*)0x5f1e50,draw.word.backend.words,sizeof draw.word.backend.words);
  if(draw.word.positive)fx[3]&=(u8)~2u;
  saved[2]=high;
 }
 SetLastError(last_error);return mana_mode!=2;
fallback:
 stats[MNM_COMBAT_REFUSAL]=refusal;
 ++stats[MNM_COMBAT_FALLBACKS];
 SetLastError(last_error);return 0;
}

static int hud_health(u32* saved,u32 full){
 const u32 last_error=GetLastError(),command=MNM_HUD_PORTRAIT_HEALTH,portrait=full?saved[0]:saved[1];
 u32* stats=combat_stats(command);
 ++stats[MNM_COMBAT_ATTEMPTS];
 u32 refusal=1;
 if(!combat_ready() || memory(0x6e1ee4) || memory(0x6e1f88))goto fallback;
 refusal=2;
 const u32 filled=saved[7];
 if(filled>MNM_HEALTH_WIDTH || !readable(portrait,0x1f3) || !memory(portrait+0x1ef))goto fallback;
 const u32 split=MNM_HEALTH_WIDTH-filled;
 const u32 mode=full?MNM_HEALTH_FULL:(i32)saved[0]<(i32)memory(portrait+0xc7)?MNM_HEALTH_LOSS:MNM_HEALTH_GAIN;
 /* Preserve the original no-copy branch at the fully filled/empty ends. */
 if((mode==MNM_HEALTH_LOSS && !split) || (mode==MNM_HEALTH_GAIN && split==MNM_HEALTH_WIDTH)){
  SetLastError(last_error);return 0;
 }
 struct CombatDraw draw={0};
 draw.alias=memory(0x6a464a);
 draw.rect[0]=102;draw.rect[1]=30;draw.rect[2]=182;draw.rect[3]=110;
 draw.layers=mode==MNM_HEALTH_FULL && split && filled?2:1;
 draw.variant=mode;
 const u32 source=memory(portrait+0x31);
 u32 key[2];
 refusal=3;
 if(!source || source==draw.alias ||
    !combat_patch((void*)draw.alias,0,draw.rect,draw.lease,0,0) ||
    !health_input((void*)source,(u16*)((u8*)channel+MNM_COMBAT_SOURCE_AT),key))goto fallback;
 u32* meta=combat_meta();
 bytes_copy(meta,draw.rect,sizeof draw.rect);
 meta[MNM_COMBAT_COUNT]=split;
 meta[MNM_COMBAT_MODE]=mode;
 meta[MNM_COMBAT_KEY_LOW]=key[0];meta[MNM_COMBAT_KEY_HIGH]=key[1];
 refusal=combat_send(command,health_mode,&draw,stats);
 if(refusal)goto fallback;
 SetLastError(last_error);return health_mode!=2;
fallback:
 stats[MNM_COMBAT_REFUSAL]=refusal;
 ++stats[MNM_COMBAT_FALLBACKS];
 SetLastError(last_error);return 0;
}

int hud_health_full(u32* saved,u8* fx){(void)fx;return hud_health(saved,1);}
int hud_health_delta(u32* saved,u8* fx){(void)fx;return hud_health(saved,0);}

void hud_combat_compare(void){
 const u32 command=combat_reference_command;
 if(!command || owner!=GetCurrentThreadId())return;
 const u32 last_error=GetLastError();
 combat_reference_command=0;
 struct CombatDraw* draw=&combat_reference;
 u32* stats=combat_stats(command);
 u32 differences;
 stats[MNM_COMBAT_REFERENCE_LAYERS]+=draw->layers+draw->badge;
 if(combat_patch((void*)draw->alias,(void*)draw->pixels,draw->rect,draw->lease,combat_reply(),&differences)){
  ++stats[MNM_COMBAT_COMPARES];
  stats[MNM_COMBAT_WORDS_COMPARED]+=*(const u32*)combat_reply();
  stats[MNM_COMBAT_DIFFERENCES]+=differences;
  combat_record_variant(command,draw->variant,stats);
  if(draw->badge)++badge_stats()[MNM_COMBAT_BADGE_COMPARES];
  if(command!=MNM_HUD_PORTRAIT_HEALTH)for(u32 i=0;i<16;++i)
   if(((const u32*)0x5f1e50)[i]!=draw->word.backend.words[i])++stats[MNM_COMBAT_WORKSPACE_DIFFS];
 }else stats[MNM_COMBAT_REFUSAL]=7;
 SetLastError(last_error);
}
