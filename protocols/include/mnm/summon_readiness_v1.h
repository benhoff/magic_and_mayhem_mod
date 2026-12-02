#ifndef MNM_SUMMON_READINESS_V1_H
#define MNM_SUMMON_READINESS_V1_H

#include <stdint.h>

#define MNM_SUMMON_READY_MAGIC UINT32_C(0x3152534d)
#define MNM_SUMMON_READY_VERSION UINT32_C(1)
#define MNM_SUMMON_READY_BYTES UINT32_C(96)
#define MNM_SUMMON_READY_PREPARE_LIMIT UINT32_C(64)
#define MNM_SUMMON_READY_EXECUTE_LIMIT UINT32_C(128)
#define MNM_SUMMON_READY_LIMIT (MNM_SUMMON_READY_PREPARE_LIMIT + MNM_SUMMON_READY_EXECUTE_LIMIT)
#define MNM_SUMMON_READY_CHANNEL "MNM_SUMMON_READINESS_CHANNEL"

enum { MNM_SUMMON_READY_SHADOW = 1, MNM_SUMMON_READY_APPLY = 2 };
enum { MNM_SUMMON_READY_PREPARE = 1, MNM_SUMMON_READY_EXECUTE = 2 };

/* Little-endian words, single outstanding request. The host only publishes
 * accepted, wait, ready and reply. Scope is one cast with sufficient mana. */
typedef struct {
    uint32_t magic, version, bytes, ready;
    uint32_t request, reply, mode, caller;
    uint32_t caster, owner, spell, count;
    uint32_t cost, maximum, mana;
    uint32_t accepted, wait;
    uint32_t prepare_matches, execute_matches, prepare_applied, execute_applied;
    uint32_t timed_out, refused, disagreed;
} MnmSummonReadinessV1;

#ifdef __cplusplus
static_assert(sizeof(MnmSummonReadinessV1) == MNM_SUMMON_READY_BYTES);
#else
_Static_assert(sizeof(MnmSummonReadinessV1) == MNM_SUMMON_READY_BYTES, "summon readiness wire size");
#endif

#endif
