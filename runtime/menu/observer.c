/* Pinned PE32 forwarding observation, with an independently opt-in menu adapter. */
#include "../shadow/win32_min.h"
#ifdef MNM_HISTORY_LIVE_TEST
static void history_live_control(void*);
#define HISTORY_LIVE_CONTROL(p) history_live_control(p)
#else
#define HISTORY_LIVE_CONTROL(p) ((void)0)
#endif
API u32 WIN GetCurrentThreadId(void);
API u32 WIN GetTickCount(void);
#define THIS __attribute__((thiscall))
typedef u32 (THIS *ActionFn)(void*,u32);
typedef u32 (THIS *TickFn)(void*);
static ActionFn original_main,original_quick;
static TickFn original_tick;
static HANDLE log_file;
static volatile u32 log_busy;
static u32 sequence;
static HANDLE load_timing_file;
static void palette_cache_timing(u32);
static int campaign_replay_active,campaign_replay_new_parent;
static void campaign_history_new(void);
static void campaign_history_capture(void*,int);
static void campaign_history_load_tick(void*);
static void campaign_history_map(void*);
static int campaign_history_save_ready(void);
static void campaign_history_scan(void*);
static u32 last_state[4][9];
static int have_state[4];
static u32 get(const void* p){const u8* b=p;return b[0]|((u32)b[1]<<8)|((u32)b[2]<<16)|((u32)b[3]<<24);}
static void put(void* p,u32 v){u8* b=p;b[0]=v;b[1]=v>>8;b[2]=v>>16;b[3]=v>>24;}
static void copy(void* out,const void* in,u32 n){u8* d=out;const u8* s=in;while(n--)*d++=*s++;}
static int equal(const void* a,const void* b,u32 n){const u8* x=a;const u8* y=b;while(n--)if(*x++!=*y++)return 0;return 1;}
static int readable(const void* p,u32 n){
    struct {void* base;void* allocation;u32 protection,size,state,protect,type;} info;
    u32 at=(u32)p,end=at+n;if(end<at)return 0;
    while(at<end){
        if(!VirtualQuery((void*)at,&info,sizeof(info))||info.state!=0x1000||(info.protect&0x101))return 0;
        u32 next=(u32)info.base+info.size;if(next<=at)return 0;at=next;
    }return 1;
}
static void record(u32 event,void* object,u32 argument,u32 result){
    u32 error=GetLastError();
    if(!log_file||!__sync_bool_compare_and_swap(&log_busy,0,1)){SetLastError(error);return;}
    if(sequence<256 && readable(object,0x47)){
        u8 data[64];u8* p=object;
        u32 values[16]={++sequence,event,GetCurrentThreadId(),get(p+4),(u32)p,get(p),get(p+8),
                       get(p+0x33),get(p+0x43),argument,result,0,0,error,p[0xc],get(p+0xd)};
        if(readable((void*)0x6f349c,0x48)){values[11]=get((void*)0x6f34e0);values[12]=get((void*)0x6f349c);}
        // Idle ticks must not exhaust the bounded log before an action occurs.
        if(event==1||event==4){
            const u32 indices[9]={3,4,5,6,7,8,11,12,14};u32 key[9];
            for(u32 i=0;i<9;++i)key[i]=values[indices[i]];
            u32 slot=values[3]==3?0:values[3]==22?1:values[3]==14?2:3;
            if(have_state[slot]&&equal(key,last_state[slot],sizeof(key))){--sequence;__sync_lock_release(&log_busy);SetLastError(error);return;}
            copy(last_state[slot],key,sizeof(key));have_state[slot]=1;
        }
        for(u32 i=0;i<16;++i)put(data+4*i,values[i]);
        if(load_timing_file){u32 timing[4]={sequence,event,GetTickCount(),get(p+4)},written=0;WriteFile(load_timing_file,timing,16,&written,0);palette_cache_timing(sequence);}
        u32 wrote=0;if(!WriteFile(log_file,data,64,&wrote,0)||wrote!=64){CloseHandle(log_file);log_file=0;}
    }
    __sync_lock_release(&log_busy);SetLastError(error);
}
static u32 THIS main_action(void* object,u32 action){
    record(2,object,action,0);u32 result=original_main(object,action);if(!action&&get((void*)0x689920)==5)campaign_history_new();record(3,object,action,result);return result;
}
static u32 THIS quick_action(void* object,u32 action){
    record(2,object,action,0);u32 result=original_quick(object,action);record(3,object,action,result);return result;
}
static u32 THIS main_action(void*,u32);
static u32 THIS quick_action(void*,u32);
static void checkpoint_storage_sample(u32 screen,u32 result);
#include "channel.h"
static u32 THIS spell_tick(void* object){
    record(1,object,0,0);menu_poll(object,1);u32 result=((TickFn)0x576830)(object);menu_poll(object,0);record(4,object,0,result);return result;
}
static u32 THIS tick(void* object){
    u32 error=GetLastError();
    HISTORY_LIVE_CONTROL(object);
    campaign_history_map(object);
    SetLastError(error);
    record(1,object,0,0);menu_poll(object,1);u32 result=original_tick(object);menu_poll(object,0);record(4,object,0,result);return result;
}
static void* trampoline(u32 site,u32 length,int relative_call){
    u8* out=VirtualAlloc(0,length+5,0x3000,0x40);if(!out)return 0;
    copy(out,(void*)site,length);
    if(relative_call){u32 target=site+8+get((void*)(site+4));put(out+4,target-(u32)out-8);}
    out[length]=0xe9;put(out+length+1,site+length-(u32)out-length-5);
    FlushInstructionCache(GetCurrentProcess(),out,length+5);return out;
}
static void jump(u32 site,u32 target,u32 length){
    u8* p=(u8*)site;p[0]=0xe9;put(p+1,target-site-5);for(u32 i=5;i<length;++i)p[i]=0x90;
}
static int install_battle(void){
    // Additional slots are touched only for the separate V2 contract.
    const u8 setup_bytes[8]={0x56,0x8b,0xf1,0xe8,0x68,0x9e,0x0a,0x00};
    const u8 map_bytes[9]={0x56,0x57,0x8b,0xf1,0xe8,0x17,0xb9,0x09,0x00};
    if(!readable((void*)0x5c6544,4)||!readable((void*)0x5c6950,4)||
       get((void*)0x5c6544)!=0x5595d0||get((void*)0x5c6950)!=0x5595d0||
       !readable((void*)0x4ad6a0,8)||!equal((void*)0x4ad6a0,setup_bytes,8)||
       !readable((void*)0x4bbbf0,9)||!equal((void*)0x4bbbf0,map_bytes,9))return 0;
    u32 a,b,unused;
    if(!VirtualProtect((void*)0x5c6544,4,0x40,&a))return 0;
    if(!VirtualProtect((void*)0x5c6950,4,0x40,&b)){VirtualProtect((void*)0x5c6544,4,a,&unused);return 0;}
    put((void*)0x5c6544,(u32)&tick);put((void*)0x5c6950,(u32)&tick);
    VirtualProtect((void*)0x5c6950,4,b,&unused);VirtualProtect((void*)0x5c6544,4,a,&unused);return 1;
}
static void checkpoint_storage_sample(u32 screen,u32 result);
static u32 THIS result_tick(void* object){
    HISTORY_LIVE_CONTROL(object);
    u32 error=GetLastError();int storage=menu_version>=13&&readable(object,8)&&(get((u8*)object+4)==MNM_MENU_LOAD_SCREEN||get((u8*)object+4)==13);
    if(storage)record(1,object,0,0);menu_poll(object,1);SetLastError(error);
    u32 screen=storage?get((u8*)object+4):0;
    u32 completedBefore=storage&&readable(object,0x47)?get((u8*)object+0x43):2;
    if(storage&&screen==MNM_MENU_LOAD_SCREEN)campaign_history_load_tick(object);
    if(storage&&campaign_restart_loading&&screen==MNM_MENU_LOAD_SCREEN){
        static u8 current[MNM_MENU_V13_STORAGE_SIZE];u8* p=object;
        if(storage_snapshot(object,current)&&!get(current+16)&&!get(current+20)&&
           get(p+8)==1&&!p[0xc]&&!get(p+0x33)&&!get(p+0x43)){
            u8* edit=(u8*)get(p+0x4f);
            if(readable((void*)get(edit+0x45),256)&&campaign_restart_file()){
                campaign_restart_rebuild=campaign_restart_loading==2;
                if(campaign_restart_rebuild)campaign_restart_prepare_world();
                ((ActionFn)0x4cd0e0)(edit,(u32)campaign_restart_stem);
                ((ActionFn)0x4aa800)(object,0);campaign_restart_loading=0;
                record(33,object,0,1);
            }else{campaign_restart_loading=0;campaign_restart_ready=0;}
        }
    }
    SetLastError(error);u32 result=((TickFn)0x5595d0)(object);error=GetLastError();
    /* A failed named loader may never reach the World reader. Its regeneration
     * intent must end when that original pending Load has been consumed. */
    if(storage&&screen==MNM_MENU_LOAD_SCREEN&&readable(object,0x65)&&!((u8*)object)[0x64])campaign_restart_rebuild=0;
    if(storage&&!completedBefore&&readable(object,0x47)&&get((u8*)object+0x43)==1)
        {checkpoint_storage_sample(screen,1);if(screen==MNM_MENU_LOAD_SCREEN){
            if(campaign_restart_enabled&&!campaign_restart_ready&&!campaign_restart_armed)campaign_restart_loaded=1;
            record(35,object,get((void*)0x6c4830),campaign_restart_ready);
        } }
    menu_poll(object,0);if(storage)record(4,object,0,result);SetLastError(error);return result;
}
#include "preferences_display.h"
#include "campaign_ui_clock.h"
#include "campaign_history.h"
#include "campaign_observe.h"
#include "campaign_gameplay_observe.h"
#include "campaign_checkpoint_observe.h"
#include "campaign_input_admission_observe.h"
#include "campaign_order_observe.h"
#include "../combat-observe/menu_adapter.h"
#define MNM_UI_ACCEPTANCE_OBSERVATION 1
static void ui_acceptance_sample(u32,u32,u32,u32,u32);
#define MNM_FRAME_INPUT_OBSERVATION 1
static void frame_input_sample(u32,u32,void*,u32,const u32*,u32,u32);
#include "campaign_world_observe.h"
#include "campaign_mini_observe.h"
#include "region_entry_observe.h"
#include "grimoire_observe.h"
#define MNM_REGION_LATCH_OBSERVATION 1
#include "drawing_region_input.h"
#include "hud_acceptance.h"
#ifdef MNM_HISTORY_LIVE_TEST
#include "../../tests/campaign-history-live-control.h"
#endif
static int install(void){
    const u8 main_bytes[7]={0x51,0x53,0x55,0x56,0x57,0x8b,0xf9};
    const u8 quick_bytes[8]={0x56,0x8b,0xf1,0xe8,0x68,0xf1,0x0a,0x00};
    char path[1024];u32 length=GetEnvironmentVariableA("MNM_MENU_OBSERVE",path,sizeof(path));
    if(!length||length>=sizeof(path)||log_file||!semantic_state_open()||!hud_state_open()||!latch_open())return 0;
#ifndef MNM_MENU_SELFTEST
    if((u32)GetModuleHandleA(0)!=0x400000)return 0;
#endif
    if(!readable((void*)0x4a75c0,7)||!readable((void*)0x4a83a0,8)||
       !readable((void*)0x5c63e4,0x4c)||!equal((void*)0x4a75c0,main_bytes,7)||
       !equal((void*)0x4a83a0,quick_bytes,8)||get((void*)0x5c63f4)!=0x5595d0||get((void*)0x5c642c)!=0x5595d0)return 0;
    original_main=trampoline(0x4a75c0,7,0);original_quick=trampoline(0x4a83a0,8,1);
    if(!original_main||!original_quick)return 0;
    // Acquire all permissions before any instruction/table write.
    u32 main_protect,quick_protect,table_protect,unused;
    if(!VirtualProtect((void*)0x4a75c0,7,0x40,&main_protect))return 0;
    if(!VirtualProtect((void*)0x4a83a0,8,0x40,&quick_protect)){
        VirtualProtect((void*)0x4a75c0,7,main_protect,&unused);return 0;
    }
    if(!VirtualProtect((void*)0x5c63e4,0x4c,0x40,&table_protect)){
        VirtualProtect((void*)0x4a83a0,8,quick_protect,&unused);VirtualProtect((void*)0x4a75c0,7,main_protect,&unused);return 0;
    }
    log_file=CreateFileA(path,0x40000000,1,0,1,0x80,0); // CREATE_NEW; allow read-only observation.
    if(log_file==(HANDLE)-1)log_file=0;
    if(log_file){
        const u8 header[16]={'M','N','M','M','E','N','U','1',1,0,0,0,64,0,0,0};u32 wrote;
        if(!WriteFile(log_file,header,16,&wrote,0)||wrote!=16){CloseHandle(log_file);log_file=0;}
    }
    if(log_file){
        original_tick=(TickFn)0x5595d0;
        if(!drawing_action_init())return 0;
        menu_init();
        if(!install_campaign_restart())menu_retired=1;
        if(!install_campaign_history())menu_retired=1;
        if(!install_grimoire_observe())menu_retired=1;
        if(!install_campaign_observe())menu_retired=1;
        if(!menu_retired)install_campaign_ui_clock();
        if(!install_gameplay_observe()||!checkpoint_open()||!admission_open()||!order_open()||!combat_trace_open())menu_retired=1;
        if((campaign_log||menu_version>=8||admission_file)&&!install_campaign_world_observe())menu_retired=1;
        if((campaign_log||menu_version>=9)&&!install_campaign_mini_observe())menu_retired=1;
        if(campaign_log&&menu_version<7&&!install_campaign_navigation())menu_retired=1;
        if(menu_version>=7){
            u32 old,restore;
            const u8 action_bytes[]={0x56,0x8b,0xf1,0x57,0x33,0xff,0x83,0x7e};
            const u8 select_bytes[]={0x55,0x57,0x8b,0xf9,0x33};
            if(!readable((void*)0x5c668c,4)||get((void*)0x5c668c)!=0x5595d0||
               !readable((void*)0x4b3420,8)||!equal((void*)0x4b3420,action_bytes,8)||
               !readable((void*)0x4ce730,5)||!equal((void*)0x4ce730,select_bytes,5)||
               !VirtualProtect((void*)0x5c668c,4,0x40,&old))menu_retired=1;
            else {put((void*)0x5c668c,(u32)&result_tick);VirtualProtect((void*)0x5c668c,4,old,&restore);}
        }
        if(menu_version>=2&&!install_battle())menu_retired=1;
        if(menu_version>=3){
            u32 old,unused;
            if(!readable((void*)0x5c776c,4)||get((void*)0x5c776c)!=0x576830||!equal((void*)0x576830,(u8[]){0x81,0xec,0,2},4)||
               !VirtualProtect((void*)0x5c776c,4,0x40,&old))menu_retired=1;
            else{put((void*)0x5c776c,(u32)&spell_tick);VirtualProtect((void*)0x5c776c,4,old,&unused);}
        }
        if(menu_version>=18){
            u32 old,restore;const u8 bytes[]={0x56,0x57,0x8b,0xf1,0xe8,0x67,0xb4,0x0d,0x00};
            if(!readable((void*)0x5c66c4,4)||get((void*)0x5c66c4)!=0x5595d0||!readable((void*)0x4b5470,sizeof(bytes))||
               !equal((void*)0x4b5470,bytes,sizeof(bytes))||!VirtualProtect((void*)0x5c66c4,4,0x40,&old))menu_retired=1;
            else{put((void*)0x5c66c4,(u32)&result_tick);VirtualProtect((void*)0x5c66c4,4,old,&restore);}
        }
        if(menu_version>=17){
            u32 old,restore;
            if(!readable((void*)0x5c68ac,4)||get((void*)0x5c68ac)!=0x5595d0||
               !equal((void*)0x4b7bf0,(u8[]){0x8b,0x44,0x24,4,0x56,0x85,0xc0,0x8b},8)||
               !VirtualProtect((void*)0x5c68ac,4,0x40,&old))menu_retired=1;
            else {put((void*)0x5c68ac,(u32)&result_tick);VirtualProtect((void*)0x5c68ac,4,old,&restore);}
        }
        if(menu_version>=16){
            u32 old,restore;
            if(!readable((void*)0x5c65e4,4)||get((void*)0x5c65e4)!=0x5595d0||
               !equal((void*)0x4b0a00,(u8[]){0x8b,0x44,0x24,4,0x56,0x83,0xe8,0},8)||
               !VirtualProtect((void*)0x5c65e4,4,0x40,&old))menu_retired=1;
            else {put((void*)0x5c65e4,(u32)&result_tick);VirtualProtect((void*)0x5c65e4,4,old,&restore);}
        }
        if(menu_version>=15){
            u32 old,other,restore;
            if(!readable((void*)0x5c65ac,4)||get((void*)0x5c65ac)!=0x5595d0||
               !readable((void*)0x5c661c,4)||get((void*)0x5c661c)!=0x5595d0||
               !equal((void*)0x4af910,(u8[]){0x8b,0x44,0x24,4,0x55,0x57,0x83,0xe8},8)||
               !equal((void*)0x4b1840,(u8[]){0x8b,0x44,0x24,4,0x53,0x55,0x56,0x83},8)||
               !equal((void*)0x4cd0e0,(u8[]){0x57,0x8b,0x7c,0x24,8},5))menu_retired=1;
            else if(!VirtualProtect((void*)0x5c65ac,4,0x40,&old))menu_retired=1;
            else if(!VirtualProtect((void*)0x5c661c,4,0x40,&other)){VirtualProtect((void*)0x5c65ac,4,old,&restore);menu_retired=1;}
            else {put((void*)0x5c65ac,(u32)&result_tick);put((void*)0x5c661c,(u32)&result_tick);
                VirtualProtect((void*)0x5c661c,4,other,&restore);VirtualProtect((void*)0x5c65ac,4,old,&restore);}
        }
        if(menu_version>=13){
            u32 old,other,restore;
            if(!readable((void*)0x5c64d4,4)||get((void*)0x5c64d4)!=0x5595d0||
               !readable((void*)0x5c650c,4)||get((void*)0x5c650c)!=0x5595d0||
               !equal((void*)0x4aa800,(u8[]){0x8b,0x44,0x24,4,0x56,0x83,0xe8,0},8)||
               !equal((void*)0x4ab750,(u8[]){0x8b,0x44,0x24,4,0x81,0xec,0,1},8))menu_retired=1;
            else if(!VirtualProtect((void*)0x5c64d4,4,0x40,&old))menu_retired=1;
            else if(!VirtualProtect((void*)0x5c650c,4,0x40,&other)){VirtualProtect((void*)0x5c64d4,4,old,&restore);menu_retired=1;}
            else {put((void*)0x5c64d4,(u32)&result_tick);put((void*)0x5c650c,(u32)&result_tick);
                VirtualProtect((void*)0x5c650c,4,other,&restore);VirtualProtect((void*)0x5c64d4,4,old,&restore);}
        }
        if(menu_version>=11){
            u32 old,restore;const u8 bytes[]={0x56,0x8b,0xf1,0xe8,0x68,0x2d,0x0e,0};
            if(!readable((void*)0x5c5ecc,4)||get((void*)0x5c5ecc)!=0x5595d0||!readable((void*)0x4747a0,8)||!equal((void*)0x4747a0,bytes,8)||!VirtualProtect((void*)0x5c5ecc,4,0x40,&old))menu_retired=1;
            else {put((void*)0x5c5ecc,(u32)&result_tick);VirtualProtect((void*)0x5c5ecc,4,old,&restore);}
        }
        if(menu_version>=5){
            u32 old,restore;
            const u8 bytes[]={0x56,0x8b,0xf1,0xb9,0x16,0,0,0};
            if(!readable((void*)0x5c5f04,4)||get((void*)0x5c5f04)!=0x5595d0||!equal((void*)0x475860,bytes,8)||
               !VirtualProtect((void*)0x5c5f04,4,0x40,&old))menu_retired=1;
            else {put((void*)0x5c5f04,(u32)&result_tick);VirtualProtect((void*)0x5c5f04,4,old,&restore);}
        }
        if(menu_version>=6){
            if(!install_preferences_display())menu_retired=1;
            u32 old,restore;
            const u8 bytes[]={0x8b,0x44,0x24,4,0x56,0x83,0xe8,0};
            if(!readable((void*)0x5c649c,4)||get((void*)0x5c649c)!=0x5595d0||!equal((void*)0x4a9840,bytes,8)||
               !VirtualProtect((void*)0x5c649c,4,0x40,&old))menu_retired=1;
            else {put((void*)0x5c649c,(u32)&result_tick);VirtualProtect((void*)0x5c649c,4,old,&restore);}
        }
        if(menu_version>=4&&menu_version<9&&MNM_MENU_MINI_EXPERIMENTAL){
            u32 old,restore;
            const u8 callback_bytes[]={0x64,0xa1,0,0,0,0};
            if(!readable((void*)0x5c6654,4)||get((void*)0x5c6654)!=0x5595d0||
               !readable((void*)0x4b23f0,6)||!equal((void*)0x4b23f0,callback_bytes,6)||
               !VirtualProtect((void*)0x5c6654,4,0x40,&old))menu_retired=1;
            else {put((void*)0x5c6654,(u32)&tick);VirtualProtect((void*)0x5c6654,4,old,&restore);}
        }
        jump(0x4a75c0,(u32)&main_action,7);jump(0x4a83a0,(u32)&quick_action,8);
        put((void*)0x5c63f4,(u32)&tick);put((void*)0x5c642c,(u32)&tick);
        FlushInstructionCache(GetCurrentProcess(),(void*)0x4a75c0,7);
        FlushInstructionCache(GetCurrentProcess(),(void*)0x4a83a0,8);
    }
    VirtualProtect((void*)0x5c63e4,0x4c,table_protect,&unused);
    VirtualProtect((void*)0x4a83a0,8,quick_protect,&unused);VirtualProtect((void*)0x4a75c0,7,main_protect,&unused);
    return log_file!=0&&region_input_open()&&frame_input_open()&&ui_acceptance_open();
}
__declspec(dllexport) void MenuAnchor(void){}
#ifdef MNM_MENU_SELFTEST
__declspec(dllexport) int WIN MenuCampaignMiniForTest(void){u32 error=GetLastError();int ok=install_campaign_mini_observe();SetLastError(error);return ok;}
__declspec(dllexport) int WIN MenuCampaignWorldForTest(void){u32 error=GetLastError();int ok=install_campaign_world_observe();SetLastError(error);return ok;}
__declspec(dllexport) int WIN MenuCampaignNavigationForTest(void){u32 error=GetLastError();int ok=install_campaign_navigation();SetLastError(error);return ok;}
__declspec(dllexport) int WIN MenuCampaignInstallForTest(void){u32 error=GetLastError();int ok=install_campaign_observe();SetLastError(error);return ok;}
__declspec(dllexport) int WIN MenuInstallForTest(void){u32 error=GetLastError();int ok=install();SetLastError(error);return ok;}
#endif
#include "palette_cache.h"
static void palette_cache_timing(u32 seq){
 if(!load_timing_file)return;u32 stats[8]={seq,0xfffffffe,palette_cache_hits,palette_cache_misses,seq,0xfffffffd,palette_cache_bytes,palette_cache_evictions},written=0;WriteFile(load_timing_file,stats,32,&written,0);
}
int WIN DllMain(void* dll,u32 reason,void* reserved){
    (void)dll;(void)reserved;
#ifndef MNM_MENU_SELFTEST
    if(reason==1){u32 error=GetLastError();install();u32 applied=palette_cache_install();
      char flag[4],timing[1024];u32 requested=GetEnvironmentVariableA("MNM_MAP_LOAD_PROFILE",flag,sizeof(flag));
      if(requested==1&&flag[0]=='1'){
       u32 length=GetEnvironmentVariableA("MNM_MENU_OBSERVE",timing,sizeof(timing));
       if(length&&length+8<sizeof(timing)){copy(timing+length,".timing",8);load_timing_file=CreateFileA(timing,0x40000000,1,0,1,0x80,0);
        if(load_timing_file==(HANDLE)-1)load_timing_file=0;
        if(load_timing_file){const u32 header[8]={0x4d4d4e4d,0x3130504c,1,16,0,0,GetTickCount(),applied};u32 written=0;WriteFile(load_timing_file,header,32,&written,0);}}
      }SetLastError(error);}

#endif
    if(reason==0){if(load_timing_file){u32 stats[8]={0,0xfffffffe,palette_cache_hits,palette_cache_misses,0,0xfffffffd,palette_cache_bytes,palette_cache_evictions},written=0;WriteFile(load_timing_file,stats,32,&written,0);CloseHandle(load_timing_file);}palette_cache_close();combat_trace_close(2);map_resource_close();ui_acceptance_close();if(campaign_restart_fault_file)CloseHandle(campaign_restart_fault_file);if(checkpoint_file)CloseHandle(checkpoint_file);frame_input_close();semantic_state_close();hud_state_close();region_input_close();admission_close();order_close();latch_close();if(gameplay_follow_file)CloseHandle(gameplay_follow_file);if(grimoire_log)CloseHandle(grimoire_log);if(campaign_log)CloseHandle(campaign_log);if(log_file)CloseHandle(log_file);if(menu_admission_trace)CloseHandle(menu_admission_trace);if(menu_words)UnmapViewOfFile(menu_words);}return 1;
}
