#pragma once

#include "pe32_dual_owner_brain.hpp"
#include <optional>

namespace mnm::encounter::brain1_detail {

// Returns true for all 43 Brain 1 spell evaluator kinds (16..58) handled by
// pe32_dual_owner_brain1.cpp (Kind 15 Summon and Kind 59 Mana Reserve are
// handled directly by owner_campaign_summon and owner_campaign_mana).
bool isBrain1SpellKind(unsigned kind) noexcept;

// Exact Chaos.exe 0x005d8474 task-kind -> spell ID mapping for Brain 1
// kinds 15..59 (returns 0 for multi-spell Kind 15 Summon, Kind 58 Script Cast,
// Kind 59 Mana Reserve, and non-Brain-1 kinds).
unsigned spellIdForBrain1Kind(unsigned kind) noexcept;

void prepareBrain1Spell(
    Pe32DualOwnerBrain::Brain1SpellScanState &st, unsigned kind,
    const cs::Continuation &c, const Profile &profile,
    const Pe32DualOwnerBrain &brain, int brainId, unsigned root, int tick,
    const cs::model::CampaignTaskSource &src,
    const Pe32DualBrainCastCallbacks *castCallbacks);

std::optional<float> nextBrain1SpellCandidate(
    Pe32DualOwnerBrain::Brain1SpellScanState &st,
    const cs::Continuation &c, const Profile &profile,
    const Pe32DualOwnerBrain &brain, int tick, int &budget,
    cs::model::RandomState &brainRng,
    const Pe32DualBrainCastCallbacks *castCallbacks);

void saveBrain1SpellWinner(
    const Pe32DualOwnerBrain::Brain1SpellScanState &st,
    std::optional<Pe32DualOwnerBrain::Brain1SpellCandidate> &winner);

int installBrain1SpellLifetime(
    Pe32DualOwnerBrain::InstalledTask::Brain1SpellTask &task,
    cs::Continuation &c, const Profile &profile,
    cs::model::OwnedCreatureCommands &commands);

void executeBrain1SpellTask(
    Pe32DualOwnerBrain::InstalledTask &task,
    cs::Continuation &c, const Profile &profile,
    cs::model::OwnedCreatureCommands &commands,
    const Pe32DualBrainCastCallbacks *castCallbacks,
    const Pe32DualBrainScriptCastBridge *scriptCastBridge);

void retireBrain1SpellTask(
    Pe32DualOwnerBrain::InstalledTask &task,
    cs::Continuation &c,
    cs::model::OwnedCreatureCommands &commands);

} // namespace mnm::encounter::brain1_detail
