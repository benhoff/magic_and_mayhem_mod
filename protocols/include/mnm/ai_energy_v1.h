#pragma once

/* One little-endian request at a time on the original engine thread. The
 * guest releases request after writing the immutable numeric inputs. The host
 * acquires request and releases reply after writing the result. A timed-out
 * guest discards that result and waits for the reply ordinal before reusing
 * the request buffer. Only equal nonzero ordinals admit a reply. */
#define MNM_AI_ENERGY_MAGIC 0x3145414du /* MAE1 */
#define MNM_AI_ENERGY_VERSION 1u
#define MNM_AI_ENERGY_MAX 128u
#define MNM_AI_ENERGY_SHADOW 1u
#define MNM_AI_ENERGY_APPLY 2u
#define MNM_AI_ENERGY_MATCHES 32u
#define MNM_AI_ENERGY_WAIT_US 500u
#define MNM_AI_ENERGY_HEADER_WORDS 16u

typedef struct {
    unsigned int magic, version, bytes, mode;
    unsigned int ready, request, reply, dimension;
    unsigned int accepted, score, inexact;
    unsigned int matched, applied, refused, timed_out, disagreed;
    unsigned int values[MNM_AI_ENERGY_MAX];
    unsigned int matrix[MNM_AI_ENERGY_MAX * MNM_AI_ENERGY_MAX];
} MnmAiEnergyV1;

#define MNM_AI_ENERGY_BYTES (4u * (MNM_AI_ENERGY_HEADER_WORDS + MNM_AI_ENERGY_MAX + \
                                  MNM_AI_ENERGY_MAX * MNM_AI_ENERGY_MAX))
_Static_assert(sizeof(MnmAiEnergyV1) == MNM_AI_ENERGY_BYTES, "AI energy wire size");
