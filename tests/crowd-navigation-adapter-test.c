/* Actual adapter in a synthetic i386 address space. Optional unchanged original
 * map helpers replace the three geometry peers; original World is not running. */
#define MNM_RTS_TEST_MAIN controls_regression_main
#include "rts-controls-bridge-test.c"
static unsigned batch_mode,geometry_calls,entry_error,original_calls,fxsave_equal;
static u8 produced[4*21];
#include "original-crowd-helpers.h"
static void put16(u8* p,u32 n){p[0]=(u8)n;p[1]=(u8)(n>>8);}
static u32 word16(const u8* p){return p[0]|(u32)p[1]<<8;}
static u32 THIS legal_peer(void* map,int x,int y,int z,const void* parameters) {
    CHECK(map==(void*)0x6c5490&&x>=0&&x<16&&y>=0&&y<16&&z==2);
    CHECK(get(parameters)==2&&get((const u8*)parameters+4)==1);++geometry_calls;
    if(batch_mode==8)return x==8&&y==8;
    if(batch_mode==10)put(actor(1)+0xac,0x761080); /* Changes during planning must refuse. */
    if(batch_mode==12)put((void*)(0x6a2898+0x30),0);
    if(batch_mode==13)put(actor(1)+8,15);
    if(batch_mode==14)put((void*)0x6c54dc,0x7c0000);
    if(batch_mode==15)yield_enabled=0;
    if(batch_mode==16)put(actor(0)+0x97f,4);
    return 1;
}
static u32 THIS occupancy_peer(void* map,int x,int y,int z,u32 slot,const void* parameters) {
    (void)x;(void)y;(void)z;(void)parameters;CHECK(map==(void*)0x6c5490&&slot<4);return 1;
}
static u32 THIS line_peer(void* map,int x,int y,int z,int tx,int ty,int tz,const void* parameters) {
    (void)x;(void)y;(void)z;(void)tx;(void)ty;(void)tz;(void)parameters;
    CHECK(map==(void*)0x6c5490);return 1;
}
static u32 THIS batch_peer(void* p,u32 a,u32 b,u32 c,u32 d,u32 e,u32 f,
                          u32 g,u32 h,u32 shift,u32 control,u32 alt) {
    (void)b;(void)c;(void)d;(void)e;(void)f;(void)g;(void)h;(void)shift;(void)control;(void)alt;
    CHECK(p==(void*)0x689930&&a==4);++original_calls;entry_error=GetLastError();
    u8* node=(void*)0x775000;u32 write=get(node+8),used=get(node+12),count=get((void*)0x776010);
    for(unsigned i=0;i<4;++i) {
        u8 command[21]={0};put(command,0xaabbcc00u+i);put(command+4,5);put(command+8,21);
        command[12]=(u8)(3-i);put16(command+13,8);put16(command+15,8);put16(command+17,2);
        if(batch_mode==1)put(command+4,12); /* Queued/other opcode. */
        if(batch_mode==2&&i==3)put(command+8,20);
        if(batch_mode==3)command[19]=1; /* Explicit mode stays original. */
        if(batch_mode==4&&i==3)command[12]=3;
        if(batch_mode==9)put16(command+13,4+i*2); /* Existing distinct formation. */
        if(batch_mode==17)put16(command+17,65535); /* Preserve refused raw input. */
        copy((void*)(write+i*21),command,21);copy(produced+i*21,command,21);
    }
    put(node+8,write+84);put(node+12,used+84);put((void*)0x776010,count+4);
    if(batch_mode==5)put((void*)(0x6a2898+0x30),0); /* Rotation/cursor change. */
    if(batch_mode==6)put(actor(1)+0x174,1); /* Ownership changes across original callback. */
    if(batch_mode==7)put((void*)0x776010,count+3); /* Count does not describe append. */
    if(batch_mode==11)put(node+8,write+85); /* Inconsistent write/used. */
    SetLastError(0x9090);return 0xabcdef;
}
static void setup(void) {
    original_mouse=(MouseFn)0x4fdad0; /* Replace the preceding composition fixture's peer. */
    crowd_stream_input=crowd_flushed=0;
    yield_enabled=0;yield_reset();
    crowd_trace_started=1;crowd_records=0;crowd_tracking=0;crowd_file=0;crowd_enabled=1;selection_only=1;enabled=1;
    thread_id=1;owner_thread=1;geometry_calls=original_calls=0;
    put((void*)0x689920,5);put((void*)0x6cbb7c,2);put((void*)0x6f34e0,0x6cbb78);
    put((void*)0x6903e8,1);put((void*)0x6a5134,1);put((void*)0x644520,0);
    put((void*)(0x689930+0x91),100);put((void*)(0x689930+0x95),100);
    put((void*)(0x689930+0x11),0);put((void*)(0x689930+0x15),0);
    put((void*)(0x689930+0x19),800);put((void*)(0x689930+0x1d),500);
    put((void*)0x6def58,0x720000);put((void*)0x6df180,4);put((void*)0x6def5c,6);
    put((void*)0x6c5494,16);put((void*)0x6c5498,16);put((void*)0x6c549c,8);
    put((void*)0x5e1780,8);put((void*)0x6c54a0,256);put((void*)0x6c54dc,0x7a0000);
    put((void*)0x65660c,0x7b0000);put((void*)0x6c5c80,0);
    for(unsigned i=0;i<16;++i)put((void*)(0x6cb942+i*4),i*16);
    for(unsigned i=0;i<8;++i)put((void*)(0x6cb8c2+i*4),i*256);
    memset((void*)0x7a0000,0,16*16*8*12);memset((void*)0x7b0000,0,356*2);
    put((void*)(0x7b0000+356+0x94),16);put((void*)(0x7b0000+356+0xb0),8);
    for(unsigned i=0;i<256;++i)put16((void*)(0x7a0000+(256+i)*12),1);
    for(unsigned i=0;i<4;++i) {
        u8* p=actor(i);put(p,i);put(p+4,1);put(p+0xe4,100);put(p+0x174,0);put(p+0x68,1);
        put(p+0xfc,0);put(p+0xa8,14);put(p+0xac,0x761000);put(p+0x104,0);p[0x723]=0;put(p+0x5ec,1);put(p+0x977,0);put(p+0x97b,0);
        put(p+0x906,UINT32_MAX);p[0x901]=0;put(p+0x698,0);put(p+0x618,0);put(p+0x664,0);
        put(p+8,2+i);put(p+12,2);put(p+16,2);put(p+20,(2+i)*32);put(p+24,64);put(p+28,32);
        put(p+0x96b,2);put(p+0x96f,2);put(p+0x973,2);
    }
    memset((void*)0x761000,0,0x48);put((void*)0x761008,1);put((void*)0x76100c,2);
    put((void*)(0x6a2898+0x28),1);put((void*)(0x6a2898+0x30),1);put((void*)(0x6a2898+0x34),1);
    put((void*)(0x6a2898+0x24),0x775000);put((void*)0x775000,0x776000);
    put((void*)0x775004,4096);put((void*)0x775008,0x776020);put((void*)0x77500c,32);
    put((void*)0x776010,1);memset((void*)0x776020,0,100);
    jump_peer(0x4fdad0,&batch_peer);
#ifndef MNM_CROWD_ORIGINAL_HELPERS
    jump_peer(0x4f4900,&legal_peer);jump_peer(0x4f47d0,&occupancy_peer);jump_peer(0x4f4ba0,&line_peer);
#endif
}
static u32 click(unsigned shift,unsigned control,unsigned alt) {
    SetLastError(0x1234);return mouse((void*)0x689930,4,100,100,0,0,0,0,0,shift,control,alt);
}
static void tick_tests(void);
static void yield_tests(void);
static void held_approach_tests(void);
static void hold_tests(void);
static void hold_rapid_groups(void);
static void performance_tests(void);
int main(void) {
    controls_regression_main();
#ifdef MNM_CROWD_ORIGINAL_HELPERS
    for(unsigned i=0;i<sizeof(original_crowd_parts)/sizeof(*original_crowd_parts);++i)
        copy((void*)original_crowd_parts[i].address,original_crowd_parts[i].bytes,original_crowd_parts[i].size);
#endif
    for(u32 mode=0;mode<=3;++mode){
        setup();put((void*)0x761044,mode);u8 parameters[22];
        CHECK(crowd_profile(actor(0),parameters)&&get(parameters+12)==mode);
        batch_mode=0;CHECK(click(0,0,0)==0xabcdef&&crowd_tracking);
    }
    setup();put((void*)0x761044,4);u8 parameters[22];CHECK(!crowd_profile(actor(0),parameters));
    setup();batch_mode=17;crowd_admission_started=1;crowd_admission_file=(HANDLE)1;
    crowd_admission_count=0;crowd_trace_size=0;
    CHECK(click(0,0,0)==0xabcdef&&!crowd_tracking&&geometry_calls==0);
    CHECK(memcmp((void*)0x776020,produced,84)==0&&crowd_admission_count==5);
    CHECK(crowd_admission_rows[1][1]==12&&crowd_admission_rows[1][12]==0);
    CHECK(crowd_admission_rows[1][24]==65535&&crowd_admission_rows[1][25]==1);
    crowd_admission_close();CHECK(crowd_trace_size==5*128+16);
    CHECK(memcmp(crowd_trace_bytes+5*128,"MNMEND01",8)==0);
    /* Disabled runtime requires no geometry services; malformed activation and
     * mismatching original helper bytes refuse before hook publication. */
    crowd_activation_mode="bad";CHECK(!crowd_configure());crowd_activation_mode="";CHECK(crowd_configure()&&!crowd_enabled);
    setup();batch_mode=0;CHECK(click(0,0,0)==0xabcdef&&original_calls==1&&entry_error==0x1234&&GetLastError()==0x9090);
    CHECK(crowd_last_plan.result==MNM_CROWD_SPREAD&&crowd_last_plan.changed==3);
    for(unsigned i=0;i<4;++i) {
        const u8* command=(void*)(0x776020+i*21);
        CHECK(get(command)==0xaabbcc00u+i&&get(command+4)==5&&get(command+8)==21&&command[12]==3-i);
        CHECK(command[19]==0&&command[20]==0&&word16(command+17)==2);
        for(unsigned j=0;j<i;++j) {
            const u8* other=(void*)(0x776020+j*21);
            CHECK(word16(command+13)!=word16(other+13)||word16(command+15)!=word16(other+15));
        }
    }
    for(batch_mode=1;batch_mode<=14;++batch_mode) {
#ifdef MNM_CROWD_ORIGINAL_HELPERS
        if(batch_mode==8||batch_mode==10||batch_mode>=12)continue; /* Provider fault fixtures use synthetic peers. */
#endif
        setup();CHECK(click(0,0,0)==0xabcdef&&original_calls==1&&GetLastError()==0x9090);
        CHECK(memcmp((void*)0x776020,produced,84)==0);
    }
    for(unsigned mask=1;mask<=4;++mask) {
        setup();batch_mode=0;
        if(mask==4)crowd_enabled=0;
        CHECK(click(mask==1,mask==2,mask==3)==0xabcdef&&original_calls==1);
        CHECK(memcmp((void*)0x776020,produced,84)==0&&geometry_calls==0);
    }
    setup();batch_mode=0;thread_id=2;CHECK(click(0,0,0)==0xabcdef);CHECK(memcmp((void*)0x776020,produced,84)==0);
    setup();put((void*)0x6a5134,2);CHECK(click(0,0,0)==0xabcdef);CHECK(memcmp((void*)0x776020,produced,84)==0);
    setup();put((void*)0x6c4830,100);CHECK(click(0,0,0)==0xabcdef&&crowd_tracking);
    for(unsigned i=0;i<4;++i) {
        MnmCrowdCell q=crowd_last_plan.goals[i];put(actor(i)+0x96b,q.x);put(actor(i)+0x96f,q.y);put(actor(i)+0x973,q.z);
    }
    put((void*)0x6c4830,105);crowd_sample();CHECK(crowd_progress[0].delivered);
    put(actor(0)+20,get(actor(0)+20)+1);put((void*)0x6c4830,110);crowd_sample();
    CHECK(crowd_progress[0].last_progress_tick==110);
    ++generations[0];put((void*)0x6c4830,115);crowd_sample();CHECK(crowd_progress[0].order==0);
    setup();batch_mode=0;crowd_trace_requested=1;crowd_trace_started=crowd_records=0;
    crowd_trace_size=crowd_trace_closed=crowd_trace_fail=0;
    CHECK(click(0,0,0)==0xabcdef&&crowd_trace_size==16&&crowd_records==4);
    CHECK(memcmp(crowd_trace_bytes,"MNMCRWD1",8)==0&&get(crowd_trace_bytes+8)==2&&get(crowd_trace_bytes+12)==192);
    CHECK(crowd_rows[0][0]==1&&crowd_rows[0][1]==1&&crowd_rows[0][23]==MNM_CROWD_SPREAD);
    crowd_close();CHECK(crowd_trace_size==16+4*192+16&&crowd_trace_closed);
    CHECK(memcmp(crowd_trace_bytes+16+4*192,"MNMEND02",8)==0);
    setup();crowd_stream_input=crowd_trace_requested=1;crowd_trace_started=0;
    crowd_trace_size=crowd_trace_closed=crowd_trace_fail=0;
    CHECK(click(0,0,0)==0xabcdef&&crowd_flushed==4&&crowd_trace_size==16+4*192);
    CHECK(crowd_flush()&&crowd_trace_size==16+4*192); /* No duplicate prefix. */
    crowd_log(2,0,MNM_CROWD_MOVED);CHECK(crowd_trace_size==16+4*192); /* Tick path remains buffered. */
    crowd_close();CHECK(crowd_trace_size==16+5*192+16&&crowd_trace_closed);
    CHECK(get(crowd_trace_bytes+16+5*192+8)==5); /* Footer binds the entire stream. */
    setup();crowd_file=(HANDLE)1;crowd_records=1;crowd_trace_fail=1;
    CHECK(!crowd_flush()&&!crowd_file);crowd_trace_fail=0;
    setup();crowd_file=(HANDLE)1;crowd_records=4095;crowd_log(1,0,MNM_CROWD_SPREAD);
    CHECK(crowd_records==4096&&crowd_file); /* No file writes, even at the cap. */
    unsigned log_size=crowd_trace_size;crowd_log(1,0,MNM_CROWD_SPREAD);CHECK(crowd_trace_size==log_size);
    crowd_file=0;setup();crowd_records=crowd_trace_started=0;crowd_trace_fail=1;
    CHECK(click(0,0,0)==0xabcdef&&crowd_last_plan.result==MNM_CROWD_SPREAD&&!crowd_file);
    crowd_trace_fail=0;
    tick_tests();
    performance_tests();
    yield_tests();
    held_approach_tests();
    hold_tests();
    hold_rapid_groups();
#ifdef MNM_CROWD_ORIGINAL_HELPERS
    for(unsigned i=0;i<sizeof(original_crowd_parts)/sizeof(*original_crowd_parts);++i)
        CHECK(memcmp((void*)original_crowd_parts[i].address,original_crowd_parts[i].bytes,original_crowd_parts[i].size)==0);
#endif
    printf("{\"success\":true,\"checks\":%u,",checks);
    printf("\"fxsave_roundtrip_equal\":%u,\"scope\":\"crowd adapter and tick/contact preservation and refusal\"}\n",fxsave_equal);
    return 0;
}

extern void crowd_fixture_invoke(void*,void*,u32,u32),crowd_fixture_store(void),crowd_fixture_roundtrip(void),crowd_fixture_fxroundtrip(void);
static u8 baseline[576] __attribute__((aligned(16)));
static u8 observed[576] __attribute__((aligned(16)));
static void tick(u32 n) {
    SetLastError(0x123456);crowd_fixture_invoke((void*)0x46b496,observed,n,0x11223344);
    CHECK(get((void*)0x6c4830)==n&&GetLastError()==0x123456);
}
static void goals_delivered(void) {
    for(u32 i=0;i<4;++i){MnmCrowdCell q=crowd_last_plan.goals[i];
        put(actor(i)+0x96b,q.x);put(actor(i)+0x96f,q.y);put(actor(i)+0x973,q.z);}
}
static void fresh_tracking(void) {
    setup();batch_mode=0;put((void*)0x6c4830,100);
    crowd_trace_started=1;crowd_file=(HANDLE)1;crowd_records=0;
    CHECK(click(0,0,0)==0xabcdef&&crowd_tracking);goals_delivered();
}
static void tick_tests(void) {
    /* Pin and mutate every byte before publishing any extra hook. */
    const u8 store[]={0xa3,0x30,0x48,0x6c,0};
    const u8 guards[][8]={{0x53,0x56,0x57,0x8b,0x7c,0x24,0x1c,0x8b},
        {0x83,0xec,0x2c,0x83,0xc8,0xff,0x53,0x8b},
        {0x56,0x8b,0x74,0x24,0x18,0x57,0x8b,0x7c}};
    const u32 at[]={0x4f4900,0x4f4ba0,0x4f47d0};
    for(u32 i=0;i<3;++i)copy((void*)at[i],guards[i],8);
    copy((void*)0x46b496,store,5);crowd_activation_mode="1";
    for(u32 i=0;i<5;++i){*(u8*)(0x46b496+i)^=1;CHECK(!crowd_configure());
        CHECK(get((void*)0x5c5dec)==(u32)&RtsControlsWorldKeyV1);*(u8*)(0x46b496+i)^=1;}
    key_installed=0;anchors();activation_mode="selection";protect_calls=0;deny_protect=4;
    CHECK(!install()&&memcmp((void*)0x46b496,store,5)==0&&get((void*)0x5c5dec)==0x46c070);
    protect_calls=deny_protect=0;CHECK(install()&&enabled&&*(u8*)0x46b496==0xe9);
    *(u8*)0x46b49b=0xc3;
#ifndef MNM_CROWD_ORIGINAL_HELPERS
    jump_peer(0x4f4900,&legal_peer);jump_peer(0x4f47d0,&occupancy_peer);jump_peer(0x4f4ba0,&line_peer);
#else
    for(u32 i=0;i<sizeof(original_crowd_parts)/sizeof(*original_crowd_parts);++i)
        copy((void*)original_crowd_parts[i].address,original_crowd_parts[i].bytes,original_crowd_parts[i].size);
#endif
    fresh_tracking();
    SetLastError(0x123456);crowd_fixture_invoke(&crowd_fixture_store,baseline,105,0x11223344);
    crowd_fixture_invoke(&crowd_fixture_roundtrip,observed,105,0x11223344);
    CHECK(memcmp(baseline,observed,36)==0&&memcmp(baseline+48,observed+48,512)==0);
    SetLastError(0x123456);crowd_fixture_invoke((void*)0x46b496,observed,105,0x11223344);
    CHECK(GetLastError()==0x123456&&get((void*)0x6c4830)==105);
    CHECK(memcmp(baseline,observed,36)==0&&memcmp(baseline+48,observed+48,512)==0);
    crowd_fixture_invoke(&crowd_fixture_fxroundtrip,observed,105,0x11223344);
    fxsave_equal=memcmp(baseline+48,observed+48,512)==0;
    CHECK(crowd_progress[0].delivered&&crowd_records==8&&crowd_rows[4][31]==1);
    CHECK(crowd_rows[4][23]==MNM_CROWD_QUIET&&crowd_rows[4][32]==1);
    u8 commands[84];copy(commands,(void*)0x776020,84);
    tick(105);tick(109);CHECK(crowd_records==8);
    put(actor(0)+20,get(actor(0)+20)+1);tick(110);
    CHECK(crowd_progress[0].last_progress_tick==110&&crowd_rows[8][23]==MNM_CROWD_MOVED);
    CHECK(memcmp(commands,(void*)0x776020,84)==0); /* Observation publishes nothing. */
    thread_id=2;tick(115);CHECK(crowd_records==12);thread_id=1;
    ++generations[0];tick(115);CHECK(!crowd_progress[0].order&&crowd_rows[12][23]==MNM_CROWD_IDENTITY_CHANGED);
    CHECK(crowd_rows[12][14]==0&&crowd_rows[12][17]==0); /* No reused lifetime attribution. */
    fresh_tracking();tick(105);put(actor(0)+0x96b,15);tick(110);
    CHECK(!crowd_progress[0].order&&crowd_rows[8][23]==MNM_CROWD_REPLACED);
    fresh_tracking();tick(105);MnmCrowdCell q=crowd_last_plan.goals[0];
    put(actor(0)+8,q.x);put(actor(0)+12,q.y);put(actor(0)+16,q.z);tick(110);
    CHECK(!crowd_progress[0].order&&crowd_rows[8][23]==MNM_CROWD_ARRIVED);
    for(u32 kind=0;kind<6;++kind) {
        fresh_tracking();tick(105);
        if(kind==0)put((void*)0x689920,4); /* Leave settled World. */
        if(kind==1)put((void*)0x644520,1);
        if(kind==2)put((void*)0x6c54dc,0x7c0000);
        if(kind==3)put(actor(0)+0xac,0x761080);
        if(kind==4)put(actor(0)+0x174,1);
        tick(kind==5?90:110); /* Counter rollback/session change. */
        CHECK(!crowd_progress[0].order);
        if(kind<3||kind==5)CHECK(!crowd_tracking);
    }
    fresh_tracking();tick(105);new_session();CHECK(!crowd_tracking);
    CHECK(crowd_rows[8][31]==2&&crowd_rows[8][3]==crowd_last_request.session);
    /* Route-point occupancy at an adjacent cell, including toroidal seams.
     * Invalid or ambiguous occupants never get a trusted numeric peer identity. */
    for(u32 kind=0;kind<15;++kind) {
        fresh_tracking();
        u8* a=actor(0);put(a+0x977,0);put(a+0x97b,1);
        put(a+0x97f,3);put(a+0x983,2);put(a+0x987,2);
        u8* cell=(void*)(0x7a0000+12*(3+2*16+2*256));cell[10]=1;put16(cell+4,1);
        if(kind==1)put16(cell+4,0xffff);
        if(kind==2)put16(cell+4,0);
        if(kind==3)put16(cell+4,250);
        if(kind==4)put(a+0x97f,10);
        if(kind==5)put(a+0x977,1);
        if(kind==6)put(a+0x97b,17);
        if(kind==7)put(actor(1)+0x174,1);
        if(kind==8){put(a+8,15);put(a+0x97f,0);put(actor(1)+8,0);
            cell=(void*)(0x7a0000+12*(2*16+2*256));cell[10]=1;put16(cell+4,1);}
        if(kind==9)put(actor(1)+8,9); /* Token not covered by that peer. */
        if(kind==10){put(actor(2)+8,3);put(actor(2)+12,2);put(actor(2)+16,3);
            u8* other=cell+12*256;other[10]=1;put16(other+4,2);}
        if(kind==11)cell[10]=0;
        if(kind==12)put(actor(1)+8,UINT32_MAX);
        if(kind==13)put(actor(1)+0x174,80);
        if(kind==14)put(actor(1)+16,UINT32_MAX);
        tick(105);u32* row=crowd_rows[4];
        u32 expected=(kind==1||kind==2||kind==11)?4:(kind==3||kind==5||kind==6||kind==9||kind>=12)?3:
            kind==4?2:kind==10?6:5;
        CHECK(row[32]==expected);
        if(expected==5)CHECK(row[37]==1&&row[38]==generations[1]&&row[39]==(kind==7)&&row[40]==1);
        else CHECK(row[37]==UINT32_MAX&&row[38]==0);
    }
    crowd_file=0;crowd_tracking=0;crowd_activation_mode="";
}
static void yield_fixture(void){
    fresh_tracking();yield_enabled=1;yield_reset();
    crowd_last_request.count=2;crowd_last_request.actors[1]=crowd_last_request.actors[3];
    crowd_last_plan.goals[1]=crowd_last_plan.goals[3];crowd_last_profiles[1]=crowd_last_profiles[3];
    crowd_progress[1]=crowd_progress[3];crowd_progress[2].order=crowd_progress[3].order=0;
    u8* a=actor(0);put(a+0x5ec,2);put(a+0x977,0);put(a+0x97b,1);
    put(a+0x97f,3);put(a+0x983,2);put(a+0x987,2);
    u8* b=actor(1);put(b+0x68,0);put(b+0x64c,UINT32_MAX);put(b+0x6a8,UINT32_MAX);
    put(b+0x96b,3);put(b+0x96f,2);put(b+0x973,2);put(b+0x8f9,0x762000);put((void*)0x762008,0);
    u8* cell=(void*)(0x7a0000+12*(3+2*16+2*256));cell[10]=1;put16(cell+4,1);
    for(u32 i=0;i<sizeof(original_crowd_parts)/sizeof(*original_crowd_parts);++i)
        if(original_crowd_parts[i].address==0x537bd0)
            copy((void*)0x537bd0,original_crowd_parts[i].bytes,original_crowd_parts[i].size);
}
extern void yield_fixture_original(void);
extern void yield_fixture_invoke(void*,void*,const void*);
static u32 observed_player_commands,observed_yield_appends;
static void WIN observe_player_command(const void* manager,const void* raw,const void* queued) {
    (void)raw;
    CHECK(manager==(void*)0x6a2898&&!queued);
    ++observed_player_commands;
}
static void WIN observe_yield_append(const void* raw) {
    const u8* c=raw;
    CHECK((u32)c==get((void*)0x775008)-21&&get(c+4)==5&&get(c+8)==21&&c[12]==1);
    CHECK(word16(c+13)==3&&word16(c+15)==3&&word16(c+17)==2);
    ++observed_yield_appends;
}
static void yield_tests(void){
    /* Real original producer appends exactly one command; policy does not write
     * an actor, empty its queue or claim command delivery/movement completion. */
    for(u32 fault=0;fault<18;++fault){
#ifdef MNM_CROWD_ORIGINAL_HELPERS
        if(fault>=14&&fault<16)continue; /* Intentional callback mutations use synthetic peers. */
#endif
        yield_fixture();tick(105);tick(110);u32 before=get((void*)0x776010);
        if(fault==1)put(actor(1)+0x68,1);
        if(fault==2)put(actor(1)+0x174,1);
        if(fault==3)put(actor(1)+0x64c,3);
        if(fault==4)put((void*)0x762008,1);
        if(fault==5)put(actor(1)+0x906,3);
        if(fault==6)put(actor(1)+0x5ec,2);
        if(fault==7)++generations[1];
        if(fault==8)put(actor(1)+20,get(actor(1)+20)+1);
        if(fault==9)put(actor(0)+20,get(actor(0)+20)+1);
        if(fault==10){u8 c[21]={0};put(c+4,12);put(c+8,21);c[12]=1;yield_command((void*)0x6a2898,c);}
        if(fault==11)put((void*)0x775004,get((void*)0x77500c));
        if(fault==12)put(actor(1)+0x698,1);
        if(fault==13)yield_enabled=0;
        if(fault>=14&&fault<16)batch_mode=fault+1;
        if(fault==16)put(actor(1)+0xfc,1);
        if(fault==17)put(actor(1)+0xa8,24);
        tick(115);
        CHECK(get((void*)0x776010)==before+(fault==0));
        if(fault==11){tick(200);CHECK(yield_state.attempts==1&&get((void*)0x776010)==before);}
        if(!fault){
            const u8* c=(void*)(get((void*)0x775008)-21);
            CHECK(get(c)==0&&get(c+4)==5&&get(c+8)==21&&c[12]==1&&!c[19]&&!c[20]);
            CHECK(word16(c+13)==3&&word16(c+15)!=2&&word16(c+17)==2);
            CHECK(get(actor(1)+0x5ec)==1&&get(actor(1)+0x96b)==3&&get(actor(1)+0x96f)==2);
            tick(200);CHECK(get((void*)0x776010)==before+1);
        }
    }
    yield_fixture();yield_enabled=1;
    u8 c[21]={0};put(c+4,12);put(c+8,21);c[12]=1;
    u32 epoch=yield_intent[1];yield_state.watching=1;SetLastError(0x1234);
    command_readable=c;yield_command((void*)0x6a2898,c);CHECK(yield_intent[1]==epoch+1&&!yield_state.watching&&GetLastError()==0x1234);
    yield_own_command=c;yield_command((void*)0x6a2898,c);yield_own_command=0;CHECK(yield_intent[1]==epoch+1);
    epoch=yield_global_intent;put(c+4,1);yield_command((void*)0x6a2898,c);CHECK(yield_global_intent==epoch+1);
    thread_id=2;yield_command((void*)0x6a2898,c);CHECK(!yield_enabled);thread_id=1;
    /* Guarded fifth hook refuses before publishing any site on protection failure. */
    key_installed=0;anchors();yield_activation_mode=crowd_activation_mode="1";
    const u8 legal[]={0x53,0x56,0x57,0x8b,0x7c,0x24,0x1c,0x8b};
    const u8 occupancy[]={0x56,0x8b,0x74,0x24,0x18,0x57,0x8b,0x7c};
    const u8 line[]={0x83,0xec,0x2c,0x83,0xc8,0xff,0x53,0x8b};
    const u8 store[]={0xa3,0x30,0x48,0x6c,0};
    copy((void*)0x4f4900,legal,8);copy((void*)0x4f47d0,occupancy,8);copy((void*)0x4f4ba0,line,8);copy((void*)0x46b496,store,5);
    protect_calls=0;deny_protect=5;CHECK(!install()&&*(u8*)0x537bd0==0x8b&&get((void*)0x5c5dec)==0x46c070);
    protect_calls=deny_protect=0;CHECK(install()&&yield_enabled&&*(u8*)0x537bd0==0xe9);
    /* Invoke the actual detour and original producer body with an ordinary queued
     * player move; actor intent changes even before original delivery. */
    u32 saved_write=get((void*)0x775008),saved_used=get((void*)0x77500c),saved_count=get((void*)0x776010);
    put(c+4,12);put(c+8,21);c[12]=1;command_readable=c;
    SetLastError(0x1234);yield_fixture_invoke(&yield_fixture_original,baseline,c);
    CHECK(GetLastError()==0x1234);
    put((void*)0x775008,saved_write);put((void*)0x77500c,saved_used);put((void*)0x776010,saved_count);
    SetLastError(0x1234);yield_fixture_invoke((void*)0x537bd0,observed,c);
    CHECK(GetLastError()==0x1234);
    CHECK(memcmp(baseline,observed,36)==0&&memcmp(baseline+48,observed+48,512)==0);
    put(c+4,12);put(c+8,21);c[12]=1;epoch=yield_intent[1];
    typedef void (THIS *Submit)(void*,const void*);SetLastError(0x1234);
    crowd_combat_observer=observe_player_command;
    crowd_combat_yield_observer=observe_yield_append;
    command_readable=c;((Submit)0x537bd0)((void*)0x6a2898,c);
    CHECK(yield_intent[1]==epoch+1&&GetLastError()==0x1234);
    CHECK(observed_player_commands==1&&!observed_yield_appends);
    u32 old_global_intent=yield_global_intent;
    yield_command((void*)0x6a2898,0);
    CHECK(observed_player_commands==2&&!observed_yield_appends&&yield_global_intent==old_global_intent);
    /* Actual original producer: a yield replaces only the blocker order. */
    hold_enabled=1;hold_count=0;
    crowd_holds[1].state=HOLD_ARRIVED;crowd_holds[1].order=301;crowd_holds[1].session=session;
    crowd_holds[2].state=HOLD_ARRIVED;
    u32 before_append=get((void*)0x776010);epoch=yield_intent[1];
    CHECK(yield_submit(1,(MnmCrowdCell){3,3,2}));
    CHECK(get((void*)0x776010)==before_append+1&&yield_intent[1]==epoch);
    CHECK(!crowd_holds[1].state&&crowd_holds[2].state==HOLD_ARRIVED);
    CHECK(hold_count==1&&hold_rows[0][0]==2&&hold_rows[0][2]==301&&hold_rows[0][4]==1);
    CHECK(observed_player_commands==2&&observed_yield_appends==1);
    u32 saved_size=get((void*)0x775004);
    put((void*)0x775004,get((void*)0x77500c));
    CHECK(!yield_submit(1,(MnmCrowdCell){3,3,2}));
    CHECK(observed_player_commands==2&&observed_yield_appends==1);
    crowd_combat_observer=0;crowd_combat_yield_observer=0;
    put((void*)0x775004,saved_size);
    hold_enabled=0;crowd_holds[2].state=0;
    const u8 original_entry[]={0x8b,0x41,0x34,0x85,0xc0};copy((void*)0x537bd0,original_entry,5);
    command_readable=0;yield_enabled=1;yield_trace_requested=crowd_trace_requested=1;
    yield_trace_started=yield_records=crowd_trace_size=crowd_trace_closed=0;crowd_trace_fail=0;
    yield_open();CHECK(yield_file&&crowd_trace_size==16&&memcmp(crowd_trace_bytes,"MNMYELD1",8)==0);
    MnmIdleYieldRequest request;yield_zero(&request,sizeof(request));request.session=request.order=1;
    request.blocker=(MnmCrowdActor){1,1,1,2,{3,2,2},{3,2,2}};
    MnmIdleYieldPlan plan={1,1,{3,1,2}};u32 bytes=crowd_trace_size;
    for(u32 i=0;i<65;++i)yield_log(1,&request,&plan,1);
    CHECK(yield_records==64&&crowd_trace_size==bytes);yield_close();
    CHECK(crowd_trace_size==16+64*128+16&&memcmp(crowd_trace_bytes+16+64*128,"MNMEND01",8)==0);
    yield_trace_requested=yield_enabled=0;yield_activation_mode=crowd_activation_mode="";
}

static void held_approach_tests(void){
    for(u32 fault=0;fault<8;++fault){
#ifdef MNM_CROWD_ORIGINAL_HELPERS
        if(fault==6)continue;
#endif
        yield_fixture();
        hold_enabled=1;hold_count=0;
        const MnmCrowdCell goal={4,2,2};
        u8* blocker=actor(1);
        copy(blocker+8,&goal,12);copy(blocker+0x96b,&goal,12);copy(blocker+0xbc3,&goal,12);
        put(blocker+20,4*32);
        CrowdHold* h=crowd_holds+1;
        *h=(CrowdHold){.state=HOLD_MOVING,.session=session,.generation=generations[1],
            .order=301,.tick=100,.pool=get((void*)0x6def58),.owner=0,.type=14,
            .profile=get(blocker+0xac),.cells=get((void*)0x6c54dc),
            .terrain=get((void*)0x65660c),.width=1,.height=2,.goal=goal};
        CHECK(hold_check(1,blocker)&&hold_has_arrivals());
        u8* prior=(void*)(0x7a0000+12*(3+2*16+2*256));
        u8* occupied=prior+12;
        prior[10]=0;occupied[10]=1;put16(occupied+4,1);
        u8* mover=actor(0);
        MnmCrowdCell route[]={{3,2,3},{4,2,2},{5,2,3}};
        put(mover+0x97b,3);
        for(u32 i=0;i<3;++i)copy(mover+0x97f+i*28,route+i,12);
        if(!fault){
            /* A displaced width-two held actor can intersect a wrapped route
             * one layer above its old profile. Certify that conservatively. */
            const MnmCrowdCell shifted={15,15,0},wrapped={0,15,4},distant={8,8,4};
            copy(blocker+8,&shifted,12);
            CHECK(yield_route_near_hold(crowd_last_request.actors,&wrapped,1,crowd_last_request.dimensions));
            CHECK(!yield_route_near_hold(crowd_last_request.actors,&distant,1,crowd_last_request.dimensions));
            copy(blocker+8,&goal,12);
        }
        if(fault==1)hold_disarm(1);
        if(fault==2)put(blocker+0x68,1);
        if(fault==3)put(mover+0x97f,7);
        if(fault==4)put(blocker+0xbc3,5);
        if(fault==5){u8* blocked=prior+12*256;blocked[10]=1;put16(blocked+4,250);}
        if(fault==7)put((void*)0x762008,1);
        if(fault==6)batch_mode=16; /* The original helper peer changes the route. */
        jump_peer(0x537bd0,&yield_command_entry);
        u32 before=get((void*)0x776010);
        tick(105);
        CHECK(get((void*)0x776010)==before+(fault==0));
        if(!fault){
            const u8* command=(void*)(get((void*)0x775008)-21);
            CHECK(command[12]==1&&get(command+4)==5&&word16(command+13)==4&&word16(command+15)!=2);
            CHECK(!hold_has_arrivals()&&!h->state&&hold_count==2&&hold_rows[1][0]==2);
            tick(110);
            CHECK(get((void*)0x776010)==before+1);
        }
        hold_disarm(1);hold_enabled=0;yield_enabled=0;batch_mode=0;
    }
}

extern void nav_perf_fixture_original(void),nav_perf_fixture_invoke(void*,void*);
static void performance_tests(void){
    const u8 marker[]={0x89,0xbe,0x62,0xfd,0,0},store[]={0xa3,0x30,0x48,0x6c,0};
    setup();selection_only=0;copy((void*)0x46b45f,marker,6);copy((void*)0x46b496,store,5);
    perf_requested=1;perf_trace_size=perf_trace_closed=nav_perf_count=nav_perf_owner=nav_perf_failed=nav_perf_foreign=nav_perf_dropped=0;
    for(u32 i=0;i<6;++i){*(u8*)(0x46b45f+i)^=1;CHECK(!nav_perf_configure());*(u8*)(0x46b45f+i)^=1;}
    for(u32 i=0;i<5;++i){*(u8*)(0x46b496+i)^=1;CHECK(!nav_perf_configure());*(u8*)(0x46b496+i)^=1;}
    CHECK(nav_perf_configure()&&nav_perf_count==128&&perf_trace_size==64); /* Calibration buffered. */
    *(u8*)0x46b465=0xc3;SetLastError(0xabc);
    nav_perf_fixture_invoke(nav_perf_fixture_original,baseline);
    nav_perf_fixture_invoke(nav_perf_sequence_entry,observed);
    CHECK(GetLastError()==0xabc&&get((void*)(0x6cbb78+0xfd62))==0x3456789a);
    CHECK(memcmp(baseline,observed,36)==0&&memcmp(baseline+48,observed+48,512)==0);
    CHECK(nav_perf_count==129&&nav_perf_rows[128][1]==3&&nav_perf_rows[128][19]==4&&nav_perf_owner==1);
    batch_mode=0;CHECK(click(0,0,0)==0xabcdef&&GetLastError()==0x9090);
    CHECK(nav_perf_count==130&&nav_perf_rows[129][1]==2&&nav_perf_rows[129][15]>0);
    u32 start[2];CHECK(nav_perf_start(start));thread_id=2;nav_perf_record(1,start);thread_id=1;
    CHECK(nav_perf_foreign==1&&nav_perf_count==130);nav_perf_foreign=0;
    u32 saved=nav_perf_count;nav_perf_count=NAV_PERF_LIMIT;nav_perf_record(1,start);
    CHECK(nav_perf_dropped==1);nav_perf_count=saved;nav_perf_dropped=0;
    CHECK(perf_trace_size==64);nav_perf_close();
    CHECK(!nav_perf_file&&perf_trace_size==64+saved*96+32&&perf_trace_closed==1);
    CHECK(memcmp(perf_trace_bytes+perf_trace_size-32,"MNMNPEND",8)==0);
    /* Profiling baseline still installs the common tick hook with navigation off. */
    copy((void*)0x46b45f,marker,6);copy((void*)0x46b496,store,5);key_installed=0;anchors();activation_mode="1";
    crowd_activation_mode="";yield_activation_mode="";perf_trace_size=0;nav_perf_count=0;
    protect_calls=deny_protect=0;CHECK(install()&&!crowd_enabled&&nav_perf_file&&*(u8*)0x46b496==0xe9&&*(u8*)0x46b45f==0xe9);
    nav_perf_close();
    copy((void*)0x46b45f,marker,6);copy((void*)0x46b496,store,5);key_installed=0;anchors();
    activation_mode="1";perf_control_requested=1;perf_trace_size=nav_perf_count=nav_perf_owner=0;
    protect_calls=0;CHECK(install()&&nav_perf_control&&!crowd_enabled&&*(u8*)0x46b496==0xa3&&*(u8*)0x46b45f==0x89);
    SetLastError(0x456);CHECK(key((void*)0x6cbb78,0,0x100,122,0)==1&&GetLastError()==0x456&&nav_perf_count==1&&nav_perf_rows[0][1]==5);
    CHECK(key((void*)0x6cbb78,0,0x101,122,0)==1&&nav_perf_count==1);
    CHECK(key((void*)0x6cbb78,0,0x100,122,0x40000000)==1&&nav_perf_count==1);
    nav_perf_close();perf_requested=perf_control_requested=nav_perf_control=0;
    /* Optional stage observer: guards, exact tail forwarding/return PC and
     * full independent-original CPU state in both active/fast paths. */
    perf_requested=perf_stage_requested=1;perf_control_requested=0;nav_perf_control=0;
    perf_trace_size=nav_perf_count=nav_perf_owner=nav_perf_failed=0;
    for(u32 i=0;i<4;++i)copy((void*)nav_stage_sites[i].site,nav_stage_sites[i].bytes,5);
    for(u32 i=0;i<3;++i)copy((void*)nav_stage_returns[i].site,nav_stage_returns[i].bytes,nav_stage_returns[i].size);
    for(u32 i=0;i<4;++i)for(u32 j=0;j<5;++j){
        *(u8*)(nav_stage_sites[i].site+j)^=1;CHECK(!nav_perf_configure());*(u8*)(nav_stage_sites[i].site+j)^=1;
    }
    for(u32 i=0;i<3;++i)for(u32 j=0;j<nav_stage_returns[i].size;++j){
        *(u8*)(nav_stage_returns[i].site+j)^=1;CHECK(!nav_perf_configure());*(u8*)(nav_stage_returns[i].site+j)^=1;
    }
    CHECK(nav_perf_configure()&&nav_perf_stages&&get(perf_trace_bytes+8)==3&&get(perf_trace_bytes+28)==8);
    extern void nav_stage_fixture_peer(void);extern u32 nav_stage_fixture_pc,nav_stage_fixture_calls;
    void(*entries[])(void)={nav_entry_animation,nav_entry_queue,nav_entry_pacer};
    u32 targets[]={0x464ec0,0x5002a0,0x4e3e40};
    for(u32 i=0;i<3;++i){
        jump_peer(targets[i],nav_stage_fixture_peer);
        for(u32 mode=0;mode<2;++mode){
            nav_perf_stage_active=mode;u32 before=nav_perf_count,calls=nav_stage_fixture_calls;
            SetLastError(0xabc);nav_perf_fixture_invoke((void*)targets[i],baseline);u32 pc=nav_stage_fixture_pc;
            nav_perf_fixture_invoke(entries[i],observed);
            CHECK(nav_stage_fixture_calls==calls+2&&nav_stage_fixture_pc==pc&&GetLastError()==0xabc);
            CHECK(memcmp(baseline,observed,36)==0&&memcmp(baseline+48,observed+48,512)==0);
            CHECK(nav_perf_count==before+mode);
            if(mode)CHECK(nav_perf_rows[before][1]==i+6&&nav_perf_rows[before][21]==56&&nav_perf_rows[before][10]);
        }
    }
    /* Actual displaced MOVs followed by an independent continuation peer.
     * The post-call hook must preserve every other original state component. */
    void(*returns[])(void)={nav_entry_queue_return,nav_entry_queue_alternate_return,nav_entry_pacer_return};
    for(u32 i=0;i<3;++i){
        jump_peer(nav_stage_returns[i].resume,nav_stage_fixture_peer);
        for(u32 mode=0;mode<2;++mode){
            copy((void*)nav_stage_returns[i].site,nav_stage_returns[i].bytes,nav_stage_returns[i].size);
            nav_perf_stage_active=mode;u32 before=nav_perf_count,calls=nav_stage_fixture_calls;
            SetLastError(0xabc);nav_perf_fixture_invoke((void*)nav_stage_returns[i].site,baseline);u32 pc=nav_stage_fixture_pc;
            jump_peer(nav_stage_returns[i].site,returns[i]);nav_perf_fixture_invoke((void*)nav_stage_returns[i].site,observed);
            CHECK(nav_stage_fixture_calls==calls+2&&nav_stage_fixture_pc==pc&&GetLastError()==0xabc);
            CHECK(memcmp(baseline,observed,36)==0&&memcmp(baseline+48,observed+48,512)==0);
            CHECK(nav_perf_count==before+mode);
            if(mode)CHECK(nav_perf_rows[before][1]==(i==2?11:10));
        }
    }
    nav_perf_stage_active=0;u32 before=nav_perf_count;
    CHECK(key((void*)0x6cbb78,0,0x100,123,0)==1&&nav_perf_stage_active&&nav_perf_rows[before][1]==9);
    CHECK(key((void*)0x6cbb78,0,0x101,123,0)==1&&nav_perf_count==before+1);
    CHECK(key((void*)0x6cbb78,0,0x100,123,0x40000000)==1&&nav_perf_count==before+1);
    CHECK(key((void*)0x6cbb78,0,0x100,123,0)==1&&!nav_perf_stage_active);
    nav_perf_close();perf_trace_size=nav_perf_count=nav_perf_owner=0;
    for(u32 i=0;i<4;++i)copy((void*)nav_stage_sites[i].site,nav_stage_sites[i].bytes,5);
    for(u32 i=0;i<3;++i)copy((void*)nav_stage_returns[i].site,nav_stage_returns[i].bytes,nav_stage_returns[i].size);
    copy((void*)0x46b45f,marker,6);copy((void*)0x46b496,store,5);key_installed=0;anchors();protect_calls=0;
    track_protections=1;protection_count=0;
    CHECK(install()&&nav_perf_stages);
    for(u32 i=0;i<protection_count;++i)CHECK(protection_values[i]==0x20);
    track_protections=0;
    for(u32 i=0;i<4;++i)CHECK(*(u8*)nav_stage_sites[i].site==0xe8&&get((void*)(nav_stage_sites[i].site+1))!=(u32)(nav_stage_sites[i].target-nav_stage_sites[i].site-5));
    for(u32 i=0;i<3;++i){
        CHECK(*(u8*)nav_stage_returns[i].site==0xe9);
        if(nav_stage_returns[i].size==6)CHECK(*(u8*)(nav_stage_returns[i].site+5)==0x90);
    }
    nav_perf_close();
    perf_early_requested=perf_evaluator_requested=perf_energy_requested=1;
    perf_trace_size=nav_perf_count=nav_perf_owner=0;
    for(u32 i=0;i<4;++i)copy((void*)nav_stage_sites[i].site,nav_stage_sites[i].bytes,5);
    for(u32 i=0;i<3;++i)copy((void*)nav_stage_returns[i].site,nav_stage_returns[i].bytes,nav_stage_returns[i].size);
    copy((void*)0x46b45f,marker,6);copy((void*)0x46b496,store,5);
    for(u32 i=NAV_EARLY_DETAIL_FIRST;i<NAV_DETAIL_COUNT;++i){
        const u32 site=nav_detail_sites[i].site,size=nav_detail_sites[i].size;
        copy((void*)site,nav_detail_sites[i].bytes,size);
        for(u32 j=0;j<size;++j){
            *(u8*)(site+j)^=1;CHECK(!nav_perf_configure());*(u8*)(site+j)^=1;
        }
    }
    key_installed=0;anchors();protect_calls=0;
    CHECK(install()&&nav_perf_early&&nav_perf_evaluator&&get(perf_trace_bytes+8)==12);
    for(u32 i=NAV_EARLY_DETAIL_FIRST;i<NAV_DETAIL_COUNT;++i){
        const u32 site=nav_detail_sites[i].site,size=nav_detail_sites[i].size;
        CHECK(*(u8*)site==nav_detail_sites[i].opcode&&get((void*)(site+1))==(u32)nav_detail_entries[i]-site-5);
        for(u32 j=5;j<size;++j)CHECK(*(u8*)(site+j)==0x90);
        copy((void*)site,nav_detail_sites[i].bytes,size);
    }
    nav_perf_stage_active=1;before=nav_perf_count;
    put((void*)0x6c4830,500);nav_perf_world_advanced();
    CHECK(nav_perf_count==before+1&&nav_perf_rows[before][1]==26&&nav_perf_rows[before][2]==500);
    nav_perf_stage_active=0;nav_perf_close();perf_early_requested=perf_evaluator_requested=perf_energy_requested=0;
    /* Deny each of the twelve active protection acquisitions. Nothing is
     * published; overlapping pages must all return to their prior RX policy. */
    for(u32 denied=1;denied<=12;++denied){
        copy((void*)0x46b45f,marker,6);copy((void*)0x46b496,store,5);key_installed=0;anchors();
        for(u32 i=0;i<4;++i)copy((void*)nav_stage_sites[i].site,nav_stage_sites[i].bytes,5);
        for(u32 i=0;i<3;++i)copy((void*)nav_stage_returns[i].site,nav_stage_returns[i].bytes,nav_stage_returns[i].size);
        perf_trace_size=nav_perf_count=nav_perf_owner=0;protect_calls=protection_count=0;deny_protect=denied;track_protections=1;
        CHECK(!install()&&get((void*)0x5c5dec)==0x46c070);
        for(u32 i=0;i<4;++i)CHECK(memcmp((void*)nav_stage_sites[i].site,nav_stage_sites[i].bytes,5)==0);
        for(u32 i=0;i<3;++i)CHECK(memcmp((void*)nav_stage_returns[i].site,nav_stage_returns[i].bytes,nav_stage_returns[i].size)==0);
        for(u32 i=0;i<protection_count;++i)CHECK(protection_values[i]==0x20);
        nav_perf_close();
    }
    track_protections=deny_protect=0;
    perf_requested=perf_stage_requested=nav_perf_stages=nav_perf_stage_active=0;
    jump_peer(0x46b496,&crowd_tick_entry); /* Restore the tick fixture for following yield tests. */
}

static unsigned hold_original_calls,hold_original_slot;
static u32 THIS hold_original_peer(void* p){
    ++hold_original_calls;hold_original_slot=get(p);return 17;
}

static void hold_tests(void){
    setup();key_installed=0;anchors();
    activation_mode=crowd_activation_mode=hold_activation_mode="1";
    const u8 legal[]={0x53,0x56,0x57,0x8b,0x7c,0x24,0x1c,0x8b};
    const u8 occupancy[]={0x56,0x8b,0x74,0x24,0x18,0x57,0x8b,0x7c};
    const u8 line[]={0x83,0xec,0x2c,0x83,0xc8,0xff,0x53,0x8b};
    const u8 store[]={0xa3,0x30,0x48,0x6c,0};
    copy((void*)0x4f4900,legal,8);copy((void*)0x4f47d0,occupancy,8);
    copy((void*)0x4f4ba0,line,8);copy((void*)0x46b496,store,5);
    copy((void*)0x518585,hold_call_bytes,sizeof(hold_call_bytes));
    *(u8*)0x51858d^=1;
    CHECK(!install()&&*(u8*)0x537bd0==0x8b&&get((void*)0x5c5dec)==0x46c070);
    *(u8*)0x51858d^=1;
    protect_calls=0;deny_protect=6;
    CHECK(!install()&&*(u8*)0x537bd0==0x8b&&same(0x518585,hold_call_bytes,sizeof(hold_call_bytes)));
    protect_calls=deny_protect=0;
    CHECK(install()&&hold_enabled&&!yield_enabled&&*(u8*)0x537bd0==0xe9);
    jump_peer(0x51db30,&hold_original_peer);
    *(u8*)0x51858e=*(u8*)0x518597=0xc3;
    typedef u32 (THIS *Selector)(void*);
    Selector invoke=(Selector)0x518585;
    u8* p=actor(2);
    put(p+0x64c,UINT32_MAX);put(p+0x6a8,UINT32_MAX);
    put(p+0x8f9,0x762000);put((void*)0x762008,0);
    put((void*)0x6c4830,110);
    const MnmCrowdCell goal=crowd_cell(p+8);
    CrowdFrame f={0};
    f.request=(MnmCrowdRequest){.session=session,.order=37,.count=1};
    f.request.actors[0]=(MnmCrowdActor){2,generations[2],1,2,{1,2,2},{1,2,2}};
    f.request.actors[0].width=get((void*)(get(p+0xac)+8));
    f.request.actors[0].height=get((void*)(get(p+0xac)+12));
    f.pool=get((void*)0x6def58);f.owner=get((void*)0x644520);
    f.profiles[0]=get(p+0xac);f.cells=get((void*)0x6c54dc);f.terrain=get((void*)0x65660c);
    copy(p+0x96b,&goal,12);copy(p+0xbc3,&goal,12);
    CHECK(capture());
    hold_count=hold_overflow=0;
    hold_arm(&f,0,goal,100);
    CHECK(crowd_holds[2].state==HOLD_PENDING&&invoke(p)==17&&hold_original_slot==2&&hold_original_calls==1);
    u8 world_control[12]={0};put(world_control+8,12);
    for(u32 opcode=26;opcode<=27;++opcode){
        put(world_control+4,opcode);
        command_readable=world_control;
        yield_command((void*)0x6a2898,world_control);
        command_readable=0;
        CHECK(crowd_holds[2].state==HOLD_PENDING);
    }
    put(p+0x5ec,2);
    hold_sample(f.pool,110);
    CHECK(crowd_holds[2].state==HOLD_MOVING);
    /* The entry must forward exact registers and FX state without touching a
     * pointer outside the pool, an unarmed slot or a non-slot pool address. */
    static u8 baseline[560] __attribute__((aligned(16))),observed[560] __attribute__((aligned(16)));
    *(u8*)0x51db30=0xc3;
    const u32 excluded[]={0x11223344,(u32)actor(0),(u32)p+1,(u32)actor(256),f.pool-0xe4b};
    for(u32 i=0;i<sizeof(excluded)/sizeof(*excluded);++i){
        crowd_fixture_invoke((void*)0x51db30,baseline,17,excluded[i]);
        crowd_fixture_invoke(&hold_entry,observed,17,excluded[i]);
        CHECK(memcmp(baseline,observed,36)==0&&memcmp(baseline+48,observed+48,512)==0);
    }
    put(p+0x5ec,1);
    crowd_fixture_invoke((void*)0x51db30,baseline,0,(u32)p);
    crowd_fixture_invoke(&hold_entry,observed,0,(u32)p);
    CHECK(memcmp(baseline,observed,36)==0&&memcmp(baseline+48,observed+48,512)==0);
    CHECK(hold_count==1&&crowd_holds[2].state==HOLD_ARRIVED);
    jump_peer(0x51db30,&hold_original_peer);
    SetLastError(0x172);
    CHECK(!invoke(p)&&GetLastError()==0x172&&hold_original_calls==1&&hold_count==1);
    CHECK(!invoke(p)&&hold_count==1&&hold_rows[0][2]==37&&hold_rows[0][4]==2);
    put(world_control+4,26);
    command_readable=world_control;
    yield_command((void*)0x6a2898,world_control);
    command_readable=0;
    CHECK(!invoke(p)&&hold_count==1);
    u8 c[21]={0};put(c+4,5);put(c+8,21);c[12]=2;command_readable=c;
    yield_command((void*)0x6a2898,c);command_readable=0;
    CHECK(invoke(p)==17&&hold_count==2&&hold_rows[1][0]==2);
    for(u32 fault=0;fault<7;++fault){
        hold_arm(&f,0,goal,100);crowd_holds[2].state=HOLD_MOVING;
        if(fault==0)++generations[2];
        if(fault==1)put(p+0x906,0);
        if(fault==2)put((void*)0x762008,1);
        if(fault==3)put(p+0xfc,1);
        if(fault==4)put(p+0xa8,0);
        if(fault==5)put(p+0xbc3,(u32)goal.x-1);
        if(fault==6)put((void*)0x65660c,0);
        CHECK(invoke(p)==17&&!crowd_holds[2].state&&hold_count==2);
        generations[2]=f.request.actors[0].generation;
        put(p+0x906,UINT32_MAX);put((void*)0x762008,0);put(p+0xfc,0);put(p+0xa8,14);
        put(p+0xbc3,(u32)goal.x);put((void*)0x65660c,f.terrain);
    }
    hold_arm(&f,0,goal,100);
    crowd_holds[2].state=HOLD_ARRIVED;
    put(world_control,1);
    command_readable=world_control;
    yield_command((void*)0x6a2898,world_control);
    command_readable=0;
    CHECK(!crowd_holds[2].state&&hold_count==3);
    copy((void*)0x537bd0,original_crowd_parts[4].bytes,original_crowd_parts[4].size);
    hold_activation_mode=crowd_activation_mode="";hold_enabled=0;
}

static void hold_rapid_groups(void) {
    fresh_tracking();
    hold_enabled=1;
    CrowdFrame frame={0};
    copy(&frame.request,&crowd_last_request,sizeof(frame.request));
    frame.pool=get((void*)0x6def58);
    frame.owner=snapshot.owner;
    frame.cells=get((void*)0x6c54dc);
    frame.terrain=get((void*)0x65660c);
    frame.request.order=crowd_last_request.order-1;
    for(u32 slot=0;slot<4;++slot){
        if(slot==2)frame.request.order=crowd_last_request.order;
        frame.profiles[slot]=get(actor(slot)+0xac);
        hold_arm(&frame,slot,crowd_last_plan.goals[slot],100);
        CHECK(crowd_holds[slot].state==HOLD_PENDING);
        put(actor(slot)+0x5ec,2);
    }
    for(u32 i=0;i<2;++i){
        crowd_last_request.actors[i]=crowd_last_request.actors[i+2];
        crowd_progress[i]=crowd_progress[i+2];
        crowd_last_plan.goals[i]=crowd_last_plan.goals[i+2];
    }
    crowd_last_request.count=2;
    crowd_last_sample=104;
    put((void*)0x6c4830,105);
    crowd_sample();
    CHECK(crowd_holds[0].state==HOLD_MOVING&&crowd_holds[1].state==HOLD_MOVING);
    CHECK(crowd_holds[2].state==HOLD_MOVING&&crowd_holds[3].state==HOLD_MOVING);
    hold_arm(&frame,0,crowd_cell(actor(0)+0x96b),105);
    CHECK(crowd_holds[0].state==HOLD_PENDING);
    crowd_tracking=0; /* A later refused right-click retires cohort tracing. */
    put((void*)0x6c4830,110);
    crowd_sample();
    CHECK(crowd_holds[0].state==HOLD_MOVING&&!crowd_tracking);
    hold_enabled=0;
}
