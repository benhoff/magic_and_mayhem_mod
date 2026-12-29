#include "bot_playguide_controller.hpp"

#include "../../game/simulation/difficulty_artifacts.hpp"

#include <algorithm>
#include <cmath>

namespace mnm::completion_bot {

namespace {

bool isSpellLearnedOnWizard(const cs::Continuation &c, unsigned spellId) {
  return c.native.wizards && !c.native.wizards->controllers.empty() &&
         spellId < c.native.wizards->controllers[0].learned.size() &&
         c.native.wizards->controllers[0].learned[spellId];
}

unsigned spellManaCost(const cs::Continuation &c, unsigned spellId) {
  if (c.native.wizards && spellId < c.native.wizards->admission.spells.size())
    return c.native.wizards->admission.spells[spellId].cost;
  return 999u;
}

unsigned inventoryManaSpriteBonus(const cs::model::AutonomousCreature &wiz) {
  unsigned total = 0u;
  for (const auto &item : wiz.inventory) {
    if (item.available && item.count > 0u && item.kind == 19u)
      total += std::min<unsigned>(item.count, 3u) * 50u;
  }
  return total;
}

bool isSummonHoldingPoP(cs::model::Cell pos, const std::vector<cs::model::Cell> &powerPoints) {
  for (const auto &pp : powerPoints) {
    if (pos == pp)
      return true;
  }
  return false;
}

} // namespace

// ---------------------------------------------------------------------------
// 1. Hoard-and-Burst Boss Window
// ---------------------------------------------------------------------------
BossHoardBurstPlan assessBossHoardBurst(const enc::CampaignMissionSession &session,
                                        BotRuntimeState &state,
                                        const BotPolicy &policy,
                                        const SquadAssessment &squad,
                                        cs::model::Cell wizPos,
                                        unsigned curMana,
                                        unsigned maxMana,
                                        int nearestHostileDist) {
  BossHoardBurstPlan plan;
  if (!policy.enableBossHoardBurst || state.startedZeroManaArmy ||
      squad.focusTargetSlot == UINT32_MAX || !squad.focusIsCuringWizard) {
    state.bossHoardActive = false;
    return plan;
  }

  const auto &c = session.continuation();
  if (c.world.creatures.empty() || squad.focusTargetSlot >= c.world.creatures.size()) {
    state.bossHoardActive = false;
    return plan;
  }
  const auto &wiz = c.world.creatures[0];
  const auto &boss = c.world.creatures[squad.focusTargetSlot];
  if (!isLiving(boss)) {
    state.bossHoardActive = false;
    return plan;
  }

  plan.focusBossSlot = squad.focusTargetSlot;
  const std::size_t mapPopCount =
      session.profile().mps ? session.profile().mps->powerPoints.size() : 0u;
  const bool isGreek5PoP = (maxMana <= 600u && mapPopCount == 5u && boss.ai.maximumHealth <= 750u);
  const bool isMed8PoP = (maxMana > 600u && mapPopCount == 8u);
  const unsigned hoardCap =
      policy.strictBossHoardFloor
          ? ((maxMana <= 600u && mapPopCount <= 2u)
                 ? 225u
                 : (isGreek5PoP
                        ? (boss.ai.health <= 450u ? 195u : 265u)
                        : (isMed8PoP ? 440u : 340u)))
          : 360u;
  const unsigned hoardFloor =
      policy.strictBossHoardFloor
          ? std::min<unsigned>(
                maxMana *
                    (isGreek5PoP ? (boss.ai.health <= 450u ? 36u : 49u)
                                 : (isMed8PoP ? 63u : 50u)) /
                    100u,
                hoardCap)
          : std::min<unsigned>(maxMana * 70u / 100u, hoardCap);
  const unsigned minFloor = std::min<unsigned>(maxMana * 55u / 100u, 220u);
  plan.burstManaFloor = (policy.strictBossHoardFloor || squad.bossRegenDetected ||
                         boss.ai.maximumHealth >= 850u)
                            ? hoardFloor
                            : minFloor;

  const bool bossLowHp =
      (boss.ai.maximumHealth > 0u && boss.ai.health * 100u <= boss.ai.maximumHealth * 35u);
  const unsigned effectiveBurstMana =
      policy.strictBossHoardFloor ? curMana : (curMana + inventoryManaSpriteBonus(wiz));

  const int bossDist = chebDistXY(wizPos, boss.ai.position, c.world.dimensions);
  const bool bossExecuteRange =
      (bossDist <= 12 && curMana >= 15u &&
       (boss.ai.health <= 120u ||
        (boss.ai.maximumHealth > 0u && boss.ai.health * 100u <= boss.ai.maximumHealth * 16u)));

  // On strictBossHoardFloor, never carry a stale burst window from t=1 into a late boss fight
  // at low mana (e.g. Medieval R14 marching on Mordred at 281 mp); cancel if far away & low mana,
  // but do NOT abort mid-march with >= 160 mp on 1500+ HP Overlords (Medieval R16 ChaosOverlord!)
  // or Medieval R10 (isMed8PoP) when marching from safe corner PoP (17,77,8) to Malduc.
  if (policy.strictBossHoardFloor && state.squadBurstActive && bossDist > 14 &&
      (boss.ai.maximumHealth >= 1500u
           ? (curMana < std::min<unsigned>(160u, plan.burstManaFloor / 2u))
           : (isMed8PoP ? (curMana < 150u) : (curMana + 100u < plan.burstManaFloor))) &&
      !bossLowHp) {
    state.squadBurstActive = false;
  }

  // Stay in active burst window until timer expires or mana drops below emergency reserve.
  const unsigned burstStopMana =
      (policy.strictBossHoardFloor && boss.ai.maximumHealth >= 2800u &&
       boss.ai.health > 400u)
          ? 110u
          : ((policy.strictBossHoardFloor && isGreek5PoP) ? 6u : 30u);
  if (policy.strictBossHoardFloor && state.squadBurstActive && curMana < burstStopMana &&
      !bossLowHp) {
    state.squadBurstActive = false;
  }
  if (bossExecuteRange || (state.squadBurstActive && state.tick < state.squadBurstUntilTick &&
                           (curMana >= burstStopMana || bossLowHp))) {
    if (policy.strictBossHoardFloor &&
        ((bossDist > 14 &&
          (boss.ai.maximumHealth >= 2200u
               ? (curMana >= plan.burstManaFloor / 2u)
               : (isMed8PoP ? (curMana >= 150u) : (curMana + 100u >= plan.burstManaFloor)))) ||
         ((boss.ai.maximumHealth >= 2200u || isMed8PoP) && bossDist <= 14 && curMana >= 85u)) &&
        state.tick + 120u > state.squadBurstUntilTick) {
      state.squadBurstUntilTick = state.tick + 260u;
    }
    state.bossHoardActive = false;
    plan.burstWindowActive = true;
    plan.popSpriteMidBurst = (curMana + 15u <= maxMana && curMana * 100u < maxMana * 70u);
    return plan;
  }

  // Trigger a fresh 220-tick burst window once mana + sprites reach hoard floor (or boss <= 35% HP,
  // or Cornelius already commands a 4+ summon combat army with >= 200 mp ready to push).
  const bool readyWithArmy =
      (!policy.strictBossHoardFloor && maxMana <= 600u && squad.combatSummons.size() >= 4u &&
       effectiveBurstMana >= std::min<unsigned>(plan.burstManaFloor, 200u));
  const bool readyToBurst =
      bossLowHp || readyWithArmy ||
      (effectiveBurstMana >= plan.burstManaFloor &&
       (squad.combatSummons.size() >= 1u || curMana >= plan.burstManaFloor));
  if (readyToBurst) {
    state.squadBurstActive = true;
    state.squadBurstUntilTick =
        state.tick +
        ((policy.strictBossHoardFloor && (isGreek5PoP || isMed8PoP))
             ? 700u
             : ((policy.strictBossHoardFloor && boss.ai.maximumHealth >= 2200u && bossDist > 14)
                    ? 600u
                    : 220u));
    state.bossHoardActive = false;
    plan.burstWindowActive = true;
    plan.popSpriteMidBurst = (curMana + 15u <= maxMana && curMana * 100u < maxMana * 70u);
    return plan;
  }

  // Otherwise enter hoard mode if not under lethal point-blank melee.
  if ((nearestHostileDist > 5 ||
       (policy.strictBossHoardFloor && maxMana <= 600u && nearestHostileDist > 1 &&
        bossDist > 12)) &&
      bossDist > 5 && curMana < plan.burstManaFloor) {
    state.bossHoardActive = true;
    plan.hoardMana = true;
  } else {
    state.bossHoardActive = false;
  }
  return plan;
}

// ---------------------------------------------------------------------------
// 2. Playguide Control & Counter Spells
// ---------------------------------------------------------------------------
std::optional<ControlSpellAction> evaluatePlayguideControlCast(
    const enc::CampaignMissionSession &session,
    const BotRuntimeState &state,
    const BotPolicy &policy,
    cs::model::Cell wizPos,
    unsigned curMana,
    unsigned maxMana,
    unsigned controlUsed,
    unsigned controlLimit,
    const std::set<unsigned> &curHostiles,
    const std::vector<unsigned> &playerSummons,
    const std::set<unsigned> &protectedKeySlots,
    bool rechargingMana,
    const std::vector<cs::model::Cell> &powerPoints) {
  if (!policy.enablePlayguideControlSpells)
    return std::nullopt;

  const auto &c = session.continuation();
  if (c.world.creatures.empty())
    return std::nullopt;
  const auto dims = c.world.dimensions;
  const unsigned tick = state.tick;
  const unsigned survivalReserve =
      std::max<unsigned>(policy.savSurvivalManaReserve, policy.escortCureManaReserve);

  // (a) Disenchant (43): strip enemy Iron Skin (mitigation90) or Fire Immunity (protection8c9)
  //     from hostile wizards or high-HP monsters within THROWCAST range.
  const bool lawBossIronSkinned = [&]() {
    if (!policy.strictBossHoardFloor || rechargingMana || curMana < 110u)
      return false;
    for (unsigned h : curHostiles) {
      if (h < c.world.creatures.size() && isLiving(c.world.creatures[h]) &&
          c.world.creatures[h].ai.type == 0u &&
          c.world.creatures[h].ai.maximumHealth >= 2800u &&
          c.world.creatures[h].ai.maximumHealth < 5000u &&
          h < c.execution.size() && c.execution[h].mitigation90 > 0u &&
          chebDistXY(wizPos, c.world.creatures[h].ai.position, dims) <= 12)
        return true;
    }
    return false;
  }();
  const unsigned disenchantCooldown = lawBossIronSkinned ? 28u : 140u;
  const std::size_t ctrlPopCountDis =
      session.profile().mps ? session.profile().mps->powerPoints.size() : 0u;
  const unsigned disenchantMinMana =
      spellManaCost(c, 43u) +
      ((policy.strictBossHoardFloor && (maxMana <= 600u || ctrlPopCountDis >= 8u))
           ? 20u
           : std::max(25u, survivalReserve));
  if (!rechargingMana && isSpellLearnedOnWizard(c, 43u) &&
      (state.lastDisenchantTick == 0u || tick >= state.lastDisenchantTick + disenchantCooldown) &&
      curMana >= disenchantMinMana) {
    unsigned bestTarget = UINT32_MAX;
    int bestScore = INT32_MIN;
    for (unsigned h : curHostiles) {
      if (h >= c.world.creatures.size() || !isLiving(c.world.creatures[h]))
        continue;
      const auto &cr = c.world.creatures[h];
      const bool hasIronSkin = (h < c.execution.size() && c.execution[h].mitigation90 > 0u);
      const bool hasFireProt = (cr.protection8c9 > 0u);
      if (!hasIronSkin && !hasFireProt)
        continue;
      const int d = chebDistXY(wizPos, cr.ai.position, dims);
      const int dz = std::abs(wizPos.z - cr.ai.position.z);
      const int maxDz =
          (cr.ai.type == 0u && policy.strictBossHoardFloor &&
           (maxMana <= 600u || ctrlPopCountDis >= 8u))
              ? 6
              : 3;
      if (d > 12 || dz > maxDz)
        continue;
      if (cr.ai.type != 0u && curMana < spellManaCost(c, 43u) + std::max(25u, survivalReserve))
        continue;
      if (policy.strictBossHoardFloor && cr.ai.type == 0u && cr.ai.maximumHealth >= 2800u &&
          cr.ai.health > 400u && curMana < 110u)
        continue;
      // Do not Disenchant right on top of Cornelius or a protected buffed ally (unless Cornelius
      // himself is not Iron-Skinned, has no protected key allies, and is stripping a close boss).
      const bool safeCloseBossStrip =
          (policy.strictBossHoardFloor && cr.ai.type == 0u &&
           (protectedKeySlots.empty() || cr.ai.maximumHealth >= 2800u) &&
           (c.execution.empty() || c.execution[0].mitigation90 == 0u));
      if (d <= 2 && !safeCloseBossStrip)
        continue;
      int sc = (cr.ai.type == 0u ? 100 : 20) + (hasIronSkin ? 60 : 30) - d * 3;
      if (sc > bestScore) {
        bestScore = sc;
        bestTarget = h;
      }
    }
    if (bestTarget != UINT32_MAX) {
      const auto &pos = c.world.creatures[bestTarget].ai.position;
      return ControlSpellAction{43u, std::nullopt, game::Point{pos.x, pos.y, pos.z}};
    }
  }

  // (b) Tangle Vine (35): root approaching hostile wizards or heavy melee threats (AoE-safe).
  //     During active mana hoarding/recharging, hold Tangle Vine except for close threats (d <= 4).
  const std::size_t ctrlPopCount =
      session.profile().mps ? session.profile().mps->powerPoints.size() : 0u;
  const bool skipKnossosOpeningTangle =
      (policy.strictBossHoardFloor && maxMana <= 600u && ctrlPopCount == 4u &&
       !protectedKeySlots.empty() && tick < 700u);
  const bool holdTangleForHoard =
      (state.bossHoardActive || (rechargingMana && curMana < 140u));
  if (!skipKnossosOpeningTangle && isSpellLearnedOnWizard(c, 35u) &&
      (state.lastTangleTick == 0u ||
       tick >= state.lastTangleTick +
                   ((policy.strictBossHoardFloor && ctrlPopCount == 8u) ? 80u : 160u)) &&
      curMana >= spellManaCost(c, 35u) + std::max(25u, survivalReserve)) {
    unsigned bestTarget = UINT32_MAX;
    int bestDist = INT32_MAX;
    for (unsigned h : curHostiles) {
      if (h >= c.world.creatures.size() || !isLiving(c.world.creatures[h]))
        continue;
      const auto &cr = c.world.creatures[h];
      if (cr.ai.flying != 0 || cr.ai.behavior == 6)
        continue;
      const bool lawOverlordAlive = [&]() {
        if (ctrlPopCount < 9u)
          return false;
        for (unsigned h2 : curHostiles) {
          if (h2 < c.world.creatures.size() && isLiving(c.world.creatures[h2]) &&
              c.world.creatures[h2].ai.type == 0u &&
              c.world.creatures[h2].ai.maximumHealth >= 2800u &&
              c.world.creatures[h2].ai.maximumHealth < 5000u)
            return true;
        }
        return false;
      }();
      if (policy.strictBossHoardFloor && (maxMana <= 600u || ctrlPopCount == 8u || lawOverlordAlive) &&
          cr.ai.type != 0u)
        continue;
      const bool highValue = (cr.ai.type == 0u || cr.ai.maximumHealth >= 140u);
      if (!highValue)
        continue;
      const int d = chebDistXY(wizPos, cr.ai.position, dims);
      const int dz = std::abs(wizPos.z - cr.ai.position.z);
      if (d < 3 || d > (holdTangleForHoard ? 4 : 11) || dz > 2)
        continue;
      if (!isAoESafeFromFriendlyFire(session, cr.ai.position, 35u, protectedKeySlots))
        continue;
      const int scoreDist = d - (cr.ai.type == 0u ? 4 : 0);
      if (scoreDist < bestDist) {
        bestDist = scoreDist;
        bestTarget = h;
      }
    }
    if (bestTarget != UINT32_MAX) {
      const auto &pos = c.world.creatures[bestTarget].ai.position;
      return ControlSpellAction{35u, std::nullopt, game::Point{pos.x, pos.y, pos.z}};
    }
  }

  // (c) Unsummon (60): recycle stranded or badly wounded low-tier non-PoP fodder when control cap
  //     is nearly full so we can field high-tier summons and reclaim proportional mana.
  if (isSpellLearnedOnWizard(c, 60u) && controlLimit > 0u &&
      controlUsed + 4u >= controlLimit &&
      (state.lastUnsummonTick == 0u || tick >= state.lastUnsummonTick + 120u) &&
      curMana >= spellManaCost(c, 60u)) {
    unsigned cullSlot = UINT32_MAX;
    int worstScore = INT32_MIN;
    for (unsigned s : playerSummons) {
      if (s == 0u || s >= c.world.creatures.size() || !isLiving(c.world.creatures[s]))
        continue;
      if (protectedKeySlots.count(s) > 0u)
        continue;
      const auto &cr = c.world.creatures[s];
      if (isSummonHoldingPoP(cr.ai.position, powerPoints))
        continue;
      const bool lowTier = (cr.ai.type == 1u || cr.ai.type == 3u || cr.ai.type == 11u ||
                            cr.ai.type == 19u);
      if (!lowTier)
        continue;
      const int dWiz = chebDistXY(wizPos, cr.ai.position, dims);
      const bool badlyHurt =
          (cr.ai.maximumHealth > 0u && cr.ai.health * 100u < cr.ai.maximumHealth * 35u);
      const bool stranded = (dWiz >= 24);
      if (!badlyHurt && !stranded)
        continue;
      const int sc = (stranded ? 50 : 0) + (badlyHurt ? 40 : 0) + dWiz;
      if (sc > worstScore) {
        worstScore = sc;
        cullSlot = s;
      }
    }
    if (cullSlot != UINT32_MAX) {
      const std::uint32_t gen =
          cullSlot < c.generations.size() ? c.generations[cullSlot] : 1u;
      return ControlSpellAction{60u, game::Handle{cullSlot, gen}, std::nullopt};
    }
  }

  // (d) Totem of Fear (91) & Totem of Life (69): never burn 70-90 mp while recharging or hoarding
  //     mana. On Greek maps (<=600 mp), allow opening t=1 Totem of Fear against spawn packs
  //     (Greek_R11); on Medieval maps (>600 mp), require tick >= 120 and either a tough threat or
  //     a 3+ hostile pack so we never waste 70 mp on a lone spawn wolf/goblin (Medieval_R9/R14).
  const bool totemCooldownOk =
      (state.lastTotemTick == 0u || tick >= state.lastTotemTick + 500u);
  if (totemCooldownOk && !rechargingMana && !state.bossHoardActive &&
      !(policy.strictBossHoardFloor && ctrlPopCount == 8u) &&
      curMana * 100u >= maxMana * 65u) {
    unsigned nearHostileCount = 0u;
    bool toughHostileNearWiz = false;
    unsigned closeHostileCount = 0u;
    for (unsigned h : curHostiles) {
      if (h < c.world.creatures.size() && isLiving(c.world.creatures[h])) {
        const auto &hc = c.world.creatures[h];
        const int hd = chebDistXY(wizPos, hc.ai.position, dims);
        if (hd <= 14) {
          ++nearHostileCount;
          if (hd <= 7)
            ++closeHostileCount;
          if ((hc.ai.type == 0u && hd <= (maxMana <= 600u ? 14 : 10)) ||
              (hd <= 10 && hc.ai.maximumHealth >= 250u))
            toughHostileNearWiz = true;
        }
      }
    }
    const bool hostileNearWiz =
        (maxMana <= 600u)
            ? (policy.strictBossHoardFloor
                   ? false
                   : ((closeHostileCount >= 1u || toughHostileNearWiz) ||
                      (tick >= 20u && nearHostileCount >= 1u)))
            : (tick >= 120u && (nearHostileCount >= 3u || toughHostileNearWiz));
    if (hostileNearWiz && isSpellLearnedOnWizard(c, 91u) &&
        curMana >= spellManaCost(c, 91u) + std::max(70u, survivalReserve)) {
      if (auto spot = findLegalStandNearCell(session, 0u, wizPos, 4, false, 1)) {
        return ControlSpellAction{91u, std::nullopt, game::Point{spot->x, spot->y, spot->z}};
      }
    }
    bool alliedGroupInjured =
        (c.world.creatures[0].ai.health * 100u < c.world.creatures[0].ai.maximumHealth * 80u);
    if (!alliedGroupInjured) {
      for (unsigned s : playerSummons) {
        if (s < c.world.creatures.size() && isLiving(c.world.creatures[s]) &&
            chebDistXY(wizPos, c.world.creatures[s].ai.position, dims) <= 8 &&
            c.world.creatures[s].ai.health * 100u < c.world.creatures[s].ai.maximumHealth * 75u) {
          alliedGroupInjured = true;
          break;
        }
      }
    }
    if (alliedGroupInjured && isSpellLearnedOnWizard(c, 69u) &&
        !(policy.strictBossHoardFloor && maxMana <= 600u) &&
        curMana >= spellManaCost(c, 69u) + std::max(80u, survivalReserve)) {
      if (auto spot = findLegalStandNearCell(session, 0u, wizPos, 3, false, 1)) {
        return ControlSpellAction{69u, std::nullopt, game::Point{spot->x, spot->y, spot->z}};
      }
    }
  }

  return std::nullopt;
}

// ---------------------------------------------------------------------------
// 3. Trigger-Order / Pre-Aggro Staging
// ---------------------------------------------------------------------------
PreAggroStagingPlan assessPreAggroStaging(const enc::CampaignMissionSession &session,
                                          const assets::ScenarioScript &script,
                                          std::int32_t difficulty,
                                          BotRuntimeState &state,
                                          const BotPolicy &policy,
                                          unsigned curMana,
                                          unsigned maxMana,
                                          std::size_t combatSummonCount,
                                          bool hasActiveHostileBoss) {
  PreAggroStagingPlan plan;
  if (!policy.enablePreAggroStaging)
    return plan;

  const auto &c = session.continuation();

  // Count non-hostile/dormant enemy wizards still waiting for a diplomacy/aggro trigger.
  for (const auto &act : session.actors()) {
    if (!act.isWizard || act.slot == 0u || act.exited || act.slot >= c.world.creatures.size())
      continue;
    const auto &cr = c.world.creatures[act.slot];
    if (!isLiving(cr) || cr.ai.owner <= 0 || cr.ai.owner >= 8)
      continue;
    if (c.world.relation[0][unsigned(cr.ai.owner)] != 0)
      ++plan.dormantWizardCount;
  }

  // Collect quest artifacts referenced directly or via upstream Complete dependencies of
  // uncompleted diplomacy events (e.g. Colchis EVENT_19 -> Complete2=17 -> Golden Fleece 121).
  std::map<std::uint32_t, const assets::ScenarioEvent *> byId;
  for (const auto &ev : script.events) {
    if (ev.valid)
      byId[ev.id] = &ev;
  }
  auto collectArtFromEvent = [&](const assets::ScenarioEvent &ev) {
    if (ev.conditions.dependentArtefact && *ev.conditions.dependentArtefact > 0)
      plan.guardedArtifactIds.insert(*ev.conditions.dependentArtefact);
    if (ev.command.charactersArtefact && *ev.command.charactersArtefact > 0)
      plan.guardedArtifactIds.insert(*ev.command.charactersArtefact);
    if (ev.conditions.itemGained && *ev.conditions.itemGained > 0)
      plan.guardedArtifactIds.insert(*ev.conditions.itemGained);
  };
  for (const auto &ev : script.events) {
    if (!ev.valid || !isDifficultyAllowed(ev, difficulty) || session.runner().isCompleted(ev.id))
      continue;
    if (ev.type == assets::ScenarioEventType::diplomacy) {
      collectArtFromEvent(ev);
      for (std::uint32_t depId : ev.completeIds) {
        auto it = byId.find(depId);
        if (it == byId.end() || session.runner().isCompleted(depId))
          continue;
        collectArtFromEvent(*it->second);
        for (std::uint32_t dep2 : it->second->completeIds) {
          auto it2 = byId.find(dep2);
          if (it2 != byId.end() && !session.runner().isCompleted(dep2))
            collectArtFromEvent(*it2->second);
        }
      }
    }
  }

  // When an active hostile wizard boss is already fighting us AND dormant/neutral allies exist
  // (e.g. Sparta: Medea active while Ariadne/Lucan wait for rescue), prefer defeating the boss first.
  plan.preferBossBeforeRescue = hasActiveHostileBoss;

  // Defer hostility-flipping artifacts until Cornelius has >= 65% mana and >= 2 combat summons,
  // with a strict 1200-tick safety cap so staging can never deadlock.
  if (!plan.guardedArtifactIds.empty() || plan.dormantWizardCount > 0u) {
    const bool ready = (curMana * 100u >= maxMana * 65u) && (combatSummonCount >= 2u);
    if (!ready) {
      if (state.preAggroStagingStartTick == 0u)
        state.preAggroStagingStartTick = state.tick;
      if (state.tick < state.preAggroStagingStartTick + 1200u)
        plan.shouldDeferTrigger = true;
    } else {
      state.preAggroStagingStartTick = 0u;
    }
  } else {
    state.preAggroStagingStartTick = 0u;
  }

  return plan;
}

// ---------------------------------------------------------------------------
// 4. Usable Mission Artifacts (exact PE32 objects.cfg dispatch kinds)
// ---------------------------------------------------------------------------
std::optional<TacticalArtifactChoice> chooseTacticalArtifactActivation(
    const enc::CampaignMissionSession &session,
    const BotRuntimeState &state,
    const BotPolicy &policy,
    cs::model::Cell wizPos,
    unsigned curMana,
    unsigned maxMana,
    unsigned controlUsed,
    unsigned controlLimit,
    const std::set<unsigned> &curHostiles,
    const std::vector<unsigned> &combatSummons,
    bool burstWindowActive) {
  if (!policy.enableTacticalArtifacts)
    return std::nullopt;
  if (state.lastTacticalArtifactTick != 0u && state.tick < state.lastTacticalArtifactTick + 24u)
    return std::nullopt;

  const auto &c = session.continuation();
  if (c.world.creatures.empty() || !isLiving(c.world.creatures[0]))
    return std::nullopt;
  const auto &wiz = c.world.creatures[0];
  const auto dims = c.world.dimensions;
  const unsigned hpPct =
      wiz.ai.maximumHealth > 0u ? (wiz.ai.health * 100u / wiz.ai.maximumHealth) : 100u;

  int nearestHostileDist = INT32_MAX;
  int nearestWizardDist = INT32_MAX;
  int nearestFireThreatDist = INT32_MAX;
  unsigned hostilesWithin8 = 0u;
  unsigned hostilesWithin14 = 0u;
  unsigned strongCharmableWithin5 = 0u;
  std::set<unsigned> livingHostileSpecies;

  for (unsigned h : curHostiles) {
    if (h >= c.world.creatures.size() || !isLiving(c.world.creatures[h]))
      continue;
    const auto &cr = c.world.creatures[h];
    const int d = chebDistXY(wizPos, cr.ai.position, dims);
    nearestHostileDist = std::min(nearestHostileDist, d);
    if (cr.ai.type == 0u)
      nearestWizardDist = std::min(nearestWizardDist, d);
    if (cr.ai.type == 0u || cr.ai.type == 6u || cr.ai.type == 21u || cr.ai.type == 8u)
      nearestFireThreatDist = std::min(nearestFireThreatDist, d);
    if (d <= 8)
      ++hostilesWithin8;
    if (d <= 14)
      ++hostilesWithin14;
    if (d <= 5 && cr.ai.type != 0u && cr.ai.maximumHealth >= 100u)
      ++strongCharmableWithin5;
    if (cr.ai.type > 0u)
      livingHostileSpecies.insert(cr.ai.type);
  }

  unsigned farSummons = 0u;
  for (unsigned s : combatSummons) {
    if (s < c.world.creatures.size() && isLiving(c.world.creatures[s]) &&
        chebDistXY(wizPos, c.world.creatures[s].ai.position, dims) > 12) {
      ++farSummons;
    }
  }

  const bool hasMaint = !c.maintenance.empty();
  const bool alreadyInvuln = hasMaint && c.maintenance[0].status8c5 > 0;
  const bool alreadyHex = hasMaint && c.maintenance[0].status821 > 0;
  const bool alreadyGauntlet = hasMaint && c.maintenance[0].status81d > 0;
  const bool alreadyHaste = hasMaint && c.maintenance[0].status778 > 0;
  const bool alreadyFireImm = wiz.protection8c9 > 0u;

  std::optional<TacticalArtifactChoice> best;
  auto consider = [&](unsigned idx, unsigned kind, int prio) {
    if (!best || prio > best->priority)
      best = TacticalArtifactChoice{idx, kind, prio};
  };

  for (unsigned idx = 0u; idx < wiz.inventory.size(); ++idx) {
    const auto &item = wiz.inventory[idx];
    if (!item.available || item.count == 0u)
      continue;
    const unsigned kind = item.kind;

    // Skip food (0..6) and mana sprites (19) — handled by the dedicated economy loop.
    if (kind <= 6u || kind == 19u)
      continue;
    // Skip quest relics (97..122), keys (16, 51, 52), chests (50), scrolls (53..56), buzzers (14, 20).
    if (kind >= 97u || kind == 16u || kind == 50u || kind == 51u || kind == 52u ||
        (kind >= 53u && kind <= 56u) || kind == 14u || kind == 20u) {
      continue;
    }

    // Defensive survival artifacts
    if (kind == 21u && !alreadyInvuln && (hpPct < 75u || nearestHostileDist <= 7)) {
      consider(idx, kind, 100); // Amulet of Protection (100% damage invulnerability)
    } else if (kind == 17u && !alreadyHex && nearestWizardDist <= 14) {
      consider(idx, kind, 92); // Hex Pendant (full spell immunity vs rival wizard)
    } else if (kind == 24u && !alreadyFireImm && nearestFireThreatDist <= 12) {
      consider(idx, kind, 85); // Salamander Skin (fire immunity)
    } else if (kind == 7u && !alreadyGauntlet && nearestHostileDist <= 6) {
      consider(idx, kind, 80); // Gauntlet of Might (/4 incoming damage, 4x melee)
    } else if (kind == 8u && hpPct < 50u && nearestHostileDist <= 8) {
      consider(idx, kind, 88); // Cloak of Invisibility
    } else if (kind == 26u && !alreadyHaste && (nearestHostileDist <= 12 || burstWindowActive)) {
      consider(idx, kind, 70); // Seven-League Boots (Haste)
    }
    // Offensive & crowd-control artifacts
    else if (kind == 27u && strongCharmableWithin5 > 0u) {
      consider(idx, kind, 95); // Syrinx Pipes / Charm Flute (permanent charm within 5 tiles!)
    } else if (kind == 11u && (hostilesWithin14 >= 2u || nearestWizardDist <= 14)) {
      consider(idx, kind, 90); // Campaniform Bell (200-tick AoE stun within 20 tiles!)
    } else if (kind == 22u && hostilesWithin8 >= 1u) {
      consider(idx, kind, 86); // Talisman of Spite (Fireball barrage <= 8 tiles)
    } else if (kind == 10u && nearestHostileDist <= 16) {
      consider(idx, kind, 82); // Thor's Hammer (nearest hostile <= 20 tiles)
    } else if (kind == 60u && nearestHostileDist <= 4) {
      consider(idx, kind, 76); // Tangle Seed (drop Tangle Vine trap behind caster)
    } else if (auto effSpecies = game::pe32EffigyTargetSpeciesId(kind);
               effSpecies && livingHostileSpecies.count(*effSpecies) > 0u) {
      consider(idx, kind, 84); // Creature Effigy (global species damage)
    }
    // Summoning & army recall artifacts
    else if ((kind == 12u || game::pe32SummonStatueSpeciesId(kind).has_value()) &&
             controlUsed + 2u <= controlLimit &&
             (combatSummons.size() < 4u || curMana * 100u < maxMana * 40u ||
              nearestHostileDist <= 14)) {
      consider(idx, kind, 74); // Dragon's Teeth (12) / Summoning Statues (28..49, 58)
    } else if (kind == 13u && nearestHostileDist <= 6 && farSummons >= 2u) {
      consider(idx, kind, 78); // Drum of Convocation (recall distant summons to protect Cornelius)
    }
  }

  return best;
}

} // namespace mnm::completion_bot
