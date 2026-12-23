#pragma once
#include "encounter.hpp"
#include <functional>
#include <optional>

namespace mnm::encounter {

// Exact PE32 Chaos.exe Brain.dat Kind 8/9/11/12/13/14 duration curve
// (exponential draw + travel time, matching owner_campaign_candidates.cpp &
// owner_campaign_kind11.cpp).
unsigned campaignStrategicTaskDuration(unsigned kind, int travel,
                                       cs::model::RandomState &rng);

// Collect any active map items (mana shards, ingredients, talismans, food)
// touched by living actors, and advance strategic task families (8, 9, 11, 12, 13, 14).
void advanceStrategicTaskFamilies(cs::Continuation &c, const Profile &profile,
                                  cs::model::OwnedCreatureCommands &commands,
                                  const cs::NativeConsequences &fx);

// Full Stage S6 wizard tactical AI evaluator across the entire learned spellbook.
std::optional<cs::NativeWizardPlan> selectFullWizardTacticalPlan(
    const cs::Continuation &c, const Profile &profile,
    const cs::NativeWizardController &controller,
    const std::function<int(unsigned actor, unsigned spell, unsigned count)> &waitFn,
    const std::function<bool(unsigned source, unsigned target)> &clearShotFn);

} // namespace mnm::encounter
