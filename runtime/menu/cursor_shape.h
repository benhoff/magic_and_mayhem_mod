/* Read-only NoCD cursor shape observation. No game writes or host pointers. */
#include "../../protocols/include/mnm/cursor_shape_v1.h"
static u32* cursor_shape_words;
static int cursor_shape_opened;
static void cursor_shape_open(void){
    if(cursor_shape_opened)return;
    cursor_shape_opened=1;
    char path[1040];u32 n=GetEnvironmentVariableA("MNM_MENU_CHANNEL",path,1024);
    if(!n||n>=1024)return;
    copy(path+n,".cursor",8);
    HANDLE file=CreateFileA(path,0xc0000000,3,0,3,0x80,0);
    if(file==(HANDLE)-1)return;
    u32 high=0,size=GetFileSize(file,&high);
    HANDLE mapping=size==MNM_CURSOR_SHAPE_BYTES&&!high?CreateFileMappingA(file,0,4,0,0,0):0;
    CloseHandle(file);if(!mapping)return;
    u32* p=MapViewOfFile(mapping,2|4,0,0,MNM_CURSOR_SHAPE_BYTES);CloseHandle(mapping);
    if(!p)return;
    int valid=mnm_cursor_shape_header(p);
    for(u32 i=4;i<16;++i)if(p[i])valid=0;
    if(!valid){UnmapViewOfFile(p);return;}
    cursor_shape_words=p;
}
static void cursor_shape_sample(void){
    if(!cursor_shape_words)return;
    u32 row[11]={0};
    if(readable((void*)0x5e04c8,4)&&readable((void*)0x642c64,4)){
        const u32 cursor_id=get((void*)0x5e04c8);
        if(cursor_id<=MNM_CURSOR_ID_MAX){
            row[0]=1u;
            row[1]=cursor_id;
            row[2]=get((void*)0x642c64)!=0u?1u:0u;
            row[3]=cursor_id==MNM_CURSOR_ID_HIDDEN?1u:0u;
            row[4]=readable((void*)0x6c4830,4)?get((void*)0x6c4830):0u;
        }
    }
    u32* p=cursor_shape_words;u32 sequence=__atomic_load_n(p+4,__ATOMIC_RELAXED);
    __atomic_store_n(p+4,sequence+1u,__ATOMIC_SEQ_CST);
    for(u32 i=0;i<11;++i)__atomic_store_n(p+5+i,row[i],__ATOMIC_RELAXED);
    __atomic_store_n(p+4,sequence+2u,__ATOMIC_RELEASE);
}
