/* Intentional native presentation policy, not recovered game timing.
 * Realm logic stays at 20 Hz. Additional draws replay only map rasterization;
 * animation controllers and travel state are restored before returning. */
#include "campaign_ui_policy.h"
u32 campaign_ui_active,campaign_ui_thread,campaign_ui_phase,campaign_ui_extra,campaign_ui_deadline;
u32 campaign_ui_period_return=0x4e3f53,campaign_ui_draw_return=0x551494,campaign_ui_draw_continue=0x551431;
extern void campaign_ui_period_entry(void),campaign_ui_draw_entry(void);
typedef u32 (WIN *CampaignUiClock)(void);
static CampaignUiClock campaign_ui_clock;
static u32 campaign_ui_enabled,campaign_ui_due,campaign_ui_time,campaign_ui_hover,campaign_ui_result;
static u32 campaign_ui_logic_count,campaign_ui_extra_count;
static u8 campaign_ui_before[80*20],campaign_ui_current[80*20];
static u8 campaign_ui_flags[19*48],campaign_ui_wizards[80*48],campaign_ui_geometry[19*140];
static u32 campaign_ui_flag_ptr,campaign_ui_wizard_ptr,campaign_ui_geometry_ptr,campaign_ui_regions,campaign_ui_wizard_count;
static u32* campaign_ui_trace;
static const u32 campaign_ui_controls[4]={0x8a1,0x827,0x91b,0x995};
static int campaign_ui_refuse(u32 reason){if(campaign_ui_trace)campaign_ui_trace[7]=reason;return 0;}
static int campaign_ui_requested(void){
    char option[8];u32 n=GetEnvironmentVariableA("MNM_CAMPAIGN_UI_CLOCK",option,sizeof(option));
    if(n&&(n!=1||option[0]!='1'))return 0;
    return GetEnvironmentVariableA("MNM_MENU_NATIVE_RENDER",option,sizeof(option))==1&&option[0]=='1';
}
static int campaign_ui_settled(void* object){
    u8* p=object;
    if(menu_retired||p!=(u8*)0x659408||!readable(p,0x1e25)||get(p)!=0x5c6a60||get(p+4)!=4||
       get((void*)0x6f34e0)!=(u32)p||p[0xc]||
       get(p+0x12)!=(u32)p+0xa49||get(p+0xa2b)||get(p+0xa37)||get(p+0xa44)||p[0xa48]||p[0xa3b]||
       get((void*)0x6dbe95)!=50||
       !get(p+0x823)||get(p+0x823)>19||get(p+0xb4d)>80)return campaign_ui_refuse(1);
    /* Active script overlays can allocate/free resources and are not replayed. */
    if(!readable(p+0x1e25,32))return campaign_ui_refuse(6);
    for(u32 i=0;i<8;++i)if(get(p+0x1e25+i*4))return campaign_ui_refuse(6);
    for(u32 i=0;i<4;++i){
        u8* c=p+campaign_ui_controls[i];u32 vt=get(c);
        /* These four embedded image buttons use a pure paint callback, not
         * the generic menu tick. 0x4cb5a0 only selects/rasterizes their image. */
        if(!readable((void*)vt,0x14)||get((void*)(vt+0x10))!=0x4cb5a0)return campaign_ui_refuse(2+i);
    }
    return readable((void*)get(p+0x16),get(p+0x823)*140)&&
        readable((void*)get(p+0x1d7),get(p+0x823)*48)&&
        readable((void*)get(p+0x1db),get(p+0xb4d)*48);
}
static void campaign_ui_record(u32 phase,u32 visual){
    if(!campaign_ui_trace)return;
    u32 n=campaign_ui_trace[4];if(n>=8192)return;
    u32 player=get((void*)0x659f51);if(player>=80)player=0;
    u8* travel=(u8*)(0x65a05d+player*20);
    u32 row[16]={campaign_ui_clock?campaign_ui_clock():GetTickCount(),phase,campaign_ui_logic_count,
        campaign_ui_extra_count,campaign_ui_due,get(travel+8),visual,player,
        get((void*)(0x65ae1d+player*4)),get((void*)(0x65af5d+player*4)),get(travel),get(travel+4),
        campaign_ui_active,get((void*)0x6f2d18),GetCurrentThreadId(),get((void*)0x6dbe95)};
    copy(campaign_ui_trace+16+n*16,row,sizeof(row));
    __atomic_store_n(campaign_ui_trace+4,n+1,__ATOMIC_RELEASE);
}
/* Interpolate the previous and current authoritative pose, one logic tick
 * behind. Never interpolate across a route change, arrival or teleport. */
static u32 campaign_ui_pose(u32 elapsed){
    for(u32 i=0;i<campaign_ui_wizard_count;++i){
        u8* a=campaign_ui_before+i*20;u8* b=campaign_ui_current+i*20;
        u32 old=get(a+8),now=get(b+8);
        put((void*)(0x65a065+i*20),campaign_ui_interpolate(old,now,equal(a,b,8),elapsed));
    }
    u32 player=get((void*)0x659f51);return player<80?get((void*)(0x65a065+player*20)):0;
}
static void THIS campaign_ui_draw(void* object,u32 hover){
    u32 error=GetLastError(),visual=0;
    if(campaign_ui_enabled&&campaign_ui_settled(object)){
        u8* p=object;campaign_ui_thread=GetCurrentThreadId();
        campaign_ui_hover=hover;campaign_ui_time=campaign_ui_clock();
        campaign_ui_regions=get(p+0x823);campaign_ui_wizard_count=get(p+0xb4d);
        campaign_ui_flag_ptr=get(p+0x1d7);campaign_ui_wizard_ptr=get(p+0x1db);campaign_ui_geometry_ptr=get(p+0x16);
        copy(campaign_ui_current,(void*)0x65a05d,campaign_ui_wizard_count*20);
        copy(campaign_ui_flags,(void*)campaign_ui_flag_ptr,campaign_ui_regions*48);
        copy(campaign_ui_wizards,(void*)campaign_ui_wizard_ptr,campaign_ui_wizard_count*48);
        copy(campaign_ui_geometry,(void*)campaign_ui_geometry_ptr,campaign_ui_regions*140);
        visual=campaign_ui_pose(0);
        if(!campaign_ui_active)campaign_ui_deadline=campaign_ui_phase=0;
        campaign_ui_active=1;
    }else campaign_ui_active=0;
    SetLastError(error);((ActionFn)0x5512c0)(object,hover);error=GetLastError();
    if(campaign_ui_active){copy((void*)0x65a05d,campaign_ui_current,campaign_ui_wizard_count*20);campaign_ui_record(1,visual);}
    SetLastError(error);
}
static int campaign_ui_render(void* object,u32 now){
    u8* p=object;
    if(!campaign_ui_active||GetCurrentThreadId()!=campaign_ui_thread||!campaign_ui_settled(object)||
       get(p+0x823)!=campaign_ui_regions||get(p+0xb4d)!=campaign_ui_wizard_count||
       get(p+0x16)!=campaign_ui_geometry_ptr||get(p+0x1d7)!=campaign_ui_flag_ptr||get(p+0x1db)!=campaign_ui_wizard_ptr)return 0;
    static u8 flags[19*48],wizards[80*48],geometry[19*140],tooltip[0x182];
    copy(flags,(void*)campaign_ui_flag_ptr,campaign_ui_regions*48);
    copy(wizards,(void*)campaign_ui_wizard_ptr,campaign_ui_wizard_count*48);
    copy(geometry,(void*)campaign_ui_geometry_ptr,campaign_ui_regions*140);
    copy(tooltip,(void*)0x657fe8,sizeof(tooltip));
    copy((void*)campaign_ui_flag_ptr,campaign_ui_flags,campaign_ui_regions*48);
    copy((void*)campaign_ui_wizard_ptr,campaign_ui_wizards,campaign_ui_wizard_count*48);
    copy((void*)campaign_ui_geometry_ptr,campaign_ui_geometry,campaign_ui_regions*140);
    u32 visual=campaign_ui_pose(now-campaign_ui_time);
    campaign_ui_extra=1;((ActionFn)0x5512c0)(object,campaign_ui_hover);campaign_ui_extra=0;
    copy((void*)campaign_ui_flag_ptr,flags,campaign_ui_regions*48);
    copy((void*)campaign_ui_wizard_ptr,wizards,campaign_ui_wizard_count*48);
    copy((void*)campaign_ui_geometry_ptr,geometry,campaign_ui_regions*140);
    copy((void*)0x65a05d,campaign_ui_current,campaign_ui_wizard_count*20);
    for(u32 i=0;i<4;++i)((TickFn)0x4cb5a0)(p+campaign_ui_controls[i]);
    ((TickFn)0x4db7e0)((void*)0x657fe8);copy((void*)0x657fe8,tooltip,sizeof(tooltip));
    /* Cursor preparation also advances its frame when this delay expires.
     * Repaint its current pose here; only an original tick may advance it. */
    u32 cursor_delay=get((void*)0x641fc0),cursor_frame=get((void*)0x642c5c);
    put((void*)0x641fc0,1);
    put((void*)0x642c60,0);((void (*)(void))0x4a45b0)();
    typedef void (THIS *CopyFn)(void*,void*,u32,u32);
    ((CopyFn)0x58bf40)((void*)0x6a49e0,(void*)0x6a4fe0,0,0);
    ((void (*)(void))0x4a4380)();put((void*)0x642c60,1);
    put((void*)0x641fc0,cursor_delay);
    if(campaign_ui_trace){
        int restored=equal((void*)campaign_ui_flag_ptr,flags,campaign_ui_regions*48)&&
            equal((void*)campaign_ui_wizard_ptr,wizards,campaign_ui_wizard_count*48)&&
            equal((void*)campaign_ui_geometry_ptr,geometry,campaign_ui_regions*140)&&
            equal((void*)0x65a05d,campaign_ui_current,campaign_ui_wizard_count*20)&&
            equal((void*)0x657fe8,tooltip,sizeof(tooltip))&&get((void*)0x642c5c)==cursor_frame;
        ++campaign_ui_trace[9];if(!restored)++campaign_ui_trace[8];
    }
    ++campaign_ui_extra_count;campaign_ui_record(2,visual);return 1;
}
static int campaign_ui_skip_tick(void* object){
    if(!campaign_ui_enabled){++campaign_ui_logic_count;return 0;}
    u32 error=GetLastError(),now=campaign_ui_clock();
    if(campaign_ui_active&&(i32)(now-campaign_ui_due)<0){
        if(!campaign_ui_render(object,now))campaign_ui_active=0;
        SetLastError(error);return 1;
    }
    campaign_ui_due=campaign_ui_next_logic(now,campaign_ui_due,campaign_ui_active);
    if(campaign_ui_settled(object))copy(campaign_ui_before,(void*)0x65a05d,get((u8*)object+0xb4d)*20);
    else campaign_ui_active=0;
    ++campaign_ui_logic_count;SetLastError(error);return 0;
}
static int install_campaign_ui_clock(void){
    char option[1024];u32 n=GetEnvironmentVariableA("MNM_CAMPAIGN_UI_TRACE",option,sizeof(option));
    if(n&&n<sizeof(option)){
        HANDLE file=CreateFileA(option,0xc0000000,1,0,1,0x80,0);
        if(file!=(HANDLE)-1){
            HANDLE map=CreateFileMappingA(file,0,4,0,64+8192*64,0);
            if(map){campaign_ui_trace=MapViewOfFile(map,2,0,0,64+8192*64);CloseHandle(map);}
            CloseHandle(file);
            if(campaign_ui_trace){u32 h[16]={0x554d4e4d,0x31304349,1,64,0,8192};copy(campaign_ui_trace,h,64);}
        }
    }
    if(!campaign_ui_requested())return 1;
    /* The render adapter supplies the original wait with real fine uptime. */
    if(GetEnvironmentVariableA("MNM_RENDER_PRECISE_CLOCK",option,sizeof(option))!=1||option[0]!='1')return 1;
    void* winmm=GetModuleHandleA("winmm.dll");
    campaign_ui_clock=winmm?(CampaignUiClock)GetProcAddress(winmm,"timeGetTime"):0;
    if(!campaign_ui_clock)return 1;
    u32 sites[3]={0x4e3f4d,0x55142b,0x551d79},sizes[3]={6,6,5},old[3],ignored;
    if(!campaign_ui_entry_matches((u32)GetModuleHandleA(0),(void*)sites[0],(void*)sites[1],(void*)sites[2],(void*)0x551494))return 1;
    u32 acquired=0;
    for(;acquired<3;++acquired)if(!VirtualProtect((void*)sites[acquired],sizes[acquired],0x40,old+acquired))break;
    if(acquired==3){
        jump(sites[0],(u32)&campaign_ui_period_entry,6);jump(sites[1],(u32)&campaign_ui_draw_entry,6);
        put((void*)(sites[2]+1),(u32)&campaign_ui_draw-sites[2]-5);campaign_ui_enabled=1;
        FlushInstructionCache(GetCurrentProcess(),0,0);
    }
    while(acquired){--acquired;VirtualProtect((void*)sites[acquired],sizes[acquired],old[acquired],&ignored);}
    if(campaign_ui_trace)campaign_ui_trace[6]=campaign_ui_enabled;
    return 1;
}
