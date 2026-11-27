#include "../runtime/combat-observe/route_application.h"
#include <assert.h>
#include <stdio.h>

static MnmLiveIdentity identity;
static MnmCombatAttackBatch batch;
static unsigned generations[256], orders[MNM_CR_MAX_GROUP];
static const unsigned target = 2, slots[] = {11, 5, 9};

static void reset(void) {
    identity = (MnmLiveIdentity){0};
    batch = (MnmCombatAttackBatch){0};
    assert(mnm_live_sync(&identity, 1, 0x700000, 10, generations));
}

static void submit_group(void) {
    for (unsigned i = 0; i < 3; ++i)
        mnm_live_submit(&identity, slots[i], 1, target, 0);
    assert(mnm_combat_attack_batch(&batch, &identity, slots, 3, target));
}

int main(void) {
    reset();
    mnm_live_commit(&identity, 25, 1, target, 0);
    submit_group();
    assert(!mnm_combat_attack_ready(&batch, &identity, 0, orders));
    mnm_live_commit(&identity, 9, 1, target, 0);
    mnm_live_commit(&identity, 5, 1, target, 0);
    assert(!mnm_combat_attack_ready(&batch, &identity, 0, orders));
    mnm_live_commit(&identity, 11, 1, target, 0);
    assert(batch.members[0].slot == 5 && batch.members[1].slot == 9 && batch.members[2].slot == 11);
    assert(mnm_combat_attack_ready(&batch, &identity, 0, orders) == 1);
    assert(orders[0] == 3 && orders[1] == 2 && orders[2] == 4);
    assert(mnm_combat_attack_ready(&batch, &identity, 4, orders) == -1);
    const unsigned xyz[] = {81, 26, 7};
    mnm_live_submit(&identity, 5, 2, 0, xyz);
    mnm_live_commit(&identity, 5, 2, 0, xyz);
    mnm_live_commit(&identity, 5, 1, target, 0);
    assert(mnm_combat_attack_ready(&batch, &identity, 0, orders) == -1);

    reset();
    submit_group();
    mnm_live_submit(&identity, 5, 1, target, 0);
    mnm_live_commit(&identity, 5, 1, target, 0);
    assert(mnm_combat_attack_ready(&batch, &identity, 0, orders) == -1);

    reset();
    submit_group();
    mnm_live_birth(&identity, target);
    assert(mnm_combat_attack_ready(&batch, &identity, 0, orders) == -1);
    assert(!mnm_combat_attack_batch(&batch, &identity, slots, 0, target));
    assert(!mnm_combat_attack_batch(&batch, &identity, slots, 6, target));

    reset();
    mnm_live_submit(&identity, 9, 1, target, 0);
    mnm_live_submit(&identity, 9, 1, target, 0);
    const unsigned duplicate[] = {9, 9};
    assert(!mnm_combat_attack_batch(&batch, &identity, duplicate, 2, target));
    mnm_live_submit(&identity, 9, 1, target, 0);
    mnm_live_submit(&identity, 5, 1, target + 1, 0);
    const unsigned mixed[] = {9, 5};
    assert(!mnm_combat_attack_batch(&batch, &identity, mixed, 2, target));

    reset();
    submit_group();
    const unsigned after[] = {12, 8};
    mnm_live_submit(&identity, 12, 1, 4, 0);
    mnm_live_submit(&identity, 8, 1, 4, 0);
    assert(mnm_combat_attack_batch(&batch, &identity, after, 2, 4));
    mnm_live_commit(&identity, 8, 1, 4, 0);
    mnm_live_commit(&identity, 12, 1, 4, 0);
    assert(mnm_combat_attack_ready(&batch, &identity, 0, orders) == 1);
    assert(batch.target == 4 && batch.count == 2 && batch.members[0].slot == 8 && batch.members[1].slot == 12);

    reset();
    submit_group();
    mnm_live_death(&identity, target);
    assert(mnm_combat_attack_ready(&batch, &identity, 0, orders) == 0);
    assert(mnm_live_sync(&identity, 2, 0x700000, 10, generations));
    assert(mnm_combat_attack_ready(&batch, &identity, 0, orders) == -1);
    puts("Automatic Attack batch controls passed");
}
