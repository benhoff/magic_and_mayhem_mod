#ifndef MNM_WORLD_TERRAIN_SPRITE_COPY_H
#define MNM_WORLD_TERRAIN_SPRITE_COPY_H

#include <emmintrin.h>

/* The validated guest span and the owned raster scratch buffer are disjoint. */
static void __attribute__((target("sse2"), noinline))
mnm_world_terrain_sprite_copy_sse2(unsigned char* out, const unsigned char* source, unsigned size) {
    while (size >= 64) {
        __m128i first = _mm_loadu_si128((const __m128i_u*)source);
        __m128i second = _mm_loadu_si128((const __m128i_u*)(source + 16));
        __m128i third = _mm_loadu_si128((const __m128i_u*)(source + 32));
        __m128i fourth = _mm_loadu_si128((const __m128i_u*)(source + 48));
        _mm_storeu_si128((__m128i_u*)out, first);
        _mm_storeu_si128((__m128i_u*)(out + 16), second);
        _mm_storeu_si128((__m128i_u*)(out + 32), third);
        _mm_storeu_si128((__m128i_u*)(out + 48), fourth);
        source += 64;
        out += 64;
        size -= 64;
    }
    while (size >= 16) {
        _mm_storeu_si128((__m128i_u*)out, _mm_loadu_si128((const __m128i_u*)source));
        source += 16;
        out += 16;
        size -= 16;
    }
    while (size--) *out++ = *source++;
}
#endif
