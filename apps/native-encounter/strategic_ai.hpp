#pragma once
#include "../command-session/native_owner_sources.hpp"
#include "encounter.hpp"
#include <functional>
#include <optional>

namespace mnm::encounter {

// Exact PE32 Chaos.exe Brain.dat Kind 8/9/11/12/13/14 duration curve
// (exponential draw + travel time, matching owner_campaign_candidates.cpp &
// owner_campaign_kind11.cpp).
unsigned campaignStrategicTaskDuration(unsigned kind, int travel,
                                       cs::model::RandomState &rng);

// Process world map item pickups (even when strategic AI planning is disabled),
// PoP ownership telemetry, standalone AI wizard defensive/evasion orders
// (Kind 10 / 12 / 13), and—when ownerSources/mixed scheduling is absent—
// non-ownerSources fallback squad orders via the single shared Kind 7-14
// candidate evaluator.
void advanceStrategicWorldAndWizards(cs::Continuation &c, const Profile &profile,
                                     cs::model::OwnedCreatureCommands &commands,
                                     const cs::NativeConsequences &fx);

// Build unified PE32 brain0 strategic callbacks (Kinds 7-14) so ownerSources
// drives Kinds 6-14 through one shared advanceOwnerBrainDriver budget and
// advanceOwnerSourceDecision split/merge competition loop.
cs::NativeStrategicSourceServices buildNativeStrategicSourceServices(
    cs::Continuation &c, const Profile &profile,
    cs::model::OwnedCreatureCommands &commands,
    const cs::NativeConsequences &fx);

// Exact Chaos.exe 0x004571c0 -> 0x0049f7e0 / 0x0049f6e0 terrain-attenuated
// AoE blast estimate around a candidate aim cell (respecting 3D voxel walls,
// magic immunity, visibility, and optional fire protection).
struct NativeBlastEstimate {
  unsigned exposedEnemies = 0;
  unsigned exposedAllies = 0;
  int enemyDamageTotal = 0;
  int allyDamageTotal = 0;
};

NativeBlastEstimate evaluateNativeBlastTarget(
    const cs::Continuation &c, const Profile &profile, int casterOwner,
    cs::model::Cell center, unsigned radius, int initialPower,
    int falloffPerTile, bool fireDamage, bool affectAllies,
    bool affectWizards, unsigned excludeSlot = UINT32_MAX);

// Full Stage S6 wizard tactical AI evaluator across the entire learned spellbook.
std::optional<cs::NativeWizardPlan> selectFullWizardTacticalPlan(
    const cs::Continuation &c, const Profile &profile,
    const cs::NativeWizardController &controller,
    const std::function<int(unsigned actor, unsigned spell, unsigned count)> &waitFn,
    const std::function<bool(unsigned source, unsigned target)> &clearShotFn);

} // namespace mnm::encounter
