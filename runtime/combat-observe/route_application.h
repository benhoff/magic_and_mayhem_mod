#ifndef MNM_COMBAT_ROUTE_APPLICATION_H
#define MNM_COMBAT_ROUTE_APPLICATION_H

#include "live_identity.h"
#include "../../protocols/include/mnm/combat_route_v2.h"

typedef struct {
    unsigned slot, generation, submission;
} MnmCombatAttackMember;

typedef struct {
    unsigned count, epoch, target, target_generation;
    MnmCombatAttackMember members[MNM_CR_MAX_LARGE_GROUP];
} MnmCombatAttackBatch;

/* Slots come from one original input callback in original submission order.
 * Bind the exact pending submissions, then store slots in channel order. */
static inline int mnm_combat_attack_batch(MnmCombatAttackBatch *batch, const MnmLiveIdentity *identity,
                                          const unsigned *slots, unsigned count, unsigned target,
                                          unsigned capacity) {
    if (count < 2 || count > capacity || capacity > MNM_CR_MAX_LARGE_GROUP || identity->submitted < count || !identity->epoch ||
        identity->failed || target >= 256 || !identity->actors[target].generation) return 0;
    MnmCombatAttackBatch next = {count, identity->epoch, target, identity->actors[target].generation, {{0}}};
    for (unsigned i = 0; i < count; ++i) {
        const unsigned slot = slots[i];
        if (slot >= 256 || slot == target) return 0;
        const MnmLiveActor *actor = identity->actors + slot;
        if (!actor->generation || actor->pending_kind != 1 || actor->pending_target != target ||
            actor->pending != identity->submitted - (count-1-i)) return 0;
        unsigned at = i;
        while (at && next.members[at-1].slot > slot) {
            next.members[at] = next.members[at-1];
            --at;
        }
        next.members[at] = (MnmCombatAttackMember){slot, actor->generation, actor->pending};
    }
    *batch = next;
    return 1;
}

/* A waiting member must still have its original pending serial. Every ready
 * member must have accepted that exact submission and still own the order. */
static inline int mnm_combat_attack_ready(const MnmCombatAttackBatch *batch,
                                          const MnmLiveIdentity *identity, unsigned order_floor,
                                          unsigned *orders) {
    if (!batch->count || identity->failed || batch->epoch != identity->epoch ||
        batch->target_generation != identity->actors[batch->target].generation) return -1;
    int ready = 1;
    for (unsigned i = 0; i < batch->count; ++i) {
        const MnmCombatAttackMember *member = batch->members + i;
        const MnmLiveActor *actor = identity->actors + member->slot;
        if (actor->generation != member->generation) return -1;
        if (actor->pending == member->submission) {
            ready = 0;
        } else {
            if (actor->accepted_submission != member->submission || actor->order <= order_floor ||
                actor->target != batch->target || !mnm_live_attack(identity, member->slot)) return -1;
            orders[i] = actor->order;
        }
    }
    return ready;
}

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

/* Keep one-step horizontal reservations across the wrapped map. The worker
 * still certifies standing, reach and the whole route against the new pose. */
static inline int mnm_combat_route_adjacent_pose(const unsigned old[3], const unsigned now[3],
                                                 const unsigned extent[3]) {
    if (old[2] != now[2] || now[2] >= extent[2]) return 0;
    for (unsigned i = 0; i < 2; ++i) {
        if (old[i] >= extent[i] || now[i] >= extent[i]) return 0;
        const unsigned delta = old[i] < now[i] ? now[i] - old[i] : old[i] - now[i];
        if (delta > 1 && delta != extent[i] - 1) return 0;
    }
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
