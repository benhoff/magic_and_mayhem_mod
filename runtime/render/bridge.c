#include "../../protocols/include/mnm/frame_v1.h"
#include "../shadow/win32_min.h"
#include "frame_pixels.h"
API HANDLE WIN CreateFileMappingA(HANDLE,void*,u32,u32,u32,const char*);
API void* WIN MapViewOfFile(HANDLE,u32,u32,u32,u32);
API u32 WIN GetFileSize(HANDLE,u32*);
API i32 WIN ReadFile(HANDLE,void*,u32,u32*,void*);
API u32 WIN GetTickCount(void);
API u32 WIN GetCurrentThreadId(void);
API void WIN Sleep(u32);
API i32 WIN WaitOnAddress(volatile void*,void*,u32,u32);
API void WIN WakeByAddressAll(void*);
API HANDLE WIN GetCurrentObject(HANDLE,u32);
API i32 WIN GetObjectA(HANDLE,i32,void*);
API i32 WIN GetBitmapBits(HANDLE,i32,void*);
API i32 WIN GdiFlush(void);
#define STREAM_SIZE (MNM_FRAME_V1_SIZE)
typedef i32 (WIN *Query)(void*,const u8*,void**);
typedef i32 (WIN *CreateSurface)(void*,void*,void**,void*);
typedef i32 (WIN *Blt)(void*,void*,void*,void*,u32,void*);
typedef i32 (WIN *Flip)(void*,void*,u32);
typedef i32 (WIN *Description)(void*,void*);
typedef i32 (WIN *Lock)(void*,void*,void*,u32,HANDLE);
typedef i32 (WIN *Unlock)(void*,void*);
typedef i32 (WIN *CreateDraw)(void*,void**,void*);
static CreateDraw original_create;
static u32 command_application_stop_requested,command_application_closed;
static u32* stream;
static u32 readback_disabled;
static volatile i32 capture_busy,table_busy;
#ifndef MNM_RENDER_SELFTEST
static u32 last_capture;
#endif
/* Shared vtables, not object addresses: records survive object Release/reuse. */
struct Table {void** vtable;void* original[33];u32 kind;};
static struct Table tables[32];static u32 table_count;
static void copy(void* to,const void* from,u32 length){
    /* PE32, no CRT and no SIMD state changes. Inputs are non-overlapping,
     * as in the previous forward byte loop. REP handles unaligned rows. */
    __asm__ volatile("cld; rep movsb" : "+D"(to), "+S"(from), "+c"(length) : : "memory", "cc");
}
static void zero(void* to,u32 length){u8* p=to;while(length--)*p++=0;}
static int same(const void* a,const void* b,u32 size){const u8* x=a;const u8* y=b;while(size--)if(*x++!=*y++)return 0;return 1;}
static int readable(const void* pointer,u32 size){
    u32 at=(u32)pointer,end=at+size;if(!at || end<at)return 0;
    while(at<end){u32 m[7];if(VirtualQuery((void*)at,m,28)!=28||m[4]!=0x1000||(m[5]&0x101))return 0;
        u32 next=m[0]+m[3];if(next<=at)return 0;at=next;}return 1;
}
static struct Table* lookup(void* object){
    void** table=*(void***)object;
    for(u32 i=0;i<__atomic_load_n(&table_count,__ATOMIC_ACQUIRE);++i)if(tables[i].vtable==table)return tables+i;
    return 0;
}
static void install_table(void*,u32);
#include "command_gate.h"
#include "input_polling.h"
#include "media_bridge.h"
static i32 WIN input_cooperative(void* object,void* window,u32 flags){
    struct Table* table=lookup(object);i32 result=((i32 (WIN *)(void*,void*,u32))table->original[20])(object,window,flags);
    if(result>=0 && window)input_window=window;return result;
}
#include "command_channel.h"
#include "draw_capture.h"
static void game_copy_stage(u32);
struct GameCopyLease {u32 held,observe,deferred;};
static struct GameCopyLease game_copy_bind_enter(void);
static void game_copy_leave(struct GameCopyLease*);
#include "copy_timing.h"
#include "../shadow/keyed_words.h"
#include "lock_lifecycle.h"
#include "lock_flip.h"
#include "lock_dc.h"
#include "command_pressure.h"
static void lock_diagnostic_worker_start(void);
#include "command_scheduler.h"
#include "copy_order.h"
#include "native_lifetime.h"
#include "cpu_reader.h"
#include "lock_diagnostic_worker.h"
static int command_control_start(void);
#include "command_lifecycle.h"
#include "command_recovery.h"
#include "command_control.h"
#include "command_application_stop.h"
static u32 guid_kind(const u8* guid){
    static const u8 ids[8][16]={
      {0x80,0xdb,0x14,0x6c,0x33,0xa7,0xce,0x11,0xa5,0x21,0,0x20,0xaf,0x0b,0xe5,0x60},
      {0xe0,0xf3,0xa6,0xb3,0x43,0x2b,0xcf,0x11,0xa2,0xde,0,0xaa,0,0xb9,0x33,0x56},
      {0x9a,0x50,0x59,0x9c,0xbd,0x39,0xd1,0x11,0x8c,0x4a,0,0xc0,0x4f,0xd9,0x30,0xc5},
      {0xc0,0x5e,0xe6,0x15,0x9c,0x3b,0xd2,0x11,0xb9,0x2f,0,0x60,0x97,0x97,0xea,0x5b},
      {0x81,0xdb,0x14,0x6c,0x33,0xa7,0xce,0x11,0xa5,0x21,0,0x20,0xaf,0x0b,0xe5,0x60},
      {0x85,0x58,0x80,0x57,0xec,0x6e,0xcf,0x11,0x94,0x41,0xa8,0x23,3,0xc1,0x0e,0x27},
      {0x30,0x86,0x2b,0x0b,0x35,0xad,0xd0,0x11,0x8e,0xa6,0,0x60,0x97,0x97,0xea,0x5b},
      {0x80,0x5a,0x67,0x06,0x9b,0x3b,0xd2,0x11,0xb9,0x2f,0,0x60,0x97,0x97,0xea,0x5b}};
    static const u32 kinds[8]={1,2,4,7,11,12,14,17};
    static const u8 palette[16]={0x84,0xdb,0x14,0x6c,0x33,0xa7,0xce,0x11,0xa5,0x21,0,0x20,0xaf,0x0b,0xe5,0x60};
    if(same(guid,palette,16))return 20;
    for(u32 i=0;i<8;++i)if(same(guid,ids[i],16))return kinds[i];return 0;
}
static void install_table(void*,u32);
static i32 WIN query(void* object,const u8* guid,void** result){
    COMMAND_CALLBACK(((Query)lookup(object)->original[0])(object,guid,result));
    struct GameCopyLease copy_lease __attribute__((cleanup(game_copy_leave)))=game_copy_enter(object);
    if(!copy_lease.observe){game_lifetime_invalidate();i32 forwarded=((Query)lookup(object)->original[0])(object,guid,result);game_lifetime_invalidate();game_copy_unobserved(object);return forwarded;}
    u32 entry=GetLastError();int token=history_enter();struct Table* t=lookup(object);SetLastError(entry);i32 status=((Query)t->original[0])(object,guid,result);u32 error=GetLastError();
    if(status>=0 && result && *result && guid){u32 kind=guid_kind(guid);if(kind)install_table(*result,kind);
        if(t->kind>=11 && t->kind<=17 && kind>=11 && kind<=17)game_alias_observed(object,*result,kind);
        if(t->kind==20 && kind==20)game_palette_alias(object,*result);
        if(token){if(t->kind==20)history_palette_alias(object,*result);else history_alias(object,*result);}}
    history_leave(token);SetLastError(error);return status;
}
static u32 WIN surface_release(void* object){
    COMMAND_CALLBACK(((u32 (WIN *)(void*))lookup(object)->original[2])(object));
    struct GameCopyLease copy_lease __attribute__((cleanup(game_copy_leave)))=game_copy_enter(object);
    if(!copy_lease.observe){game_lifetime_invalidate();u32 forwarded=((ReleaseObject)lookup(object)->original[2])(object);game_lifetime_invalidate();game_copy_unobserved(object);return forwarded;}
    u32 entry=GetLastError();int token=history_enter();struct HistorySurface* h=token?history_surface_resolve(object):0;
    struct Table* t=lookup(object);SetLastError(entry);u32 remaining=((ReleaseObject)t->original[2])(object),error=GetLastError();
    u32 backing_live=!remaining && game_copy_native_backing_live && game_copy_native_backing_live(object)==1;
    if(!remaining && !backing_live)game_lock_retire(object);
    if(token)history_release(h,backing_live?1:remaining);history_leave(token);SetLastError(error);return remaining;
}
static i32 WIN create_surface(void* object,void* desc,void** result,void* outer){
    COMMAND_CALLBACK(((CreateSurface)lookup(object)->original[6])(object,desc,result,outer));
    struct GameCopyLease copy_lease __attribute__((cleanup(game_copy_leave)))=game_copy_enter(object);
    if(!copy_lease.observe){game_lifetime_invalidate();i32 forwarded=((CreateSurface)lookup(object)->original[6])(object,desc,result,outer);game_lifetime_invalidate();game_copy_unobserved(object);return forwarded;}
    u32 entry=GetLastError();struct Table* t=lookup(object);u32 input[31];zero(input,sizeof(input));
    u32 size=t->kind>=4?124:108;int valid=lock_capture_path_length && readable(desc,size) && *(u32*)desc==size;
    if(valid)copy(input,desc,size);SetLastError(entry);
    i32 status=((CreateSurface)t->original[6])(object,desc,result,outer);u32 error=GetLastError();
    if(status>=0 && result && *result){install_table(*result,t->kind+10);game_surface_created(*result,t->kind+10,valid?input:0);}
    draw_event(6,(u32)__builtin_return_address(0),object,status>=0 && result?*result:0,0,status,0,0);
    SetLastError(error);return status;
}
static i32 WIN create_palette(void* object,u32 flags,void* entries,void** result,void* outer){
    COMMAND_CALLBACK(((i32 (WIN *)(void*,u32,void*,void**,void*))lookup(object)->original[5])(object,flags,entries,result,outer));
    struct GameCopyLease copy_lease __attribute__((cleanup(game_copy_leave)))=game_copy_enter(object);
    if(!copy_lease.observe){game_lifetime_invalidate();i32 forwarded=((i32 (WIN *)(void*,u32,void*,void**,void*))lookup(object)->original[5])(object,flags,entries,result,outer);game_lifetime_invalidate();game_copy_unobserved(object);return forwarded;}
    u32 entry=GetLastError();struct Table* t=lookup(object);u8 colors[1024];
    u32 count=game_palette_entry_count(flags);
    int valid=count && readable(entries,count*4);if(valid){zero(colors,1024);copy(colors,entries,count*4);}SetLastError(entry);
    i32 status=((i32 (WIN *)(void*,u32,void*,void**,void*))t->original[5])(object,flags,entries,result,outer);u32 error=GetLastError();
    if(status>=0 && result && *result){install_table(*result,20);
        if(valid){struct Table* palette=lookup(*result);valid=palette && ((i32(WIN*)(void*,u32,u32,u32,void*))palette->original[4])(*result,0,0,count,colors)>=0;}
        game_palette_created(*result,flags,valid?colors:0);}
    SetLastError(error);return status;
}
static i32 WIN palette_caps(void* object,u32* caps){
    COMMAND_CALLBACK(((i32 (WIN *)(void*,u32*))lookup(object)->original[3])(object,caps));
    struct GameCopyLease copy_lease __attribute__((cleanup(game_copy_leave)))=game_copy_enter(object);
    if(!copy_lease.observe){game_metadata_invalidate();i32 result=((i32 (WIN *)(void*,u32*))lookup(object)->original[3])(object,caps);game_metadata_invalidate();game_copy_unobserved(object);return result;}
    u32 entry=GetLastError();struct Table* t=lookup(object);SetLastError(entry);
    i32 status=((i32 (WIN *)(void*,u32*))t->original[3])(object,caps);u32 error=GetLastError();
    if(status>=0 && readable(caps,4))game_palette_caps(object,*caps);SetLastError(error);return status;
}
static i32 WIN palette_get_entries(void* object,u32 flags,u32 first,u32 count,void* entries){
    COMMAND_CALLBACK(((i32 (WIN *)(void*,u32,u32,u32,void*))lookup(object)->original[4])(object,flags,first,count,entries));
    struct GameCopyLease copy_lease __attribute__((cleanup(game_copy_leave)))=game_copy_enter(object);
    if(!copy_lease.observe){game_metadata_invalidate();i32 result=((i32 (WIN *)(void*,u32,u32,u32,void*))lookup(object)->original[4])(object,flags,first,count,entries);game_metadata_invalidate();game_copy_unobserved(object);return result;}
    u32 entry=GetLastError();struct Table* t=lookup(object);struct GamePaletteUpdate pending;
    game_palette_before(object,flags,first,count,entries,0,&pending);SetLastError(entry);
    i32 status=((i32 (WIN *)(void*,u32,u32,u32,void*))t->original[4])(object,flags,first,count,entries);u32 error=GetLastError();
    game_palette_after(object,first,count,entries,1,&pending,status);SetLastError(error);return status;
}
static i32 WIN surface_get_palette(void* object,void** result){
    COMMAND_CALLBACK(((i32 (WIN *)(void*,void**))lookup(object)->original[20])(object,result));
    struct GameCopyLease copy_lease __attribute__((cleanup(game_copy_leave)))=game_copy_enter(object);
    if(!copy_lease.observe){game_metadata_invalidate();i32 forwarded=((i32 (WIN *)(void*,void**))lookup(object)->original[20])(object,result);game_metadata_invalidate();game_copy_unobserved(object);return forwarded;}
    u32 entry=GetLastError();struct Table* t=lookup(object);SetLastError(entry);
    i32 status=((i32 (WIN *)(void*,void**))t->original[20])(object,result);u32 error=GetLastError();
    if(status>=0 && result && *result){install_table(*result,20);game_surface_palette(object,*result);}
    SetLastError(error);return status;
}
static i32 WIN surface_attached(void* object,u32* caps,void** result){
    COMMAND_CALLBACK(((i32 (WIN *)(void*,void*,void**))lookup(object)->original[12])(object,caps,result));
    struct GameCopyLease copy_lease __attribute__((cleanup(game_copy_leave)))=game_copy_enter(object);
    if(!copy_lease.observe){game_metadata_invalidate();i32 forwarded=((i32 (WIN *)(void*,void*,void**))lookup(object)->original[12])(object,caps,result);game_metadata_invalidate();game_copy_unobserved(object);return forwarded;}
    u32 entry=GetLastError();struct Table* t=lookup(object);u32 requested[4]={0};u32 size=t->kind>=14?16:4;
    int valid=readable(caps,size);if(valid)copy(requested,caps,size);SetLastError(entry);
    i32 status=((i32 (WIN *)(void*,void*,void**))t->original[12])(object,caps,result);u32 error=GetLastError();
    if(status>=0 && result && *result){install_table(*result,t->kind);game_attached_observed(object,*result,valid?requested:0);}
    SetLastError(error);return status;
}
static i32 WIN surface_add_attached(void* object,void* other){
    COMMAND_CALLBACK(((i32 (WIN *)(void*,void*))lookup(object)->original[3])(object,other));
    struct GameCopyLease copy_lease __attribute__((cleanup(game_copy_leave)))=game_copy_enter(object);
    if(!copy_lease.observe){game_metadata_invalidate();i32 forwarded=((i32 (WIN *)(void*,void*))lookup(object)->original[3])(object,other);game_metadata_invalidate();game_copy_unobserved(object);return forwarded;}
    u32 entry=GetLastError();struct Table* t=lookup(object);SetLastError(entry);
    i32 status=((i32 (WIN *)(void*,void*))t->original[3])(object,other);u32 error=GetLastError();
    if(status>=0)game_metadata_invalidate();SetLastError(error);return status;
}
static i32 WIN surface_delete_attached(void* object,u32 flags,void* other){
    COMMAND_CALLBACK(((i32 (WIN *)(void*,u32,void*))lookup(object)->original[8])(object,flags,other));
    struct GameCopyLease copy_lease __attribute__((cleanup(game_copy_leave)))=game_copy_enter(object);
    if(!copy_lease.observe){game_metadata_invalidate();i32 forwarded=((i32 (WIN *)(void*,u32,void*))lookup(object)->original[8])(object,flags,other);game_metadata_invalidate();game_copy_unobserved(object);return forwarded;}
    u32 entry=GetLastError();struct Table* t=lookup(object);SetLastError(entry);
    i32 status=((i32 (WIN *)(void*,u32,void*))t->original[8])(object,flags,other);u32 error=GetLastError();
    if(status>=0)game_metadata_invalidate();SetLastError(error);return status;
}
static i32 WIN surface_desc(void* object,u32* desc){
    COMMAND_OBSERVATION_CALLBACK(((Description)lookup(object)->original[22])(object,desc));
    struct GameCopyLease copy_lease __attribute__((cleanup(game_copy_leave)))=game_copy_observation_enter(object);
    if(!copy_lease.observe)return ((Description)lookup(object)->original[22])(object,desc);
    u32 entry=GetLastError();struct Table* t=lookup(object);SetLastError(entry);
    i32 status=((Description)t->original[22])(object,desc);u32 error=GetLastError();
    game_surface_described(object,t->kind,desc,status);SetLastError(error);return status;
}

static void capture(void* object){
    if(readback_disabled || !stream || !__sync_bool_compare_and_swap(&capture_busy,0,1))return;
    u32 saved_error=GetLastError();
    struct Table* t=lookup(object);
    u32 desc[31];zero(desc,sizeof(desc));desc[0]=t->kind>=14?124:108;
    if(((Description)t->original[22])(object,desc)<0 || !(desc[26]&0x200))goto done;
#ifndef MNM_RENDER_SELFTEST
    u32 now=GetTickCount();
    if(now-last_capture<16){SetLastError(saved_error);__sync_lock_release(&capture_busy);return;}
    last_capture=now;
#endif
    zero(desc,sizeof(desc));desc[0]=t->kind>=14?124:108;
    i32 lock_result=((Lock)t->original[25])(object,0,desc,0x4810,0);
    if(lock_result<0){render_failure("primary_lock",lock_result,object,t->kind,0x4810);__atomic_store_n(stream+MNM_FRAME_V1_STATUS_OFFSET/4,MNM_FRAME_V1_STATUS_LOCK_FAILED,__ATOMIC_RELEASE);goto done;}
    u32 width=desc[3],height=desc[2],bits=desc[21],bytes=bits/8;
    i32 pitch=(i32)desc[4];u8* pixels=(u8*)desc[9];u8 palette[1024];const u8* colors=0;
    int ok=0;
    if(width && height && width<=MNM_FRAME_V1_MAX_WIDTH && height<=MNM_FRAME_V1_MAX_HEIGHT && (bits==8||bits==16||bits==24||bits==32) &&
       pitch!=(-2147483647-1) && (u32)(pitch<0?-pitch:pitch)<=32768 && (u32)(pitch<0?-pitch:pitch)>=width*bytes){
        const u8* start=pitch<0?pixels+(i32)(height-1)*pitch:pixels;
        if(readable(start,(height-1)*(u32)(pitch<0?-pitch:pitch)+width*bytes)){
            if(bits==8 && (desc[19]&0x20)){
                void* pal=0;
                typedef i32 (WIN *GetPalette)(void*,void**);
                typedef i32 (WIN *GetEntries)(void*,u32,u32,u32,void*);
                if(((GetPalette)t->original[20])(object,&pal)>=0 && pal){
                    void** vt=*(void***)pal;if(((GetEntries)vt[4])(pal,0,0,256,palette)>=0)colors=palette;
                    observer_release(pal);
                }
            }
            u32 sequence=__atomic_load_n(stream+MNM_FRAME_V1_SEQUENCE_OFFSET/4,__ATOMIC_RELAXED);
            __atomic_store_n(stream+MNM_FRAME_V1_SEQUENCE_OFFSET/4,sequence+1,__ATOMIC_SEQ_CST);
            ok=render_pixels((u8*)stream+MNM_FRAME_V1_PIXELS_OFFSET,width,height,pixels,pitch,bits,desc[22],desc[23],desc[24],colors);
            if(ok){stream[MNM_FRAME_V1_WIDTH_OFFSET/4]=width;stream[MNM_FRAME_V1_HEIGHT_OFFSET/4]=height;stream[MNM_FRAME_V1_STRIDE_OFFSET/4]=width*MNM_FRAME_V1_BYTES_PER_PIXEL;stream[MNM_FRAME_V1_PIXEL_FORMAT_OFFSET/4]=MNM_FRAME_V1_PIXEL_FORMAT_RGBA8888;++stream[MNM_FRAME_V1_FRAME_COUNT_OFFSET/4];stream[MNM_FRAME_V1_STATUS_OFFSET/4]=MNM_FRAME_V1_STATUS_FRAME_PUBLISHED;}
            else stream[MNM_FRAME_V1_STATUS_OFFSET/4]=MNM_FRAME_V1_STATUS_SURFACE_REJECTED;
            __atomic_store_n(stream+MNM_FRAME_V1_SEQUENCE_OFFSET/4,sequence+2,__ATOMIC_RELEASE);
        }
    }
    i32 unlock_result=((Unlock)t->original[32])(object,t->kind>=14?0:pixels);
    render_failure("primary_unlock",unlock_result,object,t->kind,0);
    if(!ok)__atomic_store_n(stream+MNM_FRAME_V1_STATUS_OFFSET/4,MNM_FRAME_V1_STATUS_SURFACE_REJECTED,__ATOMIC_RELEASE);
done:
    SetLastError(saved_error);__sync_lock_release(&capture_busy);
}
static i32 WIN blt(void* object,void* dest,void* source,void* rect,u32 flags,void* effects){
    COPY_COMMAND_CALLBACK(((Blt)lookup(object)->original[5])(object,dest,source,rect,flags,effects));
    struct GameCopyLease copy_lease __attribute__((cleanup(game_copy_leave)))=game_copy_enter(object);
    if(!copy_lease.observe){game_copy_routes_missed(2);i32 result=((Blt)lookup(object)->original[5])(object,dest,source,rect,flags,effects);game_copy_unobserved(object);return result;}
    u32 error=GetLastError(),caller=(u32)__builtin_return_address(0);
    struct Table* t=lookup(object);
    game_prepare_cpu_blit_target(object,source);
    int token=history_enter();struct DrawCapture* c=begin_draw(object,dest,source,rect,flags,effects,1,0,0,caller);
    if(token && !c)history_gap(6);
    struct GameBlit propagated;game_blit_before(object,dest,source,rect,flags,effects,0,0,0,&propagated);propagated.caller=caller;
    game_copy_callers_prepare(&propagated,(u32)__builtin_frame_address(0)+4,0);
    SetLastError(error);i32 status=propagated.gpu?game_gpu_blit(&propagated):((Blt)t->original[5])(object,dest,source,rect,flags,effects);error=GetLastError();
    game_blit_after(&propagated,status);
    game_copy_routes_finish(&propagated,status,game_gpu_census?game_gpu_census->header[6]:0);
    render_failure("application_blt",status,object,t->kind,flags);
    end_draw(c,object,status);draw_event(1,caller,object,source,flags,status,dest,rect);
    if(status>=0)capture(object);history_leave(token);SetLastError(error);return status;
}
static i32 WIN blt_fast(void* object,u32 x,u32 y,void* source,void* rect,u32 flags){
    COPY_COMMAND_CALLBACK(((i32 (WIN *)(void*,u32,u32,void*,void*,u32))lookup(object)->original[7])(object,x,y,source,rect,flags));
    struct GameCopyLease copy_lease __attribute__((cleanup(game_copy_leave)))=game_copy_enter(object);
    if(!copy_lease.observe){game_copy_routes_missed(2);i32 result=((BltFast)lookup(object)->original[7])(object,x,y,source,rect,flags);game_copy_unobserved(object);return result;}
    game_copy_stage(1);
    u32 error=GetLastError(),caller=(u32)__builtin_return_address(0);
    struct Table* t=lookup(object);
    int token=history_enter();struct DrawCapture* c=begin_draw(object,0,source,rect,flags,0,2,x,y,caller);
    if(token && !c)history_gap(6);
    game_copy_stage(2);
    struct GameBlit propagated;game_blit_before(object,0,source,rect,flags,0,1,x,y,&propagated);propagated.caller=caller;
    game_copy_callers_prepare(&propagated,(u32)__builtin_frame_address(0)+4,1);
    game_copy_stage(3);
    SetLastError(error);i32 status=propagated.gpu?game_gpu_blit(&propagated):((BltFast)t->original[7])(object,x,y,source,rect,flags);error=GetLastError();
    game_copy_stage(4);
    game_blit_after(&propagated,status);
    game_copy_routes_finish(&propagated,status,game_gpu_census?game_gpu_census->header[6]:0);
    game_copy_stage(5);
    render_failure("application_bltfast",status,object,t->kind,flags);
    end_draw(c,object,status);
    /* For a Fast event, left/top are x/y; right/bottom are deliberately zero. */
    u32 dest[4]={x,y,0,0};draw_event(2,caller,object,source,flags,status,dest,rect);
    game_copy_stage(6);
    if(status>=0)capture(object);history_leave(token);game_copy_stage(7);SetLastError(error);return status;
}
static i32 WIN flip(void* object,void* target,u32 flags){
    COMMAND_CALLBACK(((Flip)lookup(object)->original[11])(object,target,flags));
    struct GameCopyLease copy_lease __attribute__((cleanup(game_copy_leave)))=game_copy_enter(object);
    if(!copy_lease.observe){game_metadata_invalidate();i32 result=((Flip)lookup(object)->original[11])(object,target,flags);game_metadata_invalidate();game_copy_unobserved(object);return result;}
    u32 entry=GetLastError();int token=history_enter();struct Table* t=lookup(object);struct HistoryFlip pending;
    struct GameFlip owned;game_flip_before(object,target,flags,&owned);
    if(token)history_flip_before(object,target,flags,&pending);
    SetLastError(entry);i32 status=((Flip)t->original[11])(object,target,flags);u32 error=GetLastError();
    game_flip_after(&owned,status);
    render_failure("application_flip",status,object,t->kind,flags);
    if(token)history_flip_after(object,&pending,status);
    draw_event(3,(u32)__builtin_return_address(0),object,target,flags,status,0,0);
    if(status>=0)capture(object);history_leave(token);SetLastError(error);return status;
}
static i32 WIN surface_lock(void* object,void* rect,void* desc,u32 flags,HANDLE event){
    struct CommandLease command_lease __attribute__((cleanup(command_gate_leave)))=command_gate_enter();
    if(!command_lease.observe){i32 result=((Lock)lookup(object)->original[25])(object,rect,desc,flags,event);if(result>=0 && !command_lease.retired)command_borrow_add(object,1,0);return result;}
    struct GameCopyLease copy_lease __attribute__((cleanup(game_copy_leave)))=game_copy_enter(object);
    if(!copy_lease.observe){i32 result=((Lock)lookup(object)->original[25])(object,rect,desc,flags,event);if(result>=0)command_borrow_add(object,1,0);game_copy_unobserved(object);return result;}
    game_copy_stage(10);
    u32 entry=GetLastError();struct Rect region;int region_valid=rect && readable(rect,16);if(region_valid)copy(&region,rect,16);
    int token=history_enter();struct Table* t=lookup(object);game_copy_stage(11);SetLastError(entry);i32 status=((Lock)t->original[25])(object,rect,desc,flags,event);u32 error=GetLastError();
    game_copy_stage(12);
    game_lock_observed(object,t,rect,region_valid?&region:0,desc,flags,status);
    game_copy_stage(13);
    render_failure("application_lock",status,object,t->kind,flags);
    game_copy_stage(14);
    if(token)history_lock(object,rect,desc,flags,status);
    game_copy_stage(15);
    draw_event(4,(u32)__builtin_return_address(0),object,0,flags,status,rect,0);game_copy_stage(16);history_leave(token);SetLastError(error);return status;
}
static i32 WIN surface_unlock(void* object,void* rect){
    COMMAND_CALLBACK(command_borrow_release(object,1,0,((Unlock)lookup(object)->original[32])(object,rect)));
    struct GameCopyLease copy_lease __attribute__((cleanup(game_copy_leave)))=game_copy_enter(object);
    if(!copy_lease.observe){i32 result=command_borrow_release(object,1,0,((Unlock)lookup(object)->original[32])(object,rect));game_copy_unobserved(object);return result;}
    game_copy_stage(20);
    u32 error=GetLastError();int token=history_enter();struct Snapshot pending;zero(&pending,sizeof(pending));
    struct Table* t=lookup(object);
    game_copy_stage(21);
    struct GameUnlock game_pending;game_unlock_before(object,t->kind,rect,&game_pending);
    game_copy_stage(22);
    if(token)history_unlock_before(object,rect,&pending);SetLastError(error);
    game_copy_stage(23);
    i32 status=command_borrow_release(object,1,0,((Unlock)t->original[32])(object,rect));error=GetLastError();
    game_copy_stage(24);
    game_unlock_after(&game_pending,status);
    game_copy_stage(25);
    render_failure("application_unlock",status,object,t->kind,0);
    if(token)history_unlock_after(object,&pending,status);
    game_copy_stage(26);
    draw_event(5,(u32)__builtin_return_address(0),object,0,0,status,0,0);history_leave(token);SetLastError(error);return status;
}
static i32 WIN surface_restore(void* object){
    COMMAND_CALLBACK(((i32 (WIN *)(void*))lookup(object)->original[27])(object));
    struct GameCopyLease copy_lease __attribute__((cleanup(game_copy_leave)))=game_copy_enter(object);
    if(!copy_lease.observe){game_metadata_invalidate();i32 forwarded=((i32 (WIN *)(void*))lookup(object)->original[27])(object);game_metadata_invalidate();game_copy_unobserved(object);return forwarded;}
    u32 entry=GetLastError();int token=history_enter();struct Table* t=lookup(object);SetLastError(entry);
    i32 status=((i32 (WIN *)(void*))t->original[27])(object);u32 error=GetLastError();
    if(status>=0){game_surface_invalidate(object);game_surface_key(object,8,0,0);}
    if(token && status>=0 && history_find(object))history_gap(6);history_leave(token);SetLastError(error);return status;
}
static i32 WIN surface_dc(void* object,void** output){
    struct CommandLease command_lease __attribute__((cleanup(command_gate_leave)))=command_gate_enter();
    if(!command_lease.observe){i32 result=((GetObject)lookup(object)->original[17])(object,output);u32 error=GetLastError();if(result>=0 && !command_lease.retired)command_borrow_add(object,2,readable(output,4)?*output:0);SetLastError(error);return result;}
    struct GameCopyLease copy_lease __attribute__((cleanup(game_copy_leave)))=game_copy_enter(object);
    if(!copy_lease.observe){i32 result=((GetObject)lookup(object)->original[17])(object,output);u32 error=GetLastError();if(result>=0)command_borrow_add(object,2,readable(output,4)?*output:0);game_copy_unobserved(object);SetLastError(error);return result;}
    struct CpuJournalContext journal_context __attribute__((cleanup(cpu_journal_leave)));zero(&journal_context,sizeof(journal_context));
    cpu_journal_enter(&journal_context,MNM_CRJ_GET_DC,(u32)__builtin_return_address(0),object,0,0);
    u32 entry=GetLastError();int token=history_enter();struct Table* t=lookup(object);SetLastError(entry);
    game_materialize_dc(object);SetLastError(entry);
    i32 status=((GetObject)t->original[17])(object,output);u32 error=GetLastError();
    if(status>=0)game_dc_acquired(object,readable(output,4)?*output:0);
    cpu_journal_plain(MNM_CRJ_DC_RETURN,object,readable(output,4)?*output:0,status);journal_context.result=(u32)status;
    if(token && status>=0 && history_find(object))history_gap(6);history_leave(token);SetLastError(error);return status;
}
static i32 WIN surface_release_dc(void* object,void* dc){
    COMMAND_CALLBACK(command_borrow_release(object,2,dc,((i32 (WIN *)(void*,void*))lookup(object)->original[26])(object,dc)));
    struct GameCopyLease copy_lease __attribute__((cleanup(game_copy_leave)))=game_copy_enter(object);
    if(!copy_lease.observe){i32 result=command_borrow_release(object,2,dc,((i32 (WIN *)(void*,void*))lookup(object)->original[26])(object,dc));game_copy_unobserved(object);return result;}
    struct CpuJournalContext journal_context __attribute__((cleanup(cpu_journal_leave)));zero(&journal_context,sizeof(journal_context));
    cpu_journal_enter(&journal_context,MNM_CRJ_RELEASE_DC,(u32)__builtin_return_address(0),object,0,0);
    u32 entry=GetLastError();struct Table* t=lookup(object);
    struct GameDC pending;game_dc_before(object,dc,&pending);
    SetLastError(entry);i32 status=command_borrow_release(object,2,dc,((i32 (WIN *)(void*,void*))t->original[26])(object,dc));u32 error=GetLastError();
    game_dc_after(&pending,dc,status);journal_context.result=(u32)status;SetLastError(error);return status;
}
static i32 surface_property(void* object,void* value,u32 slot){
    COMMAND_CALLBACK(((i32 (WIN *)(void*,void*))lookup(object)->original[slot])(object,value));
    struct GameCopyLease copy_lease __attribute__((cleanup(game_copy_leave)))=game_copy_enter(object);
    if(!copy_lease.observe){game_metadata_invalidate();i32 result=((i32 (WIN *)(void*,void*))lookup(object)->original[slot])(object,value);game_metadata_invalidate();game_copy_unobserved(object);return result;}
    u32 entry=GetLastError();int token=history_enter();struct Table* t=lookup(object);SetLastError(entry);
    i32 status=((i32 (WIN *)(void*,void*))t->original[slot])(object,value);u32 error=GetLastError();
    if(status>=0 && slot==28)game_surface_clipper(object,value);
    if(token && status>=0 && history_find(object))history_gap(6);history_leave(token);SetLastError(error);return status;
}
static i32 WIN surface_palette(void* object,void* palette){
    COMMAND_CALLBACK(((i32 (WIN *)(void*,void*))lookup(object)->original[31])(object,palette));
    struct GameCopyLease copy_lease __attribute__((cleanup(game_copy_leave)))=game_copy_enter(object);
    if(!copy_lease.observe){game_metadata_invalidate();i32 result=((i32 (WIN *)(void*,void*))lookup(object)->original[31])(object,palette);game_metadata_invalidate();game_copy_unobserved(object);return result;}
    u32 entry=GetLastError();int token=history_enter();struct Table* t=lookup(object);SetLastError(entry);
    i32 status=((i32 (WIN *)(void*,void*))t->original[31])(object,palette);u32 error=GetLastError();
    if(status>=0){if(palette)install_table(palette,20);game_surface_palette(object,palette);}
    if(token && status>=0)history_set_palette(object,palette);
    history_leave(token);SetLastError(error);return status;
}
static u32 WIN palette_release(void* object){
    COMMAND_CALLBACK(((u32 (WIN *)(void*))lookup(object)->original[2])(object));
    struct GameCopyLease copy_lease __attribute__((cleanup(game_copy_leave)))=game_copy_enter(object);
    if(!copy_lease.observe){game_lifetime_invalidate();u32 forwarded=((ReleaseObject)lookup(object)->original[2])(object);game_lifetime_invalidate();game_copy_unobserved(object);return forwarded;}
    u32 entry=GetLastError();int token=history_enter();struct HistoryPalette* p=token?history_palette_resolve(object):0;
    struct Table* t=lookup(object);SetLastError(entry);
    u32 remaining=((ReleaseObject)t->original[2])(object),error=GetLastError();
    if(!remaining && lock_capture_path_length){if(game_session_palette_resources)game_palette_retired(object);else game_metadata_invalidate();}
    if(token)history_palette_release(p,remaining);history_leave(token);SetLastError(error);return remaining;
}
static i32 WIN palette_entries(void* object,u32 flags,u32 first,u32 count,void* entries){
    COMMAND_CALLBACK(((i32 (WIN *)(void*,u32,u32,u32,void*))lookup(object)->original[6])(object,flags,first,count,entries));
    struct GameCopyLease copy_lease __attribute__((cleanup(game_copy_leave)))=game_copy_enter(object);
    if(!copy_lease.observe){game_metadata_invalidate();i32 result=((i32 (WIN *)(void*,u32,u32,u32,void*))lookup(object)->original[6])(object,flags,first,count,entries);game_metadata_invalidate();game_copy_unobserved(object);return result;}
    u32 entry=GetLastError();int token=history_enter();struct Table* t=lookup(object);SetLastError(entry);
    struct GamePaletteUpdate pending;game_palette_before(object,flags,first,count,entries,1,&pending);SetLastError(entry);
    i32 status=((i32 (WIN *)(void*,u32,u32,u32,void*))t->original[6])(object,flags,first,count,entries);u32 error=GetLastError();
    game_palette_after(object,first,count,entries,0,&pending,status);
    if(token && status>=0)history_palette_entries(object,flags,first,count);
    history_leave(token);SetLastError(error);return status;
}
static i32 WIN palette_initialize(void* object,void* draw,u32 flags,void* entries){
    COMMAND_CALLBACK(((i32 (WIN *)(void*,void*,u32,void*))lookup(object)->original[5])(object,draw,flags,entries));
    struct GameCopyLease copy_lease __attribute__((cleanup(game_copy_leave)))=game_copy_enter(object);
    if(!copy_lease.observe){game_metadata_invalidate();i32 result=((i32 (WIN *)(void*,void*,u32,void*))lookup(object)->original[5])(object,draw,flags,entries);game_metadata_invalidate();game_copy_unobserved(object);return result;}
    u32 entry=GetLastError();int token=history_enter();struct Table* t=lookup(object);SetLastError(entry);
    i32 status=((i32 (WIN *)(void*,void*,u32,void*))t->original[5])(object,draw,flags,entries);u32 error=GetLastError();
    if(status>=0)game_palette_invalidated(object);
    if(token && status>=0 && history_palette_resolve(object))history_gap(5);
    history_leave(token);SetLastError(error);return status;
}
static i32 WIN surface_color_key(void* object,u32 flags,u32* key){
    COMMAND_CALLBACK(((i32 (WIN *)(void*,u32,u32*))lookup(object)->original[29])(object,flags,key));
    struct GameCopyLease copy_lease __attribute__((cleanup(game_copy_leave)))=game_copy_enter(object);
    if(!copy_lease.observe){game_metadata_invalidate();i32 result=((i32 (WIN *)(void*,u32,u32*))lookup(object)->original[29])(object,flags,key);game_metadata_invalidate();game_copy_unobserved(object);return result;}
    u32 entry=GetLastError(),saved[2]={0};int valid=!key || readable(key,8);if(key && valid)copy(saved,key,8);
    struct Table* t=lookup(object);SetLastError(entry);
    i32 status=((i32 (WIN *)(void*,u32,void*))t->original[29])(object,flags,key);u32 error=GetLastError();
    if(status>=0)game_surface_key(object,flags,valid,key?saved:0);
    SetLastError(error);return status;
}
static i32 WIN surface_clipper(void* object,void* clipper){return surface_property(object,clipper,28);}
static i32 WIN surface_batch(void* object,void* batch,u32 count,u32 flags){
    COMMAND_CALLBACK(((i32 (WIN *)(void*,void*,u32,u32))lookup(object)->original[6])(object,batch,count,flags));
    struct GameCopyLease copy_lease __attribute__((cleanup(game_copy_leave)))=game_copy_enter(object);
    if(!copy_lease.observe){game_metadata_invalidate();i32 forwarded=((i32 (WIN *)(void*,void*,u32,u32))lookup(object)->original[6])(object,batch,count,flags);game_metadata_invalidate();game_copy_unobserved(object);return forwarded;}
    u32 entry=GetLastError();int token=history_enter();struct Table* t=lookup(object);SetLastError(entry);
    i32 status=((i32 (WIN *)(void*,void*,u32,u32))t->original[6])(object,batch,count,flags);u32 error=GetLastError();
    if(status>=0)game_surface_invalidate(object);
    if(token && status>=0 && history_find(object))history_gap(6);history_leave(token);SetLastError(error);return status;
}
static void install_table(void* object,u32 kind){
    if(!stream || !readable(object,4) || !__sync_bool_compare_and_swap(&table_busy,0,1))return;
    if(lookup(object))goto done;
    u32 count=__atomic_load_n(&table_count,__ATOMIC_RELAXED),length=kind<10?(input_words?21:7):kind==20?7:33,protection;
    void** vt=*(void***)object;
    if(count>=32 || !readable(vt,length*4) || !VirtualProtect(vt,length*4,0x40,&protection))goto done;
    struct Table* t=tables+count;t->vtable=vt;t->kind=kind;copy(t->original,vt,length*4);
    __atomic_store_n(&table_count,count+1,__ATOMIC_RELEASE);
    __atomic_store_n(vt,(void*)&query,__ATOMIC_RELEASE);
    if(kind<10){__atomic_store_n(vt+6,(void*)&create_surface,__ATOMIC_RELEASE);
        if(input_words)__atomic_store_n(vt+20,(void*)&input_cooperative,__ATOMIC_RELEASE);
        if(lock_capture_path_length)__atomic_store_n(vt+5,(void*)&create_palette,__ATOMIC_RELEASE);
    }
    else if(kind==20){
        if(lock_capture_path_length){__atomic_store_n(vt+3,(void*)&palette_caps,__ATOMIC_RELEASE);__atomic_store_n(vt+4,(void*)&palette_get_entries,__ATOMIC_RELEASE);
        }
        __atomic_store_n(vt+2,(void*)&palette_release,__ATOMIC_RELEASE);
        __atomic_store_n(vt+5,(void*)&palette_initialize,__ATOMIC_RELEASE);
        __atomic_store_n(vt+6,(void*)&palette_entries,__ATOMIC_RELEASE);
    }else {
        __atomic_store_n(vt+5,(void*)&blt,__ATOMIC_RELEASE);
        __atomic_store_n(vt+7,(void*)&blt_fast,__ATOMIC_RELEASE);
        __atomic_store_n(vt+11,(void*)&flip,__ATOMIC_RELEASE);
        if(lock_capture_path_length){
            __atomic_store_n(vt+20,(void*)&surface_get_palette,__ATOMIC_RELEASE);
            __atomic_store_n(vt+31,(void*)&surface_palette,__ATOMIC_RELEASE);
            __atomic_store_n(vt+12,(void*)&surface_attached,__ATOMIC_RELEASE);
            __atomic_store_n(vt+3,(void*)&surface_add_attached,__ATOMIC_RELEASE);
            __atomic_store_n(vt+8,(void*)&surface_delete_attached,__ATOMIC_RELEASE);
            __atomic_store_n(vt+22,(void*)&surface_desc,__ATOMIC_RELEASE);
            __atomic_store_n(vt+6,(void*)&surface_batch,__ATOMIC_RELEASE);
            __atomic_store_n(vt+17,(void*)&surface_dc,__ATOMIC_RELEASE);
            __atomic_store_n(vt+26,(void*)&surface_release_dc,__ATOMIC_RELEASE);
            __atomic_store_n(vt+27,(void*)&surface_restore,__ATOMIC_RELEASE);
            __atomic_store_n(vt+28,(void*)&surface_clipper,__ATOMIC_RELEASE);
            __atomic_store_n(vt+29,(void*)&surface_color_key,__ATOMIC_RELEASE);
            __atomic_store_n(vt+2,(void*)&surface_release,__ATOMIC_RELEASE);
            __atomic_store_n(vt+25,(void*)&surface_lock,__ATOMIC_RELEASE);
            __atomic_store_n(vt+32,(void*)&surface_unlock,__ATOMIC_RELEASE);
        }
        if(draw_path[0]){
            __atomic_store_n(vt+2,(void*)&surface_release,__ATOMIC_RELEASE);
            __atomic_store_n(vt+6,(void*)&surface_batch,__ATOMIC_RELEASE);
            __atomic_store_n(vt+17,(void*)&surface_dc,__ATOMIC_RELEASE);
            __atomic_store_n(vt+27,(void*)&surface_restore,__ATOMIC_RELEASE);
            __atomic_store_n(vt+28,(void*)&surface_clipper,__ATOMIC_RELEASE);
            __atomic_store_n(vt+31,(void*)&surface_palette,__ATOMIC_RELEASE);
            __atomic_store_n(vt+25,(void*)&surface_lock,__ATOMIC_RELEASE);
            __atomic_store_n(vt+32,(void*)&surface_unlock,__ATOMIC_RELEASE);
        }
    }
    u32 ignored;VirtualProtect(vt,length*4,protection,&ignored);
done:__sync_lock_release(&table_busy);
}
static i32 WIN create_draw(void* guid,void** result,void* outer){
    COMMAND_CALLBACK(original_create(guid,result,outer));
    struct GameCopyLease copy_lease __attribute__((cleanup(game_copy_leave)))=game_copy_enter(0);
    u32 incoming=GetLastError();if(copy_lease.observe)RenderStartup();else game_lifetime_invalidate();SetLastError(incoming);
    __atomic_store_n(stream+MNM_FRAME_V1_STATUS_OFFSET/4,MNM_FRAME_V1_STATUS_INSIDE_CREATE,__ATOMIC_RELEASE); /* Entered DirectDrawCreate. */
    __atomic_add_fetch(stream+MNM_FRAME_V1_CREATE_COUNT_OFFSET/4,1,__ATOMIC_RELAXED);
    i32 status=original_create(guid,result,outer);u32 error=GetLastError();
    __atomic_store_n(stream+MNM_FRAME_V1_CREATE_HRESULT_OFFSET/4,(u32)status,__ATOMIC_RELAXED);
    if(!copy_lease.observe){game_lifetime_invalidate();game_copy_unobserved(0);}
    else if(status>=0 && result && *result)install_table(*result,1);
    u32 state=status<0?MNM_FRAME_V1_STATUS_CREATE_FAILED:copy_lease.observe && result && *result && lookup(*result)?MNM_FRAME_V1_STATUS_INTERFACE_INTERCEPTED:MNM_FRAME_V1_STATUS_INTERCEPTION_FAILED;
    __atomic_store_n(stream+MNM_FRAME_V1_STATUS_OFFSET/4,state,__ATOMIC_RELEASE);
    SetLastError(error);return status;
}
#include "adapter_startup.h"
__declspec(dllexport) void RenderAnchor(void){}
/* Save/Load menus draw destination-dependent panels before their first GetDC.
 * Synchronize at this explicit quiescent application boundary, before their
 * original callbacks acquire Lock. Never materialize ordinary World locks. */
/* Fresh source-wrapper allocation query. Serialize the facade registry and
 * physical zero scan with every intercepted creation/release/copy operation.
 * Only scalar proof leaves this call; no pixel pointer escapes the lease. */
__declspec(dllexport) u32 WIN RenderOwnedInitialZeroV1(void* object,u32 width,u32 height){
    u32 error=GetLastError(),ok=0;
    struct CommandLease callback __attribute__((cleanup(command_gate_leave)))=command_gate_enter();
    if(!callback.observe){SetLastError(error);return 0;}
    struct GameCopyLease lease __attribute__((cleanup(game_copy_leave)))=game_copy_enter(object);
    if(lease.observe&&game_copy_order_enabled&&game_resident_world&&game_native_cpu_transfer){
        u32 identity[8];
        if(game_native_cpu_transfer(object,identity,0,0)==1&&
           mnm_owned_initial_identity(identity,width,height)&&
           readable((void*)identity[0],identity[3]*identity[2])&&
           mnm_owned_initial_zero((const u8*)identity[0],width,height,identity[3]))ok=1;
    }
    SetLastError(error);return ok;
}
static u32 render_prepare_cpu_panel(u32 action,const char* diagnostic,u32 caller){
    u32 error=GetLastError(),ok=0;void* objects[32];u32 count=0;
    if(!game_resident_world){SetLastError(error);return 1;}
    struct CommandLease callback __attribute__((cleanup(command_gate_leave)))=command_gate_enter();
    if(!callback.observe){SetLastError(error);return 0;}
    struct GameCopyLease admission __attribute__((cleanup(game_copy_leave)))=game_copy_bind_enter();
    if(!admission.observe || !game_tracker_acquire()){SetLastError(error);return 0;}
    struct CpuJournalContext journal_context __attribute__((cleanup(cpu_journal_leave)));zero(&journal_context,sizeof(journal_context));
    cpu_journal_enter(&journal_context,action==2?MNM_CRJ_PREFERENCES:action?MNM_CRJ_LOAD:MNM_CRJ_SAVE,caller,0,0,0);
    game_surface_sync();
    /* Preflight every live GPU history before publishing any snapshots. The
     * ordered lease retains identities while each bounded reply releases the
     * tracker so command publication can continue. */
    if(!command_borrows_quiet())goto done;
    for(u32 i=0;i<32;++i)if(game_locks[i].active)goto done;
    for(u32 i=0;i<GAME_SURFACE_COUNT;++i){struct GameSurface* s=game_surfaces+i;
        if(!s->object || !s->gpu_history)continue;
        if(s->dc || !session_find(s->object) || count==32)goto done;
        objects[count++]=s->object;
    }
    ok=1;
done:
    game_tracker_release();
    if(ok){for(u32 i=0;i<count;++i)game_materialize_dc(objects[i]);
        lock_diagnostic(diagnostic,0,0,action,count,0,0,0);}
    journal_context.result=ok;SetLastError(error);return ok;
}
__declspec(dllexport) u32 WIN RenderPrepareStorageV1(u32 action){
    if(action>1)return 0;
    return render_prepare_cpu_panel(action,"resident_storage_materialized",(u32)__builtin_return_address(0));
}
/* Preferences' original glyph writer uses the cached World canvas without
 * opening a new writable Lock. Publish current CPU history before that callback,
 * under the same ownership/borrow preflight as Save/Load; never open stale pages. */
__declspec(dllexport) u32 WIN RenderPreparePreferencesV1(void){
    return render_prepare_cpu_panel(2,"resident_preferences_materialized",(u32)__builtin_return_address(0));
}
/* Application orchestration calls this before process exit, outside DllMain.
 * It closes capture admission while original drawing remains installed. */
__declspec(dllexport) u32 WIN RenderShutdown(u32 milliseconds){
    u32 error=GetLastError();
    struct CommandLifecycleLease lifecycle __attribute__((cleanup(command_lifecycle_leave)))=command_lifecycle_enter();
    if(!lifecycle.held){SetLastError(error);return 0;}
    COMMAND_LIFECYCLE_PAUSE(2);
    if(command_worker_joined){u32 complete=command_shutdown_complete;SetLastError(error);return complete;}
    struct GameCopyLease admission __attribute__((cleanup(game_copy_leave)))=game_copy_shutdown_enter();
    if(!admission.observe || !game_tracker_acquire()){SetLastError(error);return 0;}
    session_finish_owned();
    if(game_session_continuous && !session_started && !__atomic_load_n(&command_queue_end,__ATOMIC_ACQUIRE))command_channel_fail(MNM_RENDER_COMMANDS_V2_REASON_GAP);
    game_session_enabled=0;game_tracker_release();
    game_copy_leave(&admission);admission.held=0;
    int complete=command_scheduler_shutdown_locked(milliseconds);
    SetLastError(error);return complete;
}
#ifdef MNM_RENDER_SELFTEST
/* Actual mapped-journal/LastError control; absent from production exports. */
__declspec(dllexport) u32 WIN RenderReaderJournalControlForTest(u32 operation){
    if(!operation)return cpu_journal!=0;
    u32 error=GetLastError();struct CpuJournalContext c;zero(&c,sizeof(c));
    cpu_journal_enter(&c,MNM_CRJ_GET_DC,(u32)__builtin_return_address(0),0,0,0);
    c.result=23;cpu_journal_leave(&c);cpu_journal_close(1);SetLastError(error);return 23;
}
/* Read-only identity/colour inspection; execution still uses real COM hooks. */
__declspec(dllexport) u32 WIN RenderPaletteStateForTest(void* object,void* palette,u32* out){
    u32 error=GetLastError();if(!game_tracker_acquire()){SetLastError(error);return 0;}
    struct GamePalette* p=game_palette_find(palette,0);struct GameSurface* s=game_surface_find(object,0);
    out[0]=p?p->identity_generation:0;out[1]=p?game_palette_complete(p):0;out[2]=s && s->palette==palette;
    if(p)copy(out+3,p->colors,1024);else zero(out+3,1024);
    game_tracker_release();SetLastError(error);return 1;
}
/* Actual copy/tracker ownership held until a fixture releases the barrier.
 * Production has no barrier export or file wait. */
__declspec(dllexport) u32 WIN RenderResidentBindHoldForTest(void){
    u32 error=GetLastError();
    char mode[16];GetEnvironmentVariableA("MNM_BIND_CASE",mode,sizeof(mode));
    struct GameCopyLease lease __attribute__((cleanup(game_copy_leave)))={0,1,0};
    if(mode[0]!='t' || mode[1]!='r')lease=game_copy_enter(0);
    if(!lease.observe || !game_tracker_acquire()){SetLastError(error);return 0;}
    u32 mark=1,written,start=GetTickCount();
    HANDLE file=CreateFileA("bind-held.bin",0x40000000,1,0,1,0x80,0);
    int ready=file!=(HANDLE)-1 && WriteFile(file,&mark,4,&written,0) && written==4;
    if(file!=(HANDLE)-1)CloseHandle(file);
    while(ready && GetTickCount()-start<2000){
        file=CreateFileA("bind-release.bin",0x80000000,3,0,3,0x80,0);
        if(file!=(HANDLE)-1){CloseHandle(file);game_tracker_release();SetLastError(error);return 1;}
        Sleep(1);
    }
    game_tracker_release();SetLastError(error);return 0;
}
__declspec(dllexport) u32 WIN RenderResidentReentryForTest(u32* r){
    u32 error=GetLastError();struct GameCopyLease lease __attribute__((cleanup(game_copy_leave)))=game_copy_enter(0);
    u32 result=lease.held?RenderResidentWorldV1(r[0],r[1],r[2],r[3],r[4],r[5],r[6],r[7]):2;
    SetLastError(error);return result;
}
__declspec(dllexport) void WIN RenderLifecyclePauseForTest(u32 phase){__atomic_store_n(&command_lifecycle_pause,phase,__ATOMIC_RELEASE);}
/* Deterministic full-transition contention without production wait controls. */
__declspec(dllexport) void WIN RenderLifecycleGuardForTest(u32 held){
    __atomic_store_n(&command_shutdown_busy,held!=0,__ATOMIC_RELEASE);
}
__declspec(dllexport) u32 WIN RenderQueueForTest(const void* bytes,u32 length,u32 end){
    u32 error=GetLastError();command_scheduler_start();
    if(!game_tracker_acquire()){SetLastError(error);return 0;}
    int ok=command_channel_append(bytes,length,0,0,0,0);if(end)command_channel_end();
    game_tracker_release();SetLastError(error);return ok;
}
__declspec(dllexport) u32 WIN RenderCommandAdmissionForTest(void){
    u32 error=GetLastError();
    struct CommandLease callback __attribute__((cleanup(command_gate_leave)))=command_gate_enter();
    if(!callback.counted){SetLastError(error);return 0;}
    command_pressure_witness_for_test=1;
    struct GameCopyLease lease __attribute__((cleanup(game_copy_leave)))=game_copy_bind_enter();
    command_pressure_witness_for_test=0;
    u32 ready=lease.held && lease.observe;SetLastError(error);return ready;
}
__declspec(dllexport) void WIN RenderResidentHistoryForTest(void* callback){
    game_cpu_history=(i32 (WIN *)(const void*,u32,u32,u32,u32,u32))callback;
}
__declspec(dllexport) void WIN RenderInstallForTest(void* surface,u32 kind){u32 error=GetLastError();command_scheduler_start();install_table(surface,kind);SetLastError(error);}
__declspec(dllexport) u32 WIN RenderCallbackPublicationProbeForTest(u32 arm){
    u32 error=GetLastError(),calls=__atomic_load_n(&command_publication_probe_calls,__ATOMIC_RELAXED);
    if(arm){__atomic_store_n(&command_publication_probe_calls,0,__ATOMIC_RELAXED);__atomic_store_n(&command_publication_probe_thread,GetCurrentThreadId(),__ATOMIC_RELEASE);}
    else __atomic_store_n(&command_publication_probe_thread,0,__ATOMIC_RELEASE);
    SetLastError(error);return calls;
}
static u32 publication_trace_worker,publication_trace_count,publication_trace_copy,publication_trace_tracker;
static void command_publication_trace_for_test(u32 thread){
    u32 callback=__atomic_load_n(&command_publication_probe_thread,__ATOMIC_ACQUIRE);
    if(callback && callback!=thread){
        __atomic_store_n(&publication_trace_worker,thread,__ATOMIC_RELEASE);
        __atomic_add_fetch(&publication_trace_count,1,__ATOMIC_RELAXED);
        if(__atomic_load_n(&game_copy_owner,__ATOMIC_ACQUIRE)==thread)__atomic_add_fetch(&publication_trace_copy,1,__ATOMIC_RELAXED);
        if(__atomic_load_n(&game_locks_owner,__ATOMIC_ACQUIRE)==thread)__atomic_add_fetch(&publication_trace_tracker,1,__ATOMIC_RELAXED);
    }
}
__declspec(dllexport) u32 WIN RenderPublicationTraceForTest(u32* out){
    u32 error=GetLastError();out[0]=__atomic_load_n(&publication_trace_worker,__ATOMIC_ACQUIRE);
    out[1]=__atomic_load_n(&publication_trace_count,__ATOMIC_ACQUIRE);out[2]=__atomic_load_n(&publication_trace_copy,__ATOMIC_ACQUIRE);out[3]=__atomic_load_n(&publication_trace_tracker,__ATOMIC_ACQUIRE);
    out[4]=GetCurrentThreadId();SetLastError(error);return out[1]!=0;
}
/* Read-only fixture inspection of opaque tokens after a refused lifetime. */
__declspec(dllexport) u32 WIN RenderAliasSameForTest(void* first,void* second){
    u32 error=GetLastError();if(!game_tracker_acquire()){SetLastError(error);return 2;}
    game_alias_sync();u32 result=game_alias_same(first,second);game_tracker_release();SetLastError(error);return result;
}
/* Deterministically exercise contention without timing-dependent scheduling. */
__declspec(dllexport) void WIN RenderCaptureGuardForTest(u32 held){
    __atomic_store_n(&game_locks_owner,held?GetCurrentThreadId():0,__ATOMIC_RELEASE);
    __atomic_store_n(&game_locks_busy,held!=0,__ATOMIC_RELEASE);
}
__declspec(dllexport) u32 WIN RenderCaptureWaitsForTest(void){return __atomic_load_n(&game_tracker_wait_count,__ATOMIC_RELAXED);}
/* Selftest-only admission barriers and read-only epoch inspection. */
__declspec(dllexport) u32 WIN RenderDescriptionDomainForTest(u32 operation,u32* values){
    u32 error=GetLastError(),ready=0;
    if(!operation && values){
        u32 state[3]={__atomic_load_n(&game_lock_epoch,__ATOMIC_RELAXED),
            __atomic_load_n(&game_metadata_epoch,__ATOMIC_RELAXED),
            __atomic_load_n(&command_gate_collision,__ATOMIC_ACQUIRE)};
        copy(values,state,sizeof(state));ready=1;
    }else if(operation==1)ready=command_gate_close();
    else if(operation==2)ready=__sync_bool_compare_and_swap(&command_gate,COMMAND_GATE_EXCLUSIVE,0);
    SetLastError(error);return ready;
}
static u32 game_status_probe_phase,game_status_probe_ends;
static void WIN game_status_probe_defer(u32 begin){
    if(begin)return;
    if(__atomic_load_n(&game_copy_owner,__ATOMIC_ACQUIRE)==GetCurrentThreadId())ExitProcess(422);
    __atomic_add_fetch(&game_status_probe_ends,1,__ATOMIC_RELAXED);
    if(__sync_bool_compare_and_swap(&game_status_probe_phase,0,1)){Sleep(125);__atomic_store_n(&game_status_probe_phase,2,__ATOMIC_RELEASE);}
}
__declspec(dllexport) u32 WIN RenderNativeStatusProbeForTest(u32 operation){
    u32 error=GetLastError(),result=0;
    if(operation==1){game_status_probe_phase=game_status_probe_ends=0;game_copy_native_defer=game_status_probe_defer;}
    else if(operation==2)result=__atomic_load_n(&game_status_probe_phase,__ATOMIC_ACQUIRE);
    else{game_copy_native_defer=0;result=__atomic_load_n(&game_status_probe_ends,__ATOMIC_RELAXED);}
    SetLastError(error);return result;
}
__declspec(dllexport) i32 WIN RenderCreateForTest(CreateDraw original,void* guid,void** result,void* outer){
    original_create=original;return create_draw(guid,result,outer);
}
#endif
#ifndef MNM_RENDER_SELFTEST
#define PACER_PRECISE_CLOCK() lock_diagnostic("native_precise_clock",0,1,0x5c5164,0,0,0,0)
#define PACER_FIRST_YIELD(caller) lock_diagnostic("native_pacer_yield",0,1,caller,0,0,0,0)
#include "pacer_yield.h"
#endif
int WIN DllMain(void* instance,u32 reason,void* reserved){
    (void)instance;(void)reserved;
#ifndef MNM_RENDER_SELFTEST
    if(reason==0)pacer_deadline_close();
#endif
    if(reason==0){__atomic_store_n(&lock_diagnostic_stop,1,__ATOMIC_RELEASE);cpu_journal_detach();game_copy_routes_close();game_gpu_census_close();command_control_detach();command_scheduler_detach();return 1;}
    if(reason!=1)return 1;
    char path[512];u32 size=GetEnvironmentVariableA("MNM_RENDER_STREAM",path,sizeof(path));
    if(!size || size>=sizeof(path))return 1;
    HANDLE file=CreateFileA(path,0xc0000000,3,0,3,0x80,0);
    if(file==(HANDLE)-1)return 1;
    if(GetFileSize(file,0)!=STREAM_SIZE){CloseHandle(file);return 1;}
    HANDLE mapping=CreateFileMappingA(file,0,4,0,STREAM_SIZE,0);CloseHandle(file);
    if(!mapping)return 1;
    stream=MapViewOfFile(mapping,2,0,0,STREAM_SIZE);CloseHandle(mapping);
    if(!stream || !same(stream,MNM_FRAME_V1_MAGIC,MNM_FRAME_V1_MAGIC_SIZE) || stream[MNM_FRAME_V1_VERSION_OFFSET/4]!=MNM_FRAME_V1_VERSION || stream[MNM_FRAME_V1_DECLARED_SIZE_OFFSET/4]!=MNM_FRAME_V1_DECLARED_SIZE){stream=0;return 1;}
    /* Installed callbacks make dynamic unloading unsupported. Pin this module
     * before installing any callback or starting any worker. */
    typedef u32 (WIN *PinModule)(u32,const char*,void**);void* pinned=0;
    PinModule pin=(PinModule)GetProcAddress(GetModuleHandleA("kernel32.dll"),"GetModuleHandleExA");
    if(!pin || !pin(5,(const char*)&RenderAnchor,&pinned)){stream[MNM_FRAME_V1_STATUS_OFFSET/4]=MNM_FRAME_V1_STATUS_HOOK_FAILED;return 1;}
    void* native_draw=GetModuleHandleA("MnmDraw.dll");
    if(native_draw){
        game_native_cursor_stop=(u32(WIN*)(void))GetProcAddress(native_draw,"NativeDrawCursorStopV1");
        game_copy_native_begin=(u32 (WIN *)(void))GetProcAddress(native_draw,"NativeDrawGuardBeginV1");
        game_copy_native_end=(void (WIN *)(void))GetProcAddress(native_draw,"NativeDrawGuardEndV1");
        game_copy_native_backing_live=(i32 (WIN *)(void*))GetProcAddress(native_draw,"NativeDrawBackingLiveV1");
        game_native_retirements=(u32 (WIN *)(void**,u32))GetProcAddress(native_draw,"NativeDrawRetirementsV1");
        if(game_copy_native_begin && game_copy_native_end && game_copy_native_backing_live && game_native_retirements)game_copy_native_drain=game_native_lifetime_drain;
        else if(game_copy_native_begin || game_copy_native_end || game_copy_native_backing_live || game_native_retirements)ExitProcess(123);
        game_copy_native_stage=(u32 (WIN *)(void))GetProcAddress(native_draw,"NativeDrawStatusStage");
        game_copy_native_defer=(void (WIN *)(u32))GetProcAddress(native_draw,"NativeDrawStatusDeferV1");
        game_cpu_history=(i32 (WIN *)(const void*,u32,u32,u32,u32,u32))GetProcAddress(native_draw,"NativeDrawCpuHistoryV1");
        game_native_object_pixels=(i32 (WIN *)(const void*,u32*))GetProcAddress(native_draw,"NativeDrawObjectPixelsV1");
        game_native_gpu_plan=(i32 (WIN *)(void*,const i32*,void*,const i32*,u32,struct MnmGpuCopyPlan*,u32))GetProcAddress(native_draw,"NativeDrawGpuCopyPlanV1");
        game_native_gpu_copy=(i32 (WIN *)(void*,const i32*,void*,const i32*,u32,u16*,u32))GetProcAddress(native_draw,"NativeDrawGpuCopyV1");
        game_native_cpu_transfer=(i32 (WIN *)(void*,u32*,const u16*,u32))GetProcAddress(native_draw,"NativeDrawCpuTransferV1");
        game_native_cpu_plan=(i32 (WIN *)(void*,const i32*,void*,const i32*,u32,struct MnmGpuCopyPlan*,u32))GetProcAddress(native_draw,"NativeDrawCpuCopyPlanV1");
        game_native_cpu_snapshot=(i32 (WIN *)(void*,u32*,u8*,u32))GetProcAddress(native_draw,"NativeDrawCpuSnapshotV1");
        game_native_cpu_lease_snapshot=(i32 (WIN *)(void*,const u32*,u16*,u32))GetProcAddress(native_draw,"NativeDrawCpuLeaseSnapshotV1");
        game_native_cpu_lease_transfer=(i32 (WIN *)(void*,u32*,const u16*,u32))GetProcAddress(native_draw,"NativeDrawCpuLeaseTransferV1");
        game_native_cpu_lease_bitmap=(i32 (WIN *)(void*,const u32*,u8*,u32))GetProcAddress(native_draw,"NativeDrawCpuLeaseBitmapV1");
        game_native_cpu_lease_mask=(i32 (WIN *)(void*,const u32*,u8*,u32,u32))GetProcAddress(native_draw,"NativeDrawCpuLeaseMaskV1");
    }
    input_init();media_init();command_channel_init();
    char no_readback[8];readback_disabled=GetEnvironmentVariableA("MNM_RENDER_NO_READBACK",no_readback,sizeof(no_readback))!=0;
    init_lock_lifecycle();
    if(native_draw && game_resident_world){
        i32 (WIN *register_reader)(void*)=(i32 (WIN *)(void*))GetProcAddress(native_draw,"NativeDrawCpuReaderV1");
        if(!register_reader || register_reader((void*)&RenderRequireCpuHistoryV1))ExitProcess(124);
    }
    game_gpu_census_init();
    game_copy_routes_init();
    cpu_journal_init();
    if(game_resident_world && game_copy_order_enabled)game_copy_pressure_admit=&command_pressure_admit;
    if(lock_capture_path_length)readback_disabled=1;
    init_failure_diagnostics();init_draw_capture();command_control_init();
    if(command_control_invalid){command_channel_refused=1;command_channel_fail(MNM_RENDER_COMMANDS_V2_REASON_INVALID);}
    if(game_session_continuous && !command_queue){
        command_channel_refused=1;command_channel_fail(MNM_RENDER_COMMANDS_V2_REASON_INVALID);
    }
    if(command_auto_shutdown() && !command_exit_install(GetModuleHandleA(0))){
        command_channel_refused=1;command_channel_fail(MNM_RENDER_COMMANDS_V2_REASON_INVALID);
        lock_diagnostic("command_lifecycle_install_failed",0,0,0,0,0,0,0);
    }
    stream[MNM_FRAME_V1_STATUS_OFFSET/4]=MNM_FRAME_V1_STATUS_DLL_LOADED; /* loaded, waiting for presentation */
    u32 base=(u32)GetModuleHandleA(0),protection;
    /* Staging verifies full image SHA-256. Runtime also guards its import thunk. */
    static const u8 thunk[6]={0xff,0x25,0x14,0x50,0x5c,0};
    if(base!=0x400000 || !readable((void*)(base+0x19755a),6) || !same((void*)(base+0x19755a),thunk,6)){stream[MNM_FRAME_V1_STATUS_OFFSET/4]=MNM_FRAME_V1_STATUS_HOOK_FAILED;return 1;}
    static const u8 enum_thunk[6]={0xff,0x25,0x10,0x50,0x5c,0};
    if(!readable((void*)(base+0x197560),6) || !same((void*)(base+0x197560),enum_thunk,6)){stream[MNM_FRAME_V1_STATUS_OFFSET/4]=MNM_FRAME_V1_STATUS_HOOK_FAILED;return 1;}
    void** iat=(void**)(base+0x1c5010);
    if(!readable(iat,0xc8) || !VirtualProtect(iat,0xc8,4,&protection)){stream[MNM_FRAME_V1_STATUS_OFFSET/4]=MNM_FRAME_V1_STATUS_HOOK_FAILED;return 1;}
    original_enumerate=(EnumerateDraw)iat[0];original_create=(CreateDraw)iat[1];
    original_proc_address=(ProcAddress)iat[0x31];
    iat[0]=(void*)&enumerate_draw;iat[1]=(void*)&create_draw;iat[0x31]=(void*)&proc_address;
    u32 ignored;VirtualProtect(iat,0xc8,protection,&ignored);
#ifndef MNM_RENDER_SELFTEST
    input_install(base);media_install(base);
    if(!pacer_install(base)){stream[MNM_FRAME_V1_STATUS_OFFSET/4]=MNM_FRAME_V1_STATUS_HOOK_FAILED;return 1;}
#endif
    __atomic_store_n(stream+MNM_FRAME_V1_STATUS_OFFSET/4,MNM_FRAME_V1_STATUS_HOOK_ARMED,__ATOMIC_RELEASE);return 1;
}
