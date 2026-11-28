#ifndef MNM_KEYED_WORDS_H
#define MNM_KEYED_WORDS_H

#include <emmintrin.h>

enum { MNM_KEYED_WORD_MIN_WIDTH = 64 };

#ifdef _WIN32
API i32 WIN IsProcessorFeaturePresent(u32);

static int mnm_keyed_word_rows_available(void) {
    static u32 availability;
    u32 state = __atomic_load_n(&availability, __ATOMIC_ACQUIRE);
    if (!state) {
        const u32 error = GetLastError();
        /* PF_XMMI64_INSTRUCTIONS_AVAILABLE, including OS support for SSE2. */
        state = IsProcessorFeaturePresent(10) ? 2 : 1;
        __atomic_store_n(&availability, state, __ATOMIC_RELEASE);
        SetLastError(error);
    }
    return state == 2;
}
#endif

/* Disjoint, equally formatted 16-bit planes with an exact source key.
 * Transparent lanes never read or write the destination. */
static void __attribute__((target("sse2"), noinline))
mnm_keyed_word_rows(unsigned short* target, unsigned target_stride,
                    const unsigned short* source, unsigned source_stride,
                    unsigned width, unsigned height, unsigned short key) {
    const __m128i keys = _mm_set1_epi16((short)key);
    for (unsigned y = 0; y < height; ++y) {
        unsigned x = 0;
        for (; width - x >= 8; x += 8) {
            const __m128i words = _mm_loadu_si128((const __m128i_u*)(source + x));
            const unsigned opaque = (unsigned)~_mm_movemask_epi8(_mm_cmpeq_epi16(words, keys)) & 0x5555u;
            if (opaque == 0x5555u) {
                _mm_storeu_si128((__m128i_u*)(target + x), words);
                continue;
            }
            for (unsigned lanes = opaque; lanes; lanes &= lanes - 1) {
                const unsigned lane = (unsigned)__builtin_ctz(lanes) / 2;
                target[x + lane] = source[x + lane];
            }
        }
        for (; x < width; ++x) {
            const unsigned short value = source[x];
            if (value != key)
                target[x] = value;
        }
        source += source_stride;
        target += target_stride;
    }
}
#endif
