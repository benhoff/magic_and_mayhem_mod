/* Offscreen Chat Console. The original Lock, bind, Unlock and later copy
 * stay live. Prepared labels use the same private layout receiver as the HUD. */
static u32 (WIN *card_tile)(const void*,const void*,const void*,const u16*,u32*,u32*);
static u32 card_mode,card_pending,card_owner,card_identity;

static u32 card_font,card_lines,card_icons,card_glyphs,card_backend,card_before[16];
static struct {u32 frame,bytes,x;} card_frames[3];
static MnmWorldWordState card_word;

static u32* card_paint_meta(void){return (u32*)((u8*)channel+MNM_CARD_PAINT_META_AT);}
static u8* card_record(u32 index){
 return (u8*)channel+MNM_CARD_PAINT_AT+index*MNM_CONTROL_LIMIT_RECORD_BYTES;
}

static int card_plan_labels(u32 object,const u8* fx,u32 thread){
 const u32 atlas=memory(object+0xb3);
 if(!readable(atlas,24) || memory(atlas)!=0x00525053 || memory(atlas+8)!=4 || memory(atlas+16))return 1;
 const u32 bytes=memory(atlas+4),count=memory(atlas+12);
 if(!count || count>2048 || bytes<24+count*4+48 || bytes>4*1024*1024 ||
    !readable(atlas,bytes) || memory(object+0xbb)!=atlas+24 ||
    memory(object+0xbf)!=atlas+24+count*4)return 2;
 __sync_bool_compare_and_swap(&owner,0,thread);
 card_font=memory(object+0xdb);
 if(owner!=thread)return 3;
 if(!prepare_plan(card_font,fx,card_record(0),MNM_CARD_PAINT_MAX,MNM_CARD_WIDTH,MNM_CARD_HEIGHT))
  return 4;
 card_backend=memory(0x6903dc);
 if(card_backend!=0x596cb8 && card_backend!=0x597086)return 5;
 bytes_copy(card_before,(const void*)0x5f1e50,sizeof card_before);
 for(u32 slot=0;slot<3;++slot){
  if(memory(object+0x10c+4*slot)==~0u)continue;
  const u32 index=memory(object+0x118+4*slot),variant=memory(object+0x124+4*slot);
  if(index>=count || variant>=count || card_icons+card_glyphs>=MNM_CARD_PAINT_MAX)return 6;
  const u32 frame_index=index*2+variant<count?index*2+variant:0;
  const u32 prefix=24+count*4,at=memory(atlas+24+frame_index*4);
  if(at>bytes-prefix-48)return 7;
  const u32 frame=atlas+prefix+at,extent=memory(frame),x=16+slot*134;
  if(extent<48 || extent>bytes-prefix-at || extent>MNM_CONTROL_LIMIT_FRAME_BYTES ||
     memory(frame+4)!=16 || memory(frame+8)!=16 || memory(frame+28)!=~0u)return 8;
  const u32 label_offset=0xdf+15*slot;
  char* label=(char*)(object+label_offset);
  const u32 label_capacity=0x130-label_offset;
  u32 length=0;
  while(length<label_capacity && label[length])++length;
  if(length==label_capacity)return 9;

  u8* icon=card_record(card_icons+card_glyphs);
  const u32 header[24]={[2]=MNM_PRODUCER_RASTER,[8]=x,[9]=16,[12]=MNM_CARD_WIDTH,
                           [13]=MNM_CARD_HEIGHT,[15]=8,[19]=extent};
  bytes_copy(icon,header,sizeof header);
  bytes_copy(icon+96,(const void*)frame,extent);
  const u32 zero=0;
  bytes_copy(icon+96+28,&zero,4);
  card_frames[card_icons].frame=frame;
  card_frames[card_icons].bytes=extent;
  card_frames[card_icons++].x=x;

  const u32 bounds[]={x+16,16,MNM_CARD_WIDTH-16,MNM_CARD_HEIGHT-16};
  plan_records=card_record(card_icons+card_glyphs);
  plan_capacity=MNM_CARD_PAINT_MAX-card_icons-card_glyphs;
  plan_count=0;
  dry_layout(label,bounds,0x10);
  card_lines=memory((u32)font_trial+FONT_LINES);
  if(plan_refused || card_lines>8)return 10;
  for(u32 i=0;i<plan_count;++i)
   ((u32*)(plan_records+i*MNM_CONTROL_LIMIT_RECORD_BYTES))[2]=MNM_PRODUCER_FONT;
  card_glyphs+=plan_count;
 }
 return 0;
}

static int card_workspace(u32 pixels,const u8* fx){
 u32 words[16];
 bytes_copy(words,card_before,sizeof words);
 for(u32 i=0;i<card_icons;++i){
  const u32 frame=card_frames[i].frame;
  const MnmWordBackendInput input={(const u8*)frame,card_frames[i].bytes,frame,pixels,
    MNM_CARD_WIDTH,MNM_CARD_HEIGHT,MNM_CARD_WIDTH,card_backend-0x400000,0,0,(i32)card_frames[i].x,16};
  if(mnm_world_word_prepare(&input,words,fx,&card_word))return 0;
  bytes_copy(words,card_word.backend.words,sizeof words);
 }
 return 1;
}

static u32* card_meta(void){return (u32*)((u8*)channel+MNM_CARD_META_AT);}
static const u16* card_reply(void){return (const u16*)((u8*)channel+MNM_HUD_TOOLTIP_REPLY_AT);}

u32 hud_card_pcx(const u32* saved,const u8* fx){
 const u32 error=GetLastError(),thread=GetCurrentThreadId();
 __sync_bool_compare_and_swap(&card_owner,0,thread);
 if(card_owner!=thread || card_pending){SetLastError(error);return 0;}
 const u32 object=saved[1],wrapper=saved[0],pcx=saved[6];
 u32* meta=card_meta();
 ++meta[MNM_CARD_ATTEMPTS];
 if(!readable(object,0x130) || object+0x81!=wrapper || object+0x6d!=pcx ||
    memory(wrapper+0x10)!=MNM_CARD_WIDTH || memory(wrapper+0x14)!=MNM_CARD_HEIGHT ||
    *(const u8*)(object+0x29) || memory(0x6e1f88) ||
    memory(pcx+12)!=MNM_CARD_WIDTH || memory(pcx+16)!=MNM_CARD_HEIGHT){
  ++meta[MNM_CARD_INELIGIBLE];
  SetLastError(error);
  return 0;
 }
 const u32 source=memory(wrapper+8),unlock=memory(wrapper+4),bytes=memory(pcx+4);
 const u32 encoded=memory(pcx),palette=memory(pcx+8);
 if(bytes<897 || bytes>MNM_CARD_PCX_MAX || !readable(encoded,bytes) ||
    !readable(palette,MNM_CARD_PALETTE_BYTES) || !hud_idle() ||
    !card_tile((void*)source,(void*)unlock,0,0,0,&card_identity))goto fallback;
 card_icons=card_glyphs=0;
 const int populated=memory(object+0x10c)!=~0u || memory(object+0x110)!=~0u || memory(object+0x114)!=~0u;
 if(populated){
  const u32 reason=card_plan_labels(object,fx,thread);
  if(reason){
   u32* stats=card_paint_meta();
   ++stats[MNM_CARD_PLAN_REFUSALS];
   stats[MNM_CARD_PLAN_REASON]=reason;
   stats[MNM_CARD_PLAN_FPU]=fx[0]|(u32)fx[1]<<8|(u32)fx[2]<<16|(u32)fx[4]<<24;
   goto fallback;
  }
 }
 card_paint_meta()[MNM_CARD_PAINT_COUNT]=card_icons+card_glyphs;
 u8* request=(u8*)channel+MNM_CARD_SOURCE_AT;
 bytes_copy(request,(const void*)encoded,bytes);
 bytes_copy(request+MNM_CARD_PCX_MAX,(const void*)palette,MNM_CARD_PALETTE_BYTES);
 meta[MNM_CARD_PCX_BYTES]=bytes;
 hud_meta()[MNM_HUD_COMMAND]=MNM_HUD_CHAT_CONSOLE;
 ++meta[MNM_CARD_REQUESTS];
 if(!hud_reply(meta+MNM_CARD_TIMEOUTS) || memory(wrapper+8)!=source ||
    memory(wrapper+4)!=unlock)goto fallback;
 if(card_mode==2){
  card_pending=wrapper;
  SetLastError(error);
  return 0;
 }
 const u32 pixels=((u32 (__attribute__((thiscall)) *)(void*))0x58b660)((void*)wrapper);
 if(!pixels)goto fallback;
 if(!card_workspace(pixels,fx) ||
    !card_tile((void*)source,(void*)unlock,(void*)pixels,card_reply(),0,&card_identity)){
  void** table=*(void***)unlock;
  if(((i32 (WIN *)(void*,void*))table[32])((void*)unlock,(void*)pixels))ExitProcess(126);
  goto fallback;
 }
 card_pending=wrapper;
 ++meta[MNM_CARD_COMMITS];
 ++meta[MNM_CARD_PCX_SKIPS];
 if(card_icons)++card_paint_meta()[MNM_CARD_POPULATED_COMMITS];
 SetLastError(error);
 return pixels;
fallback:
 ++meta[MNM_CARD_FALLBACKS];
 SetLastError(error);
 return 0;
}

int hud_card_labels(const u32* saved,u8* fx){
 const u32 error=GetLastError();
 const int skip=card_mode==1 && card_icons && card_pending==saved[1]+0x81 &&
                GetCurrentThreadId()==card_owner;
 if(skip){
  restore_layout(card_font,card_lines,fx);
  bytes_copy((void*)0x5f1e50,card_word.backend.words,sizeof card_word.backend.words);
  if(card_word.positive)fx[3]&=(u8)~2u;
  card_paint_meta()[MNM_CARD_ICON_SKIPS]+=card_icons;
  card_paint_meta()[MNM_CARD_LABEL_GLYPH_SKIPS]+=card_glyphs;
 }
 SetLastError(error);
 return skip;
}

int hud_card_wash(const u32* saved){
 const u32 error=GetLastError();
 const int skip=card_mode==1 && saved[6]==card_pending && GetCurrentThreadId()==card_owner;
 if(skip)++card_meta()[MNM_CARD_WASH_SKIPS];
 SetLastError(error);
 return skip;
}

void hud_card_finish(const u32* saved,const u8* fx){
 const u32 error=GetLastError();
 if(GetCurrentThreadId()!=card_owner || !card_pending){SetLastError(error);return;}
 const u32 wrapper=card_pending;
 card_pending=0;
 /* The no-Lock branch reaches the same epilogue with EBP equal to zero. */
 if(card_mode==2 && saved[2] && hud_meta()[MNM_HUD_COMMAND]==MNM_HUD_CHAT_CONSOLE){
  u32 differences=0;
  if(card_tile((void*)memory(wrapper+8),(void*)memory(wrapper+4),0,card_reply(),&differences,&card_identity)){
   u32* meta=card_meta();
   ++meta[MNM_CARD_COMPARES];
   meta[MNM_CARD_COMPARED_WORDS]+=MNM_CARD_WORDS;
   meta[MNM_CARD_DIFFERENCES]+=differences;
   if(card_icons){
    u32* stats=card_paint_meta();
    ++stats[MNM_CARD_POPULATED_COMPARES];
    if(card_workspace(saved[2],fx))
     for(u32 i=0;i<16;++i)
      stats[MNM_CARD_WORKSPACE_DIFFERENCES]+=memory(0x5f1e50+4*i)!=card_word.backend.words[i];
    else ++stats[MNM_CARD_WORKSPACE_DIFFERENCES];
    for(u32 i=0x18;i<0x220;++i)
     stats[MNM_CARD_LAYOUT_DIFFERENCES]+=((const u8*)card_font)[i]!=font_trial[i];
    for(u32 i=0;i<card_lines*12;++i)
     stats[MNM_CARD_LAYOUT_DIFFERENCES]+=((const u8*)card_font)[0x238+i]!=font_trial[0x238+i];
    stats[MNM_CARD_LAYOUT_DIFFERENCES]+=memory(card_font+FONT_LINES)!=card_lines;
   }
  }
 }
 SetLastError(error);
}
