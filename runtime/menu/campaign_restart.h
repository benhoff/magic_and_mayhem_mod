/* Native policy, separate from recovered Save/Load behavior. A fresh mission
 * captures its start; an older mid-mission Load captures a regeneration input.
 * All serialization and initialization run on the original engine thread.
 */
#include "../../protocols/include/mnm/menu_v23.h"
API int WIN CreateDirectoryA(const char*,void*);
API u32 WIN GetFileSize(HANDLE,u32*);
#include "campaign_restart_fault.h"
static int campaign_restart_enabled,campaign_restart_armed,campaign_restart_ready;
static int campaign_restart_loading;
static int campaign_restart_loaded,campaign_restart_rebuild;
static const char campaign_restart_stem[]="__mnm_restart\\level";
static int campaign_restart_file(void){
    HANDLE file=CreateFileA("Save\\__mnm_restart\\level.sav",0x80000000,1,0,3,0x80,0);
    if(file==(HANDLE)-1)return 0;
    u32 size=GetFileSize(file,0);CloseHandle(file);
    return size>12&&size<=256u*1024u*1024u;
}
static void campaign_restart_arm(void){
    if(!campaign_restart_enabled)return;
    campaign_restart_ready=0;campaign_restart_armed=1;campaign_restart_loading=0;
    campaign_restart_loaded=0;
}
/* Release the old mission before the named loader restores campaign data.
 * Teardown may update persistent wizard/script fields; the ensuing original
 * Load must restore those fields after teardown, before fresh initialization. */
static void campaign_restart_prepare_world(void){
    ((TickFn)0x46ab30)((void*)0x6cbb78);
}
/* The original named loader has restored campaign/wizard state and the six
 * mission-generation globals before this call. Only a confirmed Restart of an
 * older mission substitutes fresh initialization for the serialized battlefield.
 * Ordinary Load and exact checkpoint Restart still execute the original reader. */
static u32 THIS campaign_restart_read_world(void* object,u32 file){
    if(!campaign_restart_rebuild)return ((ActionFn)0x471af0)(object,file);
    campaign_restart_rebuild=0;
    if(object!=(void*)0x6cbb78||get((void*)0x68991c)||get((void*)0x689920)!=5)return 0xffffffffu;
    if(get((void*)0x6c54dc))((TickFn)0x477060)((void*)0x6c3898);
    ((TickFn)0x5458b0)((u8*)object+0x12);
    /* The named loader also restores in-mission script records. Apply the
     * original abandon rollback after that restore, preserving completed
     * campaign records while retiring old mission actor/event bindings. */
    ((ActionFn)0x56d0a0)((void*)0x6f37f8,1);
    ((TickFn)0x470950)(object);
    /* The existing stack resumes World after Load, so explicitly complete the
     * original activation paired with our earlier full teardown. */
    if(!campaign_replay_new_parent)((TickFn)0x46a460)(object);
    campaign_replay_new_parent=0;
    if(get((void*)0x6c4830)||!get((void*)0x6c54dc))return 0xffffffffu;
    campaign_restart_arm();
    record(36,object,get((void*)0x656624),1);
    return 0;
}
/* Cover original-controlled Region entry as well as native Region entry. */
static u32 THIS campaign_restart_new_world(void* object){
    u32 result=((TickFn)0x470950)(object);
    if(object==(void*)0x6cbb78&&!get((void*)0x68991c)&&get((void*)0x689920)==5&&
       !get((void*)0x6c4830)&&get((void*)0x6c54dc))campaign_restart_arm();
    return result;
}
static int install_campaign_restart(void){
    if(!campaign_restart_enabled)return 1;
    if(!campaign_restart_fault_open())return 0;
    const u8 reader[]={0xe8,0x19,0x76,0xf8,0xff};
    const u8 init[]={0xe8,0xa7,0xf6,0xf1,0xff};
    const u8 fresh[]={0xa1,0xd5,0xe6,0x6d,0,0x53,0x56,0x8b,0xf1};
    const u8 clear[]={0x53,0x55,0x57,0x8b,0xf9,0x33,0xed,0x33,0xdb};
    const u8 release[]={0x6a,0xff,0x68,0xa8,0xf8,0x5b,0};
    const u8 teardown[]={0xa1,0x38,0x9e,0x5d,0,0x53,0x55,0x56};
    const u8 rollback[]={0x83,0xec,8,0x8b,0x41,4,0x8b,0x11};
    const u8 activate[]={0x81,0xec,0x14,1,0,0,0x53,0x57,0x8b,0xf9};
    if(!readable((void*)0x4ea4d2,5)||!equal((void*)0x4ea4d2,reader,5)||
       !readable((void*)0x5512a4,5)||!equal((void*)0x5512a4,init,5)||
       !readable((void*)0x470950,sizeof(fresh))||!equal((void*)0x470950,fresh,sizeof(fresh))||
       !readable((void*)0x5458b0,sizeof(clear))||!equal((void*)0x5458b0,clear,sizeof(clear))||
       !readable((void*)0x477060,sizeof(release))||!equal((void*)0x477060,release,sizeof(release))||
       !readable((void*)0x46ab30,sizeof(teardown))||!equal((void*)0x46ab30,teardown,sizeof(teardown))||
       !readable((void*)0x56d0a0,sizeof(rollback))||!equal((void*)0x56d0a0,rollback,sizeof(rollback))||
       !readable((void*)0x46a460,sizeof(activate))||!equal((void*)0x46a460,activate,sizeof(activate)))return 0;
    u32 a,b,unused;
    if(!VirtualProtect((void*)0x4ea4d2,5,0x40,&a))return 0;
    if(!VirtualProtect((void*)0x5512a4,5,0x40,&b)){
        VirtualProtect((void*)0x4ea4d2,5,a,&unused);return 0;
    }
    put((void*)0x4ea4d3,(u32)&campaign_restart_read_world-0x4ea4d7);
    put((void*)0x5512a5,(u32)&campaign_restart_new_world-0x5512a9);
    FlushInstructionCache(GetCurrentProcess(),(void*)0x4ea4d2,5);
    FlushInstructionCache(GetCurrentProcess(),(void*)0x5512a4,5);
    VirtualProtect((void*)0x5512a4,5,b,&unused);
    VirtualProtect((void*)0x4ea4d2,5,a,&unused);return 1;
}
static void campaign_restart_capture(void* object){
    u8* p=object;
    if(!campaign_restart_enabled||(!campaign_restart_armed&&!campaign_restart_loaded)||p!=(u8*)0x6cbb78||
       !readable(p,0x100a5)||get(p)!=0x5c5dd8||get(p+4)!=2||get(p+8)!=1||p[0xc]||
       get((void*)0x6f34e0)!=(u32)p||get((void*)0x68991c)||get((void*)0x689920)!=5)return;
    int rebuild=!campaign_restart_armed&&get((void*)0x6c4830)!=0;
    campaign_restart_armed=0;campaign_restart_loaded=0;
    if(!CreateDirectoryA("Save\\__mnm_restart",0)&&GetLastError()!=183)return;
    const u8 save_bytes[]={0x6a,0xff,0x68,0x5b,0x22,0x5c,0};
    if(!readable((void*)0x4ea5a0,sizeof(save_bytes))||
       (!equal((void*)0x4ea5a0,save_bytes,sizeof(save_bytes))&&!campaign_history_save_ready()))return;
    typedef u32 (__attribute__((fastcall)) *SaveFn)(const char*,u32);
    u32 result=((SaveFn)0x4ea5a0)(campaign_restart_stem,1);
    campaign_restart_ready=result==1&&campaign_restart_file()?(rebuild?2:1):0;
    if(campaign_restart_ready)checkpoint_storage_sample(MNM_MENU_SAVE_SCREEN,1);
    if(campaign_restart_ready)campaign_history_capture(object,campaign_restart_ready);
    record(32,object,get((void*)0x6c4830),campaign_restart_ready);
}
