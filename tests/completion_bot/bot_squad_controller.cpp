#include "bot_squad_controller.hpp"

#include <algorithm>
#include <cmath>

namespace mnm::completion_bot {

SquadAssessment assessSquadAndBoss(const enc::CampaignMissionSession &session,
                                   BotRuntimeState &state,
                                   const BotPolicy &policy,
                                   cs::model::Cell wizPos,
                                   unsigned curMana,
                                   unsigned maxMana,
                                   const std::set<unsigned> &protectedKeySlots) {
  SquadAssessment out;
  const auto &c = session.continuation();
  const auto dims = c.world.dimensions;

  for (unsigned i = 1u; i < c.world.creatures.size(); ++i) {
    const auto &cr = c.world.creatures[i];
    if (!isLiving(cr) || cr.ai.owner != 0 || cr.ai.type == 27u)
      continue;
    if (protectedKeySlots.count(i) > 0u)
      continue;
    if (cr.ai.type != 1u) // Exclude Brownie utility carriers from combat squad count
      out.combatSummons.push_back(i);
    if (cr.ai.flying != 0)
      out.flyingSummons.push_back(i);
  }

  // Pick primary killable hostile wizard (preferring lowest-HP or nearest active boss)
  int bestScore = INT32_MAX;
  for (const auto &act : session.actors()) {
    if (!act.isWizard || act.slot == 0u || act.exited || act.slot >= c.world.creatures.size())
      continue;
    const auto &cr = c.world.creatures[act.slot];
    if (!isLiving(cr) || cr.ai.maximumHealth >= 5000u)
      continue;
    if (cr.ai.owner <= 0 || cr.ai.owner >= 8 || c.world.relation[0][unsigned(cr.ai.owner)] != 0)
      continue;
    const int d = chebDistXY(wizPos, cr.ai.position, dims);
    const int sc = d + int(cr.ai.health / 30u);
    if (sc < bestScore) {
      bestScore = sc;
      out.focusTargetSlot = act.slot;
      out.focusTargetHp = cr.ai.health;
      out.focusTargetMaxHp = cr.ai.maximumHealth;
      out.focusIsCuringWizard = (cr.ai.maximumHealth >= 250u);
    }
  }

  if (out.focusTargetSlot == UINT32_MAX) {
    state.squadBurstActive = false;
    return out;
  }

  // Detect enemy Cure/regeneration stalls by watching HP bounce upward on the same focus boss
  if (state.squadFocusTargetSlot == out.focusTargetSlot) {
    if (state.squadPrevFocusHp < out.focusTargetMaxHp &&
        out.focusTargetHp >= state.squadPrevFocusHp + 20u) {
      ++state.squadFocusRegenCount;
    }
    state.squadPrevFocusHp = std::min(state.squadPrevFocusHp, out.focusTargetHp);
  } else {
    state.squadFocusTargetSlot = out.focusTargetSlot;
    state.squadPrevFocusHp = out.focusTargetHp;
    state.squadFocusRegenCount = 0u;
  }
  out.bossRegenDetected = (state.squadFocusRegenCount >= 1u);

  if (!policy.enableSquadRallyBurst || policy.strictBossHoardFloor ||
      !out.focusIsCuringWizard || state.startedZeroManaArmy)
    return out;

  const auto &boss = c.world.creatures[out.focusTargetSlot];
  const int bossDist = chebDistXY(wizPos, boss.ai.position, dims);

  if (state.squadBurstActive && state.tick < state.squadBurstUntilTick) {
    out.burstWindowActive = true;
    return out;
  }
  state.squadBurstActive = false;

  // Ready to unleash synchronized burst once we have >= 2 combat summons AND burst mana
  // (or >= 3 combat summons, or boss is already wounded < 55% HP or close <= 10 tiles).
  const unsigned burstManaFloor = std::min(maxMana * 45u / 100u, 120u);
  const bool armyReady = (out.combatSummons.size() >= 2u && curMana >= burstManaFloor) ||
                         (out.combatSummons.size() >= 3u) ||
                         (out.focusTargetMaxHp > 0u &&
                          out.focusTargetHp * 100u <= out.focusTargetMaxHp * 55u) ||
                         (bossDist <= 10);
  if (armyReady) {
    state.squadBurstActive = true;
    state.squadBurstUntilTick = state.tick + 180u;
    out.burstWindowActive = true;
    return out;
  }

  // Otherwise hold summons at a safe rally point 10..13 tiles from the boss (near Cornelius)
  // so creatures don't trickle in 1-by-1 into a curing enemy wizard!
  if (!out.combatSummons.empty() && bossDist > 10) {
    if (auto rally = findLegalStandNearCell(session, 0u, wizPos, 4, false, 1)) {
      out.shouldHoldAtRally = true;
      out.rallyCell = *rally;
    }
  }
  return out;
}

} // namespace mnm::completion_bot
