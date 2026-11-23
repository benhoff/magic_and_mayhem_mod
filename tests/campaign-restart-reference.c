#pragma data_seg(".fixture_high")
#pragma bss_seg(".fixture_high")
#define MNM_MENU_SELFTEST
#include "../runtime/menu/observer.c"
#include "restart_fixture_bytes.h"
#pragma section(".fixture", read, write, execute)
__declspec(allocate(".fixture")) volatile u8 fixture_space[0x300000];
static void require(int ok,u32 code){if(!ok)ExitProcess(code);}
static void stub(u32 address,void* target){((u8*)address)[0]=0xe9;put((void*)(address+1),(u32)target-address-5);}
static u32 reads,starts,activations,releases,clears,teardowns,writes,write_result=1;
static u32 THIS read_world(void* object,u32 file){require(object==(void*)0x6cbb78&&file==123,100);++reads;return 456;}
static u32 THIS new_world(void* object){require(object==(void*)0x6cbb78,101);++starts;put((void*)0x6c4830,0);put((void*)0x6c54dc,1);return 789;}
static u32 THIS release(void* object){require(object==(void*)0x6c3898,102);++releases;return 0;}
static u32 THIS clear(void* object){require(object==(void*)0x6cbb8a,103);++clears;return 0;}
static u32 THIS teardown(void* object){
    require(object==(void*)0x6cbb78,108);++teardowns;put((u8*)object+0xfc52,0);put((u8*)object+8,0);return 0;
}
static u32 THIS activate(void* object){require(object==(void*)0x6cbb78&&starts==1&&!get((u8*)object+8),113);++activations;put((u8*)object+8,1);return 0;}
static u32 THIS failed_load_tick(void* object){
    require(object==(void*)0x6de4e8&&((u8*)object)[0x64]&&campaign_restart_rebuild,107);
    ((u8*)object)[0x64]=0;return 345;
}
static u32 __attribute__((fastcall)) write_save(const char* name,u32 overwrite){
    require(equal(name,campaign_restart_stem,sizeof(campaign_restart_stem))&&overwrite==1,104);++writes;
    HANDLE file=CreateFileA("Save\\__mnm_restart\\level.sav",0x40000000,0,0,2,0x80,0);
    require(file!=(HANDLE)-1,105);u32 wrote;const u8 data[16]={1};
    require(WriteFile(file,data,sizeof(data),&wrote,0)&&wrote==sizeof(data),106);CloseHandle(file);return write_result;
}
void start(void){
    fixture_space[0]=1;u32 old;require((u32)fixture_space<=0x460000&&(u32)fixture_space+sizeof(fixture_space)>=0x700000&&(u32)&history_results>=0x700000,1);
    require(VirtualProtect((void*)0x470000,0x290000,0x40,&old),1);
    require(VirtualProtect((void*)0x46a000,0x1000,0x40,&old),110);
    copy((void*)0x4ea4d2,reader_bytes,sizeof(reader_bytes));
    copy((void*)0x5512a4,entry_bytes,sizeof(entry_bytes));
    copy((void*)0x470950,fresh_bytes,sizeof(fresh_bytes));
    copy((void*)0x5458b0,clear_bytes,sizeof(clear_bytes));
    copy((void*)0x477060,release_bytes,sizeof(release_bytes));
    copy((void*)0x46ab30,teardown_bytes,sizeof(teardown_bytes));
    copy((void*)0x56d0a0,rollback_bytes,sizeof(rollback_bytes));
    copy((void*)0x46a460,activate_bytes,sizeof(activate_bytes));
    require(install_campaign_restart()&&get((void*)0x4ea4d3)==get(reader_bytes+1),2);
    campaign_restart_enabled=1;
    const u32 sites[]={0x4ea4d2,0x5512a4,0x470950,0x5458b0,0x477060,0x46ab30,0x56d0a0,0x46a460};
    const u32 sizes[]={sizeof(reader_bytes),sizeof(entry_bytes),sizeof(fresh_bytes),sizeof(clear_bytes),sizeof(release_bytes),sizeof(teardown_bytes),sizeof(rollback_bytes),sizeof(activate_bytes)};
    u32 code=10;
    for(u32 i=0;i<8;++i)for(u32 j=0;j<sizes[i];++j){
        u8* p=(u8*)sites[i];u8 byte=p[j];p[j]^=1;
        require(!install_campaign_restart(),code++);p[j]=byte;
        require(equal((void*)0x4ea4d2,reader_bytes,sizeof(reader_bytes))&&equal((void*)0x5512a4,entry_bytes,sizeof(entry_bytes)),code++);
    }
    require(install_campaign_restart(),80);
    require(get((void*)0x4ea4d3)+0x4ea4d7==(u32)&campaign_restart_read_world&&
            get((void*)0x5512a5)+0x5512a9==(u32)&campaign_restart_new_world,81);
    require(!install_campaign_restart(),82);
    stub(0x471af0,(void*)&read_world);stub(0x470950,(void*)&new_world);
    stub(0x477060,(void*)&release);stub(0x5458b0,(void*)&clear);
    stub(0x46ab30,(void*)&teardown);
    stub(0x46a460,(void*)&activate);
    // Actual original abandon rollback bytecode, not a replacement body.
    copy((void*)0x56d0a0,rollback_body,sizeof(rollback_body));
    put((void*)0x6f37f8,0x6e4000);put((void*)0x6f37fc,3);
    for(u32 i=0;i<3;++i){u8* r=(u8*)0x6e4000+i*64;put(r,1);put(r+36,i==1?5:2);put(r+40,99);}
    put((void*)(0x6e4000+2*64+56),1);
    for(u32 i=0;i<0x68;++i)((u8*)0x6f3808)[i]=(u8)(i+1);
    u8* world=(u8*)0x6cbb78;put(world,0x5c5dd8);put(world+4,2);put(world+8,1);
    put((void*)0x689920,5);put((void*)0x6f34e0,(u32)world);put((void*)0x656624,0x12345678);
    require(campaign_restart_read_world(world,123)==456&&reads==1&&!starts,83);
    campaign_restart_rebuild=1;put((void*)0x68991c,1);
    require(campaign_restart_read_world(world,123)==0xffffffffu&&!starts&&!campaign_restart_rebuild,84);
    put((void*)0x68991c,0);campaign_restart_rebuild=1;
    require(campaign_restart_read_world(world+4,123)==0xffffffffu&&!starts,85);
    put((void*)0x6c54dc,1);put((void*)0x6c4830,99);campaign_restart_rebuild=1;
    put(world+0xfc52,2);campaign_restart_prepare_world();require(teardowns==1&&!get(world+0xfc52),109);
    require(campaign_restart_read_world(world,123)==0&&starts==1&&activations==1&&releases==1&&clears==1&&campaign_restart_armed&&!campaign_restart_ready,86);
    require(get((void*)(0x6e4000+36))==3&&get((void*)(0x6e4000+40))==0xffffffffu&&
            get((void*)(0x6e4000+64+36))==5&&!get((void*)(0x6e4000+128)),111);
    for(u32 i=0;i<0x68;++i)require(((u8*)0x6f3808)[i]==(u8)(i+1),112);
    require(get((void*)0x656624)==0x12345678&&!get((void*)0x6c4830),87);
    require(campaign_restart_read_world(world,123)==456&&reads==2&&starts==1,88);
    require(campaign_restart_new_world(world)==789&&starts==2&&campaign_restart_armed,89);
    // Expected Save prefix, followed by a stack-balanced synthetic serializer.
    copy((void*)0x4ea5a0,save_bytes,sizeof(save_bytes));
    const u8 unwind[]={0x83,0xc4,8};copy((void*)(0x4ea5a0+sizeof(save_bytes)),unwind,3);
    stub(0x4ea5a0+sizeof(save_bytes)+3,(void*)&write_save);
    require(CreateDirectoryA("Save",0)||GetLastError()==183,90);
    campaign_restart_capture(world);require(writes==1&&campaign_restart_ready==1&&!campaign_restart_armed,91);
    campaign_restart_capture(world);require(writes==1,92);
    campaign_restart_ready=0;campaign_restart_loaded=1;put((void*)0x6c4830,99);
    campaign_restart_capture(world);require(writes==2&&campaign_restart_ready==2&&!campaign_restart_loaded,93);
    campaign_restart_loaded=1;put((void*)0x6c4830,0);campaign_restart_capture(world);
    require(writes==3&&campaign_restart_ready==1,94);
    campaign_restart_loaded=1;write_result=0;campaign_restart_capture(world);
    require(writes==4&&!campaign_restart_ready&&!campaign_restart_loaded,95);
    campaign_restart_loaded=1;put((void*)0x68991c,1);campaign_restart_capture(world);
    require(writes==4&&!campaign_restart_ready&&campaign_restart_loaded,96);
    // A reader failure before the World call cannot leak regeneration intent
    // into a later, unrelated ordinary Load.
    stub(0x5595d0,(void*)&failed_load_tick);menu_version=13;
    u8* load=(u8*)0x6de4e8;put(load+4,MNM_MENU_LOAD_SCREEN);load[0x64]=1;campaign_restart_rebuild=1;
    require(result_tick(load)==345&&!campaign_restart_rebuild&&starts==2,97);
    // Regenerating a replay from Realm has no suspended World parent. Original
    // Load will push/activate it, so our reader must not activate it twice.
    put((void*)0x68991c,0);campaign_restart_rebuild=1;campaign_replay_new_parent=1;
    put(world+8,0);put((void*)0x6c54dc,1);
    require(!campaign_restart_read_world(world,123)&&starts==3&&activations==1&&!campaign_replay_new_parent,115);
    ExitProcess(0);
}
