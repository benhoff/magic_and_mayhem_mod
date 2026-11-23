/* Intentional native campaign travel policy. Original Save/Load and wizard/
 * controller serializers own allocations. No live pointers are persisted. */
enum { TRAVEL_BYTES=192 };
static int travel_enabled,travel_error,travel_rollback,travel_seen_load;
static u32 travel_reached,travel_reopened,travel_target,travel_natural;
static u32 travel_yield_tick;
static u8 travel_snapshots[3][32],travel_transfer_hash[32],travel_pending_hash[32];
static u8 travel_globals[24],travel_counters[8];
static u32 travel_character_icon;
static u8 travel_character_name[16];
static char travel_pending[190],travel_recovery[190];
static volatile u32 __attribute__((used)) travel_hold_encounter;
static volatile u32 __attribute__((used)) travel_start_region;
/* These three read gates affect only the first region's flag, hover and click
 * eligibility. The real campaign mode and ownership never change. */
static void __attribute__((naked)) travel_start_flag_gate(void){
    __asm__ volatile("pushfl\nmovl 0x6e0080, %ecx\n"
                     "cmpl $0, _travel_start_region\nje 1f\n"
                     "cmpl $0, 0x1c(%esp)\njne 1f\nmovl $1, %ecx\n"
                     "1: popfl\npushl $0x550733\nret\n");
}
static void __attribute__((naked)) travel_start_hover_gate(void){
    __asm__ volatile("pushfl\nmovl 0x6e0080, %eax\n"
                     "cmpl $0, _travel_start_region\nje 1f\n"
                     "cmpl $1, %edi\njne 1f\nmovl $1, %eax\n"
                     "1: popfl\npushl $0x5512f2\nret\n");
}
static void __attribute__((naked)) travel_start_click_gate(void){
    __asm__ volatile("pushfl\nmovl 0x6e0080, %eax\n"
                     "cmpl $0, _travel_start_region\nje 1f\n"
                     "cmpl $1, %edi\njne 1f\nmovl $1, %eax\n"
                     "1: popfl\npushl $0x551ad3\nret\n");
}
/* Seven admitted bytes replace only the movement-state read immediately
 * before the original automatic-encounter predicate. The original test/branch
 * still runs. No serialized movement/ownership field is changed. */
static void __attribute__((naked)) travel_encounter_gate(void){
    __asm__ volatile("movl 0x65a065(,%ecx,4), %edx\n"
                     "cmpl $0, _travel_hold_encounter\n"
                     "je 1f\n"
                     "movl $1, %edx\n"
                     "1: pushl $0x551826\nret\n");
}
static const char travel_transfer_file[]="Save\\__mnm_travel.tmp";
typedef void* (*TravelOpen)(const char*,const char*);
typedef int (*TravelClose)(void*);
static int travel_nonzero(const u8* hash){for(u32 i=0;i<32;++i)if(hash[i])return 1;return 0;}
static int travel_namespace(char* directory){
    char hex[65];if(!history_profile_set())return 0;
    CreateDirectoryA("Save\\__mnm_campaign",0);history_hex(hex,history_profile,32);
    copy(directory,"Save\\__mnm_campaign\\",21);history_append(directory,256,hex);
    return CreateDirectoryA(directory,0)||GetLastError()==183;
}
static int travel_snapshot_stem(char* stem,const u8* hash){
    char profile[65],digest[65];if(!history_profile_set()||!travel_nonzero(hash))return 0;
    history_hex(profile,history_profile,32);history_hex(digest,hash,32);
    copy(stem,"__mnm_campaign\\",16);return history_append(stem,190,profile)&&history_append(stem,190,"\\T-")&&history_append(stem,190,digest);
}
static void travel_encode(u8* data,const u8* hash){
    for(u32 i=0;i<TRAVEL_BYTES;++i)((volatile u8*)data)[i]=0;
    copy(data,"MNMTRV01",8);put(data+8,1);put(data+12,0x40209ca7);copy(data+16,hash,32);copy(data+48,history_profile,32);
    put(data+80,travel_reached);put(data+84,travel_reopened);
    for(u32 i=0;i<3;++i)copy(data+96+i*32,travel_snapshots[i],32);
}
static int travel_decode(const u8* data,const u8* hash){
    if(!equal(data,"MNMTRV01",8)||get(data+8)!=1||get(data+12)!=0x40209ca7||!equal(data+16,hash,32)||
       !equal(data+48,history_profile,32)||get(data+80)>2||(get(data+84)&~((1u<<(get(data+80)+1))-1u)))return 0;
    for(u32 i=88;i<96;++i)if(data[i])return 0;
    for(u32 i=get(data+80)+1;i<3;++i)if(travel_nonzero(data+96+i*32))return 0;
    travel_reached=get(data+80);travel_reopened=get(data+84);copy(travel_snapshots,data+96,96);return 1;
}
static void campaign_travel_new(void){
    campaign_travel_phase=0;travel_error=travel_rollback=travel_seen_load=0;travel_reached=travel_reopened=travel_natural=0;
    travel_hold_encounter=0;travel_start_region=0;travel_yield_tick=0;
    for(u32 i=0;i<sizeof(travel_snapshots);++i)((volatile u8*)travel_snapshots)[i]=0;
}
static int campaign_travel_store(const char* stem){
    if(!travel_enabled)return 1;
    u32 realm=history_realm();if(!campaign_replay_active&&realm<3&&realm>travel_reached)travel_reached=realm;
    char save[256],name[256],temp[256];u8 hash[32],data[TRAVEL_BYTES];
    if(!history_path(save,stem,".sav")||!history_path(name,stem,".sav.mnt")||!history_hash_file(save,hash,0))return 0;
    travel_encode(data,hash);copy(temp,name,history_length(name,256)+1);if(!history_append(temp,256,".tmp"))return 0;
    HANDLE f=CreateFileA(temp,0x40000000,0,0,2,0x80,0);if(f==(HANDLE)-1)return 0;
    u32 wrote=0;int ok=WriteFile(f,data,sizeof(data),&wrote,0)&&wrote==sizeof(data);CloseHandle(f);
    if(ok)ok=MoveFileExA(temp,name,1|8);if(!ok)DeleteFileA(temp);return ok;
}
static void campaign_travel_restore(const char* stem){
    campaign_travel_new();if(!travel_enabled)return;
    u32 realm=history_realm();if(realm<3)travel_reached=realm;
    char save[256],name[256];u8 hash[32],data[TRAVEL_BYTES];
    if(!history_path(save,stem,".sav")||!history_path(name,stem,".sav.mnt")||!history_hash_file(save,hash,0)){travel_error=1;return;}
    HANDLE f=CreateFileA(name,0x80000000,1,0,3,0x80,0);
    if(f==(HANDLE)-1){u32 error=GetLastError();if(error!=2&&error!=3)travel_error=1;return;}
    u32 got=0;int ok=GetFileSize(f,0)==sizeof(data)&&ReadFile(f,data,sizeof(data),&got,0)&&got==sizeof(data);CloseHandle(f);
    if(!ok||!travel_decode(data,hash)||travel_reached<realm)travel_error=1;
}
static int travel_checkpoint_name(char* stem,const char* prefix){
    for(u32 i=1;i<=100;++i){
        char number[11],path[256],sidecar[256];u8 header[96],hash[32];u32 got=0;history_number(number,i);
        stem[0]=0;if(!history_append(stem,190,prefix)||!history_append(stem,190,number)||!history_path(path,stem,".sav")||!history_path(sidecar,stem,".sav.mnm"))return 0;
        HANDLE f=CreateFileA(path,0x80000000,1,0,3,0x80,0);
        if(f==(HANDLE)-1){u32 error=GetLastError();if(error==2||error==3)return 1;return 0;}CloseHandle(f);
        f=CreateFileA(sidecar,0x80000000,1,0,3,0x80,0);if(f==(HANDLE)-1)continue;
        int ok=ReadFile(f,header,sizeof(header),&got,0)&&got==sizeof(header);CloseHandle(f);
        if(ok&&equal(header,"MNMCMP01",8)&&get(header+80)==1&&equal(header+48,history_profile,32)&&history_hash_file(path,hash,0)&&equal(hash,header+16,32))return 1;
    }return 0;
}
static int travel_save_checkpoint(const char* stem){
    history_internal=1;history_recovery_save=1;u32 result=history_save(stem,1);history_recovery_save=0;history_internal=0;
    return result==1&&!history_io_error;
}
static int travel_capture(u32 realm){
    char source[256],destination[256],stem[190],directory[256];u8 hash[32],copied[32];
    if(realm>=3||!travel_checkpoint_name(travel_recovery,"Realm recovery ")||!travel_save_checkpoint(travel_recovery)||
       !travel_namespace(directory)||!history_path(source,travel_recovery,".sav")||!history_hash_file(source,hash,0)||
       !travel_snapshot_stem(stem,hash)||!history_path(destination,stem,".sav"))return 0;
    int created=CopyFileA(source,destination,1);
    if(!history_hash_file(destination,copied,0)||!equal(hash,copied,32)){if(created)DeleteFileA(destination);return 0;}
    copy(travel_snapshots[realm],hash,32);return campaign_travel_store(travel_recovery);
}
static int travel_transfer(int writing){
    if(history_player()!=(u8*)0x65b250||get((void*)0x659f51)!=0)return 0;
    if(!writing){u8 hash[32];if(!history_hash_file(travel_transfer_file,hash,0)||!equal(hash,travel_transfer_hash,32))return 0;}
    void* file=((TravelOpen)0x59cae2)(travel_transfer_file,writing?"wb":"rb");if(!file)return 0;
    u32 a=((ActionFn)(writing?0x592e90:0x593560))((void*)0x65b250,(u32)file);
    u32 b=a==0xffffffffu?0xffffffffu:((ActionFn)(writing?0x577580:0x577610))((void*)0x6f2aa0,(u32)file);
    int closed=((TravelClose)0x59c4c3)(file)==0;if(a==0xffffffffu||b==0xffffffffu||!closed)return 0;
    if(writing){
        copy(travel_globals,(void*)0x689910,24);copy(travel_counters,(void*)0x6e2034,8);
        travel_character_icon=get((void*)(0x659e51+0xe8c));copy(travel_character_name,(void*)(0x65b250+0xc),16);
        return history_hash_file(travel_transfer_file,travel_transfer_hash,0);
    }
    copy((void*)0x689910,travel_globals,24);copy((void*)0x6e2034,travel_counters,8);
    put((void*)(0x659e51+0xe8c),travel_character_icon);copy((void*)(0x659e51+0x84c),travel_character_name,16);return 1;
}
static void travel_load_request(void){
    travel_seen_load=0;campaign_travel_phase=2;((TickFn)0x557040)((void*)0x6de4e8);
}
static void travel_undo(void){
    travel_error=1;
    if(travel_rollback){campaign_travel_phase=0;return;}
    char path[256];travel_rollback=1;
    copy(travel_pending,travel_recovery,history_length(travel_recovery,190)+1);
    if(!history_path(path,travel_pending,".sav")||!history_hash_file(path,travel_pending_hash,0)){campaign_travel_phase=0;return;}
    if(get((void*)0x6f34e0)==0x6de4e8&&get((void*)0x6f349c)==4){travel_seen_load=1;campaign_travel_phase=2;}
    else travel_load_request();
}
static int travel_request_mode(void* object,u32 target,int natural){
    u32 realm=history_realm();
    u8* p=object;int ready=history_map_ready(object,0);
    if(natural)ready=p==(u8*)0x659408&&readable(p,0x1e25)&&get(p)==0x5c6a60&&get(p+4)==4&&get(p+8)<=1&&!p[0xc]&&
        get((void*)0x6f34e0)==(u32)p&&get((void*)0x6f349c)==3&&get((void*)0x689920)==5&&!get((void*)0x68991c)&&
        !get((void*)0x6c54dc)&&!get((void*)0x6e0080)&&get(p+0xa2b)==3&&!get(p+0xa37)&&!get(p+0xa44)&&!p[0xa48]&&
        get(p+0x12)==(u32)(p+0xa49)&&get(p+0x823)&&get(p+0x823)<=19;
    if(!travel_enabled||travel_error||campaign_replay_active||campaign_travel_phase||!ready||
       realm>=3||target>=3||target==realm||target>travel_reached||history_player()!=(u8*)0x65b250||get((void*)0x659f51)!=0||history_io_error)return 0;
    char path[256];int cached=travel_nonzero(travel_snapshots[target]);
    if(cached){u8 hash[32];if(!travel_snapshot_stem(travel_pending,travel_snapshots[target])||!history_path(path,travel_pending,".sav")||
       !history_hash_file(path,hash,0)||!equal(hash,travel_snapshots[target],32)){travel_error=1;return 0;}copy(travel_pending_hash,hash,32);}
    if(!mini_prepare_native_panel(1))return 0;
    if(!travel_capture(realm)||!travel_transfer(1)){travel_error=1;return 0;}
    travel_target=target;travel_rollback=0;
    if(cached){if(natural){put(p+0xa2b,0);travel_yield_tick=1;}travel_load_request();}
    else{
        /* Reuse the original configured realm-change state. Only an earlier,
         * reached realm lacking historical map state takes this bootstrap. */
        char next[96];copy(next,"realms\\",8);history_append(next,sizeof(next),history_realms[target]);history_append(next,sizeof(next),"\\");
        history_append(next,sizeof(next),history_realms[target]);history_append(next,sizeof(next),".cfg");
        copy((u8*)object+0xb55,next,history_length(next,sizeof(next))+1);put((u8*)object+0xa2b,3);campaign_travel_phase=1;
    }
    record(40,object,realm,target);return 1;
}
static int travel_request(void* object,u32 target){return travel_request_mode(object,target,0);}
static int campaign_travel_key(void* object,u32 message,u32 key,u32 flags){
    if(message!=0x100||(flags&0x40000000u)||(key!=0x21&&key!=0x22))return 0;
    u32 realm=history_realm();if(realm>=3||(key==0x21&&!realm)||(key==0x22&&realm>=travel_reached))return 0;
    return travel_request(object,key==0x21?realm-1:realm+1);
}
static int campaign_travel_load_admit(const char* stem){
    char path[256];u8 hash[32];return history_same(stem,travel_pending)&&history_path(path,stem,".sav")&&history_hash_file(path,hash,0)&&equal(hash,travel_pending_hash,32);
}
static void campaign_travel_load_tick(void* object){
    if(campaign_travel_phase!=2)return;u8* p=object;
    if(p!=(u8*)0x6de4e8||!readable(p,0x69)||get(p)!=0x5c64c4||get(p+4)!=12||get(p+8)!=1||p[0xc]||get(p+0x33)||get(p+0x43)||get(p+0x3b)||p[0x64]||
       get((void*)0x6f34e0)!=(u32)p||get((void*)0x6f349c)!=4||get((void*)0x6f34ac)!=0x659408||get((void*)0x6f34b0)!=(u32)p||get((void*)0x68991c))return;
    u8* edit=(u8*)get(p+0x4f);if(!readable(edit,0x64)||get(edit)!=0x5c6ca0||!readable((void*)get(edit+0x45),256))return;
    travel_seen_load=1;((ActionFn)0x4cd0e0)(edit,(u32)travel_pending);
    campaign_travel_phase=3;history_internal=1;((ActionFn)0x4aa800)(object,0);history_internal=0;
}
static void campaign_travel_load_result(u32 result){
    if(campaign_travel_phase!=3)return;
    if(result==1){
        if(!travel_rollback){put((void*)(0x659e51+0xe8c),travel_character_icon);copy((void*)(0x659e51+0x84c),travel_character_name,16);}
        campaign_travel_phase=4;
    }else travel_undo();
}
static int travel_start_available(void* object){
    if(!travel_enabled||campaign_replay_active||campaign_travel_phase||history_realm()!=0||!(travel_reopened&1)||
       !history_map_ready(object,0)||history_player()!=(u8*)0x65b250||get((void*)0x659f51)||get((void*)0x65ae1d)!=1)return 0;
    u32 count=get((u8*)object+0x823);
    for(u32 region=1;region<=count;++region)if(get((void*)(0x65b1d9+region*4))==0)return 0;
    return 1;
}
static void campaign_travel_map(void* object){
    if(!travel_enabled||object!=(void*)0x659408)return;u8* p=object;u32 realm=history_realm();
    if(campaign_travel_phase==1&&realm==travel_target){put((void*)(0x659e51+0xe8c),travel_character_icon);copy((void*)(0x659e51+0x84c),travel_character_name,16);}
    travel_hold_encounter=!campaign_replay_active&&!get((void*)0x6c54dc)&&realm<3&&get(p+0xb49)==0&&get((void*)0x65ae1d)==1&&
        ((campaign_travel_phase==1&&realm==travel_target)||(travel_reopened&(1u<<realm)));
    travel_start_region=travel_start_available(object);
    if(campaign_replay_active)return;
    if(!campaign_travel_phase){
        if(travel_error||realm>=3)return;
        if(get(p+0xa2b)==3&&!get((void*)0x6c54dc)&&get((void*)0x6f34e0)==(u32)p&&get((void*)0x6f349c)==3&&!travel_natural){
            if(realm<2&&travel_nonzero(travel_snapshots[realm+1])){
                if(!travel_request_mode(object,realm+1,1)){put(p+0xa2b,0);travel_error=1;}return;
            }
            if(!travel_capture(realm)){travel_error=1;return;}travel_natural=1;
        }
        if(history_map_ready(object,0)){
            if(realm>travel_reached)travel_reached=realm;
            if(travel_natural&&get(p+0xa2b)==0){travel_natural=0;char arrival[190];if(!travel_checkpoint_name(arrival,"Realm arrival ")||!travel_save_checkpoint(arrival))travel_error=1;}
        }return;
    }
    if((campaign_travel_phase==2||campaign_travel_phase==3)&&travel_seen_load&&history_map_ready(object,0)){
        campaign_travel_phase=0;travel_error=1;DeleteFileA(travel_transfer_file);return;
    }
    if((campaign_travel_phase!=1&&campaign_travel_phase!=4)||!history_map_ready(object,0))return;
    if(travel_rollback){campaign_travel_phase=0;DeleteFileA(travel_transfer_file);return;}
    if(realm!=travel_target||!travel_transfer(0)){travel_undo();return;}
    if(campaign_travel_phase==1){((TickFn)0x56cf00)((void*)0x6f37f8);travel_reopened|=1u<<realm;}
    campaign_travel_phase=0;DeleteFileA(travel_transfer_file);
    char arrival[190];if(!travel_checkpoint_name(arrival,"Realm arrival ")||!travel_save_checkpoint(arrival))travel_error=1;
    record(41,object,realm,get(history_player()+0x58));
}
static void campaign_travel_tooltip(char* text,u32 size){
    if(!travel_enabled)return;u32 realm=history_realm();
    if(travel_error){history_append(text,size,"\nRealm travel unavailable; reload a recovery save.");return;}
    if(realm>0&&realm<3)history_append(text,size,"\nPage Up: previous realm");
    if(realm<travel_reached)history_append(text,size,"\nPage Down: next reached realm");
}
static int campaign_travel_install(void){
    static const struct {u32 address;u8 bytes[8];} dependencies[]={
        {0x592e90,{0x51,0x53,0x55,0x56,0x57,0x8b,0x7c,0x24}},
        {0x593560,{0x6a,0xff,0x68,0x6b,0x2f,0x5c,0,0x64}},
        {0x577580,{0x56,0x57,0x8b,0x7c,0x24,0xc,0x8b,0xf1}},
        {0x577610,{0x8b,0xd1,0x53,0x56,0x57,0x8d,0xb2,0xb4}},
        {0x59cae2,{0x6a,0x40,0xff,0x74,0x24,0xc,0xff,0x74}},
        {0x59c4c3,{0x56,0x8b,0x74,0x24,8,0x57,0x83,0xcf}},
        {0x56cf00,{0x83,0xec,8,0x53,0x8b,0xd9,0x55,0x33}},
        {0x552105,{0x8d,0xbd,0x55,0xb,0,0,0xbe,0x28}},
        {0x552167,{0xb9,0x58,0xdd,0x6d,0,0xe8,0xff,0x81}}
    };
    for(u32 i=0;i<sizeof(dependencies)/sizeof(dependencies[0]);++i)
        if(!readable((void*)dependencies[i].address,8)||!equal((void*)dependencies[i].address,dependencies[i].bytes,8))return 0;
    const struct {u32 address,size,target;u8 bytes[7];} gates[]={
        {0x55181f,7,(u32)&travel_encounter_gate,{0x8b,0x14,0x8d,0x65,0xa0,0x65,0}},
        {0x55072d,6,(u32)&travel_start_flag_gate,{0x8b,0x0d,0x80,0,0x6e,0}},
        {0x5512ed,5,(u32)&travel_start_hover_gate,{0xa1,0x80,0,0x6e,0}},
        {0x551ace,5,(u32)&travel_start_click_gate,{0xa1,0x80,0,0x6e,0}}
    };u32 old[4],acquired=0,unused;
    for(u32 i=0;i<4;++i)if(!readable((void*)gates[i].address,gates[i].size)||!equal((void*)gates[i].address,gates[i].bytes,gates[i].size))return 0;
    for(;acquired<4;++acquired)if(!VirtualProtect((void*)gates[acquired].address,gates[acquired].size,0x40,old+acquired))break;
    int ok=acquired==4;
    if(ok)for(u32 i=0;i<4;++i){jump(gates[i].address,gates[i].target,gates[i].size);FlushInstructionCache(GetCurrentProcess(),(void*)gates[i].address,gates[i].size);}
    while(acquired){--acquired;VirtualProtect((void*)gates[acquired].address,gates[acquired].size,old[acquired],&unused);}
    if(!ok)return 0;
    travel_enabled=1;return 1;
}
