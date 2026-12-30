#include "pure_native_battle.hpp"
#include "pure_native_battle_audio.hpp"
#include "pure_native_battle_replay.hpp"
#include "pure_native_campaign_state.hpp"
#include "native_dialogue_card.hpp"
#include "../apps/command-session/runtime.hpp"
#include "../apps/native-encounter/campaign_mission.hpp"
#include "../apps/native-encounter/encounter_combat_api.hpp"
#include "../apps/native-encounter/encounter_types.hpp"
#include "../assets/persistence.hpp"
#include "../assets/save_world.hpp"
#include "../game/persistence/battle_replay.hpp"
#include "../game/persistence/campaign.hpp"
#include "../game/persistence/campaign_import.hpp"
#include "../game/persistence/save_library.hpp"
#include "../game/persistence/snapshot.hpp"
#include "../game/simulation/scenario_runner.hpp"
#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSurfaceFormat>
#include <QTemporaryDir>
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
              meta.formatVersion >= 7u,
          "SaveLibrary rejected MNMMIS01 checkpoint: " + meta.errorDetail);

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
  world.stateSlots = {{0u, true, -1, "Cornelius", 0}, {1u, false, -1, "Camulos", 1}};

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
  // In Realms/Celtic/Forest/doors.cfg, DOOR_0 requires ObjectNum=52 (key-locked)
  // while DOOR_1 has ObjectNum=NONE (unlocked). Verify DOOR_1 opens deterministically
  // and stays identical across MNMREP01 playback and backward/forward keyframe scrubs.
  game::DoorInstance doorSpec;
  doorSpec.doorTypeId = 1u;
  doorSpec.name = "ReplayTestGate";
  doorSpec.minCorner = {wizPos.x + 1, wizPos.y, wizPos.z};
  doorSpec.maxCorner = {wizPos.x + 1, wizPos.y, wizPos.z};
  doorSpec.tileHeight = 1;
  doorSpec.state = game::DoorState::closed;
  doorSpec.lockMode = game::DoorLockMode::unlocked;
  const std::uint32_t doorId = recScene->spawnDoor(doorSpec);
  require(doorId > 0u, "failed to spawn replay test door");
  {
    const auto *spawned = recScene->missionSession()->doors().findDoor(doorId);
    require(spawned != nullptr && spawned->lockMode == game::DoorLockMode::unlocked,
            "DOOR_1 in Celtic/Forest/doors.cfg must spawn unlocked");
  }

  // Also verify terrain-local DOOR_0 (ObjectNum=52) refuses opening without key 52.
  game::DoorInstance lockedSpec;
  lockedSpec.doorTypeId = 0u;
  lockedSpec.name = "ReplayLockedGate";
  lockedSpec.minCorner = {wizPos.x - 1, wizPos.y, wizPos.z};
  lockedSpec.maxCorner = {wizPos.x - 1, wizPos.y, wizPos.z};
  lockedSpec.tileHeight = 1;
  lockedSpec.state = game::DoorState::closed;
  const std::uint32_t lockedDoorId = recScene->spawnDoor(lockedSpec);
  require(lockedDoorId > 0u, "failed to spawn replay locked door");
  {
    const auto *lockedDoor = recScene->missionSession()->doors().findDoor(lockedDoorId);
    require(lockedDoor != nullptr && lockedDoor->lockMode == game::DoorLockMode::keyObject &&
                lockedDoor->requiredObjectNum == 52,
            "DOOR_0 in Celtic/Forest/doors.cfg must inherit keyObject ObjectNum=52");
  }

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

  // Tick 0: locked DOOR_0 refuses opening without key 52; unlocked DOOR_1 toggles open immediately.
  {
    const auto lockedRes =
        recScene->requestGroupInteractDoor({wiz}, lockedDoorId, enc::Formation::line, false);
    require(lockedRes.has_value(), "requestGroupInteractDoor on locked door failed");
    const auto *stillLocked = recScene->missionSession()->doors().findDoor(lockedDoorId);
    require(stillLocked != nullptr && stillLocked->state == game::DoorState::closed,
            "DOOR_0 without key 52 must remain closed");
    shell::BattleReplayCommand lockedCmd;
    lockedCmd.kind = shell::BattleReplayCommandKind::interactDoor;
    lockedCmd.members = {wiz};
    lockedCmd.doorId = lockedDoorId;
    lockedCmd.formation = enc::Formation::line;
    rec.recordCommand(recScene->tick(), lockedCmd);
  }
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

void injectMidActionChaosState(cs::Continuation &c, bool addDisenchant = true) {
  require(!c.world.creatures.empty() && c.native.wizards.has_value(),
          "mid-action chaos state requires active wizard continuation");
  const auto dims = c.world.dimensions;
  const auto wizPos = c.world.creatures[0].ai.position;
  const int cx = std::clamp(wizPos.x, 1, std::max(1, dims.x - 2));
  const int cy = std::clamp(wizPos.y, 1, std::max(1, dims.y - 2));
  const int cz = std::clamp(wizPos.z, 0, std::max(0, dims.z - 1));

  // 1. Equip Excalibur (animationKind == 1) on player wizard, mark a local-owner
  //    living actor as an illusion (block7c = 1) so activePrintFx_ is populated, and
  //    equip Ornithopter (animationKind == 2) on a second living actor without mutating
  //    its army owner (preserving ownerPlanner commander ownership invariants).
  c.world.creatures[0].animationKind = 1u;
  unsigned illusionSlot = 0u;
  unsigned orniSlot = UINT32_MAX;
  for (unsigned i = 1u; i < c.world.creatures.size(); ++i) {
    if (!c.world.creatures[i].ai.active || c.world.creatures[i].ai.health <= 0)
      continue;
    if (c.world.creatures[i].ai.owner == 0 && illusionSlot == 0u)
      illusionSlot = i;
    if (orniSlot == UINT32_MAX)
      orniSlot = i;
  }
  c.world.creatures[illusionSlot].block7c = 1u;
  if (orniSlot != UINT32_MAX)
    c.world.creatures[orniSlot].animationKind = 2u;

  auto &wiz = *c.native.wizards;
  auto allocEffectSlot = [&]() -> unsigned {
    for (unsigned i = 0u; i < wiz.effects.size(); ++i) {
      if (!wiz.effects[i].active)
        return i;
    }
    wiz.effects.emplace_back();
    return unsigned(wiz.effects.size() - 1u);
  };

  // 2. Active Magic Mist (SPELL_77) with persisted magicMistColumns.
  {
    const unsigned mistSlot = allocEffectSlot();
    auto &ef = wiz.effects[mistSlot];
    ef.active = true;
    ef.spell = 77u;
    ef.generation = std::max(1u, ef.generation + 1u);
    cs::NativeExtendedEffect ex;
    ex.kind = cs::NativeExtendedEffectKind::persistentZone;
    ex.owner = 0u;
    ex.source = 0u;
    ex.origin = {cx, cy, cz};
    ex.aim = {cx, cy, cz};
    ex.radius = 3u;
    ex.remainingTicks = 40u;
    ex.appliedCount = 1u;
    ef.extended = ex;
    const std::uint64_t mistKey =
        (std::uint64_t(mistSlot) << 32u) | std::uint64_t(ef.generation);
    auto &cols = wiz.magicMistColumns[mistKey];
    const std::uint32_t colKey =
        (static_cast<std::uint32_t>(cy) << 16u) | static_cast<std::uint32_t>(cx);
    cols[colKey] = {cz, std::min(std::max(0, dims.z - 1), cz + 2)};
  }

  // 3. Active Fire (SPELL_58) persistentZone for audio loop + dynamic lighting.
  {
    const unsigned fireSlot = allocEffectSlot();
    auto &ef = wiz.effects[fireSlot];
    ef.active = true;
    ef.spell = 58u;
    ef.generation = std::max(1u, ef.generation + 1u);
    cs::NativeExtendedEffect ex;
    ex.kind = cs::NativeExtendedEffectKind::persistentZone;
    ex.owner = 0u;
    ex.source = 0u;
    ex.origin = {cx, cy, cz};
    ex.aim = {cx, cy, cz};
    ex.radius = 2u;
    ex.remainingTicks = 50u;
    ex.appliedCount = 2u;
    ex.trailCells.push_back({cx, cy, cz});
    ef.extended = ex;
  }

  // 4. Active Gooey Blob (SPELL_33) persistentZone for audio loop rehydration.
  {
    const unsigned blobSlot = allocEffectSlot();
    auto &ef = wiz.effects[blobSlot];
    ef.active = true;
    ef.spell = 33u;
    ef.generation = std::max(1u, ef.generation + 1u);
    cs::NativeExtendedEffect ex;
    ex.kind = cs::NativeExtendedEffectKind::persistentZone;
    ex.owner = 0u;
    ex.source = 0u;
    ex.origin = {cx, cy, cz};
    ex.aim = {cx, cy, cz};
    ex.radius = 2u;
    ex.remainingTicks = 50u;
    ex.appliedCount = 1u;
    ex.trailCells.push_back({cx, cy, cz});
    ef.extended = ex;
  }

  // 5. Active Disenchant (SPELL_43) ET 45 sparkle nodes.
  if (addDisenchant) {
    cs::NativeWizardState::Pe32DisenchantNode node;
    node.cell = {cx, cy, cz};
    node.fireTick = c.native.tick + 8u;
    node.owner = 0u;
    wiz.disenchantNodes.push_back(node);
  }
}

void testMidActionSceneRehydrationChaos(const fs::path &installRoot) {
  QTemporaryDir tmp;
  require(tmp.isValid(), "failed to create temp dir for Test8");
  const fs::path tmpDir = tmp.path().toStdString();

  // --- Part A: Campaign Mission (Celtic R1) mid-action frame-0 rehydration ---
  enc::InstalledMissionLoadOptions opts;
  opts.realm = "Celtic";
  opts.regionId = 1;
  opts.difficulty = 1;
  opts.autoCompleteDialogue = true;
  opts.stitchFullRegion = true;
  opts.loadCampaignWizardProfiles = true;
  opts.seed = 42u;

  auto scene = mnm::scene::EncounterScene::createMissionUnique(installRoot, opts);
  for (int t = 0; t < 12; ++t)
    (void)scene->stepSimulationOnly();
  scene->renderInterpolated(1.0);

  // Spawn a genuine artifact world object right at Cornelius's tile and step 1 tick
  // so an in-flight ActiveArtifactPickup is persisted inside the checkpoint backend.
  {
    const auto p0 = scene->committed().world.creatures.at(0).ai.position;
    cs::NativeWorldObject artifact;
    artifact.active = true;
    artifact.category = cs::NativeWorldObjectKind::talisman;
    artifact.objectType = 51u; // Talisman/artefact pickup
    artifact.position = {p0.x, p0.y, p0.z};
    (void)scene->spawnWorldObject(std::move(artifact));
    scene->step();
  }

  // Inject simultaneous mid-action state (Magic Mist, Fire, Gooey Blob, Disenchant,
  // local illusion PrintFX, Excalibur animationKind=1, Ornithopter animationKind=2).
  require(scene->mutateSandboxState([](cs::Continuation &c) { injectMidActionChaosState(c, true); }),
          "Test8: mutateSandboxState failed on mission");
  const bool hadActivePickup = !enc::activeArtifactPickups(scene->committed()).empty();

  // Add an open mid-entry portal into the exported checkpoint so we also verify
  // frame-0 rehydration of 4-quadrant PORTAL_RING effects on reload.
  const fs::path misPath = tmpDir / "mid_action_celtic1.mis";
  require(scene->saveMissionCheckpoint(misPath).durable, "Test8: saveMissionCheckpoint failed");
  {
    auto bytes = enc::readMissionCheckpointFile(misPath);
    auto cp = enc::decodeMissionCheckpoint(bytes);
    const auto p0 = scene->committed().world.creatures.at(0).ai.position;
    enc::MissionPortal portal;
    portal.eventId = 777u;
    portal.locationName = "ChaosMidEntryPortal";
    portal.exitCharacter = "Cornelius";
    portal.scriptPosition = {p0.x, p0.y, p0.z};
    portal.arenaPosition = {p0.x, p0.y, p0.z};
    portal.open = true;
    portal.entryStarted = true;
    portal.entryElapsedTicks = 12u;
    portal.exitingSlot = 0u;
    portal.openedTick = scene->tick();
    portal.effectType = 62u;
    cp.portals.push_back(portal);
    require(enc::writeMissionCheckpointFile(misPath, enc::encodeMissionCheckpoint(cp)).durable,
            "Test8: rewrite mid-entry portal checkpoint failed");
  }
  const auto misMeta = game::inspectSaveFile(misPath);
  require(misMeta.valid && misMeta.format == game::SaveFormatKind::missionCheckpoint,
          "Test8: inspectSaveFile rejected mid-action MNMMIS01: " + misMeta.errorDetail);

  const auto savedShroud =
      scene->pe32LightFow() ? scene->pe32LightFow()->shroudGrid() : std::vector<std::int8_t>{};

  // Cold-load via openMissionUnique AND verify Frame-0 state BEFORE any step() or publishState().
  auto reloadedUnique = mnm::scene::EncounterScene::openMissionUnique(installRoot, opts, misPath);
  require(!reloadedUnique->bindings().activePrintFxSteps.empty(),
          "Test8: Frame-0 bindings().activePrintFxSteps empty after openMissionUnique (illusion PrintFX lost!)");
  require(reloadedUnique->pe32MagicMist() && reloadedUnique->pe32MagicMist()->active(),
          "Test8: Frame-0 pe32MagicMist not active after openMissionUnique (Magic Mist invisible on reload!)");
  require(reloadedUnique->hasActivePortalExitEffects(),
          "Test8: Frame-0 activePortalRings missing after openMissionUnique (mid-entry portal ring lost!)");
  bool sawDisenchantVisual = false;
  bool sawPickupVisual = false;
  for (const auto &tv : reloadedUnique->bindings().transientEffectVisuals) {
    if (tv.effectType == 45u)
      sawDisenchantVisual = true;
    if (tv.effectType == 38u || tv.effectType == 39u || tv.effectType == 55u || tv.effectType == 88u)
      sawPickupVisual = true;
  }
  require(sawDisenchantVisual,
          "Test8: Frame-0 Disenchant sparkle visual missing after openMissionUnique");
  if (hadActivePickup) {
    require(sawPickupVisual,
            "Test8: Frame-0 active artifact pickup visual missing after openMissionUnique");
  }
  if (!savedShroud.empty()) {
    require(reloadedUnique->pe32LightFow() &&
                reloadedUnique->pe32LightFow()->shroudGrid() == savedShroud,
            "Test8: FOW shroud grid did not survive MNMMIS01 reload");
  }
  require(!reloadedUnique->present().isNull(),
          "Test8: Frame-0 present() returned null image after openMissionUnique");

  // Cold-load via openMission (by-value) with mismatched seed to verify profile sync.
  enc::InstalledMissionLoadOptions mismatchedOpts = opts;
  mismatchedOpts.seed = 9999u;
  auto reloadedByVal = mnm::scene::EncounterScene::openMission(installRoot, mismatchedOpts, misPath);
  require(reloadedByVal.encounterProfile() &&
              reloadedByVal.encounterProfile()->bytes == reloadedUnique->encounterProfile()->bytes,
          "Test8: openMission (by-value) failed to sync loaded.profile from checkpoint");
  require(!reloadedByVal.bindings().activePrintFxSteps.empty() &&
              reloadedByVal.pe32MagicMist() && reloadedByVal.pe32MagicMist()->active() &&
              reloadedByVal.hasActivePortalExitEffects(),
          "Test8: openMission (by-value) Frame-0 rehydration incomplete");

  // Step both reloaded scenes 5 ticks and verify zero divergence.
  for (int t = 0; t < 5; ++t) {
    (void)reloadedUnique->stepSimulationOnly();
    (void)reloadedByVal.stepSimulationOnly();
  }
  reloadedUnique->renderInterpolated(1.0);
  reloadedByVal.renderInterpolated(1.0);
  require(reloadedUnique->tick() == reloadedByVal.tick() &&
              reloadedUnique->committed().world.creatures[0].ai.health ==
                  reloadedByVal.committed().world.creatures[0].ai.health,
          "Test8: post-reload 5-tick evolution diverged between openMissionUnique and openMission");

  // Test restoreReplaySnapshotInPlace clears stale dialogueFocus_ and hermesVisual_.
  const auto snapBytes = reloadedUnique->encodeReplaySnapshot();
  reloadedUnique->showOpeningHermesDialogue();
  require(reloadedUnique->dialogueFocus().active,
          "Test8: expected showOpeningHermesDialogue to activate dialogueFocus");
  const bool hadHermes = reloadedUnique->hasActiveHermesVisual();
  require(reloadedUnique->restoreReplaySnapshotInPlace(snapBytes),
          "Test8: restoreReplaySnapshotInPlace failed");
  require(!reloadedUnique->dialogueFocus().active,
          "Test8: restoreReplaySnapshotInPlace leaked stale dialogueFocus_");
  if (hadHermes) {
    require(!reloadedUnique->hasActiveHermesVisual(),
            "Test8: restoreReplaySnapshotInPlace leaked stale hermesVisual_");
  }
  require(!reloadedUnique->bindings().activePrintFxSteps.empty() &&
              reloadedUnique->pe32MagicMist() && reloadedUnique->pe32MagicMist()->active(),
          "Test8: restoreReplaySnapshotInPlace failed to rehydrate activePrintFxSteps / pe32MagicMist");

  // --- Part B: Underwater Greek Region 6 (Styx) mid-action reload ---
  {
    enc::InstalledMissionLoadOptions g6Opts = opts;
    g6Opts.realm = "Greek";
    g6Opts.regionId = 6;
    auto g6 = mnm::scene::EncounterScene::createMissionUnique(installRoot, g6Opts);
    require(g6->encounterProfile() && g6->encounterProfile()->waterLevel > 0u,
            "Test8: Greek R6 expected waterLevel > 0");
    for (int t = 0; t < 8; ++t)
      (void)g6->stepSimulationOnly();
    g6->renderInterpolated(1.0);
    require(g6->mutateSandboxState([](cs::Continuation &c) { injectMidActionChaosState(c, true); }),
            "Test8: mutateSandboxState failed on Greek R6");
    const fs::path g6Path = tmpDir / "mid_action_greek6.mis";
    require(g6->saveMissionCheckpoint(g6Path).durable, "Test8: Greek R6 save failed");
    auto g6Reloaded = mnm::scene::EncounterScene::openMissionUnique(installRoot, g6Opts, g6Path);
    require(g6Reloaded->encounterProfile()->waterLevel == g6->encounterProfile()->waterLevel &&
                g6Reloaded->pe32MagicMist() && g6Reloaded->pe32MagicMist()->active() &&
                !g6Reloaded->bindings().activePrintFxSteps.empty() &&
                !g6Reloaded->present().isNull(),
            "Test8: Greek R6 underwater mid-action Frame-0 rehydration failed");
    for (int t = 0; t < 5; ++t)
      (void)g6Reloaded->stepSimulationOnly();
    g6Reloaded->renderInterpolated(1.0);
  }

  // --- Part C: Quick Battle (.mnw) EncounterScene::open Frame-0 rehydration ---
  {
    enc::RealmBattleRequest req;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.enableFullSpellbook = true;
    auto state = enc::newRealmBattle(installRoot, req, 77u);
    auto qb = std::make_unique<mnm::scene::EncounterScene>(installRoot, std::move(state));
    for (int t = 0; t < 6; ++t)
      (void)qb->stepSimulationOnly();
    qb->renderInterpolated(1.0);
    require(qb->mutateSandboxState([](cs::Continuation &c) { injectMidActionChaosState(c, true); }),
            "Test8: mutateSandboxState failed on Quick Battle");
    const fs::path mnwPath = tmpDir / "mid_action_qb.mnw";
    require(game::writeSnapshot(mnwPath, qb->world().state(), true).durable,
            "Test8: Quick Battle writeSnapshot failed");
    require(game::inspectSaveFile(mnwPath).valid, "Test8: Quick Battle .mnw rejected by save_library");
    auto qbReloaded = mnm::scene::EncounterScene::open(installRoot, mnwPath);
    require(!qbReloaded.bindings().activePrintFxSteps.empty(),
            "Test8: Quick Battle Frame-0 activePrintFxSteps empty after open()");
    require(qbReloaded.pe32MagicMist() && qbReloaded.pe32MagicMist()->active(),
            "Test8: Quick Battle Frame-0 pe32MagicMist not active after open()");
    require(!qbReloaded.present().isNull(),
            "Test8: Quick Battle Frame-0 present() null after open()");
    for (int t = 0; t < 5; ++t)
      (void)qbReloaded.stepSimulationOnly();
    qbReloaded.renderInterpolated(1.0);
  }

  std::cout << "[PASS] Test8_MidActionSceneRehydrationChaos\n";
}

void testMidActionBattleWindowQuickSaveLoadRehydration(const fs::path &installRoot) {
  QTemporaryDir tmp;
  require(tmp.isValid(), "failed to create temp dir for Test9");
  const fs::path ckDir = fs::path(tmp.path().toStdString()) / "checkpoints";

  // --- Subtest A: Mid-dialogue F5 / F8 quick-save & reload restores focus, card, and auto-resume ---
  {
    PureNativeBattleOptions opts;
    opts.assetsRoot = installRoot;
    opts.seed = 42u;
    opts.enableAudio = true;
    opts.silentAudio = true;
    opts.checkpointDir = ckDir / "dialogue";
    opts.mission.enabled = true;
    opts.mission.realm = "Celtic";
    opts.mission.regionId = 1;
    opts.mission.difficulty = 1;

    PureNativeBattleWindow win(opts);
    win.resize(1280, 760);
    win.show();
    QElapsedTimer wall;
    wall.start();
    while (!win.isSessionReady() && wall.elapsed() < 5000)
      QApplication::processEvents(QEventLoop::AllEvents, 16);
    require(win.isSessionReady(), "Test9A: campaign battle window failed to initialize");

    // Step until the opening scripted dialogue triggers and pauses the mission.
    for (int guard = 0; guard < 120; ++guard) {
      if (const auto m = win.session()->missionStatus();
          m && m->pausedForDialogue && m->pendingDialogue) {
        break;
      }
      win.stepSimulationTicksForTests(1);
      QApplication::processEvents();
    }
    const auto beforeDlg = win.session()->missionStatus();
    require(beforeDlg && beforeDlg->pausedForDialogue && beforeDlg->pendingDialogue,
            "Test9A: Celtic R1 did not pause for opening dialogue");
    const std::uint32_t savedDlgEventId = beforeDlg->pendingDialogue->eventId;

    QString err;
    require(win.quickSaveCheckpoint(&err), "Test9A: quickSaveCheckpoint failed: " + err.toStdString());
    require(win.quickLoadCheckpoint(&err), "Test9A: quickLoadCheckpoint failed: " + err.toStdString());
    QApplication::processEvents();

    const auto afterDlg = win.session()->missionStatus();
    require(afterDlg && afterDlg->pausedForDialogue && afterDlg->pendingDialogue &&
                afterDlg->pendingDialogue->eventId == savedDlgEventId,
            "Test9A: F8 did not preserve pending mission dialogue");
    require(win.session()->dialogueFocus().active &&
                win.session()->dialogueFocus().eventId == savedDlgEventId,
            "Test9A: F8 failed to rehydrate EncounterScene::dialogueFocus for pending mission dialogue");
    require(win.dialogueCardWidget() && win.dialogueCardWidget()->isVisible(),
            "Test9A: F8 failed to show dialogueCardWidget for pending mission dialogue");
    require(!win.isBattleRunning(),
            "Test9A: battle should stay paused while pending mission dialogue is active after F8");

    // Dismissing the dialogue sequence after F8 must resume the live render loop!
    require(win.acknowledgeActiveMissionDialogue(true),
            "Test9A: acknowledgeActiveMissionDialogue failed after F8");
    QApplication::processEvents();
    require(!win.session()->dialogueFocus().active,
            "Test9A: dialogueFocus remained active after dismissing dialogue");
    require(win.isBattleRunning(),
            "Test9A: battle remained frozen after dismissing dialogue following F8 quick-load (resumeAfterDialogue_ lost!)");
    win.pauseBattle();
  }

  // --- Subtest B: Active Fire/Blob audio loop rehydration across F5 / F8 ---
  {
    PureNativeBattleOptions opts;
    opts.assetsRoot = installRoot;
    opts.realmScenario = "Celtic/Forest/CFsec01";
    opts.fullSpellbookOverride = true;
    opts.seed = 31u;
    opts.enableAudio = true;
    opts.silentAudio = true;
    opts.checkpointDir = ckDir / "audio";

    PureNativeBattleWindow win(opts);
    win.resize(1280, 760);
    win.show();
    win.initializeForTests();
    QApplication::processEvents();
    require(win.isSessionReady() && win.battleAudio() && win.battleAudio()->running(),
            "Test9B: battle window or silent audio failed to initialize");

    auto *mutSession = const_cast<mnm::scene::EncounterScene *>(win.session());
    require(mutSession->mutateSandboxState([](cs::Continuation &c) { injectMidActionChaosState(c, true); }),
            "Test9B: mutateSandboxState failed");
    win.stepSimulationTicksForTests(1);
    QApplication::processEvents();
    require(win.battleAudio()->activeLoopCount() > 0u,
            "Test9B: expected active spell/ambient audio loops before F5");

    QString err;
    require(win.quickSaveCheckpoint(&err), "Test9B: quickSaveCheckpoint failed: " + err.toStdString());
    require(win.quickLoadCheckpoint(&err), "Test9B: quickLoadCheckpoint failed: " + err.toStdString());
    QApplication::processEvents();

    // Immediately after F8 (before stepping any tick!), active Fire/Blob spell loops must be synced.
    const auto &reloadedSnap = mnm::shell::captureBattleAudioSnapshot(
        win.session()->committed(), win.session()->battle());
    require(!reloadedSnap.activeLoopEmitters.empty(),
            "Test9B: reloaded snapshot lost Fire/Blob activeLoopEmitters");
    require(win.battleAudio()->activeLoopCount() >= reloadedSnap.activeLoopEmitters.size(),
            "Test9B: F8 cleared audio loops and failed to re-sync active Fire/Blob loops immediately");
  }

  // --- Subtest C: Timed Quick Battle GameTime preservation across F5 / F8 ---
  {
    PureNativeBattleOptions opts;
    opts.assetsRoot = installRoot;
    opts.realmScenario = "Celtic/Forest/CFsec01";
    opts.seed = 55u;
    opts.enableAudio = false;
    opts.silentAudio = true;
    opts.quickBattleGameTime = 5u; // 5 minutes = 6000 ticks at 20 Hz
    opts.checkpointDir = ckDir / "gametime";

    PureNativeBattleWindow win(opts);
    win.resize(1280, 760);
    win.show();
    win.initializeForTests();
    QApplication::processEvents();

    win.stepSimulationTicksForTests(120);
    QApplication::processEvents();
    const auto savedTick = win.session()->tick();
    const auto savedRemaining = win.lastHudSnapshot().missionTimerTicks;
    require(savedTick == 120u && savedRemaining.has_value() && *savedRemaining == 5880u,
            "Test9C: expected 5880 remaining ticks at tick 120");

    QString err;
    require(win.quickSaveCheckpoint(&err), "Test9C: quickSaveCheckpoint failed: " + err.toStdString());
    win.stepSimulationTicksForTests(80);
    QApplication::processEvents();
    require(win.lastHudSnapshot().missionTimerTicks.has_value() &&
                *win.lastHudSnapshot().missionTimerTicks == 5800u,
            "Test9C: expected 5800 remaining ticks at tick 200");

    require(win.quickLoadCheckpoint(&err), "Test9C: quickLoadCheckpoint failed: " + err.toStdString());
    QApplication::processEvents();
    require(win.session()->tick() == savedTick,
            "Test9C: tick not restored after F8");
    require(win.lastHudSnapshot().missionTimerTicks.has_value() &&
                *win.lastHudSnapshot().missionTimerTicks == 5880u,
            "Test9C: timed Quick Battle GameTime reset to full duration instead of preserving 5880 ticks after F8!");
  }

  // --- Subtest D: Rapid 5-cycle mid-action F5 / step / F8 chaos stress ---
  {
    PureNativeBattleOptions opts;
    opts.assetsRoot = installRoot;
    opts.seed = 88u;
    opts.enableAudio = true;
    opts.silentAudio = true;
    opts.checkpointDir = ckDir / "rapid";
    opts.mission.enabled = true;
    opts.mission.realm = "Celtic";
    opts.mission.regionId = 1;
    opts.mission.difficulty = 1;

    PureNativeBattleWindow win(opts);
    win.resize(1280, 760);
    win.show();
    win.initializeForTests();
    QApplication::processEvents();
    // Skip any opening mission dialogue before rapid F5/F8 cycles.
    for (int g = 0; g < 10; ++g) {
      if (const auto m = win.session()->missionStatus(); m && m->pausedForDialogue)
        (void)win.acknowledgeActiveMissionDialogue(true);
      else
        break;
    }

    auto *mutSession = const_cast<mnm::scene::EncounterScene *>(win.session());
    require(mutSession->mutateSandboxState([](cs::Continuation &c) { injectMidActionChaosState(c, true); }),
            "Test9D: initial mutateSandboxState failed");
    for (int cycle = 0; cycle < 5; ++cycle) {
      win.stepSimulationTicksForTests(3);
      QApplication::processEvents();
      const auto expectedTick = win.session()->tick();
      QString err;
      require(win.quickSaveCheckpoint(&err),
              "Test9D cycle " + std::to_string(cycle) + " F5 failed: " + err.toStdString());
      win.stepSimulationTicksForTests(4);
      require(win.quickLoadCheckpoint(&err),
              "Test9D cycle " + std::to_string(cycle) + " F8 failed: " + err.toStdString());
      QApplication::processEvents();
      require(win.session()->tick() == expectedTick,
              "Test9D cycle " + std::to_string(cycle) + " tick mismatch after F8");
      require(!win.session()->present().isNull(),
              "Test9D cycle " + std::to_string(cycle) + " null frame after F8");
    }
  }

  std::cout << "[PASS] Test9_MidActionBattleWindowQuickSaveLoadRehydration\n";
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
                 "[--with-gl] [--mid-action-only] [--sav-corpus <dir> ...]\n";
    return 2;
  }
  try {
    const fs::path installRoot = argv[1];
    bool withGl = false;
    bool midActionOnly = false;
    std::vector<fs::path> savRoots;
    for (int i = 2; i < argc; ++i) {
      const std::string arg = argv[i];
      if (arg == "--with-gl") {
        withGl = true;
      } else if (arg == "--mid-action-only") {
        midActionOnly = true;
      } else if (arg == "--sav-corpus" && i + 1 < argc) {
        savRoots.emplace_back(argv[++i]);
      } else {
        savRoots.emplace_back(arg);
      }
    }

    if (midActionOnly) {
      testMidActionSceneRehydrationChaos(installRoot);
      testMidActionBattleWindowQuickSaveLoadRehydration(installRoot);
      std::cout << "pure-native-save-replay-parity-test (--mid-action-only): ALL CHECKS PASSED\n";
      return 0;
    }

    testScenarioRunnerSnapshotV3Parity();
    testCmd1V41AndMissionCheckpointV6Parity(installRoot);
    testReplayCommandCodecExtensions();
    testCampaignJsonAndMnmcParity(installRoot);
    testSyntheticOriginalSavPortalAndBoundsSafety(installRoot);
    if (withGl) {
      testLiveReplayDoorAndDestructibleDeterminism(installRoot);
      testMidActionSceneRehydrationChaos(installRoot);
      testMidActionBattleWindowQuickSaveLoadRehydration(installRoot);
    }
    if (!savRoots.empty())
      auditRealWineSavCorpus(installRoot, savRoots);

    std::cout << "pure-native-save-replay-parity-test: ALL CHECKS PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "pure-native-save-replay-parity-test FAILED: " << ex.what() << "\n";
    return 1;
  }
}
