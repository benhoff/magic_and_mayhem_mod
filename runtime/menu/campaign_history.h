/* Live campaign enhancement for No-CD 40209ca7. Original serializers, mission
 * starts and menu transitions remain the only world restoration mechanism. */
#include "campaign_history_io.h"
typedef u32 (__attribute__((fastcall)) *HistoryNamedFn)(const char*,u32);
typedef u32 (THIS *HistoryKeyFn)(void*,u32,u32,u32,u32);
static HistoryNamedFn history_save_original,history_load_original;
static u32 history_attempt_realm,history_attempt_region;
static int history_attempt_awarded;
static u32 history_attempt_items,history_attempt_catalog;
static u32 history_catalog[3][19],history_catalog_ready[3][19];
static char history_item_names[21][96];
static int history_names_ready;
static char history_recovery[190],history_pending_stem[190];
static u8 history_recovery_hash[32],history_pending_hash[32];
static u32 history_replay_stage,history_replay_reward,history_replay_items,history_replay_kind;
static void campaign_history_load_result(u32);
static int campaign_travel_install(void);
static int campaign_travel_store(const char*);
static void campaign_travel_restore(const char*);
static void campaign_travel_new(void);
static void campaign_travel_map(void*);
static void campaign_travel_load_tick(void*);
static void campaign_travel_load_result(u32);
static int campaign_travel_load_admit(const char*);
static int campaign_travel_key(void*,u32,u32,u32);
static void campaign_travel_tooltip(char*,u32);
static u32 campaign_travel_phase;
static const char* history_realms[3]={"Celtic","Greek","Medieval"};
static u32 history_realm(void){
    u8* realm=(u8*)0x659408;
    if(!readable(realm,0x1e25)||get(realm)!=0x5c6a60)return 3;
    for(u32 r=0;r<3;++r)if(equal(realm+0xa49,history_realms[r],history_length(history_realms[r],16)+1))return r;
    return 3;
}
static u8* history_player(void){
    if(!readable((void*)0x65b250,80*0x93a))return 0;
    for(u32 i=0;i<80;++i){u8* w=(u8*)0x65b250+i*0x93a;if(get(w)&&!get(w+8))return w;}return 0;
}
static u32 history_inventory(void){
    u8* p=history_player();u32 mask=0;if(!p)return 0;
    for(u32 i=0;i<25;++i){u32 id=get(p+0x8c+i*4);if(id<21)mask|=1u<<id;}return mask;
}
static u32 history_ingredients(u32 realm,u32 region){
    if(realm>=3||!region||region>19)return 0;
    if(history_catalog_ready[realm][region-1])return history_catalog[realm][region-1];
    char file[190],number[11],section[24],valid[8];copy(file,".\\Realms\\",10);
    history_number(number,region);history_append(file,sizeof(file),history_realms[realm]);history_append(file,sizeof(file),"\\");
    history_append(file,sizeof(file),history_realms[realm]);history_append(file,sizeof(file),"Script");history_append(file,sizeof(file),number);history_append(file,sizeof(file),".CFG");
    HANDLE test=CreateFileA(file,0x80000000,1,0,3,0x80,0);if(test==(HANDLE)-1)return 0;CloseHandle(test);
    u32 mask=0;
    static const char* artefact_keys[]={"DeployedArtefact","CharactersArtefact","DependentArtefact","SpeechArtefact",
        "Artefact1","Artefact2","Artefact3","Artefact4","Artefact5","Artefact6","Artefact7","Artefact8","Artefact9","Artefact10"};
    for(u32 i=1;i<=512;++i){copy(section,"EVENT_",7);history_number(number,i);history_append(section,sizeof(section),number);
        GetPrivateProfileStringA(section,"Valid","False",valid,sizeof(valid),file);
        if(valid[0]!='T'&&valid[0]!='t'&&valid[0]!='1')continue;
        u32 item=GetPrivateProfileIntA(section,"ItemGained",-1,file);if(item<21)mask|=1u<<item;
        /* The installed scripts also identify ingredients carried by NPCs or
         * referenced by pickup/dialogue conditions. Artefact97 maps to item0.
         * These are checklist locations, not proof of a historical pickup. */
        for(u32 k=0;k<sizeof(artefact_keys)/sizeof(artefact_keys[0]);++k){
            u32 type=GetPrivateProfileIntA(section,artefact_keys[k],-1,file);
            if(type>=97&&type<118)mask|=1u<<(type-97);
        }
    }
    history_catalog_ready[realm][region-1]=1;history_catalog[realm][region-1]=mask;return mask;
}
static void history_names(void){
    if(history_names_ready)return;history_names_ready=1;
    for(u32 i=0;i<21;++i){char key[8]="STR_00";key[4]=(char)('0'+i/10);key[5]=(char)('0'+i%10);
        GetPrivateProfileStringA("STRINGS",key,"Ingredient",history_item_names[i],96,".\\CFG\\mitt.cfg");
        for(u32 j=0;j<95&&history_item_names[i][j];++j)if((u8)history_item_names[i][j]<32)history_item_names[i][j]='?';
    }
}
static int history_map_ready(void* object,int overlays){
    u8* p=object;
    return history_enabled&&!menu_retired&&p==(u8*)0x659408&&readable(p,0x1e25)&&get(p)==0x5c6a60&&get(p+4)==4&&get(p+8)<=1&&!p[0xc]&&
        get((void*)0x6f34e0)==(u32)p&&get((void*)0x6f349c)==3&&get((void*)0x689920)==5&&!get((void*)0x68991c)&&
        !get((void*)0x6c54dc)&&!get((void*)0x6e0080)&&!get(p+0xa2b)&&!get(p+0xa37)&&!p[0xa48]&&
        (overlays||!get(p+0xa44))&&get(p+0x12)==(u32)(p+0xa49)&&get(p+0x823)&&get(p+0x823)<=19&&history_realm()<3;
}
static u32 __attribute__((fastcall)) history_save(const char* stem,u32 overwrite){
    if(campaign_travel_phase&&!history_internal)return 0;
    if(campaign_replay_active&&!history_internal&&!history_same(stem,"__mnm_restart\\level"))return 0;
    u32 result=history_save_original(stem,overwrite),error=GetLastError();
    if(result==1&&history_enabled)history_io_error=!history_store(stem)||!campaign_travel_store(stem);
    SetLastError(error);return result;
}
static int campaign_history_save_ready(void){
    return history_enabled&&*(u8*)0x4ea5a0==0xe9&&get((void*)0x4ea5a1)+0x4ea5a5==(u32)&history_save;
}
static u32 __attribute__((fastcall)) history_load(const char* stem,u32 unused){
    int travel=campaign_travel_phase==3;
    if(campaign_travel_phase&&!travel)return 0;
    if(travel&&!campaign_travel_load_admit(stem)){campaign_travel_load_result(0);return 0;}
    int pending=campaign_replay_active&&(history_replay_stage==4||history_replay_stage==6)&&history_same(stem,history_pending_stem);
    if(campaign_replay_active&&!history_internal&&!pending&&!history_same(stem,"__mnm_restart\\level"))return 0;
    if(pending){char path[256];u8 hash[32];if(!history_path(path,stem,".sav")||!history_hash_file(path,hash,0)||!equal(hash,history_pending_hash,32)){campaign_history_load_result(0);return 0;}}
    u32 result=history_load_original(stem,unused),error=GetLastError();
    if(result==1&&history_enabled&&!campaign_replay_active&&!travel){history_restore(stem);campaign_travel_restore(stem);}
    if(pending)campaign_history_load_result(result);
    if(travel)campaign_travel_load_result(result);
    if(result==1)history_attempt_awarded=0;
    SetLastError(error);return result;
}
static void campaign_history_new(void){if(history_enabled){history_reset();campaign_travel_new();history_attempt_region=0;history_attempt_awarded=0;}}
static void campaign_history_scan(void* object){
    if(!history_enabled||object!=(void*)0x6cbb78||history_attempt_realm>=3||!history_attempt_region||history_attempt_region>19||
       get((void*)0x68991c)||get((void*)0x689920)!=5||!readable((void*)0x6e9218,42*24))return;
    /* Original victory transfer 46a150 walks these 42 six-word artefact
     * records. Types 97..117 become inventory IDs 0..20. Include deployed
     * ingredients as well as later scripted ItemGained awards. */
    for(u32 i=0;i<42;++i){u32 type=get((u8*)0x6e9218+i*24);if(type>=97&&type<118)history_attempt_items|=1u<<(type-97);}
    history_attempt_items|=history_ingredients(history_attempt_realm,history_attempt_region);
    history_attempt_catalog=history_catalog_ready[history_attempt_realm][history_attempt_region-1];
}
static void campaign_history_capture(void* object,int kind){
    if(!history_enabled||object!=(void*)0x6cbb78)return;
    history_attempt_realm=history_realm();history_attempt_region=get((void*)0x656620);history_attempt_awarded=0;
    history_attempt_items=history_attempt_catalog=0;campaign_history_scan(object);
    if(campaign_replay_active||history_attempt_realm>=3||!history_attempt_region||history_attempt_region>19)return;
    HistoryResult* row=&history_results[history_attempt_realm][history_attempt_region-1];
    if(row->cache_kind)return;
    char source[256],stem[190],destination[256],directory[256],hex[65];u8 hash[32],copied[32];u32 size=0;
    if(!history_path(source,"__mnm_restart\\level",".sav")||!history_hash_file(source,hash,&size))return;
    if(!history_profile_set())copy(history_profile,hash,32);
    CreateDirectoryA("Save\\__mnm_campaign",0);history_hex(hex,history_profile,32);copy(directory,"Save\\__mnm_campaign\\",21);history_append(directory,sizeof(directory),hex);CreateDirectoryA(directory,0);
    if(!history_cache_stem(stem,history_attempt_realm,history_attempt_region)||!history_path(destination,stem,".sav"))return;
    int created=CopyFileA(source,destination,1);
    if(history_hash_file(destination,copied,0)&&equal(hash,copied,32)){
        row->cache_kind=(u32)kind;row->cache_size=size;copy(row->cache_hash,hash,32);
    }else if(created)DeleteFileA(destination);
}
static u32 THIS history_award(void* score){
    u32 value=((TickFn)0x4a0e80)(score),error=GetLastError();
    if(!history_enabled||get((void*)0x689920)!=5||get((void*)0x68991c)||!*(u8*)(0x6cbb78+0x100a4)||
       history_attempt_realm>=3||!history_attempt_region||history_attempt_region>19||value>HISTORY_LIMIT||get((void*)0x689924)>3){SetLastError(error);return value;}
    if(history_attempt_awarded){SetLastError(error);return 0;}history_attempt_awarded=1;
    campaign_history_scan((void*)0x6cbb78);u32 catalog=history_attempt_items;
    u32 ingredients=history_inventory()&catalog;
    HistoryResult* row=&history_results[history_attempt_realm][history_attempt_region-1];
    if(history_attempt_catalog){row->available|=catalog;row->catalog_known=1;}
    u32 reward=history_improvement(row,value,get((void*)0x689924),ingredients);
    if(campaign_replay_active){history_replay_reward=reward;history_replay_items=ingredients;reward=0;}
    SetLastError(error);return reward;
}
static int history_recovery_name(void){
    for(u32 i=1;i<=100;++i){char number[11],path[256],sidecar[256];history_number(number,i);copy(history_recovery,"Replay recovery ",17);history_append(history_recovery,sizeof(history_recovery),number);
        if(!history_path(path,history_recovery,".sav")||!history_path(sidecar,history_recovery,".sav.mnm"))return 0;
        HANDLE f=CreateFileA(path,0x80000000,1,0,3,0x80,0);
        if(f==(HANDLE)-1){u32 error=GetLastError();if(error==2||error==3)return 1;return 0;}CloseHandle(f);
        u8 header[96],hash[32];u32 done=0;f=CreateFileA(sidecar,0x80000000,1,0,3,0x80,0);if(f==(HANDLE)-1)continue;
        int ok=ReadFile(f,header,sizeof(header),&done,0)&&done==sizeof(header);CloseHandle(f);
        if(ok&&equal(header,"MNMCMP01",8)&&get(header+80)==1&&equal(header+48,history_profile,32)&&history_hash_file(path,hash,0)&&equal(hash,header+16,32))return 1;
    }return 0;
}
static int history_replay_request(void* object,u32 region){
    if(campaign_replay_active||campaign_travel_phase||!history_map_ready(object,0)||!region||region>get((u8*)object+0x823))return 0;
    u32 realm=history_realm();HistoryResult* row=&history_results[realm][region-1];u8 hash[32];char path[256];
    if(!row->known||!row->cache_kind||!history_cache_stem(history_pending_stem,realm,region)||!history_path(path,history_pending_stem,".sav")||
       !history_hash_file(path,hash,0)||!equal(hash,row->cache_hash,32)||!history_recovery_name())return 0;
    history_internal=1;history_recovery_save=1;u32 saved=history_save(history_recovery,1);history_recovery_save=0;history_internal=0;
    if(saved!=1||history_io_error||!history_path(path,history_recovery,".sav")||!history_hash_file(path,history_recovery_hash,0))return 0;
    if(!mini_prepare_native_panel(1))return 0;
    history_replay_reward=history_replay_items=0;history_replay_kind=row->cache_kind;
    copy(history_pending_hash,row->cache_hash,32);
    campaign_replay_active=1;history_replay_stage=1;
    ((TickFn)0x557040)((void*)0x6de4e8);record(37,object,region,1);return 1;
}
static void campaign_history_map(void* object){
    campaign_travel_map(object);
    if(!campaign_replay_active||history_replay_stage!=2)return;
    u8* p=object;
    int main=p==(u8*)0x657ce0&&readable(p,0x47)&&get(p)==0x5c63e4&&get(p+4)==3&&get(p+8)==1&&!p[0xc]&&!get(p+0x33)&&!get(p+0x43)&&!get(p+0x3b)&&
        get((void*)0x6f34e0)==(u32)p&&get((void*)0x6f349c)==2&&get((void*)0x6f34a8)==(u32)p&&!get((void*)0x6c54dc)&&!get((void*)0x68991c);
    if(!main&&!history_map_ready(object,1))return;
    if(!mini_prepare_native_panel(1))return;
    char path[256];u8 hash[32];if(!history_path(path,history_recovery,".sav")||!history_hash_file(path,hash,0)||!equal(hash,history_recovery_hash,32)){campaign_history_load_result(0);history_io_error=1;campaign_replay_active=0;history_replay_stage=0;return;}
    copy(history_pending_stem,history_recovery,history_length(history_recovery,190)+1);history_replay_stage=3;
    copy(history_pending_hash,history_recovery_hash,32);
    ((TickFn)0x557040)((void*)0x6de4e8);record(38,object,history_replay_reward,history_replay_items);
}
static void campaign_history_load_tick(void* object){
    campaign_travel_load_tick(object);
    if(!campaign_replay_active||(history_replay_stage!=1&&history_replay_stage!=3))return;
    u8* p=object;
    u32 depth=get((void*)0x6f349c);
    int parent=(depth==4&&get((void*)0x6f34b0)==(u32)p&&get((void*)0x6f34ac)==0x659408)||
        (history_replay_stage==3&&depth==3&&get((void*)0x6f34ac)==(u32)p&&get((void*)0x6f34a8)==0x657ce0);
    if(p!=(u8*)0x6de4e8||!readable(p,0x69)||get(p)!=0x5c64c4||get(p+4)!=12||get(p+8)!=1||p[0xc]||get(p+0x33)||get(p+0x43)||get(p+0x3b)||p[0x64]||
       get((void*)0x6f34e0)!=(u32)p||!parent||get((void*)0x68991c))return;
    u8* edit=(u8*)get(p+0x4f);if(!readable(edit,0x64)||get(edit)!=0x5c6ca0||!readable((void*)get(edit+0x45),256))return;
    ((ActionFn)0x4cd0e0)(edit,(u32)history_pending_stem);
    if(history_replay_stage==1&&history_replay_kind==2){campaign_restart_rebuild=1;campaign_replay_new_parent=1;}
    history_internal=1;((ActionFn)0x4aa800)(object,0);history_internal=0;
    /* The actual deferred named loader runs later in this same original tick. */
    history_replay_stage+=3;
}
static void campaign_history_load_result(u32 result){
    if(!campaign_replay_active||(history_replay_stage!=4&&history_replay_stage!=6))return;
    if(result!=1){campaign_restart_rebuild=0;campaign_replay_new_parent=0;history_io_error=1;history_replay_stage=0;campaign_replay_active=0;return;}
    if(history_replay_stage==4){history_replay_stage=2;return;}
    u8* p=history_player();
    if(!p||get(p+0x58)>HISTORY_LIMIT||history_replay_reward>HISTORY_LIMIT-get(p+0x58)){history_io_error=1;campaign_replay_active=0;history_replay_stage=0;return;}
    put(p+0x58,get(p+0x58)+history_replay_reward);
    for(u32 i=0;i<21;++i)if(history_replay_items&(1u<<i))((ActionFn)0x590bd0)(p,i);
    campaign_replay_active=0;history_replay_stage=0;history_replay_reward=history_replay_items=0;
    /* Leave a recoverable, original-format autosave including the new ledger. */
    history_internal=1;history_recovery_save=1;history_save(history_recovery,1);history_recovery_save=0;history_internal=0;
    record(39,(void*)0x659408,get(p+0x58),1);
}
static u32 THIS history_key(void* object,u32 window,u32 message,u32 key,u32 flags){
    u32 error=GetLastError();int accepted=campaign_travel_key(object,message,key,flags)||
        (message==0x100&&key=='R'&&!(flags&0x40000000u)&&history_replay_request(object,get((void*)0x6f2d38)));
    SetLastError(error);if(accepted)return 0;
    return ((HistoryKeyFn)0x552310)(object,window,message,key,flags);
}
static void history_item_list(char* text,u32 size,u32 mask){
    history_names();int first=1;
    for(u32 i=0;i<21;++i)if(mask&(1u<<i)){
        if(!first)history_append(text,size,", ");history_append(text,size,history_item_names[i]);first=0;
    }
}
static u32 THIS history_tooltip(void* object,u32 region){
    u32 result=((ActionFn)0x550130)(object,region),error=GetLastError();u32 realm=history_realm();u8* p=object;
    if(!history_enabled||realm>=3||!region||region>19||object!=(void*)0x659408){SetLastError(error);return result;}
    char text[2048],number[11];char* original=(char*)get(p+0xa40);
    if(!readable(original,256)){SetLastError(error);return result;}
    u32 length=history_length(original,256);if(length==256){SetLastError(error);return result;}copy(text,original,length+1);
    HistoryResult* row=&history_results[realm][region-1];
    if(row->known){history_append(text,sizeof(text),"\nBest experience: ");history_number(number,row->best);history_append(text,sizeof(text),number);history_append(text,sizeof(text)," XP");
        static const char* levels[4]={"Initiate","Apprentice","Adept","Wizard"};history_append(text,sizeof(text),"\nCompleted on: ");history_append(text,sizeof(text),levels[row->difficulty]);}
    else history_append(text,sizeof(text),"\nExperience earned: not recorded");
    u32 mask=row->available;
    if(!row->known){
        u32 listed=history_ingredients(realm,region),owned=history_inventory();
        if(!history_catalog_ready[realm][region-1])history_append(text,sizeof(text),"\nIngredient checklist unavailable");
        else if(!listed)history_append(text,sizeof(text),"\nNo ingredients listed for this map");
        else{
            history_append(text,sizeof(text),"\nIngredient checklist (current inventory)");
            if(listed&owned){history_append(text,sizeof(text),"\nAlready owned: ");history_item_list(text,sizeof(text),listed&owned);}
            if(listed&~owned){history_append(text,sizeof(text),"\nNot yet owned: ");history_item_list(text,sizeof(text),listed&~owned);}
            else history_append(text,sizeof(text),"\nAll listed ingredients already owned");
        }
    }
    else if(!row->catalog_known)history_append(text,sizeof(text),"\nIngredients: history not recorded");
    else if(!mask)history_append(text,sizeof(text),"\nNo ingredients on this map");
    else if(!(mask&~row->ingredients))history_append(text,sizeof(text),"\nAll ingredients collected");
    else{history_append(text,sizeof(text),"\nMissing ingredients: ");history_item_list(text,sizeof(text),mask&~row->ingredients);}
    if(row->known&&row->cache_kind)history_append(text,sizeof(text),"\nPress R to replay. Only XP improvements are awarded.");
    else history_append(text,sizeof(text),"\nReplay unavailable: no recorded mission start");
    campaign_travel_tooltip(text,sizeof(text));
    if(history_io_error)history_append(text,sizeof(text),"\nCampaign history could not be saved or restored.");
    length=history_length(text,sizeof(text));typedef void* (*Allocate)(u32);typedef void (*Release)(void*);
    char* replacement=((Allocate)0x597850)(length+1);if(replacement){copy(replacement,text,length+1);put(p+0xa40,(u32)replacement);((Release)0x597870)(original);}
    SetLastError(error);return result;
}
static int install_campaign_history(void){
    if(!campaign_restart_enabled)return 1;
    const u8 save[]={0x6a,0xff,0x68,0x5b,0x22,0x5c,0},load[]={0x6a,0xff,0x68,0x3b,0x22,0x5c,0};
    const u8 tooltip[]={0xe8,0xdb,0xe6,0xff,0xff},award[]={0xe8,0x7b,0x5b,3,0};
    const u8 add[]={0x53,0x8b,0x5c,0x24,8,0x56,0x57,0x33,0xc0};
    static const struct {u32 address;u8 bytes[8];} dependencies[]={
        {0x550130,{0x53,0x8b,0xd9,0x56,0x57,0x8b,0x83,0x40}},
        {0x597850,{0x8b,0x44,0x24,4,0x6a,0,0x6a,0}},
        {0x597870,{0x8b,0x44,0x24,4,0x85,0xc0,0x74,6}},
        {0x557040,{0xa1,0x9c,0x34,0x6f,0,0x83,0xec,0x1c}},
        {0x552310,{0x8b,0x44,0x24,8,0x56,0x57,0x2d,0}},
        {0x4a0e80,{0x8b,0x51,4,0x33,0xc0,0x85,0xd2,0x7e}}
    };
    u32 sites[5]={0x4ea5a0,0x4ea280,0x551a50,0x46b300,0x5c6a74},sizes[5]={7,7,5,5,4},old[5],acquired=0,unused;
    for(u32 i=0;i<sizeof(dependencies)/sizeof(dependencies[0]);++i)
        if(!readable((void*)dependencies[i].address,8)||!equal((void*)dependencies[i].address,dependencies[i].bytes,8))return 0;
    if(!readable((void*)sites[0],7)||!equal((void*)sites[0],save,7)||!readable((void*)sites[1],7)||!equal((void*)sites[1],load,7)||
       !readable((void*)sites[2],5)||!equal((void*)sites[2],tooltip,5)||!readable((void*)sites[3],5)||!equal((void*)sites[3],award,5)||
       !readable((void*)sites[4],4)||get((void*)sites[4])!=0x552310||!readable((void*)0x590bd0,sizeof(add))||!equal((void*)0x590bd0,add,sizeof(add))||!history_hash_init())return 0;
    history_save_original=(HistoryNamedFn)trampoline(sites[0],7,0);history_load_original=(HistoryNamedFn)trampoline(sites[1],7,0);
    if(!history_save_original||!history_load_original)return 0;
    for(;acquired<5;++acquired)if(!VirtualProtect((void*)sites[acquired],sizes[acquired],0x40,old+acquired))break;
    if(acquired==5){jump(sites[0],(u32)&history_save,7);jump(sites[1],(u32)&history_load,7);put((void*)(sites[2]+1),(u32)&history_tooltip-sites[2]-5);put((void*)(sites[3]+1),(u32)&history_award-sites[3]-5);put((void*)sites[4],(u32)&history_key);history_enabled=1;FlushInstructionCache(GetCurrentProcess(),0,0);}
    while(acquired){--acquired;VirtualProtect((void*)sites[acquired],sizes[acquired],old[acquired],&unused);}
    if(history_enabled)campaign_travel_install();return history_enabled;
}
#include "campaign_travel.h"
