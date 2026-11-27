/* Existing menu observer; optional decision tracing owns two separately guarded CALL sites. */
static int combat_route_open(void);
static void combat_route_close(void);
static int combat_search_open(void);
static void combat_search_close(unsigned);
static void combat_search_end(unsigned);
static int combat_decisions_open(void);
static void combat_decisions_close(unsigned);
static void combat_decisions_end(unsigned);
#include "capture.h"
#include "geometry.h"
static int combat_trace_read(void*,u32,void*,u32);
static HANDLE combat_geometry_file;
static u8* combat_geometry_buffer;
static u32 combat_geometry_records,combat_geometry_attempts,combat_geometry_rejected,combat_geometry_bytes,combat_geometry_budget;
static int combat_discovery_write(HANDLE*,const u32*,u32);
static void combat_geometry_close(u32 reason){
    u32 end[16]={3,combat_geometry_records,combat_geometry_attempts,reason,combat_geometry_rejected,combat_geometry_budget,0,0,0,0,0,0,0,0,0,0};
    combat_discovery_write(&combat_geometry_file,end,16);
    if(combat_geometry_file){CloseHandle(combat_geometry_file);combat_geometry_file=0;}
}
static void combat_geometry_sample(const u32* frame){
    if(!combat_geometry_file||!mnm_geometry_due(frame[1]))return;
    ++combat_geometry_attempts;
    unsigned bytes=mnm_geometry_capture(combat_trace_read,0,frame,combat_geometry_buffer,MNM_GEOMETRY_PACKET_LIMIT);
    if(!bytes){++combat_geometry_rejected;return;}
    if(bytes>MNM_GEOMETRY_FILE_LIMIT-128-combat_geometry_bytes){++combat_geometry_budget;return;}
    if(!combat_discovery_write(&combat_geometry_file,(const u32*)combat_geometry_buffer,bytes/4)){combat_geometry_close(3);return;}
    combat_geometry_bytes+=bytes;++combat_geometry_records;
}
static MnmCombatCapture combat_capture_state;
static HANDLE combat_trace_file;
static u32 combat_trace_thread,combat_trace_failed;
static MnmCombatCapture combat_discovery_state;
static HANDLE combat_discovery_file,combat_context_file;
static u32 combat_discovery_next;
static void combat_discovery_close(u32 reason);
static int combat_live_open(void);
static void combat_live_close(unsigned reason);
static void combat_live_sample(unsigned main_sequence);
static void move_shadow_boundary(void);
static int move_search_open(void);
static void move_search_close(unsigned reason);
static void move_search_end(void);
static int ordinary_route_open(void);
static void ordinary_route_close(void);
static void ordinary_route_trace_end(unsigned reason);
static void ordinary_route_sample(void);
static int combat_trace_read(void* unused,u32 address,void* output,u32 bytes) {
    (void)unused;
    if(!address||address+bytes<address||!readable((void*)address,bytes))return 0;
    u8* out=output;const u8* source=(void*)address;
    for(u32 i=0;i<bytes;++i)out[i]=source[i];return 1;
}
static int combat_trace_write(const u32* words,u32 count) {
    u32 wrote;
    if(!combat_trace_file)return 0;
    if(!WriteFile(combat_trace_file,words,count*4,&wrote,0)||wrote!=count*4){
        combat_trace_failed=1;CloseHandle(combat_trace_file);combat_trace_file=0;return 0;
    }return 1;
}
static void combat_trace_close(u32 reason) {
    if(reason==2)combat_route_close();
    ordinary_route_trace_end(reason);
    move_search_close(reason);
    combat_live_close(reason);
    combat_search_close(reason);
    combat_decisions_close(reason);
    combat_geometry_close(reason);
    combat_discovery_close(reason==3?3:2);
    if(!combat_trace_file)return;
    u32 footer[16]={3,combat_capture_state.frames,combat_capture_state.epoch,reason,
        combat_capture_state.rejected,combat_capture_state.duplicates,combat_capture_state.untriggered,
        combat_trace_failed,0,0,0,0,0,0,0,0};
    combat_trace_write(footer,16);
    if(combat_trace_file){CloseHandle(combat_trace_file);combat_trace_file=0;}
}
static int combat_trace_open(void) {
    char path[2048];u32 n=GetEnvironmentVariableA("MNM_COMBAT_TRACE",path,sizeof(path));
    const int route=combat_route_open();
    if(!n){
        if(route&&!combat_decisions_open())combat_route_close();
        ordinary_route_open();
        return 1;
    }
    if(n>=sizeof(path))return 0;
    combat_trace_file=CreateFileA(path,0x40000000,1,0,1,0x80,0);
    if(combat_trace_file==(HANDLE)-1){combat_trace_file=0;return 0;}
    /* Full executable SHA-256 is bound by the staged manifest, not this tag. */
    u32 header[16]={0x434d4e4d,0x31305442,1,16,64,512,0x40209ca7,0xe4b,256,0,0,0,0,0,0,0};
    if(!combat_trace_write(header,16))return 0;
    n=GetEnvironmentVariableA("MNM_COMBAT_DISCOVERY",path,sizeof(path));
    if(!n||n>=sizeof(path))return 0;
    combat_discovery_file=CreateFileA(path,0x40000000,1,0,1,0x80,0);
    if(combat_discovery_file==(HANDLE)-1){combat_discovery_file=0;return 0;}
    u32 wrote=0;
    if(!WriteFile(combat_discovery_file,header,64,&wrote,0)||wrote!=64)return 0;
    n=GetEnvironmentVariableA("MNM_COMBAT_CONTEXT",path,sizeof(path));
    if(!n||n>=sizeof(path))return 0;
    combat_context_file=CreateFileA(path,0x40000000,1,0,1,0x80,0);
    if(combat_context_file==(HANDLE)-1){combat_context_file=0;return 0;}
    u32 context_header[16]={0x434d4e4d,0x31305843,1,128,0x40209ca7,512,0,0,0,0,0,0,0,0,0,0};
    if(!WriteFile(combat_context_file,context_header,64,&wrote,0)||wrote!=64)return 0;
    n=GetEnvironmentVariableA("MNM_COMBAT_GEOMETRY",path,sizeof(path));
    if(n){
        if(n>=sizeof(path))return 0;
        combat_geometry_buffer=VirtualAlloc(0,MNM_GEOMETRY_PACKET_LIMIT,0x3000,4);
        if(!combat_geometry_buffer)return 0;
        combat_geometry_file=CreateFileA(path,0x40000000,1,0,1,0x80,0);
        if(combat_geometry_file==(HANDLE)-1){combat_geometry_file=0;return 0;}
        u32 geometry_header[16]={0x434d4e4d,0x31304d47,1,16,8,12,0x164,0x40209ca7,64,32,0,0,0,0,0,0};
        if(!combat_discovery_write(&combat_geometry_file,geometry_header,16))return 0;
    }
    if(!combat_decisions_open()){combat_route_close();return 0;}
    if(!combat_search_open()||!combat_live_open()||!move_search_open()||!ordinary_route_open())return 0;
    combat_discovery_state.started=1;return 1;
}
static int combat_discovery_write(HANDLE* file,const u32* words,u32 count) {
    u32 wrote=0;
    if(!*file)return 0;
    if(!WriteFile(*file,words,count*4,&wrote,0)||wrote!=count*4){CloseHandle(*file);*file=0;return 0;}
    return 1;
}
static void combat_discovery_close(u32 reason) {
    u32 end[32]={3,combat_discovery_state.frames,combat_discovery_state.epoch,reason,
        combat_discovery_state.rejected,combat_discovery_state.duplicates,0,0,0,0,0,0,0,0,0,0};
    combat_discovery_write(&combat_discovery_file,end,16);
    if(combat_discovery_file){CloseHandle(combat_discovery_file);combat_discovery_file=0;}
    end[0]=0xffffffff;for(u32 i=4;i<32;++i)end[i]=0;
    combat_discovery_write(&combat_context_file,end,32);
    if(combat_context_file){CloseHandle(combat_context_file);combat_context_file=0;}
}
static void combat_discovery_sample(u32 thread) {
    u32 now=GetTickCount();
    if(!combat_discovery_file||!combat_context_file||(int)(now-combat_discovery_next)<0)return;
    combat_discovery_next=now+500;
    u32 owner=0;
    if(!mnm_combat_word(combat_trace_read,0,0x644520,&owner)||owner>=8){combat_discovery_close(3);return;}
    unsigned count=mnm_combat_capture(&combat_discovery_state,combat_trace_read,0,thread,now);
    if(!count)return;
    u32* frame=combat_discovery_state.words;
    u32 context[32]={frame[1],frame[2],frame[3],owner,0,0,0,0,0,0,0,0,thread,frame[9],0,1};
    for(u32 i=0;i<frame[9];++i){
        u32 slot=frame[16+i*64],selected=0;
        if(!mnm_combat_word(combat_trace_read,0,combat_discovery_state.pool+slot*0xe4b+0x68,&selected)){combat_discovery_close(3);return;}
        if(selected)context[4+slot/32]|=1u<<(slot%32);
    }
    for(u32 i=0;i<8;++i){
        u8 relation=0;
        if(!combat_trace_read(0,0x643a80+owner*340+0x18+i,&relation,1)){combat_discovery_close(3);return;}
        if(!relation)context[14]|=1u<<i;
    }
    const u32 locations[]={0x6899c1,0x6899c5,0x6c5488,0x6c5484,0x6cbb64,
        0x689941,0x689945,0x689949,0x68994d,0x689961,0x689969,0x68996d,0x689971,0x6a5134};
    for(u32 i=0;i<sizeof(locations)/sizeof(*locations);++i)
        if(!mnm_combat_word(combat_trace_read,0,locations[i],context+16+i)){combat_discovery_close(3);return;}
    u32 globals[8],after_owner=0;
    if(!mnm_combat_globals(combat_trace_read,0,globals)||globals[0]!=combat_discovery_state.pool||
       globals[1]!=combat_discovery_state.capacity||globals[2]!=combat_discovery_state.cells||globals[3]!=frame[3]||
       !mnm_combat_word(combat_trace_read,0,0x644520,&after_owner)||after_owner!=owner){combat_discovery_close(3);return;}
    u32 hash=2166136261u;
    for(u32 i=0;i<31;++i)for(u32 j=0;j<4;++j)hash=(hash^((context[i]>>(j*8))&255))*16777619u;
    context[31]=hash;
    if(!combat_discovery_write(&combat_discovery_file,frame,count)||!combat_discovery_write(&combat_context_file,context,32)){
        combat_discovery_close(3);return;
    }
    if(combat_discovery_state.frames==512)combat_discovery_close(1);
}
static void combat_trace_sample(void* object) {
    move_search_end();
    ordinary_route_sample();
    if(!combat_trace_file)return;
    u32 thread=GetCurrentThreadId();
    if(combat_trace_thread&&thread!=combat_trace_thread){combat_trace_failed=1;combat_trace_close(3);return;}
    combat_trace_thread=thread;
    if(object!=(void*)0x6cbb78||!readable(object,8)||get(object)!=0x5c5dd8||get((u8*)object+4)!=2||
       get((void*)0x6f34e0)!=(u32)object||get((void*)0x68991c)||get((void*)0x6c4634)||*(u8*)0x6c4859){
        move_shadow_boundary();
        combat_capture_state.discontinuous=1;combat_discovery_state.discontinuous=1;return;
    }
    unsigned count=mnm_combat_capture(&combat_capture_state,combat_trace_read,0,thread,GetTickCount());
    if(count){combat_trace_write(combat_capture_state.words,count);combat_geometry_sample(combat_capture_state.words);}
    combat_live_sample(count?combat_capture_state.frames:0);
    combat_decisions_end(count?combat_capture_state.frames:0);
    combat_search_end(count?combat_capture_state.frames:0);
    combat_discovery_sample(thread);
    if(combat_capture_state.frames==MNM_COMBAT_FRAMES)combat_trace_close(1);
}

#include "decisions_adapter.h"
#include "search_adapter.h"
#include "live_adapter.h"
#include "move_search.h"
#include "route_adapter.h"
#include "ordinary_route.h"
