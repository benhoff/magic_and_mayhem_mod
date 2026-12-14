#define main combat_actor_fixture_main
#include "combat-observe-test.c"
#undef main
#include "../runtime/combat-observe/decisions.h"
static MnmDecisionState decision;
static void begin(void){CHECK(mnm_decision_begin(&decision,read_memory,0,7,capture.epoch,capture.frames));}
static void observe(unsigned kind,unsigned result){
    unsigned registers[9]={0};registers[3]=0x870000-4;registers[6]=0x700000;registers[7]=result;
    mnm_decision_observe(&decision,read_memory,0,7,kind,registers);
}
static void decision_setup(void){
    setup();memset(&decision,0,sizeof(decision));CHECK(sample()!=0);
    put32(0x870000+4,12);put32(0x870000+8,8);put32(0x870000+12,1);put32(0x870000+16,1);put32(0x870000+20,1);
    put32(0x700000+0x5fc,15);put32(0x700000+0x688,1);put32(0x700000+0x618,0);
    put32(0x6df188,1000);put32(0x6df18c,210);
}
static void controls(void){
    decision_setup();begin();memcpy(saved,memory,sizeof(memory));observe(1,0);observe(2,0);observe(3,0);observe(4,77);
    CHECK(decision.count==4&&decision.depth==0&&decision.errors==0);CHECK(memcmp(saved,memory,sizeof(memory))==0);
    CHECK(decision.records[1][19]==0&&decision.records[2][7]==decision.records[1][6]);
    CHECK(decision.records[3][19]==77);CHECK(mnm_decision_end(&decision,read_memory,0,0));CHECK(decision.count==5);
    for(unsigned i=0;i<5;++i)CHECK(decision.records[i][127]==mnm_decision_hash(decision.records[i]));
    decision_setup();begin();observe(2,0);CHECK(decision.errors==1);
    decision_setup();begin();for(unsigned i=0;i<17;++i)observe(1,0);CHECK(decision.over_depth==1&&decision.errors);
    for(unsigned i=0;i<17;++i)observe(2,0);CHECK(decision.depth==0&&decision.over_depth==0);
    decision_setup();begin();put32(0x700000+0xac,0x910000);observe(1,0);CHECK(decision.errors);
    decision_setup();begin();unsigned regs[9]={0};mnm_decision_observe(&decision,read_memory,0,8,1,regs);CHECK(decision.foreign==1);
    decision_setup();begin();decision.count=MNM_DECISION_BUFFER;observe(1,0);CHECK(decision.overflow==1);
    decision_setup();begin();put32(0x6c54dc,0x820000);observe(1,0);CHECK(decision.errors);
}
int main(int argc,char** argv){
    controls();
    if(argc==3){
        decision_setup();FILE* combat=fopen(argv[1],"wb"),*events=fopen(argv[2],"wb");CHECK(combat&&events);
        const unsigned th[16]={0x434d4e4d,0x31305442,1,16,64,512,0x40209ca7,0xe4b,256,0,0,0,0,0,0,0};CHECK(fwrite(th,4,16,combat)==16);CHECK(fwrite(capture.words,4,capture.words[15],combat)==capture.words[15]);
        const unsigned dh[16]={0x434d4e4d,0x31305244,1,128,16384,1024,0x40209ca7,MNM_DECISION_REQUEST_SITE,MNM_DECISION_RESET_SITE,0x5128a0,0x50ab30,0x51a03d,0x51a400,0x51a042,0x51a571,0};CHECK(fwrite(dh,4,16,events)==16);
        begin();observe(1,0);put32(0x700000+0x97b,0);put32(0x6df18c,0);put32(0x6df188,790);observe(2,0);put32(0x700000+0x688,0);observe(3,0);
        put32(0x700000+0x5ec,1);put32(0x700000+0x5fc,1);observe(4,0);
        put32(0x6c4830,2);CHECK(sample()!=0);CHECK(fwrite(capture.words,4,capture.words[15],combat)==capture.words[15]);
        CHECK(mnm_decision_end(&decision,read_memory,0,2));CHECK(fwrite(decision.records,512,decision.count,events)==decision.count);
        unsigned tf[16]={3,2,1,2,0,0,0,0,0,0,0,0,0,0,0,0};CHECK(fwrite(tf,4,16,combat)==16);
        unsigned df[16]={3,decision.total,decision.world,2,0,0,0,0,0,0,0,0,0,0,0,0};CHECK(fwrite(df,4,16,events)==16);CHECK(fclose(combat)==0);CHECK(fclose(events)==0);
    }
    printf("%u decision capture assertions passed; synthetic fixture\n",checks);return 0;
}
