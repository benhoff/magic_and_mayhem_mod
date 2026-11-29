#include "world_word_state.h"

static u32 (WIN *commit_tooltip)(const void*,const void*,u32,u32,u32,const u16*);

/* The next original instructions only need the last corner's raster
 * workspace. It clips on the exact right edge, which updates every field
 * any of the preceding calls could write. Reject if the corner leaves an
 * opaque-run field pending instead of overwriting it. */
static int tooltip_workspace(u32 atlas,u32 pixels,u32 pitch,u32 width,u32 height,
                             const u8* fx,MnmWorldWordState* state){
 u32 backend=memory(0x6903dc);
 if(backend!=0x596cb8 && backend!=0x597086)return 0;
 const u32 offset=memory(atlas+24+3*4);
 const u32 capacity=MNM_HUD_TOOLTIP_ATLAS_BYTES-60;
 if(offset>capacity-40)return 0;
 const u32 frame=atlas+60+offset,bytes=memory(frame);
 if(bytes<40 || bytes>capacity-offset)return 0;
 u32 before[16];
 bytes_copy(before,(const void*)0x5f1e50,sizeof before);
 before[15]=0xffffffffu;
 if(backend==0x597086)before[11]=0xfffffffeu;
 const MnmWordBackendInput input={(const u8*)frame,bytes,frame,pixels,width,height,pitch/2,
                                  backend-0x400000,0,0,(i32)width-1,(i32)height-1};
 return !mnm_world_word_prepare(&input,before,fx,state) &&
        state->backend.words[15]!=0xffffffffu && state->backend.words[11]!=0xfffffffeu;
}

int hud_tooltip_panel(u32* saved,u8* fx){
 const u32 error=GetLastError();
 /* Same gameplay graphics owner as Control Limit. The global tooltip
  * instance uses style zero from the selected nine-frame direct atlas. */
 if(!owner || owner!=GetCurrentThreadId() || active || saved[0]!=0x657fe8){
  SetLastError(error);return 0;
 }
 u32* meta=hud_meta();
 const u32* locals=saved+9;
 const u32 width=locals[11],height=locals[12],pixels=saved[1];
 ++meta[MNM_HUD_TOOLTIP_ATTEMPTS];
 const u32 prefix=memory(0x6e2108),alias=memory(0x657fe8+0x128);
 const u32 pitch=memory(0x657fe8+0x13c);
 if(!prefix || width<9 || width>MNM_HUD_TOOLTIP_WIDTH_MAX || height<9 ||
    height>MNM_HUD_TOOLTIP_HEIGHT_MAX || locals[8]!=pixels || locals[9] || locals[10] ||
    memory(0x657fe8+0x182) || memory(0x6e1f88) || pitch<width*2 || (pitch&1) ||
    !readable(prefix,MNM_HUD_TOOLTIP_ATLAS_BYTES) ||
    memory(prefix)!=0x00525053 || memory(prefix+4)!=MNM_HUD_TOOLTIP_ATLAS_BYTES ||
    memory(prefix+8)!=4 || memory(prefix+12)!=9 || memory(prefix+16) ||
    memory(0x6e2110)!=prefix+24 || memory(0x6e2114)!=prefix+60 ||
    !commit_tooltip((void*)alias,(void*)pixels,width,height,pitch,0))goto fallback;
 MnmWorldWordState state;
 if(!tooltip_workspace(prefix,pixels,pitch,width,height,fx,&state) || !hud_idle())goto fallback;
 meta[MNM_HUD_COMMAND]=MNM_HUD_TOOLTIP;
 meta[MNM_HUD_WIDTH]=width;
 meta[MNM_HUD_HEIGHT]=height;
 bytes_copy((u8*)channel+MNM_HUD_TOOLTIP_ATLAS_AT,(const void*)prefix,MNM_HUD_TOOLTIP_ATLAS_BYTES);
 if(!hud_reply(meta+MNM_HUD_TOOLTIP_TIMEOUTS) ||
    !commit_tooltip((void*)alias,(void*)pixels,width,height,pitch,
                    (const u16*)((u8*)channel+MNM_HUD_TOOLTIP_REPLY_AT)))goto fallback;
 bytes_copy((void*)0x5f1e50,state.backend.words,sizeof state.backend.words);
 fx[3]&=(u8)~2u;
 saved[2]=1;
 saved[4]=locals[18];
 ++meta[MNM_HUD_TOOLTIP_COMMITS];
 SetLastError(error);return 1;
fallback:
 ++meta[MNM_HUD_TOOLTIP_FALLBACKS];
 SetLastError(error);return 0;
}
