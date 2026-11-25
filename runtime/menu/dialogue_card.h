/* Read-only speech geometry for the first two ready cards. No game writes. */
#include "../../protocols/include/mnm/dialogue_card_v1.h"
static u32* dialogue_card_words;
static int dialogue_card_opened;
static u32 dialogue_card_epoch,dialogue_card_page,dialogue_card_event;
static int dialogue_card_active,dialogue_card_have_event;
/* Explicit bounded diagnostics for the live dialogue test, never game writes. */
static HANDLE dialogue_card_trace;
static u32 dialogue_card_trace_count,dialogue_card_trace_previous[15];
static void dialogue_card_open(void){
    if(dialogue_card_opened)return;
    dialogue_card_opened=1;
    char path[1040];u32 n=GetEnvironmentVariableA("MNM_MENU_CHANNEL",path,1024);
    if(!n||n>=1024)return;
    char trace[4];
    if(GetEnvironmentVariableA("MNM_DIALOGUE_CARD_TRACE",trace,sizeof(trace))==1&&trace[0]=='1'){
        copy(path+n,".dialogue-trace",sizeof(".dialogue-trace"));
        dialogue_card_trace=CreateFileA(path,0x40000000,3,0,2,0x80,0);
        if(dialogue_card_trace==(HANDLE)-1)dialogue_card_trace=0;
    }
    copy(path+n,".dialogue",sizeof(".dialogue"));
    HANDLE file=CreateFileA(path,0xc0000000,3,0,3,0x80,0);
    if(file==(HANDLE)-1)return;
    u32 high=0,size=GetFileSize(file,&high);
    HANDLE mapping=size==MNM_DIALOGUE_CARD_BYTES&&!high?CreateFileMappingA(file,0,4,0,0,0):0;
    CloseHandle(file);if(!mapping)return;
    u32* p=MapViewOfFile(mapping,2|4,0,0,MNM_DIALOGUE_CARD_BYTES);CloseHandle(mapping);
    if(!p)return;
    int valid=mnm_dialogue_card_header(p);
    for(u32 i=4;i<16;++i)if(p[i])valid=0;
    if(!valid){UnmapViewOfFile(p);return;}
    dialogue_card_words=p;
}
static void dialogue_card_sample(void* object){
    if(!dialogue_card_words)return;
    u32 row[11]={0};u8* speech=(void*)0x6c4838;
    if(dialogue_card_trace&&dialogue_card_trace_count<128){
        u8* widget=(void*)get(speech+0x6d);
        u32 trace[15]={dialogue_skip_owner(object),speech[0x21],speech[0x22],speech[0x23],
            get(speech+0x40),dialogue_card_epoch,dialogue_card_page,(u32)widget,
            0,0,0,0,*(u8*)0x6de6d5,dialogue_skip.active,0};
        if(widget&&readable(widget,0x34)){
            trace[8]=get(widget+0x2c);trace[9]=get(widget+0x30);
            trace[10]=get(widget+0x1c);trace[11]=get(widget+0x20);trace[14]=get(widget+8);
        }
        if(!dialogue_card_trace_count||!equal(trace,dialogue_card_trace_previous,sizeof(trace))){
            u32 written;WriteFile(dialogue_card_trace,trace,sizeof(trace),&written,0);
            copy(dialogue_card_trace_previous,trace,sizeof(trace));++dialogue_card_trace_count;
        }
    }
    if(!dialogue_skip_owner(object)||!speech[0x21]||speech[0x22]){
        dialogue_card_active=0;dialogue_card_page=0;dialogue_card_have_event=0;
    }else{
        if(!dialogue_card_active){
            dialogue_card_active=1;if(!++dialogue_card_epoch)++dialogue_card_epoch;
        }
        if(speech[0x23]){
            u32 event=get(speech+0x40);
            if(!dialogue_card_have_event||event!=dialogue_card_event){
                dialogue_card_have_event=1;dialogue_card_event=event;
                if(dialogue_card_page<3)++dialogue_card_page;
            }
            u8* widget=(void*)get(speech+0x6d);
            /* Original 0x5746b0 draws inline Surface(+0xc) at +0x2c/+0x30;
             * Surface dimensions +0x10/+0x14. Bounds refuse partial cards. */
            if(dialogue_card_page<=2&&!dialogue_skip.active&&widget&&readable(widget,0x34)&&get(widget+8)){
                u32 x=get(widget+0x2c),y=get(widget+0x30),w=get(widget+0x1c),h=get(widget+0x20);
                u32 mode=*(u8*)0x6de6d5,cw=mode?800:640,ch=mode?600:480;
                if(mode<=1&&w&&h&&w<=cw&&h<=ch&&x<=cw-w&&y<=ch-h){
                    row[0]=1;row[1]=dialogue_card_epoch;row[2]=dialogue_card_page;
                    row[3]=x;row[4]=y;row[5]=w;row[6]=h;row[7]=cw;row[8]=ch;
                }
            }
        }
    }
    u32* p=dialogue_card_words;u32 sequence=__atomic_load_n(p+4,__ATOMIC_RELAXED);
    __atomic_store_n(p+4,sequence+1,__ATOMIC_SEQ_CST);
    for(u32 i=0;i<11;++i)__atomic_store_n(p+5+i,row[i],__ATOMIC_RELAXED);
    __atomic_store_n(p+4,sequence+2,__ATOMIC_RELEASE);
}
