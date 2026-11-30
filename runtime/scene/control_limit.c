#include "control_limit.h"
#include "../../protocols/include/mnm/hud_composition_v11.h"
#include "../../protocols/include/mnm/canvas_producers_v1.h"

API HANDLE WIN CreateFileMappingA(HANDLE,void*,u32,u32,u32,const char*);
API void* WIN MapViewOfFile(HANDLE,u32,u32,u32,u32);
API int WIN UnmapViewOfFile(void*);
API u32 WIN GetFileSize(HANDLE,u32*);
API void* WIN GetProcAddress(HANDLE,const char*);
API u32 WIN GetCurrentThreadId(void);
API u32 WIN GetTickCount(void);
API void WIN Sleep(u32);

extern void control_limit_bitmap_entry(void),control_limit_layout_entry(void),control_limit_glyph_entry(void);
extern void control_limit_unlock_return(void),control_limit_copy_entry(void),control_limit_copy_result(void);
extern void hud_tooltip_panel_entry(void);
extern void hud_tooltip_compare_entry(void);
extern void hud_portrait_entry(void),hud_portrait_compare_entry(void);
extern void hud_spell_slot_entry(void),hud_spell_slot_compare_entry(void);
extern void hud_spell_gray_compare_entry(void);
extern void hud_health_full_entry(void),hud_health_delta_entry(void);
extern void hud_health_full_compare_entry(void),hud_health_delta_compare_entry(void);
extern void hud_mana_entry(void),hud_mana_compare_entry(void);
extern void hud_card_pcx_entry(void),hud_card_fill_entry(void),hud_card_wash_entry(void),hud_card_finish_entry(void);
extern void hud_card_labels_entry(void);
extern void mnm_glyph_fp_begin(u32*,int);

enum { FONT_OBJECT=0x656680, FONT_BYTES=0xe3c, FONT_LINES=0xe38, COVERAGE=0x6f5dac };
static u32 (WIN *commit)(const void*,const void*,const void*,const void*,const u16*,u32,u32);
static u32* channel;
static u32 owner,wrapper,source,canvas,ready,copy_destination,active,native_tile;
static u32 font_blob,font_extent,plan_count,plan_refused,coverage[64],cold;
static u32 plan_width,plan_height,plan_capacity,tooltip_reference;
static u8* plan_records;
u32 control_limit_plan_thread,control_limit_glyph_scope;
static u8 font_trial[FONT_BYTES] __attribute__((aligned(4)));
static u8 requests[MNM_CONTROL_LIMIT_REQUEST_BYTES] __attribute__((aligned(4)));

static void bytes_copy(void* dst,const void* src,u32 size){
 u8* d=dst;const u8* s=src;for(u32 i=0;i<size;++i)d[i]=s[i];
}
static u32 memory(u32 address){u32 value;bytes_copy(&value,(const void*)address,4);return value;}
static void increment(u32 field){++channel[field];}
static void count(u32 field){++((u32*)((u8*)channel+MNM_CONTROL_LIMIT_COUNTERS_AT))[field];}
static int accessible(u32 address,u32 length,int writing){
 if(!address || !length || address>~0u-length)return 0;
 u32 end=address+length;
 while(address<end){
  u32 info[7];
  if(VirtualQuery((void*)address,info,sizeof info)!=sizeof info || info[4]!=0x1000 ||
     (info[5]&0x101) || !(info[5]&0xee) || (writing && !(info[5]&0xcc)) || info[0]>address ||
     info[3]>~0u-info[0] || info[0]+info[3]<=address)return 0;
  address=info[0]+info[3];
 }
 return 1;
}
static int readable(u32 address,u32 length){return accessible(address,length,0);}
static u32* text_meta(void){return (u32*)((u8*)channel+MNM_HUD_TEXT_META_AT);}

/* The original layout calls this exact leaf once per printable glyph. During
 * planning its integer layout works on a private font receiver. The return
 * site reloads EAX/ECX, sets flags itself, and never reads the glyph arguments. */
int control_limit_plan_glyph(const u32* saved){
 u32 error=GetLastError();
 u32 thread=GetCurrentThreadId();
 if(thread!=__atomic_load_n(&control_limit_plan_thread,__ATOMIC_ACQUIRE)){
  if(thread==owner && active && !native_tile)count(MNM_CL_GLYPH_CALLS);
  if(thread==owner && tooltip_reference)++text_meta()[MNM_HUD_TEXT_REFERENCE_GLYPHS];
  SetLastError(error);
  return 0;
 }
 const u32 frame=saved[6];
 if(plan_refused || plan_count>=plan_capacity || frame<font_blob ||
    frame-font_blob>font_extent-40 || !readable(frame,40))goto refuse;
 const u32 bytes=memory(frame);
 if(bytes<40 || bytes>MNM_CONTROL_LIMIT_FRAME_BYTES || bytes>font_extent-(frame-font_blob) ||
    !readable(frame,bytes) || saved[11] || saved[12] || saved[13])goto refuse;
 u8* at=plan_records+plan_count*MNM_CONTROL_LIMIT_RECORD_BYTES;
 u32* fields=(u32*)at;
 for(u32 i=0;i<24;++i)fields[i]=0;
 fields[8]=saved[5];fields[9]=saved[10];fields[12]=plan_width;fields[13]=plan_height;fields[19]=bytes;
 bytes_copy(at+96,(void*)frame,bytes);
 const u32 masks[]={0,0xf800,0x07e0,31};
 bytes_copy(at+96+28,masks,4);
 bytes_copy(at+96+bytes,masks,16);
 bytes_copy(at+96+bytes+16,coverage,sizeof coverage);
 ++plan_count;
 if(plan_records==requests)count(MNM_CL_PLANNED_GLYPHS);
 SetLastError(error);
 return 1;
refuse:
 plan_refused=1;
 SetLastError(error);
 return 1;
}

static char* decimal(char* text,u32 value){
 char* end=text;
 do{*end++=(char)('0'+value%10);value/=10;}while(value);
 for(char* last=end-1;text<last;++text,--last){
  const char digit=*text;
  *text=*last;*last=digit;
 }
 return end;
}

static int prepare_plan(u32 font,const u8* fx,u8* records,u32 capacity,u32 width,u32 height){
 const u32 sentinel=memory(0x6f5eac);
 /* Admit masked round-to-nearest on an empty x87 stack. Only the isolated
  * original table initializer runs here. The outer shim restores its FX. */
 if((fx[0]&63)!=63 || (fx[1]&12) || (fx[2]&0x80) || fx[4] ||
    (sentinel && sentinel!=0x3f800000) || memory(0x6e1f88) ||
    !accessible(font,FONT_BYTES,1))return 0;
 font_blob=memory(font);
 if(!readable(font_blob,40))return 0;
 font_extent=memory(font_blob+4);
 if(font_extent<40 || font_extent>1048576 || !readable(font_blob,font_extent))return 0;
 cold=!sentinel;
 if(cold)mnm_glyph_fp_begin(coverage,1);
 else bytes_copy(coverage,(void*)COVERAGE,sizeof coverage);
 bytes_copy(font_trial,(void*)font,sizeof font_trial);
 plan_count=plan_refused=0;
 plan_width=width;plan_height=height;plan_records=records;plan_capacity=capacity;
 return 1;
}

static u32 dry_layout(char* text,const u32* bounds,u32 flags){
 __atomic_store_n(&control_limit_plan_thread,owner,__ATOMIC_RELEASE);
 __atomic_store_n(&control_limit_glyph_scope,1,__ATOMIC_RELEASE);
 typedef u32 (__attribute__((thiscall)) *Layout)(void*,char*,const u32*,u32,u32,u32,u32,u32);
 const u32 advance=((Layout)0x4a5ce0)(font_trial,text,bounds,0,0,0,flags,0);
 __atomic_store_n(&control_limit_plan_thread,0,__ATOMIC_RELEASE);
 __atomic_store_n(&control_limit_glyph_scope,active,__ATOMIC_RELEASE);
 return advance;
}

static void restore_layout_state(u32 font,u32 lines,const u8* trial){
 bytes_copy((void*)(font+0x18),trial+0x18,0x208);
 bytes_copy((void*)(font+0x238),trial+0x238,lines*12);
 bytes_copy((void*)(font+FONT_LINES),trial+FONT_LINES,4);
}

static void restore_layout(u32 font,u32 lines,u8* fx){
 restore_layout_state(font,lines,font_trial);
 mnm_glyph_fp_begin((u32*)COVERAGE,cold);
 __asm__ volatile("fxsave (%0)"::"r"(fx):"memory");
}

static int plan(const u32* saved,const u8* fx,u32 current,u32 limit){
 if(current>99 || limit>99 ||
    !prepare_plan(FONT_OBJECT,fx,requests,MNM_CONTROL_LIMIT_GLYPHS,48,22))return 0;

 /* The bitmap call's return address and one argument precede the redraw's
  * local frame. Use its eventual sprintf slot so retained line pointers
  * refer to the same original stack address. The real sprintf still runs. */
 char* locals=(char*)(saved+11);
 char* text=locals+0x20;
 char* cursor=decimal(text,current);*cursor++='/';*decimal(cursor,limit)=0;
 const u32 bounds[4]={0,0,48,22};
 count(MNM_CL_DRY_LAYOUTS);
 dry_layout(text,bounds,((u8)locals[0x0c]&~3u)|12u);
 return !plan_refused && plan_count && memory((u32)font_trial+FONT_LINES)==1;
}

static u32* hud_meta(void){return (u32*)((u8*)channel+MNM_HUD_META_AT);}
static int hud_idle(void){
 const u32 phase=__atomic_load_n(channel+MNM_CL_STATE,__ATOMIC_ACQUIRE);
 return phase==MNM_CL_IDLE || phase==MNM_CL_REPLY;
}
static int hud_reply(u32* timeouts){
 u32* state=channel+MNM_CL_STATE;
 __atomic_store_n(state,MNM_CL_REQUEST,__ATOMIC_RELEASE);
 const u32 started=GetTickCount();
 while(__atomic_load_n(state,__ATOMIC_ACQUIRE)!=MNM_CL_REPLY){
  if(GetTickCount()-started>=20){++*timeouts;return 0;}
  Sleep(1);
 }
 return channel[MNM_CL_RESULT]!=0;
}

static const u16* request(void){
 if(!hud_idle())return 0;
 hud_meta()[MNM_HUD_COMMAND]=MNM_HUD_CONTROL_LIMIT;
 channel[MNM_CL_COUNT]=plan_count;
 bytes_copy((u8*)channel+MNM_CONTROL_LIMIT_HEADER_BYTES,requests,plan_count*MNM_CONTROL_LIMIT_RECORD_BYTES);
 return hud_reply(channel+MNM_CL_TIMEOUTS)?(const u16*)((u8*)channel+MNM_CONTROL_LIMIT_REPLY_AT):0;
}

#include "hud_tooltip.h"
#include "hud_portrait.h"
#include "hud_combat.h"
#include "display_fade.h"
#include "hud_chat_console.h"
#include "hud_final_copy.h"

/* Rejoin after the original Lock on success. Refusal leaves the ordinary
 * bitmap/Lock/layout path in charge. No pixel writes precede a refusal. */
u32 control_limit_bitmap(const u32* saved,const u8* fx){
 const u32 error=GetLastError();
 const u32 thread=GetCurrentThreadId();
 const u32 hud=saved[1],surface=saved[6];
 __sync_bool_compare_and_swap(&owner,0,thread);
 if(thread!=owner || surface!=hud+0x10){SetLastError(error);return 0;}
 active=1;native_tile=ready=canvas=copy_destination=0;
 __atomic_store_n(&control_limit_glyph_scope,1,__ATOMIC_RELEASE);
 wrapper=surface;source=memory(surface+8);
 increment(MNM_CL_REDRAWS);
 const u32 unlock=memory(surface+4),target=memory(0x6a49e8);
 const u32 compact=!memory(0x6de6d5),key=memory(0x6de6dd)?31:0;
 /* The original copy consumes this same tile on all three routes. The
  * deferred queue acquires its own source/destination pins at enqueue. */
 if(memory(hud+0x30)!=(compact?554u:714u) || memory(hud+0x34)!=(compact?322u:442u) ||
    !commit((void*)source,(void*)unlock,(void*)target,0,0,key,compact))goto fallback;
 if(!plan(saved,fx,memory(hud+8),memory(hud+12)))goto fallback;
 const u16* tile=request();
 if(!tile || memory(surface+8)!=source || memory(surface+4)!=unlock ||
    memory(0x6a49e8)!=target || memory(FONT_OBJECT)!=font_blob)goto fallback;
 u32 pixels=((u32 (__attribute__((thiscall)) *)(void*))0x58b660)((void*)surface);
 if(!pixels)goto fallback;
 if(!commit((void*)source,(void*)unlock,(void*)target,(void*)pixels,tile,key,compact)){
  void** table=*(void***)unlock;
  if(((i32 (WIN *)(void*,void*))table[32])((void*)unlock,(void*)pixels))ExitProcess(126);
  goto fallback;
 }
 native_tile=1;
 SetLastError(error);
 return pixels;
fallback:
 count(MNM_CL_BITMAP_CALLS);
 increment(MNM_CL_FALLBACKS);
 SetLastError(error);
 return 0;
}

int control_limit_layout(const u32* saved,u8* fx){
 const u32 error=GetLastError();
 if(!active || GetCurrentThreadId()!=owner || wrapper!=saved[4]){SetLastError(error);return 0;}
 canvas=saved[0];
 if(native_tile){
  /* The dry layout ran on the original eventual label address. Preserve the
   * contour/cursor and line entries while keeping font resource fields live. */
  restore_layout(FONT_OBJECT,1,fx);
 }
 SetLastError(error);
 return native_tile;
}

void control_limit_unlocked(const u32* saved){
 const u32 error=GetLastError();
 if(GetCurrentThreadId()==owner && active && wrapper==saved[4]){
  if(canvas && canvas==saved[0] && !saved[7]){
   increment(MNM_CL_UNLOCKS);ready=1;
   if(native_tile)increment(MNM_CL_COMMITS);
  }else channel[MNM_CL_REFUSALS]|=16;
  active=0;
  __atomic_store_n(&control_limit_glyph_scope,0,__ATOMIC_RELEASE);
 }
 SetLastError(error);
}

void control_limit_copy(const u32* saved){
 const u32 error=GetLastError();
 const u32* args=saved+9;
 const u32 compact=!memory(0x6de6d5);
 if(GetCurrentThreadId()==owner && saved[6]==wrapper && ready &&
    args[1]==0x6a49e0 && args[2]==(compact?554u:714u) &&
    args[3]==(compact?322u:442u) && memory(wrapper+8)==source){
  ready=0;increment(MNM_CL_IMMEDIATE);copy_destination=memory(args[1]+8);
 }
 SetLastError(error);
}

void control_limit_copied(const u32* saved){
 const u32 error=GetLastError();
 /* The drawing facade may supply retained wrapper copies with the same COM
  * aliases. Count the result on those actual operands. */
 if(copy_destination && GetCurrentThreadId()==owner && saved[2]==(memory(0x6de6d5)?714u:554u) &&
    memory(saved[0]+8)==source && memory(saved[4]+8)==copy_destination){
  copy_destination=0;
  channel[MNM_CL_COPY_RESULT]=saved[7];
  increment(saved[7]?MNM_CL_COPY_ERRORS:MNM_CL_COPIES);
 }
 SetLastError(error);
}

static int patch(u32 address,void (*target)(void),u8 op,u32 length){
 u32 protection,unused;
 if(!VirtualProtect((void*)address,length,0x40,&protection))return 0;
 u8 buf[10]={op,0,0,0,0,0x90,0x90,0x90,0x90,0x90};
 const u32 displacement=(u32)target-address-5;
 bytes_copy(buf+1,&displacement,4);
 bytes_copy((void*)address,buf,length);
 int flushed=FlushInstructionCache(GetCurrentProcess(),(void*)address,length);
 return VirtualProtect((void*)address,length,protection,&unused) && flushed;
}

static u32 hud_mode(const char* name){
 char value[8];
 const u32 size=GetEnvironmentVariableA(name,value,sizeof value);
 if(size==1 && value[0]=='0')return 0;
 const char compare[]="compare";
 if(size==sizeof compare-1){
  u32 i=0;while(i<sizeof compare && value[i]==compare[i])++i;
  if(i==sizeof compare)return 2;
 }
 return 1;
}

static int install_portrait(HANDLE draw){
 commit_portrait=(void*)GetProcAddress(draw,"NativeDrawHudPortraitV5");
 const u32 mode=hud_mode("MNM_HUD_PORTRAIT_HOST");
 if(!commit_portrait || !mode)return 1;
 const u8 expected[]={0x8b,0x0d,0xe8,0x93,0x65,0};
 const u8 epilogue[]={0x5f,0x5e,0x5d,0x5b,0x59,0xc3};
 const u8 draw_words[]={0xff,0x15,0xdc,0x03,0x69,0x00};
 const u32 calls[]={0x4d3d35,0x4d3d9b,0x4d3e01,0x4d3e64};
 for(u32 i=0;i<sizeof expected;++i){
  if(((const u8*)0x4d3d0f)[i]!=expected[i] || ((const u8*)0x4d3e6d)[i]!=epilogue[i] ||
     ((const u8*)0x4d3e98)[i]!=epilogue[i])return 1;
  for(u32 j=0;j<sizeof calls/sizeof *calls;++j)
   if(((const u8*)calls[j])[i]!=draw_words[i])return 1;
 }
 portrait_compare_mode=mode==2;
 if(!patch(0x4d3d0f,hud_portrait_entry,0xe9,sizeof expected))return 0;
 return patch(0x4d3e6d,hud_portrait_compare_entry,0xe9,5);
}

static int combat_instructions(u32 address,const u8* expected,u32 length){
 if(!readable(address,length))return 0;
 for(u32 i=0;i<length;++i)if(((const u8*)address)[i]!=expected[i])return 0;
 return 1;
}

static int install_combat_hud(HANDLE draw){
 combat_patch=(void*)GetProcAddress(draw,"NativeDrawHudCombatPatchV6");
 health_input=(void*)GetProcAddress(draw,"NativeDrawHudHealthInputV6");
 if(!combat_patch)return 1;
 spell_mode=hud_mode("MNM_HUD_SPELL_HOST");
 if(spell_mode &&
    combat_instructions(0x4d4388,(const u8[]){0x83,0x7d,0x3d,2,0x75,0x70},6) &&
    combat_instructions(0x4d45ea,(const u8[]){0x8b,0x45,0x7a,0x83,0xf8,1},6) &&
    combat_instructions(0x4d468b,(const u8[]){0x8b,0x6d,0x31,0x8b,0x54,0x24,0x18},7) &&
    combat_instructions(0x4d43e2,(const u8[]){0x8b,0x6d,0x31,0x8b,0x4c,0x24,0x18},7)){
  if(!patch(0x4d4388,hud_spell_slot_entry,0xe9,6) ||
     (spell_mode==2 && (!patch(0x4d468b,hud_spell_slot_compare_entry,0xe9,7) ||
                        !patch(0x4d43e2,hud_spell_gray_compare_entry,0xe9,7))))return 0;
 }
 health_mode=hud_mode("MNM_HUD_HEALTH_HOST");
 if(health_input && health_mode &&
    combat_instructions(0x4d3a56,(const u8[]){0xba,0x50,0,0,0},5) &&
    combat_instructions(0x4d3b7d,(const u8[]){0xc7,0x44,0x24,0x10,0xa1,0,0,0},8) &&
    combat_instructions(0x4d3af1,(const u8[]){0x89,0xbe,0xc7,0,0,0},6) &&
    combat_instructions(0x4d3c20,(const u8[]){0x8b,0xcf,0xc7,0x87,0xdb,0,0,0,0,0,0,0},12)){
  if(!patch(0x4d3a56,hud_health_delta_entry,0xe9,5) ||
     !patch(0x4d3b7d,hud_health_full_entry,0xe9,8) ||
     (health_mode==2 && (!patch(0x4d3af1,hud_health_delta_compare_entry,0xe9,6) ||
                        !patch(0x4d3c20,hud_health_full_compare_entry,0xe9,12))))return 0;
 }
 mana_mode=hud_mode("MNM_HUD_MANA_HOST");
 if(mana_mode &&
    combat_instructions(0x4d2f59,(const u8[]){0x8b,0x9e,0xdb,0,0,0},6) &&
    combat_instructions(0x4d30a9,(const u8[]){0xa1,0x46,0x46,0x6a,0},5)){
  if(!patch(0x4d2f59,hud_mana_entry,0xe9,6) ||
     (mana_mode==2 && !patch(0x4d30a9,hud_mana_compare_entry,0xe9,5)))return 0;
 }
 return 1;
}

static int install_chat_console(HANDLE draw){
 card_mode=hud_mode("MNM_UI_CHAT_CONSOLE_HOST");
 card_tile=(void*)GetProcAddress(draw,"NativeDrawChatConsoleV10");
 if(!card_mode || !card_tile)return 1;
 if(!combat_instructions(0x4dcacd,(const u8[]){0xe8,0xfe,0xe7,0x06,0},5) ||
    !combat_instructions(0x4dcaf2,(const u8[]){0xe8,0x19,0xf1,0x0a,0},5) ||
    !combat_instructions(0x4dcb02,(const u8[]){0x8b,0xe8,0x85,0xed,0x89,0x6c,0x24,0x1c},8) ||
    !combat_instructions(0x4dcb5e,(const u8[]){0x8d,0x96,0xdf,0,0,0},6) ||
    !combat_instructions(0x4dcc92,(const u8[]){0x8b,0x74,0x24,0x10,0x55},5) ||
    !combat_instructions(0x4dcc9d,(const u8[]){0xff,0x92,0x80,0,0,0},6) ||
    !combat_instructions(0x4dcccc,(const u8[]){0xe8,0xef,0x15,0x0b,0},5) ||
    !combat_instructions(0x4dccd1,(const u8[]){0x5f,0x5e,0x5d,0x83,0xc4,0x34},6))return 1;
 if(!patch(0x4dcacd,hud_card_pcx_entry,0xe8,5) ||
    !patch(0x4dcaf2,hud_card_fill_entry,0xe8,5) ||
    !patch(0x4dcb5e,hud_card_labels_entry,0xe9,6) ||
    !patch(0x4dcccc,hud_card_wash_entry,0xe8,5))return 0;
 return patch(0x4dccd1,hud_card_finish_entry,0xe9,6);
}

int control_limit_install(void){
 char path[260],profile[2];
 const u32 size=GetEnvironmentVariableA("MNM_CONTROL_LIMIT_CHANNEL",path,sizeof path);
 if(!size)return 1;
 const int automatic=GetEnvironmentVariableA("MNM_CONTROL_LIMIT_AUTOMATIC",profile,2)==1 && profile[0]=='1';
 if(size>=sizeof path || (u32)GetModuleHandleA(0)!=0x400000 ||
    GetEnvironmentVariableA("MNM_PUBLIC_RESIDENT_WORLD",profile,2)!=1 || profile[0]!='1')return automatic;
 static const struct {u32 address,length;u8 code[10];void (*entry)(void);u8 op;} sites[]={
  {0x4de6fd,5,{0xe8,0x9e,0xea,0x0a,0},control_limit_bitmap_entry,0xe8},
  {0x4de704,5,{0xe8,0x57,0xcf,0x0a,0},0,0},
  {0x4de792,5,{0xe8,0x49,0x75,0xfc,0xff},control_limit_layout_entry,0xe8},
  {0x4de79e,6,{0xff,0x92,0x80,0,0,0},0,0},
  {0x4de7a4,6,{0x5f,0x5e,0x5b,0x83,0xc4,0x30},control_limit_unlock_return,0xe9},
  {0x4de89f,5,{0xe8,0x9c,0xd8,0x0a,0},control_limit_copy_entry,0xe8},
  {0x4a612e,5,{0xe8,0x8d,0xbd,0x0d,0},control_limit_glyph_entry,0xe8},
  {0x58c279,10,{0x8b,0xf0,0x85,0xf6,0x0f,0x84,0xd1,0,0,0},control_limit_copy_result,0xe9}
 };
 for(u32 i=0;i<sizeof sites/sizeof *sites;++i)
  for(u32 b=0;b<sites[i].length;++b)if(*(const u8*)(sites[i].address+b)!=sites[i].code[b])return automatic;
 const char format[]="%i/%i";
 for(u32 i=0;i<sizeof format;++i)if(((const char*)0x5e3294)[i]!=format[i])return automatic;
 HANDLE draw=GetModuleHandleA("MnmDraw.dll");
 if(!draw)return automatic;
 commit=(void*)GetProcAddress(draw,"NativeDrawControlLimitCommitV3");
 if(!commit)return automatic;
 HANDLE file=CreateFileA(path,0xc0000000u,3,0,3,0x80,0);
 if(file==(HANDLE)-1)return automatic;
 HANDLE map=GetFileSize(file,0)==MNM_HUD_V11_BYTES?CreateFileMappingA(file,0,4,0,0,0):0;
 CloseHandle(file);
 if(!map)return automatic;
 channel=MapViewOfFile(map,6,0,0,MNM_HUD_V11_BYTES);
 CloseHandle(map);
 if(!channel)return automatic;
 if(channel[MNM_CL_MAGIC]!=MNM_HUD_V11_MAGIC || channel[MNM_CL_VERSION]!=MNM_HUD_V11_VERSION ||
    channel[MNM_CL_SIZE]!=MNM_HUD_V11_BYTES ||
    __atomic_load_n(channel+MNM_CL_STATE,__ATOMIC_ACQUIRE)!=MNM_CL_IDLE){
  UnmapViewOfFile(channel);channel=0;return automatic;
 }
 for(u32 i=0;i<sizeof sites/sizeof *sites;++i)
  if(sites[i].entry && !patch(sites[i].address,sites[i].entry,sites[i].op,sites[i].length))return 0;
 display_fade_mode=hud_mode("MNM_DISPLAY_FADE_HOST");
 display_fade_lease=(void*)GetProcAddress(draw,"NativeDrawDisplayFadeV2");
 hud_copy_mode=hud_mode("MNM_HUD_COPY_HOST");
 if(!install_portrait(draw) || !install_combat_hud(draw) || !install_chat_console(draw))return 0;
 commit_tooltip=(void*)GetProcAddress(draw,"NativeDrawHudTooltipV3");
 static const u8 expected[]={0x8b,0x0d,0x08,0x21,0x6e,0};
 static const u8 continuation[]={0x8b,0x4c,0x24,0x14,0x6a,0};
 for(u32 i=0;i<sizeof expected;++i)
  if(((const u8*)0x4dbbd6)[i]!=expected[i] || ((const u8*)0x4dc06c)[i]!=continuation[i])return 1;
 static const u8 text_layout[]={0xe8,0x59,0x9c,0xfc,0xff,0x8b,0x87,0x28,0x01,0,0};
 tooltip_text_mode=hud_mode("MNM_HUD_TOOLTIP_TEXT_HOST");
 for(u32 i=0;i<sizeof text_layout;++i)
  if(((const u8*)0x4dc082)[i]!=text_layout[i])tooltip_text_mode=0;
 if(commit_tooltip && (GetEnvironmentVariableA("MNM_HUD_TOOLTIP_HOST",profile,2)!=1 || profile[0]!='0') &&
    (!patch(0x4dbbd6,hud_tooltip_panel_entry,0xe9,sizeof expected) ||
     (tooltip_text_mode==2 && !patch(0x4dc087,hud_tooltip_compare_entry,0xe9,6))))return 0;
 return 1;
}
