/* Optional process-local controls peer; the shared wire contains only values. */
#include "../../protocols/include/mnm/idle_creatures_v1.h"
static u32* idle_creatures_words;
static int idle_creatures_opened;
typedef void (WIN *IdleFeedbackFn)(u32*,u32);
static IdleFeedbackFn idle_creatures_peer;
static void idle_creatures_sample(void){
    if(!idle_creatures_opened){
        idle_creatures_opened=1;
        char path[1040];u32 n=GetEnvironmentVariableA("MNM_MENU_CHANNEL",path,1024);
        if(!n||n>=1024)return;
        copy(path+n,".idle",6);
        HANDLE file=CreateFileA(path,0xc0000000,3,0,3,0x80,0);
        if(file==(HANDLE)-1)return;
        u32 high=0,size=GetFileSize(file,&high);
        HANDLE mapping=size==MNM_IDLE_CREATURES_BYTES&&!high?CreateFileMappingA(file,0,4,0,0,0):0;
        CloseHandle(file);if(!mapping)return;
        u32* p=MapViewOfFile(mapping,2|4,0,0,MNM_IDLE_CREATURES_BYTES);CloseHandle(mapping);
        if(!p)return;
        int valid=mnm_idle_creatures_header(p);
        for(u32 i=12;i<32;++i)if(p[i])valid=0;
        if(!valid){UnmapViewOfFile(p);return;}
        idle_creatures_words=p;
    }
    if(!idle_creatures_words)return;
    if(!idle_creatures_peer){
        void* module=GetModuleHandleA("MnmRtsControls.dll");
        if(module)idle_creatures_peer=(IdleFeedbackFn)GetProcAddress(module,"RtsIdleFeedbackV1");
    }
    if(idle_creatures_peer)idle_creatures_peer(idle_creatures_words,MNM_IDLE_CREATURES_BYTES);
}
