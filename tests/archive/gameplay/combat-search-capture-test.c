#define main actor_baseline_main
#include "combat-observe-test.c"
#undef main
#include "../runtime/combat-observe/search.h"
#include "../runtime/combat-observe/search_world.h"
static void geometry_setup(void){
    setup();put32(0x644520,0);put32(0x65660c,0x850000);put32(0x6c54a0,1024);put32(0x6c5c80,0);
    memory[0x643a80-0x500000+0x18]=1;
    for(unsigned i=0;i<32;++i)put32(0x6cb942+i*4,i*32);
    for(unsigned i=0;i<8;++i)put32(0x6cb8c2+i*4,i*1024);
    for(unsigned i=0;i<8192;++i){
        unsigned at=0x810000-0x500000+i*12;
        memory[at]=i<1024?1:0;memory[at+1]=0;memory[at+4]=255;memory[at+5]=255;
    }
    put32(0x850000+0x164+0x94,16);memory[0x850000-0x500000+0x164+0xb0]=8;
    for(unsigned i=0;i<3;++i){
        unsigned p=0x700000+i*0xe4b;put32(p+0xa8,17);put32(p+0x618,0);
        put32(p+0x5fc,15);put32(p+0x14,(8+i*3)*16);put32(p+0x18,8*16);put32(p+0x1c,16);
        unsigned width=i==2?1:2;
        for(unsigned z=1;z<3;++z)for(unsigned y=8;y<8+width;++y)for(unsigned x=8+i*3;x<8+i*3+width;++x){
            unsigned at=0x810000-0x500000+(z*1024+y*32+x)*12;memory[at+4]=(unsigned char)i;memory[at+5]=0;memory[at+10]=3;
        }
    }
}
static MnmSearchState search;
static unsigned regs[8],args[6]={0x700000,1,12,8,1,0x880100};
static unsigned char world[MNM_SEARCH_WORLD_LIMIT];
static void init(void){
    geometry_setup();memset(&search,0,sizeof(search));memset(regs,0,sizeof(regs));search.slot=0;
    put32(0x6c007d,720);put32(0x5e15f0,0);put32(0x800000+0x10,500);
    for(unsigned i=0;i<48;++i)put32(0x800000+0xd8+i*4,(i/12)%2?40:60);
    put32(0x6a5f80+17*0x5c9+0x589,1);put32(0x6a5f80+17*0x5c9+0x5ad,0);
    put32(0x880100,53);memory[0x6c4ddc-0x500000]=1;
    regs[6]=0x700000;regs[3]=0x880000-4;const unsigned outer_args[5]={12,8,1,1,1};for(unsigned i=0;i<5;++i)put32(0x880004+i*4,outer_args[i]);
}
static void entry(void){
    memcpy(saved,memory,sizeof(memory));mnm_search_outer(&search,read_memory,0,7,1,regs);CHECK(search.outer==1);CHECK(!memcmp(memory,saved,sizeof(memory)));
    regs[6]=0x6c4bd0;for(unsigned i=0;i<6;++i)put32(0x880004+i*4,args[i]);
    memcpy(saved,memory,sizeof(memory));unsigned* r=mnm_search_probe(&search,read_memory,0,7,3,regs);CHECK(r&&r[22]==1&&r[298]==53);r[299]=1;mnm_search_seal(r);CHECK(!memcmp(memory,saved,sizeof(memory)));
}
static void finish(void){
    regs[2]=0x6c4bd0;memory[0x6c4ddc-0x500000]=1;put32(0x6c4bd0+0x22d,0);put32(0x880100,23);put32(0x6c4be0,0);
    mnm_search_seal(mnm_search_probe(&search,read_memory,0,7,11,regs));
    mnm_search_seal(mnm_search_probe(&search,read_memory,0,7,4,regs));
    regs[7]=0;mnm_search_outer(&search,read_memory,0,7,2,regs);
}
static void controls_search(void){
    init();CHECK(mnm_search_begin(&search,read_memory,0,7,1,1));memcpy(saved,memory,sizeof(memory));entry();CHECK(!memcmp(memory,saved,sizeof(memory)));
    unsigned n=mnm_search_world(read_memory,0,0x700000,args,53,world,sizeof(world));CHECK(n>8192&&!memcmp(world,"MNMWLD01",8));CHECK(!memcmp(memory,saved,sizeof(memory)));
    CHECK(mnm_search_world(read_memory,0,0x700000,args,53,world,8192)==0);
    put32(0x6cb942+4,0);CHECK(mnm_search_world(read_memory,0,0x700000,args,53,world,sizeof(world))==0);put32(0x6cb942+4,32);
    finish();CHECK(mnm_search_end(&search,read_memory,0,2));CHECK(search.count==6&&!search.errors);
    for(unsigned i=0;i<search.count;++i)CHECK(search.records[i][319]==mnm_search_hash(search.records[i]));
    init();CHECK(mnm_search_begin(&search,read_memory,0,7,0,0));entry();CHECK(!mnm_search_end(&search,read_memory,0,0)&&search.errors);
    init();CHECK(mnm_search_begin(&search,read_memory,0,7,1,1));mnm_search_outer(&search,read_memory,0,8,1,regs);CHECK(search.foreign==1);
    init();CHECK(mnm_search_begin(&search,read_memory,0,7,1,1));search.count=MNM_SEARCH_BUFFER;mnm_search_outer(&search,read_memory,0,7,1,regs);CHECK(search.overflow);
    init();CHECK(mnm_search_begin(&search,read_memory,0,7,1,1));put32(0x700000+0xac,0x910000);mnm_search_outer(&search,read_memory,0,7,1,regs);CHECK(search.errors);
}
int main(int argc,char** argv){
    controls_search();
    if(argc==4){
        init();FILE* trace=fopen(argv[1],"wb"),*events=fopen(argv[2],"wb"),*worlds=fopen(argv[3],"wb");CHECK(trace&&events&&worlds);
        const unsigned th[16]={0x434d4e4d,0x31305442,1,16,64,512,0x40209ca7,0xe4b,256,0,0,0,0,0,0,0};CHECK(fwrite(th,4,16,trace)==16);
        unsigned n=sample();CHECK(n&&fwrite(capture.words,4,n,trace)==n);
        CHECK(mnm_search_begin(&search,read_memory,0,7,1,1));entry();n=mnm_search_world(read_memory,0,0x700000,args,53,world,sizeof(world));CHECK(n);
        unsigned hash=2166136261u;for(unsigned i=0;i<n;++i)hash=(hash^world[i])*16777619u;
        unsigned wh[16]={0x434d4e4d,0x31305753,1,16,16,32u*1024u*1024u,0x40209ca7,0,64u*1024u*1024u,0,0,0,0,0,0,0};CHECK(fwrite(wh,4,16,worlds)==16);
        unsigned h[16]={1,n+64,1,1,1,1,1,1,0x6c4bd0,0x700000,0x700000,0x810000,53,hash,n,1};CHECK(fwrite(h,4,16,worlds)==16&&fwrite(world,1,n,worlds)==n);
        finish();put32(0x700000+0x5ec,1);put32(0x700000+0x97b,0);put32(0x6c4830,2);n=sample();CHECK(n&&fwrite(capture.words,4,n,trace)==n);CHECK(mnm_search_end(&search,read_memory,0,2));
        const unsigned eh[16]={0x434d4e4d,0x31305253,1,320,8192,2048,0x40209ca7,0,16,64u*1024u*1024u,0,0,0,0,0,0};CHECK(fwrite(eh,4,16,events)==16);CHECK(fwrite(search.records,1280,search.count,events)==search.count);
        unsigned ef[16]={3,search.total,search.world,2,0,0,0,0,1,0,0,0,0,0,0,0};CHECK(fwrite(ef,4,16,events)==16);
        unsigned wf[16]={3,1,h[1],2,0,0,0,0,1,0,0,0,0,0,0,0};CHECK(fwrite(wf,4,16,worlds)==16);
        unsigned tf[16]={3,2,1,2,0,0,0,0,0,0,0,0,0,0,0,0};CHECK(fwrite(tf,4,16,trace)==16);CHECK(!fclose(trace)&&!fclose(events)&&!fclose(worlds));
    }
    printf("%u search capture checks passed; synthetic read-only fixture\n",checks);return 0;
}
