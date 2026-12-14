#define main combat_actor_fixture_main
#include "combat-observe-test.c"
#undef main
#include "../runtime/combat-observe/geometry.h"
static unsigned char geometry[MNM_GEOMETRY_PACKET_LIMIT];
static unsigned drift;
static int geometry_read(void* unused,unsigned address,void* output,unsigned bytes){
    int ok=read_memory(unused,address,output,bytes);
    if(drift&&address==0x810000){put32(0x6c4830,999);drift=0;}
    return ok;
}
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
static void controls(void){
    geometry_setup();CHECK(sample()!=0);memcpy(saved,memory,sizeof(memory));
    unsigned bytes=mnm_geometry_capture(geometry_read,0,capture.words,geometry,sizeof(geometry));
    CHECK(bytes>128);CHECK(memcmp(saved,memory,sizeof(memory))==0);CHECK(mnm_combat_get(geometry+8)==1);
    CHECK(mnm_combat_get(geometry+84)==8192*12);CHECK(mnm_combat_get(geometry+72)==2);
    CHECK(mnm_geometry_capture(geometry_read,0,capture.words,geometry,144)==0);
    put32(0x6cb942+4,0);CHECK(mnm_geometry_capture(geometry_read,0,capture.words,geometry,sizeof(geometry))==0);
    geometry_setup();CHECK(sample()!=0);put32(0x6cb8c2+4,0);CHECK(mnm_geometry_capture(geometry_read,0,capture.words,geometry,sizeof(geometry))==0);
    geometry_setup();CHECK(sample()!=0);put32(0x65660c,0x910000);CHECK(mnm_geometry_capture(geometry_read,0,capture.words,geometry,sizeof(geometry))==0);
    geometry_setup();CHECK(sample()!=0);put32(0x644520,8);CHECK(mnm_geometry_capture(geometry_read,0,capture.words,geometry,sizeof(geometry))==0);
    geometry_setup();CHECK(sample()!=0);drift=1;CHECK(mnm_geometry_capture(geometry_read,0,capture.words,geometry,sizeof(geometry))==0);
    geometry_setup();CHECK(sample()!=0);put32(0x700000+0xe4,99);CHECK(mnm_geometry_capture(geometry_read,0,capture.words,geometry,sizeof(geometry))==0);
    for(unsigned i=1;i<=512;++i)CHECK(mnm_geometry_due(i)==(i==1||i==64||i==78||i==79||i==80||i==128||i==256||i==512));
}
int main(int argc,char** argv){
    controls();
    if(argc==3){
        geometry_setup();FILE* combat=fopen(argv[1],"wb"),*geo=fopen(argv[2],"wb");CHECK(combat&&geo);
        const unsigned header[16]={0x434d4e4d,0x31305442,1,16,64,512,0x40209ca7,0xe4b,256,0,0,0,0,0,0,0};CHECK(fwrite(header,4,16,combat)==16);
        const unsigned gh[16]={0x434d4e4d,0x31304d47,1,16,8,12,0x164,0x40209ca7,64,32,0,0,0,0,0,0};CHECK(fwrite(gh,4,16,geo)==16);
        for(unsigned i=1;i<=512;++i){
            put32(0x6c4830,i);if(i==79)put32(0x700000+0xe4b+0x5ec,1);
            unsigned n=sample();CHECK(n);CHECK(fwrite(capture.words,4,n,combat)==n);
            if(mnm_geometry_due(i)){unsigned bytes=mnm_geometry_capture(geometry_read,0,capture.words,geometry,sizeof(geometry));CHECK(bytes);CHECK(fwrite(geometry,1,bytes,geo)==bytes);}
        }
        unsigned cf[16]={3,512,1,1,0,0,0,0,0,0,0,0,0,0,0,0};CHECK(fwrite(cf,4,16,combat)==16);
        unsigned gf[16]={3,8,8,1,0,0,0,0,0,0,0,0,0,0,0,0};CHECK(fwrite(gf,4,16,geo)==16);CHECK(fclose(combat)==0);CHECK(fclose(geo)==0);
    }
    printf("%u geometry capture checks passed; synthetic read-only fixture\n",checks);return 0;
}
