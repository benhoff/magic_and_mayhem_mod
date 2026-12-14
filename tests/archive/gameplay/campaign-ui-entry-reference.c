#include "../runtime/shadow/win32_min.h"
#include "../runtime/menu/campaign_ui_policy.h"
API u32 WIN GetCurrentThreadId(void);
u32 campaign_ui_active,campaign_ui_thread,campaign_ui_phase,campaign_ui_extra,campaign_ui_deadline;
extern void probe_period_return(void),probe_draw_return(void),probe_draw_continue(void),probe_entries(void);
u32 campaign_ui_period_return,campaign_ui_draw_return,campaign_ui_draw_continue;
u32 probe_stack,probe_flags,probe_kind,probe_observed[9],probe_branch;
u8 probe_object[0x900];
/* Reserve writable image storage at the original globals without competing
 * with Wine's low-address reservations or the fixture's main-thread stack. */
u8 fixture_address_space[0x400000];
static void require(int yes,u32 code){if(!yes)ExitProcess(code);}
static void probe(u32 period,u32 edx,u32 branch){
    probe_branch=0;SetLastError(0xa5f01379);probe_entries();
    require(GetLastError()==0xa5f01379,10);
    require(probe_observed[0]==0x10203040&&probe_observed[1]==0x50607080&&probe_observed[2]==0x90a0b0c0,11);
    require(probe_observed[3]==edx&&probe_observed[4]==(u32)probe_object&&probe_observed[5]==period&&probe_observed[6]==0x87654321,12);
    require(probe_observed[7]==probe_stack&&(probe_observed[8]&0xcd5)==(probe_flags&0xcd5),13);
    require(probe_branch==branch,14);
}
void start(void){
    require((u32)fixture_address_space<0x6d0000&&(u32)fixture_address_space+sizeof(fixture_address_space)>0x700000,1);
    campaign_ui_period_return=(u32)&probe_period_return;
    campaign_ui_draw_return=(u32)&probe_draw_return;campaign_ui_draw_continue=(u32)&probe_draw_continue;
    *(u32*)(probe_object+0x8a1)=0x99887766;
    u8 period[]={0x8b,0x3d,0x95,0xbe,0x6d,0},draw[]={0x8b,0x96,0xa1,0x08,0,0};
    u8 call[]={0xe8,0x42,0xf5,0xff,0xff},epilogue[]={0x5f,0x5e,0x5d,0x5b,0xc2,4,0};
    u8* blocks[4]={period,draw,call,epilogue};u32 lengths[4]={6,6,5,7};
    require(campaign_ui_entry_matches(0x400000,period,draw,call,epilogue),20);
    for(u32 i=0;i<4;++i)for(u32 j=0;j<lengths[i];++j){blocks[i][j]^=1;
        require(!campaign_ui_entry_matches(0x400000,period,draw,call,epilogue),21);blocks[i][j]^=1;}
    require(!campaign_ui_entry_matches(0x410000,period,draw,call,epilogue),22);
    require(campaign_ui_next_logic(100,100,1)==150&&campaign_ui_next_logic(149,100,1)==150,23);
    require(campaign_ui_next_logic(151,100,1)==201&&campaign_ui_next_logic(100,200,0)==150,24);
    require(campaign_ui_next_logic(9,0xfffffff0,1)==34,25);
    for(u32 elapsed=0;elapsed<=100;++elapsed){
        u32 value=campaign_ui_interpolate(104,100,1,elapsed);
        require(value>=100&&value<=104,26);
        require(campaign_ui_interpolate(104,100,0,elapsed)==100,27);
        require(campaign_ui_interpolate(4,0,1,elapsed)==0,28);
        require(campaign_ui_interpolate(104,99,1,elapsed)==99,29);
    }
    require(campaign_ui_interpolate(104,100,1,0)==104&&campaign_ui_interpolate(104,100,1,17)==103&&
            campaign_ui_interpolate(104,100,1,34)==102&&campaign_ui_interpolate(104,100,1,50)==100,30);
    for(u32 flags=0;flags<128;++flags){
        const u32 bits[7]={0,2,4,6,7,10,11};probe_flags=0x202;
        for(u32 i=0;i<7;++i)if(flags&(1u<<i))probe_flags|=1u<<bits[i];
        probe_kind=0;
        *(u32*)0x6dbe95=50;*(u32*)0x6f34e0=0x659408;campaign_ui_thread=GetCurrentThreadId();
        campaign_ui_active=0;probe(50,0xd0e0f001,3);
        campaign_ui_active=1;campaign_ui_phase=campaign_ui_deadline=0;u32 total=0;
        *(u32*)0x6e8100=1000;
        for(u32 frame=0;frame<60;++frame){u32 ms=frame%3==2?16:17;probe(ms,0xd0e0f001,3);total+=probe_observed[5];*(u32*)0x6e8100+=ms;}
        require(total==1000&&*(u32*)0x6dbe95==50,15);
        /* Recover a small real scheduling overrun, drop a large hitch, and
         * preserve the same one-second schedule across DWORD uptime wrap. */
        *(u32*)0x6e8100+=2;probe(15,0xd0e0f001,3);*(u32*)0x6e8100+=15;
        *(u32*)0x6e8100+=100;probe(16,0xd0e0f001,3);
        *(u32*)0x6e8100=0xfffffe00;campaign_ui_deadline=campaign_ui_phase=0;
        for(u32 frame=0;frame<60;++frame){u32 ms=frame%3==2?16:17;probe(ms,0xd0e0f001,3);*(u32*)0x6e8100+=ms;}
        require(*(u32*)0x6e8100==488,16);
        ++campaign_ui_thread;probe(50,0xd0e0f001,3);--campaign_ui_thread;
        *(u32*)0x6f34e0=0x657ce0;probe(50,0xd0e0f001,3);*(u32*)0x6f34e0=0x659408;
        *(u32*)0x6dbe95=100;probe(100,0xd0e0f001,3);
        probe_kind=1;campaign_ui_extra=0;probe(0x12345678,0x99887766,2);
        campaign_ui_extra=1;probe(0x12345678,0xd0e0f001,1);
        ++campaign_ui_thread;probe(0x12345678,0x99887766,2);
    }
    ExitProcess(0);
}
