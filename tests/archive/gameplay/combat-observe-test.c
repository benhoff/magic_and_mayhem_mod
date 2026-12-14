#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../runtime/combat-observe/capture.h"

static unsigned char memory[0x400000],saved[sizeof(memory)];
static MnmCombatCapture capture;
static unsigned mutate;
static unsigned checks;
#define CHECK(test) do {++checks;assert(test);} while(0)
static void put32(unsigned at,unsigned v) {
    assert(at>=0x500000&&at+4<=0x900000);
    for(unsigned i=0;i<4;++i)memory[at-0x500000+i]=(unsigned char)(v>>(i*8));
}
static int read_memory(void* unused,unsigned at,void* out,unsigned bytes) {
    (void)unused;
    if(at<0x500000||at+bytes<at||at+bytes>0x900000)return 0;
    memcpy(out,memory+(at-0x500000),bytes);
    if(mutate&&at==0x700000){put32(0x6c4830,99);mutate=0;}
    return 1;
}
static void actor(unsigned slot,unsigned owner,unsigned target,unsigned width) {
    unsigned p=0x700000+slot*0xe4b,t=0x800000+slot*0x48;
    put32(p,slot);put32(p+4,1);put32(p+0xa8,17+slot);put32(p+0xac,t);
    put32(p+0x174,owner);put32(p+0xe4,100);put32(p+0x5ec,target==0xffffffff?1:3);put32(p+0x64c,target);
    put32(p+8,8+slot*3);put32(p+12,8);put32(p+16,1);
    put32(p+0x14,256+slot);put32(p+0x18,512+slot);put32(p+0x1c,32);
    put32(p+0x650,12);put32(p+0x654,8);put32(p+0x658,1);
    put32(p+0x96b,12);put32(p+0x96f,8);put32(p+0x973,1);
    put32(p+0x97b,2);put32(p+0x97f,11);put32(p+0x983,8);put32(p+0x987,1);
    put32(p+0x618,1);put32(p+0x6ec,0xffffffff);put32(p+0x906,0xffffffff);
    put32(t+8,width);put32(t+12,2);
}
static void setup(void) {
    memset(memory,0,sizeof(memory));memset(&capture,0,sizeof(capture));mutate=0;
    put32(0x6def58,0x700000);put32(0x6def5c,3);put32(0x6c54dc,0x810000);put32(0x6c4830,1);
    put32(0x6c5494,32);put32(0x6c5498,32);put32(0x6c549c,8);put32(0x5e1780,8);
    actor(0,0,2,2);actor(1,0,2,2);actor(2,1,0xffffffff,1);
    put32(0x700000+2*0xe4b+0x618,0);
}
static unsigned sample(void) {return mnm_combat_capture(&capture,read_memory,0,7,1234);}
static void tests(void) {
    setup();memcpy(saved,memory,sizeof(memory));
    CHECK(sample()==32+3*64);CHECK(capture.frames==1&&capture.words[13]==2);
    CHECK(memcmp(saved,memory,sizeof(memory))==0);
    CHECK(capture.words[16+11]==256&&capture.words[16+12]==512&&capture.words[16+13]==32);
    CHECK(capture.words[16+6]==2&&capture.words[16+26]==11&&capture.words[16+29]==1);
    CHECK(sample()==0&&capture.duplicates==1);
    put32(0x6c4830,2);CHECK(sample()!=0&&capture.epoch==1);
    capture.discontinuous=1;CHECK(sample()!=0&&capture.epoch==2);
    put32(0x6c4830,0);CHECK(sample()!=0&&capture.epoch==3);
    setup();mutate=1;CHECK(sample()==0&&capture.rejected==1&&capture.discontinuous);
    CHECK(sample()!=0&&capture.epoch==1);
    setup();put32(0x700000+0xac,0x910000);CHECK(sample()==0&&capture.rejected==1);
    setup();put32(0x700000,9);CHECK(sample()==0&&capture.rejected==1);
    setup();put32(0x6def5c,257);CHECK(sample()==0&&capture.rejected==1);
    setup();put32(0x5e1780,7);CHECK(sample()==0&&capture.rejected==1);
    setup();memory[0x643a80-0x500000+0x18+1]=1;CHECK(sample()==0&&capture.untriggered==1);
    setup();put32(0x700000+0x5ec,1);CHECK(sample()==0&&capture.untriggered==1);
    setup();put32(0x700000+0xe4,0);CHECK(sample()==0&&capture.untriggered==1);
    setup();put32(0x700000+0x977,16);CHECK(sample()!=0&&capture.words[16+29]==0);
    setup();put32(0x700000+0xe4b+0x97b,0);CHECK(sample()!=0);
    for(unsigned i=26;i<=29;++i)CHECK(capture.words[16+64+i]==0);
    setup();put32(0x700000+0xe4b+0x977,16);CHECK(sample()!=0);
    for(unsigned i=26;i<=29;++i)CHECK(capture.words[16+64+i]==0);
    setup();put32(0x6def5c,256);
    for(unsigned i=3;i<256;++i)actor(i,0,2,2);
    CHECK(sample()==MNM_COMBAT_FRAME_WORDS&&capture.words[9]==256);
    setup();
    for(unsigned i=0;i<512;++i){put32(0x6c4830,i+1);CHECK(sample()!=0);}
    put32(0x6c4830,513);CHECK(sample()==0&&capture.frames==512);
}
static void trace(const char* path) {
    setup();FILE* file=fopen(path,"wb");assert(file);
    const unsigned header[16]={0x434d4e4d,0x31305442,1,16,64,512,0x40209ca7,0xe4b,256,0,0,0,0,0,0,0};
    assert(fwrite(header,4,16,file)==16);
    for(unsigned i=0;i<6;++i) {
        put32(0x6c4830,i+1);
        if(i==1)put32(0x700000+0x650,13);
        if(i==2){put32(0x700000+0x96b,13);put32(0x700000+0x14,257);put32(0x700000+2*0xe4b+0xe4,90);}
        if(i==3){put32(0x700000+0x64c,1);put32(0x700000+0x5fc,2);}
        if(i==4){capture.discontinuous=1;put32(0x700000+0x650,14);put32(0x700000+0x64c,2);}
        unsigned count=sample();assert(count);assert(fwrite(capture.words,4,count,file)==count);
    }
    unsigned footer[16]={3,capture.frames,capture.epoch,2,0,0,0,0,0,0,0,0,0,0,0,0};
    assert(fwrite(footer,4,16,file)==16);assert(fclose(file)==0);
}
int main(int argc,char** argv) {
    tests();if(argc==2)trace(argv[1]);printf("%u checks passed; synthetic read-only memory fixture\n",checks);return 0;
}
