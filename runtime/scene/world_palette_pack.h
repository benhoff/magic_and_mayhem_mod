#ifndef MNM_WORLD_PALETTE_PACK_H
#define MNM_WORLD_PALETTE_PACK_H

#include <emmintrin.h>

/* The terrain light table has 256 little-endian DWORD entries. The request
 * carries only the low WORD of every entry, in the original order. */
static inline void mnm_world_palette_pack_scalar(unsigned char* out, const unsigned char* palette) {
    for (unsigned i = 0; i < 256; ++i) {
        out[2*i] = palette[4*i];
        out[2*i+1] = palette[4*i+1];
    }
}

static void __attribute__((target("sse2"), noinline))
mnm_world_palette_pack_sse2(unsigned char* out, const unsigned char* palette) {
    for (unsigned i = 0; i < 256; i += 8) {
        __m128i a = _mm_loadu_si128((const __m128i_u*)(palette + 4*i));
        __m128i b = _mm_loadu_si128((const __m128i_u*)(palette + 4*i + 16));
        /* Extend each low WORD as signed so PACKSSDW preserves all 16 bits. */
        a = _mm_srai_epi32(_mm_slli_epi32(a, 16), 16);
        b = _mm_srai_epi32(_mm_slli_epi32(b, 16), 16);
        _mm_storeu_si128((__m128i_u*)(out + 2*i), _mm_packs_epi32(a, b));
    }
}
#endif
