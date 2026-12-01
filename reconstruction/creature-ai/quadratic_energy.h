#pragma once

/* Admitted arithmetic from No-CD 0x4769f9. Score stores round to binary32
 * after every term, between explicit binary64 operations without contraction. */
static inline unsigned int mnm_energy_bits(float value) {
    union { float fp; unsigned int bits; } data = { .fp = value };
    return data.bits;
}

static inline float mnm_energy_value(unsigned int bits) {
    union { float fp; unsigned int bits; } data = { .bits = bits };
    return data.fp;
}

static inline int mnm_energy_operand(unsigned int bits) {
    const unsigned int absolute = bits & 0x7fffffffu;
    return absolute == 0 || (absolute >= 0x00800000u && absolute < 0x7f800000u);
}

#if defined(__i386__)
__attribute__((target("sse2")))
#endif
static inline int mnm_energy_term(float *score, float weight, float input, double factor) {
#pragma clang fp contract(off)
    *score = (float)(((double)weight * (double)input) * factor + (double)*score);
    const unsigned int absolute = mnm_energy_bits(*score) & 0x7fffffffu;
    /* Exclude the bins near underflow or overflow before accepting a result. */
    return absolute >= 0x01000000u && absolute < 0x7f000000u;
}
