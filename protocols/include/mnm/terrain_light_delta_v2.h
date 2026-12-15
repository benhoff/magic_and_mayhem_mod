#pragma once
#include "terrain_light_session_v1.h"

/* V2 uses the V1 session offsets. Its third lane begins with six little-endian
 * u64 guest counters: sent, received, V1-equivalent sent, V1-equivalent received,
 * seeds, resyncs. Diagnostics run on V1.
 *
 * V2 request keeps the V1 scalar/source prefix. Word 116 is the acknowledged
 * sequence (zero for a full seed), word 124 is the map-state generation. The
 * extent and checksum describe the actual request. The reply keeps the V1
 * receipt/state prefix and adds the generation and checksum before its fields.
 *
 * A field payload of exactly five times the field extent is dense. A shorter
 * payload starts with one bit per 256-byte block, ordered by field then offset.
 * Set bits carry replacements in that order. Field-end blocks are clipped.
 */
#define MNM_LIGHT_DELTA_MAGIC "MNMLS002"
#define MNM_LIGHT_DELTA_VERSION 2u
#define MNM_LS_RESEED 8u
#define MNM_LD_FIELDS 5u
#define MNM_LD_MAX_FIELD_BYTES (128u * 128u * 16u)
#define MNM_LD_BLOCK 256u
#define MNM_LD_REQUEST_BASE 116u
#define MNM_LD_REQUEST_GENERATION 124u
#define MNM_LD_REPLY_GENERATION 80u
#define MNM_LD_REPLY_CHECKSUM 84u
#define MNM_LD_REPLY_PREFIX 88u

static inline unsigned int mnm_ld_blocks(unsigned int extent) {
    return (extent + MNM_LD_BLOCK - 1u) / MNM_LD_BLOCK;
}

static inline unsigned int mnm_ld_block_size(unsigned int extent, unsigned int offset) {
    unsigned int remaining = extent - offset;
    return remaining < MNM_LD_BLOCK ? remaining : MNM_LD_BLOCK;
}

static inline void mnm_ld_copy(unsigned char* dst, const unsigned char* src, unsigned int size) {
#ifdef __cplusplus
    __builtin_memcpy(dst, src, size);
#else
    for (; size >= 4u; size -= 4u, dst += 4, src += 4) {
        unsigned int v;
        __builtin_memcpy(&v, src, 4);
        __builtin_memcpy(dst, &v, 4);
    }
    for (unsigned int i = 0; i < size; ++i) dst[i] = src[i];
#endif
}

static inline int mnm_ld_equal(const unsigned char* a, const unsigned char* b, unsigned int size) {
#ifdef __cplusplus
    return __builtin_memcmp(a, b, size) == 0;
#else
    for (; size >= 16u; size -= 16u, a += 16, b += 16) {
        unsigned int x0, y0, x1, y1, x2, y2, x3, y3;
        __builtin_memcpy(&x0, a, 4);
        __builtin_memcpy(&y0, b, 4);
        __builtin_memcpy(&x1, a + 4, 4);
        __builtin_memcpy(&y1, b + 4, 4);
        __builtin_memcpy(&x2, a + 8, 4);
        __builtin_memcpy(&y2, b + 8, 4);
        __builtin_memcpy(&x3, a + 12, 4);
        __builtin_memcpy(&y3, b + 12, 4);
        if ((x0 ^ y0) | (x1 ^ y1) | (x2 ^ y2) | (x3 ^ y3)) return 0;
    }
    for (; size >= 4u; size -= 4u, a += 4, b += 4) {
        unsigned int x, y;
        __builtin_memcpy(&x, a, 4);
        __builtin_memcpy(&y, b, 4);
        if (x != y) return 0;
    }
    for (unsigned int i = 0; i < size; ++i)
        if (a[i] != b[i]) return 0;
    return 1;
#endif
}

/* The caller provides room for the dense form and validates the extent first. */
static inline unsigned int mnm_ld_encode(unsigned char* dst,
        const unsigned char* const fields[MNM_LD_FIELDS], const unsigned char* base,
        unsigned int extent) {
    unsigned int dense = extent * MNM_LD_FIELDS;
    if (base) {
        unsigned int blocks = mnm_ld_blocks(extent);
        unsigned int bitmap = (blocks * MNM_LD_FIELDS + 7u) / 8u;
        unsigned int size = bitmap;
        if (bitmap >= dense) goto dense_form;
        for (unsigned int i = 0; i < bitmap; ++i) dst[i] = 0;
        for (unsigned int field = 0; field < MNM_LD_FIELDS; ++field) {
            for (unsigned int block = 0; block < blocks; ++block) {
                unsigned int offset = block * MNM_LD_BLOCK;
                unsigned int length = mnm_ld_block_size(extent, offset);
                if (mnm_ld_equal(fields[field] + offset, base + field * extent + offset, length))
                    continue;
                if (size + length >= dense) goto dense_form;
                unsigned int index = field * blocks + block;
                dst[index / 8u] |= (unsigned char)(1u << (index % 8u));
                mnm_ld_copy(dst + size, fields[field] + offset, length);
                size += length;
            }
        }
        return size;
    }
dense_form:
    for (unsigned int field = 0; field < MNM_LD_FIELDS; ++field)
        mnm_ld_copy(dst + field * extent, fields[field], extent);
    return dense;
}

/* Check lengths and unused bitmap bits before writing to any destination. */
static inline int mnm_ld_valid(const unsigned char* src, unsigned int size, unsigned int extent) {
    if (!extent || extent > MNM_LD_MAX_FIELD_BYTES || size > extent * MNM_LD_FIELDS) return 0;
    if (size == extent * MNM_LD_FIELDS) return 1;
    unsigned int blocks = mnm_ld_blocks(extent);
    unsigned int bits = blocks * MNM_LD_FIELDS;
    unsigned int bitmap = (bits + 7u) / 8u;
    if (size < bitmap) return 0;
    if (bits % 8u && src[bitmap - 1u] >> (bits % 8u)) return 0;
    unsigned int needed = bitmap;
    for (unsigned int index = 0; index < bits; ++index)
        if (src[index / 8u] & (1u << (index % 8u)))
            needed += mnm_ld_block_size(extent, (index % blocks) * MNM_LD_BLOCK);
    return size == needed;
}

/* Apply only after mnm_ld_valid. Dense and sparse forms write the same bytes. */
static inline void mnm_ld_apply(const unsigned char* src, unsigned int size,
        unsigned char* const fields[MNM_LD_FIELDS], unsigned int extent) {
    if (size == extent * MNM_LD_FIELDS) {
        for (unsigned int field = 0; field < MNM_LD_FIELDS; ++field)
            mnm_ld_copy(fields[field], src + field * extent, extent);
        return;
    }
    unsigned int blocks = mnm_ld_blocks(extent);
    const unsigned char* payload = src + (blocks * MNM_LD_FIELDS + 7u) / 8u;
    for (unsigned int field = 0; field < MNM_LD_FIELDS; ++field) {
        for (unsigned int block = 0; block < blocks; ++block) {
            unsigned int index = field * blocks + block;
            if (!(src[index / 8u] & (1u << (index % 8u)))) continue;
            unsigned int offset = block * MNM_LD_BLOCK;
            unsigned int length = mnm_ld_block_size(extent, offset);
            mnm_ld_copy(fields[field] + offset, payload, length);
            payload += length;
        }
    }
}

static inline unsigned int mnm_ld_reply_checksum(const unsigned char* data, unsigned int size) {
    unsigned int hash = 2166136261u;
    unsigned int a = size < MNM_LD_REPLY_CHECKSUM ? size : MNM_LD_REPLY_CHECKSUM;
    for (unsigned int i = 0; i < a; ++i) hash = (hash ^ data[i]) * 16777619u;
    unsigned int b = size < MNM_LD_REPLY_PREFIX ? size : MNM_LD_REPLY_PREFIX;
    for (unsigned int i = a; i < b; ++i) hash = hash * 16777619u;
    for (unsigned int i = b; i < size; ++i) hash = (hash ^ data[i]) * 16777619u;
    return hash;
}
