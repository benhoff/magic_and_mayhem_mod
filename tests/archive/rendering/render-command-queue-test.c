#define main legacy_writer_main
#include "render-command-writer-test.c"
#undef main
static void ring_reset_version(u32 version){
    check(!command_queue);reset();command_channel_refused=0;env=1;mapped_size=MNM_RENDER_COMMANDS_V2_SIZE;
    memcpy(storage,version==3?MNM_RENDER_COMMANDS_V3_MAGIC:MNM_RENDER_COMMANDS_V2_MAGIC,8);storage[2]=version;storage[3]=mapped_size;
    command_queue_written=command_queue_read=command_queue_end=command_queue_failure=0;command_queue_draining=0;
    command_queue_timeout=command_queue_armed=command_queue_since=command_queue_ack=command_queue_timed_out=0;
    command_queue_peak=command_queue_full=command_queue_blocked=clock_ms=0;
    command_channel_init();check(command_channel==storage && command_queue && storage[6]==1);
}
static void ring_reset(void){ring_reset_version(2);}
static void check_visible_wake(void* address){
    check(address==&command_queue_written);
    check(__atomic_load_n(&command_queue_written,__ATOMIC_ACQUIRE)==3);
    check(command_queue[0]==0x12 && command_queue[1]==0x34 && command_queue[2]==0x56);
}
static u32 deadline_race;
static void deadline_peer_progress(void){
    clock_probe=0;
    if(deadline_race==0)storage[9]=command_ring.published;
    else if(deadline_race==1 || deadline_race==5)storage[9]=command_ring.acknowledged+32;
    else if(deadline_race==2)storage[8]=1;
    else if(deadline_race==3)storage[9]=command_ring.published+1;
    else if(deadline_race==4)++storage[4];
}
static void deadline_recheck_cases(const u8* input){
    for(u32 mode=0;mode<7;++mode){
        ring_reset_version(mode==5?3:2);command_queue_timeout=100;
        if(mode==5){command_ring.published=command_ring.acknowledged=storage[5]=storage[9]=0xfffffff0u;}
        check(command_channel_append(input,64,0,0,0,0));
        if(mode==6)check(command_queue_watch());else command_channel_pump();
        clock_ms=100;deadline_race=mode;clock_probe=deadline_peer_progress;
        command_channel_pump();clock_probe=0;
        const u32 expected=mode<=1||mode==5?0:mode==2?3:mode<=4?5:4;
        int passed=command_queue_failure==expected;
        if(!mode)passed=passed&&!command_queue_armed&&storage[6]==1;
        if(mode==1 || mode==5)passed=passed&&command_queue_since==100&&storage[6]==1;
        printf("{\"watchdog_case\":%u,\"success\":%s,\"reason\":%u,\"expected_reason\":%u}\n",mode,passed?"true":"false",command_queue_failure,expected);
        check(passed);
        if(mode==1 || mode==5){clock_ms=200;command_channel_pump();check(command_queue_failure==4&&command_queue_timed_out);}
        command_channel_close();
    }
}
static void scheduling_gap_cases(const u8* input){
    for(u32 mode=0;mode<6;++mode){
        ring_reset_version(mode==1?3:2);command_queue_timeout=5000;
        if(mode==1)clock_ms=0xfffffe00u;
        check(command_channel_append(input,64,0,0,0,0));command_channel_pump();
        const u32 before=clock_ms;clock_ms+=60000;
        if(mode==2)storage[8]=1;
        if(mode==3)storage[9]=65;
        if(mode==4)++storage[4];
        if(mode==5)storage[6]=3,storage[7]=MNM_RENDER_COMMANDS_V2_REASON_OVERFLOW;
        command_channel_pump();
        if(mode>=2)check(command_queue_failure==(mode==2?3u:mode==5?1u:5u));
        else{
            check(!command_queue_failure && command_queue_since==before+60000);
            /* No ACK after resume still fails after five seconds of regularly
             * scheduled service; unsigned tick rollover preserves the budget. */
            for(u32 i=0;i<49;++i){clock_ms+=100;command_channel_pump();check(!command_queue_failure);}
            clock_ms+=100;command_channel_pump();check(command_queue_failure==4 && command_queue_timed_out);
        }
        command_channel_close();
    }
    ring_reset();command_queue_timeout=5000;
    check(command_channel_append(input,64,0,0,0,0));command_channel_pump();
    clock_ms+=60000;command_channel_pump();check(!command_queue_failure);
    storage[9]=64;command_channel_end();command_channel_pump();check(storage[6]==2 && !command_queue_failure);
    command_channel_close();
}
#ifndef QUEUE_TEST_MAIN
#define QUEUE_TEST_MAIN main
#endif
int QUEUE_TEST_MAIN(void){
    legacy_writer_main();ring_reset();
    const u8 notify_bytes[3]={0x12,0x34,0x56};wake_calls=0;wake_probe=check_visible_wake;last_error=0x73;
    check(command_channel_append(notify_bytes,1,notify_bytes+1,2,0,0));
    check(wake_calls==1 && last_error==0x73);
    check(command_channel_append(0,0,0,0,0,0));check(wake_calls==1 && last_error==0x73);
    wake_probe=0;command_channel_close();ring_reset();u32 length=2*1024*1024+123;
    u8* input=malloc(COMMAND_QUEUE_CAPACITY);check(input!=0);
    for(u32 i=0;i<length;++i)input[i]=(u8)(i*13+31);
    check(command_channel_append(input,17,input+17,length-17,0,0));memset(input,0xa5,length);command_channel_end();
    last_error=0x88;command_channel_pump();check(last_error==0x88 && storage[5]==MNM_RENDER_COMMANDS_V2_CAPACITY && storage[6]==1);
    command_channel_pump();check(storage[5]==MNM_RENDER_COMMANDS_V2_CAPACITY && storage[6]==1);
    struct mnm_ring_reader reader;check(mnm_ring_reader_bind(&reader,storage,mapped_size));u8 bytes[65536];u32 count=0;
    while(count<length){int n=mnm_ring_read(&reader,bytes,sizeof(bytes));check(n>=0);for(int i=0;i<n;++i)check(bytes[i]==(u8)((count+(u32)i)*13+31));count+=(u32)n;command_channel_pump();}
    check(mnm_ring_read(&reader,bytes,1)==0 && reader.state==2 && storage[5]==length && storage[9]==length);
    command_channel_close();check(!command_queue && !command_channel && storage[6]==2);
    ring_reset();check(command_channel_append(input,COMMAND_QUEUE_CAPACITY,0,0,0,0));check(!command_channel_append(input,1,0,0,0,0));
    command_channel_fail(MNM_RENDER_COMMANDS_V2_REASON_INVALID);command_channel_pump();check(storage[6]==3 && storage[7]==1 && storage[5]==0);command_channel_close();
    ring_reset();check(command_channel_append(input,length,0,0,0,0));storage[8]=1;command_channel_pump();check(storage[6]==3 && storage[7]==3 && storage[5]==0);command_channel_close();
    ring_reset();check(command_channel_append(input,length,0,0,0,0));command_channel_end();command_channel_close();check(storage[6]==3 && storage[7]==4 && !command_queue);
    ring_reset();command_queue_draining=1;check(command_channel_append(input,123,0,0,0,0));command_channel_pump();check(storage[5]==0);command_queue_draining=0;command_channel_pump();check(storage[5]==123);command_channel_close();
    ring_reset();check(mnm_ring_reader_bind(&reader,storage,mapped_size));count=0;
    for(u32 batch=0;batch<17;++batch){
        u32 target=count+length;for(u32 i=0;i<length;++i)input[i]=(u8)((count+i)*13+31);
        check(command_channel_append(input,length,0,0,0,0));memset(input,0xa5,length);command_channel_pump();
        while(count<target){int n=mnm_ring_read(&reader,bytes,sizeof(bytes));check(n>=0);for(int i=0;i<n;++i)check(bytes[i]==(u8)((count+(u32)i)*13+31));count+=(u32)n;command_channel_pump();}
    }
    command_channel_end();command_channel_pump();check(mnm_ring_read(&reader,bytes,1)==0 && reader.state==2 && count>COMMAND_QUEUE_CAPACITY);command_channel_close();
    reset();command_channel_refused=0;memcpy(storage,MNM_RENDER_COMMANDS_V2_MAGIC,8);storage[2]=2;storage[3]=MNM_RENDER_COMMANDS_V2_SIZE;fail_alloc=1;
    command_channel_init();check(!command_queue && storage[6]==3 && storage[7]==1 && !command_channel_append(input,1,0,0,0,0));command_channel_close();fail_alloc=0;
    /* Filesystem identity is required before a v2 claim; failed/zero IDs
     * cannot create a recoverable transport or mutate the ready ring. */
    for(u32 mode=1;mode<=4;++mode){
        reset();command_channel_refused=0;memcpy(storage,MNM_RENDER_COMMANDS_V2_MAGIC,8);
        storage[2]=2;storage[3]=MNM_RENDER_COMMANDS_V2_SIZE;identity_mode=mode;
        command_channel_init();check(!command_queue && !command_channel && command_channel_refused && storage[6]==0 && !storage[5]);
    }
    identity_mode=0;
    /* Empty private queue still watches outstanding bytes and cancellation. */
    ring_reset();command_queue_timeout=100;check(command_channel_append(input,64,0,0,0,0));command_channel_pump();
    check(command_queue_read==command_queue_written && command_queue_peak==64);clock_ms=99;command_channel_pump();check(storage[6]==1);
    clock_ms=100;last_error=0x77;command_channel_pump();check(last_error==0x77 && storage[6]==3 && storage[7]==4 && command_queue_timed_out);command_channel_close();
    /* Actual ACK progress resets the deadline; more producer traffic does not. */
    ring_reset();command_queue_timeout=100;check(command_channel_append(input,64,0,0,0,0));command_channel_pump();
    clock_ms=90;storage[9]=32;command_channel_pump();clock_ms=180;check(command_channel_append(input,64,0,0,0,0));command_channel_pump();check(storage[6]==1);
    clock_ms=190;command_channel_pump();check(storage[6]==3 && storage[7]==4);command_channel_close();
    ring_reset();command_queue_timeout=100;check(command_channel_append(input,64,0,0,0,0));command_channel_pump();
    storage[9]=64;clock_ms=1000;command_channel_pump();check(storage[6]==1 && !command_queue_armed);clock_ms=4000;command_channel_pump();check(storage[6]==1);command_channel_end();command_channel_pump();command_channel_close();check(storage[6]==2);
    ring_reset();check(command_channel_append(input,64,0,0,0,0));command_channel_pump();storage[8]=1;command_channel_pump();check(storage[6]==3 && storage[7]==3 && command_queue_failure==3);command_channel_close();
    ring_reset();check(command_channel_append(input,64,0,0,0,0));command_channel_pump();storage[9]=65;command_channel_pump();check(storage[6]==3 && storage[7]==5);command_channel_close();
    ring_reset();command_queue_timeout=100;clock_ms=0xffffffd0u;check(command_channel_append(input,64,0,0,0,0));command_channel_pump();clock_ms=0x34;command_channel_pump();check(storage[6]==3 && storage[7]==4);command_channel_close();
    /* Bounded/default v2 does not acquire the continuous stall deadline. */
    ring_reset();check(command_channel_append(input,64,0,0,0,0));command_channel_pump();clock_ms=9000;command_channel_pump();check(storage[6]==1);command_channel_close();
    continuous_env="1";
    const char* settings[]={"10","5000","0","5001","oops","999999999999999999","000150"};
    u32 expected[]={10,5000,5000,5000,5000,5000,150};
    for(u32 i=0;i<7;++i){stall_env=settings[i];ring_reset();check(command_queue_timeout==expected[i]);command_channel_close();}
    continuous_env=stall_env=0;
    deadline_recheck_cases(input);
    scheduling_gap_cases(input);
    free(input);puts("{\"success\":true,\"queue_cases\":32,\"watchdog_cases\":7,\"scheduling_gap_cases\":7,\"bytes\":2097275,\"queue_wrap_bytes\":35653675}");return 0;
}
