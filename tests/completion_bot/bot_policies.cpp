#include "bot_policies.hpp"

namespace mnm::completion_bot {

BotEra classifyBotEra(bool fromSav,
                      const RegionSpec &spec,
                      unsigned maxMana,
                      unsigned maxHp,
                      bool hasCure,
                      bool hasOrnithopter) {
  if (!fromSav)
    return BotEra::Fresh;
  if (spec.realm == "Celtic" || (!hasCure && maxMana <= 80u))
    return BotEra::SavCeltic;
  if (spec.realm == "Greek" || (!hasOrnithopter && maxMana <= 180u))
    return BotEra::SavGreek;
  (void)maxHp;
  return BotEra::SavMedieval;
}

BotPolicy makeBasePolicy(BotEra era,
                         const RegionSpec &spec,
                         const enc::Profile &profile,
                         const assets::ScenarioScript &script) {
  (void)spec;
  (void)profile;
  (void)script;
  // Arm 0 MUST stay 100% pure baseline (all extra flags false/0) so already-passing
  // regions have mathematically ZERO regressions and ZERO extra overhead.
  BotPolicy p;
  p.armName = "baseline";
  p.era = era;
  p.breakPoPBlockerDeadlock = false;
  return p;
}

std::vector<BotPolicy> makeSearchArms(const BotPolicy &base) {
  std::vector<BotPolicy> arms;
  arms.push_back(base); // Arm 0: 100% pure proven baseline

  if (base.era == BotEra::Fresh) {
    // Arm 1: PoP sniper harasser clear + early recharge + flight to PoP (FRESH Greek_R11, Greek_R10)
    {
      BotPolicy p = base;
      p.armName = "fresh-pop-sniper-regen";
      p.popSniperClearHarasser = true;
      p.breakPoPBlockerDeadlock = true;
      p.enableStaticTerrainBfsFallback = true;
      p.emergencyBodyguard = true;
      p.emergencyBodyguardDist = 6;
      p.rechargeLowOverride = 105u;
      p.rechargeHighPct = 52u;
      p.maxRechargeTicks = 1700u;
      p.skipImmuneBossCasts = true;
      p.flyToRechargePoP = true;
      arms.push_back(std::move(p));
    }
    // Arm 2: Open-portal & bunker switch discipline + terrain-unlock graph (FRESH Celtic_R7, Medieval_R4)
    {
      BotPolicy p = base;
      p.armName = "fresh-open-portal-recharge";
      p.conserveManaForOpenPortal = true;
      p.enableTerrainUnlockGraph = true;
      p.enableStaticTerrainBfsFallback = true;
      p.prioritizeSwitchesOverCombat = true;
      p.ledgeSwitchControlReserve = 2u;
      p.emergencyBodyguard = true;
      p.selfCureUrgentPct = 65u;
      p.maxRechargeTicks = 1800u;
      p.flyToRechargePoP = true;
      arms.push_back(std::move(p));
    }
    // Arm 3: Escort Cure reserve + burst-ready slow-PoP exit (FRESH Greek_R8, Medieval_R14, Medieval_R16)
    {
      BotPolicy p = base;
      p.armName = "fresh-escort-cure-reserve";
      p.escortCureManaReserve = 60u;
      p.prioritizeEscortHealing = true;
      p.breakPoPBlockerDeadlock = true;
      p.popSniperClearHarasser = true;
      p.enableStaticTerrainBfsFallback = true;
      p.rechargeHighPct = 52u;
      p.maxRechargeTicks = 4000u;
      p.skipImmuneBossCasts = true;
      p.flyToRechargePoP = true;
      arms.push_back(std::move(p));
    }
    // Arm 4: Unkillable Overlord fly/teleport kite + strict mana reserve (FRESH Greek_R7, Medieval_R16)
    {
      BotPolicy p = base;
      p.armName = "fresh-overlord-fly-kite";
      p.overlordFlyKite = true;
      p.overlordManaReserve = 140u;
      p.escortCureManaReserve = 45u;
      p.kiteBehindSummons = true;
      p.kiteStandOffDist = 6;
      p.preferFarthestSafePoP = true;
      p.selfCureUrgentPct = 68u;
      p.flyToRechargePoP = true;
      p.enableStaticTerrainBfsFallback = true;
      p.maxRechargeTicks = 1500u;
      arms.push_back(std::move(p));
    }
    // Arm 5: Alternate PoP + cliff-safe + harasser clear (FRESH Greek_R10, Greek_R12, Medieval_R4)
    {
      BotPolicy p = base;
      p.armName = "fresh-alt-pop-cliff-safe";
      p.popPreferenceRank = 1u;
      p.extraCliffPenalty = 500;
      p.popSniperClearHarasser = true;
      p.proactivePoPHarasserClear = true;
      p.emergencyBodyguard = true;
      p.enableTerrainUnlockGraph = true;
      p.enableStaticTerrainBfsFallback = true;
      p.rechargeLowOverride = 95u;
      p.rechargeHighPct = 50u;
      p.maxRechargeTicks = 1600u;
      p.skipImmuneBossCasts = true;
      p.flyToRechargePoP = true;
      arms.push_back(std::move(p));
    }
    // Arm 6: Farthest safe PoP + aggressive tempo + terrain unlock (FRESH Medieval_R4, R16, Greek_R10/R12)
    {
      BotPolicy p = base;
      p.armName = "fresh-farthest-pop-siege";
      p.preferFarthestSafePoP = true;
      p.extraCliffPenalty = 450;
      p.aggressiveSiegePush = true;
      p.popSniperClearHarasser = true;
      p.breakPoPBlockerDeadlock = true;
      p.enableTerrainUnlockGraph = true;
      p.enableStaticTerrainBfsFallback = true;
      p.rechargeLowOverride = 100u;
      p.rechargeHighPct = 48u;
      p.maxRechargeTicks = 1500u;
      p.skipImmuneBossCasts = true;
      p.flyToRechargePoP = true;
      arms.push_back(std::move(p));
    }
    // Arm 7: Composable Tactical Controllers — Escort Tether + DAG Planner + Friendly-Fire Guard
    {
      BotPolicy p = base;
      p.armName = "fresh-escort-tether-dag";
      p.enableEscortTether = true;
      p.enableFriendlyFireGuard = true;
      p.enableGoalDagPlanner = true;
      p.enableStuckCellBlacklist = true;
      p.enableTerrainUnlockGraph = true;
      p.enableStaticTerrainBfsFallback = true;
      p.enableRoofAwareFlight = true;
      p.escortCureManaReserve = 65u;
      p.prioritizeEscortHealing = true;
      p.breakPoPBlockerDeadlock = true;
      p.skipImmuneBossCasts = true;
      p.flyToRechargePoP = true;
      p.rechargeHighPct = 52u;
      p.maxRechargeTicks = 2200u;
      arms.push_back(std::move(p));
    }
    // Arm 8: Composable Tactical Controllers — Squad Rally-and-Burst + Friendly-Fire Guard + DAG
    {
      BotPolicy p = base;
      p.armName = "fresh-squad-burst-ffguard";
      p.enableSquadRallyBurst = true;
      p.enableFriendlyFireGuard = true;
      p.enableGoalDagPlanner = true;
      p.enableStuckCellBlacklist = true;
      p.enableTerrainUnlockGraph = true;
      p.enableStaticTerrainBfsFallback = true;
      p.enableRoofAwareFlight = true;
      p.popSniperClearHarasser = true;
      p.emergencyBodyguard = true;
      p.emergencyBodyguardDist = 6;
      p.skipImmuneBossCasts = true;
      p.flyToRechargePoP = true;
      p.rechargeLowOverride = 110u;
      p.rechargeHighPct = 56u;
      p.maxRechargeTicks = 1800u;
      arms.push_back(std::move(p));
    }
    // Arm 9: Playguide Tactics — Boss Hoard-and-Burst + Control Spells + Artifacts (Greek_R11, Med_R8/R10/R16)
    {
      BotPolicy p = base;
      p.armName = "fresh-playguide-burst-control";
      p.enableBossHoardBurst = true;
      p.enablePlayguideControlSpells = true;
      p.enableTacticalArtifacts = true;
      p.enableSquadRallyBurst = true;
      p.enableFriendlyFireGuard = true;
      p.enableStuckCellBlacklist = true;
      p.enableTerrainUnlockGraph = true;
      p.enableStaticTerrainBfsFallback = true;
      p.enableRoofAwareFlight = true;
      p.popSniperClearHarasser = true;
      p.breakPoPBlockerDeadlock = true;
      p.escortCureManaReserve = 60u;
      p.prioritizeEscortHealing = true;
      p.skipImmuneBossCasts = true;
      p.flyToRechargePoP = true;
      p.maxRechargeTicks = 2400u;
      arms.push_back(std::move(p));
    }
    // Arm 10: Playguide Tactics — Pre-Aggro Staging + Control Spells + Artifacts (Greek_R8, Med_R12/R13)
    {
      BotPolicy p = base;
      p.armName = "fresh-playguide-staging-artifacts";
      p.enablePreAggroStaging = true;
      p.enablePlayguideControlSpells = true;
      p.enableTacticalArtifacts = true;
      p.enableBossHoardBurst = true;
      p.enableEscortTether = true;
      p.enableFriendlyFireGuard = true;
      p.enableGoalDagPlanner = true;
      p.enableStuckCellBlacklist = true;
      p.enableTerrainUnlockGraph = true;
      p.enableStaticTerrainBfsFallback = true;
      p.enableRoofAwareFlight = true;
      p.popSniperClearHarasser = true;
      p.breakPoPBlockerDeadlock = true;
      p.escortCureManaReserve = 55u;
      p.prioritizeEscortHealing = true;
      p.skipImmuneBossCasts = true;
      p.flyToRechargePoP = true;
      p.maxRechargeTicks = 2400u;
      arms.push_back(std::move(p));
    }
    // Arm 11: Strict Heavy-Hoard Boss Burst (520+ mp gate + multi-PoP Brownies + safe escort hold; Med_R10/R14)
    {
      BotPolicy p = base;
      p.armName = "fresh-playguide-heavy-hoard";
      p.enableBossHoardBurst = true;
      p.strictBossHoardFloor = true;
      p.enablePlayguideControlSpells = true;
      p.enableTacticalArtifacts = true;
      p.enableFriendlyFireGuard = true;
      p.enableStuckCellBlacklist = true;
      p.enableTerrainUnlockGraph = true;
      p.enableStaticTerrainBfsFallback = true;
      p.enableRoofAwareFlight = true;
      p.popSniperClearHarasser = true;
      p.breakPoPBlockerDeadlock = true;
      p.escortCureManaReserve = 60u;
      p.prioritizeEscortHealing = true;
      p.preferFarthestSafePoP = false;
      p.skipImmuneBossCasts = true;
      p.flyToRechargePoP = true;
      p.maxRechargeTicks = 4000u;
      arms.push_back(std::move(p));
    }
    return arms;
  }

  if (base.era == BotEra::SavCeltic) {
    // Celtic ms_0.sav: 200 HP, 50 maxMana, NO Cure, NO flight, Brownie(1)/Zombie(14)/Magic Arrow(71).
    auto makeCelticCore = [&](const char *name) {
      BotPolicy p = base;
      p.armName = name;
      p.savSlowPoPPatience = true;
      p.celticZombieDiscipline = true;
      p.clearLocalThreatsBeforeSiege = true;
      p.kiteBehindSummons = true;
      p.kiteStandOffDist = 6;
      p.emergencyBodyguard = true;
      p.emergencyBodyguardDist = 6;
      p.preferCheapBodyguardSpell = true;
      p.enableStaticTerrainBfsFallback = true;
      p.enableTerrainUnlockGraph = true;
      p.breakPoPBlockerDeadlock = true;
      return p;
    };
    {
      auto p = makeCelticCore("sav-celtic-zombie-kite");
      p.rechargeLowOverride = 12u;
      p.rechargeHighPct = 64u;
      arms.push_back(std::move(p));
    }
    {
      auto p = makeCelticCore("sav-celtic-alt-pop-kite");
      p.popPreferenceRank = 1u;
      p.extraCliffPenalty = 400;
      p.rechargeLowOverride = 18u;
      p.rechargeHighPct = 84u;
      arms.push_back(std::move(p));
    }
    {
      auto p = makeCelticCore("sav-celtic-farthest-pop-kite");
      p.preferFarthestSafePoP = true;
      p.kiteStandOffDist = 7;
      p.rechargeLowOverride = 16u;
      p.rechargeHighPct = 80u;
      arms.push_back(std::move(p));
    }
    {
      auto p = makeCelticCore("sav-celtic-aggressive-arrow");
      p.aggressiveSiegePush = true;
      p.proactivePoPHarasserClear = true;
      p.rechargeLowOverride = 10u;
      p.rechargeHighPct = 68u;
      arms.push_back(std::move(p));
    }
    {
      auto p = makeCelticCore("sav-celtic-unlock-switches");
      p.prioritizeSwitchesOverCombat = true;
      p.conserveManaForOpenPortal = true;
      p.popPreferenceRank = 1u;
      arms.push_back(std::move(p));
    }
    {
      auto p = makeCelticCore("sav-celtic-dag-squad");
      p.enableGoalDagPlanner = true;
      p.enableSquadRallyBurst = true;
      p.enableEscortTether = true;
      p.enableStuckCellBlacklist = true;
      p.enablePreAggroStaging = true;
      p.enableTacticalArtifacts = true;
      p.rechargeLowOverride = 14u;
      p.rechargeHighPct = 76u;
      arms.push_back(std::move(p));
    }
    return arms;
  }

  if (base.era == BotEra::SavGreek) {
    // Greek ms_0.sav: 380 HP, 115 maxMana, Phoenix(6)/Zombie(14)/TangleVine(35)/Cure(41)/Pestilence(65)/Bolt(73), NO flight.
    auto makeGreekCore = [&](const char *name) {
      BotPolicy p = base;
      p.armName = name;
      p.savSlowPoPPatience = true;
      p.clearLocalThreatsBeforeSiege = true;
      p.safeFarWizardAllyThreshold = true;
      p.savSurvivalManaReserve = 22u;
      p.emergencyBodyguard = true;
      p.emergencyBodyguardDist = 6;
      p.preferCheapBodyguardSpell = true;
      p.extraCliffPenalty = 500;
      p.enableStaticTerrainBfsFallback = true;
      p.enableTerrainUnlockGraph = true;
      p.breakPoPBlockerDeadlock = true;
      p.selfCureUrgentPct = 70u;
      return p;
    };
    {
      auto p = makeGreekCore("sav-greek-phoenix-siege");
      p.kiteBehindSummons = true;
      p.kiteStandOffDist = 6;
      arms.push_back(std::move(p));
    }
    {
      auto p = makeGreekCore("sav-greek-alt-pop-siege");
      p.popPreferenceRank = 1u;
      p.proactivePoPHarasserClear = true;
      p.popSniperClearHarasser = true;
      arms.push_back(std::move(p));
    }
    {
      auto p = makeGreekCore("sav-greek-farthest-pop-siege");
      p.preferFarthestSafePoP = true;
      p.kiteBehindSummons = true;
      p.kiteStandOffDist = 6;
      arms.push_back(std::move(p));
    }
    {
      auto p = makeGreekCore("sav-greek-escort-reserve");
      p.escortCureManaReserve = 34u;
      p.prioritizeEscortHealing = true;
      p.kiteBehindSummons = true;
      arms.push_back(std::move(p));
    }
    {
      auto p = makeGreekCore("sav-greek-temple-unlock");
      p.prioritizeSwitchesOverCombat = true;
      p.disableCommanderSiege = true;
      p.kiteBehindSummons = true;
      p.popPreferenceRank = 1u;
      arms.push_back(std::move(p));
    }
    {
      auto p = makeGreekCore("sav-greek-direct-tangle-kite");
      p.disableCommanderSiege = true;
      p.aggressiveSiegePush = true;
      p.kiteBehindSummons = true;
      p.kiteStandOffDist = 5;
      p.proactivePoPHarasserClear = true;
      p.conserveManaUntilBoss = true;
      p.rechargeLowOverride = 30u;
      p.rechargeHighPct = 78u;
      arms.push_back(std::move(p));
    }
    {
      auto p = makeGreekCore("sav-greek-squad-burst-dag");
      p.enableSquadRallyBurst = true;
      p.enableEscortTether = true;
      p.enableFriendlyFireGuard = true;
      p.enableGoalDagPlanner = true;
      p.enableStuckCellBlacklist = true;
      p.skipImmuneBossCasts = true;
      p.kiteBehindSummons = true;
      p.kiteStandOffDist = 6;
      p.rechargeLowOverride = 28u;
      p.rechargeHighPct = 72u;
      arms.push_back(std::move(p));
    }
    {
      auto p = makeGreekCore("sav-greek-playguide-tangle-burst");
      p.enableBossHoardBurst = true;
      p.enablePlayguideControlSpells = true;
      p.enablePreAggroStaging = true;
      p.enableTacticalArtifacts = true;
      p.enableSquadRallyBurst = true;
      p.enableFriendlyFireGuard = true;
      p.enableStuckCellBlacklist = true;
      p.skipImmuneBossCasts = true;
      p.kiteBehindSummons = true;
      p.kiteStandOffDist = 6;
      p.rechargeLowOverride = 30u;
      p.rechargeHighPct = 76u;
      arms.push_back(std::move(p));
    }
    return arms;
  }

  // BotEra::SavMedieval: 205 HP glass cannon, 325 maxMana, Dragon(21)/Hellhound(8)/Wraith(13)/Goblin(19)/Meteor(34)/Cure(41)/Subversion(54)/Ornithopter(84).
  auto makeMedCore = [&](const char *name) {
    BotPolicy p = base;
    p.armName = name;
    p.savSlowPoPPatience = true;
    p.clearLocalThreatsBeforeSiege = true;
    p.safeFarWizardAllyThreshold = true;
    p.savSurvivalManaReserve = 45u;
    p.emergencyBodyguard = true;
    p.emergencyBodyguardDist = 7;
    p.preferCheapBodyguardSpell = true;
    p.enableRoofAwareFlight = true;
    p.enableStaticTerrainBfsFallback = true;
    p.enableTerrainUnlockGraph = true;
    p.breakPoPBlockerDeadlock = true;
    p.selfCureUrgentPct = 78u;
    p.ledgeSwitchControlReserve = 1u;
    return p;
  };
  {
    auto p = makeMedCore("sav-med-local-clear-dragons");
    p.kiteBehindSummons = true;
    p.kiteStandOffDist = 6;
    arms.push_back(std::move(p));
  }
  {
    auto p = makeMedCore("sav-med-escort-lancelot");
    p.escortCureManaReserve = 55u;
    p.prioritizeEscortHealing = true;
    p.safeFarWizardAllyThreshold = false;
    arms.push_back(std::move(p));
  }
  {
    auto p = makeMedCore("sav-med-alt-pop-dragons");
    p.popPreferenceRank = 1u;
    p.extraCliffPenalty = 400;
    p.ledgeSwitchControlReserve = 2u;
    p.flyToRechargePoP = true;
    p.maxRechargeTicks = 2400u;
    arms.push_back(std::move(p));
  }
  {
    auto p = makeMedCore("sav-med-farthest-pop-dragons");
    p.preferFarthestSafePoP = true;
    p.extraCliffPenalty = 500;
    p.kiteBehindSummons = true;
    p.kiteStandOffDist = 7;
    p.flyToRechargePoP = true;
    arms.push_back(std::move(p));
  }
  {
    auto p = makeMedCore("sav-med-castle-switch-reserve");
    p.prioritizeSwitchesOverCombat = true;
    p.ledgeSwitchControlReserve = 3u;
    p.conserveManaForOpenPortal = true;
    p.popPreferenceRank = 1u;
    arms.push_back(std::move(p));
  }
  {
    auto p = makeMedCore("sav-med-fly-meteor-push");
    p.aggressiveSiegePush = true;
    p.preferFarthestSafePoP = true;
    p.popSniperClearHarasser = true;
    p.savSurvivalManaReserve = 75u;
    p.rechargeLowOverride = 75u;
    p.rechargeHighPct = 65u;
    p.flyToRechargePoP = true;
    p.maxRechargeTicks = 2400u;
    arms.push_back(std::move(p));
  }
  {
    auto p = makeMedCore("sav-med-squad-burst-tether");
    p.enableSquadRallyBurst = true;
    p.enableEscortTether = true;
    p.enableFriendlyFireGuard = true;
    p.enableGoalDagPlanner = true;
    p.enableStuckCellBlacklist = true;
    p.skipImmuneBossCasts = true;
    p.flyToRechargePoP = true;
    p.kiteBehindSummons = true;
    p.kiteStandOffDist = 6;
    p.savSurvivalManaReserve = 60u;
    p.maxRechargeTicks = 2000u;
    arms.push_back(std::move(p));
  }
  {
    auto p = makeMedCore("sav-med-playguide-wraith-burst");
    p.enableBossHoardBurst = true;
    p.enablePlayguideControlSpells = true;
    p.enablePreAggroStaging = true;
    p.enableTacticalArtifacts = true;
    p.enableSquadRallyBurst = true;
    p.enableEscortTether = true;
    p.enableFriendlyFireGuard = true;
    p.enableStuckCellBlacklist = true;
    p.skipImmuneBossCasts = true;
    p.flyToRechargePoP = true;
    p.kiteBehindSummons = true;
    p.kiteStandOffDist = 6;
    p.savSurvivalManaReserve = 65u;
    p.maxRechargeTicks = 2400u;
    arms.push_back(std::move(p));
  }
  return arms;
}

} // namespace mnm::completion_bot
