#pragma once

#include "bot_types.hpp"

#include <vector>

namespace mnm::completion_bot {

BotEra classifyBotEra(bool fromSav,
                      const RegionSpec &spec,
                      unsigned maxMana,
                      unsigned maxHp,
                      bool hasCure,
                      bool hasOrnithopter);

BotPolicy makeBasePolicy(BotEra era,
                         const RegionSpec &spec,
                         const enc::Profile &profile,
                         const assets::ScenarioScript &script);

// Produces an ordered list of orthogonal authentic tactical arms for
// Checkpoint-and-Branch Search tailored to the detected era/loadout.
// Arm 0 is always the proven baseline policy (zero regressions on passing maps).
std::vector<BotPolicy> makeSearchArms(const BotPolicy &basePolicy);

} // namespace mnm::completion_bot
