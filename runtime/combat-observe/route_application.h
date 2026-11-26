#ifndef MNM_COMBAT_ROUTE_APPLICATION_H
#define MNM_COMBAT_ROUTE_APPLICATION_H

#include "live_identity.h"

/* Owning World thread only. The producer must check support, hostilities,
 * standing, and reach. revision identifies the exact route-provider inputs,
 * including occupancy and collision data. Advance it after any such change.
 * An unavailable or discontinuous observation has revision zero. */
typedef struct {
    unsigned map, revision;
    unsigned extent[3];
    unsigned source_pose[6], target_pose[6];
} MnmCombatRouteObservation;

typedef struct {
    unsigned epoch, actor, actor_generation, order, target, target_generation;
    MnmCombatRouteObservation observation;
} MnmCombatRouteBinding;

typedef struct {
    MnmCombatRouteBinding binding;
    unsigned ticket, valid, exhausted, offered, used;
    unsigned original[5], destination[3];
} MnmCombatRouteApplication;

static inline int mnm_combat_route_equal(const unsigned *a, const unsigned *b, unsigned count) {
    for (unsigned i = 0; i < count; ++i)
        if (a[i] != b[i]) return 0;
    return 1;
}

static inline int mnm_combat_route_same(const MnmCombatRouteBinding *a,
                                       const MnmCombatRouteBinding *b) {
    const MnmCombatRouteObservation *x = &a->observation;
    const MnmCombatRouteObservation *y = &b->observation;
    return a->epoch == b->epoch && a->actor == b->actor &&
           a->actor_generation == b->actor_generation && a->order == b->order &&
           a->target == b->target && a->target_generation == b->target_generation &&
           x->map == y->map && x->revision == y->revision &&
           mnm_combat_route_equal(x->extent, y->extent, 3) &&
           mnm_combat_route_equal(x->source_pose, y->source_pose, 6) &&
           mnm_combat_route_equal(x->target_pose, y->target_pose, 6);
}

/* Observe when orders or eligibility may have changed, on ordinary World
 * samples, and again immediately before the original route CALL. Getting the
 * same pose back after a witnessed interruption still produces a new ticket. */
static inline unsigned mnm_combat_route_observe(MnmCombatRouteApplication *state,
                                               const MnmLiveIdentity *identity, unsigned actor,
                                               const MnmCombatRouteObservation *observation) {
    if (state->exhausted) return 0;
    if (!observation || !identity->epoch || !observation->map || !observation->revision ||
        !observation->extent[0] || !observation->extent[1] || !observation->extent[2] ||
        !mnm_live_attack(identity, actor) || identity->actors[actor].target == actor ||
        !identity->actors[actor].target_generation) {
        state->valid = state->offered = 0;
        return 0;
    }
    const MnmLiveActor *attacker = &identity->actors[actor];
    const MnmCombatRouteBinding binding = {
        identity->epoch, actor, attacker->generation, attacker->order,
        attacker->target, attacker->target_generation, *observation
    };
    if (state->valid && mnm_combat_route_same(&state->binding, &binding))
        return state->ticket;
    state->offered = state->used = 0;
    if (state->ticket == ~0u) {
        state->valid = 0;
        state->exhausted = 1;
        return 0;
    }
    state->binding = binding;
    state->valid = 1;
    return ++state->ticket;
}

/* Publish only a complete certified approach computed for this ticket. The
 * caller owns the proof and must supply the original five CALL arguments. */
static inline int mnm_combat_route_offer(MnmCombatRouteApplication *state, unsigned ticket,
                                        const unsigned original[5], const unsigned destination[3]) {
    if (!state->valid || ticket != state->ticket || state->offered || state->used)
        return 0;
    for (unsigned i = 0; i < 3; ++i)
        if (destination[i] >= state->binding.observation.extent[i]) return 0;
    if (mnm_combat_route_equal(original, destination, 3)) return 0;
    for (unsigned i = 0; i < 5; ++i) state->original[i] = original[i];
    for (unsigned i = 0; i < 3; ++i) state->destination[i] = destination[i];
    state->offered = 1;
    return 1;
}

/* The original callee is invoked exactly once by the caller in either case.
 * A mismatching real request retires the proposal as well. It cannot come
 * back after the original call, even if the arguments later match again. */
static inline int mnm_combat_route_apply(MnmCombatRouteApplication *state,
                                        const MnmLiveIdentity *identity, unsigned actor,
                                        const MnmCombatRouteObservation *observation,
                                        unsigned arguments[5]) {
    if (!mnm_combat_route_observe(state, identity, actor, observation) || !state->offered)
        return 0;
    state->offered = 0;
    state->used = 1;
    if (!mnm_combat_route_equal(arguments, state->original, 5)) return 0;
    for (unsigned i = 0; i < 3; ++i) arguments[i] = state->destination[i];
    return 1;
}

#endif
