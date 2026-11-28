#include "rts-controls-freestanding32.h"
#include "../runtime/shadow/keyed_words.h"

enum { WIDTH=596, HEIGHT=140, SOURCE_STRIDE=597, TARGET_STRIDE=800, LOOPS=80 };
typedef unsigned short Word;
typedef void (*Draw)(Word*,unsigned,const Word*,unsigned,unsigned,unsigned,Word);
static Word source[SOURCE_STRIDE*HEIGHT+8], initial[(HEIGHT+2)*TARGET_STRIDE];
static Word expected[(HEIGHT+2)*TARGET_STRIDE], observed[(HEIGHT+2)*TARGET_STRIDE];
static volatile unsigned sink;

static void __attribute__((noinline))
provider(Word* out,unsigned os,const Word* in,unsigned is,unsigned w,unsigned h,Word key) {
    for (unsigned y=0; y<h; ++y)
        for (unsigned x=0; x<w; ++x)
            if (in[y*is+x]!=key)
                out[y*os+x]=in[y*is+x];
}

static void __attribute__((noinline))
mirror(Word* out,unsigned os,const Word* in,unsigned is,unsigned w,unsigned h,Word key) {
    for (unsigned y=0; y<h; ++y) {
        const unsigned char* s=(const unsigned char*)(in+y*is);
        unsigned char* d=(unsigned char*)(out+y*os);
        for (unsigned x=0; x<w; ++x) {
            const unsigned at=x*2,value=(unsigned)s[at]|(unsigned)s[at+1]<<8;
            if (value!=key) {d[at]=s[at];d[at+1]=s[at+1];}
        }
    }
}

static void compare(unsigned width,unsigned height,unsigned offset,Word key) {
    for (unsigned i=0;i<sizeof(initial)/sizeof(*initial);++i)
        initial[i]=(Word)(i*4153u+1631u);
    memcpy(expected,initial,sizeof(expected));
    memcpy(observed,initial,sizeof(observed));
    provider(expected+TARGET_STRIDE+offset,TARGET_STRIDE,source+offset,SOURCE_STRIDE,width,height,key);
    mnm_keyed_word_rows(observed+TARGET_STRIDE+offset,TARGET_STRIDE,source+offset,SOURCE_STRIDE,width,height,key);
    assert(!memcmp(expected,observed,sizeof(expected)));
    memcpy(observed,initial,sizeof(observed));
    mirror(observed+TARGET_STRIDE+offset,TARGET_STRIDE,source+offset,SOURCE_STRIDE,width,height,key);
    assert(!memcmp(expected,observed,sizeof(expected)));
}

static Word* guard(void) {
    unsigned char* data=mmap(0,8192,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert((unsigned)data<0xfffff000u);
    unsigned result;
    __asm__ volatile("int $0x80":"=a"(result):"a"(125),"b"(data+4096),"c"(4096),"d"(0):"memory");
    assert(!result);
    return (Word*)(data+4096);
}

static void bounds(void) {
    Word* end_in=guard();
    Word* end_out=guard();
    const Word transparent[8]={31,31,31,31,31,31,31,31};
    const Word mixed[8]={2,3,4,5,31,31,31,31};
    mnm_keyed_word_rows(end_out,8,transparent,8,8,1,31);
    mnm_keyed_word_rows(end_out-4,8,mixed,8,8,1,31);
    for (unsigned x=0;x<4;++x)
        assert((end_out-4)[x]==mixed[x]);
    for (unsigned width=0;width<=1024;++width) {
        Word* in=end_in-width;
        Word* out=end_out-width;
        for (unsigned x=0;x<width;++x) {
            in[x]=((x+width)%3)?(Word)(x*161u+33u):0x8000;
            out[x]=0x3579;
        }
        out[-1]=0x9523;
        mnm_keyed_word_rows(out,width,in,width,width,1,0x8000);
        assert(out[-1]==0x9523);
        for (unsigned x=0;x<width;++x)
            assert(out[x]==(in[x]==0x8000?0x3579:in[x]));
    }
}

static unsigned micros(void) {
    unsigned ts[2],result;
    __asm__ volatile("int $0x80":"=a"(result):"a"(265),"b"(3),"c"(ts):"memory");
    assert(!result);
    return ts[0]*1000000u+ts[1]/1000u;
}

static unsigned run(Draw draw) {
    const unsigned start=micros();
    for (unsigned i=0;i<LOOPS;++i)
        draw(observed,TARGET_STRIDE,source,SOURCE_STRIDE,WIDTH,HEIGHT,31);
    sink=observed[HEIGHT/2*TARGET_STRIDE+WIDTH/2];
    return micros()-start;
}

static void use_real_source(void) {
    const char filename[]="spellbar-source.bin";
    int fd;
    __asm__ volatile("int $0x80":"=a"(fd):"a"(5),"b"(filename),"c"(0),"d"(0):"memory");
    if (fd<0) {output("No captured source supplied\n",sizeof("No captured source supplied\n")-1);return;}
    unsigned length;
    __asm__ volatile("int $0x80":"=a"(length):"a"(19),"b"(fd),"c"(0),"d"(2):"memory");
    assert(length==WIDTH*HEIGHT*2);
    const Word* frame=mmap(0,length,PROT_READ,MAP_PRIVATE,fd,0);
    assert((unsigned)frame<0xfffff000u);
    unsigned transparent=0;
    for (unsigned y=0;y<HEIGHT;++y) {
        memcpy(source+y*SOURCE_STRIDE,frame+y*WIDTH,WIDTH*2);
        for (unsigned x=0;x<WIDTH;++x) transparent+=frame[y*WIDTH+x]==31;
    }
    compare(WIDTH,HEIGHT,0,31);
    printf("Captured pixels compared %u\n",WIDTH*HEIGHT);
    printf("Transparent source words %u\n",transparent);
    run(provider);run(mirror);run(mnm_keyed_word_rows);
    for (unsigned i=0;i<12;++i) {
        if (i&1) printf("sse2 %u us\n",run(mnm_keyed_word_rows));
        printf("provider %u us\n",run(provider));
        printf("mirror %u us\n",run(mirror));
        if (!(i&1)) printf("sse2 %u us\n",run(mnm_keyed_word_rows));
    }
}

int main(void) {
    assert(!strcmp("keyed","keyed"));
    bounds();
    for (unsigned mask=0;mask<256;++mask) {
        for (unsigned i=0;i<sizeof(source)/sizeof(*source);++i)
            source[i]=(mask&(1u<<(i&7)))?0xffff:(Word)(i*71u);
        compare(9+(mask%73),3+(mask%5),mask%8,0xffff);
    }
    printf("Verified guarded row bounds %u\n",1025);
    printf("Verified opaque-lane patterns with padding %u\n",256);
    use_real_source();
    return 0;
}
