#ifndef MNM_SUMMON_SCORE_V1_H
#define MNM_SUMMON_SCORE_V1_H

#include <stdint.h>

#define MNM_SUMMON_SCORE_MAGIC UINT32_C(0x3153534d)
#define MNM_SUMMON_SCORE_VERSION UINT32_C(1)
#define MNM_SUMMON_SCORE_BYTES UINT32_C(84)
#define MNM_SUMMON_SCORE_LIMIT UINT32_C(64)
#define MNM_SUMMON_SCORE_CHANNEL "MNM_SUMMON_SCORE_CHANNEL"

/* Little-endian words. Only the guest publishes requests and application counts.
 * At most one request is outstanding. A timed-out channel is never reused. */
typedef struct {
    uint32_t magic, version, bytes, ready;
    uint32_t request, reply, notify;
    uint32_t species, wait, input_bits, members, matching, choices, seen_enemy;
    uint32_t accepted, output_bits;
    uint32_t applied, timed_out, refused, disagreed, last_applied_species;
} MnmSummonScoreV1;

#ifdef __cplusplus
static_assert(sizeof(MnmSummonScoreV1) == MNM_SUMMON_SCORE_BYTES);
#else
_Static_assert(sizeof(MnmSummonScoreV1) == MNM_SUMMON_SCORE_BYTES, "summon score wire size");
#endif

#endif
