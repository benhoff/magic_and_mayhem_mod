#pragma once

#include "bot_navigation.hpp"
#include "bot_types.hpp"

#include <optional>
#include <set>

namespace mnm::completion_bot {

struct EscortStatus {
  std::set<unsigned> protectedKeySlots;
  unsigned urgentAllySlot = UINT32_MAX;
  unsigned urgentAllyHpPct = 100u;
  cs::model::Cell urgentAllyPos{};
  int urgentAllyDist = INT32_MAX;
  bool urgentAllyIsWizard = false;

  unsigned escortThreatSlot = UINT32_MAX;
  int escortThreatDist = INT32_MAX;

  bool shouldTetherToEscort = false;
  std::optional<cs::model::Cell> tetherCell;
  unsigned hardCureManaReserve = 0u;
};

// Generic escort/ally protection assessor: tracks all defeat-critical allies,
// identifies acute threats near escorts, enforces Cure mana reserve, and computes
// a safe tether point keeping Cornelius within Cure/intercept range.
EscortStatus assessEscortStatus(const enc::CampaignMissionSession &session,
                                const BotRuntimeState &state,
                                const BotPolicy &policy,
                                cs::model::Cell wizPos,
                                bool hasCureSpell,
                                unsigned cureCost);

} // namespace mnm::completion_bot
