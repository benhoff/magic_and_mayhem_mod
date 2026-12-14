#include "../runtime/combat-observe/route_application.h"

#ifndef MNM_COMBAT_ROUTE_ABI
#include <assert.h>
#include <stdio.h>
#define CHECK(value) do { ++checks; assert(value); } while (0)
#else
/* The freestanding i386 callback has no C library. */
void *memset(void *destination_bytes, int value, __SIZE_TYPE__ count) {
    unsigned char *bytes = destination_bytes;
    while (count--) *bytes++ = (unsigned char)value;
    return destination_bytes;
}
#define CHECK(value) do { ++checks; if (!(value)) route_abi_exit(2); } while (0)
static void route_abi_exit(unsigned code) {
    __asm__ volatile("int $0x80" : : "a"(1), "b"(code) : "memory");
    __builtin_unreachable();
}
#endif

static unsigned checks;
enum { attacker_slot = 11, target_slot = 2, peer_slot = 9 };

typedef struct {
    MnmLiveIdentity identity;
    MnmCombatRouteApplication application;
    MnmCombatRouteObservation world;
    unsigned reset[256];
    unsigned ticket;
} Fixture;

static const unsigned original[5] = {79, 23, 6, 1, 1};
static const unsigned destination[3] = {77, 24, 6};
static const unsigned player_move[3] = {77, 28, 6};

static void begin(Fixture *fixture) {
    *fixture = (Fixture){0};
    fixture->world = (MnmCombatRouteObservation){
        123, 1, {100, 100, 25},
        {81, 35, 6, 2592, 1120, 97}, {79, 23, 6, 2528, 736, 97}
    };
    mnm_live_sync(&fixture->identity, 1, 0x700000, 10, fixture->reset);
    mnm_live_commit(&fixture->identity, attacker_slot, 1, target_slot, 0);
    fixture->ticket = mnm_combat_route_observe(&fixture->application, &fixture->identity,
                                               attacker_slot, &fixture->world);
    CHECK(fixture->ticket);
}

static void setup(Fixture *fixture) {
    begin(fixture);
    CHECK(mnm_combat_route_offer(&fixture->application, fixture->ticket, original, destination));
}

static void expect_original(Fixture *fixture, const MnmCombatRouteObservation *world) {
    unsigned call[5] = {79, 23, 6, 1, 1};
    CHECK(!mnm_combat_route_apply(&fixture->application, &fixture->identity, attacker_slot,
                                  world, call));
    CHECK(mnm_combat_route_equal(call, original, 5));
    CHECK(!mnm_combat_route_offer(&fixture->application, fixture->ticket, original, destination));
}

static void expect_application(Fixture *fixture) {
    unsigned call[5] = {79, 23, 6, 1, 1};
    CHECK(mnm_combat_route_apply(&fixture->application, &fixture->identity, attacker_slot,
                                 &fixture->world, call));
    CHECK(mnm_combat_route_equal(call, destination, 3));
    CHECK(mnm_combat_route_equal(call + 3, original + 3, 2));
    expect_original(fixture, &fixture->world);
}

static void order_interruptions(Fixture *fixture) {
    setup(fixture);
    mnm_live_submit(&fixture->identity, attacker_slot, 2, 0, player_move);
    expect_original(fixture, &fixture->world); /* The move need not have committed yet. */
    mnm_live_commit(&fixture->identity, attacker_slot, 1, target_slot, 0);
    expect_original(fixture, &fixture->world); /* A duplicate attack cannot acknowledge the move. */
    mnm_live_commit(&fixture->identity, attacker_slot, 2, 0, player_move);
    expect_original(fixture, &fixture->world);
    mnm_live_submit(&fixture->identity, attacker_slot, 1, target_slot, 0);
    mnm_live_commit(&fixture->identity, attacker_slot, 1, target_slot, 0);
    expect_original(fixture, &fixture->world);
    unsigned fresh = mnm_combat_route_observe(&fixture->application, &fixture->identity,
                                              attacker_slot, &fixture->world);
    CHECK(fresh > fixture->ticket);
    CHECK(mnm_combat_route_offer(&fixture->application, fresh, original, destination));
    fixture->ticket = fresh;
    expect_application(fixture);

    setup(fixture);
    mnm_live_commit(&fixture->identity, attacker_slot, 1, peer_slot, 0);
    expect_original(fixture, &fixture->world);
    setup(fixture);
    mnm_live_commit(&fixture->identity, attacker_slot, 3, 0, player_move);
    expect_original(fixture, &fixture->world);
    setup(fixture);
    mnm_live_submit(&fixture->identity, 256, 0, 0, 0);
    expect_original(fixture, &fixture->world);
}

static void lifecycle_interruptions(Fixture *fixture) {
    setup(fixture);
    mnm_live_death(&fixture->identity, target_slot);
    expect_original(fixture, &fixture->world);
    mnm_live_birth(&fixture->identity, target_slot);
    mnm_live_commit(&fixture->identity, attacker_slot, 1, target_slot, 0);
    expect_original(fixture, &fixture->world);
    setup(fixture);
    mnm_live_death(&fixture->identity, attacker_slot);
    expect_original(fixture, &fixture->world);
    setup(fixture);
    mnm_live_birth(&fixture->identity, attacker_slot);
    expect_original(fixture, &fixture->world);
    setup(fixture);
    mnm_live_sync(&fixture->identity, 2, 0x700000, 11, fixture->reset);
    expect_original(fixture, &fixture->world);
    mnm_live_commit(&fixture->identity, attacker_slot, 1, target_slot, 0);
    expect_original(fixture, &fixture->world);
    setup(fixture);
    mnm_live_sync(&fixture->identity, 1, 0x700000, 9, fixture->reset);
    expect_original(fixture, &fixture->world);
    setup(fixture);
    fixture->world.map++;
    expect_original(fixture, &fixture->world);
}

static void geometry_interruptions(Fixture *fixture) {
    setup(fixture);
    fixture->world.target_pose[3]++; /* Fine pose changed within the same cell. */
    expect_original(fixture, &fixture->world);
    fixture->world.target_pose[3]--;
    expect_original(fixture, &fixture->world);
    setup(fixture);
    fixture->world.source_pose[0]++;
    expect_original(fixture, &fixture->world);
    setup(fixture);
    expect_original(fixture, 0); /* Gap, unsupported motion, or unavailable checks. */
    expect_original(fixture, &fixture->world);

    setup(fixture);
    mnm_live_submit(&fixture->identity, peer_slot, 2, 0, player_move);
    CHECK(mnm_combat_route_observe(&fixture->application, &fixture->identity, attacker_slot,
                                  &fixture->world) == fixture->ticket);
    fixture->world.revision++; /* The new occupancy intersects the certified approach. */
    expect_original(fixture, &fixture->world);
    fixture->world.revision++; /* Peer clears the cell. The old proof stays retired. */
    expect_original(fixture, &fixture->world);
}

static void request_interruptions(Fixture *fixture) {
    setup(fixture);
    unsigned other_call[5] = {79, 23, 6, 0, 1};
    const unsigned other_original[5] = {79, 23, 6, 0, 1};
    CHECK(!mnm_combat_route_apply(&fixture->application, &fixture->identity, attacker_slot,
                                  &fixture->world, other_call));
    CHECK(mnm_combat_route_equal(other_call, other_original, 5));
    expect_original(fixture, &fixture->world);
    setup(fixture);
    fixture->application.ticket = ~0u;
    fixture->ticket = ~0u;
    fixture->world.revision++;
    expect_original(fixture, &fixture->world);
    CHECK(fixture->application.exhausted);
    begin(fixture);
    const unsigned out_of_bounds[3] = {100, 24, 6};
    CHECK(!mnm_combat_route_offer(&fixture->application, fixture->ticket, original, out_of_bounds));
    CHECK(!mnm_combat_route_offer(&fixture->application, fixture->ticket, original, original));
    CHECK(mnm_combat_route_offer(&fixture->application, fixture->ticket, original, destination));
    expect_application(fixture);
}

#ifdef MNM_COMBAT_ROUTE_RETAINED
typedef struct {
    unsigned epoch, generation, order, kind, target, target_generation, pending;
} ObservedOrder;

#include "retained-route-cases.h"

static void recorded_order(Fixture *fixture, const ObservedOrder *event) {
    fixture->identity.epoch = event->epoch;
    fixture->identity.actors[recorded_actor] = (MnmLiveActor){
        .generation = event->generation, .order = event->order, .kind = event->kind,
        .target = event->target, .target_generation = event->target_generation,
        .pending = event->pending
    };
    if (event->kind == 1)
        fixture->identity.actors[event->target].generation = event->target_generation;
}

static void retained_exercise(void) {
    static Fixture fixture;
    begin(&fixture);
    recorded_order(&fixture, observed_orders);
    unsigned ticket = mnm_combat_route_observe(&fixture.application, &fixture.identity,
                                              recorded_actor, &fixture.world);
    CHECK(mnm_combat_route_offer(&fixture.application, ticket, original, destination));
    for (unsigned i = 1; i < sizeof(observed_orders) / sizeof(*observed_orders); ++i) {
        recorded_order(&fixture, observed_orders + i);
        unsigned forwarded[5] = {79, 23, 6, 1, 1};
        CHECK(!mnm_combat_route_apply(&fixture.application, &fixture.identity, recorded_actor,
                                      &fixture.world, forwarded));
        CHECK(mnm_combat_route_equal(forwarded, original, 5));
        CHECK(!mnm_combat_route_offer(&fixture.application, ticket, original, destination));
    }
    unsigned fresh = mnm_combat_route_observe(&fixture.application, &fixture.identity,
                                             recorded_actor, &fixture.world);
    CHECK(fresh > ticket);
    CHECK(mnm_combat_route_offer(&fixture.application, fresh, original, destination));
    unsigned forwarded[5] = {79, 23, 6, 1, 1};
    CHECK(mnm_combat_route_apply(&fixture.application, &fixture.identity, recorded_actor,
                                 &fixture.world, forwarded));
    CHECK(mnm_combat_route_equal(forwarded, destination, 3));

    setup(&fixture);
    CHECK(fixture.world.revision == occupancy_revisions[0]);
    for (unsigned i = 1; i < sizeof(occupancy_revisions) / sizeof(*occupancy_revisions); ++i) {
        fixture.world.revision = occupancy_revisions[i];
        expect_original(&fixture, &fixture.world);
    }
    fresh = mnm_combat_route_observe(&fixture.application, &fixture.identity,
                                     attacker_slot, &fixture.world);
    CHECK(fresh > fixture.ticket);
    CHECK(mnm_combat_route_offer(&fixture.application, fresh, original, destination));
    fixture.ticket = fresh;
    expect_application(&fixture);
}
#endif

static void moving_pose_bounds(void) {
    const unsigned extent[3] = {100, 100, 25};
    const unsigned start[3] = {0, 99, 3};
    const unsigned adjacent[3] = {99, 0, 3};
    const unsigned farther[3] = {2, 99, 3};
    const unsigned new_layer[3] = {0, 99, 4};
    const unsigned out_of_bounds[3] = {100, 99, 3};
    CHECK(mnm_combat_route_adjacent_pose(start, start, extent));
    CHECK(mnm_combat_route_adjacent_pose(start, adjacent, extent));
    CHECK(mnm_combat_route_adjacent_pose(adjacent, start, extent));
    CHECK(!mnm_combat_route_adjacent_pose(start, farther, extent));
    CHECK(!mnm_combat_route_adjacent_pose(start, new_layer, extent));
    CHECK(!mnm_combat_route_adjacent_pose(start, out_of_bounds, extent));
}

static void exercise(void) {
    moving_pose_bounds();
    static Fixture fixture;
    setup(&fixture);
    expect_application(&fixture);
    order_interruptions(&fixture);
    lifecycle_interruptions(&fixture);
    geometry_interruptions(&fixture);
    request_interruptions(&fixture);
#ifdef MNM_COMBAT_ROUTE_RETAINED
    retained_exercise();
#endif
}

#ifndef MNM_COMBAT_ROUTE_ABI
int main(void) {
    exercise();
    printf("combat route interruption checks: %u\n", checks);
    return 0;
}
#else
extern unsigned callback_count;
void observe(unsigned, const unsigned *) __asm__("_combat_decision_observe");
void observe(unsigned kind, const unsigned *registers) {
    static Fixture fixture;
    ++callback_count;
    CHECK(kind == (callback_count - 1) % 4 + 1);
    if (callback_count == 1) exercise();
    if (kind != 1) return;
    begin(&fixture);
    const unsigned call[5] = {5, 6, 7, 1, 1};
    CHECK(mnm_combat_route_offer(&fixture.application, fixture.ticket, call, destination));
    if (callback_count == 1)
        mnm_live_submit(&fixture.identity, attacker_slot, 2, 0, player_move);
    if (callback_count == 9)
        fixture.world.revision++;
    unsigned *arguments = (void *)(registers[3] + 8);
    CHECK(mnm_combat_route_apply(&fixture.application, &fixture.identity, attacker_slot,
                                 &fixture.world, arguments) == (callback_count == 5));
    /* The real wrapper must restore caller state around the guarded callback. */
    static const unsigned mxcsr = 0x1f80;
    __asm__ volatile("ldmxcsr %0; pxor %%xmm0,%%xmm0; pcmpeqd %%xmm7,%%xmm7; fninit; fldz; cld; clc"
                     : : "m"(mxcsr) : "memory");
}
#endif
