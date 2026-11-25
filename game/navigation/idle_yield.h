#pragma once
#include "crowd_navigation.h"
#ifdef __cplusplus
extern "C" {
#endif
#define MNM_YIELD_MAX_PROBES 24u
#define MNM_YIELD_MAX_ATTEMPTS 2u
/* Intentional local policy. The adapter certifies idle ownership/order safety;
 * this layer never owns an actor pointer, queue or legacy simulation state. */
typedef struct {
    uint32_t session, order, tick, eligible, intent;
    MnmCrowdCell dimensions, next, mover_fine, blocker_fine;
    MnmCrowdActor mover, blocker;
    uint32_t forbidden_count;
    MnmCrowdActor forbidden[MNM_CROWD_MAX_ACTORS];
} MnmIdleYieldRequest;
typedef struct {
    uint32_t session, order, tick, since, cooldown, attempts, watching;
    uint32_t mover, mover_generation, blocker, blocker_generation, intent;
    uint32_t used[8];
    MnmCrowdCell mover_fine, blocker_fine, next, goal, dimensions;
} MnmIdleYieldState;
typedef struct { uint32_t ready, probes; MnmCrowdCell goal; } MnmIdleYieldPlan;
/* Copy the state before planning. Publish the candidate state only after a
 * ready plan's ordinary command append has been verified. Negative provider
 * answers abort. No command is proposed for malformed/stale snapshots. */
void mnm_idle_yield_plan(MnmIdleYieldState*, const MnmIdleYieldRequest*,
                          MnmCrowdAdmit, void*, MnmIdleYieldPlan*);
#ifdef __cplusplus
}
#endif
