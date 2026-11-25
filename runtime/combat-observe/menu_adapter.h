/* Included only by the existing menu observer. No additional hook sites. */
#include "capture.h"
static MnmCombatCapture combat_capture_state;
static HANDLE combat_trace_file;
static u32 combat_trace_thread,combat_trace_failed;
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
    if(!combat_trace_file)return;
    u32 footer[16]={3,combat_capture_state.frames,combat_capture_state.epoch,reason,
        combat_capture_state.rejected,combat_capture_state.duplicates,combat_capture_state.untriggered,
        combat_trace_failed,0,0,0,0,0,0,0,0};
    combat_trace_write(footer,16);
    if(combat_trace_file){CloseHandle(combat_trace_file);combat_trace_file=0;}
}
static int combat_trace_open(void) {
    char path[2048];u32 n=GetEnvironmentVariableA("MNM_COMBAT_TRACE",path,sizeof(path));
    if(!n)return 1;
    if(n>=sizeof(path))return 0;
    combat_trace_file=CreateFileA(path,0x40000000,1,0,1,0x80,0);
    if(combat_trace_file==(HANDLE)-1){combat_trace_file=0;return 0;}
    /* Full executable SHA-256 is bound by the staged manifest, not this tag. */
    u32 header[16]={0x434d4e4d,0x31305442,1,16,64,512,0x40209ca7,0xe4b,256,0,0,0,0,0,0,0};
    return combat_trace_write(header,16);
}
static void combat_trace_sample(void* object) {
    if(!combat_trace_file)return;
    u32 thread=GetCurrentThreadId();
    if(combat_trace_thread&&thread!=combat_trace_thread){combat_trace_failed=1;combat_trace_close(3);return;}
    combat_trace_thread=thread;
    if(object!=(void*)0x6cbb78||!readable(object,8)||get(object)!=0x5c5dd8||get((u8*)object+4)!=2||
       get((void*)0x6f34e0)!=(u32)object||get((void*)0x68991c)||get((void*)0x6c4634)||*(u8*)0x6c4859){
        combat_capture_state.discontinuous=1;return;
    }
    unsigned count=mnm_combat_capture(&combat_capture_state,combat_trace_read,0,thread,GetTickCount());
    if(count)combat_trace_write(combat_capture_state.words,count);
    if(combat_capture_state.frames==MNM_COMBAT_FRAMES)combat_trace_close(1);
}
