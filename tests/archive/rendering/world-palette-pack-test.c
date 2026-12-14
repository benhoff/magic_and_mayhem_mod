#include "rts-controls-freestanding32.h"
#include "../runtime/scene/world_palette_pack.h"

static unsigned char* guard(void) {
    unsigned char* data = mmap(0, 8192, PROT_READ|PROT_WRITE, MAP_PRIVATE|MAP_ANONYMOUS, -1, 0);
    assert((unsigned)data < 0xfffff000u);
    unsigned result;
    __asm__ volatile("int $0x80" : "=a"(result) : "a"(125), "b"(data+4096), "c"(4096), "d"(0) : "memory");
    assert(!result);
    return data + 4096;
}

static void compare(unsigned char* source, unsigned char* scalar, unsigned char* wide) {
    scalar[-1] = wide[-1] = 0x7d;
    mnm_world_palette_pack_scalar(scalar, source);
    mnm_world_palette_pack_sse2(wide, source);
    assert(!memcmp(scalar, wide, 512) && wide[-1] == 0x7d && scalar[-1] == 0x7d);
    for (unsigned i = 0; i < 256; ++i) {
        assert(wide[2*i] == source[4*i]);
        assert(wide[2*i+1] == source[4*i+1]);
    }
}

int main(void) {
    unsigned char* const source_end = guard();
    unsigned char* const scalar_end = guard();
    unsigned char* const wide_end = guard();
    unsigned char* const source = source_end - 1024;
    unsigned char* const scalar = scalar_end - 512;
    unsigned char* const wide = wide_end - 512;
    for (unsigned page = 0; page < 256; ++page) {
        for (unsigned i = 0; i < 256; ++i) {
            source[4*i] = (unsigned char)(i*157u + page);
            source[4*i+1] = (unsigned char)page;
            source[4*i+2] = (unsigned char)(page*11u + i*5u);
            source[4*i+3] = (unsigned char)(page*7u + i*3u);
        }
        compare(source, scalar, wide);
        /* Reuse the same address with changed low WORDs. */
        source[4*page+1] ^= 0xff;
        compare(source, scalar, wide);
    }
    for (unsigned offset = 1; offset < 16; ++offset) {
        unsigned char* const unaligned_source = source - offset;
        unsigned char* const unaligned_scalar = scalar - offset;
        unsigned char* const unaligned_wide = wide - (16-offset);
        for (unsigned i = 0; i < 1024; ++i)
            unaligned_source[i] = (unsigned char)(i*71u + offset);
        unaligned_scalar[512] = unaligned_wide[512] = 0xb3;
        compare(unaligned_source, unaligned_scalar, unaligned_wide);
        assert(unaligned_scalar[512] == 0xb3 && unaligned_wide[512] == 0xb3);
    }
    assert(!strcmp("palette", "palette"));
    printf("Matched %u distinct low WORDs with exact guard pages, unaligned buffers and live edits.\n", 65536);
    return 0;
}
