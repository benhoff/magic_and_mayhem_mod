/* Actual controls adapter with authored memory and explicit original-service
 * peers. Existing controls checks run first; no live original game claim. */
#define MNM_RTS_TEST_MAIN controls_regression_main
#include "rts-controls-bridge-test.c"
static u32 wire[32]={MNM_IDLE_CREATURES_MAGIC0,MNM_IDLE_CREATURES_MAGIC1,1,MNM_IDLE_CREATURES_BYTES};
static void poll_idle(void){
    error_value=0x1234;RtsIdleFeedbackV1(wire,sizeof(wire));CHECK(error_value==0x1234);
}
static void request_idle(void){++wire[7];wire[8]=wire[18];wire[9]=wire[19];poll_idle();}
int main(void){
    CHECK(controls_regression_main()==0);
    unsigned established_owner=owner_thread;owner_thread=0;
    poll_idle();CHECK(!wire[16]&&!owner_thread); /* Observation cannot claim input ownership. */
    owner_thread=established_owner;
    jump_peer(0x5073d0,&select_peer);jump_peer(0x5074f0,&deselect_peer);jump_peer(0x4f7ae0,&focus_peer);
    put((void*)0x689920,5);put((void*)0x6903e8,0);
    for(unsigned i=0;i<6;++i){put(actor(i)+0x68,0);put(actor(i)+0x70,0);put(actor(i)+0xfc,0);put(actor(i)+0x8e9,UINT32_MAX);}
    put((void*)0x6e984c,0);put(actor(4)+0x906,UINT32_MAX);
    put(actor(2)+0xfc,1); /* An otherwise idle mana producer must be excluded. */
    put(actor(4)+0x698,1); /* Intentional command mode / guard. */
    wire[5]=wire[6]=1;poll_idle();
    CHECK(selection_only&&wire[17]==1&&wire[20]==1);
    unsigned commands=command_count,focused=focus_count;
    request_idle();CHECK(wire[21]==1&&wire[22]==MNM_IDLE_FOUND&&wire[23]==2&&get(actor(1)+0x68));
    CHECK(focus_count==focused+1&&last_focus==1&&!get(actor(2)+0x68)&&command_count==commands);
    poll_idle();CHECK(focus_count==focused+1); /* Exactly once per request. */
    ++wire[7];wire[8]=wire[18]-1;poll_idle();CHECK(wire[22]==MNM_IDLE_UNAVAILABLE&&focus_count==focused+1);
    put(actor(1)+0x906,0);request_idle();CHECK(wire[20]==0&&wire[22]==MNM_IDLE_EMPTY&&get(actor(1)+0x68));
    put(actor(1)+0x906,UINT32_MAX);
    const unsigned offsets[]={0x698,0x618,0x664,0xfc};
    for(unsigned i=0;i<sizeof(offsets)/sizeof(*offsets);++i){put(actor(1)+offsets[i],1);poll_idle();CHECK(wire[20]==0);put(actor(1)+offsets[i],0);}
    actor(1)[0x901]=1;poll_idle();CHECK(wire[20]==0);actor(1)[0x901]=0;
    put(actor(1)+0x5ec,2);poll_idle();CHECK(wire[20]==0);put(actor(1)+0x5ec,1);
    put(actor(1)+0xe4,0);poll_idle();CHECK(wire[20]==0);put(actor(1)+0xe4,100);
    put(actor(1)+0x174,1);poll_idle();CHECK(wire[20]==0);put(actor(1)+0x174,0);
    put(actor(1)+4,0);poll_idle();CHECK(wire[20]==0);put(actor(1)+4,1);
    for(unsigned type=24;type<=26;++type){put(actor(1)+0xa8,type);poll_idle();CHECK(wire[20]==0);}
    put(actor(1)+0xa8,14);
    put(actor(2)+0xfc,0);poll_idle();CHECK(wire[20]==2);
    request_idle();CHECK(wire[23]==3&&last_focus==2);request_idle();CHECK(wire[23]==2&&last_focus==1); /* Wrap. */
    put((void*)0x6c4634,1);unsigned previous_session=session,previous_epoch=idle_epoch;
    request_idle();CHECK(!wire[17]&&wire[22]==MNM_IDLE_UNAVAILABLE&&session==previous_session&&idle_epoch!=previous_epoch);
    put((void*)0x6c4634,0);poll_idle();CHECK(wire[17]);
    focused=focus_count;wire[4]=1;request_idle();CHECK(focus_count==focused);wire[4]=2;poll_idle();
    put(actor(1)+0x68,1);put(actor(2)+0x68,0);put((void*)0x6e984c,1);
    /* A no-longer-idle candidate is rechecked before changing selection. */
    wire[8]=wire[18];wire[9]=wire[19];++wire[7];put(actor(1)+0x698,1);put(actor(2)+0xfc,1);poll_idle();
    CHECK(wire[22]==MNM_IDLE_EMPTY&&get(actor(1)+0x68));
    put(actor(1)+0x698,0);put(actor(1)+0xac,0);request_idle();
    CHECK(wire[22]==MNM_IDLE_FOUND); /* Already selected: no helper dependency needed. */
    put(actor(1)+0x68,0);put((void*)0x6e984c,0);request_idle();CHECK(wire[22]==MNM_IDLE_REFUSED&&!get(actor(1)+0x68));
    put(actor(1)+0xac,0x761000);
    focused=focus_count;thread_id=2;request_idle();CHECK(focus_count==focused);thread_id=1;poll_idle();
    wire[5]=0;request_idle();CHECK(!wire[17]&&wire[22]==MNM_IDLE_UNAVAILABLE);wire[5]=1;
    ++wire[6];poll_idle();CHECK(wire[17]);clock_value+=1001;request_idle();CHECK(!wire[17]&&wire[22]==MNM_IDLE_UNAVAILABLE);
    ++wire[6];poll_idle();CHECK(wire[17]);
    u32 before[32];memcpy(before,wire,sizeof(wire));wire[2]=2;poll_idle();CHECK(wire[16]==before[16]);wire[2]=1;
    wire[12]=1;poll_idle();CHECK(wire[16]==before[16]);wire[12]=0;
    wire[11]=1;poll_idle();CHECK(wire[16]==before[16]);wire[11]=0;
    CHECK(command_count==commands); /* Selection/camera only, no new orders. */
    printf("{\"success\":true,\"checks\":%u,\"scope\":\"synthetic idle adapter and existing controls; live play pending\"}\n",checks);
    return 0;
}
