#pragma once
#include "../command-session/native_owner_sources.hpp"
#include "encounter_combat_api.hpp"
#include "encounter_profile.hpp"
#include <functional>
#include <optional>

namespace mnm::encounter {

// Exact PE32 Chaos.exe Brain.dat Kind 8/9/11/12/13/14 duration curve
// (exponential draw + travel time, matching owner_campaign_candidates.cpp &
// owner_campaign_kind11.cpp).
unsigned campaignStrategicTaskDuration(unsigned kind, int travel,
                                       cs::model::RandomState &rng);

// Process world map item pickups (even when strategic AI planning is disabled),
// PoP ownership telemetry, and—when ownerSources/mixed scheduling is absent—
// non-ownerSources fallback squad orders via the single shared Kind 7-14
// candidate evaluator. AI wizard defensive/evasion orders (Kinds 10 / 12 / 13)
// are coordinated directly with brain1 spellcasting inside WizardFrame.
void advanceStrategicWorldAndWizards(cs::Continuation &c, const Profile &profile,
                                     cs::model::OwnedCreatureCommands &commands,
                                     const cs::NativeConsequences &fx);

// Unified wizard brain1 + strategic defensive/evasion (Kinds 10 / 12 / 13)
// coordination helpers invoked by WizardFrame (wizards_ai.cpp / wizards.cpp).
bool wizardNeedsEmergencyHazardEscape(const cs::Continuation &c, unsigned actor);

std::optional<cs::NativeStrategicCandidate> evaluateBestWizardStrategicDefense(
    cs::Continuation &c, const Profile &profile, unsigned actor,
    bool allowPassive = false, bool useBrainRng = false);

bool hasActiveWizardStrategicDefense(const cs::Continuation &c, unsigned actor,
                                     unsigned *outKind = nullptr,
                                     float *outScore = nullptr);

bool installWizardStrategicDefense(cs::Continuation &c, const Profile &profile,
                                   cs::model::OwnedCreatureCommands &commands,
                                   unsigned actor,
                                   const cs::NativeStrategicCandidate &cand);

void cancelWizardStrategicDefense(cs::Continuation &c, unsigned actor);

void cleanupAndExecuteWizardStrategicDefense(
    cs::Continuation &c, const Profile &profile,
    cs::model::OwnedCreatureCommands &commands, unsigned actor,
    bool pauseMovementForCast);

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
    const std::function<bool(unsigned source, unsigned target)> &clearShotFn,
    int *outBrainCostUnits = nullptr,
    cs::model::RandomState *brainRng = nullptr,
    int maxStandSearchExpansions = -1);

} // namespace mnm::encounter
