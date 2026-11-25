/* Actual adapter in a synthetic i386 address space. Optional unchanged original
 * map helpers replace the three geometry peers; original World is not running. */
#define MNM_RTS_TEST_MAIN controls_regression_main
#include "rts-controls-bridge-test.c"
static unsigned batch_mode,geometry_calls,entry_error,original_calls;
static u8 produced[4*21];
#ifdef MNM_CROWD_ORIGINAL_HELPERS
#include "original-crowd-helpers.h"
#endif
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
    crowd_trace_started=1;crowd_tracking=0;crowd_enabled=1;selection_only=1;enabled=1;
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
        put(p+0xa8,14);put(p+0xac,0x761000);put(p+0x104,0);p[0x723]=0;put(p+0x5ec,1);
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
int main(void) {
    controls_regression_main();
#ifdef MNM_CROWD_ORIGINAL_HELPERS
    for(unsigned i=0;i<sizeof(original_crowd_parts)/sizeof(*original_crowd_parts);++i)
        copy((void*)original_crowd_parts[i].address,original_crowd_parts[i].bytes,original_crowd_parts[i].size);
#endif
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
    CHECK(click(0,0,0)==0xabcdef&&crowd_trace_size==16+4*128);
    CHECK(memcmp(crowd_trace_bytes,"MNMCRWD1",8)==0&&get(crowd_trace_bytes+8)==1&&get(crowd_trace_bytes+12)==128);
    CHECK(get(crowd_trace_bytes+16)==1&&get(crowd_trace_bytes+20)==1&&get(crowd_trace_bytes+16+23*4)==MNM_CROWD_SPREAD);
    crowd_records=4095;crowd_log(1,0,MNM_CROWD_SPREAD);
    CHECK(crowd_records==4096&&!crowd_file&&crowd_trace_closed);
    unsigned log_size=crowd_trace_size;crowd_log(1,0,MNM_CROWD_SPREAD);CHECK(crowd_trace_size==log_size);
    crowd_records=crowd_trace_started=0;crowd_trace_fail=1;
    CHECK(click(0,0,0)==0xabcdef&&crowd_last_plan.result==MNM_CROWD_SPREAD&&!crowd_file);
#ifdef MNM_CROWD_ORIGINAL_HELPERS
    for(unsigned i=0;i<sizeof(original_crowd_parts)/sizeof(*original_crowd_parts);++i)
        CHECK(memcmp((void*)original_crowd_parts[i].address,original_crowd_parts[i].bytes,original_crowd_parts[i].size)==0);
#endif
    printf("{\"success\":true,\"checks\":%u,\"scope\":\"crowd adapter command preservation and refusal\"}\n",checks);
    return 0;
}
