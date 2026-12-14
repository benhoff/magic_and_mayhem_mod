#include "rts-controls-freestanding32.h"
#include "../runtime/scene/world_source_copy.h"
#include "../runtime/scene/world_packet_equal.h"
#include "../runtime/scene/world_terrain_sprite_copy.h"

typedef unsigned char Byte;
typedef void (*Copy)(Byte*, const Byte*, unsigned);

enum { CALLS = 2258, FRAMES = 341, LOOPS = 48 };
struct Frame { const Byte* pointer; unsigned size; };
static struct Frame frames[FRAMES];
static unsigned order[CALLS];
static Byte scratch[4096] __attribute__((aligned(16)));
static volatile unsigned observed;

static unsigned word(const Byte* bytes) {
    return mnm_world_packet_word(bytes);
}

static void load(void) {
    const char name[] = "frames.bin";
    int fd;
    __asm__ volatile("int $0x80" : "=a"(fd) : "a"(5), "b"(name), "c"(0), "d"(0) : "memory");
    assert(fd >= 0);
    unsigned size;
    __asm__ volatile("int $0x80" : "=a"(size) : "a"(19), "b"(fd), "c"(0), "d"(2) : "memory");
    assert(size > 12 + CALLS*4 && size < 8*1024*1024);
    const Byte* data = mmap(0,size,PROT_READ,MAP_PRIVATE,fd,0);
    assert((unsigned)data < 0xfffff000u && !memcmp(data,"MNMSCF01",8));
    assert(word(data+8) == FRAMES);
    unsigned at = 12;
    for (unsigned i=0; i<FRAMES; ++i) {
        assert(size-at >= 4);
        unsigned span = word(data+at);
        at += 4;
        assert(span >= 40 && span <= 3540 && span <= size-at && word(data+at)==span);
        frames[i] = (struct Frame){data+at,span};
        at += span;
    }
    assert(size-at == CALLS*4);
    for (unsigned i=0; i<CALLS; ++i) {
        order[i] = word(data+at);
        assert(order[i] < FRAMES);
        at += 4;
    }
}

static void __attribute__((noinline)) baseline(Byte* out,const Byte* src,unsigned size) {
    mnm_world_source_copy(out,src,size,1);
}

static void __attribute__((noinline)) wide(Byte* out,const Byte* src,unsigned size) {
    if (size>=64) mnm_world_terrain_sprite_copy_sse2(out,src,size);
    else mnm_world_source_copy(out,src,size,1);
}

static Byte* guard(void) {
    Byte* data = mmap(0,8192,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert((unsigned)data < 0xfffff000u);
    unsigned result;
    __asm__ volatile("int $0x80" : "=a"(result) : "a"(125), "b"(data+4096), "c"(4096), "d"(0) : "memory");
    assert(!result);
    return data+4096;
}

static void bounds(void) {
    Byte* const source_end = guard();
    Byte* const output_end = guard();
    for (unsigned size=0; size<=4095; ++size) {
        Byte* source = source_end-size;
        Byte* out = output_end-size;
        for (unsigned i=0; i<size; ++i) source[i]=(Byte)(i*101+size*71);
        out[-1]=0x7d;
        wide(out,source,size);
        assert(!memcmp(out,source,size) && out[-1]==0x7d);
    }
    for (unsigned size=60; size<132; ++size) {
        for (unsigned offset=1; offset<16; ++offset) {
            Byte* const source = source_end-size-offset;
            Byte* const out = output_end-size-(16-offset);
            for (unsigned i=0; i<size; ++i) source[i]=(Byte)(i+size+offset);
            out[-1]=0x7d; out[size]=0x3e;
            wide(out,source,size);
            assert(!memcmp(out,source,size) && out[-1]==0x7d && out[size]==0x3e);
        }
    }
}

static unsigned micros(void) {
    unsigned time[2], result;
    __asm__ volatile("int $0x80" : "=a"(result) : "a"(265), "b"(3), "c"(time) : "memory");
    assert(!result);
    return time[0]*1000000u + time[1]/1000u;
}

static unsigned run(Copy copy) {
    const unsigned start = micros();
    unsigned witness = 0;
    for (unsigned repeat=0; repeat<LOOPS; ++repeat)
        for (unsigned i=0; i<CALLS; ++i) {
            struct Frame frame = frames[order[i]];
            copy(scratch,frame.pointer,frame.size);
            witness += scratch[frame.size-1];
        }
    observed = witness;
    return micros()-start;
}

int main(void) {
    assert(!strcmp("terrain", "terrain") && mnm_world_packet_sse2());
    load();
    bounds();
    unsigned bytes = 0;
    for (unsigned i=0; i<CALLS; ++i) {
        struct Frame frame = frames[order[i]];
        bytes += frame.size;
        wide(scratch,frame.pointer,frame.size);
        assert(mnm_world_packet_equal_sse2(scratch,frame.pointer,frame.size));
    }
    assert(bytes==5043360);
    printf("verified %u terrain draws and every guarded length through 4095 bytes\n", CALLS);
    run(baseline);
    run(wide);
    for (unsigned pair=0; pair<12; ++pair) {
        if (pair&1) {
            printf("wide %u us\n", run(wide));
            printf("baseline %u us\n", run(baseline));
        } else {
            printf("baseline %u us\n", run(baseline));
            printf("wide %u us\n", run(wide));
        }
    }
    return 0;
}
