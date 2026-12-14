#pragma once
#include "encounter.hpp"
namespace mnm::encounter {
// Staged native composition; no callback or host pointer enters a checkpoint.
void castPlayerSpell(cs::Continuation &, const Profile &,
                     cs::model::OwnedCreatureCommands &, const cs::NativeConsequences &,
                     const game::CreatureIntent &);
void advanceWizardWorld(cs::Continuation &, const Profile &,
                        cs::model::OwnedCreatureCommands &,
                        const cs::NativeConsequences &);
game::Bytes loadWizardInputs(game::Bytes base, const std::filesystem::path &,
                             bool roster = false);
Profile decodeWizardInputs(game::Bytes);
} // namespace mnm::encounter
