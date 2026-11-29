static u32 (WIN *commit_portrait)(const void*,const void*,u32,u32*,const u32*,u32,u32*);
static u32 portrait_compare_mode,portrait_reference;
static struct {
 u32 alias,pixels,pitch,serial,count;
 MnmWorldWordState state;
} portrait_check;

static u32* portrait_meta(void){return (u32*)((u8*)channel+MNM_PORTRAIT_META_AT);}
static const u32* portrait_reply(void){return (const u32*)((u8*)channel+MNM_PORTRAIT_REPLY_AT);}

static int portrait_plan(const u32* clip,u32 pixels,u32 pitch,u32 table,u32 base,
                        const u8* fx,MnmWorldWordState* state){
 const u32 atlas=memory(0x6593e0),backend=memory(0x6903dc);
 const u32 bytes=15832, header=24+38*4;
 if(!readable(atlas,bytes) || memory(atlas)!=0x00525053 || memory(atlas+4)!=bytes ||
    memory(atlas+8)!=4 || memory(atlas+12)!=38 || memory(atlas+16) ||
    table!=atlas+24 || base!=atlas+header || (backend!=0x596cb8 && backend!=0x597086))return 0;
 u32 before[16];
 bytes_copy(before,(const void*)0x5f1e50,sizeof before);
 u8* out=(u8*)channel+MNM_PORTRAIT_FRAMES_AT;
 for(u32 i=0;i<MNM_PORTRAIT_FRAMES;++i,out+=MNM_PORTRAIT_RECORD_BYTES){
  const u32 offset=memory(table+i*4);
  if(offset>bytes-header-40)return 0;
  const u32 frame=base+offset,size=memory(frame);
  if(size<40 || size>MNM_CONTROL_LIMIT_FRAME_BYTES || size>bytes-header-offset ||
     memory(frame+4)!=MNM_PORTRAIT_TILE || memory(frame+8)!=MNM_PORTRAIT_TILE ||
     memory(frame+12)!=8*(i&1) || memory(frame+16)!=8*(i>>1) ||
     memory(frame+28)!=0xffffffffu)return 0;
  const u32 x=clip[0]+((i&1)?80:36), y=clip[1]+((i&2)?98:40);
  const MnmWordBackendInput input={(const u8*)frame,size,frame,pixels,clip[2],clip[3],pitch/2,
      backend-0x400000,(i32)clip[0],(i32)clip[1],(i32)x,(i32)y};
  if(mnm_world_word_prepare(&input,before,fx,state))return 0;
  bytes_copy(before,state->backend.words,sizeof before);
  const u32 record[]={size,x,y,0}, zero=0;
  bytes_copy(out,record,sizeof record);
  bytes_copy(out+16,(const void*)frame,size);
  bytes_copy(out+16+28,&zero,4);
 }
 return 1;
}

int hud_portrait(u32* saved,u8* fx){
 const u32 error=GetLastError();
 u32* meta=portrait_meta();
 ++meta[MNM_PORTRAIT_ATTEMPTS];
 u32 reason=1;
 if(owner!=GetCurrentThreadId() || active || tooltip_reference || portrait_reference)goto fallback;
 const u32 clip[]={saved[4],saved[2],saved[1],saved[0]};
 const u32 pitch=memory(0x6a465a),alias=memory(0x6a4646),pixels=memory(0x658174);
 reason=2;
 if(clip[0]>=clip[2] || clip[1]>=clip[3] || clip[2]>2048 || clip[3]>2048 ||
    (pitch&1) || pitch/2<clip[2] || pixels!=saved[13] || memory(0x6e1f88))goto fallback;
 u32 serial=0;
 reason=3;
 if(!commit_portrait((void*)alias,(void*)pixels,pitch,&serial,0,0,0))goto fallback;
 reason=4;
 if(!hud_idle())goto fallback;
 const u32 table=memory(0x6593e8),base=memory(0x6593ec);
 MnmWorldWordState state;
 reason=5;
 if(!portrait_plan(clip,pixels,pitch,table,base,fx,&state))goto fallback;
 for(u32 i=0;i<4;++i)meta[i]=clip[i];
 hud_meta()[MNM_HUD_COMMAND]=MNM_HUD_PORTRAIT;
 ++meta[MNM_PORTRAIT_REQUESTS];
 reason=6;
 if(!hud_reply(meta+MNM_PORTRAIT_TIMEOUTS))goto fallback;
 const u32* reply=portrait_reply();
 const u32 count=*reply++;
 reason=7;
 if(!count || count>MNM_PORTRAIT_STORES)goto fallback;
 for(u32 i=0;i<count;++i){
  const u32 at=reply[2*i],x=at&65535,y=at>>16;
  if(x<clip[0] || x>=clip[2] || y<clip[1] || y>=clip[3])goto fallback;
 }
 if(portrait_compare_mode){
  portrait_check.alias=alias;portrait_check.pixels=pixels;portrait_check.pitch=pitch;
  portrait_check.serial=serial;portrait_check.count=count;
  bytes_copy(&portrait_check.state,&state,sizeof state);
  portrait_reference=1;
  SetLastError(error);return 0;
 }
 reason=8;
 if(!commit_portrait((void*)alias,(void*)pixels,pitch,&serial,reply,count,0))goto fallback;
 bytes_copy((void*)0x5f1e50,state.backend.words,sizeof state.backend.words);
 fx[3]&=(u8)~2u;
 saved[5]=table;
 ++meta[MNM_PORTRAIT_COMMITS];
 SetLastError(error);return 1;
fallback:
 /* From the request onwards the direct backend and all four inputs are known.
  * Count their original calls only when control reaches the direct tail. */
 if(reason>=6)portrait_reference=2;
 meta[MNM_PORTRAIT_REFUSAL]=reason;
 ++meta[MNM_PORTRAIT_FALLBACKS];
 SetLastError(error);return 0;
}

void hud_portrait_compare(void){
 if(!portrait_reference || owner!=GetCurrentThreadId())return;
 const u32 error=GetLastError();
 const u32 mode=portrait_reference;
 portrait_reference=0;
 u32 differences=0;
 u32* meta=portrait_meta();
 meta[MNM_PORTRAIT_REFERENCE_DRAWS]+=MNM_PORTRAIT_FRAMES;
 if(mode==2){SetLastError(error);return;}
 if(commit_portrait((void*)portrait_check.alias,(void*)portrait_check.pixels,portrait_check.pitch,
                    &portrait_check.serial,portrait_reply()+1,portrait_check.count,&differences)){
  ++meta[MNM_PORTRAIT_COMPARES];
  meta[MNM_PORTRAIT_COMPARED]+=portrait_check.count;
  meta[MNM_PORTRAIT_DIFFERENCES]+=differences;
  for(u32 i=0;i<16;++i)
   if(((const u32*)0x5f1e50)[i]!=portrait_check.state.backend.words[i])++meta[MNM_PORTRAIT_STATE_DIFFERENCES];
 }else meta[MNM_PORTRAIT_REFUSAL]=9;
 SetLastError(error);
}
