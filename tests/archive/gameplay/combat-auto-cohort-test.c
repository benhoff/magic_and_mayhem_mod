#include "../runtime/combat-observe/route_application.h"
#include <assert.h>
#include <stdio.h>

static MnmLiveIdentity identity;
static MnmCombatAttackBatch batch;
static unsigned generations[256], orders[MNM_CR_MAX_LARGE_GROUP];
static const unsigned target = 2, slots[] = {11, 5, 9};

static void reset(void) {
    identity = (MnmLiveIdentity){0};
    batch = (MnmCombatAttackBatch){0};
    assert(mnm_live_sync(&identity, 1, 0x700000, 10, generations));
}

static void submit_group(void) {
    for (unsigned i = 0; i < 3; ++i)
        mnm_live_submit(&identity, slots[i], 1, target, 0);
    assert(mnm_combat_attack_batch(&batch, &identity, slots, 3, target, MNM_CR_MAX_GROUP));
}

static void large_batches(void) {
    const unsigned slots[] = {19, 5, 11, 24, 7, 15, 18, 9, 23};
    for (unsigned count = 6; count <= 8; ++count) {
        reset();
        for (unsigned i = 0; i < count; ++i)
            mnm_live_submit(&identity, slots[i], 1, target, 0);
        assert(!mnm_combat_attack_batch(&batch, &identity, slots, count, target, MNM_CR_MAX_GROUP));
        assert(mnm_combat_attack_batch(&batch, &identity, slots, count, target, MNM_CR_MAX_LARGE_GROUP));
        for (unsigned i = count; i-- > 1;)
            mnm_live_commit(&identity, slots[i], 1, target, 0);
        assert(!mnm_combat_attack_ready(&batch, &identity, 0, orders));
        mnm_live_commit(&identity, slots[0], 1, target, 0);
        assert(mnm_combat_attack_ready(&batch, &identity, 0, orders) == 1 && batch.count == count);
        for (unsigned i = 1; i < count; ++i)
            assert(batch.members[i - 1].slot < batch.members[i].slot && orders[i]);
        mnm_live_submit(&identity, slots[count-1], 1, target, 0);
        assert(mnm_combat_attack_ready(&batch, &identity, 0, orders) == -1);
    }
    reset();
    for (unsigned i = 0; i < 9; ++i)
        mnm_live_submit(&identity, slots[i], 1, target, 0);
    assert(!mnm_combat_attack_batch(&batch, &identity, slots, 9, target, MNM_CR_MAX_LARGE_GROUP));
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
    assert(!mnm_combat_attack_batch(&batch, &identity, slots, 0, target, MNM_CR_MAX_GROUP));
    assert(!mnm_combat_attack_batch(&batch, &identity, slots, 6, target, MNM_CR_MAX_GROUP));

    reset();
    mnm_live_submit(&identity, 9, 1, target, 0);
    mnm_live_submit(&identity, 9, 1, target, 0);
    const unsigned duplicate[] = {9, 9};
    assert(!mnm_combat_attack_batch(&batch, &identity, duplicate, 2, target, MNM_CR_MAX_GROUP));
    mnm_live_submit(&identity, 9, 1, target, 0);
    mnm_live_submit(&identity, 5, 1, target + 1, 0);
    const unsigned mixed[] = {9, 5};
    assert(!mnm_combat_attack_batch(&batch, &identity, mixed, 2, target, MNM_CR_MAX_GROUP));

    reset();
    submit_group();
    const unsigned after[] = {12, 8};
    mnm_live_submit(&identity, 12, 1, 4, 0);
    mnm_live_submit(&identity, 8, 1, 4, 0);
    assert(mnm_combat_attack_batch(&batch, &identity, after, 2, 4, MNM_CR_MAX_GROUP));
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
    large_batches();
    puts("Automatic Attack batch controls passed");
}
