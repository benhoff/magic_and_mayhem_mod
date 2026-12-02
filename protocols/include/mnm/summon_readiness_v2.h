#ifndef MNM_SUMMON_READINESS_V2_H
#define MNM_SUMMON_READINESS_V2_H

#include "summon_readiness_v1.h"

#define MNM_SUMMON_READY_V2_VERSION UINT32_C(2)
#define MNM_SUMMON_READY_V2_BYTES UINT32_C(292)
#define MNM_SUMMON_READY_V2_LIMIT (2 * MNM_SUMMON_READY_LIMIT)
#define MNM_SUMMON_READY_ITEMS 42

enum { MNM_SUMMON_READY_HANDLED = 1, MNM_SUMMON_READY_FORWARD = 2 };

/* The original V1 prefix keeps its offsets. Each additional word represents
 * one slot's available mana magnitude. Zero means no credit from that slot.
 * A forward reply preserves original production scans and their side effects. */
typedef struct {
    uint32_t magic, version, bytes, ready;
    uint32_t request, reply, mode, caller;
    uint32_t caster, owner, spell, count;
    uint32_t cost, maximum, mana;
    uint32_t accepted, wait;
    uint32_t prepare_matches, execute_matches, prepare_applied, execute_applied;
    uint32_t timed_out, refused, disagreed;
    uint32_t inventory_enabled;
    uint32_t magnitudes[MNM_SUMMON_READY_ITEMS];
    uint32_t item_prepare_matches, item_execute_matches, item_prepare_applied, item_execute_applied;
    uint32_t item_prepare_forwarded, item_execute_forwarded;
} MnmSummonReadinessV2;

#ifdef __cplusplus
static_assert(sizeof(MnmSummonReadinessV2) == MNM_SUMMON_READY_V2_BYTES);
#else
_Static_assert(sizeof(MnmSummonReadinessV2) == MNM_SUMMON_READY_V2_BYTES, "summon readiness V2 wire size");
#endif

#endif
