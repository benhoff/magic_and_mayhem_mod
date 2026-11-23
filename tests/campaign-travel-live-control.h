/* Test-only inputs: +1 XP, Belladonna, Celtic owner2 and opponent XP321.
 * Travel itself enters through physical Page Up/Page Down in the host driver. */
static int history_live_travel;
static int history_live_travel_start;
static void travel_live_request(u32 sequence,u32 keysym){
    u32 words[2]={sequence,keysym},wrote=0;HANDLE f=CreateFileA("travel-request.bin",0x40000000,1,0,2,0x80,0);
    if(f==(HANDLE)-1||!WriteFile(f,words,sizeof(words),&wrote,0)||wrote!=sizeof(words))ExitProcess(230);CloseHandle(f);
}
static void travel_live_save(const char* stem,void* object){
    history_live_require(history_save(stem,1)==1&&!history_io_error,231,object);
}
static void travel_live_finish(void* object){
    u32 words[8]={get(history_player()+0x58),history_inventory(),history_realm(),travel_reached,travel_reopened,(u32)travel_error,campaign_travel_phase,(u32)history_results[0][0].known},wrote=0;
    HANDLE f=CreateFileA("travel-proof.bin",0x40000000,1,0,1,0x80,0);
    history_live_require(f!=(HANDLE)-1&&WriteFile(f,words,sizeof(words),&wrote,0)&&wrote==sizeof(words),232,object);CloseHandle(f);
    if(!get((void*)0x6c54dc))travel_live_save("live-result",object);
    history_live_write(7,object);CloseHandle(history_live_log);ExitProcess(0);
}
static void travel_live_world_point(void* object){
    history_live_require(realm_map(object,1,get((u8*)object+0x823)),244,object);
    u8* map=(u8*)get((u8*)object+0x59);u32 x=realm_map_points[0][0],y=realm_map_points[0][1];
    if(map[y*800+x]!=1){x=0;y=0;for(u32 n=0;n<800*600;++n)if(map[n]==1){x=n%800;y=n/800;break;}}
    u32 width=*(u8*)0x6de6d5?800:640,height=*(u8*)0x6de6d5?600:480;
    u32 point[2]={x*width/800,y*height/600},wrote=0;HANDLE f=CreateFileA("travel-world-point.bin",0x40000000,1,0,1,0x80,0);
    history_live_require(f!=(HANDLE)-1&&WriteFile(f,point,sizeof(point),&wrote,0)&&wrote==sizeof(point),245,object);CloseHandle(f);
}
static int travel_live_world(void* object,u32 screen){
    if(!history_live_travel)return 0;
    if(history_live_stage==17&&screen==18){
        u8* p=object;if(p!=(u8*)0x6578c0||get(p)!=0x5c667c||get(p+8)!=1||p[0xc]||get(p+0x33)||get(p+0x43)||get(p+0x6f)!=1||get(p+0x7c)!=4)return 1;
        const u8 action[]={0x56,0x8b,0xf1,0x57,0x33,0xff,0x83,0x7e};
        history_live_require(equal((void*)0x4b3420,action,8)&&history_realm()==0,246,object);
        ((ActionFn)0x4b3420)(object,0);history_live_stage=18;history_live_write(6,object);return 1;
    }
    if(history_live_stage==18&&screen==2&&campaign_restart_ready&&get((void*)0x6c4830)>=20){
        history_live_require(get(history_player()+0x58)==(history_live_travel_start?8u:9u)&&history_inventory()==(history_live_travel_start?703u:959u)&&get((void*)0x656620)==1,247,object);
        HANDLE f=CreateFileA("travel-world-playable",0x40000000,1,0,1,0x80,0);u32 clock=get((void*)0x6c4830),wrote=0;
        history_live_require(f!=(HANDLE)-1&&WriteFile(f,&clock,4,&wrote,0)&&wrote==4,248,object);CloseHandle(f);travel_live_finish(object);
    }
    return history_live_stage==17||history_live_stage==18;
}
static void travel_live_control(void* object){
    if(campaign_travel_phase)return;
    history_live_require(travel_enabled&&!travel_error,233,object);
    u32 realm=history_realm();u8* player=history_player();
    if(history_live_stage==9){
        history_live_require(travel_reached==1&&player,234,object);
        if(!history_live_legacy){
            history_live_require(realm==0&&get(player+0x58)==9&&history_inventory()==959&&get((void*)0x65b1e1)==0&&get((void*)(0x65b250+0x93a+0x58))==321,235,object);
            travel_live_save("travel-reloaded",object);history_live_stage=13;travel_live_request(1,0xff56);return;
        }
        history_live_require(realm==1&&get(player+0x58)==8&&history_inventory()==703,236,object);
        char mode[2];history_live_travel_start=GetEnvironmentVariableA("MNM_TRAVEL_START_TEST",mode,2)==1&&mode[0]=='1';
        if(history_live_travel_start){travel_live_save("travel-before",object);history_live_stage=30;travel_live_request(1,0xff55);return;}
        travel_live_save("travel-before",object);history_live_stage=10;travel_live_request(1,0xff55);return;
    }
    if(history_live_stage==30&&realm==0){
        history_live_require(get(player+0x58)==8&&history_inventory()==703&&(travel_reopened&1),249,object);
        u32 count=get((u8*)object+0x823);
        for(u32 id=1;id<=count;++id)history_live_require(get((void*)(0x65b1d9+id*4))!=0,250,object);
        if(!travel_start_region)return;
        travel_live_save("travel-celtic-first",object);history_live_stage=17;travel_live_world_point(object);return;
    }
    if(history_live_stage==10&&realm==0){
        history_live_require(get(player+0x58)==8&&history_inventory()==703&&(travel_reopened&1),237,object);
        travel_live_save("travel-celtic-first",object);
        put(player+0x58,9);((ActionFn)0x590bd0)(player,8);put((void*)0x65b1e1,0);put((void*)(0x65b250+0x93a+0x58),321);
        travel_live_save("travel-celtic-progress",object);history_live_stage=11;travel_live_request(2,0xff56);return;
    }
    if(history_live_stage==11&&realm==1){
        history_live_require(get(player+0x58)==9&&history_inventory()==959,238,object);
        travel_live_save("travel-greek-return",object);history_live_stage=12;travel_live_request(3,0xff55);return;
    }
    if(history_live_stage==12&&realm==0){
        history_live_require(get(player+0x58)==9&&history_inventory()==959&&get((void*)0x65b1e1)==0&&get((void*)(0x65b250+0x93a+0x58))==321,239,object);
        travel_live_save("travel-celtic-return",object);
        /* Authored ingress into the original configured realm-exit state;
         * no victory or final-region conquest is claimed. */
        history_live_stage=15;put((u8*)object+0xa2b,3);history_live_write(6,object);return;
    }
    if(history_live_stage==15&&realm==1){
        history_live_require(get(player+0x58)==9&&history_inventory()==959,242,object);
        travel_live_save("travel-natural-greek",object);history_live_stage=16;travel_live_request(4,0xff55);return;
    }
    if(history_live_stage==16&&realm==0){
        history_live_require(get(player+0x58)==9&&history_inventory()==959&&get((void*)0x65b1e1)==0&&get((void*)(0x65b250+0x93a+0x58))==321,243,object);
        travel_live_save("travel-natural-celtic",object);travel_live_save("live-result",object);
        history_live_stage=17;travel_live_world_point(object);return;
    }
    if(history_live_stage==13&&realm==1){
        history_live_require(get(player+0x58)==9&&history_inventory()==959,240,object);
        travel_live_save("travel-reloaded-greek",object);history_live_stage=14;travel_live_request(2,0xff55);return;
    }
    if(history_live_stage==14&&realm==0){
        history_live_require(get(player+0x58)==9&&history_inventory()==959&&get((void*)0x65b1e1)==0&&get((void*)(0x65b250+0x93a+0x58))==321,241,object);
        travel_live_save("travel-reloaded-celtic",object);travel_live_finish(object);
    }
}
