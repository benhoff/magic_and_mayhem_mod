#ifndef MNM_OWNER_COUNT_SLICE_V1_H
#define MNM_OWNER_COUNT_SLICE_V1_H

#include <stdint.h>

/* Little-endian words in an owned shared file. Queue and decision indices
 * are values. The guest retains the actual containers and task objects. */
#define MNM_OWNER_COUNT_SLICE_MAGIC UINT32_C(0x3153434d)
#define MNM_OWNER_COUNT_SLICE_VERSION UINT32_C(1)
#define MNM_OWNER_COUNT_SLICE_BYTES UINT32_C(452)
#define MNM_OWNER_COUNT_SLICE_FILE "owner-count-slice-v1.bin"
#define MNM_OWNER_COUNT_SLICE_CHANNEL "MNM_OWNER_COUNT_SLICE_CHANNEL"
#define MNM_OWNER_COUNT_SLICE_LIMIT UINT32_C(1000000)
#define MNM_OWNER_COUNT_CACHE_MAGIC UINT32_C(0x3143434d)
#define MNM_OWNER_COUNT_CACHE_BYTES UINT32_C(364)
#define MNM_OWNER_COUNT_CACHE_CHANNEL "MNM_OWNER_COUNT_CACHE_CHANNEL"

enum {
    MNM_OWNER_QUEUE_GENERAL = 1,
    MNM_OWNER_QUEUE_WIZARD = 2,
    MNM_OWNER_QUEUE_OTHER = 3,
    MNM_OWNER_QUEUE_ROOT = 4,
    MNM_OWNER_QUEUE_PHASES = 5,
    MNM_OWNER_QUEUE_MASKS = 16,
};

typedef struct {
    uint32_t planning, execution, restore_snapshot;
    uint32_t next_phase[MNM_OWNER_QUEUE_PHASES][MNM_OWNER_QUEUE_MASKS];
    uint32_t plan_mask, retain_mask, refill_mask, visit_mask, execute_mask;
} MnmOwnerCountProgramV1;

/* Immutable launch artifact with the per-slice fields set to zero. */
typedef struct {
    uint32_t magic, version, bytes;
    MnmOwnerCountProgramV1 program;
} MnmOwnerCountCacheV1;

typedef struct {
    uint32_t magic, version, bytes;
    uint32_t ready, request, reply, accepted, committed;
    uint32_t world_tick, owner_clock, total, held;
    MnmOwnerCountProgramV1 program;
    uint32_t plans, executed, skipped, refills, retirements;
    uint32_t planning_left, execution_left, final_phase, final_queues, pending_tasks;
    uint32_t notify;
    uint32_t rng_before, rng_after;
} MnmOwnerCountSliceV1;

#ifdef __cplusplus
static_assert(sizeof(MnmOwnerCountSliceV1) == MNM_OWNER_COUNT_SLICE_BYTES);
static_assert(sizeof(MnmOwnerCountCacheV1) == MNM_OWNER_COUNT_CACHE_BYTES);
#else
_Static_assert(sizeof(MnmOwnerCountSliceV1) == MNM_OWNER_COUNT_SLICE_BYTES, "owner slice wire size");
_Static_assert(sizeof(MnmOwnerCountCacheV1) == MNM_OWNER_COUNT_CACHE_BYTES, "owner cache wire size");
#endif

#endif
