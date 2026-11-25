#include "dialogue_skip_policy.h"
/* The pinned World key callback still owns Windows input. F12 requests one
 * conversation; original speech completion and script scheduling do the work. */
typedef u32 (THIS *DialogueKeyFn)(void*,u32,u32,u32,u32);
static DialogueSkip dialogue_skip;
static DialogueKeyFn dialogue_key_original=(DialogueKeyFn)0x46c070;
static int dialogue_key_installed;
static int dialogue_skip_owner(void* object){
    return !menu_retired&&object==(void*)0x6cbb78&&get(object)==0x5c5dd8&&
        get((void*)0x6f34e0)==(u32)object&&
        (get((void*)0x689920)==0||get((void*)0x689920)==5)&&!get((void*)0x6c4634);
}
static u32 THIS dialogue_skip_key(void* object,u32 window,u32 message,u32 key,u32 flags){
    u32 error=GetLastError();
    if(key==0x7b&&(message==0x100||message==0x101)&&dialogue_skip_owner(object)){
        u8* speech=(void*)0x6c4838;
        if(message==0x100&&!(flags&0x40000000u))
            dialogue_skip_request(&dialogue_skip,GetTickCount(),speech[0x21]&&!speech[0x22]);
        SetLastError(error);return 0;
    }
    SetLastError(error);return dialogue_key_original(object,window,message,key,flags);
}
/* Named in-process ABI, also recognized by the RTS controls adapter. */
u32 THIS MenuWorldKeyV1(void* object,u32 window,u32 message,u32 key,u32 flags){
    return dialogue_skip_key(object,window,message,key,flags);
}
static void dialogue_skip_tick(void* object){
    u32 error=GetLastError();
    u8* speech=(void*)0x6c4838;
    if(dialogue_skip_step(&dialogue_skip,GetTickCount(),dialogue_skip_owner(object),
            speech[0x21],speech[0x22],speech[0x23],get(speech+0x40)))
        ((TickFn)0x574980)(speech);
    if(!speech[0x21]||speech[0x22])dialogue_skip_cancel(&dialogue_skip);
    SetLastError(error);
}
static void dialogue_skip_before_tick(void* object){
    if(!dialogue_skip_owner(object)||!*(u8*)0x6c4859||*(u8*)0x6c485a)
        dialogue_skip_cancel(&dialogue_skip);
}
static int install_dialogue_skip(void){
    const u8 key[]={0x83,0xec,0x14,0x53,0x55,0x56,0x8b,0x74};
    const u8 advance[]={0x56,0x8b,0xf1,0x57,0x8b,0x7e,0x6d,0x85,0xff};
    const u8 close[]={0x51,0x56,0x8b,0xf1,0x8a,0x46,0x22};
    u32 old,restore;
    if(dialogue_key_installed||!readable((void*)0x5c5dec,4))return 0;
    u32 previous=get((void*)0x5c5dec);
    if(previous!=0x46c070){
        void* peer=GetModuleHandleA("MnmRtsControls.dll");
        void* entry=peer?GetProcAddress(peer,"RtsControlsWorldKeyV1"):0;
        if(!entry||previous!=(u32)entry)return 0;
    }
    if(
       !readable((void*)0x46c070,sizeof(key))||!equal((void*)0x46c070,key,sizeof(key))||
       !readable((void*)0x574980,sizeof(advance))||!equal((void*)0x574980,advance,sizeof(advance))||
       !readable((void*)0x574390,sizeof(close))||!equal((void*)0x574390,close,sizeof(close))||
       !readable((void*)0x6c4838,0xc3)||!readable((void*)0x6c4634,4)||
       !VirtualProtect((void*)0x5c5dec,4,0x40,&old))return 0;
    dialogue_key_original=(DialogueKeyFn)previous;dialogue_key_installed=1;
    put((void*)0x5c5dec,(u32)&MenuWorldKeyV1);
    VirtualProtect((void*)0x5c5dec,4,old,&restore);return 1;
}
