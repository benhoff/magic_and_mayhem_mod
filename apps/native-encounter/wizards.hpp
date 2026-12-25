#pragma once
#include "encounter_combat_api.hpp"
#include "encounter_profile.hpp"
namespace mnm::encounter {
// Staged native composition; no callback or host pointer enters a checkpoint.
void castPlayerSpell(cs::Continuation &, const Profile &,
                     cs::model::OwnedCreatureCommands &, const cs::NativeConsequences &,
                     const game::CreatureIntent &);
void advanceWizardWorld(cs::Continuation &, const Profile &,
                        cs::model::OwnedCreatureCommands &,
                        const cs::NativeConsequences &);
// PE32 World::Update split: Phases 9..10 (wizard mana regen, pending cast windups,
// team/wizard AI controllers) run before creature pool/pathfinding, while Phase 15
// (spell/missile pool ticks) runs strictly after creatures (0x004970e0).
void advanceWizardPreCreature(cs::Continuation &, const Profile &,
                              cs::model::OwnedCreatureCommands &,
                              const cs::NativeConsequences &);
void advanceWizardPostCreatureSpells(
    cs::Continuation &, const Profile &,
    cs::model::OwnedCreatureCommands &,
    const cs::NativeConsequences &,
    const std::function<void(unsigned)> &stepProjectilesAtSlot = {});
void advanceWizardPostCreatureSummons(cs::Continuation &, const Profile &,
                                      cs::model::OwnedCreatureCommands &,
                                      const cs::NativeConsequences &);
game::Bytes loadWizardInputs(game::Bytes base, const std::filesystem::path &,
                             bool roster = false);
Profile decodeWizardInputs(game::Bytes);
} // namespace mnm::encounter
