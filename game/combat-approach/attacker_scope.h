#ifndef MNM_COMBAT_ATTACKER_SCOPE_H
#define MNM_COMBAT_ATTACKER_SCOPE_H

enum MnmCombatAttackerScope {
    MNM_COMBAT_CROCODILES,
    MNM_COMBAT_ORDINARY_GROUND_MELEE
};

struct MnmCombatGroundProfile {
    unsigned type, width, height, can_fly, swimming_ability;
};

/* The recovered wizard classes are 0 and 24–26. Type 27 has special
 * handling, and ordinary movement unconditionally refuses type 22. */
static inline int mnm_combat_ground_profile_supported(
    enum MnmCombatAttackerScope scope, struct MnmCombatGroundProfile profile) {
    if (profile.width < 1 || profile.width > 2 || profile.height < 1 || profile.height > 5 ||
        profile.can_fly || profile.swimming_ability > 3)
        return 0;
    if (scope == MNM_COMBAT_CROCODILES)
        return profile.type == 17;
    return scope == MNM_COMBAT_ORDINARY_GROUND_MELEE &&
        profile.type >= 1 && profile.type <= 23 && profile.type != 22 &&
        profile.swimming_ability != 2;
}

#endif
