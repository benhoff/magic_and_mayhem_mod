/* Actual original speech dismissal/close bodies, with allocation and script
 * dependencies supplied in this private PE32 image. No game file is patched. */
#ifdef MNM_LINUX_REFERENCE
#include "dialogue-skip-linux-os.h"
#else
#include "../runtime/shadow/win32_min.h"
#endif
#include "dialogue-original.h"
API u32 WIN GetTickCount(void);
#define THIS __attribute__((thiscall))
typedef u32 (THIS *TickFn)(void*);
static int menu_retired;
static void* peer_key;
static void* WIN fixture_module(const char* name){(void)name;return peer_key?(void*)1:0;}
static void* WIN fixture_export(void* module,const char* name){(void)module;(void)name;return peer_key;}
#define GetModuleHandleA fixture_module
#define GetProcAddress fixture_export
#ifndef MNM_LINUX_REFERENCE
#pragma section(".fixture", read, write, execute)
__declspec(allocate(".fixture")) volatile u8 fixture_space[0x310000];
#endif
static u32 get(const void* p){const u8* b=p;return b[0]|((u32)b[1]<<8)|((u32)b[2]<<16)|((u32)b[3]<<24);}
static void put(void* p,u32 v){u8* b=p;for(u32 i=0;i<4;++i)b[i]=v>>(i*8);}
static void copy(void* out,const void* in,u32 n){u8* d=out;const u8* s=in;while(n--)*d++=*s++;}
static int equal(const void* a,const void* b,u32 n){const u8* x=a;const u8* y=b;while(n--)if(*x++!=*y++)return 0;return 1;}
static int readable(const void* p,u32 n){u32 v=(u32)p;return v>=0x400000&&v+n>=v&&v+n<=0x710000;}
#include "../runtime/menu/dialogue_skip.h"
static void require(int ok,u32 code){if(!ok)ExitProcess(code);}
static void jump(u32 at,void* target){*(u8*)at=0xe9;put((void*)(at+1),(u32)target-at-5);}
static u32 completions,freed,destroyed,forwarded,peer_forwarded;
static void THIS destroy(void* object){require(object==(void*)0x6f0000,71);++destroyed;}
static void free_object(void* object){require(object==(void*)0x6f0000,72);++freed;}
static void THIS complete(void* object,u32 event){
    require(object==(void*)0x6ef000&&event==completions+1,73);++completions;
    if(completions==3)((TickFn)0x574390)((void*)0x6c4838);
    SetLastError(0xbeef);
}
static u32 THIS original_key(void* object,u32 window,u32 message,u32 key,u32 flags){
    require(object==(void*)0x6cbb78&&window==42&&message==0x100&&key==65&&flags==9,74);
    ++forwarded;SetLastError(0x1234);return 0x5678;
}
static u32 THIS peer_callback(void* object,u32 window,u32 message,u32 key,u32 flags){
    ++peer_forwarded;return ((DialogueKeyFn)0x46c070)(object,window,message,key,flags);
}
void start(void){
    u32 old;
#ifndef MNM_LINUX_REFERENCE
    fixture_space[0]=1;
#endif
    require(VirtualProtect((void*)0x460000,0x2b0000,0x40,&old),1);
    copy((void*)0x46c070,key_original,sizeof(key_original));
    copy((void*)0x574980,advance_original,sizeof(advance_original));
    copy((void*)0x574390,close_original,sizeof(close_original));
    put((void*)0x5c5dec,0x46c070);
    *(u8*)0x574980=0x90;require(!install_dialogue_skip()&&get((void*)0x5c5dec)==0x46c070,2);
    *(u8*)0x574980=advance_original[0];require(install_dialogue_skip(),3);
    require(!install_dialogue_skip(),4);
    jump(0x572400,&destroy);jump(0x597870,&free_object);jump(0x46c070,&original_key);
    u8* speech=(void*)0x6c4838;
    put((void*)0x6cbb78,0x5c5dd8);put((void*)0x689920,5);put((void*)0x6f34e0,0x6cbb78);
    put((void*)0x6c4634,0);put((void*)0x6ef000,0x6ef100);put((void*)0x6ef100,(u32)&complete);
    put(speech+0x50,0x6ef000);
    put(speech+0x24,~0u);put(speech+0x28,~0u);put(speech+0x2c,~0u);
    DialogueKeyFn key=(void*)get((void*)0x5c5dec);
    SetLastError(0x7777);
    require(key((void*)0x6cbb78,42,0x100,0x7b,0)==0&&!dialogue_skip.active&&GetLastError()==0x7777,5);
    speech[0x21]=1;speech[0x22]=0;speech[0x23]=0;
    key((void*)0x6cbb78,42,0x100,0x7b,0);
    require(dialogue_skip.active,6);
    key((void*)0x6cbb78,42,0x100,0x7b,0x40000000);
    key((void*)0x6cbb78,42,0x101,0x7b,0);
    dialogue_skip_tick((void*)0x6cbb78);require(completions==0,7);
    for(u32 i=1;i<=3;++i){
        put(speech+0x40,i);put(speech+0x6d,0x6f0000);speech[0x23]=1;
        SetLastError(0x7777);dialogue_skip_before_tick((void*)0x6cbb78);dialogue_skip_tick((void*)0x6cbb78);
        require(completions==i&&freed==i&&destroyed==i&&!get(speech+0x6d)&&!speech[0x23]&&GetLastError()==0x7777,10+i);
        dialogue_skip_tick((void*)0x6cbb78);require(completions==i,20+i);
    }
    require(speech[0x22]&&!dialogue_skip.active,30);
    speech[0x22]=0;speech[0x23]=1;put(speech+0x40,4);
    dialogue_skip_tick((void*)0x6cbb78);require(completions==3,31);
    key((void*)0x6cbb78,42,0x100,0x7b,0);put((void*)0x6f34e0,0);
    dialogue_skip_tick((void*)0x6cbb78);require(!dialogue_skip.active&&completions==3,32);
    put((void*)0x6f34e0,0x6cbb78);
    require(key((void*)0x6cbb78,42,0x100,65,9)==0x5678&&forwarded==1&&GetLastError()==0x1234,33);
    /* Reinitialize the synthetic image with a named RTS peer already installed. */
    dialogue_key_installed=0;put((void*)0x5c5dec,(u32)&peer_callback);
    require(!install_dialogue_skip(),34); /* Unknown hooks cannot be chained. */
    copy((void*)0x46c070,key_original,sizeof(key_original));
    peer_key=(void*)&peer_callback;require(install_dialogue_skip(),35);
    jump(0x46c070,&original_key);
    key=(void*)get((void*)0x5c5dec);
    require(key((void*)0x6cbb78,42,0x100,65,9)==0x5678&&peer_forwarded==1&&forwarded==2,36);
    key((void*)0x6cbb78,42,0x100,0x7b,0);require(peer_forwarded==1&&dialogue_skip.active,37);
    put((void*)0x5c5dec,(u32)&peer_callback);
    require(!install_dialogue_skip(),38); /* Re-entry cannot create a cycle. */
    ExitProcess(0);
}
