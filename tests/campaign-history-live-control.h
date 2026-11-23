/* Isolated original-engine integration fixture, never compiled for players.
 * Authored mission script and explicit outcome/score inputs shorten the run.
 * This is not a natural-victory or original-game equivalence claim. */
static HANDLE history_live_log;
static u32 history_live_stage,history_live_ticks,history_live_region,history_live_before;
static int history_live_restore;
static void history_live_write(u32 kind,void* object){
    if(!history_live_log){history_live_log=CreateFileA("history-live.bin",0x40000000,1,0,1,0x80,0);if(history_live_log==(HANDLE)-1)ExitProcess(201);}
    u8* player=history_player();HistoryResult* row=&history_results[0][0];
    u32 words[16]={kind,history_live_stage,GetTickCount(),(u32)object,get((u8*)object+4),get((void*)0x6f34e0),
        get((void*)0x6f349c),get((void*)0x6c4830),player?get(player+0x58):0,row->known,row->best,row->ingredients,
        history_replay_stage,campaign_replay_active,history_io_error,campaign_restart_ready},done=0;
    if(!WriteFile(history_live_log,words,sizeof(words),&done,0)||done!=sizeof(words))ExitProcess(202);
}
static void history_live_require(int ok,u32 code,void* object){if(!ok){history_live_write(code,object);ExitProcess(code);}}
static void history_live_control(void* object){
    if(get((u8*)object+4)==4&&((++history_live_ticks%100)==1)){
        if(!history_live_log)history_live_write(1,object);
        u8* p=object;u32 raw[16]={8,history_live_stage,GetTickCount(),get(p+8),p[0xc],get(p+0xa2b),get(p+0xa37),get(p+0xa44),p[0xa48],get((void*)0x6c54dc),get((void*)0x6e0080),get((void*)0x68991c),get((void*)0x689920),get(p+0x12),get(p+0x823),menu_retired},done=0;
        WriteFile(history_live_log,raw,sizeof(raw),&done,0);
    }
    if(!history_enabled||menu_retired||get((void*)0x6f34e0)!=(u32)object||(get((u8*)object+4)!=4&&get((u8*)object+8)!=1)||((u8*)object)[0xc])return;
    if((++history_live_ticks%100)==1)history_live_write(1,object);
    if(history_live_ticks>4000){history_live_write(203,object);ExitProcess(203);}
    u32 screen=get((u8*)object+4);u8* player=history_player();HistoryResult* row=&history_results[0][0];
    if(!history_live_stage&&screen==3){char value[8];history_live_restore=GetEnvironmentVariableA("MNM_HISTORY_LIVE_RESTORE",value,sizeof(value))==1&&value[0]=='1';history_live_stage=history_live_restore?8:1;history_live_write(2,object);main_action(object,history_live_restore?1:0);return;}
    if(history_live_stage==8&&screen==12){
        u8* p=object;u8* edit=(u8*)get(p+0x4f);if(get(p+0x33)||get(p+0x43)||get(p+0x3b)||p[0x64]||!readable(edit,0x64))return;
        history_live_stage=9;((ActionFn)0x4cd0e0)(edit,(u32)"live-result");((ActionFn)0x4aa800)(object,0);return;
    }
    if(history_live_stage==1&&screen==18){
        u8 current[MNM_MENU_V7_REGION_SIZE];if(!region_snapshot(object,current,1)||!(get(current+20)&2))return;
        history_live_stage=2;history_live_require(region_dispatch(object,MNM_MENU_REGION_DIFFICULTY,2,1)==MNM_MENU_OK,204,object);
        history_live_require(region_dispatch(object,MNM_MENU_REGION_ENTER,0,1)==MNM_MENU_OK,205,object);history_live_write(3,object);return;
    }
    if((history_live_stage==2||history_live_stage==5)&&screen==2&&campaign_restart_ready&&get((void*)0x6c4830)>=80){
        typedef void* (*ScoreObject)(void);u8* score=((ScoreObject)0x473890)();
        history_live_require(readable(score,8)&&get(score+4)>0&&get(score+4)<10&&readable((void*)get(score),0x108),206,object);
        u32 total=((TickFn)0x4a0e80)(score);history_live_require(total==100,207,object);
        if(history_live_stage==5){
            history_live_require(campaign_replay_active&&history_replay_stage==2&&player&&get(player+0x58)==history_live_before,208,object);
            put((void*)get(score),get((void*)get(score))+50);((ActionFn)0x590bd0)(player,2);
        }else{history_live_before=get(player+0x58);history_live_region=get((void*)0x656620);history_live_require(history_live_region==1&&row->cache_kind==1,209,object);}
        /* Feed the original World outcome branch, getter and award instruction. */
        ((u8*)object)[0x100a5]=1;((u8*)object)[0x100a0]=1;
        history_live_stage=history_live_stage==2?3:6;history_live_write(4,object);return;
    }
    if((history_live_stage==3||history_live_stage==6)&&screen==6){
        history_live_stage=history_live_stage==3?4:7;history_live_write(5,object);((ActionFn)0x4747a0)(object,21);return;
    }
    if(screen!=4)return;
    if(get((u8*)object+0xa44))return;
    if(!history_map_ready(object,0))return;
    if(history_live_stage==4){
        history_live_require(player&&row->known&&row->best==100&&get(player+0x58)==history_live_before+100,210,object);
        history_live_require(history_tooltip(object,1)!=0xffffffffu&&readable((void*)get((u8*)object+0xa40),32),211,object);
        char* text=(char*)get((u8*)object+0xa40);HANDLE f=CreateFileA("tooltip-first.txt",0x40000000,1,0,1,0x80,0);u32 done=0;
        if(f!=(HANDLE)-1){WriteFile(f,text,history_length(text,2048),&done,0);CloseHandle(f);}
        put(player+0x58,400);history_live_require(history_save("live-parent",1)==1&&!history_io_error,212,object);
        put((void*)0x6f2d38,history_live_region);history_live_stage=5;
        history_live_require(!history_key(object,0,0x100,'R',0)&&campaign_replay_active&&history_replay_stage==1,213,object);history_live_write(6,object);return;
    }
    if(history_live_stage==7&&!campaign_replay_active){
        history_live_require(player&&get(player+0x58)==450&&row->best==150&&row->ingredients==12&&(history_inventory()&(1u<<2))&&!history_io_error,214,object);
        history_live_require(history_save("live-result",1)==1&&!history_io_error,215,object);
        history_live_write(7,object);CloseHandle(history_live_log);ExitProcess(0);
    }
    if(history_live_stage==9){
        history_live_require(player&&get(player+0x58)==450&&row->known&&row->best==150&&row->ingredients==12&&row->catalog_known&&row->available==12&&row->cache_kind==1&&!history_io_error,216,object);
        history_tooltip(object,1);char* text=(char*)get((u8*)object+0xa40);HANDLE f=CreateFileA("tooltip-restored.txt",0x40000000,1,0,1,0x80,0);u32 done=0;
        if(f!=(HANDLE)-1){WriteFile(f,text,history_length(text,2048),&done,0);CloseHandle(f);}
        history_live_write(7,object);CloseHandle(history_live_log);ExitProcess(0);
    }
}
