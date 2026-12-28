#include "bot_escort_controller.hpp"

#include <algorithm>

namespace mnm::completion_bot {

EscortStatus assessEscortStatus(const enc::CampaignMissionSession &session,
                                const BotRuntimeState &state,
                                const BotPolicy &policy,
                                cs::model::Cell wizPos,
                                bool hasCureSpell,
                                unsigned cureCost) {
  EscortStatus out;
  const auto &c = session.continuation();
  const auto dims = c.world.dimensions;

  unsigned leadEscortSlot = UINT32_MAX;
  int leadEscortDist = INT32_MAX;

  for (const auto &act : session.actors()) {
    if (act.slot == 0u || act.exited || !act.keyCharacter || act.slot >= c.world.creatures.size())
      continue;
    if (state.deadRequiredForPortal.count(toLower(act.name)) > 0u)
      continue;
    const auto &a = c.world.creatures[act.slot];
    if (!isLiving(a))
      continue;
    const bool isAllied =
        (a.ai.owner == 0) ||
        (a.ai.owner > 0 && a.ai.owner < 8 && c.world.relation[0][unsigned(a.ai.owner)] != 0);
    if (!isAllied)
      continue;

    out.protectedKeySlots.insert(act.slot);
    const unsigned hpPct =
        a.ai.maximumHealth > 0u ? (a.ai.health * 100u / a.ai.maximumHealth) : 100u;
    const int d = chebDistXY(wizPos, a.ai.position, dims);
    if (hpPct < out.urgentAllyHpPct ||
        (hpPct == out.urgentAllyHpPct && d < out.urgentAllyDist)) {
      out.urgentAllySlot = act.slot;
      out.urgentAllyHpPct = hpPct;
      out.urgentAllyPos = a.ai.position;
      out.urgentAllyDist = d;
      out.urgentAllyIsWizard = act.isWizard;
    }
    if (d < leadEscortDist) {
      leadEscortDist = d;
      leadEscortSlot = act.slot;
    }
  }

  if (out.protectedKeySlots.empty())
    return out;

  if (hasCureSpell) {
    out.hardCureManaReserve = policy.escortCureManaReserve;
    if (policy.enableEscortTether)
      out.hardCureManaReserve = std::max(out.hardCureManaReserve, cureCost + 18u);
  }

  // Scan for hostiles threatening any protected ally within 10 tiles
  for (unsigned i = 1u; i < c.world.creatures.size(); ++i) {
    if (out.protectedKeySlots.count(i) > 0u)
      continue;
    const auto &h = c.world.creatures[i];
    if (!isLiving(h) || h.ai.type == 27u)
      continue;
    if (h.ai.owner == 0 || h.ai.owner < 0 || h.ai.owner >= 8 ||
        c.world.relation[0][unsigned(h.ai.owner)] != 0)
      continue;
    for (unsigned es : out.protectedKeySlots) {
      const auto &ea = c.world.creatures[es];
      const int d = chebDistXY(h.ai.position, ea.ai.position, dims);
      if (d <= 10 && d < out.escortThreatDist) {
        out.escortThreatDist = d;
        out.escortThreatSlot = i;
      }
    }
  }

  // Proactive Escort Tether: when enabled and a protected ally is advancing far from
  // Cornelius (>10 tiles) or facing an active threat (<9 tiles), tether Cornelius nearby.
  if (policy.enableEscortTether && leadEscortSlot != UINT32_MAX) {
    const unsigned targetSlot =
        (out.urgentAllySlot != UINT32_MAX && out.urgentAllyHpPct < 88u) ? out.urgentAllySlot
                                                                        : leadEscortSlot;
    const auto &ea = c.world.creatures[targetSlot];
    const int dWiz = chebDistXY(wizPos, ea.ai.position, dims);
    const bool underThreat = (out.escortThreatSlot != UINT32_MAX && out.escortThreatDist <= 9);
    const bool injured = (out.urgentAllyHpPct < 82u);
    const bool escortingOpenPortal = (!session.portals().empty() && dWiz >= 11 && dWiz <= 36);
    if (underThreat || injured || escortingOpenPortal) {
      if (auto stand = findLegalStandNearCell(session, 0u, ea.ai.position, 4, false, 1)) {
        out.shouldTetherToEscort = true;
        out.tetherCell = *stand;
      }
    }
  }

  return out;
}

} // namespace mnm::completion_bot
