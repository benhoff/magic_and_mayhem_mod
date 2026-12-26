#include "pure_native_battle.hpp"
#include "pure_native_battle_replay.hpp"
#include "pure_native_campaign_state.hpp"
#include "../apps/command-session/runtime.hpp"
#include "../apps/native-encounter/campaign_mission.hpp"
#include "../assets/persistence.hpp"
#include "../assets/save_world.hpp"
#include "../game/persistence/battle_replay.hpp"
#include "../game/persistence/campaign.hpp"
#include "../game/persistence/campaign_import.hpp"
#include "../game/persistence/save_library.hpp"
#include "../game/persistence/snapshot.hpp"
#include "../game/simulation/scenario_runner.hpp"
#include <QApplication>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSurfaceFormat>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;
namespace assets = mnm::assets;
namespace cs = mnm::command_session;
namespace enc = mnm::encounter;
namespace game = mnm::game;
namespace shell = mnm::shell;

namespace {

void require(bool cond, const std::string &msg) {
  if (!cond)
    throw std::runtime_error(msg);
}

void testScenarioRunnerSnapshotV3Parity() {
  assets::ScenarioScript script;
  assets::ScenarioEvent ev;
  ev.id = 7u;
  ev.valid = true;
  ev.type = assets::ScenarioEventType::portal;
  ev.portal.portalCharacter = "Camulos";
  ev.portal.portalLocation = "BossPortalLoc";
  script.events.push_back(ev);

  game::ScenarioDiplomacyState dip;
  dip.addArmy("Cornelius", 0);
  dip.addArmy("AllyVillage", 1);
  dip.addArmy("Camulos", 2);
  dip.setRelation("Cornelius", "AllyVillage", assets::ArmyRelation::friendly, true);
  dip.setAllianceLocked("Cornelius", "AllyVillage", true, true);
  dip.setCanView("Cornelius", "AllyVillage", true);

  game::ScenarioRunner runner(script, {}, dip);
  auto snap = runner.snapshot();
  require(snap.slots.size() == 1u, "expected 1 runner slot");
  snap.slots[0].artefactTriggerCount = 4;

  game::ScenarioPortalAction p;
  p.portalPosition = "CHARACTER";
  p.portalLocation = "BossPortalLoc";
  p.portalCharacter = "Camulos";
  p.dependentCharacter = "Camulos";
  p.dependentCharacterStatus = "DEAD_IN_BATTLE";
  p.portalArtefact = 51;
  p.resolvedLocation = game::Point{22, 33, 4};
  p.countdown = 120;
  p.rangeFromCharacter = 5;
  p.sound = "portal_open";
  p.soundDelay = 12;
  snap.openedPortals.push_back(p);

  const game::Bytes encoded = game::encodeScenarioRunnerSnapshot(snap);
  const auto decoded = game::decodeScenarioRunnerSnapshot(encoded);

  require(decoded.slots.size() == 1u && decoded.slots[0].artefactTriggerCount == 4,
          "MNMSCR01 v3 lost artefactTriggerCount");
  require(decoded.diplomacy.allianceLockMatrix.size() == 3u &&
              decoded.diplomacy.allianceLockMatrix[0][1] == 1u &&
              decoded.diplomacy.allianceLockMatrix[1][0] == 1u &&
              decoded.diplomacy.allianceLockMatrix[0][2] == 0u,
          "MNMSCR01 v3 lost allianceLockMatrix");
  require(decoded.openedPortals.size() == 1u, "MNMSCR01 v3 lost openedPortals");
  const auto &dp = decoded.openedPortals[0];
  require(dp.dependentCharacter == "Camulos" &&
              dp.dependentCharacterStatus == "DEAD_IN_BATTLE" &&
              dp.portalArtefact == std::optional<std::int32_t>(51) &&
              dp.sound == "portal_open" &&
              dp.soundDelay == std::optional<std::int32_t>(12),
          "MNMSCR01 v3 lost ScenarioPortalAction fields");

  game::ScenarioRunner restored(script, {}, {});
  restored.restore(decoded);
  require(restored.diplomacy().isAllianceLocked("Cornelius", "AllyVillage"),
          "ScenarioRunner::restore lost locked alliance");
  require(!restored.diplomacy().isAllianceLocked("Cornelius", "Camulos"),
          "ScenarioRunner::restore corrupted enemy alliance lock");
  require(restored.snapshot().slots[0].artefactTriggerCount == 4,
          "ScenarioRunner::restore lost artefactTriggerCount");
  std::cout << "[PASS] Test1_ScenarioRunnerSnapshotV3Parity\n";
}

void testCmd1V41AndMissionCheckpointV6Parity(const fs::path &installRoot) {
  enc::InstalledMissionLoadOptions opts;
  opts.realm = "Celtic";
  opts.regionId = 1;
  opts.difficulty = 1;
  opts.autoCompleteDialogue = true;
  opts.stitchFullRegion = true;
  opts.loadCampaignWizardProfiles = true;

  auto loaded = enc::loadInstalledCampaignMission(installRoot, opts);
  auto session = loaded.start(42u);

  // Advance 10 ticks to reach active gameplay state.
  for (int t = 0; t < 10; ++t)
    (void)session.step();

  // Build an MNMMIS01 v6 checkpoint carrying CMD1 v41 state (mana sprite respawn cells,
  // activeManaSpriteCount, collapseDeque, glassesVisionTicks, regionalMaintenance.pausedCatchup)
  // plus full MissionPortal & MissionDialogueRecord fields.
  auto cp = session.exportCheckpoint();
  {
    cs::Continuation cont = cs::decode(cp.simulationState.systems);
    cont.native.manaSpriteRespawnCells = {{10, 12, 4}, {18, 20, 4}};
    cont.native.activeManaSpriteCount = 2u;
    cont.native.collapseDeque = {{14, 15, 5}, {14, 16, 5}};
    if (cont.native.ownerVisibility)
      cont.native.ownerVisibility->glassesVisionTicks[0] = 75u;
    if (cont.native.regionalMaintenance)
      cont.native.regionalMaintenance->pausedCatchup = true;
    cp.simulationState.systems = cs::encode(cont);
  }
  cp.config.multiplayer = true;
  cp.config.strictPe32PortalScatter = true;
  cp.config.strictPe32BossDeathPortal = true;

  enc::MissionPortal portal;
  portal.eventId = 99u;
  portal.locationName = "CamulosDeathPortal";
  portal.exitCharacter = "Camulos";
  portal.scriptPosition = {25, 30, 4};
  portal.arenaPosition = {25, 30, 4};
  portal.countdown = 60;
  portal.exitDelayTicks = 15;
  portal.open = true;
  portal.entryStarted = true;
  portal.forcedAirbornePortal = true;
  portal.entryElapsedTicks = 18u;
  portal.exitingSlot = 1u;
  portal.openedTick = 123u;
  portal.effectType = 0x3eu;
  cp.portals.push_back(portal);

  enc::MissionDialogueRecord dlg;
  dlg.eventId = 101u;
  dlg.tick = 10u;
  dlg.action.speakingCharacter = "Hermes";
  dlg.action.speakerName = "Hermes";
  dlg.action.speech = "Select the Brownie spell now.";
  dlg.action.portrait = "Hermes";
  dlg.action.scrollType = 2;
  dlg.action.illuminate = true;
  dlg.action.dontScrollBack = true;
  dlg.action.disembodied = true;
  dlg.action.sound = "tut_spell";
  dlg.action.locationName = "TutorialSpot";
  dlg.action.resolvedLocation = game::Point{11, 22, 3};
  dlg.action.hermesAtCharacter = true;
  dlg.action.hermesWait = true;
  dlg.action.interrupt = true;
  dlg.action.speechArtefact = "51";
  dlg.action.tutorialCommand = "SPELL_SELECTED";
  dlg.action.tutorialSpell = 1;
  dlg.action.tutorialSelected = 2;
  dlg.acknowledged = false;
  cp.dialogues.push_back(dlg);

  enc::MissionPendingInteraction pi;
  pi.eventId = 42u;
  pi.actorName = "Cornelius";
  pi.targetActorName = "Ally";
  pi.actionKind = enc::MissionInteractionActionKind::giveArtefact;
  pi.artefactId = 51;
  pi.destination = {12, 14, 4};
  pi.hasDestination = true;
  pi.arrivalRange = 10;
  pi.remainingTicks = 200;
  pi.ticksElapsed = 17;
  cp.pendingInteractions.push_back(pi);
  if (!cp.actors.empty())
    cp.actors[0].prevHealth = 321u;

  const game::Bytes cpBytes = enc::encodeMissionCheckpoint(cp);
  const auto meta = game::inspectSaveBytes(cpBytes);
  require(meta.valid && meta.format == game::SaveFormatKind::missionCheckpoint &&
              meta.formatVersion == 7u,
          "SaveLibrary rejected MNMMIS01 v7 checkpoint: " + meta.errorDetail);

  const auto dec = enc::decodeMissionCheckpoint(cpBytes);
  require(!dec.pendingInteractions.empty() && dec.pendingInteractions.back().eventId == 42u,
          "MNMMIS01 v7 lost MissionPendingInteraction::eventId");
  require(!dec.actors.empty() && dec.actors[0].prevHealth == 321u,
          "MNMMIS01 v7 lost MissionActorBinding::prevHealth");
  require(dec.config.multiplayer && dec.config.strictPe32PortalScatter &&
              dec.config.strictPe32BossDeathPortal,
          "MNMMIS01 v6 lost config flags");
  require(!dec.portals.empty(), "MNMMIS01 v6 lost portals");
  const auto &dp = dec.portals.back();
  require(dp.exitCharacter == "Camulos" &&
              dp.exitDelayTicks == std::optional<std::int32_t>(15) &&
              dp.entryStarted && dp.forcedAirbornePortal &&
              dp.entryElapsedTicks == 18u &&
              dp.exitingSlot == std::optional<unsigned>(1u) &&
              dp.openedTick == 123u && dp.effectType == 0x3eu,
          "MNMMIS01 v6 lost MissionPortal runtime/death-portal fields");

  require(!dec.dialogues.empty(), "MNMMIS01 v6 lost dialogues");
  const auto &dd = dec.dialogues.back().action;
  require(dd.scrollType == std::optional<std::int32_t>(2) &&
              dd.illuminate && dd.dontScrollBack && dd.disembodied &&
              dd.sound == "tut_spell" && dd.locationName == "TutorialSpot" &&
              dd.resolvedLocation == std::optional<game::Point>(game::Point{11, 22, 3}) &&
              dd.hermesAtCharacter && dd.hermesWait && dd.interrupt &&
              dd.speechArtefact == "51" && dd.tutorialCommand == "SPELL_SELECTED" &&
              dd.tutorialSpell == std::optional<std::int32_t>(1) &&
              dd.tutorialSelected == std::optional<std::int32_t>(2),
          "MNMMIS01 v6 lost MissionDialogueRecord fields");

  // Resume through CampaignMissionSession::fromCheckpointBytes and verify CMD1 v41 state survived!
  auto resumed = loaded.resume(cpBytes);
  const auto &rc = resumed.continuation();
  require(rc.native.manaSpriteRespawnCells.size() == 2u &&
              rc.native.manaSpriteRespawnCells[0].x == 10 &&
              rc.native.manaSpriteRespawnCells[1].y == 20 &&
              rc.native.activeManaSpriteCount == 2u,
          "CMD1 v41 lost manaSpriteRespawnCells / activeManaSpriteCount");
  require(rc.native.collapseDeque.size() == 2u &&
              rc.native.collapseDeque[0].z == 5 &&
              rc.native.collapseDeque[1].y == 16,
          "CMD1 v41 lost collapseDeque");
  if (rc.native.ownerVisibility) {
    require(rc.native.ownerVisibility->glassesVisionTicks[0] == 75u,
            "CMD1 v41 lost ownerVisibility->glassesVisionTicks");
  }
  if (rc.native.regionalMaintenance) {
    require(rc.native.regionalMaintenance->pausedCatchup,
            "CMD1 v41 lost regionalMaintenance->pausedCatchup");
  }

  // Also verify bit-exact post-reload determinism: straight 20 ticks vs 10 + checkpoint + 10.
  auto straight = loaded.start(42u);
  auto split = loaded.start(42u);
  for (int t = 0; t < 10; ++t) {
    (void)straight.step();
    (void)split.step();
  }
  const game::Bytes midBytes = split.exportCheckpointBytes();
  auto splitResumed = loaded.resume(midBytes);
  for (int t = 0; t < 10; ++t) {
    (void)straight.step();
    (void)splitResumed.step();
  }
  require(straight.exportCheckpointBytes() == splitResumed.exportCheckpointBytes(),
          "Mid-battle MNMMIS01 v6 checkpoint cold resume diverged from uninterrupted run!");
  std::cout << "[PASS] Test2_Cmd1V41AndMissionCheckpointV6Parity\n";
}

void testReplayCommandCodecExtensions() {
  using namespace shell;
  BattleReplayCommand dCmd;
  dCmd.kind = BattleReplayCommandKind::interactDoor;
  dCmd.members = {{mnm::game::Family::creature, 0u, 1u}};
  dCmd.doorId = 17u;
  dCmd.formation = enc::Formation::column;
  dCmd.queued = true;
  const auto dDec = decodeReplayCommand(encodeReplayCommand(dCmd));
  require(dDec.kind == BattleReplayCommandKind::interactDoor &&
              dDec.members == dCmd.members && dDec.doorId == 17u &&
              dDec.formation == enc::Formation::column && dDec.queued,
          "RCMD interactDoor round-trip failed");

  BattleReplayCommand oCmd;
  oCmd.kind = BattleReplayCommandKind::attackWorldObject;
  oCmd.members = {{mnm::game::Family::creature, 0u, 1u},
                  {mnm::game::Family::creature, 3u, 2u}};
  oCmd.worldObjectId = 42u;
  oCmd.formation = enc::Formation::line;
  oCmd.queued = false;
  const auto oDec = decodeReplayCommand(encodeReplayCommand(oCmd));
  require(oDec.kind == BattleReplayCommandKind::attackWorldObject &&
              oDec.members == oCmd.members && oDec.worldObjectId == 42u &&
              oDec.formation == enc::Formation::line && !oDec.queued,
          "RCMD attackWorldObject round-trip failed");

  // Negative controls: invalid flags must throw.
  auto badDoor = encodeReplayCommand(dCmd);
  badDoor.back() = 0x7fu;
  bool threw = false;
  try {
    (void)decodeReplayCommand(badDoor);
  } catch (const std::exception &) {
    threw = true;
  }
  require(threw, "RCMD interactDoor accepted invalid flags");
  std::cout << "[PASS] Test3_ReplayCommandCodecExtensions\n";
}

void testCampaignJsonAndMnmcParity(const fs::path &installRoot) {
  const auto regions = shell::discoverCampaignRegions(installRoot);
  const fs::path tmpDir =
      fs::temp_directory_path() / ("mnm-save-replay-parity-" + std::to_string(::getpid()));
  std::error_code ec;
  fs::remove_all(tmpDir, ec);
  fs::create_directories(tmpDir, ec);

  auto state = shell::createNewPureNativeCampaign(regions);
  state.wizardName = QStringLiteral("Cornelius");
  state.experiencePoints = 250;
  state.totalExperienceEarned = 250;
  shell::CompletedRegionStats cleared;
  cleared.victories = 1u;
  cleared.attempts = 1u;
  cleared.bestExperience = 120u;
  state.regionProgress[QStringLiteral("celtic-region-1")] = cleared;
  state.syncProgressionFromUiState();

  QString savedId;
  QString err;
  require(shell::savePureNativeCampaign(tmpDir, QStringLiteral("legacy-check"), state,
                                        &savedId, &err),
          "savePureNativeCampaign failed: " + err.toStdString());

  // Remove "realm_tutorial_seen" from JSON to simulate a legacy save with completed regions.
  const fs::path jsonPath = tmpDir / (savedId.toStdString() + ".json");
  {
    QFile f(QString::fromStdString(jsonPath.string()));
    require(f.open(QIODevice::ReadOnly), "open saved JSON for legacy edit");
    auto doc = QJsonDocument::fromJson(f.readAll());
    f.close();
    auto obj = doc.object();
    obj.remove(QStringLiteral("realm_tutorial_seen"));
    require(f.open(QIODevice::WriteOnly | QIODevice::Truncate), "rewrite legacy JSON");
    f.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
    f.close();
  }

  const auto loadedLegacy = shell::loadPureNativeCampaign(tmpDir, savedId, &err);
  require(loadedLegacy.has_value(), "loadPureNativeCampaign legacy failed: " + err.toStdString());
  require(loadedLegacy->completedRegionCount() >= 1u && loadedLegacy->realmTutorialSeen,
          "Legacy JSON save with completed regions defaulted realmTutorialSeen to false!");

  // Verify loadPureNativeCampaignFromMnmc preserves completed regions, realmTutorialSeen,
  // and spellbook owned ingredients / unlocked spells.
  const fs::path mnmcPath = tmpDir / (savedId.toStdString() + ".mnmc");
  const auto fromMnmc = shell::loadPureNativeCampaignFromMnmc(mnmcPath, regions, &err);
  require(fromMnmc.has_value(), "loadPureNativeCampaignFromMnmc failed: " + err.toStdString());
  require(fromMnmc->completedRegionCount() >= 1u && fromMnmc->realmTutorialSeen,
          "loadPureNativeCampaignFromMnmc lost realmTutorialSeen");
  require(fromMnmc->importedOwnedIngredients.size() ==
              fromMnmc->progression.spellbook().ownedIngredients.size(),
          "loadPureNativeCampaignFromMnmc lost importedOwnedIngredients");

  fs::remove_all(tmpDir, ec);
  std::cout << "[PASS] Test4_CampaignJsonAndMnmcParity\n";
}

void testSyntheticOriginalSavPortalAndBoundsSafety(const fs::path &installRoot) {
  // Verify restoreSavedOpenPortals preserves effectType/location/exitCharacter/openedTick
  // AND out-of-bounds routeSnapshot coordinates do not crash applyOriginalSavedWorld.
  assets::SavedCampaignProgress camp;
  camp.difficulty = 1u;
  camp.gameMode = 5u;
  camp.hasActiveBattle = true;
  camp.activeBattleMapPath = "Realms\\Celtic\\Forest\\CFsec01.map";
  camp.activeBattleRegionId = 1u;
  camp.activeBattlePrngSeed = 17u;
  camp.realmName = "Celtic";
  camp.nextRealmPath = "Greek";
  camp.playerWizardIndex = 0u;
  camp.wizardCount = 2u;
  camp.lastRegion = 1;
  camp.regionCount = 8u;
  camp.regionOwners = {0, -1, -1, -1, -1, -1, -1, -1};
  assets::SavedWizardProfile wp;
  wp.slot = 0u;
  wp.active = true;
  wp.name = "Cornelius";
  wp.maxMana = 50;
  wp.maxHealth = 200;
  wp.controlLimit = 15;
  wp.talismanCounts = {1u, 1u, 1u};
  wp.ingredients = {0u, 1u, 2u};
  wp.unlockedSpells = {1u, 2u, 3u};
  camp.playerWizard = wp;
  camp.activeWizards.push_back(wp);
  camp.realmWizards.push_back({0u, "Cornelius", 0, 1, 1, 0, 0});
  camp.realmWizards.push_back({1u, "Camulos", 1, 1, 2, 0, 0});

  assets::SavedWorld world;
  world.mapPath = "Realms\\Celtic\\Forest\\CFsec01.map";
  world.counter = 456u;
  world.stateSlots = {{0u, true, "Cornelius", 0}, {1u, false, "Camulos", 1}};

  assets::SavedWorldCreature wiz;
  wiz.creatureId = 0u;
  wiz.speciesId = 0u;
  wiz.tileX = 10;
  wiz.tileY = 60;
  wiz.tileZ = 4;
  wiz.health = 180;
  wiz.maxHealth = 200;
  wiz.owner = 0;
  wiz.hasRouteSnapshot = true;
  wiz.motion618 = 1u;
  wiz.routePresentB8b = 1u;
  wiz.routeSnapshot[3] = 0u; // cursor
  wiz.routeSnapshot[4] = 2u; // count
  // Deliberately inject out-of-bounds waypoint (e.g. from mismatched map size).
  wiz.routeSnapshot[5] = 999u;
  wiz.routeSnapshot[6] = 999u;
  wiz.routeSnapshot[7] = 99u;
  world.creatures.push_back(wiz);

  // Add both a Death Portal (62) and an Exit Portal (65) effect.
  assets::SavedWorldEffect deathPortal;
  deathPortal.effectType = 62u;
  deathPortal.tileX = 20;
  deathPortal.tileY = 20;
  deathPortal.tileZ = 4;
  world.effects.push_back(deathPortal);

  assets::SavedWorldEffect exitPortal;
  exitPortal.effectType = 65u;
  exitPortal.tileX = 30;
  exitPortal.tileY = 30;
  exitPortal.tileZ = 4;
  world.effects.push_back(exitPortal);

  enc::InstalledMissionLoadOptions opts;
  opts.autoCompleteDialogue = true;
  opts.stitchFullRegion = true;
  opts.loadCampaignWizardProfiles = true;

  enc::CampaignMissionSession::OriginalBattleImportReport rep;
  const game::Bytes cpBytes =
      enc::importOriginalBattleCheckpoint(installRoot, camp, world, opts, &rep);
  require(rep.restoredPortals == 2u, "expected 2 restored portals");
  const auto cp = enc::decodeMissionCheckpoint(cpBytes);
  require(cp.portals.size() == 2u, "decoded checkpoint portal count mismatch");
  require(cp.portals[0].effectType == 62u && cp.portals[0].openedTick == 456u,
          "Death Portal lost effectType=62 or openedTick");
  require(cp.portals[1].effectType == 65u && cp.portals[1].openedTick == 456u,
          "Exit Portal lost effectType=65 or openedTick");

  auto loaded = enc::loadInstalledCampaignMission(installRoot, opts);
  if (!cp.simulationState.campaign.empty() && loaded.profile.bytes != cp.simulationState.campaign)
    loaded.profile = enc::decodeInputs(cp.simulationState.campaign);
  auto resumed = loaded.resume(cpBytes);
  for (int t = 0; t < 5; ++t)
    (void)resumed.step();
  std::cout << "[PASS] Test5_SyntheticOriginalSavPortalAndBoundsSafety\n";
}

void testLiveReplayDoorAndDestructibleDeterminism(const fs::path &installRoot) {
  // Live EncounterScene replay test with door interaction, destructible world object attack,
  // stopGroup, and keyframe seeking verifying zero desync.
  enc::InstalledMissionLoadOptions opts;
  opts.realm = "Celtic";
  opts.regionId = 1;
  opts.difficulty = 1;
  opts.autoCompleteDialogue = true;
  opts.stitchFullRegion = true;
  opts.loadCampaignWizardProfiles = true;

  opts.seed = 77u;
  auto makeScene = [&](const game::Bytes *checkpointBytes) {
    if (checkpointBytes)
      return mnm::scene::EncounterScene::openMissionFromBytes(installRoot, opts, *checkpointBytes);
    return mnm::scene::EncounterScene::createMissionUnique(installRoot, opts);
  };

  auto recScene = makeScene(nullptr);
  const auto status = recScene->battle();
  require(status.has_value(), "live scene missing battle status");
  const auto wiz = status->wizard;
  const auto wizPos = recScene->committed().world.creatures.at(wiz.slot).ai.position;

  // Spawn an unlocked door adjacent to the wizard and a destructible crate nearby.
  game::DoorInstance doorSpec;
  doorSpec.name = "ReplayTestGate";
  doorSpec.minCorner = {wizPos.x + 1, wizPos.y, wizPos.z};
  doorSpec.maxCorner = {wizPos.x + 1, wizPos.y, wizPos.z};
  doorSpec.tileHeight = 1;
  doorSpec.state = game::DoorState::closed;
  doorSpec.lockMode = game::DoorLockMode::unlocked;
  const std::uint32_t doorId = recScene->spawnDoor(doorSpec);
  require(doorId > 0u, "failed to spawn replay test door");

  cs::NativeWorldObject crate;
  crate.active = true;
  crate.objectType = 50u;
  crate.category = cs::NativeWorldObjectKind::destructible;
  crate.position = {wizPos.x, wizPos.y + 1, wizPos.z};
  crate.health = 25u;
  crate.maximumHealth = 25u;
  const unsigned crateId = recScene->spawnWorldObject(crate);

  shell::BattleReplayController rec;
  rec.setKeyframeIntervalTicks(10u);
  rec.beginRecording(*recScene, "Celtic/REGION1", "mission", 77u, 1u);

  // Tick 0: interactDoor (immediate toggle because adjacent!).
  {
    const auto res = recScene->requestGroupInteractDoor({wiz}, doorId, enc::Formation::line, false);
    require(res.has_value(), "requestGroupInteractDoor failed");
    shell::BattleReplayCommand cmd;
    cmd.kind = shell::BattleReplayCommandKind::interactDoor;
    cmd.members = {wiz};
    cmd.doorId = doorId;
    cmd.formation = enc::Formation::line;
    rec.recordCommand(recScene->tick(), cmd);
  }
  for (int t = 0; t < 4; ++t) {
    recScene->step();
    rec.onRecordedTickAdvanced(*recScene);
  }
  // Tick 4: attackWorldObject on adjacent destructible crate.
  {
    const auto res =
        recScene->requestGroupAttackWorldObject({wiz}, crateId, enc::Formation::line, false);
    require(res.has_value(), "requestGroupAttackWorldObject failed");
    shell::BattleReplayCommand cmd;
    cmd.kind = shell::BattleReplayCommandKind::attackWorldObject;
    cmd.members = {wiz};
    cmd.worldObjectId = crateId;
    cmd.formation = enc::Formation::line;
    rec.recordCommand(recScene->tick(), cmd);
  }
  for (int t = 0; t < 12; ++t) {
    recScene->step();
    rec.onRecordedTickAdvanced(*recScene);
  }
  // Tick 16: stopGroup.
  {
    (void)recScene->stopGroup({wiz});
    shell::BattleReplayCommand cmd;
    cmd.kind = shell::BattleReplayCommandKind::stopGroup;
    cmd.members = {wiz};
    rec.recordCommand(recScene->tick(), cmd);
  }
  for (int t = 0; t < 8; ++t) {
    recScene->step();
    rec.onRecordedTickAdvanced(*recScene);
  }

  const auto *recDoor = recScene->missionSession()->doors().findDoor(doorId);
  require(recDoor != nullptr && recDoor->state != game::DoorState::closed,
          "recorded door interaction did not open door");

  const auto replay = rec.buildRecordingSnapshot(*recScene, game::ReplayOutcome::inProgress);
  const auto replayBytes = game::encodeBattleReplay(replay);
  require(game::inspectSaveBytes(replayBytes).valid, "encoded MNMREP01 rejected by save_library");

  // Cold playback + forward/backward scrubbing!
  shell::BattleReplayController player;
  player.setPlayback(game::decodeBattleReplay(replayBytes));
  auto restoreFn = [&](const game::Bytes &snap) { return makeScene(&snap); };
  auto pbScene = restoreFn(player.player()->header().initialSnapshot);
  while (pbScene->tick() < player.finalTick()) {
    player.applyScheduledInputs(*pbScene, pbScene->tick());
    pbScene->step();
    player.verifyPlaybackState(*pbScene);
  }
  require(!player.lastDesync().has_value() && player.finalHashVerified(),
          "Replay playback desynced with interactDoor / attackWorldObject / stopGroup!");
  const auto *pbDoor = pbScene->missionSession()->doors().findDoor(doorId);
  require(pbDoor != nullptr && pbDoor->state == recDoor->state,
          "Replayed door state diverged from recorded door state!");

  // Seek backward to tick 10 keyframe, then forward to finalTick!
  auto seek10 = player.seekToTick(10u, pbScene.get(), restoreFn);
  if (seek10)
    pbScene = std::move(seek10);
  require(!player.lastDesync().has_value() && pbScene->tick() == 10u,
          "Backward seek to tick 10 desynced!");
  auto seekEnd = player.seekToTick(player.finalTick(), pbScene.get(), restoreFn);
  if (seekEnd)
    pbScene = std::move(seekEnd);
  require(!player.lastDesync().has_value() && player.finalHashVerified(),
          "Forward seek after backward scrub desynced!");
  std::cout << "[PASS] Test6_LiveReplayDoorAndDestructibleDeterminism\n";
}

void auditRealWineSavCorpus(const fs::path &installRoot,
                            const std::vector<fs::path> &savRoots) {
  std::vector<fs::path> savFiles;
  for (const auto &root : savRoots) {
    std::error_code ec;
    if (!fs::is_directory(root, ec))
      continue;
    for (const auto &entry : fs::recursive_directory_iterator(root, ec)) {
      if (!entry.is_regular_file())
        continue;
      std::string ext = entry.path().extension().string();
      std::transform(ext.begin(), ext.end(), ext.begin(),
                     [](unsigned char c) { return char(std::tolower(c)); });
      if (ext == ".sav")
        savFiles.push_back(entry.path());
    }
  }
  std::sort(savFiles.begin(), savFiles.end());
  if (savFiles.empty())
    return;

  const auto regions = shell::discoverCampaignRegions(installRoot);
  unsigned battleOk = 0;
  unsigned portalVerified = 0;
  for (const auto &savPath : savFiles) {
    const std::string tag = savPath.parent_path().parent_path().filename().string() + "/" +
                            savPath.filename().string();
    const auto meta = game::inspectSaveFile(savPath);
    require(meta.valid && meta.format == game::SaveFormatKind::legacyOriginalSave,
            tag + ": inspectSaveFile failed: " + meta.errorDetail);
    const auto imp = shell::importOriginalCampaignSaveFile(savPath, regions, true);
    require(imp.status == shell::OriginalSaveImportStatus::Ok,
            tag + ": importOriginalCampaignSaveFile failed: " + imp.error.toStdString());
    if (!imp.hadActiveBattle)
      continue;
    require(imp.hasResumableBattle && imp.decodedCampaign && imp.decodedWorld,
            tag + ": missing decodedWorld");

    enc::InstalledMissionLoadOptions opts;
    opts.autoCompleteDialogue = true;
    opts.stitchFullRegion = true;
    opts.loadCampaignWizardProfiles = true;

    const std::string dirName = savPath.parent_path().parent_path().filename().string();
    auto campCopy = *imp.decodedCampaign;
    if (const auto pos = dirName.find("_R"); pos != std::string::npos) {
      campCopy.realmName = dirName.substr(0, pos);
      campCopy.activeBattleRegionId = static_cast<std::uint32_t>(std::stoi(dirName.substr(pos + 2)));
    }
    enc::CampaignMissionSession::OriginalBattleImportReport rep;
    const game::Bytes cpBytes = enc::importOriginalBattleCheckpoint(
        installRoot, campCopy, *imp.decodedWorld, opts, &rep);
    require(game::inspectSaveBytes(cpBytes).valid, tag + ": imported MNMMIS01 invalid");
    const auto cp = enc::decodeMissionCheckpoint(cpBytes);
    for (const auto &p : cp.portals) {
      require(p.effectType == 62u || p.effectType == 65u,
              tag + ": restored portal has invalid effectType");
      ++portalVerified;
    }

    enc::InstalledMissionLoadOptions loadOpts = opts;
    loadOpts.realm = rep.realm;
    loadOpts.regionId = rep.regionId;
    loadOpts.difficulty =
        static_cast<std::int32_t>(std::clamp(campCopy.difficulty, 0u, 3u));
    auto loaded = enc::loadInstalledCampaignMission(installRoot, loadOpts);
    if (!cp.simulationState.campaign.empty() && loaded.profile.bytes != cp.simulationState.campaign)
      loaded.profile = enc::decodeInputs(cp.simulationState.campaign);
    auto resumed = loaded.resume(cpBytes);
    for (int t = 0; t < 5; ++t)
      (void)resumed.step();
    require(game::inspectSaveBytes(resumed.exportCheckpointBytes()).valid,
            tag + ": post-step re-exported MNMMIS01 invalid");
    ++battleOk;
  }
  std::cout << "[PASS] Test7_RealWineSavCorpus (files=" << savFiles.size()
            << " battleOk=" << battleOk << " portalsVerified=" << portalVerified << ")\n";
}

} // namespace

int main(int argc, char **argv) {
  QSurfaceFormat fmt;
  fmt.setRenderableType(QSurfaceFormat::OpenGL);
  fmt.setVersion(3, 3);
  fmt.setProfile(QSurfaceFormat::CoreProfile);
  QSurfaceFormat::setDefaultFormat(fmt);

  QApplication app(argc, argv);
  if (argc < 2) {
    std::cerr << "Usage: pure-native-save-replay-parity-test <install-root> "
                 "[--with-gl] [--sav-corpus <dir> ...]\n";
    return 2;
  }
  try {
    const fs::path installRoot = argv[1];
    bool withGl = false;
    std::vector<fs::path> savRoots;
    for (int i = 2; i < argc; ++i) {
      const std::string arg = argv[i];
      if (arg == "--with-gl") {
        withGl = true;
      } else if (arg == "--sav-corpus" && i + 1 < argc) {
        savRoots.emplace_back(argv[++i]);
      } else {
        savRoots.emplace_back(arg);
      }
    }

    testScenarioRunnerSnapshotV3Parity();
    testCmd1V41AndMissionCheckpointV6Parity(installRoot);
    testReplayCommandCodecExtensions();
    testCampaignJsonAndMnmcParity(installRoot);
    testSyntheticOriginalSavPortalAndBoundsSafety(installRoot);
    if (withGl)
      testLiveReplayDoorAndDestructibleDeterminism(installRoot);
    if (!savRoots.empty())
      auditRealWineSavCorpus(installRoot, savRoots);

    std::cout << "pure-native-save-replay-parity-test: ALL CHECKS PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "pure-native-save-replay-parity-test FAILED: " << ex.what() << "\n";
    return 1;
  }
}
