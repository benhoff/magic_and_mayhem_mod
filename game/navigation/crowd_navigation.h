#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Intentional native policy. No executable offsets, pointers, Qt or search ABI. */
#define MNM_CROWD_MAX_ACTORS 32u
#define MNM_CROWD_RADIUS 6
#define MNM_CROWD_MAX_PROBES 512u
typedef struct { int32_t x, y, z; } MnmCrowdCell;
typedef struct {
    uint32_t slot, generation, width, height;
    MnmCrowdCell position, original_goal;
} MnmCrowdActor;
typedef struct {
    uint32_t session, order, count;
    MnmCrowdCell dimensions, anchor;
    MnmCrowdActor actors[MNM_CROWD_MAX_ACTORS];
} MnmCrowdRequest;
enum MnmCrowdResult {
    MNM_CROWD_INVALID, MNM_CROWD_UNCHANGED, MNM_CROWD_SPREAD,
    MNM_CROWD_NO_SPACE, MNM_CROWD_PROBE_LIMIT
};
typedef struct {
    MnmCrowdCell goals[MNM_CROWD_MAX_ACTORS];
    uint32_t changed, probes, result;
} MnmCrowdPlan;
/* A positive answer certifies both standing legality and a local connection
 * from this actor's original goal, including current occupancy. Negative aborts
 * the entire plan; zero rejects only this candidate. Original destinations may
 * stand at different heights; each candidate keeps its actor's original Z.
 * Must not mutate request. */
typedef int (*MnmCrowdAdmit)(void*, uint32_t actor, MnmCrowdCell);
uint32_t mnm_crowd_plan(const MnmCrowdRequest*, MnmCrowdAdmit, void*, MnmCrowdPlan*);
int mnm_crowd_overlap(MnmCrowdCell, uint32_t width, uint32_t height,
                      MnmCrowdCell, uint32_t other_width, uint32_t other_height,
                      MnmCrowdCell dimensions);

/* Diagnostic observations do not issue commands. Sample timestamps are game
 * ticks; a quiet interval is not evidence of a blocker or a deadlock. */
typedef struct {
    uint32_t session, generation, order, tick, last_progress_tick, delivered;
    MnmCrowdCell position, assigned;
} MnmCrowdProgress;
enum MnmCrowdObservation {
    MNM_CROWD_PENDING, MNM_CROWD_MOVED, MNM_CROWD_QUIET,
    MNM_CROWD_ARRIVED, MNM_CROWD_REPLACED, MNM_CROWD_IDENTITY_CHANGED
};
void mnm_crowd_track(MnmCrowdProgress*, uint32_t session, uint32_t generation,
                     uint32_t order, uint32_t tick, MnmCrowdCell fine_position,
                     MnmCrowdCell assigned);
uint32_t mnm_crowd_observe(MnmCrowdProgress*, uint32_t session,
                          uint32_t generation, uint32_t tick,
                          MnmCrowdCell fine_position, MnmCrowdCell cell,
                          MnmCrowdCell engine_goal);
#ifdef __cplusplus
}
#endif
