/* Synthetic lifecycle controls plus original score/add-inventory bytecode.
 * This fixture does not establish original serializer or live menu equivalence. */
#pragma data_seg(".fixture_high")
#pragma bss_seg(".fixture_high")
#define MNM_MENU_SELFTEST
#include "../runtime/menu/observer.c"
#include "history_fixture_bytes.h"
extern void travel_start_probe(void),travel_start_probe_return(void);
u32 start_probe_entry,start_probe_region,start_probe_flags,start_probe_stack,start_probe_observed[9];
#pragma section(".fixture", read, write, execute)
__declspec(allocate(".fixture")) volatile u8 fixture_space[0x300000];
static void require(int ok,u32 code){if(!ok)ExitProcess(code);}
static void stub(u32 address,void* target){jump(address,(u32)target,5);}
static u32 saves,loads,pushes,keys,score_value=100,load_result=1;
static u8* wizard=(u8*)0x65b250;
static u8* realm=(u8*)0x659408;
static u8* load_screen=(u8*)0x6de4e8;
static u32 THIS get_score(void* object){require(object==(void*)0x6e1000,100);SetLastError(222);return score_value;}
static u32 __attribute__((fastcall)) save_engine(const char* stem,u32 overwrite){
    require(overwrite==1,101);char path[256];u8 data[116];copy(data,"FIXTURE1",8);
    copy(data+8,wizard+0x58,4);copy(data+12,wizard+0x8c,100);put(data+112,get((void*)0x656620));
    require(history_path(path,stem,".sav"),102);
    HANDLE f=CreateFileA(path,0x40000000,0,0,2,0x80,0);require(f!=(HANDLE)-1,103);
    u32 done=0;require(WriteFile(f,data,sizeof(data),&done,0)&&done==sizeof(data),104);CloseHandle(f);++saves;SetLastError(333);return 1;
}
static u32 __attribute__((fastcall)) load_engine(const char* stem,u32 unused){
    (void)unused;++loads;if(!load_result)return 0;
    char path[256];u8 data[116];require(history_path(path,stem,".sav"),105);
    HANDLE f=CreateFileA(path,0x80000000,1,0,3,0x80,0);require(f!=(HANDLE)-1,106);
    u32 done=0;require(ReadFile(f,data,sizeof(data),&done,0)&&done==sizeof(data),107);CloseHandle(f);
    copy(wizard+0x58,data+8,4);copy(wizard+0x8c,data+12,100);put((void*)0x656620,get(data+112));SetLastError(444);return 1;
}
static void map_state(void){
    put(realm,0x5c6a60);put(realm+4,4);put(realm+8,1);realm[0xc]=0;
    put((void*)0x6f34e0,(u32)realm);put((void*)0x6f349c,3);put((void*)0x6f34ac,(u32)realm);
    put((void*)0x689920,5);put((void*)0x68991c,0);put((void*)0x6c54dc,0);put((void*)0x6e0080,0);
    put(realm+0x12,(u32)(realm+0xa49));copy(realm+0xa49,"Celtic",7);put(realm+0x823,19);
    put((void*)0x6f2d38,1);
}
static u32 THIS push_load(void* object){
    require(object==load_screen,108);++pushes;
    int main=get((void*)0x6f34e0)==0x657ce0;
    put(load_screen,0x5c64c4);put(load_screen+4,12);put(load_screen+8,1);load_screen[0xc]=0;
    put(load_screen+0x33,0);put(load_screen+0x43,0);put(load_screen+0x3b,0);load_screen[0x64]=0;
    put((void*)0x6f34e0,(u32)object);put((void*)0x6f349c,main?3:4);put((void*)(main?0x6f34ac:0x6f34b0),(u32)object);
    put(load_screen+0x4f,0x6e2000);put((void*)0x6e2000,0x5c6ca0);put((void*)0x6e2045,0x6e2200);return 0;
}
static u32 THIS edit_text(void* edit,u32 text){require(edit==(void*)0x6e2000,109);copy((void*)0x6e2200,(void*)text,history_length((char*)text,190)+1);return 0;}
static u32 THIS load_action(void* object,u32 action){require(object==load_screen&&!action,110);load_screen[0x64]=1;return 0;}
static u32 THIS original_key(void* object,u32 window,u32 message,u32 key,u32 flags){
    require(object==realm&&window==123&&message==0x100&&key=='R',111);(void)flags;++keys;return 42;
}
static void* allocate(u32 size){return VirtualAlloc(0,size,0x3000,4);}
static void release_text(void* p){(void)p;}
static u32 THIS tooltip_engine(void* object,u32 region){
    require(object==realm&&region==1,112);char* text=allocate(256);copy(text,"Map One",8);put(realm+0xa40,(u32)text);SetLastError(555);return 17;
}
static int contains(const char* text,const char* needle){
    u32 n=history_length(needle,256),len=history_length(text,2048);
    for(u32 i=0;i+n<=len;++i)if(equal(text+i,needle,n))return 1;return 0;
}
static void write_text(const char* name,const char* text){
    HANDLE f=CreateFileA(name,0x40000000,0,0,2,0x80,0);require(f!=(HANDLE)-1,113);
    u32 n=history_length(text,2048),done=0;require(WriteFile(f,text,n,&done,0)&&done==n,114);CloseHandle(f);
}
static void run_load(void){
    u32 before=history_replay_stage;campaign_history_load_tick(load_screen);
    require(history_replay_stage==before+3&&load_screen[0x64],115);
    require(history_load((char*)0x6e2200,0)==load_result,116);load_screen[0x64]=0;
}
static void win(u32 score,u32 difficulty,u32 items){
    score_value=score;put((void*)0x689924,difficulty);*((u8*)0x6cbb78+0x100a4)=1;
    for(u32 i=0;i<25;++i)put(wizard+0x8c+i*4,0xffffffffu);
    u32 slot=0;for(u32 i=0;i<21;++i)if(items&(1u<<i))put(wizard+0x8c+slot++*4,i);
}
void start(void){
    fixture_space[0]=1;u32 old;
    require((u32)fixture_space<=0x460000&&(u32)fixture_space+sizeof(fixture_space)>=0x700000&&(u32)&history_results>=0x700000,1);
    require(VirtualProtect((void*)0x460000,0x2a0000,0x40,&old),1);
    for(u32 i=0;i<sizeof(anchors)/sizeof(anchors[0]);++i)copy((void*)anchors[i].address,anchors[i].bytes,anchors[i].size);
    require(install_campaign_history()&&!history_enabled,2);campaign_restart_enabled=1;
    for(u32 i=0;i<sizeof(anchors)/sizeof(anchors[0]);++i)for(u32 j=0;j<anchors[i].size;++j){
        u8* at=(u8*)anchors[i].address+j;u8 byte=*at;*at^=1;require(!install_campaign_history(),3);*at=byte;
        require(equal((void*)0x4ea5a0,anchors[0].bytes,7)&&equal((void*)0x4ea280,anchors[1].bytes,7),4);
    }
    require(install_campaign_history()&&history_enabled&&campaign_history_save_ready(),5);require(!install_campaign_history(),6);
    const u8 unwind[]={0x83,0xc4,8};copy((void*)0x4ea5a7,unwind,3);stub(0x4ea5aa,(void*)&save_engine);
    copy((void*)0x4ea287,unwind,3);stub(0x4ea28a,(void*)&load_engine);
    stub(0x4a0e80,(void*)&get_score);stub(0x557040,(void*)&push_load);stub(0x4cd0e0,(void*)&edit_text);stub(0x4aa800,(void*)&load_action);
    stub(0x552310,(void*)&original_key);stub(0x550130,(void*)&tooltip_engine);stub(0x597850,(void*)&allocate);stub(0x597870,(void*)&release_text);
    copy((void*)0x590bd0,add_body,sizeof(add_body));
    require(CreateDirectoryA("Save",0),7);require(CreateDirectoryA("Save\\__mnm_restart",0),8);
    require(CreateDirectoryA("Realms",0)&&CreateDirectoryA("Realms\\Celtic",0)&&CreateDirectoryA("CFG",0),9);
    write_text("Realms\\Celtic\\CelticScript1.CFG","[EVENT_1]\r\nValid=True\r\nItemGained=2\r\n[EVENT_2]\r\nValid=True\r\nItemGained=3\r\n[EVENT_3]\r\nValid=False\r\nItemGained=4\r\n");
    write_text("CFG\\mitt.cfg","[STRINGS]\r\nSTR_02=Tincal\r\nSTR_03=Mandrake\r\n");
    write_text("Realms\\Celtic\\CelticScript2.CFG","[EVENT_1]\r\nValid=True\r\nArtefact1=105\r\n[EVENT_2]\r\nValid=True\r\nDependentArtefact=103\r\n[EVENT_3]\r\nValid=False\r\nDeployedArtefact=117\r\n[EVENT_4]\r\nValid=True\r\nSpeechArtefact=121\r\n");
    require(history_ingredients(0,2)==((1u<<8)|(1u<<6))&&history_catalog_ready[0][1],45);
    map_state();put(wizard,1);put(wizard+8,0);put((void*)0x656620,1);win(0,1,3);put(wizard+0x58,0);
    require(history_save("__mnm_restart\\level",1)==1&&GetLastError()==333,10);
    campaign_history_capture((void*)0x6cbb78,1);HistoryResult* row=&history_results[0][0];require(row->cache_kind==1&&!row->known&&history_profile_set(),11);
    require(history_tooltip(realm,1)==17&&GetLastError()==555&&contains((char*)get(realm+0xa40),"Experience earned: not recorded")&&contains((char*)get(realm+0xa40),"Not yet owned: Tincal, Mandrake")&&!row->known&&!row->ingredients,12);
    win(100,1,7);require(history_award((void*)0x6e1000)==100&&GetLastError()==222,13);
    require(!history_award((void*)0x6e1000)&&row->best==100&&row->ingredients==4,14);
    require(history_tooltip(realm,1)==17&&contains((char*)get(realm+0xa40),"100 XP")&&contains((char*)get(realm+0xa40),"Mandrake")&&contains((char*)get(realm+0xa40),"Press R"),15);
    put(wizard+0x58,400);map_state();
    require(history_key(realm,123,0x100,'R',0x40000000u)==42&&keys==1&&!campaign_replay_active,16);
    SetLastError(666);require(!history_key(realm,123,0x100,'R',0)&&GetLastError()==666&&campaign_replay_active&&history_replay_stage==1&&pushes==1,17);
    require(!history_save("unrelated",1)&&!history_load("unrelated",0),18);
    run_load();require(history_replay_stage==2&&!get(wizard+0x58)&&history_inventory()==3,19);
    campaign_history_capture((void*)0x6cbb78,1);win(150,3,15);require(!history_award((void*)0x6e1000)&&history_replay_reward==50&&row->best==150&&row->ingredients==12,20);
    map_state();campaign_history_map(realm);require(history_replay_stage==3&&pushes==2,21);run_load();
    require(!campaign_replay_active&&get(wizard+0x58)==450&&history_inventory()==15&&GetLastError()==444,22);
    require(history_tooltip(realm,1)==17&&contains((char*)get(realm+0xa40),"All ingredients collected")&&contains((char*)get(realm+0xa40),"Wizard"),23);
    require(history_save("timeline",1)==1,24);u8 profile[32];copy(profile,history_profile,32);history_reset();
    require(history_load("timeline",0)==1&&row->best==150&&equal(profile,history_profile,32),25);
    /* Lower-scoring replay pays nothing, retaining campaign progress and best. */
    map_state();require(history_replay_request(realm,1),26);run_load();campaign_history_capture((void*)0x6cbb78,1);
    win(120,0,7);require(!history_award((void*)0x6e1000)&&!history_replay_reward&&row->best==150&&row->difficulty==3,27);
    map_state();campaign_history_map(realm);run_load();require(get(wizard+0x58)==450&&!campaign_replay_active,28);
    /* Abandoned attempt also pays nothing. */
    map_state();require(history_replay_request(realm,1),29);run_load();map_state();
    u8* main=(u8*)0x657ce0;put(main,0x5c63e4);put(main+4,3);put(main+8,1);
    put((void*)0x6f34e0,(u32)main);put((void*)0x6f349c,2);put((void*)0x6f34a8,(u32)main);
    campaign_history_map(main);run_load();require(get(wizard+0x58)==450&&!campaign_replay_active,30);
    /* Failed original Load retires intent but preserves the return save. */
    map_state();require(history_replay_request(realm,1),31);load_result=0;run_load();require(!campaign_replay_active&&history_io_error,32);load_result=1;
    require(history_load(history_recovery,0)==1&&get(wizard+0x58)==450&&row->best==150,33);
    /* Native resident history admission: refuse before dispatch; a return may
     * retry on the next ordinary tick without losing its captured reward. */
    typedef u32 (WIN *PanelControl)(u32);
    void* renderer=LoadLibraryA("MnmRender.dll");require(renderer!=0,38);
    PanelControl panel=(PanelControl)GetProcAddress(renderer,"HistoryPanelControl");require(panel!=0,39);
    panel(0);map_state();u32 previous_pushes=pushes;SetLastError(888);
    require(history_key(realm,123,0x100,'R',0)==42&&GetLastError()==888&&!campaign_replay_active&&pushes==previous_pushes,40);
    require(panel(1)==1,41);require(history_replay_request(realm,1),42);run_load();
    map_state();panel(0);campaign_history_map(realm);require(history_replay_stage==2&&campaign_replay_active&&pushes==previous_pushes+1,43);
    panel(1);campaign_history_map(realm);run_load();require(get(wizard+0x58)==450&&!campaign_replay_active&&panel(1)==4,44);
    /* A sidecar is never accepted for changed original save bytes. */
    write_text("Save\\timeline.sav","different original save bytes");history_restore("timeline");require(!row->known&&history_io_error,34);
    /* Invalid wire records do not partially mutate an accepted ledger. */
    u8 hash[32];for(u32 i=0;i<32;++i)hash[i]=1;static u8 encoded[HISTORY_BYTES];history_reset();copy(history_profile,hash,32);
    history_improvement(row,7,2,4);history_encode(encoded,hash);require(history_decode(encoded,hash),35);
    put(encoded+96+16,1);require(!history_decode(encoded,hash)&&row->best==7,36);put(encoded+96+16,0);
    put(encoded+96+8,4);require(!history_decode(encoded,hash)&&row->difficulty==2,37);
    /* Realm-travel policy only: real original serializers are exercised by
     * the separate original-engine physical-key round-trip fixture. */
    require(!travel_enabled,46);travel_enabled=1;campaign_travel_new();map_state();copy(history_profile,hash,32);
    travel_reached=1;travel_reopened=1;copy(travel_snapshots[0],hash,32);u8 metadata[TRAVEL_BYTES];travel_encode(metadata,hash);
    require(travel_decode(metadata,hash)&&travel_reached==1&&travel_reopened==1&&equal(travel_snapshots[0],hash,32),47);
    metadata[16]^=1;require(!travel_decode(metadata,hash)&&travel_reached==1,48);metadata[16]^=1;
    metadata[48]^=1;require(!travel_decode(metadata,hash),49);metadata[48]^=1;
    metadata[88]=1;require(!travel_decode(metadata,hash),50);metadata[88]=0;
    metadata[160]=1;require(!travel_decode(metadata,hash),51);metadata[160]=0;
    put(metadata+84,4);require(!travel_decode(metadata,hash),67);put(metadata+84,1);
    put(metadata+80,3);require(!travel_decode(metadata,hash)&&travel_reached==1,52);put(metadata+80,1);
    write_text("Save\\timeline.sav.mnt.tmp","interrupted temporary metadata");
    require(campaign_travel_store("timeline"),53);campaign_travel_restore("timeline");require(!travel_error&&travel_reached==1,54);
    write_text("Save\\timeline.sav","changed original input after travel metadata");campaign_travel_restore("timeline");require(travel_error,55);
    write_text("Save\\legacy-travel.sav","legacy original input without a companion");copy(realm+0xa49,"Greek",6);campaign_travel_restore("legacy-travel");
    require(!travel_error&&travel_reached==1&&!travel_nonzero(travel_snapshots[0]),56);
    map_state();travel_reached=1;previous_pushes=pushes;
    require(!travel_request(realm,2)&&!campaign_travel_key(realm,0x100,0x22,0x40000000u)&&pushes==previous_pushes,57);
    campaign_travel_phase=1;require(!travel_request(realm,1)&&!history_replay_request(realm,1)&&!history_save("blocked",1)&&!history_load("blocked",0),58);campaign_travel_phase=0;
    put(realm+0xb49,1);require(!travel_request(realm,1),59);put(realm+0xb49,0);
    panel(0);require(!travel_request(realm,1)&&!campaign_travel_phase&&pushes==previous_pushes,60);panel(1);
    travel_enabled=0;
    for(u32 i=0;i<sizeof(travel_anchors)/sizeof(travel_anchors[0]);++i)
        copy((void*)travel_anchors[i].address,travel_anchors[i].bytes,travel_anchors[i].size);
    for(u32 i=0;i<sizeof(travel_anchors)/sizeof(travel_anchors[0]);++i)for(u32 n=0;n<travel_anchors[i].size;++n){
        u8* p=(u8*)travel_anchors[i].address;p[n]^=1;
        require(!campaign_travel_install()&&!travel_enabled,61);
        for(u32 gate=9;gate<13;++gate)for(u32 j=0;j<travel_anchors[gate].size;++j)
            require(((u8*)travel_anchors[gate].address)[j]==(u8)(travel_anchors[gate].bytes[j]^((i==gate&&n==j)?1:0)),62);
        p[n]^=1;
    }
    require(campaign_travel_install()&&travel_enabled&&*(u8*)0x55181f==0xe9&&get((void*)0x551820)+0x551824==(u32)&travel_encounter_gate,63);
    require(!campaign_travel_install(),64);
    /* Returning to a legacy Celtic start has no owned territory. Grant only
     * access to the current first mission, never ownership or remote access. */
    campaign_travel_new();map_state();travel_reopened=1;travel_reached=1;
    put((void*)0x65ae1d,1);put((void*)0x659f51,0);
    for(u32 id=1;id<=19;++id)put((void*)(0x65b1d9+id*4),1);
    require(travel_start_available(realm),68);
    put((void*)0x65b1e1,0);require(!travel_start_available(realm),69);put((void*)0x65b1e1,1);
    travel_reopened=0;require(!travel_start_available(realm),70);travel_reopened=1;
    campaign_replay_active=1;require(!travel_start_available(realm),71);campaign_replay_active=0;
    campaign_travel_phase=1;require(!travel_start_available(realm),72);campaign_travel_phase=0;
    put((void*)0x65ae1d,2);require(!travel_start_available(realm),73);put((void*)0x65ae1d,1);
    copy(realm+0xa49,"Greek",6);require(!travel_start_available(realm),74);copy(realm+0xa49,"Celtic",7);
    put(realm+0xa44,1);require(!travel_start_available(realm),75);put(realm+0xa44,0);
    /* Enter the installed mid-function gates with modeled original frames.
     * Continuations check every GPR, EFLAGS and exact ESP, across all modes. */
    const u32 entries[]={0x55072d,0x5512ed,0x551ace},returns[]={0x550733,0x5512f2,0x551ad3};
    for(u32 gate=0;gate<3;++gate)stub(returns[gate],(void*)&travel_start_probe_return);
    for(u32 gate=0;gate<3;++gate)for(u32 enabled=0;enabled<2;++enabled)for(u32 mode=0;mode<2;++mode)for(u32 region=1;region<=19;++region)for(u32 f=0;f<128;++f){
        const u32 bits[]={0,2,4,6,7,10,11};start_probe_flags=0x202;
        for(u32 i=0;i<7;++i)if(f&(1u<<i))start_probe_flags|=1u<<bits[i];
        travel_start_region=enabled;put((void*)0x6e0080,mode);start_probe_entry=entries[gate];start_probe_region=region;
        travel_start_probe();u32 value=mode||(enabled&&region==1);
        require(start_probe_observed[0]==(gate?value:0x10203040)&&start_probe_observed[1]==(gate?0x20304050:value),76);
        require(start_probe_observed[2]==0x30405060&&start_probe_observed[3]==0x40506070&&start_probe_observed[4]==0x50607080&&
                start_probe_observed[5]==0x60708090&&start_probe_observed[6]==region&&start_probe_observed[7]==start_probe_stack,77);
        require((start_probe_observed[8]&0xcd5)==(start_probe_flags&0xcd5)&&get((void*)0x6e0080)==mode,78);
    }
    /* The mid-function gate is entered only by original Realm code, covered
     * in the live fixture; it is not a callable C function/ABI. */
    ExitProcess(0);
}
