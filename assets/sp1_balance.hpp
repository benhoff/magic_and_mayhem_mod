#pragma once

#include "persistence.hpp"

namespace mnm::assets {

struct WizardDefinition;

// Opt-in official UK Service Pack 1 (v1.100) gameplay balance overlay.
// Only applied when explicitly enabled via user Preferences ("SP1 (v1.1) Balance");
// native defaults always preserve the installed v1.000 data untouched for oracle parity.
//
// Scope (omits dial-up chaos.cfg network delays and chatmessage.cfg lobby strings):
// - creature.cfg: Elf (CREATURE_3), Vampire (CREATURE_12), Eye (CREATURE_22) HP/rank XP.
// - spells.cfg:   Official v1.1 mana costs, durations, damage, ranges, and AI weights.
// - Greek{31,32,51,52}.wzd: Early-Greek AI wizard MaxMana / ControlLimit tuning.
void applySp1CreatureBalance(Config& creatureCfg);
void applySp1SpellBalance(Config& spellsCfg);
void applySp1WizardBalance(WizardDefinition& wizard);

} // namespace mnm::assets
