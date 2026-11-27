#ifndef MNM_COMBAT_ATTACKER_SCOPE_H
#define MNM_COMBAT_ATTACKER_SCOPE_H

enum MnmCombatAttackerScope {
    MNM_COMBAT_CROCODILES,
    MNM_COMBAT_SELECTED_GROUND_MELEE
};

/* Installed profiles admitted to original ground-melee route certification. */
static inline int mnm_combat_attacker_type(unsigned type, enum MnmCombatAttackerScope scope) {
    return type == 17 || (scope == MNM_COMBAT_SELECTED_GROUND_MELEE && (type == 10 || type == 11));
}

#endif
