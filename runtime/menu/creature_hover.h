/* Read-only NoCD hit observation. No actor pointer leaves the owner thread. */
#include "../../protocols/include/mnm/creature_hover_v1.h"
static u32* creature_hover_words;
static u32 creature_hover_pool,creature_hover_epoch;
static int creature_hover_opened;
static void creature_hover_open(void){
    if(creature_hover_opened)return;
    creature_hover_opened=1;
    char path[1040];u32 n=GetEnvironmentVariableA("MNM_MENU_CHANNEL",path,1024);
    if(!n||n>=1024)return;
    copy(path+n,".hover",7);
    HANDLE file=CreateFileA(path,0xc0000000,3,0,3,0x80,0);
    if(file==(HANDLE)-1)return;
    u32 high=0,size=GetFileSize(file,&high);
    HANDLE mapping=size==MNM_CREATURE_HOVER_BYTES&&!high?CreateFileMappingA(file,0,4,0,0,0):0;
    CloseHandle(file);if(!mapping)return;
    u32* p=MapViewOfFile(mapping,2|4,0,0,MNM_CREATURE_HOVER_BYTES);CloseHandle(mapping);
    if(!p)return;
    int valid=mnm_creature_hover_header(p);
    for(u32 i=4;i<16;++i)if(p[i])valid=0;
    if(!valid){UnmapViewOfFile(p);return;}
    creature_hover_words=p;
}
static void creature_hover_sample(void* object){
    if(!creature_hover_words)return;
    u32 row[11]={0};u8* camera=(void*)0x689930;
    if(object==(void*)0x6cbb78&&get(object)==0x5c5dd8&&get((u8*)object+4)==2&&
       get((void*)0x6f34e0)==(u32)object&&!get((void*)0x68991c)&&
       !get((void*)0x6c4634)&&!*(u8*)0x6c4859&&get((void*)0x6903e8)<=1&&
       get((void*)0x6a5134)==2){
        u32 pool=get((void*)0x6def58),capacity=get((void*)0x6def5c),hit=get((void*)0x656600);
        u32 x=get(camera+0x91),y=get(camera+0x95),owner=get((void*)0x644520);
        if(pool&&capacity&&capacity<=256&&hit>=pool&&(hit-pool)%0xe4b==0&&
           (hit-pool)/0xe4b<capacity&&readable((void*)hit,0x178)&&
           get((void*)hit)==(hit-pool)/0xe4b&&get((void*)(hit+4))&&
           (int)get((void*)(hit+0xe4))>0&&get((void*)(hit+0xa8))<27&&
           owner<80&&get((void*)(hit+0x174))!=owner&&
           (int)x>=(int)get(camera+0x11)&&(int)x<(int)get(camera+0x19)&&
           (int)y>=(int)get(camera+0x15)&&(int)y<(int)get(camera+0x1d)){
            if(pool!=creature_hover_pool){creature_hover_pool=pool;++creature_hover_epoch;}
            row[0]=1;row[1]=creature_hover_epoch;row[2]=(hit-pool)/0xe4b+1;
            row[3]=get((void*)(hit+0xa8));row[4]=get((void*)(hit+0x174));row[5]=x;row[6]=y;
            row[7]=get(camera+0x31);row[8]=get(camera+0x39);row[9]=get(camera+0x3d);row[10]=get(camera+0x41);
        }
    }
    u32* p=creature_hover_words;u32 sequence=__atomic_load_n(p+4,__ATOMIC_RELAXED);
    __atomic_store_n(p+4,sequence+1,__ATOMIC_SEQ_CST);
    for(u32 i=0;i<11;++i)__atomic_store_n(p+5+i,row[i],__ATOMIC_RELAXED);
    __atomic_store_n(p+4,sequence+2,__ATOMIC_RELEASE);
}
