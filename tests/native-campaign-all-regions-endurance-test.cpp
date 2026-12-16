#include "../apps/native-encounter/campaign_mission.hpp"
#include "../game/simulation/campaign_progression.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace mnm::encounter;
using namespace mnm::game;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

struct EnduranceTotals {
  std::uint32_t regionsLoaded = 0;
  std::uint32_t totalTicksStepped = 0;
  std::uint64_t totalScriptEvents = 0;
  std::uint64_t totalAreas = 0;
  std::uint64_t totalDoors = 0;
  std::uint64_t totalDeployments = 0;
  std::uint64_t totalTraps = 0;
  std::uint64_t totalTerrainEdits = 0;
  std::uint64_t totalCommands = 0;
  std::uint64_t totalDiplomacy = 0;
  std::uint64_t totalExperienceAwards = 0;
  std::uint64_t totalPortals = 0;
  std::uint64_t totalDialogues = 0;
  std::uint64_t totalFlags = 0;
  std::uint64_t totalDoorsTriggered = 0;
  std::uint64_t totalCheckpointBytes = 0;
};

void assertStatsEqual(const MissionExecutionStats &a, const MissionExecutionStats &b,
                      const std::string &label) {
  require(a.deploymentsExecuted == b.deploymentsExecuted, label + ": deploymentsExecuted drift");
  require(a.trapsExecuted == b.trapsExecuted, label + ": trapsExecuted drift");
  require(a.terrainEditsExecuted == b.terrainEditsExecuted, label + ": terrainEditsExecuted drift");
  require(a.commandsIssued == b.commandsIssued, label + ": commandsIssued drift");
  require(a.diplomacyUpdates == b.diplomacyUpdates, label + ": diplomacyUpdates drift");
  require(a.experienceAwards == b.experienceAwards, label + ": experienceAwards drift");
  require(a.portalsOpened == b.portalsOpened, label + ": portalsOpened drift");
  require(a.dialoguesEmitted == b.dialoguesEmitted, label + ": dialoguesEmitted drift");
  require(a.flagsSet == b.flagsSet, label + ": flagsSet drift");
  require(a.doorsTriggered == b.doorsTriggered, label + ": doorsTriggered drift");
}

struct RegionRunSummary {
  std::int64_t earnedXp = 0;
  std::int64_t maxRegionXp = 0;
  std::vector<std::int32_t> gainedItems;
  std::size_t checkpointBytes = 0;
};

RegionRunSummary runSingleMissionEndurance(const std::filesystem::path &installRoot,
                                           const std::string &realmName,
                                           std::uint32_t localRegionId,
                                           unsigned seed,
                                           std::uint32_t totalTicks,
                                           const std::set<std::int32_t> &completedGlobalRegions,
                                           EnduranceTotals &totals) {
  const std::string label = realmName + " R" + std::to_string(localRegionId);

  InstalledMissionLoadOptions opts;
  opts.realm = realmName;
  opts.regionId = static_cast<std::int32_t>(localRegionId);
  opts.difficulty = 1;
  opts.seed = seed;
  opts.regionSeed = seed;
  opts.autoCompleteDialogue = false;
  opts.startEnemyWizardDormant = true;
  opts.stitchFullRegion = true;
  opts.loadCampaignWizardProfiles = true;

  auto loaded = loadInstalledCampaignMission(installRoot, opts);
  loaded.missionConfig.completedRegions = completedGlobalRegions;

  require(loaded.profile.regionPlan.has_value(), label + ": missing stitched regionPlan");
  const auto dims = loaded.profile.initial.world.dimensions;
  require(dims.x > 0 && dims.y > 0 && dims.z > 0, label + ": invalid stitched dimensions");
  require(!loaded.script.events.empty(), label + ": empty scenario script");
  require(!loaded.terrainSpriteDir.empty(), label + ": empty terrainSpriteDir");

  auto mission = loaded.start(seed);
  require(mission.findActor("Cornelius") != nullptr, label + ": player Cornelius actor missing");

  const std::uint32_t checkpointTick = std::max<std::uint32_t>(1u, totalTicks / 2u);
  auto stepWithDialogueAck = [](CampaignMissionSession &sess) {
    auto rep = sess.step();
    if (rep.pausedForDialogue && rep.pendingDialogueEventId.has_value()) {
      require(sess.acknowledgeDialogue(*rep.pendingDialogueEventId),
              "failed to acknowledge pending mission dialogue");
    }
    return rep;
  };

  for (std::uint32_t t = 0; t < checkpointTick; ++t) {
    stepWithDialogueAck(mission);
  }

  // Mid-mission cold MNMMIS01 v2 checkpoint export + decode + resume parity check.
  const Bytes midBytes = mission.exportCheckpointBytes();
  require(!midBytes.empty(), label + ": empty mid-mission checkpoint");
  const auto decodedMid = decodeMissionCheckpoint(midBytes);
  require(!decodedMid.runnerSnapshot.empty(), label + ": decoded checkpoint missing MNMSCR01");
  require(!decodedMid.doorsSnapshot.empty(), label + ": decoded checkpoint missing MNMDR01");
  assertStatsEqual(decodedMid.stats, mission.stats(), label + " mid-decode");

  auto resumed = loaded.resume(midBytes);
  assertStatsEqual(resumed.stats(), mission.stats(), label + " post-resume");
  require(resumed.actors().size() == mission.actors().size(), label + ": actor count drift at resume");
  require(resumed.doors().doors().size() == mission.doors().doors().size(),
          label + ": door count drift at resume");

  // Step both uninterrupted original and cold-resumed session through the remaining ticks.
  for (std::uint32_t t = checkpointTick; t < totalTicks; ++t) {
    const auto repOrig = stepWithDialogueAck(mission);
    const auto repRes = stepWithDialogueAck(resumed);
    require(repOrig.simulationTick == repRes.simulationTick,
            label + ": simulationTick diverged after cold resume");
    require(repOrig.scenarioTick == repRes.scenarioTick,
            label + ": scenarioTick diverged after cold resume");
    require(repOrig.outcome == repRes.outcome, label + ": outcome diverged after cold resume");
  }

  assertStatsEqual(mission.stats(), resumed.stats(), label + " final");
  require(mission.totalExperience() == resumed.totalExperience(),
          label + ": totalExperience diverged after cold resume");
  require(mission.actors().size() == resumed.actors().size(),
          label + ": actor count diverged after cold resume");
  require(mission.portals().size() == resumed.portals().size(),
          label + ": portal count diverged after cold resume");
  require(mission.doors().doors().size() == resumed.doors().doors().size(),
          label + ": door count diverged after cold resume");

  const Bytes finalOrigBytes = mission.exportCheckpointBytes();
  const Bytes finalResBytes = resumed.exportCheckpointBytes();
  require(finalOrigBytes == finalResBytes,
          label + ": final MNMMIS01 checkpoint bytes diverged after cold resume");

  totals.regionsLoaded += 1;
  totals.totalTicksStepped += totalTicks;
  totals.totalScriptEvents += loaded.script.events.size();
  totals.totalAreas += loaded.areas.areaCount();
  totals.totalDoors += mission.doors().doors().size();
  totals.totalDeployments += mission.stats().deploymentsExecuted;
  totals.totalTraps += mission.stats().trapsExecuted;
  totals.totalTerrainEdits += mission.stats().terrainEditsExecuted;
  totals.totalCommands += mission.stats().commandsIssued;
  totals.totalDiplomacy += mission.stats().diplomacyUpdates;
  totals.totalExperienceAwards += mission.stats().experienceAwards;
  totals.totalPortals += mission.stats().portalsOpened;
  totals.totalDialogues += mission.stats().dialoguesEmitted;
  totals.totalFlags += mission.stats().flagsSet;
  totals.totalDoorsTriggered += mission.stats().doorsTriggered;
  totals.totalCheckpointBytes += finalOrigBytes.size();

  RegionRunSummary summary;
  summary.earnedXp = mission.pe32SpendableExperience();
  summary.maxRegionXp = mission.maxRegionExperience();
  summary.gainedItems.assign(mission.gainedItems().begin(), mission.gainedItems().end());
  summary.checkpointBytes = finalOrigBytes.size();
  return summary;
}

void verifyCampaignPersistenceRoundTrip(const CampaignProgression &prog, const std::string &stage) {
  const Bytes encoded = prog.exportBytes();
  require(!encoded.empty(), stage + ": empty MNMCAMP export");
  const CampaignProgression restored = CampaignProgression::importBytes(encoded);
  require(restored.activeRealmIndex() == prog.activeRealmIndex(), stage + ": activeRealmIndex drift");
  require(restored.completedRegionCount() == prog.completedRegionCount(),
          stage + ": completedRegionCount drift");
  require(restored.completed() == prog.completed(), stage + ": completed flag drift");
  require(restored.experience() == prog.experience(), stage + ": experience drift");
  require(restored.maxMana() == prog.maxMana(), stage + ": maxMana drift");
  require(restored.maxHealth() == prog.maxHealth(), stage + ": maxHealth drift");
  require(restored.controlLimit() == prog.controlLimit(), stage + ": controlLimit drift");
  require(restored.wizardLevel() == prog.wizardLevel(), stage + ": wizardLevel drift");
  require(restored.campaignRating().ratingMax == prog.campaignRating().ratingMax,
          stage + ": PE32 ratingMax drift across MNMCAMP v7 round-trip");
  require(restored.campaignRating().ratingEarned == prog.campaignRating().ratingEarned,
          stage + ": PE32 ratingEarned drift across MNMCAMP v7 round-trip");
  require(restored.exportBytes() == encoded, stage + ": MNMCAMP v7 re-encode mismatch");
}

} // namespace

int main(int argc, char **argv) {
  if (argc < 2) {
    std::cerr << "Usage: native-campaign-all-regions-endurance-test <install-root> [--ticks N]\n";
    return 2;
  }

  const std::filesystem::path installRoot = argv[1];
  std::uint32_t ticksPerRegion = 20;
  for (int i = 2; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--ticks" && i + 1 < argc) {
      ticksPerRegion = static_cast<std::uint32_t>(std::stoul(argv[++i]));
      require(ticksPerRegion >= 2, "--ticks must be >= 2");
    } else {
      std::cerr << "Unknown argument: " << arg << "\n";
      return 2;
    }
  }

  try {
    const auto t0 = std::chrono::steady_clock::now();
    EnduranceTotals totals{};

    auto progression = CampaignProgression::startNew(
        canonicalInstalledCampaignTopology(), defaultStartingCorneliusProfile(), 1u);
    progression.setUpgradePricingMode(UpgradePricingMode::pe32CharacterScreen);

    // Under PE32 Character Screen pricing, MR and Intelligence are never purchasable.
    require(!progression.attributeUpgradeCost(WizardAttribute::magicResistance).has_value(),
            "PE32 Character Screen must not price Magic Resistance upgrades");
    require(!progression.attributeUpgradeCost(WizardAttribute::intelligence).has_value(),
            "PE32 Character Screen must not price Intelligence upgrades");

    std::uint64_t attemptToken = 1;
    std::uint32_t playableRegionsCleared = 0;

    // Traverse all 3 realms (Celtic 1..8, Greek 1..12, Medieval 1..16) in live
    // topological adjacency order, conquering every playable region before advancing.
    for (std::uint32_t realmIdx = 0; realmIdx < 3; ++realmIdx) {
      require(progression.activeRealmIndex() == realmIdx,
              "unexpected activeRealmIndex at realm loop start");
      const auto &realmTopo = progression.realm(realmIdx);
      std::set<std::uint32_t> remaining;
      for (const auto &reg : realmTopo.regions) {
        if (reg.globalId.has_value()) {
          remaining.insert(reg.localId);
        }
      }
      require(remaining.size() == realmTopo.playableRegionCount,
              realmTopo.name + ": topology playableRegionCount mismatch");

      while (!remaining.empty()) {
        const auto available = progression.availableRegions(realmIdx);
        std::uint32_t nextLocalId = 0;
        // Prefer non-final regions first so the realm's boss region is conquered last.
        for (const auto cand : available) {
          if (remaining.count(cand) != 0 && cand != realmTopo.finalBattleRegion) {
            nextLocalId = cand;
            break;
          }
        }
        if (nextLocalId == 0 && remaining.count(realmTopo.finalBattleRegion) != 0 &&
            progression.canEnterRegion(realmIdx, realmTopo.finalBattleRegion)) {
          nextLocalId = realmTopo.finalBattleRegion;
        }
        require(nextLocalId != 0,
                realmTopo.name + ": no remaining playable region reachable via adjacency");
        require(progression.selectRegion(nextLocalId),
                realmTopo.name + ": selectRegion failed for reachable region " +
                    std::to_string(nextLocalId));

        const auto globalId = globalCampaignRegionId(realmIdx, nextLocalId);
        require(globalId.has_value(), "missing globalCampaignRegionId");

        const auto run = runSingleMissionEndurance(
            installRoot, realmTopo.name, nextLocalId, 100u + *globalId, ticksPerRegion,
            progression.completedGlobalRegions(), totals);

        CampaignMissionSettlement settlement;
        settlement.realmIndex = realmIdx;
        settlement.localRegionId = nextLocalId;
        settlement.difficulty = progression.difficulty();
        settlement.victory = true;
        settlement.attemptToken = attemptToken++;
        settlement.experienceEarned =
            static_cast<std::uint64_t>(std::max<std::int64_t>(run.earnedXp, 25));
        settlement.maxRegionExperience = static_cast<std::uint64_t>(
            std::max<std::int64_t>(run.maxRegionXp, static_cast<std::int64_t>(settlement.experienceEarned)));
        settlement.gainedItems = run.gainedItems;

        const auto receipt = progression.settleMission(settlement);
        require(receipt.applied && receipt.firstClear,
                realmTopo.name + " R" + std::to_string(nextLocalId) + ": settlement failed");

        // Duplicate attemptToken must fail closed without double-awarding XP.
        const auto dupReceipt = progression.settleMission(settlement);
        require(!dupReceipt.applied,
                realmTopo.name + " R" + std::to_string(nextLocalId) + ": duplicate settlement applied");

        remaining.erase(nextLocalId);
        ++playableRegionsCleared;
      }

      require(progression.isRealmConquered(realmIdx),
              realmTopo.name + ": realm not marked conquered after clearing all playable regions");

      // Exercise PE32 Character Screen upgrades between realms.
      if (progression.canUpgradeAttribute(WizardAttribute::maxMana)) {
        require(progression.upgradeAttribute(WizardAttribute::maxMana), "maxMana upgrade failed");
      }
      if (progression.canUpgradeAttribute(WizardAttribute::maxHealth)) {
        require(progression.upgradeAttribute(WizardAttribute::maxHealth), "maxHealth upgrade failed");
      }
      if (progression.canUpgradeAttribute(WizardAttribute::controlLimit)) {
        require(progression.upgradeAttribute(WizardAttribute::controlLimit),
                "controlLimit upgrade failed");
      }

      verifyCampaignPersistenceRoundTrip(progression, realmTopo.name + "-conquered");

      if (realmIdx < 2) {
        require(progression.canAdvanceToNextRealm(),
                realmTopo.name + ": cannot advance to next realm after conquest");
        require(progression.advanceToNextRealm(),
                realmTopo.name + ": advanceToNextRealm failed");
      }
    }

    require(playableRegionsCleared == kTotalCampaignRegions,
            "expected exactly 36 playable campaign regions cleared");
    require(progression.completed(), "campaign not marked completed after 36/36 regions");
    require(progression.completedRegionCount() == kTotalCampaignRegions,
            "completedRegionCount != 36");
    require(progression.campaignRating().ratingMax > 0 &&
                progression.campaignRating().ratingEarned > 0,
            "PE32 campaign rating remained zero");
    require(progression.wizardLevel() >= 1, "wizardLevel must be >= 1");

    // Also run the installed Celtic Region 9 Tutorial (CelticScript9.CFG).
    runSingleMissionEndurance(installRoot, "Celtic", 9u, 909u, ticksPerRegion, {}, totals);

    require(totals.regionsLoaded == kTotalCampaignRegions + 1u,
            "expected 37 total missions (36 campaign + 1 tutorial)");
    require(totals.totalScriptEvents > 0, "expected nonzero aggregate script events");
    require(totals.totalDeployments > 0, "expected nonzero aggregate deployments");
    require(totals.totalDialogues > 0, "expected nonzero aggregate dialogues");

    const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::chrono::steady_clock::now() - t0)
                               .count();
    const auto ratingSummary = progression.campaignRatingSummary();
    std::cout << "[PASS] All-36-Region + Tutorial Pure-Native Campaign Endurance Suite\n"
              << "  Missions verified: " << totals.regionsLoaded << "/37 (36 campaign + 1 tutorial)\n"
              << "  Ticks stepped:     " << totals.totalTicksStepped << " (" << ticksPerRegion
              << "/region, mid-mission MNMMIS01 v2 cold resume byte-exact)\n"
              << "  Script corpus:     " << totals.totalScriptEvents << " events, "
              << totals.totalAreas << " EVT areas, " << totals.totalDoors << " registered doors\n"
              << "  Runtime actions:   deployments=" << totals.totalDeployments
              << " traps=" << totals.totalTraps << " terrainEdits=" << totals.totalTerrainEdits
              << " commands=" << totals.totalCommands << " diplomacy=" << totals.totalDiplomacy
              << " xpAwards=" << totals.totalExperienceAwards << " portals=" << totals.totalPortals
              << " dialogues=" << totals.totalDialogues << " flags=" << totals.totalFlags
              << " doorsTriggered=" << totals.totalDoorsTriggered << "\n"
              << "  Campaign state:    completed=36/36 wizardLevel=" << progression.wizardLevel()
              << " rating=" << ratingSummary.tierName << " (" << ratingSummary.percent
              << "%) MNMCAMP v7 round-trips=3/3\n"
              << "  Elapsed:           " << elapsedMs << " ms\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "[FAIL] " << ex.what() << "\n";
    return 1;
  }
}
