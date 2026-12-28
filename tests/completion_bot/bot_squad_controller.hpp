#pragma once

#include "bot_navigation.hpp"
#include "bot_types.hpp"

#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace mnm::completion_bot {

struct SquadAssessment {
  std::vector<unsigned> combatSummons;
  std::vector<unsigned> flyingSummons;
  unsigned focusTargetSlot = UINT32_MAX;
  unsigned focusTargetHp = 0u;
  unsigned focusTargetMaxHp = 0u;
  bool focusIsCuringWizard = false;
  bool bossRegenDetected = false;
  bool burstWindowActive = false;
  bool shouldHoldAtRally = false;
  std::optional<cs::model::Cell> rallyCell;
};

// Evaluates player army readiness and enemy boss HP trajectory, managing rally
// staging and synchronized focus-fire burst windows to break curing enemy wizards.
SquadAssessment assessSquadAndBoss(const enc::CampaignMissionSession &session,
                                   BotRuntimeState &state,
                                   const BotPolicy &policy,
                                   cs::model::Cell wizPos,
                                   unsigned curMana,
                                   unsigned maxMana,
                                   const std::set<unsigned> &protectedKeySlots);

} // namespace mnm::completion_bot
