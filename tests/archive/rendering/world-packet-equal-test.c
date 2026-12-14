#include "rts-controls-freestanding32.h"
#include "../runtime/scene/world_packet_palette_index.h"

typedef unsigned char Byte;
typedef unsigned Word;
typedef int (*Equal)(const Byte*,const Byte*,Word);

struct Packet { const Byte* body; Word frame, palette, source; };
enum { PACKETS=2258, SOURCES=4096 };
static struct Packet packets[PACKETS];
static Word heads[SOURCES], prior[PACKETS], keys[PACKETS];
static volatile Word observed;

static const Byte* read_packets(Word* size){
    const char name[]="packets.bin";
    int fd;
    __asm__ volatile("int $0x80":"=a"(fd):"a"(5),"b"(name),"c"(0),"d"(0):"memory");
    assert(fd>=0);
    __asm__ volatile("int $0x80":"=a"(*size):"a"(19),"b"(fd),"c"(0),"d"(2):"memory");
    assert(*size>8 && *size<64*1024*1024);
    const Byte* data=mmap(0,*size,PROT_READ,MAP_PRIVATE,fd,0);
    assert((Word)data<0xfffff000u);
    return data;
}

static void load(void){
    Word size;
    const Byte* data=read_packets(&size);
    assert(!memcmp(data,"MNMTEC01",8));
    Word at=8;
    for(Word i=0;i<PACKETS;++i){
        assert(size-at>=12);
        const Word frame=mnm_world_packet_word(data+at), palette=mnm_world_packet_word(data+at+4);
        const Word source=mnm_world_packet_word(data+at+8);
        at+=12;
        assert(frame>=40 && frame<=1048576 && palette==512 && frame+palette<=size-at && source<SOURCES);
        assert(mnm_world_packet_word(data+at)==frame);
        packets[i]=(struct Packet){data+at,frame,palette,source};
        at+=frame+palette;
    }
    assert(at==size);
}

__attribute__((noinline)) static int scalar(const Byte* a,const Byte* b,Word n){
    return mnm_world_packet_equal_scalar(a,b,n);
}
__attribute__((noinline)) static int wide(const Byte* a,const Byte* b,Word n){
    if(n>=64)return mnm_world_packet_equal_sse2(a,b,n);
    return scalar(a,b,n);
}

/* Use the original packet comparison ordering: the selected palette is
 * compared first, then the canonical frame bytes. Keep exact hit ordinals. */
static Word replay(Equal equal, Word* out, int indexed){
    memset(heads,0,sizeof(heads));
    Word candidates=0;
    for(Word i=0;i<PACKETS;++i){
        const struct Packet p=packets[i];
        const Word key=indexed?mnm_world_palette_key(p.body+p.frame):0;
        const Word bucket=indexed?mnm_world_source_bucket(p.source*16,key):p.source;
        Word cursor=heads[bucket];
        while(cursor){
            const struct Packet q=packets[cursor-1];
            if(q.source==p.source && p.frame==q.frame && p.palette==q.palette && keys[cursor-1]==key){
                ++candidates;
                if(equal(p.body+p.frame,q.body+q.frame,p.palette) && equal(p.body,q.body,p.frame))break;
            }
            cursor=prior[cursor-1];
        }
        if(!cursor){
            keys[i]=key;
            prior[i]=heads[bucket];
            heads[bucket]=i+1;
        }
        out[i]=cursor;
    }
    return candidates;
}

static Byte* guarded(void){
    Byte* data=mmap(0,8192,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert((Word)data<0xfffff000u);
    Word result;
    __asm__ volatile("int $0x80":"=a"(result):"a"(125),"b"(data+4096),"c"(4096),"d"(0):"memory");
    assert(!result);
    return data+4096;
}

static void bounds(void){
    Byte* const a=guarded();
    Byte* const b=guarded();
    for(unsigned n=0;n<=257;++n){
        Byte* const x=a-n;
        Byte* const y=b-n;
        for(unsigned i=0;i<n;++i)x[i]=y[i]=(Byte)(i*101+n*71);
        assert(scalar(x,y,n) && mnm_world_packet_equal_sse2(x,y,n) && wide(x,y,n));
        for(unsigned i=0;i<n;++i){
            y[i]^=0xa5u;
            assert(!scalar(x,y,n) && !mnm_world_packet_equal_sse2(x,y,n) && !wide(x,y,n));
            y[i]^=0xa5u;
        }
    }
}

static Word micros(void){
    Word time[2],result;
    __asm__ volatile("int $0x80":"=a"(result):"a"(265),"b"(1),"c"(time):"memory");
    assert(!result);
    return time[0]*1000000u+time[1]/1000;
}

int main(void){
    assert(!strcmp("packet","packet")&&mnm_world_packet_sse2());
    load();
    bounds();
    Word slow[PACKETS],fast[PACKETS];
    replay(scalar,slow,0);replay(wide,fast,0);
    assert(!memcmp(slow,fast,sizeof(slow)));
    Word duplicates=0;
    for(Word i=0;i<PACKETS;++i)if(slow[i])++duplicates;
    assert(duplicates);
    printf("matched %u terrain packet decisions\n",PACKETS);
    printf("reused %u exact packet sources\n",duplicates);
    for(Word group=0;group<8;++group){
        const Equal equal=group&1?wide:scalar;
        const Word start=micros();
        for(Word i=0;i<48;++i){replay(equal,fast,0);observed+=fast[i];}
        printf(group&1?"wide %u us\n":"scalar %u us\n",micros()-start);
    }
#ifdef MNM_PALETTE_INDEX_TEST
    Byte* const palette=guarded()-512;
    Byte* const collision=guarded()-512;
    for(Word i=0;i<512;++i)palette[i]=collision[i]=(Byte)(i*17);
    const Word key=mnm_world_palette_key(palette);
    collision[511]^=1;
    assert(key==mnm_world_palette_key(collision) && !wide(palette,collision,512));
    collision[384]^=1;
    assert(key!=mnm_world_palette_key(collision));

    const Word previous=replay(wide,slow,0), indexed=replay(wide,fast,1);
    assert(indexed<previous && !memcmp(slow,fast,sizeof(slow)));
    printf("previous candidates %u\n",previous);
    printf("indexed candidates %u\n",indexed);
    for(Word group=0;group<8;++group){
        const Word start=micros();
        for(Word i=0;i<48;++i){replay(wide,fast,group&1);observed+=fast[i];}
        printf(group&1?"indexed %u us\n":"previous %u us\n",micros()-start);
    }
#endif
    return 0;
}
