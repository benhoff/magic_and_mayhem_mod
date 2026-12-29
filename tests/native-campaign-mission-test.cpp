#include "../apps/native-encounter/campaign_mission.hpp"
#include "../apps/native-encounter/species.hpp"
#include "../apps/native-encounter/spell_catalog.hpp"
#include "../apps/command-session/native_geometry.hpp"
#include "../apps/command-session/native_owner_sources.hpp"
#include "../game/persistence/snapshot.hpp"
#include "../game/simulation/pe32_spell_handlers.hpp"
#include "../reconstruction/creature-ai/owner_planner_features.hpp"
#include "../reconstruction/creature-ai/owner_task_probe.hpp"
#include "oracle_tape_recorder.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace mnm::assets;
using namespace mnm::encounter;
using namespace mnm::game;

void require(bool cond, const char *msg) {
  if (!cond)
    throw std::runtime_error(msg);
}

// 1. Exhaustive synthetic test exercising all 8 ScenarioAction types through
// CampaignMissionSession -> LiveSession (CMD1 v33) plus MNMMIS01 cold resume
// and tamper/truncation refusal controls.
void testAllEightActionTypesAndCheckpoints(const std::filesystem::path &installRoot) {
  RealmBattleRequest req;
  req.realm = "Celtic/Forest";
  req.section = "CFsec01";
  req.summonRoster = {10, 12, 16}; // Redcap, Goblin, Elf
  req.initialGuards = {};
  req.poolCapacity = 12;
  req.startingMana = 80;
  req.humanPlayer = true;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = false;

  const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));
  const auto dims = profile.initial.world.dimensions;
  const Point mid{dims.x / 2, dims.y / 2, 2};
  const Point nearMid{dims.x / 2 + 3, dims.y / 2, 2};

  ScenarioAreaIndex areas;
  areas.addArea("SpawnPad", {mid.x - 1, mid.y - 1, 2}, {mid.x + 1, mid.y + 1, 2});
  areas.addArea("RallyPad", {nearMid.x - 1, nearMid.y - 1, 2}, {nearMid.x + 1, nearMid.y + 1, 2});
  areas.addArea("TrapPad", {mid.x + 4, mid.y + 4, 2}, {mid.x + 6, mid.y + 6, 2});
  areas.addArea("ExitPad", {mid.x - 3, mid.y - 3, 2}, {mid.x - 1, mid.y - 1, 2});

  RealmScenarioRegion region;
  region.id = 1;
  region.armies.push_back({0, "Cornelius", 0, {ArmyRelation::self, ArmyRelation::enemy, ArmyRelation::enemy}});
  region.armies.push_back({1, "Camulos", 2, {ArmyRelation::enemy, ArmyRelation::self, ArmyRelation::friendly}});
  region.armies.push_back({2, "Wandering", 3, {ArmyRelation::enemy, ArmyRelation::friendly, ArmyRelation::self}});

  ScenarioScript script;
  // E1: DEPLOYMENT (Redcap + artefacts + buffs)
  {
    ScenarioEvent ev;
    ev.id = 1;
    ev.type = ScenarioEventType::deployment;
    ev.deployment.deployedCharacter = "ScoutRedcap";
    ev.deployment.deployedArmy = "Wandering";
    ev.deployment.deploymentLocation = "SpawnPad";
    ev.deployment.creatureType = 10;
    ev.deployment.initialHealth = 35;
    ev.deployment.bloodlust = 300;
    ev.deployment.ironSkin = 300;
    ev.deployment.artefacts = {42};
    script.events.push_back(ev);
  }
  // E101: standalone artefact DEPLOYMENT (mutually exclusive with character spawn per 0x0056860c)
  {
    ScenarioEvent ev;
    ev.id = 101;
    ev.type = ScenarioEventType::deployment;
    ev.deployment.deployedArmy = "Wandering";
    ev.deployment.deploymentLocation = "SpawnPad";
    ev.deployment.deployedArtefact = 98; // ingredient 1
    script.events.push_back(ev);
  }
  // E2: TRAP (Fireball spell projectile)
  {
    ScenarioEvent ev;
    ev.id = 2;
    ev.type = ScenarioEventType::trap;
    ev.completeIds = {1};
    ev.trap.trapSpell = 71;
    ev.trap.sourceLocation = "TrapPad";
    ev.trap.trapTargetLocation = "SpawnPad";
    script.events.push_back(ev);
  }
  // E3: TRAP (Terrain collapse edit via cs::editNativeTerrain)
  {
    ScenarioEvent ev;
    ev.id = 3;
    ev.type = ScenarioEventType::trap;
    ev.completeIds = {2};
    ev.trap.terrainEvent = "DESTRUCTION";
    ev.trap.trapTargetLocation = "TrapPad";
    script.events.push_back(ev);
  }
  // E4: COMMAND (ScoutRedcap moves to RallyPad and drops artefact 42)
  {
    ScenarioEvent ev;
    ev.id = 4;
    ev.type = ScenarioEventType::command;
    ev.completeIds = {3};
    ev.command.commandCharacter = "ScoutRedcap";
    ev.command.destinationLocation = "RallyPad";
    ev.command.dropArtefact = true;
    script.events.push_back(ev);
  }
  // E5: DIALOGUE (pauses simulation until acknowledged)
  {
    ScenarioEvent ev;
    ev.id = 5;
    ev.type = ScenarioEventType::dialogue;
    ev.completeIds = {4};
    ev.dialogue.speakingCharacter = "Hermes";
    ev.dialogue.speech = "Stand ready, Cornelius!";
    script.events.push_back(ev);
  }
  // E6: DIPLOMACY (Wandering becomes friendly to Cornelius + ScoutRedcap defects to Cornelius)
  {
    ScenarioEvent ev;
    ev.id = 6;
    ev.type = ScenarioEventType::diplomacy;
    ev.completeIds = {5};
    ev.diplomacy.firstArmy = "Cornelius";
    ev.diplomacy.secondArmy = "Wandering";
    ev.diplomacy.hostile = false;
    ev.diplomacy.diplomacyCharacter = "ScoutRedcap";
    ev.diplomacy.newArmy = "Cornelius";
    script.events.push_back(ev);
  }
  // E7: FLAG + E8: EXPERIENCE + E9: PORTAL
  {
    ScenarioEvent ev;
    ev.id = 7;
    ev.type = ScenarioEventType::flag;
    ev.completeIds = {6};
    ev.flag.setFlag = 3;
    script.events.push_back(ev);
  }
  {
    ScenarioEvent ev;
    ev.id = 8;
    ev.type = ScenarioEventType::experience;
    ev.completeIds = {7};
    ev.experience.experienceCharacter = "Cornelius";
    ev.experience.experiencePoints = 35;
    script.events.push_back(ev);
  }
  {
    ScenarioEvent ev;
    ev.id = 9;
    ev.type = ScenarioEventType::portal;
    ev.completeIds = {8};
    ev.portal.portalPosition = "LOCATION";
    ev.portal.portalLocation = "ExitPad";
    ev.portal.portalCountdown = 200;
    script.events.push_back(ev);
  }

  ScenarioRunnerConfig rcfg;
  rcfg.difficulty = 1;
  rcfg.autoCompleteDialogue = false;

  CampaignMissionConfig mcfg;
  mcfg.playerName = "Cornelius";
  mcfg.playerArmy = "Cornelius";
  mcfg.rivalName = "Camulos";
  mcfg.rivalArmy = "Camulos";
  mcfg.startEnemyWizardDormant = true;
  mcfg.pauseSimulationOnDialogue = true;

  auto makeSession = [&]() {
    ScenarioRunner runner(script, areas, ScenarioDiplomacyState::fromRegion(region), rcfg);
    return CampaignMissionSession::create(profile, 42u, std::move(runner), mcfg);
  };

  auto mission = makeSession();
  // Verify initial diplomacy mirrored into LiveSession.
  {
    const auto &c = mission.session().continuation();
    require(c.world.relation[0][1] == 0 && c.world.relation[0][2] == 0,
            "initial Cornelius vs Camulos/Wandering hostile in LiveSession");
    require(c.world.relation[1][2] == 1 && c.world.relation[2][1] == 1,
            "initial Camulos vs Wandering friendly in LiveSession");
    require(!c.world.creatures[1].ai.active, "rival wizard starts dormant");
  }

  // Step 1: fires E1 (deployment), E2 (projectile trap), E3 (terrain edit);
  // E4 (COMMAND) waits for exact Chaos.exe 0x005651fd..0x0056520d tick % 20 == 0 cadence.
  const auto r1 = mission.step();
  require(r1.simulationTick == 1 && r1.scenarioTick == 1, "tick 1 advanced");
  require(!r1.pausedForDialogue, "E4 command gated until tick 20 before E5 dialogue");

  // Verify tick-1 LiveSession mutations (deployment + traps) took effect immediately.
  {
    const auto *redcap = mission.findActor("ScoutRedcap");
    require(redcap != nullptr && redcap->slot >= 2 && redcap->speciesId == 10,
            "ScoutRedcap bound to real summon pool slot");
    const auto &c = mission.session().continuation();
    const auto &a = c.world.creatures[redcap->slot];
    require(a.ai.active && a.ai.maximumHealth == 110u && a.ai.health == 38u &&
                a.ai.bloodLust && c.maintenance[redcap->slot].timer94 > 0u &&
                c.execution[redcap->slot].mitigation90 > 0u,
            "ScoutRedcap spawned with percentage-scaled HP (35% of 110 = 38) and buffs");
    require(mission.stats().trapsExecuted == 2 && mission.stats().terrainEditsExecuted == 1,
            "projectile and terrain traps executed");
    bool hasFireballTrap = false;
    if (c.native.wizards) {
      for (const auto &e : c.native.wizards->effects) {
        if (e.active && e.spell == 71u && e.extended &&
            e.extended->kind == cs::NativeExtendedEffectKind::areaProjectile) {
          hasFireballTrap = true;
          break;
        }
      }
    }
    require(hasFireballTrap,
            "Fireball trap areaProjectile effect inserted into LiveSession");
    require(c.native.wizards && !c.native.wizards->strategic.items.empty(),
            "deployed ingredient 98 spawned as NativeMapItem");
  }

  // Advance ticks 2..20: on tick 20, E4 (command + artefact drop) and E5 (dialogue -> pauses!) fire.
  auto r20 = r1;
  for (int t = 2; t <= 20; ++t) {
    r20 = mission.step();
    if (t < 20)
      require(!r20.pausedForDialogue, "E4 command remains gated before tick 20");
  }
  require(r20.simulationTick == 20 && r20.scenarioTick == 20, "tick 20 advanced");
  require(r20.pausedForDialogue && r20.pendingDialogueEventId == 5, "paused for E5 dialogue");
  require(mission.pendingDialogue().has_value() &&
              mission.pendingDialogue()->action.speakingCharacter == "Hermes",
          "pending dialogue accessible");
  {
    const auto &c = mission.session().continuation();
    require(mission.stats().commandsIssued >= 2, "drop artefact + AI move command executed");
    require(!c.native.worldObjects.empty(), "dropped artefact spawned as world object");
  }

  // Stepping while paused for dialogue must NOT advance simulation or scenario ticks.
  const auto pausedStep = mission.step();
  require(pausedStep.pausedForDialogue && pausedStep.simulationTick == 20 &&
              pausedStep.scenarioTick == 20,
          "simulation remains paused while dialogue unacknowledged");

  // Award an ingredient directly and verify wizard spellbook + runner gainedItems mirror.
  mission.awardIngredient(4);
  require(mission.awardedIngredients().count(4) == 1, "ingredient 4 recorded");
  require(mission.session().continuation().native.wizards->controllers[0].spellbook.ingredients[4] >= 1u,
          "ingredient 4 granted to player wizard spellbook");

  // Export MNMMIS01 checkpoint mid-dialogue and cold-resume into a brand new session!
  const Bytes cpBytes = mission.exportCheckpointBytes();
  const auto decodedCp = decodeMissionCheckpoint(cpBytes);
  require(encodeMissionCheckpoint(decodedCp) == cpBytes, "MNMMIS01 canonical re-encode matches");

  ScenarioRunner freshRunner(script, areas, ScenarioDiplomacyState::fromRegion(region), rcfg);
  auto resumed = CampaignMissionSession::fromCheckpointBytes(profile, std::move(freshRunner), cpBytes);
  require(resumed.pausedForDialogue() && resumed.pendingDialogue()->eventId == 5,
          "cold-resumed mission preserved dialogue pause");

  // Acknowledge dialogue in both baseline and resumed sessions, then finish E6..E9.
  require(mission.acknowledgeDialogue(5) && resumed.acknowledgeDialogue(5),
          "both acknowledged E5 dialogue");
  const auto r2Base = mission.step();
  const auto r2Res = resumed.step();
  require(!r2Base.pausedForDialogue && !r2Res.pausedForDialogue, "resumed ticking after ack");
  require(r2Base.simulationTick == r2Res.simulationTick && r2Base.scenarioTick == r2Res.scenarioTick,
          "ticks identical after cold resume");
  require(resumed.runner().hasFlag(3), "E7 flag set");
  require(resumed.totalExperience() == 35 && mission.totalExperience() == 35, "E8 XP awarded");
  require(resumed.portals().size() == 1 && resumed.portals()[0].locationName == "ExitPad",
          "E9 portal opened");

  // Verify E6 diplomacy flipped LiveSession relations AND reassigned ScoutRedcap to owner 0.
  {
    const auto &c = resumed.session().continuation();
    require(c.world.relation[0][2] == 1 && c.world.relation[2][0] == 1,
            "E6 diplomacy flipped Cornelius <-> Wandering friendly in LiveSession");
    const auto *redcap = resumed.findActor("ScoutRedcap");
    require(redcap != nullptr && redcap->owner == 0 &&
                c.world.creatures[redcap->slot].ai.owner == 0,
            "E6 reassigned ScoutRedcap to Cornelius owner 0");
    require(!c.native.observationPoints.empty(), "E9 portal added observation point");
  }

  // Exit Cornelius through the portal -> victory.
  require(resumed.exitActorThroughPortal("Cornelius"), "Cornelius exited through portal");
  require(resumed.outcome() == MissionOutcome::victory, "mission outcome is victory");

  // Strict MNMMIS01 refusal controls (truncation sample, bad magic, bad version, trailing byte).
  for (std::size_t cut : {std::size_t{0}, std::size_t{4}, std::size_t{8}, std::size_t{12},
                          cpBytes.size() / 2, cpBytes.size() - 1}) {
    Bytes trunc(cpBytes.begin(), cpBytes.begin() + static_cast<std::ptrdiff_t>(cut));
    bool rejected = false;
    try { (void)decodeMissionCheckpoint(trunc); }
    catch (const std::invalid_argument &) { rejected = true; }
    require(rejected, "truncated MNMMIS01 checkpoint rejected");
  }
  {
    auto badMagic = cpBytes;
    badMagic[0] ^= 0xffu;
    bool rejected = false;
    try { (void)decodeMissionCheckpoint(badMagic); }
    catch (const std::invalid_argument &) { rejected = true; }
    require(rejected, "bad MNMMIS01 magic rejected");
  }
  {
    auto badVer = cpBytes;
    badVer[8] = 42u;
    bool rejected = false;
    try { (void)decodeMissionCheckpoint(badVer); }
    catch (const std::invalid_argument &) { rejected = true; }
    require(rejected, "bad MNMMIS01 version rejected");
  }
  {
    auto trailing = cpBytes;
    trailing.push_back(0x7fu);
    bool rejected = false;
    try { (void)decodeMissionCheckpoint(trailing); }
    catch (const std::invalid_argument &) { rejected = true; }
    require(rejected, "trailing MNMMIS01 byte rejected");
  }
}

// 2. Full headless playthrough of real installed Celtic REGION1 (The Forest of Pain):
//    - Normal difficulty (1) with interactive dialogue pause/ack + mid-mission cold checkpoint
//    - Very Hard difficulty (3) with immediate Camulos + CF52 Bridge Collapse terrain edit
void testCelticForestOfPainFullPlaythrough(const std::filesystem::path &installRoot) {
  // --- Playthrough A: Normal difficulty (1) with interactive dialogue pause/ack ---
  {
    InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 1;
    opts.difficulty = 1;
    opts.autoCompleteDialogue = false;
    opts.startEnemyWizardDormant = true;
    opts.poolCapacity = 16;

    const auto loaded = loadInstalledCampaignMission(installRoot, opts);
    require(loaded.profile.wizardNames[0] == "Cornelius" &&
                loaded.profile.wizardNames[1] == "Camulos" &&
                loaded.profile.initial.native.wizards->controllers[1].maximumMana == 45u &&
                loaded.profile.initial.native.wizards->controllers[1].spellbook.controlLimit == 4u,
            "Forest of Pain loaded authentic Cornelius (_start.wzd) and Camulos (Celtic11.wzd) profiles");
    require(loaded.profile.initial.world.dimensions.x == 80 &&
                loaded.profile.initial.world.dimensions.y == 80 &&
                loaded.profile.waterLevel == 3u,
            "Forest of Pain loaded on full stitched 80x80 region map");
    require(loaded.missionConfig.coordTransform.scriptWidth == 0 &&
                loaded.missionConfig.coordTransform.scriptHeight == 0,
            "stitched campaign mission uses 1:1 identity coordinates");
    require(loaded.script.events.size() >= 40, "CelticScript1.CFG decoded");
    require(loaded.areas.hasArea("CF50 Redcap1_1") && loaded.areas.hasArea("CF54 PoP") &&
                loaded.areas.hasArea("CF52 Bridge Trigger"),
            "Forest of Pain EVT trigger areas loaded");

    auto mission = loaded.start(101u);
    // Place Cornelius at CF50 Hermes1 starting box.
    const auto startPos = loaded.areas.centerOf("CF50 Hermes1").value_or(Point{5, 65, 2});
    require(mission.relocateActor("Cornelius", startPos), "Cornelius placed at start");

    // Verify real Celtic REGION1 initial alliances in LiveSession:
    // Camulos <-> Wandering are friendly (+0x18 = 1) but do NOT share vision (+0x20 = 0).
    {
      const auto &c = mission.session().continuation();
      require(c.world.relation[0][1] == 0, "Cornelius vs Camulos hostile");
      require(c.world.relation[1][2] == 1 && c.world.relation[2][1] == 1,
              "Camulos vs Wandering friendly");
      require(c.native.ownerVisibility &&
                  c.native.ownerVisibility->sharing[1][2] == 0 &&
                  c.native.ownerVisibility->sharing[2][1] == 0,
              "friendly armies must not share vision without explicit DIPLOMACY CanView");
      require(c.native.regionalDanger &&
                  c.native.regionalDanger->inputs.shared[1][2] == 0 &&
                  c.native.regionalDanger->inputs.shared[2][1] == 0,
              "regional danger shared matrix must not conflate friendship with CanView");
    }

    int ackedDialogues = 0;
    int fireballTrapsSeen = 0;
    bool redcap1AliveAtSpawn = false;
    for (int stepIdx = 0; stepIdx < 520; ++stepIdx) {
      const auto rep = mission.step();
      for (const auto &act : rep.scenarioActions) {
        if (act.eventId == 1) {
          const auto *r1 = mission.findActor("Redcap1_1");
          if (r1) {
            const auto &a = mission.session().continuation().world.creatures[r1->slot];
            if (r1->speciesId == 10 && a.ai.active && a.ai.health > 0)
              redcap1AliveAtSpawn = true;
          }
        } else if (act.eventId == 2) {
          ++fireballTrapsSeen;
        }
      }
      if (rep.pausedForDialogue && rep.pendingDialogueEventId) {
        require(mission.acknowledgeDialogue(*rep.pendingDialogueEventId),
                "acknowledged interactive Forest of Pain dialogue");
        ++ackedDialogues;
      }
      if (mission.runner().elapsedTicks() >= 510)
        break;
    }

    require(ackedDialogues >= 3, "Hermes intro dialogue chain paused and acknowledged");
    require(mission.runner().isCompleted(1) && mission.findActor("Redcap1_1") != nullptr &&
                redcap1AliveAtSpawn,
            "EVENT_1 Redcap1_1 deployed as active living species 10 creature in LiveSession");
    require(fireballTrapsSeen == 2 && mission.runner().isCompleted(2),
            "EVENT_2 fired 2 Fireball traps");
    require(mission.runner().isCompleted(3) && mission.runner().isCompleted(4) &&
                mission.runner().isCompleted(8),
            "Hermes intro chain 3 -> 4 -> 8 completed");
    require(mission.runner().isCompleted(5), "EVENT_5 bridge Redcap deployed");
    require(mission.runner().isCompleted(7) && mission.findActor("Camulos") != nullptr,
            "EVENT_7 deployed Camulos");
    {
      const auto *cam = mission.findActor("Camulos");
      const auto &a = mission.session().continuation().world.creatures[cam->slot];
      require(cam->slot == 1 && cam->isWizard && a.ai.active && a.ai.health > 0,
              "Camulos activated in live wizard slot 1");
    }
    // Exact Chaos.exe parity (verified in live Celtic R1 & Greek R4): while Camulos
    // is already standing inside CF54 PoP, EVENT_15 does not spuriously re-fire;
    // once Camulos leaves CF54 PoP, EVENT_15 fires immediately to return him.
    require(mission.runner().actionsExecuted(15) == 0,
            "EVENT_15 stays suppressed while Camulos is already inside CF54 PoP");
    require(!mission.runner().isCompleted(25), "Hard-only EVENT_25 stayed inactive on difficulty 1");

    // --- Mid-mission cold checkpoint save & resume before Camulos confrontation ---
    const Bytes midCheckpoint = mission.exportCheckpointBytes();
    {
      auto offPopCheck = loaded.resume(midCheckpoint);
      const auto p = offPopCheck.findActor("Camulos")->lastScriptPosition;
      if (offPopCheck.relocateActor("Camulos", {p.x + 4, p.y, p.z})) {
        for (int k = 0; k < 4 && offPopCheck.runner().actionsExecuted(15) == 0; ++k) {
          const auto rep = offPopCheck.step();
          if (rep.pausedForDialogue && rep.pendingDialogueEventId)
            (void)offPopCheck.acknowledgeDialogue(*rep.pendingDialogueEventId);
        }
        require(offPopCheck.runner().actionsExecuted(15) >= 1 &&
                    offPopCheck.stats().commandsIssued >= 1,
                "EVENT_15 repeating hold-PoP command executed against LiveSession once off PoP");
      }
    }
    auto resumed = loaded.resume(midCheckpoint);
    require(resumed.session().tick() == mission.session().tick() &&
                resumed.runner().elapsedTicks() == mission.runner().elapsedTicks(),
            "Forest of Pain cold resume preserved exact tick");
    require(resumed.findActor("Camulos") != nullptr && resumed.findActor("Redcap1_1") != nullptr,
            "Forest of Pain cold resume preserved actor bindings");

    // Move Cornelius within range 10 of Camulos's live position -> triggers confrontation dialogues 9..14 + EVENT_20 (+10 XP).
    const auto camPos = resumed.findActor("Camulos")->lastScriptPosition;
    require(resumed.relocateActor("Cornelius", {camPos.x - 2, camPos.y, camPos.z}),
            "Cornelius moved to confront Camulos");
    for (int i = 0; i < 40; ++i) {
      const auto rep = resumed.step();
      if (rep.pausedForDialogue && rep.pendingDialogueEventId)
        require(resumed.acknowledgeDialogue(*rep.pendingDialogueEventId), "ack confrontation dialogue");
      if (resumed.runner().isCompleted(20))
        break;
    }
    require(resumed.runner().isCompleted(9) && resumed.runner().isCompleted(14),
            "Camulos confrontation dialogue 9..14 completed");
    require(resumed.runner().isCompleted(20) && resumed.totalExperience() == 10,
            "EVENT_20 awarded +10 XP");

    // Defeat Camulos in LiveSession -> DEAD_IN_BATTLE triggers EVENT_16 exit portal on Camulos.
    require(resumed.defeatActor("Camulos"), "Camulos defeated in LiveSession");
    (void)resumed.step();
    require(resumed.runner().isCompleted(16) && resumed.portals().size() == 1,
            "EVENT_16 opened exit portal on Camulos");

    // Camulos retreats/exits -> EVENT_17 final threat + EVENT_21 (+40 XP, total 50 XP).
    require(resumed.exitActorThroughPortal("Camulos"), "Camulos exited battle");
    for (int i = 0; i < 10; ++i) {
      const auto rep = resumed.step();
      if (rep.pausedForDialogue && rep.pendingDialogueEventId)
        require(resumed.acknowledgeDialogue(*rep.pendingDialogueEventId), "ack final threat");
      if (resumed.runner().isCompleted(21))
        break;
    }
    require(resumed.runner().isCompleted(17) && resumed.runner().isCompleted(21),
            "EVENT_17 threat and EVENT_21 defeat XP fired");
    require(resumed.totalExperience() == 50, "total 50 XP awarded across Forest of Pain");

    // Cornelius enters exit portal -> MissionOutcome::victory!
    require(resumed.exitActorThroughPortal("Cornelius"), "Cornelius exited through portal");
    require(resumed.outcome() == MissionOutcome::victory,
            "Celtic REGION1 Forest of Pain completed with victory");
  }

  // --- Playthrough B: Very Hard (difficulty=3) -> tick 1 Camulos + CF52 Bridge Collapse ---
  {
    InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 1;
    opts.difficulty = 3;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = true;
    opts.poolCapacity = 16;

    const auto loaded = loadInstalledCampaignMission(installRoot, opts);
    auto mission = loaded.start(303u);

    const auto bridgePos = loaded.areas.centerOf("CF52 Bridge Trigger").value();
    require(mission.relocateActor("Cornelius", bridgePos), "Cornelius placed on CF52 Bridge Trigger");

    // Tick 1 fires EVENT_25 (immediate Camulos) and arms EVENT_18 (PrePause=600).
    (void)mission.step();
    require(mission.runner().isCompleted(25) && mission.findActor("Camulos") != nullptr,
            "Very Hard EVENT_25 deployed Camulos on tick 1");

    for (int t = 0; t < 610; ++t) {
      (void)mission.step();
      if (mission.runner().isCompleted(19))
        break;
    }
    require(mission.runner().isCompleted(18) && mission.runner().isCompleted(19),
            "EVENT_18 and EVENT_19 bridge collapse fired");
    require(mission.stats().terrainEditsExecuted >= 1,
            "bridge collapse executed real cs::editNativeTerrain mutation");
  }
}

// 3. Auto-walk mission portal exit, scripted reward surfacing, countdown
//    expiration negative control, non-player portal negative control, and
//    campaign ingredient pickup when strategic AI planning is disabled.
void testAutoWalkPortalExitAndRewards(const std::filesystem::path &installRoot) {
  RealmBattleRequest req;
  req.realm = "Celtic/Forest";
  req.section = "CFsec01";
  req.summonRoster = {10u, 17u};
  req.initialGuards = {};
  req.poolCapacity = 16;
  req.startingMana = 120;
  req.humanPlayer = true;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = false;
  const auto battleBytes = loadRealmBattleInputs(installRoot, req);
  const Profile profile = decodeInputs(battleBytes);

  const auto wizStart = profile.initial.world.creatures[0].ai.position;
  const auto dims = profile.initial.world.dimensions;
  const Point portalCell{
      std::clamp(wizStart.x + 3, 2, std::max(2, dims.x - 3)),
      wizStart.y,
      wizStart.z};
  const Point ingredientCell{
      std::clamp(wizStart.x + 2, 2, std::max(2, dims.x - 3)),
      wizStart.y,
      wizStart.z};

  RealmScenarioRegion region;
  region.id = 88;
  region.name = "Portal Walk Test";
  region.armies.push_back({0, "Cornelius", 0, {ArmyRelation::self, ArmyRelation::enemy}});
  region.armies.push_back({1, "Camulos", 2, {ArmyRelation::enemy, ArmyRelation::self}});

  ScenarioAreaIndex areas;
  areas.addArea("ExitPad", portalCell, portalCell);
  areas.addArea("IngSpot", ingredientCell, ingredientCell);

  ScenarioScript script;
  // E1: Deploy friendly Redcap at ExitPad + ingredient 98 (Brimstone, ID 1) at ExitPad.
  {
    ScenarioEvent ev;
    ev.id = 1;
    ev.type = ScenarioEventType::deployment;
    ev.deployment.deployedCharacter = "HelperRedcap";
    ev.deployment.deployedArmy = "Cornelius";
    ev.deployment.deploymentLocation = "ExitPad";
    ev.deployment.creatureType = 10;
    ev.deployment.deployedArtefact = 98; // Ingredient 1 (Brimstone)
    script.events.push_back(ev);
  }
  // E2: Award +25 XP on tick 1.
  {
    ScenarioEvent ev;
    ev.id = 2;
    ev.type = ScenarioEventType::experience;
    ev.experience.experienceCharacter = "Cornelius";
    ev.experience.experiencePoints = 25;
    script.events.push_back(ev);
  }
  // E3: Open ExitPad portal on tick 1 with countdown 120.
  {
    ScenarioEvent ev;
    ev.id = 3;
    ev.type = ScenarioEventType::portal;
    ev.portal.portalPosition = "LOCATION";
    ev.portal.portalLocation = "ExitPad";
    ev.portal.portalCountdown = 120;
    script.events.push_back(ev);
  }

  ScenarioRunnerConfig rcfg;
  rcfg.difficulty = 1;
  rcfg.autoCompleteDialogue = true;

  CampaignMissionConfig mcfg;
  mcfg.playerName = "Cornelius";
  mcfg.playerArmy = "Cornelius";
  mcfg.rivalName = "Camulos";
  mcfg.rivalArmy = "Camulos";
  mcfg.startEnemyWizardDormant = true;

  // --- Subtest A: Non-player on portal does not win; Cornelius walks to portal & wins ---
  {
    ScenarioRunner runner(script, areas, ScenarioDiplomacyState::fromRegion(region), rcfg);
    auto mission = CampaignMissionSession::create(profile, 77u, std::move(runner), mcfg);

    const auto r1 = mission.step();
    require(r1.experienceGained == 25, "step report did not surface +25 scripted XP");
    require(r1.newlyOpenedPortals.size() == 1 && r1.newlyOpenedPortals[0] == 3u,
            "step report did not surface newly opened portal event 3");
    require(r1.rewards.size() >= 2, "step report missing XP and portal-opened reward notices");
    require(!r1.playerExitedPortal && mission.outcome() == MissionOutcome::inProgress,
            "HelperRedcap standing on portal must not trigger player victory");

    // Step 2 ticks while Cornelius stays at wizStart (distance 3 > 1) -> still inProgress,
    // and countdown decrements deterministically.
    const auto cdBefore = mission.portals()[0].countdown.value();
    (void)mission.step();
    (void)mission.step();
    require(mission.outcome() == MissionOutcome::inProgress,
            "Cornelius far from portal must stay inProgress");
    require(mission.portals()[0].countdown.value() == cdBefore - 2,
            "portal countdown did not decrement once per step");

    // Order Cornelius to walk onto the open portal stand using real native movement!
    const auto portalStand = mission.resolvePortalEntryStand(mission.portals()[0]);
    require(portalStand.has_value(), "failed to resolve standable portal entry cell");
    const Handle wizHandle{0u, mission.continuation().generations.at(0)};
    require(mission.movePlayerGroup({wizHandle},
                                    Point{portalStand->x, portalStand->y, portalStand->z},
                                    Formation::line, false, false),
            "failed to issue move order for Cornelius toward portal");

    bool sawAutoExitReport = false;
    bool sawIngredientReport = false;
    for (int t = 0; t < 180; ++t) {
      const auto rep = mission.step();
      if (!rep.newlyAwardedIngredients.empty())
        sawIngredientReport = true;
      if (rep.playerExitedPortal) {
        sawAutoExitReport = true;
        break;
      }
    }
    require(sawAutoExitReport, "Cornelius did not auto-exit after walking onto open portal");
    require(mission.playerExitedViaPortal() && mission.outcome() == MissionOutcome::victory,
            "auto-walk portal exit did not transition mission to victory");
    require(mission.latestReward().has_value() &&
                mission.latestReward()->kind == MissionRewardKind::portalExited,
            "latest mission reward did not record portal exit");
    require(sawIngredientReport || mission.awardedIngredients().count(1u) == 1u,
            "campaign ingredient dropped along portal path was not collected and mirrored");
  }

  // --- Subtest B: Expired portal countdown closes portal -> walking onto it does NOT win ---
  {
    ScenarioScript shortScript;
    ScenarioEvent ev;
    ev.id = 10;
    ev.type = ScenarioEventType::portal;
    ev.portal.portalPosition = "LOCATION";
    ev.portal.portalLocation = "ExitPad";
    ev.portal.portalCountdown = 2;
    shortScript.events.push_back(ev);

    ScenarioRunner runner(shortScript, areas, ScenarioDiplomacyState::fromRegion(region), rcfg);
    auto mission = CampaignMissionSession::create(profile, 88u, std::move(runner), mcfg);

    (void)mission.step(); // Opens portal with countdown=2
    require(mission.portals().size() == 1 && mission.portals()[0].open,
            "short-countdown portal did not open");
    (void)mission.step(); // countdown -> 1
    (void)mission.step(); // countdown -> 0 -> closes
    require(!mission.portals()[0].open, "portal did not close when countdown reached 0");

    // Relocate Cornelius directly onto the closed portal cell and step -> must NOT win!
    require(mission.relocateActor("Cornelius", portalCell), "relocated Cornelius onto closed portal");
    const auto rClosed = mission.step();
    require(!rClosed.playerExitedPortal && mission.outcome() == MissionOutcome::inProgress,
            "closed portal must not trigger auto-exit victory");
  }
}

void testGreekRegion6InitialManaClampAndDifficultyXp(const std::filesystem::path &installRoot) {
  // 1. Greek/REGION6 (Styx) re-deploys Charon (Greek61.wzd, MaxMana=50) with
  //    InitialMana=100; verify clamping keeps wizard/mana state valid across ticks.
  InstalledMissionLoadOptions opts;
  opts.realm = "Greek";
  opts.regionId = 6;
  opts.difficulty = 1;
  opts.seed = 23u;
  opts.regionSeed = 23u;
  opts.autoCompleteDialogue = true;
  opts.startEnemyWizardDormant = true;
  opts.stitchFullRegion = true;
  opts.loadCampaignWizardProfiles = true;
  opts.poolCapacity = 24u;
  opts.startingMana = 200u;

  const auto loaded = loadInstalledCampaignMission(installRoot, opts);
  auto mission = loaded.start(opts.seed);
  for (int t = 0; t < 10; ++t) {
    (void)mission.step();
  }
  const auto &ws = *mission.continuation().native.wizards;
  for (const auto &ctrl : ws.controllers) {
    require(ws.admission.resource.at(ctrl.actor) <= ctrl.maximumMana * 256u,
            "Greek/REGION6 wizard mana exceeded ctrl.maximumMana * 256");
  }

  // 2. Verify CampaignDifficulty scales scripted XP rewards deterministically.
  auto runXpAtDifficulty = [&](std::uint32_t diff) {
    RealmBattleRequest req;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = {10u};
    req.initialGuards = {{10u, 0u}, {10u, 1u}};
    req.poolCapacity = 8u;
    req.difficulty = diff;
    const auto prof = decodeInputs(loadRealmBattleInputs(installRoot, req));
    ScenarioScript script;
    ScenarioEvent ev;
    ev.id = 1;
    ev.type = ScenarioEventType::experience;
    ev.experience.experienceCharacter = "Cornelius";
    ev.experience.experiencePoints = 100;
    script.events.push_back(ev);
    ScenarioRunner runner(script, ScenarioAreaIndex{});
    auto m = CampaignMissionSession::create(prof, 41u, std::move(runner));
    (void)m.step();
    require(m.totalExperience() == 100, "raw scripted XP preserved");
    return m.scaledTotalExperience();
  };
  const auto xpInit = runXpAtDifficulty(0u);
  const auto xpApp = runXpAtDifficulty(1u);
  const auto xpWiz = runXpAtDifficulty(3u);
  require(xpInit == 100, "Initiate difficulty keeps 100% scaled XP");
  require(xpApp == static_cast<std::int64_t>(mnm::game::scaleExperienceReward(
                       100u, mnm::game::CampaignDifficulty::apprentice)),
          "Apprentice difficulty XP matches scaleExperienceReward (125%)");
  require(xpWiz == static_cast<std::int64_t>(mnm::game::scaleExperienceReward(
                       100u, mnm::game::CampaignDifficulty::wizard)),
          "Wizard difficulty XP matches scaleExperienceReward (200%)");
}

// ---------------------------------------------------------------------------
// Test 5: Interactive Doors, Gates, Key Locks, Script Traps & MNMMIS01 v2
// ---------------------------------------------------------------------------
void testInteractiveDoorsGatesAndCheckpoints(const std::filesystem::path &installRoot) {
  InstalledMissionLoadOptions opts;
  opts.realm = "Celtic";
  opts.regionId = 1;
  opts.seed = 91u;
  opts.stitchFullRegion = false;
  opts.autoCompleteDialogue = true;
  opts.startEnemyWizardDormant = true;
  const auto loaded = loadInstalledCampaignMission(installRoot, opts);
  require(loaded.missionConfig.doorCatalog.specs.size() == 2u,
          "Realms/Celtic/Plains/doors.cfg must populate 2 door specs (0..1)");
  require(loaded.missionConfig.doorCatalog.find(0u) != nullptr &&
              loaded.missionConfig.doorCatalog.find(0u)->soundNum == 813,
          "Celtic Plains DOOR_0 soundNum must match Realms/Celtic/Plains/doors.cfg (813)");
  {
    InstalledMissionLoadOptions villageOpts;
    villageOpts.realm = "Celtic";
    villageOpts.regionId = 4;
    villageOpts.seed = 91u;
    villageOpts.stitchFullRegion = false;
    villageOpts.autoCompleteDialogue = true;
    villageOpts.startEnemyWizardDormant = true;
    const auto villageLoaded = loadInstalledCampaignMission(installRoot, villageOpts);
    require(villageLoaded.missionConfig.doorCatalog.find(0u) != nullptr &&
                villageLoaded.missionConfig.doorCatalog.find(0u)->requiredObjectNum == 51,
            "Celtic Village DOOR_0 must require ObjectNum == 51 (tavern key) from Realms/Celtic/Village/doors.cfg");
  }

  // Build synthetic mission with a script DESTRUCTION trap targeting a gate plus
  // a live key-locked door placed near Cornelius.
  const auto dims = loaded.profile.initial.world.dimensions;
  const auto wizStart = loaded.profile.initial.world.creatures.at(0).ai.position;
  const Point keyDoorPos{std::clamp(wizStart.x + 2, 2, dims.x - 3),
                         std::clamp(wizStart.y, 2, dims.y - 3),
                         wizStart.z};
  const Point scriptGatePos{std::clamp(wizStart.x + 4, 2, dims.x - 3),
                            std::clamp(wizStart.y + 1, 2, dims.y - 3),
                            wizStart.z};

  ScenarioAreaIndex areas;
  areas.addArea("StoneGate", scriptGatePos, scriptGatePos);

  ScenarioScript script;
  {
    ScenarioEvent ev;
    ev.id = 1;
    ev.comment = "Destroy StoneGate on tick 1";
    ev.type = ScenarioEventType::trap;
    ev.trap.terrainEvent = "DESTRUCTION";
    ev.trap.trapTargetLocation = "StoneGate";
    script.events.push_back(ev);
  }

  RealmScenarioRegion region;
  region.id = 1;
  region.name = "Door Gate Test";
  region.armies.push_back({0, "Cornelius", 0, {ArmyRelation::self, ArmyRelation::enemy}});
  region.armies.push_back({1, "Rival", 2, {ArmyRelation::enemy, ArmyRelation::self}});

  ScenarioRunnerConfig rcfg;
  rcfg.autoCompleteDialogue = true;
  CampaignMissionConfig mcfg;
  mcfg.playerName = "Cornelius";
  mcfg.playerArmy = "Cornelius";
  mcfg.rivalName = "Rival";
  mcfg.rivalArmy = "Rival";
  mcfg.startEnemyWizardDormant = true;
  mcfg.doorCatalog = loaded.missionConfig.doorCatalog;

  ScenarioRunner runner(script, areas, ScenarioDiplomacyState::fromRegion(region), rcfg);
  auto mission = CampaignMissionSession::create(loaded.profile, 91u, std::move(runner), mcfg);

  const std::size_t regCount = mission.registerScriptDoors(script, areas);
  require(regCount == 1u, "registerScriptDoors must discover StoneGate from script");
  const auto *scriptGate = mission.doors().findDoorByLocation("StoneGate");
  require(scriptGate != nullptr && scriptGate->state == DoorState::closed &&
              scriptGate->lockMode == DoorLockMode::scriptSealed,
          "script DESTRUCTION gate must register as closed + scriptSealed");
  const std::uint32_t scriptGateId = scriptGate->id;

  // Add an explicit key-locked door requiring key object #55 (consumed on unlock).
  DoorInstance keyDoor;
  keyDoor.name = "Iron Gate";
  keyDoor.doorTypeId = 0;
  keyDoor.minCorner = keyDoorPos;
  keyDoor.maxCorner = keyDoorPos;
  keyDoor.tileHeight = 2;
  keyDoor.state = DoorState::closed;
  keyDoor.lockMode = DoorLockMode::keyObject;
  keyDoor.requiredObjectNum = 55;
  keyDoor.consumeKeyOnUnlock = true;
  const std::uint32_t keyDoorId = mission.addDoor(keyDoor);

  auto cellFlagsAt = [&](Point p) -> std::uint16_t {
    const auto &c = mission.continuation();
    const std::size_t idx =
        (static_cast<std::size_t>(p.z) * static_cast<std::size_t>(c.world.dimensions.y) +
         static_cast<std::size_t>(p.y)) *
            static_cast<std::size_t>(c.world.dimensions.x) +
        static_cast<std::size_t>(p.x);
    return c.native.cells.at(idx).flags;
  };

  require((cellFlagsAt(keyDoorPos) & 0x4000u) != 0u,
          "closed key-locked door must immediately set 0x4000 blocking flag on live terrain");

  // Negative control: interacting without key #55 fails cleanly and preserves blocking flag.
  require(mission.interactDoor(keyDoorId, 0u) == DoorInteractionResult::lockedMissingKey,
          "door interaction without required key must fail with lockedMissingKey");
  require((cellFlagsAt(keyDoorPos) & 0x4000u) != 0u,
          "failed unlock must keep door cells blocked");
  require(!mission.doorEventHistory().empty() &&
              mission.doorEventHistory().back().kind == DoorEventKind::blockedMissingKey,
          "failed unlock must record blockedMissingKey door event");

  // Grant key #55 and unlock + open the door.
  mission.grantItem(55);
  require(mission.actorHasDoorKey(0u, 55), "actorHasDoorKey must report granted key #55");
  require(mission.interactDoor(keyDoorId, 0u) == DoorInteractionResult::unlockedAndOpened,
          "door interaction with key #55 must return unlockedAndOpened");
  require(!mission.actorHasDoorKey(0u, 55), "single-use key #55 must be consumed on unlock");

  // Checkpoint mid-opening (MNMMIS01 v2) and verify cold restore preserves DoorGateSystem!
  const Bytes cpBytes = mission.exportCheckpointBytes();
  ScenarioRunner resumeRunner(script, areas, ScenarioDiplomacyState::fromRegion(region), rcfg);
  auto resumed = CampaignMissionSession::fromCheckpointBytes(
      loaded.profile, std::move(resumeRunner), cpBytes);
  const auto *resumedDoor = resumed.doors().findDoor(keyDoorId);
  require(resumedDoor != nullptr && resumedDoor->state == DoorState::opening &&
              resumedDoor->lockMode == DoorLockMode::unlocked,
          "MNMMIS01 v2 checkpoint must preserve mid-opening unlocked door state");

  // Step 10 ticks so both the key-locked door finishes opening AND the script
  // DESTRUCTION trap destroys StoneGate!
  bool sawOpenedEvent = false;
  bool sawDestroyedEvent = false;
  for (int t = 0; t < 10; ++t) {
    const auto rep = resumed.step();
    for (const auto &ev : rep.doorEvents) {
      if (ev.doorId == keyDoorId && ev.kind == DoorEventKind::opened)
        sawOpenedEvent = true;
      if (ev.doorId == scriptGateId && ev.kind == DoorEventKind::destroyed)
        sawDestroyedEvent = true;
    }
  }
  require(sawOpenedEvent, "resumed door did not finish opening transition");
  require(sawDestroyedEvent, "script DESTRUCTION trap did not destroy StoneGate via DoorGateSystem");
  require(resumed.doors().findDoor(keyDoorId)->state == DoorState::open,
          "key-locked door must reach DoorState::open");
  require((resumed.continuation().native.cells.at(
               (static_cast<std::size_t>(keyDoorPos.z) *
                    static_cast<std::size_t>(dims.y) +
                static_cast<std::size_t>(keyDoorPos.y)) *
                   static_cast<std::size_t>(dims.x) +
               static_cast<std::size_t>(keyDoorPos.x))
               .flags &
           0x4000u) == 0u,
          "opened door must clear 0x4000 blocking flag on live terrain");
  require(resumed.doors().findDoor(scriptGateId)->state == DoorState::destroyed,
          "StoneGate must transition to DoorState::destroyed");
  require(resumed.stats().doorsTriggered >= 2u,
          "stats.doorsTriggered must count opened and destroyed doors");
}

// ---------------------------------------------------------------------------
// Test 6: Exact Static PE32 Battle Rules (chaos.cfg [DIFFICULTY], -50 Ally /
//         +100 Enemy 6-Stat Scaling, AIRandomness, Mana/Rank Rules & Rating)
// ---------------------------------------------------------------------------
void testPe32BattleRulesWiring(const std::filesystem::path &installRoot) {
  auto loadThreeWizardProfile = [&](std::uint32_t diff) {
    RealmBattleRequest req;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = {10u};
    req.initialGuards = {{10u, 0u}, {10u, 1u}, {10u, 2u}};
    req.poolCapacity = 10u;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.difficulty = diff;
    req.wizards = {
        {"Wizards/_start.wzd", 0u, true, false},    // Player (DifficultyModifier = 0)
        {"Wizards/Celtic11.wzd", 1u, false, true},  // Enemy AI (DifficultyModifier = +100)
        {"Wizards/Celtic52.wzd", 0u, false, true},  // Allied AI (DifficultyModifier = -50)
    };
    return decodeInputs(loadRealmBattleInputs(installRoot, req));
  };

  const auto pInit = loadThreeWizardProfile(0u);
  const auto pApp = loadThreeWizardProfile(1u);
  const auto pWiz = loadThreeWizardProfile(3u);

  // 1. Installed chaos.cfg [DIFFICULTY] & [MANA_SYSTEM] decoded into Profile.
  require(pApp.pe32DifficultyTable.healthModify == std::array<std::int32_t, 4>{-5, 0, 25, 55},
          "chaos.cfg HealthModify parsed");
  require(pApp.pe32DifficultyTable.aiRandomness == std::array<std::int32_t, 4>{60, 15, 0, 0},
          "chaos.cfg AIRandomness parsed");
  require(pApp.pe32ManaSystemRules.manaGeneration == 20 &&
              pApp.pe32ManaSystemRules.lordBooster == 50 &&
              pApp.pe32ManaSystemRules.kingBooster == 100,
          "chaos.cfg [MANA_SYSTEM] parsed");
  require(pApp.pe32ManaSystemRules.spUpgradeLevels == std::array<std::int32_t, 5>{4, 8, 14, 20, 28},
          "chaos.cfg SPUpgradeLevel parsed");

  // 2. Installed .wzd DifficultyModifier values: 0 (player), +100 (enemy), -50 (ally).
  require(pApp.wizardDifficultyModifiers.size() == 3u, "3 wizard difficulty modifiers");
  require(pApp.wizardDifficultyModifiers[0] == 0, "_start.wzd DifficultyModifier == 0");
  require(pApp.wizardDifficultyModifiers[1] == 100, "Celtic11.wzd DifficultyModifier == +100");
  require(pApp.wizardDifficultyModifiers[2] == -50, "Celtic52.wzd DifficultyModifier == -50");

  // 3. Player wizard stats stay invariant across Initiate / Apprentice / Wizard.
  require(pInit.wizardPe32ScaledStats[0] == pApp.wizardPe32ScaledStats[0] &&
              pWiz.wizardPe32ScaledStats[0] == pApp.wizardPe32ScaledStats[0],
          "player wizard (DifficultyModifier=0) stats invariant across difficulties");

  // 4. Enemy (+100, Celtic11.wzd: HP=100, Mana=45, Control=4, MR=40, Int=30):
  //    exact PE32 C truncation toward zero across Initiate / Apprentice / Wizard.
  const auto &eBase = pApp.wizardPe32ScaledStats[1];
  const auto &eInit = pInit.wizardPe32ScaledStats[1];
  const auto &eWiz = pWiz.wizardPe32ScaledStats[1];
  require(eBase.health == 100 && eInit.health == 95 && eWiz.health == 155,
          "enemy +100 exact PE32 health (95 / 100 / 155)");
  require(eBase.mana == 45 && eInit.mana == 34 && eWiz.mana == 67,
          "enemy +100 exact PE32 mana (34 / 45 / 67)");
  require(eBase.controlLimit == 4 && eInit.controlLimit == 3 && eWiz.controlLimit == 4,
          "enemy +100 exact PE32 controlLimit trunc toward 0 (3 / 4 / 4)");
  require(eBase.magicResist == 40 && eInit.magicResist == 32 && eWiz.magicResist == 60,
          "enemy +100 exact PE32 magicResist (32 / 40 / 60)");
  require(eBase.intelligence == 30 && eInit.intelligence == 24 && eWiz.intelligence == 45,
          "enemy +100 exact PE32 intelligence (24 / 30 / 45)");
  require(pWiz.initial.world.creatures[1].ai.maximumHealth == 155u &&
              pWiz.initial.native.wizards->controllers[1].maximumMana == 67u &&
              pWiz.initial.native.wizards->controllers[1].spellbook.controlLimit == 4u &&
              pWiz.initial.native.wizards->controllers[1].spellbook.magicResistance == 60u &&
              pWiz.initial.native.wizards->controllers[1].spellbook.intelligence == 45u,
          "live enemy actor & controller reflect exact PE32 scaled stats");

  // 5. Ally (-50, Celtic52.wzd: HP=600, Mana=120, MR=40, Int=20):
  //    STRONGER on Initiate (+2% HP, +12% Mana, +10% MR/Int), WEAKER on Wizard (-27% HP, -25% Mana/MR/Int).
  const auto &aBase = pApp.wizardPe32ScaledStats[2];
  const auto &aInit = pInit.wizardPe32ScaledStats[2];
  const auto &aWiz = pWiz.wizardPe32ScaledStats[2];
  require(aBase.health == 600 && aInit.health == 612 && aWiz.health == 438,
          "ally -50 exact PE32 health (612 / 600 / 438)");
  require(aBase.mana == 120 && aInit.mana == 134 && aWiz.mana == 90,
          "ally -50 exact PE32 mana (134 / 120 / 90)");
  require(aBase.magicResist == 40 && aInit.magicResist == 44 && aWiz.magicResist == 30,
          "ally -50 exact PE32 magicResist (44 / 40 / 30)");
  require(aBase.intelligence == 20 && aInit.intelligence == 22 && aWiz.intelligence == 15,
          "ally -50 exact PE32 intelligence (22 / 20 / 15)");
  require(pWiz.initial.world.creatures[2].ai.maximumHealth == 438u &&
              pWiz.initial.native.wizards->controllers[2].maximumMana == 90u &&
              pWiz.initial.native.wizards->controllers[2].spellbook.magicResistance == 30u &&
              pWiz.initial.native.wizards->controllers[2].spellbook.intelligence == 15u,
          "live allied AI actor & controller reflect exact PE32 -50 scaled stats");

  // 6. Deterministic AIRandomness roll rates across 1000 ticks:
  //    Initiate ~60%, Apprentice ~15%, Adept == 0%, Wizard == 0%.
  unsigned initRand = 0, appRand = 0, adeptRand = 0, wizRand = 0;
  for (std::uint64_t t = 0; t < 1000u; ++t) {
    const auto roll = deterministicAiRollSeed(42u, t, 1u);
    if (mnm::game::pe32ShouldUseRandomAiDecision(roll, 0u, pApp.pe32DifficultyTable)) ++initRand;
    if (mnm::game::pe32ShouldUseRandomAiDecision(roll, 1u, pApp.pe32DifficultyTable)) ++appRand;
    if (mnm::game::pe32ShouldUseRandomAiDecision(roll, 2u, pApp.pe32DifficultyTable)) ++adeptRand;
    if (mnm::game::pe32ShouldUseRandomAiDecision(roll, 3u, pApp.pe32DifficultyTable)) ++wizRand;
  }
  require(initRand > 500u && initRand < 700u, "Initiate AIRandomness near 60%");
  require(appRand > 80u && appRand < 230u, "Apprentice AIRandomness near 15%");
  require(adeptRand == 0u && wizRand == 0u, "Adept & Wizard AIRandomness strictly 0%");
}

void testPe32BattleRulesWiringMissionRating(const std::filesystem::path &installRoot) {
  // 7. CampaignMissionSession maxRegionExperience() + unscaled pe32SpendableExperience() +
  //    pe32MissionRating() with difficulty-gated experience events.
  auto loadTwoWizardMissionProfile = [&](std::uint32_t diff) {
    RealmBattleRequest req;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = {10u};
    req.initialGuards = {{10u, 0u}, {10u, 1u}};
    req.poolCapacity = 8u;
    req.enableFullSpellbook = true;
    req.difficulty = diff;
    return decodeInputs(loadRealmBattleInputs(installRoot, req));
  };
  const auto mProfInit = loadTwoWizardMissionProfile(0u);
  const auto mProfWiz = loadTwoWizardMissionProfile(3u);

  ScenarioScript script;
  ScenarioEvent evAll;
  evAll.id = 1;
  evAll.type = ScenarioEventType::experience;
  evAll.experience.experienceCharacter = "Cornelius";
  evAll.experience.experiencePoints = 100;
  script.events.push_back(evAll);

  ScenarioEvent evHardOnly;
  evHardOnly.id = 2;
  evHardOnly.type = ScenarioEventType::experience;
  evHardOnly.minimumDifficulty = 2;
  evHardOnly.experience.experienceCharacter = "Cornelius";
  evHardOnly.experience.experiencePoints = 50;
  script.events.push_back(evHardOnly);

  ScenarioRunnerConfig rcfgInit;
  rcfgInit.difficulty = 0;
  auto mInit = CampaignMissionSession::create(
      mProfInit, 77u, ScenarioRunner(script, ScenarioAreaIndex{}, ScenarioDiplomacyState{}, rcfgInit));
  require(mInit.maxRegionExperience() == 100,
          "Initiate maxRegionExperience excludes minDifficulty=2 event");

  ScenarioRunnerConfig rcfgWiz;
  rcfgWiz.difficulty = 3;
  auto mWiz = CampaignMissionSession::create(
      mProfWiz, 77u, ScenarioRunner(script, ScenarioAreaIndex{}, ScenarioDiplomacyState{}, rcfgWiz));
  require(mWiz.maxRegionExperience() == 150,
          "Wizard maxRegionExperience includes both experience events");
  (void)mWiz.step();
  require(mWiz.pe32SpendableExperience() == 150,
          "PE32 spendable XP remains unscaled (150)");
  require(mWiz.exitActorThroughPortal("Cornelius"), "Cornelius exits through portal for victory");
  require(mWiz.outcome() == MissionOutcome::victory, "mission must reach victory");
  const auto rating = mWiz.pe32MissionRating();
  require(rating.ratingMax == 600 && rating.ratingEarned == 600 &&
              rating.evaluate().formattedLabel == "Rating: Wizard (100%)",
          "Wizard full-XP mission yields exact Rating: Wizard (100%)");
}

// ---------------------------------------------------------------------------
// 7. Live PE32 Scenario Trap execution (PoisonCharacter, Promotion LORD/KING
//    with wizard exclusion, Teleport 55, Direct Unsummon 60, and COLLAPSE doors)
// ---------------------------------------------------------------------------
void testPe32TrapsPoisonPromotionAndCollapseDoors(const std::filesystem::path &installRoot) {
  RealmBattleRequest req;
  req.realm = "Celtic/Forest";
  req.section = "CFsec01";
  req.summonRoster = {10u};
  req.initialGuards = {{10u, 0u}, {10u, 1u}};
  req.poolCapacity = 8u;
  req.enableFullSpellbook = true;
  const auto profile = decodeInputs(loadRealmBattleInputs(installRoot, req));

  ScenarioAreaIndex areas;
  areas.addArea("SpawnPad", {14, 14, 1}, {14, 14, 1});
  areas.addArea("TeleDest", {18, 16, 1}, {18, 16, 1});
  areas.addArea("ArenaCellDoor", {22, 18, 1}, {23, 18, 1});

  RealmScenarioRegion region;
  region.id = 1;
  region.armies.push_back({0, "Cornelius", 0, {ArmyRelation::self, ArmyRelation::enemy}});
  region.armies.push_back({1, "Camulos", 1, {ArmyRelation::enemy, ArmyRelation::self}});

  ScenarioScript script;
  // E1: Deploy non-wizard Redcap ("TrapGoblin") at SpawnPad.
  {
    ScenarioEvent ev;
    ev.id = 1;
    ev.type = ScenarioEventType::deployment;
    ev.deployment.deployedCharacter = "TrapGoblin";
    ev.deployment.deployedArmy = "Cornelius";
    ev.deployment.deploymentLocation = "SpawnPad";
    ev.deployment.creatureType = 10;
    script.events.push_back(ev);
  }
  // E2: Trap poisoning TrapGoblin (+18) and promoting it to KING.
  {
    ScenarioEvent ev;
    ev.id = 2;
    ev.type = ScenarioEventType::trap;
    ev.completeIds = {1};
    ev.trap.trapTarget = "CHARACTER";
    ev.trap.trapTargetCharacter = "TrapGoblin";
    ev.trap.poisonCharacter = 18;
    ev.deployment.promotion = "KING";
    script.events.push_back(ev);
  }
  // E3: Trap attempting to promote Cornelius (wizard) to KING -> must skip wizard!
  {
    ScenarioEvent ev;
    ev.id = 3;
    ev.type = ScenarioEventType::trap;
    ev.completeIds = {1};
    ev.trap.trapTarget = "CHARACTER";
    ev.trap.trapTargetCharacter = "Cornelius";
    ev.deployment.promotion = "KING";
    script.events.push_back(ev);
  }
  // E4: Teleport trap (spell 55) relocating TrapGoblin to TeleDest on tick 2.
  {
    ScenarioEvent ev;
    ev.id = 4;
    ev.type = ScenarioEventType::trap;
    ev.timeElapsed = 2;
    ev.completeIds = {2};
    ev.trap.trapTarget = "CHARACTER";
    ev.trap.trapTargetCharacter = "TrapGoblin";
    ev.trap.sourceLocation = "TeleDest";
    ev.trap.trapSpell = 55;
    script.events.push_back(ev);
  }
  // E5: Direct Unsummon trap (spell 60) removing TrapGoblin on tick 3.
  {
    ScenarioEvent ev;
    ev.id = 5;
    ev.type = ScenarioEventType::trap;
    ev.timeElapsed = 3;
    ev.completeIds = {4};
    ev.trap.trapTarget = "CHARACTER";
    ev.trap.trapTargetCharacter = "TrapGoblin";
    ev.trap.trapSpell = 60;
    script.events.push_back(ev);
  }
  // E6: Greek-style COLLAPSE trap opening ArenaCellDoor on tick 2.
  {
    ScenarioEvent ev;
    ev.id = 6;
    ev.type = ScenarioEventType::trap;
    ev.timeElapsed = 2;
    ev.comment = "Collapse door into arena cell";
    ev.trap.trapTargetLocation = "ArenaCellDoor";
    ev.trap.terrainEvent = "COLLAPSE";
    script.events.push_back(ev);
  }

  ScenarioRunnerConfig rcfg;
  rcfg.difficulty = 1;
  rcfg.autoCompleteDialogue = true;
  CampaignMissionConfig mcfg;
  mcfg.playerName = "Cornelius";
  mcfg.playerArmy = "Cornelius";
  mcfg.rivalName = "Camulos";
  mcfg.rivalArmy = "Camulos";
  mcfg.startEnemyWizardDormant = true;

  auto mission = CampaignMissionSession::create(
      profile, 91u,
      ScenarioRunner(script, areas, ScenarioDiplomacyState::fromRegion(region), rcfg),
      mcfg);
  require(mission.registerScriptDoors(script, areas, 0u, true) == 1u,
          "COLLAPSE door trap must register in CampaignMissionSession");

  // Tick 1: deploys TrapGoblin, applies PoisonCharacter (+18) and KING promotion (skips Cornelius).
  (void)mission.step();
  const auto *goblin = mission.findActor("TrapGoblin");
  require(goblin != nullptr, "TrapGoblin must be deployed on tick 1");
  const auto &c1 = mission.continuation();
  require(c1.maintenance.at(goblin->slot).status8d5 >= 18u,
          "TRAP PoisonCharacter must populate creature status8d5");
  require(pe32CreatureRank(c1, profile, {goblin->slot, c1.generations.at(goblin->slot)}) == 2u,
          "TRAP Promotion=KING must promote non-wizard creature to King (rank 2)");
  require(pe32CreatureRank(c1, profile, {0u, c1.generations.at(0)}) == 0u,
          "TRAP Promotion=KING must skip wizard archetype");

  // Tick 2: Teleport trap (55) moves TrapGoblin & COLLAPSE trap destroys ArenaCellDoor.
  const auto beforeTele = c1.world.creatures.at(goblin->slot).ai.position;
  (void)mission.step();
  const auto &c2 = mission.continuation();
  const auto afterTele = c2.world.creatures.at(goblin->slot).ai.position;
  require(afterTele.x != beforeTele.x || afterTele.y != beforeTele.y,
          "TRAP spell 55 (Teleport) must relocate target actor");
  const auto *cellDoor = mission.doors().findDoorByLocation("ArenaCellDoor");
  require(cellDoor && cellDoor->state == DoorState::destroyed,
          "COLLAPSE trap must destroy registered ArenaCellDoor");

  // Tick 3: Direct Unsummon trap (60) unsummons TrapGoblin cleanly.
  (void)mission.step();
  const auto &c3 = mission.continuation();
  require(!c3.world.creatures.at(goblin->slot).ai.active &&
              c3.world.creatures.at(goblin->slot).ai.health == 0,
          "TRAP spell 60 (Direct Unsummon) must deactivate target creature");
}

void testPe32WorldTickOrderInvariants(const std::filesystem::path &installRoot) {
  RealmBattleRequest req;
  req.realm = "Celtic/Forest";
  req.section = "CFsec01";
  req.summonRoster = {10u};
  req.initialGuards = {};
  req.poolCapacity = 8u;
  req.startingMana = 120u;
  req.humanPlayer = true;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = false;
  const Profile battleProfile = decodeInputs(loadRealmBattleInputs(installRoot, req));

  RealmScenarioRegion region;
  region.id = 1;
  region.armies.push_back({0, "Cornelius", 0, {ArmyRelation::self, ArmyRelation::enemy}});
  region.armies.push_back({1, "Camulos", 2, {ArmyRelation::enemy, ArmyRelation::self}});

  ScenarioScript script;
  // Event 1: triggers on same-tick discovery of Camulos (requires Phase 23 FOW before Phase 24 EVT).
  ScenarioEvent evSight;
  evSight.id = 1;
  evSight.type = ScenarioEventType::dialogue;
  evSight.conditions.characterDiscovered = "Camulos";
  evSight.dialogue.speakingCharacter = "Cornelius";
  evSight.dialogue.speech = "Enemy spotted on same tick!";
  script.events.push_back(evSight);

  // Event 2: fires after Event 1 completes on the next non-paused tick.
  ScenarioEvent evAfterPause;
  evAfterPause.id = 2;
  evAfterPause.type = ScenarioEventType::experience;
  evAfterPause.completeIds = {1};
  evAfterPause.experience.experienceCharacter = "Cornelius";
  evAfterPause.experience.experiencePoints = 25;
  script.events.push_back(evAfterPause);

  ScenarioRunnerConfig rcfg;
  rcfg.difficulty = 1;
  rcfg.autoCompleteDialogue = false;

  CampaignMissionConfig cfg;
  cfg.playerName = "Cornelius";
  cfg.playerArmy = "Cornelius";
  cfg.rivalName = "Camulos";
  cfg.rivalArmy = "Camulos";
  cfg.startEnemyWizardDormant = false;
  cfg.pauseSimulationOnDialogue = true;

  auto mission = CampaignMissionSession::create(
      battleProfile, 88u,
      ScenarioRunner(script, ScenarioAreaIndex{}, ScenarioDiplomacyState::fromRegion(region), rcfg),
      cfg);

  // Place Cornelius adjacent to Camulos so Cornelius has immediate line of sight.
  const auto enemyPos = mission.findActor("Camulos")->lastScriptPosition;
  require(mission.relocateActor("Cornelius", {enemyPos.x + 1, enemyPos.y, enemyPos.z}),
          "relocate Cornelius adjacent to Camulos");

  // Tick 1: Chaos.exe 0x0046bb89 runs CreatureManager::UpdateVisibility (0x0052b540)
  // AFTER Phase 24 EVT Script VM (0x0046b90b), so slot 0 (Cornelius) scans on tick 1
  // post-EVT (phase 0) and marks Camulos visible for tick 2's EVT evaluation.
  const auto rep1 = mission.step();
  require(rep1.simulationTick == 1u && rep1.scenarioTick == 1u &&
              !rep1.pausedForDialogue,
          "tick 1 advanced before post-EVT 0x0046bb89 visibility scan");
  const auto rep2 = mission.step();
  require(rep2.simulationTick == 2u && rep2.scenarioTick == 2u,
          "tick 2 advanced simulation and scenario clocks together");
  require(rep2.pausedForDialogue && rep2.pendingDialogueEventId == 1,
          "post-EVT 0x0046bb89 visibility triggers sight dialogue on tick 2");

  // Pause/freeze invariant: stepping while paused for dialogue must not advance ticks or EVT VM.
  const auto repPaused = mission.step();
  require(repPaused.pausedForDialogue && repPaused.simulationTick == 2u &&
              repPaused.scenarioTick == 2u && !mission.runner().isCompleted(2),
          "dialogue pause freezes simulation tick and EVT VM");

  // Acknowledge dialogue -> Event 1 completes and tick 3 resumes cleanly to fire Event 2.
  require(mission.acknowledgeDialogue(1) && mission.runner().isCompleted(1),
          "acknowledge sight dialogue completes Event 1");
  const auto rep3 = mission.step();
  require(rep3.simulationTick == 3u && rep3.scenarioTick == 3u &&
              mission.runner().isCompleted(2) && mission.totalExperience() == 25,
          "post-pause tick 3 resumed and triggered follow-up event");
}

void testOriginalMidBattleSavCheckpointImport(const std::filesystem::path &installRoot) {
  namespace assets = mnm::assets;
  assets::SavedCampaignProgress camp;
  camp.realmName = "Celtic";
  camp.difficulty = 1;
  camp.playerWizard.name = "Cornelius";
  camp.playerWizard.maxHealth = 200;
  camp.playerWizard.maxMana = 50;
  camp.playerWizard.controlLimit = 15;
  camp.playerWizard.talismanCounts = {1, 1, 1};
  camp.playerWizard.ingredients = {1, 3, 4};
  camp.playerWizard.unlockedSpells = {1, 14, 71};
  camp.hasActiveBattle = true;
  camp.activeBattleMapPath = "Realms\\Celtic\\Forest";
  camp.activeBattleRegionId = 1u;
  camp.activeBattlePrngSeed = 43309901u;
  camp.scriptState.populated = true;
  camp.scriptState.characters = {
      {0u, "Redcap1_1", 1, 1},
      {2u, "Redcap2_1", 1, 2},
      {5u, "Cornelius", 1, 0},
  };
  camp.scriptState.activeFlags = {4u, 19u};
  camp.scriptState.completedRegionFlags = {0u};

  assets::SavedWorld world;
  world.mapPath = "Realms\\Celtic\\Forest";
  world.stateSlots = {
      {0u, true, "Cornelius", 0},
      {1u, false, "Camulos", 1},
      {2u, false, "Wandering", 3},
  };
  assets::SavedWorldCreature wiz;
  wiz.creatureId = 0;
  wiz.speciesId = 0;
  wiz.animationFile = "creatures\\wizard1.ani";
  wiz.tileX = 10;
  wiz.tileY = 71;
  wiz.tileZ = 4;
  wiz.facing = 144;
  wiz.health = 151;
  wiz.maxHealth = 200;
  wiz.manaFp8 = 12800;
  wiz.maxMana = 50;
  wiz.owner = 0;
  world.creatures.push_back(wiz);

  assets::SavedWorldCreature r1;
  r1.creatureId = 1;
  r1.speciesId = 10; // Redcap
  r1.tileX = 7;
  r1.tileY = 67;
  r1.tileZ = 4;
  r1.facing = 72;
  r1.health = 33; // Wounded!
  r1.owner = 2;
  world.creatures.push_back(r1);

  assets::SavedWorldCreature r2;
  r2.creatureId = 2;
  r2.speciesId = 10; // Redcap
  r2.tileX = 31;
  r2.tileY = 52;
  r2.tileZ = 4;
  r2.facing = 96;
  r2.health = 110;
  r2.owner = 2;
  world.creatures.push_back(r2);

  assets::SavedWorldCreature deadUnit;
  deadUnit.creatureId = 4;
  deadUnit.speciesId = 11;
  deadUnit.tileX = 8;
  deadUnit.tileY = 68;
  deadUnit.tileZ = 4;
  deadUnit.health = 0; // Corpse: must not be resurrected
  deadUnit.owner = 2;
  world.creatures.push_back(deadUnit);

  InstalledMissionLoadOptions opts;
  opts.autoCompleteDialogue = true;
  opts.stitchFullRegion = true;
  opts.loadCampaignWizardProfiles = true;

  CampaignMissionSession::OriginalBattleImportReport report;
  const Bytes cpBytes =
      importOriginalBattleCheckpoint(installRoot, camp, world, opts, &report);
  require(cpBytes.size() > 16u &&
              std::string_view(reinterpret_cast<const char *>(cpBytes.data()), 8) == "MNMMIS01",
          "importOriginalBattleCheckpoint must emit valid MNMMIS01 payload");
  require(report.realm == "Celtic" && report.regionId == 1 &&
              report.restoredWizards == 1u && report.restoredCreatures == 2u &&
              report.skippedDeadCreatures == 1u && report.restoredFlags == 2u &&
              report.restoredCompletedRegions == 1u &&
              report.playerHealth == 151 && report.playerMaxHealth == 200 &&
              report.playerManaFp8 == 12800 && report.playerMaxMana == 50,
          "importOriginalBattleCheckpoint report must match PE32 mid-battle state");

  // Cold-resume the generated MNMMIS01 checkpoint and verify actors, wounded HP, flags, and stepping.
  const auto cp = decodeMissionCheckpoint(cpBytes);
  auto loaded = loadInstalledCampaignMission(installRoot, opts);
  if (!cp.simulationState.campaign.empty() && loaded.profile.bytes != cp.simulationState.campaign)
    loaded.profile = decodeInputs(cp.simulationState.campaign);
  auto resumed = loaded.resume(cpBytes);
  require(resumed.runner().hasFlag(4) && resumed.runner().hasFlag(19),
          "resumed mid-battle checkpoint must preserve ScriptState EVT flags");
  const auto *cornelius = resumed.findActor("Cornelius");
  const auto *redcap1 = resumed.findActor("Redcap1_1");
  const auto *redcap2 = resumed.findActor("Redcap2_1");
  require(cornelius != nullptr && redcap1 != nullptr && redcap2 != nullptr,
          "resumed mid-battle checkpoint must bind Cornelius, Redcap1_1, and Redcap2_1");
  const auto &cont = resumed.continuation();
  require(cont.world.creatures.at(cornelius->slot).ai.health == 151u &&
              cont.world.creatures.at(cornelius->slot).ai.maximumHealth == 200u,
          "resumed Cornelius HP/maxHP must match PE32 save (151/200)");
  require(cont.native.wizards && cont.native.wizards->admission.resource.at(0) == 12800u,
          "resumed Cornelius manaFp8 must match PE32 save (12800)");
  require(cont.world.creatures.at(redcap1->slot).ai.health == 33u,
          "resumed Redcap1_1 wounded HP must match PE32 save (33)");
  require(cont.world.creatures.at(redcap2->slot).ai.health ==
              std::min(110u, cont.world.creatures.at(redcap2->slot).ai.maximumHealth),
          "resumed Redcap2_1 HP must match PE32 save clamped to species maxHP");

  for (int t = 0; t < 10; ++t)
    (void)resumed.step();
  require(resumed.session().tick() == 10u,
          "resumed mid-battle checkpoint must step cleanly for 10 ticks");
}

void testCampaignNoPassiveManaRegen(const std::filesystem::path &installRoot) {
  for (const std::int32_t regionId : {1, 9}) {
    InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = regionId;
    opts.difficulty = 1;
    opts.autoCompleteDialogue = true;
    opts.startingMana = 20u; // Below wizard maxMana so any passive regen would be visible.
    auto loaded = loadInstalledCampaignMission(installRoot, opts);
    require(loaded.profile.powerPointsOnly,
            "campaign mission must enforce powerPointsOnly mana economy");
    require(loaded.profile.initial.native.wizards &&
                !loaded.profile.initial.native.wizards->controllers.empty() &&
                !loaded.profile.initial.native.wizards->controllers[0].producing,
            "campaign player wizard must not self-produce passive mana");

    // Start session and ensure player is not standing on any Place of Power.
    auto session = loaded.start(41u);
    const auto sites = realmPowerSites(session.continuation(), loaded.profile);
    bool playerOnPop = false;
    for (const auto &site : sites) {
      if (site.player >= 0)
        playerOnPop = true;
    }
    require(!playerOnPop, "test assumes Cornelius does not spawn directly on a Place of Power");

    const unsigned manaBefore =
        session.continuation().native.wizards->admission.resource.at(0);
    const unsigned maxManaFp8 =
        session.continuation().native.wizards->controllers.at(0).maximumMana * 256u;
    require(manaBefore < maxManaFp8,
            "campaign no-passive-regen test requires starting mana below maxMana");

    for (int t = 0; t < 65; ++t)
      (void)session.step();
    const auto &wsAfter = *session.continuation().native.wizards;
    const unsigned manaAfter = wsAfter.admission.resource.at(0);
    // Exact Chaos.exe 0x0050796e: background skirmish kills by player units may
    // grant killer-credit creature-death mana refunds, so verify no excess
    // passive mana regen occurs on top of recorded death refunds, AND verify
    // strictly zero mana gain when Cornelius is isolated off a Place of Power.
    require(manaAfter <= manaBefore + wsAfter.economy.manaRefundedFixed,
            "campaign mission wizard must not passively regenerate mana off a Place of Power");

    {
      auto offPopProf = loaded.profile;
      offPopProf.initial.native.wizards->admission.resource.at(0) = 20u * 256u;
      for (std::size_t i = 1; i < offPopProf.initial.world.creatures.size(); ++i)
        offPopProf.initial.world.creatures[i].ai.active = false;
      mnm::command_session::updateNativeWorldPlannerSources(offPopProf.initial);
      auto liveOffPop = createLive(offPopProf, 41u);
      const unsigned offPopBefore =
          liveOffPop.continuation().native.wizards->admission.resource.at(0);
      for (int t = 0; t < 65; ++t)
        liveOffPop.step();
      require(liveOffPop.continuation().native.wizards->admission.resource.at(0) == offPopBefore,
              "isolated campaign wizard off a Place of Power must have strictly zero passive mana regen");
    }

    // Positive control on Celtic Region 1: placing Cornelius onto a Place of Power
    // must regenerate +256 fp8 (+1 mana) on exact Chaos.exe 0x00509fb0 cadence
    // (powerDeadline = 1 + ManaRecoveryDelay(30) = 31 -> strict g_gameTick > 31 fires on tick 32).
    if (regionId == 1 && !sites.empty()) {
      auto popProf = loaded.profile;
      popProf.initial.native.wizards->admission.resource.at(0) = 20u * 256u;
      const auto popPos = sites.front().position;
      popProf.initial.world.creatures.at(0).ai.position = popPos;
      popProf.initial.world.creatures.at(0).finePosition = {
          popPos.x * 32, popPos.y * 32, popPos.z * 16};
      // Isolate Cornelius on the PoP so background skirmish creature deaths do not trigger
      // PE32 creature-death mana refunds before tick 32.
      for (std::size_t i = 1; i < popProf.initial.world.creatures.size(); ++i)
        popProf.initial.world.creatures[i].ai.active = false;
      mnm::command_session::updateNativeWorldPlannerSources(popProf.initial);
      auto livePop = createLive(popProf, 43u);
      const unsigned popBefore = livePop.continuation().native.wizards->admission.resource.at(0);
      livePop.step(); // tick 1: no per-frame smooth regen
      require(livePop.continuation().native.wizards->admission.resource.at(0) == popBefore,
              "Place of Power must pulse on ManaRecoveryDelay ticks, not add smooth +8 fp8/frame");
      for (int t = 1; t < 31; ++t)
        livePop.step();
      require(livePop.continuation().native.wizards->admission.resource.at(0) == popBefore,
              "Place of Power must not fire before tick 32 (g_gameTick > 31)");
      livePop.step(); // tick 32
      require(livePop.continuation().native.wizards->admission.resource.at(0) == popBefore + 256u,
              "occupying a Place of Power in campaign must grant +256 fp8 on tick 32");

      // Also confirm non-powerPointsOnly sandbox mode has no bogus +8 fp8/frame step on tick 1.
      auto nonPopProf = loaded.profile;
      nonPopProf.powerPointsOnly = false;
      nonPopProf.initial.native.wizards->controllers.at(0).producing = true;
      nonPopProf.initial.native.wizards->admission.resource.at(0) = 20u * 256u;
      for (std::size_t i = 1; i < nonPopProf.initial.world.creatures.size(); ++i)
        nonPopProf.initial.world.creatures[i].ai.active = false;
      mnm::command_session::updateNativeWorldPlannerSources(nonPopProf.initial);
      auto liveNonPop = createLive(nonPopProf, 47u);
      const unsigned nonPopBefore =
          liveNonPop.continuation().native.wizards->admission.resource.at(0);
      liveNonPop.step();
      require(liveNonPop.continuation().native.wizards->admission.resource.at(0) == nonPopBefore,
              "non-powerPointsOnly mode must not add bogus +8 fp8/frame smooth passive mana regen");
      for (int t = 1; t < 32; ++t)
        liveNonPop.step();
      require(liveNonPop.continuation().native.wizards->admission.resource.at(0) ==
                  nonPopBefore + 256u,
              "non-powerPointsOnly producing wizard should pulse +256 fp8 at tick 32");
    }
  }
}

void testBallisticCreatureProjectilesAndColdResume(const std::filesystem::path &installRoot) {
  namespace cs = mnm::command_session;

  auto runSpeciesThrow = [&](unsigned attackerSpecies, unsigned defenderSpecies,
                             unsigned expectedSpell, unsigned expectedType,
                             bool testMissedRockGrounding) {
    auto bytes = loadSpeciesSkirmishInputs(
        installRoot, {0, 0, 14, 14}, {{attackerSpecies, 0}, {defenderSpecies, 1}});
    auto profile = decodeInputs(bytes);
    auto &c = profile.initial;
    cs::NativeCreatureGeometry geom(c, profile.native);
    const auto stands0 = geom.initialStands(0);
    bool placed = false;
    for (const auto &p0 : stands0) {
      if (p0.x < 2 || p0.x > 6 || p0.y < 2 || p0.y > 10)
        continue;
      const cs::model::Cell p1{p0.x + 4, p0.y, p0.z};
      if (p1.x >= 12)
        continue;
      auto &a0 = c.world.creatures[0];
      auto &a1 = c.world.creatures[1];
      geom.reserve(a0, a0.ai.position, false);
      geom.reserve(a1, a1.ai.position, false);
      if (geom.legal(a0, p0) && geom.ground(a0, p0) &&
          geom.legal(a1, p1) && geom.ground(a1, p1)) {
        a0.ai.position = a0.destination = a0.ai.home = p0;
        a1.ai.position = a1.destination = a1.ai.home = p1;
        c.execution[0].roamHome = p0;
        c.execution[1].roamHome = p1;
        geom.snap(a0, p0);
        geom.snap(a1, p1);
        geom.reserve(a0, p0, true);
        geom.reserve(a1, p1, true);
        if (hasClearProjectileShot(c, profile, 0, 1, expectedSpell)) {
          placed = true;
          break;
        }
        geom.reserve(a0, p0, false);
        geom.reserve(a1, p1, false);
      } else {
        geom.reserve(a0, a0.ai.position, true);
        geom.reserve(a1, a1.ai.position, true);
      }
    }
    require(placed, "failed to place ranged attacker and target with clear ballistic shot");
    c.world.ownerEligible[1] = false;
    cs::prepareNativeContinuation(c, profile.native);

    auto live = createLive(profile, 17);
    live.command({{0, live.continuation().generations[0]},
                  CreatureOrderKind::attack,
                  {},
                  Handle{1, live.continuation().generations[1]}});
    live.command({{1, live.continuation().generations[1]},
                  CreatureOrderKind::clear,
                  {},
                  {}});

    bool sawProjectile = false;
    bool coldResumeVerified = false;
    int originX = 0, originY = 0, originZ = 0;
    int maxZ = -1;
    int minZAfterPeak = 100000;
    float launchVz = 0.0f;
    unsigned trackedGen = 0u;
    unsigned flightTicksObserved = 0u;
    int finalX = 0, finalY = 0;
    bool landedOrRetired = false;

    for (unsigned t = 0; t < 240; ++t) {
      live.step();
      const auto &cur = live.continuation();
      bool stillActive = false;
      for (const auto &pr : cur.native.projectiles) {
        if (!pr.active || pr.spell != expectedSpell)
          continue;
        require(pr.placement.type == expectedType,
                "creature projectile must use authentic PE32 effect type (4=DIRECTTHROW, 5=INDIRECTTHROW)");
        if (!sawProjectile) {
          sawProjectile = true;
          trackedGen = pr.generation;
          originX = int(pr.placement.parameters[13]);
          originY = int(pr.placement.parameters[14]);
          originZ = int(pr.placement.parameters[15]);
          std::memcpy(&launchVz, &pr.placement.parameters[18], sizeof(launchVz));
          maxZ = int(pr.placement.units[2]);
          // Mid-flight CMD1 v33 cold resume must step bit-identically.
          const auto saved = encodeSnapshot(live.exportState());
          auto decoded = decodeSnapshot(saved);
          auto coldProfile = decodeInputs(decoded.campaign);
          auto coldLive = cs::LiveSession::fromState(decoded, runtime(coldProfile));
          auto checkLive = cs::LiveSession::fromState(live.exportState(), runtime(profile));
          for (unsigned k = 0; k < 4; ++k) {
            checkLive.step();
            coldLive.step();
          }
          require(encodeSnapshot(checkLive.exportState()) ==
                      encodeSnapshot(coldLive.exportState()),
                  "ballistic creature projectile mid-flight cold resume diverged");
          coldResumeVerified = true;

          if (testMissedRockGrounding) {
            // Order target to sidestep so the rock misses and must arc down into terrain.
            const auto &def = cur.world.creatures[1].ai.position;
            live.command({{1, cur.generations[1]},
                          CreatureOrderKind::move,
                          {def.x, std::max(1, def.y - 2), def.z},
                          {}});
          }
        }
        if (pr.generation == trackedGen) {
          stillActive = true;
          ++flightTicksObserved;
          const int curZ = int(pr.placement.units[2]);
          if (curZ > maxZ)
            maxZ = curZ;
          else if (maxZ > originZ && curZ < minZAfterPeak)
            minZAfterPeak = curZ;
          finalX = int(pr.placement.units[0]);
          finalY = int(pr.placement.units[1]);
        }
      }
      if (sawProjectile && !stillActive) {
        landedOrRetired = true;
        break;
      }
    }
    require(sawProjectile, "ranged attacker did not fire ballistic projectile");
    require(coldResumeVerified, "mid-flight ballistic cold resume was not exercised");
    require(landedOrRetired, "ballistic projectile never terminated within 240 ticks");
    if (expectedSpell == 94u) {
      require(launchVz > 0.0f && maxZ > originZ,
              "Redcap Stone (SPELL_94) must launch upward in a parabolic arc");
      const double distTiles = std::hypot(double(finalX - originX), double(finalY - originY)) / 32.0;
      require(distTiles <= 7.5 && flightTicksObserved <= 30u,
              "Redcap Stone (SPELL_94) must ground/expire within range instead of flying off-screen");
    }
  };

  runSpeciesThrow(10u, 21u, 94u, 5u, true);  // Redcap Stone (INDIRECTTHROW)
  runSpeciesThrow(3u, 21u, 93u, 4u, false);  // Elf Arrow (DIRECTTHROW)
}

void testAuthenticCampaignManaFireballAndCombatParity(const std::filesystem::path &installRoot) {
  // 1. Default Celtic Region 1 Initiate mission: 50 starting/max mana, 17-mana Zombie,
  //    and single Redcap2_1 (15 HP from EVENT_24 reusing EVENT_5 slot, no duplicate!).
  {
    InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 1;
    opts.difficulty = 0; // Initiate
    opts.seed = 41u;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = true;
    const auto loaded = loadInstalledCampaignMission(installRoot, opts);
    auto mission = loaded.start(opts.seed);
    (void)mission.step();

    const auto &c = mission.continuation();
    const auto &ws = *c.native.wizards;
    require(ws.controllers[0].maximumMana == 50u &&
                ws.admission.resource[0] == 50u * 256u,
            "new campaign Cornelius must start with 50/50 mana matching _start.wzd");
    require(c.world.creatures[0].ai.maximumHealth == 200u &&
                c.world.creatures[0].ai.health == 200u,
            "new campaign Cornelius must start with 200/200 HP matching _start.wzd");
    require(ws.admission.spells[14].cost == 17u,
            "Zombie (SPELL_14) must cost 17 mana from spells.cfg");

    // Count active bridge Redcaps (type 10 excluding Redcap1_1 at CF50).
    const auto *rc1 = mission.findActor("Redcap1_1");
    const auto *rc2 = mission.findActor("Redcap2_1");
    require(rc2 != nullptr, "Redcap2_1 must be deployed on Celtic Region 1 Initiate");
    require(c.world.creatures[rc2->slot].ai.health == 16u,
            "Initiate EVENT_24 (InitialHealth=15%) must scale Redcap2_1 HP to (110*15)/100 = 16");
    unsigned activeRedcaps = 0u;
    for (const auto &a : c.world.creatures) {
      if (a.ai.active && a.ai.health > 0u && a.ai.type == 10u)
        ++activeRedcaps;
    }
    const unsigned expectedRedcaps = (rc1 && c.world.creatures[rc1->slot].ai.active &&
                                      c.world.creatures[rc1->slot].ai.health > 0u)
                                         ? 2u
                                         : 1u;
    require(activeRedcaps == expectedRedcaps,
            "Initiate EVENT_5 + EVENT_24 must not spawn a duplicate bridge Redcap");
  }

  // 2. Fireball (SPELL_71) deals exact 20 damage with zero infinite burn DOT,
  //    and Magic Sphere (SPELL_73, DoMRCheck=FALSE) deals full 20 damage without linear MR reduction.
  {
    RealmBattleRequest req;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = {10u};
    req.initialGuards = {{10u, 0u}, {10u, 1u}};
    req.poolCapacity = 8u;
    req.startingMana = 100u;
    req.powerPointsOnly = true;
    req.enableFullSpellbook = true;
    req.extraSpells = {71u, 73u};
    req.humanPlayer = true;
    const auto profile = decodeInputs(loadRealmBattleInputs(installRoot, req));
    auto live = createLive(profile, 83u);

    // Position enemy Redcap (3, HP=110, MR=9) at ally guard slot 2's legal grounded spawn near player wizard (0).
    live.mutate([&](cs::Continuation &c) {
      cs::NativeCreatureGeometry geom(c, profile.native);
      const auto legalNearPos = c.world.creatures[2].ai.position;
      geom.reserve(c.world.creatures[1], c.world.creatures[1].ai.position, false);
      c.world.creatures[1].ai.active = false;
      c.world.creatures[1].ai.health = 0;
      geom.reserve(c.world.creatures[2], c.world.creatures[2].ai.position, false);
      c.world.creatures[2].ai.active = false;
      c.world.creatures[2].ai.health = 0;
      auto &tgt = c.world.creatures[3];
      geom.reserve(tgt, tgt.ai.position, false);
      tgt.ai.position = legalNearPos;
      tgt.ai.home = tgt.destination = tgt.chosenDestination = legalNearPos;
      geom.snap(tgt, legalNearPos);
      geom.reserve(tgt, legalNearPos, true);
      tgt.ai.health = tgt.ai.maximumHealth = 110u;
      tgt.ai.visible.fill(30);
      c.native.wizards->controllers[0].learned[71] = true;
      c.native.wizards->controllers[0].learned[73] = true;
    });

    const auto &c0 = live.continuation();
    CreatureIntent fbIntent;
    fbIntent.actor = {0u, c0.generations[0]};
    fbIntent.kind = CreatureOrderKind::cast;
    fbIntent.position = {c0.world.creatures[3].ai.position.x,
                         c0.world.creatures[3].ai.position.y,
                         c0.world.creatures[3].ai.position.z};
    fbIntent.target = Handle{3u, c0.generations[3]};
    fbIntent.spell = 71u;
    live.command(fbIntent);
    bool hitFireball = false;
    for (int t = 0; t < 40; ++t) {
      live.step();
      if (live.continuation().world.creatures[3].ai.health < 110u) {
        hitFireball = true;
        break;
      }
    }
    require(hitFireball, "Fireball (SPELL_71) must hit target Redcap");
    const unsigned hpAfterFireball = live.continuation().world.creatures[3].ai.health;
    require(hpAfterFireball == 90u,
            ("Fireball must deal exact 20 damage (110 -> 90), got " +
             std::to_string(hpAfterFireball)).c_str());
    require(live.continuation().maintenance[3].status78c == 0u &&
                live.continuation().maintenance[3].status744 == 0u,
            "Fireball must not arm infinite status78c or burn DOT");
    // Move Redcap away from Cornelius and step 45 ticks to verify zero lingering bleed DOT.
    live.mutate([](cs::Continuation &c) {
      auto &tgt = c.world.creatures[3];
      tgt.ai.target = -1;
      tgt.ai.behavior = 0;
      tgt.ai.motion = false;
    });
    for (int t = 0; t < 45; ++t) {
      live.step();
      // Ensure Redcap does not engage wizard 0 in melee during burn-absence verification.
      live.mutate([](cs::Continuation &c) {
        c.world.creatures[0].ai.target = -1;
        c.world.creatures[3].ai.target = -1;
      });
    }
    require(live.continuation().world.creatures[3].ai.health == 90u,
            "Target hit by Fireball must not keep bleeding HP after impact");

    // Now cast Magic Sphere (SPELL_73, Damage=20, DoMRCheck=FALSE): must deal full 20 (90 -> 70).
    const auto &c1 = live.continuation();
    CreatureIntent msIntent;
    msIntent.actor = {0u, c1.generations[0]};
    msIntent.kind = CreatureOrderKind::cast;
    msIntent.position = {c1.world.creatures[3].ai.position.x,
                         c1.world.creatures[3].ai.position.y,
                         c1.world.creatures[3].ai.position.z};
    msIntent.target = Handle{3u, c1.generations[3]};
    msIntent.spell = 73u;
    live.command(msIntent);
    bool hitSphere = false;
    for (int t = 0; t < 50; ++t) {
      live.step();
      if (live.continuation().world.creatures[3].ai.health < 90u) {
        hitSphere = true;
        break;
      }
    }
    require(hitSphere && live.continuation().world.creatures[3].ai.health == 70u,
            "Magic Sphere (SPELL_73) must deal exact 20 damage without linear MR reduction (90 -> 70)");
  }

  // 3. Enemy combat damage under PE32 originalRules must NOT be scaled by legacy enemyDamagePct
  //    (Initiate difficulty=0 vs Wizard difficulty=3 with same seed must deal identical melee damage).
  {
    auto runEnemyMeleeAtDifficulty = [&](std::uint32_t diff) -> unsigned {
      RealmBattleRequest req;
      req.realm = "Celtic/Forest";
      req.section = "CFsec01";
      req.summonRoster = {10u};
      req.initialGuards = {{10u, 0u}, {10u, 1u}};
      req.poolCapacity = 8u;
      req.startingMana = 50u;
      req.powerPointsOnly = true;
      req.enableFullSpellbook = true;
      req.humanPlayer = true;
      req.difficulty = diff;
      const auto prof = decodeInputs(loadRealmBattleInputs(installRoot, req));
      auto live = createLive(prof, 99u);
      live.mutate([&](cs::Continuation &c) {
        cs::NativeCreatureGeometry geom(c, prof.native);
        const auto allyPos = c.world.creatures[2].ai.position;
        geom.reserve(c.world.creatures[1], c.world.creatures[1].ai.position, false);
        c.world.creatures[1].ai.active = false;
        c.world.creatures[1].ai.health = 0;
        auto &ally = c.world.creatures[2];
        auto &enemy = c.world.creatures[3];
        ally.ai.health = ally.ai.maximumHealth = 110u;
        // Place enemy adjacent to ally on a legal grounded cell (allowing +/-1 slope step).
        cs::model::Cell adjPos = allyPos;
        for (int dz : {0, -1, 1}) {
          for (int dy = -1; dy <= 1 && (adjPos == allyPos); ++dy) {
            for (int dx = -1; dx <= 1 && (adjPos == allyPos); ++dx) {
              if (dx == 0 && dy == 0)
                continue;
              const cs::model::Cell cand{allyPos.x + dx, allyPos.y + dy, allyPos.z + dz};
              if (cand.z < 1 || cand.z >= c.world.dimensions.z - 1)
                continue;
              if (geom.legal(enemy, cand) && geom.ground(enemy, cand)) {
                adjPos = cand;
              }
            }
          }
          if (!(adjPos == allyPos))
            break;
        }
        geom.reserve(enemy, enemy.ai.position, false);
        enemy.ai.position = adjPos;
        enemy.ai.home = enemy.destination = enemy.chosenDestination = adjPos;
        geom.snap(enemy, adjPos);
        geom.reserve(enemy, adjPos, true);
        enemy.ai.health = enemy.ai.maximumHealth = 110u;
        ally.ai.visible.fill(30);
        enemy.ai.visible.fill(30);
        enemy.ai.target = 2;
      });
      for (int t = 0; t < 120; ++t) {
        live.step();
        const unsigned hp = live.continuation().world.creatures[2].ai.health;
        if (hp < 110u)
          return 110u - hp;
      }
      return 0u;
    };
    const unsigned dmgInit = runEnemyMeleeAtDifficulty(0u);
    const unsigned dmgWiz = runEnemyMeleeAtDifficulty(3u);
    require(dmgInit > 0u && dmgInit == dmgWiz,
            "PE32 enemy melee damage must not be scaled by legacy enemyDamagePct across difficulties");
  }
}

void testScriptOverrideAndCatalogTrapSpells(const std::filesystem::path &installRoot) {
  // Verify InstalledMissionLoadOptions::scriptOverrideText + catalog TrapSpell dispatch
  // (Summon THROWCAST 1, Lightning 72, Cure 41, Bury 38) with zero wizard mana spend.
  InstalledMissionLoadOptions opts;
  opts.realm = "Celtic";
  opts.regionId = 1;
  opts.difficulty = 1;
  opts.seed = 18u;
  opts.regionSeed = 18u;
  opts.autoCompleteDialogue = true;
  opts.startEnemyWizardDormant = true;
  opts.stitchFullRegion = true;
  opts.loadCampaignWizardProfiles = true;
  opts.poolCapacity = 32u;
  opts.scriptOverrideText =
      "[EVENT_1]\r\n"
      "Valid = True\r\n"
      "EventType = DEPLOYMENT\r\n"
      "NumberOfActions = 1\r\n"
      "DeployedCharacter = BoltTarget\r\n"
      "DeploymentType = LOCATION\r\n"
      "DeploymentLocation = CF50 Redcap1_1\r\n"
      "DeployedArmy = Wandering\r\n"
      "Temporary = True\r\n"
      "CreatureType = 21\r\n"
      "InitialHealth = 150\r\n"
      "\r\n"
      "[EVENT_2]\r\n"
      "Valid = True\r\n"
      "EventType = TRAP\r\n"
      "NumberOfActions = 1\r\n"
      "TimeElapsed = 3\r\n"
      "TrapTargetLocation = CF50 Redcap1_1\r\n"
      "TrapSpell = 1\r\n"
      "SourceLocation = CF50 Fireball Source\r\n"
      "TrapTarget = LOCATION\r\n"
      "\r\n"
      "[EVENT_3]\r\n"
      "Valid = True\r\n"
      "EventType = TRAP\r\n"
      "NumberOfActions = 1\r\n"
      "TimeElapsed = 5\r\n"
      "TrapTargetCharacter = BoltTarget\r\n"
      "TrapSpell = 72\r\n"
      "SourceLocation = CF50 Fireball Source\r\n"
      "TrapTarget = CHARACTER\r\n"
      "\r\n"
      "[EVENT_4]\r\n"
      "Valid = True\r\n"
      "EventType = TRAP\r\n"
      "NumberOfActions = 1\r\n"
      "TimeElapsed = 7\r\n"
      "TrapTargetCharacter = Cornelius\r\n"
      "TrapSpell = 41\r\n"
      "SourceLocation = CF50 Fireball Source\r\n"
      "TrapTarget = CHARACTER\r\n";

  auto loaded = loadInstalledCampaignMission(installRoot, opts);
  auto session = loaded.start(opts.seed);
  const unsigned startManaFp8 = session.continuation().native.wizards->admission.resource.at(0);

  bool sawSummonThrow = false;
  bool sawLightning = false;
  bool sawCure = false;
  bool sawDeployedGiant = false;
  bool sawGiantScaledInitialHp = false;
  bool giantDamaged = false;
  bool giantIgnitedByLightning = false;
  for (int t = 0; t < 25; ++t) {
    (void)session.step();
    const auto &c = session.continuation();
    for (const auto &a : c.world.creatures) {
      if (a.ai.active && a.ai.type == 21u) {
        if (!sawDeployedGiant) {
          sawDeployedGiant = true;
          sawGiantScaledInitialHp = (a.ai.maximumHealth == 420u && a.ai.health == 630u);
        }
        if (a.ai.health < 630u)
          giantDamaged = true;
        if (a.ai.slot < c.maintenance.size() && c.maintenance[a.ai.slot].status744 > 0u)
          giantIgnitedByLightning = true;
      }
    }
    if (c.native.wizards) {
      for (const auto &ef : c.native.wizards->effects) {
        if (!ef.active)
          continue;
        if (ef.spell == 1u && ef.extended &&
            ef.extended->kind == cs::NativeExtendedEffectKind::summonThrow)
          sawSummonThrow = true;
        if (ef.spell == 72u && ef.extended &&
            ef.extended->kind == cs::NativeExtendedEffectKind::lightning)
          sawLightning = true;
        if (ef.spell == 41u && !ef.extended && ef.cure.spell == 41u)
          sawCure = true;
      }
    }
  }
  require(sawDeployedGiant && sawGiantScaledInitialHp,
          "scriptOverrideText must deploy BoltTarget Giant at 150% of 420 = 630 HP (max 420)");
  require(sawSummonThrow, "TrapSpell=1 must launch summonThrow THROWCAST effect");
  require(sawLightning && giantDamaged && giantIgnitedByLightning,
          "TrapSpell=72 must launch Lightning, damage BoltTarget, and ignite finite fire (+0x744)");
  require(sawCure, "TrapSpell=41 must launch Cure effect");
  require(session.continuation().native.wizards->admission.resource.at(0) == startManaFp8,
          "Scripted EVT traps must not consume player wizard mana");
}

void testHealthBurnCombatModifierAndRankPromotionParity(const std::filesystem::path &installRoot) {
  // 1. Upgraded playerMaxHealth (320) & playerControlLimit (36) flow into Celtic Region 1,
  //    AND PE32 CombatModifier (+0x50 -> wizard +0x8ed valueScale8ed) matches Chaos.exe
  //    across Initiate (50), Apprentice (100), and Wizard (200) without being wiped on tick.
  auto checkCampaignDifficultyStats = [&](int diff, unsigned expectedCamulosCombat) {
    InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 1;
    opts.difficulty = diff;
    opts.seed = 61u;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = true;
    opts.playerMaxHealth = 320u;
    opts.playerControlLimit = 36u;
    const auto loaded = loadInstalledCampaignMission(installRoot, opts);
    auto mission = loaded.start(opts.seed);
    for (int t = 0; t < 5; ++t)
      (void)mission.step();
    const auto &c = mission.continuation();
    require(c.world.creatures[0].ai.maximumHealth == 320u &&
                c.world.creatures[0].ai.health == 320u,
            "upgraded playerMaxHealth (320) must carry into campaign battle");
    require(c.native.wizards->controllers[0].spellbook.controlLimit == 36u,
            "upgraded playerControlLimit (36) must carry into campaign battle");
    require(c.execution[0].valueScale8ed == 0u,
            "Cornelius (_start.wzd) must keep base CombatModifier=0");
    require(c.execution[1].valueScale8ed == expectedCamulosCombat,
            "Camulos (Celtic11.wzd CombatModifier=100) must apply PE32 CombatModify to +0x8ed");
  };
  checkCampaignDifficultyStats(0, 50u);  // Initiate (-50%)
  checkCampaignDifficultyStats(1, 100u); // Apprentice (0%)
  checkCampaignDifficultyStats(3, 200u); // Wizard (+100%)

  // 2. Per-species BurnDamage (Redcap=3, Zombie=7) on finite status744 burning ticks,
  //    AND Lord/King creature rank promotion HP & MR boosts (+50% / +100%) + cold snapshot.
  {
    RealmBattleRequest req;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = {10u, 14u}; // Redcap (HP=110, BurnDamage=3), Zombie (HP=90, MR=5, BurnDamage=7)
    req.initialGuards = {{10u, 0u}, {14u, 1u}};
    req.poolCapacity = 8u;
    req.startingMana = 100u;
    req.powerPointsOnly = true;
    req.enableFullSpellbook = true;
    req.humanPlayer = true;
    const auto profile = decodeInputs(loadRealmBattleInputs(installRoot, req));
    auto live = createLive(profile, 77u);

    // 2a. Verify per-species BurnDamage: Redcap loses 3 HP, Zombie loses 7 HP on burn tick.
    live.mutate([](cs::Continuation &c) {
      c.world.creatures[2].ai.health = c.world.creatures[2].ai.maximumHealth = 110u;
      c.world.creatures[3].ai.health = c.world.creatures[3].ai.maximumHealth = 90u;
      c.maintenance[2].status744 = 20u;
      c.maintenance[2].status748 = 0u;
      c.maintenance[2].status74c = 1u;
      c.maintenance[3].status744 = 20u;
      c.maintenance[3].status748 = 0u;
      c.maintenance[3].status74c = 0u;
    });
    live.step();
    require(live.continuation().world.creatures[2].ai.health == 107u,
            "Redcap (CREATURE_10) burning tick must deal exact creature.cfg BurnDamage=3 (110 -> 107)");
    require(live.continuation().world.creatures[3].ai.health == 83u,
            "Zombie (CREATURE_14) burning tick must deal exact creature.cfg BurnDamage=7 (90 -> 83)");
    require(live.continuation().maintenance[2].status744 == 19u &&
                live.continuation().maintenance[3].status744 == 19u,
            "Finite burning timer status744 must decrement each tick");

    // 2b. Verify Lord (+50%) and King (+100%) promotion HP & MR boosts + snapshot round-trip.
    live.mutate([&](cs::Continuation &c) {
      c.maintenance[2].status744 = 0u;
      c.maintenance[3].status744 = 0u;
      // Full-HP Zombie (slot 3: base HP=90, MR=5) -> Lord (+50%: maxHP=135, HP=135, MR=7).
      c.world.creatures[3].ai.health = 90u;
      c.execution[3].power84 = 5u;
      const Handle zHandle{3u, c.generations[3]};
      require(grantPe32TrapPromotion(c, profile, zHandle, mnm::game::Pe32TrapPromotion::Lord),
              "Zombie Lord trap promotion must succeed");
      require(c.world.creatures[3].ai.maximumHealth == 135u &&
                  c.world.creatures[3].ai.health == 135u &&
                  c.execution[3].power84 == 7u,
              "Zombie Lord promotion must boost maxHP/HP to 135 (+50%) and MR to 7 (+50%)");
      // Wounded Redcap (slot 2: 40/110 HP, MR=9) -> Lord (+50%: maxHP=165, HP=60, MR=13).
      c.world.creatures[2].ai.health = 40u;
      c.execution[2].power84 = 9u;
      const Handle rHandle{2u, c.generations[2]};
      require(grantPe32TrapPromotion(c, profile, rHandle, mnm::game::Pe32TrapPromotion::Lord),
              "Wounded Redcap Lord trap promotion must succeed");
      require(c.world.creatures[2].ai.maximumHealth == 165u &&
                  c.world.creatures[2].ai.health == 60u &&
                  c.execution[2].power84 == 13u,
              "Wounded Redcap Lord promotion must boost maxHP=165, HP 40->60, MR 9->13");
      // Promote Zombie from Lord to King (+100% of base: maxHP=180, HP=min(180, 135*2)=180, MR=10).
      require(grantPe32TrapPromotion(c, profile, zHandle, mnm::game::Pe32TrapPromotion::King),
              "Zombie King trap promotion must succeed");
      require(c.world.creatures[3].ai.maximumHealth == 180u &&
                  c.world.creatures[3].ai.health == 180u &&
                  c.execution[3].power84 == 10u,
              "Zombie King promotion must boost maxHP/HP to 180 (+100%) and MR to 10 (+100%)");
    });

    // Verify cold CMD1 snapshot round-trip passes dynamic summon slot validation for promoted units.
    const auto saved = encodeSnapshot(live.exportState());
    const auto decoded = decodeSnapshot(saved);
    const auto coldProfile = decodeInputs(decoded.campaign);
    auto coldLive = cs::LiveSession::fromState(decoded, runtime(coldProfile));
    coldLive.step();
    require(coldLive.continuation().world.creatures[3].ai.maximumHealth == 180u &&
                coldLive.continuation().world.creatures[2].ai.maximumHealth == 165u,
            "Promoted Lord/King maximumHealth must survive CMD1 snapshot round-trip");
  }
}

void testOracleSimParityRegressions(const std::filesystem::path &installRoot) {
  // Regression checks for the 5 PE32 simulation parity bugs uncovered by the
  // v3 Wine-vs-native differential oracle:
  // 1. EVT InitialHealth percentage scaling (<100% and >100%)
  // 2. Lightning (SPELL_72) fire ignition (+0x744 = species.burnTime)
  // 3. Gooey Blob (SPELL_33) exact cell entangle without setting onFire (+0x744)
  // 4. Bury (SPELL_38) zero direct HP damage + SpellStrength=0 MR check
  // 5. ResponsetoLRC_Matrix (+0x440) loading & spell-hit retaliation (0x00493790)

  // (a) Bury (38): Redcap at InitialHealth=60 spawns at 66/110 HP and takes 0 HP damage.
  {
    InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 1;
    opts.difficulty = 1;
    opts.seed = 18u;
    opts.regionSeed = 18u;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = true;
    opts.stitchFullRegion = true;
    opts.loadCampaignWizardProfiles = true;
    opts.poolCapacity = 32u;
    opts.scriptOverrideText =
        "[EVENT_1]\r\n"
        "Valid = True\r\n"
        "EventType = DEPLOYMENT\r\n"
        "NumberOfActions = 1\r\n"
        "DeployedCharacter = BuryTarget\r\n"
        "DeploymentType = LOCATION\r\n"
        "DeploymentLocation = CF50 Redcap1_1\r\n"
        "DeployedArmy = Wandering\r\n"
        "Temporary = True\r\n"
        "CreatureType = 10\r\n"
        "InitialHealth = 60\r\n"
        "\r\n"
        "[EVENT_2]\r\n"
        "Valid = True\r\n"
        "EventType = TRAP\r\n"
        "NumberOfActions = 1\r\n"
        "TimeElapsed = 3\r\n"
        "TrapTargetCharacter = BuryTarget\r\n"
        "TrapSpell = 38\r\n"
        "SourceLocation = CF50 Fireball Source\r\n"
        "TrapTarget = CHARACTER\r\n";

    auto loaded = loadInstalledCampaignMission(installRoot, opts);
    auto session = loaded.start(opts.seed);
    const unsigned initialTerrainEdits = session.continuation().native.wizards->terrainEdits;
    bool sawRedcap = false;
    bool hpRemained66 = true;
    for (int t = 0; t < 20; ++t) {
      (void)session.step();
      const auto &c = session.continuation();
      for (const auto &a : c.world.creatures) {
        if (a.ai.active && a.ai.type == 10u) {
          sawRedcap = true;
          if (a.ai.health != 66u)
            hpRemained66 = false;
        }
      }
    }
    require(sawRedcap && hpRemained66,
            "Bury (SPELL_38) must deal zero HP damage and Redcap InitialHealth=60 must spawn at 66 HP");
    // Exact Chaos.exe 0x0048d198 -> 0x0049f5c0(mode=2) -> 0x004a049c:
    // SPELL_38 Bury uses BlastWave mode=2 (ET=44) and never raises 3x3 solid walls.
    require(session.stats().trapsExecuted >= 1u &&
                session.continuation().native.wizards->terrainEdits == initialTerrainEdits,
            "Bury (SPELL_38) trap must execute without raising spurious solid terrain blocks under originalRules");
  }

  // (b) Gooey Blob (33): Redcap at InitialHealth=30 spawns at 33/110 HP and never ignites status744.
  {
    InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 1;
    opts.difficulty = 1;
    opts.seed = 18u;
    opts.regionSeed = 18u;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = true;
    opts.stitchFullRegion = true;
    opts.loadCampaignWizardProfiles = true;
    opts.poolCapacity = 32u;
    opts.scriptOverrideText =
        "[EVENT_1]\r\n"
        "Valid = True\r\n"
        "EventType = DEPLOYMENT\r\n"
        "NumberOfActions = 1\r\n"
        "DeployedCharacter = BlobTarget\r\n"
        "DeploymentType = LOCATION\r\n"
        "DeploymentLocation = CF50 Redcap1_1\r\n"
        "DeployedArmy = Wandering\r\n"
        "Temporary = True\r\n"
        "CreatureType = 10\r\n"
        "InitialHealth = 30\r\n"
        "\r\n"
        "[EVENT_2]\r\n"
        "Valid = True\r\n"
        "EventType = TRAP\r\n"
        "NumberOfActions = 1\r\n"
        "TimeElapsed = 3\r\n"
        "TrapTargetLocation = CF50 Redcap1_1\r\n"
        "TrapSpell = 33\r\n"
        "SourceLocation = CF50 Fireball Source\r\n"
        "TrapTarget = LOCATION\r\n";

    auto loaded = loadInstalledCampaignMission(installRoot, opts);
    auto session = loaded.start(opts.seed);
    bool sawRedcap33 = false;
    bool everOnFire = false;
    for (int t = 0; t < 20; ++t) {
      (void)session.step();
      const auto &c = session.continuation();
      for (const auto &a : c.world.creatures) {
        if (a.ai.active && a.ai.type == 10u) {
          if (t == 0 && a.ai.health == 33u)
            sawRedcap33 = true;
          if (a.ai.slot < c.maintenance.size() && c.maintenance[a.ai.slot].status744 > 0u)
            everOnFire = true;
        }
      }
    }
    require(sawRedcap33, "Redcap InitialHealth=30 must spawn at 33 HP (30% of 110)");
    require(!everOnFire, "Gooey Blob (SPELL_33) must never set onFire (status744)");
  }

  // (c) Fireball (71) + ResponsetoLRC_Matrix (+0x440) + PE32 caster=-1 TRAP vs wizard cast:
  // Giant (CREATURE_21, InitialHealth=140 -> 588/420 HP) has ResponsetoLRC=8 (not Evasion=30):
  //   1. Map TRAP Fireball (0x00569f0c, caster=-1) damages Giant without burning (+0x744==0)
  //      and must NOT set ai.recent=1 (0x0048dcde skips 0x00493790 when casterSlot==-1).
  //   2. Wizard-cast Fireball (SPELL_71 cast by Cornelius, caster=0) damages Giant, sets
  //      ai.recent=1 (0x0048dcec -> 0x00493790), and Giant acquires Cornelius (target=0).
  {
    InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 1;
    opts.difficulty = 1;
    opts.seed = 18u;
    opts.regionSeed = 18u;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = true;
    opts.stitchFullRegion = true;
    opts.loadCampaignWizardProfiles = true;
    opts.poolCapacity = 32u;
    opts.scriptOverrideText =
        "[EVENT_1]\r\n"
        "Valid = True\r\n"
        "EventType = DEPLOYMENT\r\n"
        "NumberOfActions = 1\r\n"
        "DeployedCharacter = FireballTarget\r\n"
        "DeploymentType = LOCATION\r\n"
        "DeploymentLocation = CF50 Redcap1_1\r\n"
        "DeployedArmy = Wandering\r\n"
        "Temporary = True\r\n"
        "CreatureType = 21\r\n"
        "InitialHealth = 140\r\n"
        "\r\n"
        "[EVENT_2]\r\n"
        "Valid = True\r\n"
        "EventType = TRAP\r\n"
        "NumberOfActions = 3\r\n"
        "TimeElapsed = 4\r\n"
        "PostPause = 4\r\n"
        "TrapTargetCharacter = FireballTarget\r\n"
        "TrapSpell = 71\r\n"
        "SourceLocation = CF50 Fireball Source\r\n"
        "TrapTarget = CHARACTER\r\n";

    auto loaded = loadInstalledCampaignMission(installRoot, opts);
    require(loaded.profile.dynamicSpecies.count(21u) == 1u &&
                loaded.profile.dynamicSpecies.at(21u).retaliateThreshold[0] == 8 &&
                loaded.profile.dynamicSpecies.at(21u).lrcResponse[0] == 8,
            "Giant (CREATURE_21) must load ResponsetoLRC_Matrix[0]=8 into retaliateThreshold and lrcResponse");
    auto session = loaded.start(opts.seed);
    bool sawGiant588 = false;
    bool giantTrapHit = false;
    bool giantTrapFalselyCredited = false;
    bool giantEverBurned = false;
    for (int t = 0; t < 20; ++t) {
      (void)session.step();
      const auto &c = session.continuation();
      for (const auto &a : c.world.creatures) {
        if (a.ai.active && a.ai.type == 21u) {
          if (t == 0 && a.ai.health == 588u && a.ai.maximumHealth == 420u)
            sawGiant588 = true;
          if (a.ai.health < 588u)
            giantTrapHit = true;
          if (a.ai.recent == 1u)
            giantTrapFalselyCredited = true;
          if (a.ai.slot < c.maintenance.size() && c.maintenance[a.ai.slot].status744 > 0u)
            giantEverBurned = true;
        }
      }
    }
    require(sawGiant588, "Giant InitialHealth=140 must spawn at 588 HP (max 420)");
    require(giantTrapHit && !giantTrapFalselyCredited,
            "Map TRAP Fireball (0x00569f0c, caster=-1) must damage Giant without setting ai.recent=1");
    require(!giantEverBurned, "Fireball (SPELL_71) must not ignite finite fire (+0x744)");

    // Now have Cornelius (slot 0) cast Fireball (SPELL_71) directly at the Giant:
    // PE32 0x0048dcec -> 0x00493790 must set ai.recent=1 and Giant must acquire Cornelius.
    bool castIssued = false;
    bool giantWizardRetaliated = false;
    bool giantTargetedCornelius = false;
    for (int t = 0; t < 40; ++t) {
      if (!castIssued) {
        const auto &c = session.continuation();
        for (const auto &a : c.world.creatures) {
          if (a.ai.active && a.ai.type == 21u && a.ai.health > 0u) {
            mnm::game::CreatureIntent intent;
            intent.actor = {0u, c.generations.at(0u)};
            intent.kind = mnm::game::CreatureOrderKind::cast;
            intent.spell = 71u;
            intent.position = {a.ai.position.x, a.ai.position.y, a.ai.position.z};
            intent.target = mnm::game::Handle{a.ai.slot, c.generations.at(a.ai.slot)};
            session.command(intent);
            castIssued = true;
            break;
          }
        }
      }
      (void)session.step();
      const auto &c = session.continuation();
      for (const auto &a : c.world.creatures) {
        if (a.ai.active && a.ai.type == 21u) {
          if (a.ai.recent == 1u)
            giantWizardRetaliated = true;
          if (a.ai.target == 0)
            giantTargetedCornelius = true;
          if (a.ai.slot < c.maintenance.size() && c.maintenance[a.ai.slot].status744 > 0u)
            giantEverBurned = true;
        }
      }
    }
    require(castIssued && giantWizardRetaliated,
            "Wizard-cast Fireball (SPELL_71) impact must set ai.recent=1 (0x00493790)");
    require(giantTargetedCornelius,
            "Giant at 140% HP must acquire Cornelius (target=0)");
    require(!giantEverBurned, "Fireball (SPELL_71) must not ignite finite fire (+0x744)");
  }
}

void testCampaignVisionSharingMatchesPe32(const std::filesystem::path &installRoot) {
  // 1. Celtic REGION1 (Difficulty 2): Redcap3_1 (Wandering, owner 2) on CF52 PoP must NOT
  //    leak visibility of Cornelius or a player Zombie to Camulos (owner 1) across the map.
  {
    InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 1;
    opts.difficulty = 2;
    opts.seed = 18u;
    opts.regionSeed = 18u;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = true;
    opts.stitchFullRegion = true;
    opts.loadCampaignWizardProfiles = true;
    auto loaded = loadInstalledCampaignMission(installRoot, opts);
    auto mission = loaded.start(18u);

    // Move Cornelius near CF52 PoP and summon a Zombie after Camulos deploys at tick 500.
    const auto &c0 = mission.continuation();
    require(c0.native.ownerVisibility &&
                c0.native.ownerVisibility->sharing[2][1] == 0 &&
                c0.native.ownerVisibility->sharing[1][2] == 0,
            "Celtic R1 diff 2: Wandering <-> Camulos vision sharing starts disabled");

    // Step tick 1 so EVENT_6 deploys Redcap3_1 on CF52 PoP, then relocate Cornelius
    // adjacent to Redcap3_1 so Wandering sees Cornelius while Camulos deploys at tick 500.
    (void)mission.step();
    const auto *rc3 = mission.findActor("Redcap3_1");
    require(rc3 != nullptr, "Celtic R1 diff 2 deployed Redcap3_1 on CF52 PoP");
    const auto popPos = rc3->lastScriptPosition;
    require(mission.relocateActor("Cornelius", {popPos.x - 3, popPos.y + 1, popPos.z}),
            "Cornelius relocated near CF52 PoP");

    bool wanderingSawPlayer = false;
    bool camulosLeakedSight = false;
    bool camulosSummonTargetedPlayer = false;
    unsigned maxCamulosCombatUnits = 0u;
    std::vector<int> summonAppearTicks;
    std::array<bool, 128> seenCamulosUnit{};
    for (int t = 2; t <= 560; ++t) {
      (void)mission.step();
      const auto &c = mission.continuation();
      const auto &corn = c.world.creatures[0];
      if (corn.ai.visible[2] > 0)
        wanderingSawPlayer = true;
      if (corn.ai.visible[1] > 0)
        camulosLeakedSight = true;
      unsigned camulosUnits = 0u;
      for (const auto &a : c.world.creatures) {
        if (a.ai.active && a.ai.health > 0u && a.ai.owner == 1 && a.ai.type != 0u) {
          ++camulosUnits;
          if (a.ai.slot < seenCamulosUnit.size() && !seenCamulosUnit[a.ai.slot]) {
            seenCamulosUnit[a.ai.slot] = true;
            summonAppearTicks.push_back(t);
          }
          if (a.ai.target == 0)
            camulosSummonTargetedPlayer = true;
        }
      }
      maxCamulosCombatUnits = std::max(maxCamulosCombatUnits, camulosUnits);
    }
    require(wanderingSawPlayer, "Wandering Redcap3_1 on CF52 PoP must see nearby Cornelius");
    require(!camulosLeakedSight,
            "Wandering sight of Cornelius on CF52 PoP must NOT leak to Camulos (owner 1)");
    require(!camulosSummonTargetedPlayer,
            "Camulos's proactive summons must NOT target unseen Cornelius");
    // Exact Chaos.exe 0x4420d0 (ControlLimit=4 -> occupied+2 < 4 stops at 2 when unthreatened)
    // and 0x442680 (campaignSummonLifetime >= 20 ticks between summons).
    require(maxCamulosCombatUnits <= 2u,
            "Unthreatened Camulos (ControlLimit=4) must stop at <= 2 proactive summons");
    if (summonAppearTicks.size() >= 2u) {
      require(summonAppearTicks[1] - summonAppearTicks[0] >= 18,
              "Camulos proactive summons must obey PE32 campaignSummonLifetime spacing");
    }
  }

  // 2. Explicit DIPLOMACY ViewArmy + CanView = True / False (PE32 0x55378f -> 0x4655e0):
  //    Army::SetCanView writes +0x20 symmetrically on both armies and clears both on False.
  {
    const std::string scriptText =
        "[EVENT_1]\n"
        "Valid = True\n"
        "EventType = DEPLOYMENT\n"
        "NumberOfActions = 1\n"
        "DeployedCharacter = AllyRedcap\n"
        "DeploymentType = LOCATION\n"
        "DeployedArmy = Wandering\n"
        "Temporary = True\n"
        "DeploymentLocation = CF52 PoP\n"
        "CreatureType = 10\n"
        "\n"
        "[EVENT_2]\n"
        "Valid = True\n"
        "EventType = DIPLOMACY\n"
        "NumberOfActions = 1\n"
        "TimeElapsed = 2\n"
        "DiplomacyArmy = Cornelius\n"
        "FriendlyArmy = Wandering\n"
        "ViewArmy = Wandering\n"
        "CanView = True\n"
        "\n"
        "[EVENT_3]\n"
        "Valid = True\n"
        "EventType = DIPLOMACY\n"
        "NumberOfActions = 1\n"
        "TimeElapsed = 6\n"
        "DiplomacyArmy = Cornelius\n"
        "ViewArmy = Wandering\n"
        "CanView = False\n";

    InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 1;
    opts.difficulty = 1;
    opts.seed = 18u;
    opts.regionSeed = 18u;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = true;
    opts.stitchFullRegion = true;
    opts.scriptOverrideText = scriptText;

    auto loaded = loadInstalledCampaignMission(installRoot, opts);
    auto mission = loaded.start(18u);
    const int wOwner = mission.ownerForArmy("Wandering");
    require(wOwner >= 0 && wOwner < 8, "Wandering owner resolved");

    (void)mission.step(); // tick 1: before EVENT_2
    {
      const auto &c = mission.continuation();
      require(c.native.ownerVisibility->sharing[unsigned(wOwner)][0] == 0,
              "no vision sharing before DIPLOMACY CanView=True");
    }
    (void)mission.step(); // tick 2: EVENT_2 enables CanView=True
    {
      const auto &c = mission.continuation();
      const auto *ally = mission.findActor("AllyRedcap");
      require(ally != nullptr, "AllyRedcap deployed");
      require(c.world.relation[unsigned(wOwner)][0] == 1, "Wandering friendly to Cornelius");
      require(c.native.ownerVisibility->sharing[unsigned(wOwner)][0] == 1 &&
                  c.native.ownerVisibility->sharing[0][unsigned(wOwner)] == 1,
              "DIPLOMACY CanView=True enables symmetric sharing (Chaos.exe 0x004655e0)");
      require(c.native.regionalDanger->inputs.shared[unsigned(wOwner)][0] == 1 &&
                  c.native.regionalDanger->inputs.shared[0][unsigned(wOwner)] == 1,
              "DIPLOMACY CanView=True mirrors symmetric sharing into regionalDanger.inputs.shared");
      require(c.world.creatures[ally->slot].ai.visible[0] == 30u,
              "DIPLOMACY CanView=True immediately reveals viewed army's living actors");
    }
    for (int t = 3; t <= 6; ++t)
      (void)mission.step(); // tick 6: EVENT_3 disables CanView=False
    {
      const auto &c = mission.continuation();
      require(c.world.relation[unsigned(wOwner)][0] == 1,
              "CanView=False preserves friendly alliance relation");
      require(c.native.ownerVisibility->sharing[unsigned(wOwner)][0] == 0 &&
                  c.native.ownerVisibility->sharing[0][unsigned(wOwner)] == 0 &&
                  c.native.regionalDanger->inputs.shared[unsigned(wOwner)][0] == 0 &&
                  c.native.regionalDanger->inputs.shared[0][unsigned(wOwner)] == 0,
              "CanView=False disables symmetric vision sharing");
    }
  }
}

void testPe32BrainAdmissionSummonAndWzdTasking(const std::filesystem::path &installRoot) {
  // 1. PE32 Brain::RegisterCreature (0x416590) admission gates:
  //    - Wandering creatures (wizardless army, flag8e5 == 0) never enter ownerSources.
  //    - Guard = True creatures (flag704 == 1) never enter ownerSources even in Camulos's army.
  //    - Pre-wizard Camulos creatures stay out of ownerSources while Camulos is dormant.
  {
    const std::string scriptText =
        "[EVENT_1]\n"
        "Valid = True\n"
        "EventType = DEPLOYMENT\n"
        "NumberOfActions = 1\n"
        "DeployedCharacter = WanderingRedcap\n"
        "DeploymentType = LOCATION\n"
        "DeployedArmy = Wandering\n"
        "Temporary = True\n"
        "DeploymentLocation = CF52 PoP\n"
        "CreatureType = 10\n"
        "\n"
        "[EVENT_2]\n"
        "Valid = True\n"
        "EventType = DEPLOYMENT\n"
        "NumberOfActions = 1\n"
        "DeployedCharacter = CamulosGuard\n"
        "DeploymentType = LOCATION\n"
        "DeployedArmy = Camulos\n"
        "Temporary = True\n"
        "DeploymentLocation = CF52 Bridge\n"
        "CreatureType = 10\n"
        "Guard = True\n"
        "\n"
        "[EVENT_3]\n"
        "Valid = True\n"
        "EventType = DEPLOYMENT\n"
        "NumberOfActions = 1\n"
        "DeployedCharacter = PreWizardSkel\n"
        "DeploymentType = LOCATION\n"
        "DeployedArmy = Camulos\n"
        "Temporary = True\n"
        "DeploymentLocation = CF54 PoP\n"
        "CreatureType = 11\n"
        "\n"
        "[EVENT_4]\n"
        "Valid = True\n"
        "EventType = DEPLOYMENT\n"
        "NumberOfActions = 1\n"
        "TimeElapsed = 5\n"
        "DeployedCharacter = Camulos\n"
        "DeploymentType = LOCATION\n"
        "DeployedArmy = Camulos\n"
        "Temporary = False\n"
        "DeploymentLocation = CF54 PoP\n"
        "Wizard = True\n";

    InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 1;
    opts.difficulty = 2;
    opts.seed = 18u;
    opts.regionSeed = 18u;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = true;
    opts.stitchFullRegion = true;
    opts.scriptOverrideText = scriptText;

    auto loaded = loadInstalledCampaignMission(installRoot, opts);
    auto mission = loaded.start(18u);
    (void)mission.step(); // tick 1: WanderingRedcap, CamulosGuard, PreWizardSkel deployed; Camulos dormant

    {
      const auto &c = mission.continuation();
      require(c.native.ownerSources.has_value(), "campaign mission uses ownerSources");
      const auto &roots = c.native.ownerSources->storage.sources.roots;
      const auto *wRc = mission.findActor("WanderingRedcap");
      const auto *cGuard = mission.findActor("CamulosGuard");
      const auto *preSkel = mission.findActor("PreWizardSkel");
      require(wRc && cGuard && preSkel, "all 3 test creatures deployed at tick 1");
      require(c.world.creatures[cGuard->slot].ai.flag704 == 1u,
              "Guard = True sets ai.flag704 = 1 (Chaos.exe 0x5690bb)");
      require(!roots[wRc->slot][0].has_value(),
              "Wandering creature (wizardless army) excluded from brain0 (Chaos.exe 0x4165c3)");
      require(!roots[cGuard->slot][0].has_value(),
              "Guard = True creature excluded from brain0 (Chaos.exe 0x4165de)");
      require(!roots[preSkel->slot][0].has_value(),
              "Pre-wizard Camulos creature excluded from brain0 while Camulos is dormant");
    }

    for (int t = 2; t <= 6; ++t)
      (void)mission.step(); // tick 5 deploys Camulos

    {
      const auto &c = mission.continuation();
      const auto &roots = c.native.ownerSources->storage.sources.roots;
      const auto *wRc = mission.findActor("WanderingRedcap");
      const auto *cGuard = mission.findActor("CamulosGuard");
      const auto *preSkel = mission.findActor("PreWizardSkel");
      const auto *cam = mission.findActor("Camulos");
      require(cam != nullptr && c.world.creatures[cam->slot].ai.active, "Camulos deployed at tick 5");
      require(!roots[wRc->slot][0].has_value(),
              "Wandering creature remains excluded from brain0 after Camulos deploys");
      require(!roots[cGuard->slot][0].has_value(),
              "Guard = True creature remains excluded from brain0 even with living Camulos");
      require(roots[preSkel->slot][0].has_value(),
              "Non-guard Camulos creature admitted to brain0 once Camulos is active");
    }
  }

  // 2. Live Chaos.exe Scenario A parity (A_wandering_no_sight):
  //    Camulos on CF54 PoP with 0 visible enemies proactively summons 2 balanced
  //    creatures (Skeleton 11 + Redcap 10), spaced by campaignSummonLifetime (>= 20 ticks),
  //    stops at ControlLimit - 2 = 2, and holds CF54 PoP without rushing across the map.
  {
    const std::string scriptA =
        "[EVENT_1]\n"
        "Valid = True\n"
        "EventType = DEPLOYMENT\n"
        "NumberOfActions = 1\n"
        "DeployedCharacter = Redcap3_1\n"
        "DeploymentType = LOCATION\n"
        "DeployedArmy = Wandering\n"
        "Temporary = True\n"
        "DeploymentLocation = CF52 PoP\n"
        "CreatureType = 10\n"
        "\n"
        "[EVENT_2]\n"
        "Valid = True\n"
        "EventType = DEPLOYMENT\n"
        "NumberOfActions = 1\n"
        "DeployedCharacter = Camulos\n"
        "DeploymentType = LOCATION\n"
        "DeployedArmy = Camulos\n"
        "Temporary = False\n"
        "DeploymentLocation = CF54 PoP\n"
        "Wizard = True\n"
        "\n"
        "[EVENT_3]\n"
        "Valid = True\n"
        "EventType = DEPLOYMENT\n"
        "NumberOfActions = 1\n"
        "DeployedCharacter = AllyRedcap\n"
        "DeploymentType = LOCATION\n"
        "DeployedArmy = Cornelius\n"
        "Temporary = True\n"
        "DeploymentLocation = CF52 Bridge\n"
        "CreatureType = 10\n";

    InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 1;
    opts.difficulty = 2;
    opts.seed = 18u;
    opts.regionSeed = 18u;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = true;
    opts.stitchFullRegion = true;
    opts.scriptOverrideText = scriptA;

    auto loaded = loadInstalledCampaignMission(installRoot, opts);
    auto mission = loaded.start(18u);

    std::vector<std::pair<int, unsigned>> summons;
    std::array<bool, 128> seen{};
    for (int t = 1; t <= 150; ++t) {
      (void)mission.step();
      const auto &c = mission.continuation();
      for (const auto &a : c.world.creatures) {
        if (a.ai.active && a.ai.health > 0u && a.ai.owner == 1 && a.ai.type != 0u &&
            a.ai.slot < seen.size() && !seen[a.ai.slot]) {
          seen[a.ai.slot] = true;
          summons.push_back({t, a.ai.type});
        }
      }
    }
    require(summons.size() == 2u,
            ("Scenario A: Camulos must proactively summon exactly 2 creatures (ControlLimit-2), got " +
             std::to_string(summons.size())).c_str());
    require(summons[0].second != summons[1].second,
            "Scenario A: PE32 groupScore must diversify Camulos's 2 proactive summons (Redcap + Skeleton)");
    require(summons[1].first - summons[0].first >= 18,
            "Scenario A: PE32 campaignSummonLifetime must space summons by >= 18 ticks");
  }

  // 3. Live Chaos.exe Scenario B parity (B_camulos_has_sight):
  //    HardRedcap1 (Camulos army) fights AllyRedcap on CF52 PoP so Camulos has sight of AllyRedcap.
  //    Matching live Chaos.exe:
  //    - Camulos starts with occupied = 1, proactively summons only 1 more creature (stops at 2).
  //    - That summoned creature near CF54 PoP claims/holds CF54 PoP (OccupyPowerPoint=120 / ProtectWizard=90)
  //      instead of rushing 36 tiles across the map to CF52 PoP!
  {
    const std::string scriptB =
        "[EVENT_1]\n"
        "Valid = True\n"
        "EventType = DEPLOYMENT\n"
        "NumberOfActions = 1\n"
        "DeployedCharacter = HardRedcap1\n"
        "DeploymentType = LOCATION\n"
        "DeployedArmy = Camulos\n"
        "Temporary = True\n"
        "DeploymentLocation = CF52 PoP\n"
        "CreatureType = 10\n"
        "\n"
        "[EVENT_2]\n"
        "Valid = True\n"
        "EventType = DEPLOYMENT\n"
        "NumberOfActions = 1\n"
        "DeployedCharacter = Camulos\n"
        "DeploymentType = LOCATION\n"
        "DeployedArmy = Camulos\n"
        "Temporary = False\n"
        "DeploymentLocation = CF54 PoP\n"
        "Wizard = True\n"
        "\n"
        "[EVENT_3]\n"
        "Valid = True\n"
        "EventType = DEPLOYMENT\n"
        "NumberOfActions = 1\n"
        "DeployedCharacter = AllyRedcap\n"
        "DeploymentType = LOCATION\n"
        "DeployedArmy = Cornelius\n"
        "Temporary = True\n"
        "DeploymentLocation = CF52 PoP\n"
        "CreatureType = 10\n";

    InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 1;
    opts.difficulty = 2;
    opts.seed = 18u;
    opts.regionSeed = 18u;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = true;
    opts.stitchFullRegion = true;
    opts.scriptOverrideText = scriptB;

    auto loaded = loadInstalledCampaignMission(installRoot, opts);
    auto mission = loaded.start(18u);
    (void)mission.step();
    const auto *hardRc = mission.findActor("HardRedcap1");
    const auto *cam = mission.findActor("Camulos");
    require(hardRc && cam, "Scenario B deployed HardRedcap1 and Camulos");
    const auto camPos = mission.continuation().world.creatures[cam->slot].ai.position;
    const unsigned startManaWhole =
        mission.continuation().native.wizards->admission.resource.at(cam->slot) / 256u;
    require(startManaWhole >= 45u, "Scenario B: Camulos starts with full WZD mana");

    std::vector<unsigned> summonedSlots;
    bool sawCamulosManaDrop11 = false;
    bool sawCamulosB13 = false;
    for (int t = 2; t <= 150; ++t) {
      (void)mission.step();
      const auto &c = mission.continuation();
      const unsigned curMana = c.native.wizards->admission.resource.at(cam->slot) / 256u;
      if (startManaWhole >= curMana && startManaWhole - curMana == 11u)
        sawCamulosManaDrop11 = true;
      if (c.world.creatures[cam->slot].ai.behavior == 13u)
        sawCamulosB13 = true;
      for (const auto &a : c.world.creatures) {
        if (a.ai.active && a.ai.health > 0u && a.ai.owner == 1 && a.ai.type != 0u &&
            a.ai.slot != hardRc->slot &&
            std::find(summonedSlots.begin(), summonedSlots.end(), a.ai.slot) == summonedSlots.end()) {
          summonedSlots.push_back(a.ai.slot);
        }
      }
    }
    require(sawCamulosManaDrop11,
            "Scenario B: Camulos SPELL_11 (Skeleton) must deduct 11 mana (45 -> 34)");
    require(sawCamulosB13 &&
                !(mission.continuation().world.creatures[cam->slot].ai.position == camPos),
            "Scenario B: Camulos must enter b13 friendly displacement and step off CF54 PoP");
    require(summonedSlots.size() == 1u,
            ("Scenario B: with HardRedcap1 alive (occupied=1), Camulos must summon 1 more (cap-2=2), got " +
             std::to_string(summonedSlots.size())).c_str());
    const auto &summoned = mission.continuation().world.creatures[summonedSlots.front()];
    require(summoned.ai.position == camPos,
            "Scenario B: Camulos's summoned Skeleton must occupy exact CF54 PoP cell [43,27,5]");
  }
}

void testHumanWizardDoesNotLeakSourceGraphPastTick2500(
    const std::filesystem::path &installRoot) {
  InstalledMissionLoadOptions opts;
  opts.realm = "Celtic";
  opts.regionId = 1;
  opts.difficulty = 2;
  opts.seed = 17u;
  opts.regionSeed = 17u;
  opts.autoCompleteDialogue = true;
  opts.startEnemyWizardDormant = true;
  opts.stitchFullRegion = true;

  auto loaded = loadInstalledCampaignMission(installRoot, opts);
  auto mission = loaded.start(17u);
  for (int t = 1; t <= 2500; ++t) {
    (void)mission.step();
  }
  const auto &c = mission.continuation();
  require(c.native.ownerSources.has_value(),
          "long campaign mission keeps ownerSources");
  const auto &s = *c.native.ownerSources;
  require(!s.storage.sources.roots.at(0)[0].has_value(),
          "human wizard (slot 0) must not be admitted to AI ownerSources");
  require(s.storage.sources.graph.size() < 256u,
          ("ownerSources graph must not leak tombstones across 2500 ticks (got " +
           std::to_string(s.storage.sources.graph.size()) + ")").c_str());
  require(s.planners.size() < 256u,
          ("ownerSources planners must stay bounded across 2500 ticks (got " +
           std::to_string(s.planners.size()) + ")").c_str());
}

void testLevel1UnmodifiedParityRegressions(const std::filesystem::path &installRoot) {
  // 1. Unmodified CelticScript1.CFG Difficulty 3:
  //    - Exact tick-1 HardRedcap1/2 clockwise placement [24,57,5] / [23,58,5].
  //    - Exact EVENT_2 PostPause=10 cadence (ticks 20, 29, 30, 39).
  //    - Allied Camulos HardRedcap1/2 never displace Wandering Redcap3_1 (b13) off CF52 PoP.
  //    - Unbound player-summoned creature on CF52 Bridge Trigger arms EVENT_18 while Cornelius
  //      stays outside the trigger box, and EVENT_18/EVENT_19 destroy the exact 2x2 box
  //      (30..31, 52..53, 3) leaving (29, 52, 3) untouched.
  {
    InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 1;
    opts.difficulty = 3;
    opts.seed = 18u;
    opts.regionSeed = 18u;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = true;
    opts.stitchFullRegion = true;

    auto loaded = loadInstalledCampaignMission(installRoot, opts);
    auto mission = loaded.start(18u);
    (void)mission.step(); // tick 1

    const auto *hr1 = mission.findActor("Redcap on hard 1");
    const auto *hr2 = mission.findActor("Redcap on hard 2");
    const auto *r3 = mission.findActor("Redcap3_1");
    require(hr1 && hr2 && r3, "D3 tick-1 deployed Redcap on hard 1, Redcap on hard 2, and Redcap3_1");
    const auto &hr1Pos = mission.continuation().world.creatures[hr1->slot].ai.position;
    const auto &hr2Pos = mission.continuation().world.creatures[hr2->slot].ai.position;
    require(hr1Pos.x == 24 && hr1Pos.y == 57 && hr1Pos.z == 5,
            "HardRedcap1 must spawn clockwise at [24,57,5]");
    require(hr2Pos.x == 23 && hr2Pos.y == 58 && hr2Pos.z == 5,
            "HardRedcap2 must spawn clockwise at [23,58,5]");

    auto evStateOf = [&](std::uint32_t eventId) -> int {
      const auto snap = mission.runner().snapshot();
      const auto &evts = mission.runner().script().events;
      for (std::size_t i = 0; i < evts.size() && i < snap.slots.size(); ++i) {
        if (evts[i].id == eventId) {
          const auto &sl = snap.slots[i];
          if (sl.completed)
            return 2;
          if (sl.postPauseRemaining > 0)
            return 3;
          if (sl.prePauseRemaining >= 0)
            return 1;
          return 0;
        }
      }
      return -1;
    };

    std::vector<int> ev2Ticks;
    int prevEv2State = evStateOf(2u);
    bool r3EverB13 = false;

    for (int t = 2; t <= 120; ++t) {
      (void)mission.step();
      const auto &c = mission.continuation();
      if (c.world.creatures[r3->slot].ai.behavior == 13u)
        r3EverB13 = true;
      const int curEv2State = evStateOf(2u);
      if (curEv2State != prevEv2State) {
        ev2Ticks.push_back(t);
        prevEv2State = curEv2State;
      }
    }
    require(ev2Ticks == std::vector<int>({20, 29, 30, 39}),
            "EVENT_2 PostPause=10 must transition on exact ticks {20, 29, 30, 39}");
    require(!r3EverB13,
            "Allied Camulos HardRedcap1/2 must never displace Wandering Redcap3_1 (b13) off CF52 PoP");
    require(evStateOf(18u) == 0, "EVENT_18 must still be idle before entering CF52 Bridge Trigger");

    // Relocate Cornelius just outside CF52 Bridge Trigger (28,52,4) and summon a Brownie directly
    // onto CF52 Bridge Trigger (30,52,4) so ONLY the unbound summon enters the trigger box.
    require(mission.relocateActor("Cornelius", Point{28, 52, 4}),
            "failed to relocate Cornelius near CF52 Bridge Trigger");
    {
      CreatureIntent castBrownie;
      castBrownie.actor = Handle{0u, mission.continuation().generations.at(0)};
      castBrownie.kind = CreatureOrderKind::cast;
      castBrownie.spell = 1u;
      castBrownie.position = Point{30, 52, 4};
      mission.command(castBrownie);
    }

    auto cellKindAt = [&](Point p) -> std::uint16_t {
      const auto &c = mission.continuation();
      const std::size_t idx =
          (static_cast<std::size_t>(p.z) * static_cast<std::size_t>(c.world.dimensions.y) +
           static_cast<std::size_t>(p.y)) *
              static_cast<std::size_t>(c.world.dimensions.x) +
          static_cast<std::size_t>(p.x);
      return c.native.cells.at(idx).kind;
    };
    const std::uint16_t beforeOutside = cellKindAt(Point{29, 52, 3});
    require(beforeOutside != 0u, "Adjacent bridge cell (29,52,3) should be solid before collapse");

    // Step until Brownie spawns and arms EVENT_18, then move Cornelius safely back to start
    // so he stays alive through the 600-tick PrePause of EVENT_18 + 10-tick PrePause of EVENT_19.
    bool ev18Armed = false;
    bool ev18Completed = false;
    bool ev19Completed = false;
    for (int t = 121; t <= 760; ++t) {
      const auto rep = mission.step();
      if (!ev18Armed && evStateOf(18u) == 1) {
        ev18Armed = true;
        require(mission.relocateActor("Cornelius", Point{10, 71, 4}),
                "failed to retreat Cornelius to start after EVENT_18 armed");
      }
      for (const auto &ev : rep.scenarioActions) {
        if (ev.eventId == 18u)
          ev18Completed = true;
        if (ev.eventId == 19u)
          ev19Completed = true;
      }
      if (ev18Completed && ev19Completed)
        break;
    }
    require(ev18Armed && ev18Completed && ev19Completed,
            "Unbound player summon on CF52 Bridge Trigger must arm and complete EVENT_18 + EVENT_19");
    for (int y = 52; y <= 53; ++y) {
      for (int x = 30; x <= 31; ++x) {
        require(cellKindAt(Point{x, y, 3}) == 0u,
                "CF52 Bridge Collapse2 exact 2x2 cell must be cleared to kind 0 by DESTRUCTION");
      }
    }
    require(cellKindAt(Point{29, 52, 3}) == beforeOutside,
            "Cell (29,52,3) outside exact 2x2 CF52 Bridge Collapse2 box must remain intact");
  }

  // 2. Automatic 25-tick non-player portal exit (Chaos.exe 0x004933d0..0x004934b0):
  //    When Camulos dies in unmodified CelticScript1.CFG, EVENT_16 opens a portal on Camulos,
  //    automatically transitions Camulos to EXITED_FROM_BATTLE after 25 ticks, and triggers
  //    EVENT_17 (final threat dialogue) and EVENT_21 (+40 XP) without manual test calls.
  {
    InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 1;
    opts.difficulty = 3;
    opts.seed = 18u;
    opts.regionSeed = 18u;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = true;
    opts.stitchFullRegion = true;

    auto loaded = loadInstalledCampaignMission(installRoot, opts);
    auto mission = loaded.start(18u);
    (void)mission.step(); // tick 1: Camulos deployed

    require(mission.findActor("Camulos") != nullptr, "Camulos deployed at tick 1 on D3");
    const std::int64_t xpBefore = mission.totalExperience();
    require(mission.defeatActor("Camulos"), "failed to defeat Camulos for EVENT_16 portal test");

    bool ev16Fired = false;
    bool ev17Fired = false;
    bool ev21Fired = false;
    for (int t = 2; t <= 40; ++t) {
      const auto rep = mission.step();
      for (const auto &ev : rep.scenarioActions) {
        if (ev.eventId == 16u)
          ev16Fired = true;
        if (ev.eventId == 17u)
          ev17Fired = true;
        if (ev.eventId == 21u)
          ev21Fired = true;
      }
    }
    require(ev16Fired, "Camulos death must trigger EVENT_16 portal");
    require(ev17Fired, "EVENT_16 automatic 25-tick portal exit must trigger EVENT_17 dialogue");
    require(ev21Fired && mission.totalExperience() >= xpBefore + 40,
            "EVENT_16 automatic 25-tick portal exit must trigger EVENT_21 (+40 XP)");
  }
}

void testGroupCPe32PostLoadInitAndQuickBattleParity(const std::filesystem::path &installRoot) {
  // 1. Live ChangedLocation tile-ID snapshot (Chaos.exe 0x005606f0) + KeyCharacter alliance lock
  //    (0x00560d20 -> 0x00465650) + script-controlled actor query (0x00564a40).
  {
    RealmBattleRequest req;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = {10u};
    req.initialGuards = {{10u, 0u}, {10u, 1u}};
    req.poolCapacity = 12u;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = false;
    const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));

    const auto wizStart = profile.initial.world.creatures.at(0).ai.position;
    const auto dims = profile.initial.world.dimensions;
    const Point wallCell{std::clamp(wizStart.x + 2, 1, dims.x - 2),
                         std::clamp(wizStart.y + 1, 1, dims.y - 2),
                         std::clamp(wizStart.z, 1, dims.z - 2)};

    ScenarioAreaIndex areas;
    areas.addArea("WatchedWall", wallCell, wallCell);

    RealmScenarioRegion region;
    region.id = 99;
    region.name = "Group C PostLoadInit Test";
    region.armies.push_back({0, "Cornelius", 0, {ArmyRelation::self, ArmyRelation::friendly}});
    region.armies.push_back({1, "GuardianAlly", 2, {ArmyRelation::friendly, ArmyRelation::self}});

    ScenarioScript script;
    // Event 1: Pre-existing rival/ally wizard marked KeyCharacter=True in DEPLOYMENT
    {
      ScenarioEvent ev;
      ev.id = 1;
      ev.type = ScenarioEventType::deployment;
      ev.timeElapsed = 9999; // Does not fire; only PostLoadInit inspects it
      ev.deployment.deployedCharacter = "GuardianAlly";
      ev.deployment.keyCharacter = true;
      ev.deployment.temporary = true;
      script.events.push_back(ev);
    }
    // Event 2: Uncompleted COMMAND targeting GuardianAlly -> isActorScriptControlled == true
    {
      ScenarioEvent ev;
      ev.id = 2;
      ev.type = ScenarioEventType::command;
      ev.timeElapsed = 9999;
      ev.command.commandCharacter = "GuardianAlly";
      script.events.push_back(ev);
    }
    // Event 3: Triggered ONLY when terrain inside WatchedWall changes (Change=True + ChangedLocation)
    {
      ScenarioEvent ev;
      ev.id = 3;
      ev.type = ScenarioEventType::flag;
      ev.trap.change = true;
      ev.trap.changedLocation = "WatchedWall";
      ev.flag.setFlag = 17;
      script.events.push_back(ev);
    }
    // Event 4: DESTRUCTION trap on WatchedWall at tick 3 (mutates live terrain tile kind)
    {
      ScenarioEvent ev;
      ev.id = 4;
      ev.type = ScenarioEventType::trap;
      ev.timeElapsed = 3;
      ev.trap.terrainEvent = "CREATION";
      ev.trap.trapTargetLocation = "WatchedWall";
      ev.trap.createdTerrain = 5; // Distinct non-zero tile kind
      script.events.push_back(ev);
    }

    ScenarioRunnerConfig rcfg;
    rcfg.autoCompleteDialogue = true;
    CampaignMissionConfig mcfg;
    mcfg.playerName = "Cornelius";
    mcfg.playerArmy = "Cornelius";
    mcfg.rivalName = "GuardianAlly";
    mcfg.rivalArmy = "GuardianAlly";
    mcfg.startEnemyWizardDormant = false;

    ScenarioRunner runner(script, areas, ScenarioDiplomacyState::fromRegion(region), rcfg);
    auto mission = CampaignMissionSession::create(profile, 55u, std::move(runner), mcfg);

    require(mission.runner().diplomacy().isAllianceLocked("Cornelius", "GuardianAlly"),
            "0x00560d20 must lock alliance for pre-existing KeyCharacter army");
    require(mission.isActorScriptControlled("GuardianAlly") &&
                !mission.isActorScriptControlled("Cornelius"),
            "0x00564a40 must mark actor with pending COMMAND as script-controlled");

    // Tick 1 & 2: WatchedWall is untouched -> Event 3 must NOT fire!
    (void)mission.step();
    (void)mission.step();
    require(!mission.runner().isCompleted(3) && !mission.runner().hasFlag(17),
            "ChangedLocation event must not fire before baseline tile changes");

    // Tick 3: Event 4 mutates WatchedWall tile -> Tick 4 detects tile delta & fires Event 3!
    (void)mission.step();
    require(mission.runner().isCompleted(4) && mission.stats().terrainEditsExecuted >= 1u,
            "CREATION trap must edit WatchedWall tile on tick 3");
    (void)mission.step();
    require(mission.runner().isCompleted(3) && mission.runner().hasFlag(17),
            "live ChangedLocation snapshot must detect terrain edit and fire Event 3");

    // Cold checkpoint restore must still recognize WatchedWall as changed relative to initial map!
    const Bytes cp = mission.exportCheckpointBytes();
    ScenarioRunner resumeRunner(script, areas, ScenarioDiplomacyState::fromRegion(region), rcfg);
    auto resumed = CampaignMissionSession::fromCheckpointBytes(profile, std::move(resumeRunner), cp);
    require(resumed.runner().hasFlag(17), "checkpoint preserved ChangedLocation flag");
  }

  // 2. End-to-end Quick-Battle MNMBAT01 flag bit 2048 (Chaos.exe 0x004eff00):
  //    places weighted objects (0..96) + Mana Sprite (19) backfill + PoP cap.
  {
    RealmBattleRequest req;
    req.realm = "Greek/Plains";
    req.section = "GPsec01";
    req.summonRoster = {10u, 17u};
    req.initialGuards = {{10u, 0u}, {17u, 1u}};
    req.poolCapacity = 16u;
    req.startingMana = 120u;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.quickBattlePlacesOfPower = 2u;
    req.quickBattleManaSprites = 4u;
    req.quickBattleArtefacts = 5u;

    const auto bytes = loadRealmBattleInputs(installRoot, req);
    const Profile prof = decodeInputs(bytes);
    require(prof.mps.has_value() && prof.mps->powerPoints.size() <= 2u,
            "quickBattlePlacesOfPower must cap selected PoPs to 2");

    unsigned activeObjects = 0u;
    unsigned manaSprites = 0u;
    for (const auto &obj : prof.initial.native.worldObjects) {
      if (!obj.active)
        continue;
      ++activeObjects;
      require(obj.objectType < mnm::game::kPe32QuickBattleWeightedObjectLimit,
              "QuickBattle deployed WorldObject ID must be < 97");
      if (obj.objectType == 19u)
        ++manaSprites;
    }
    require(activeObjects >= 5u,
            "0x004eff00 QuickBattle setup must populate >= quickBattleArtefacts WorldObjects");
    require(manaSprites >= 4u,
            "0x004f02b0 QuickBattle setup must backfill >= quickBattleManaSprites Mana Sprites");
  }
}

void testEnemyScriptedSpellToCast(const std::filesystem::path &installRoot) {
  // Exact MedievalScript8.CFG [EVENT_42] pattern (Kind 58 CampaignScriptCast):
  // AI wizard (owner != 0) ordered to cast Cure (41) on TargetCharacter with ManaBoost=True.
  RealmBattleRequest req;
  req.realm = "Celtic/Forest";
  req.section = "CFsec01";
  req.summonRoster = {10u};
  req.poolCapacity = 8u;
  req.startingMana = 0u;
  req.humanPlayer = true;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = false;
  Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));
  // Wound rival wizard (slot 1), drain its mana to 0, and clear its learned spells so
  // ManaBoost=True (fundCast) and Kind-58 scripted cast are strictly required to heal it.
  profile.initial.world.creatures.at(1).ai.health = 40u;
  profile.initial.native.wizards->admission.resource.at(1) = 0u;
  profile.initial.native.wizards->controllers.at(1).learned.fill(false);

  ScenarioAreaIndex areas;
  RealmScenarioRegion region;
  region.id = 98;
  region.name = "Kind 58 Script Cast Test";
  region.armies.push_back({0, "Cornelius", 0, {ArmyRelation::self, ArmyRelation::friendly}});
  region.armies.push_back({1, "Lucan", 2, {ArmyRelation::friendly, ArmyRelation::self}});

  ScenarioScript script;
  // Event 1 (tick 20, exact PE32 20-tick COMMAND poll): ManaBoost=False unlearned Fireball (71) -> fail closed.
  {
    ScenarioEvent ev;
    ev.id = 1;
    ev.type = ScenarioEventType::command;
    ev.timeElapsed = 20;
    ev.command.commandCharacter = "Lucan";
    ev.command.spellToCast = 71;
    ev.command.spellTarget = "CHARACTER";
    ev.command.targetCharacter = "Cornelius";
    script.events.push_back(ev);
  }
  // Event 2 (tick 40): ManaBoost=True Cure (41) on TargetCharacter=Lucan -> must fund & cast!
  {
    ScenarioEvent ev;
    ev.id = 2;
    ev.type = ScenarioEventType::command;
    ev.timeElapsed = 40;
    ev.command.commandCharacter = "Lucan";
    ev.command.rating = 100;
    ev.command.destinationType = "CHARACTER";
    ev.command.destinationCharacter = "Lucan";
    ev.command.spellToCast = 41;
    ev.command.spellTarget = "CHARACTER";
    ev.command.targetCharacter = "Lucan";
    ev.deployment.manaBoost = true;
    script.events.push_back(ev);
  }

  ScenarioRunnerConfig rcfg;
  rcfg.autoCompleteDialogue = true;
  CampaignMissionConfig mcfg;
  mcfg.playerName = "Cornelius";
  mcfg.playerArmy = "Cornelius";
  mcfg.rivalName = "Lucan";
  mcfg.rivalArmy = "Lucan";
  mcfg.startEnemyWizardDormant = false;

  ScenarioRunner runner(script, areas, ScenarioDiplomacyState::fromRegion(region), rcfg);
  auto mission = CampaignMissionSession::create(profile, 77u, std::move(runner), mcfg);

  // Tick 20: unlearned spell without ManaBoost must fail closed (no command issued, no cast).
  for (int t = 0; t < 20; ++t)
    (void)mission.step();
  require(mission.runner().isCompleted(1) && mission.stats().commandsIssued == 0u &&
              mission.continuation().native.wizards->casts == 0u,
          "Kind 58 scripted cast without ManaBoost must refuse unlearned spell");

  // Tick 40: ManaBoost=True Cure (41) installs Kind 58 active plan on AI wizard Lucan.
  for (int t = 0; t < 20; ++t)
    (void)mission.step();
  require(mission.runner().isCompleted(2) && mission.stats().commandsIssued == 1u &&
              mission.continuation().native.wizards->controllers.at(1).active.has_value() &&
              mission.continuation().native.wizards->controllers.at(1).active->spell == 41u,
          "Kind 58 scripted cast with ManaBoost must install Cure (41) onto AI wizard");

  // Checkpoint round-trip mid-scripted-cast, then step until Cure heals Lucan.
  const Bytes cp = mission.exportCheckpointBytes();
  ScenarioRunner resumeRunner(script, areas, ScenarioDiplomacyState::fromRegion(region), rcfg);
  auto resumed = CampaignMissionSession::fromCheckpointBytes(profile, std::move(resumeRunner), cp);
  for (int t = 0; t < 40; ++t) {
    (void)mission.step();
    (void)resumed.step();
  }
  require(mission.continuation().native.wizards->casts >= 1u &&
              mission.continuation().world.creatures.at(1).ai.health > 40u,
          "AI wizard Lucan must execute scripted Cure (41) and restore HP");
  require(resumed.continuation().world.creatures.at(1).ai.health ==
              mission.continuation().world.creatures.at(1).ai.health &&
              resumed.continuation().native.wizards->casts ==
              mission.continuation().native.wizards->casts,
          "Kind 58 scripted AI cast checkpoint restore must match live outcome");
}

void testGroup1Pe32MissionOutcomeAndEvtParity(const std::filesystem::path &installRoot) {
  RealmBattleRequest req;
  req.realm = "Celtic/Forest";
  req.section = "CFsec01";
  req.summonRoster = {10u};
  req.poolCapacity = 16u;
  req.startingMana = 100u;
  req.humanPlayer = true;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = false;
  const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));

  ScenarioAreaIndex areas;
  areas.setMapDimensions(profile.initial.world.dimensions.x, profile.initial.world.dimensions.y);
  areas.addArea("AllySpot", {8, 8, 2}, {10, 10, 5});

  RealmScenarioRegion region;
  region.id = 96;
  region.name = "Group 1 Mission Outcome Parity";
  region.armies.push_back({0, "Cornelius", 0, {ArmyRelation::self, ArmyRelation::friendly}});
  region.armies.push_back({1, "Allies", 2, {ArmyRelation::friendly, ArmyRelation::self}});

  // 1. 0x0056c290: Non-player KeyCharacter=True death triggers MissionOutcome::defeat,
  //    while non-key death and already-exited KeyCharacter death do not.
  {
    ScenarioScript script;
    {
      ScenarioEvent ev;
      ev.id = 1;
      ev.type = ScenarioEventType::deployment;
      ev.deployment.deployedCharacter = "Lucan";
      ev.deployment.deployedArmy = "Allies";
      ev.deployment.deploymentType = "LOCATION";
      ev.deployment.deploymentLocation = "AllySpot";
      ev.deployment.creatureType = 10;
      ev.deployment.keyCharacter = true;
      script.events.push_back(ev);
    }
    {
      ScenarioEvent ev;
      ev.id = 2;
      ev.type = ScenarioEventType::deployment;
      ev.deployment.deployedCharacter = "Redshirt";
      ev.deployment.deployedArmy = "Allies";
      ev.deployment.deploymentType = "LOCATION";
      ev.deployment.deploymentLocation = "AllySpot";
      ev.deployment.creatureType = 10;
      ev.deployment.keyCharacter = false;
      script.events.push_back(ev);
    }

    ScenarioRunnerConfig rcfg;
    rcfg.autoCompleteDialogue = true;
    CampaignMissionConfig mcfg;
    mcfg.playerName = "Cornelius";
    mcfg.playerArmy = "Cornelius";
    mcfg.startEnemyWizardDormant = true;

    ScenarioRunner runner(script, areas, ScenarioDiplomacyState::fromRegion(region), rcfg);
    auto mission = CampaignMissionSession::create(profile, 81u, std::move(runner), mcfg);
    (void)mission.step();
    require(mission.findActor("Lucan") != nullptr && mission.findActor("Lucan")->keyCharacter,
            "Lucan must be deployed with keyCharacter=true");
    require(mission.findActor("Redshirt") != nullptr && !mission.findActor("Redshirt")->keyCharacter,
            "Redshirt must be deployed with keyCharacter=false");

    // Non-key ally dying must keep mission inProgress.
    require(mission.defeatActor("Redshirt"), "defeat non-key ally");
    require(mission.outcome() == MissionOutcome::inProgress,
            "non-key ally death must not trigger mission defeat");

    // KeyCharacter ally dying MUST trigger MissionOutcome::defeat with authentic STR_01 message.
    require(mission.defeatActor("Lucan"), "defeat KeyCharacter Lucan");
    require(mission.outcome() == MissionOutcome::defeat,
            "0x0056c290 non-player KeyCharacter death must trigger mission defeat");
    require(mission.defeatReason() == "You let Lucan die.",
            "0x0056c379 defeat reason must match STR_01 'You let %s die.'");

    // KeyCharacter who safely exited through portal before battle end must NOT trigger defeat.
    ScenarioRunner runner2(script, areas, ScenarioDiplomacyState::fromRegion(region), rcfg);
    auto mission2 = CampaignMissionSession::create(profile, 82u, std::move(runner2), mcfg);
    (void)mission2.step();
    require(mission2.exitActorThroughPortal("Lucan"), "Lucan exits via portal");
    (void)mission2.step();
    require(mission2.outcome() == MissionOutcome::inProgress,
            "exited KeyCharacter (status 4) must not trigger mission defeat");
  }

  // 2. 0x0056c7a0: Cornelius portal exit gate blocks victory & triggers defeat if required
  //    objectives remain incomplete, and grants victory once objectives complete.
  {
    ScenarioScript script;
    {
      ScenarioEvent ev;
      ev.id = 46;
      ev.type = ScenarioEventType::none;
      ev.conditions.flagSet = 10;
      script.events.push_back(ev);
    }
    {
      ScenarioEvent ev;
      ev.id = 160;
      ev.type = ScenarioEventType::dialogue;
      ev.incompleteIds = {46};
      ev.conditions.dependentCharacter = "Cornelius";
      ev.conditions.dependentCharacterStatus = "EXITED_FROM_BATTLE";
      ev.dialogue.speakingCharacter = "Cornelius";
      ev.dialogue.speakerStatus = "EXITED_FROM_BATTLE";
      ev.dialogue.speech = "Lucan was not freed.";
      script.events.push_back(ev);
    }

    ScenarioRunnerConfig rcfg;
    rcfg.autoCompleteDialogue = false;
    CampaignMissionConfig mcfg;
    mcfg.playerName = "Cornelius";
    mcfg.playerArmy = "Cornelius";
    mcfg.startEnemyWizardDormant = true;

    // Case A: Cornelius exits portal WITHOUT completing Event 46 -> DEFEAT!
    {
      ScenarioRunner runner(script, areas, ScenarioDiplomacyState::fromRegion(region), rcfg);
      auto mission = CampaignMissionSession::create(profile, 83u, std::move(runner), mcfg);
      (void)mission.step();
      require(mission.exitActorThroughPortal("Cornelius"), "Cornelius enters exit portal");
      require(mission.outcome() == MissionOutcome::defeat,
              "0x0056c7a0 must defeat mission when Cornelius exits without freeing Lucan");
      require(mission.defeatReason() == "Lucan was not freed.",
              "0x0056c7a0 must capture concatenated defeat speech");
      // Subsequent step must stay defeated (never flip back to victory!).
      (void)mission.step();
      require(mission.outcome() == MissionOutcome::defeat,
              "mission must remain defeated after subsequent step");
    }

    // Case B: Event 46 completed before Cornelius exits -> VICTORY!
    {
      ScenarioRunner runner(script, areas, ScenarioDiplomacyState::fromRegion(region), rcfg);
      runner.setFlag(10, true);
      auto mission = CampaignMissionSession::create(profile, 84u, std::move(runner), mcfg);
      (void)mission.step();
      require(mission.runner().isCompleted(46), "Event 46 completed");
      require(mission.exitActorThroughPortal("Cornelius"), "Cornelius enters exit portal");
      require(mission.outcome() == MissionOutcome::victory,
              "0x0056c7a0 must grant victory once Event 46 is complete");
    }
  }

  // 3. 0x0056c060: Headless tutorial dialogue auto-dismissal & transient InterfaceCommand.
  {
    ScenarioScript script;
    {
      ScenarioEvent ev;
      ev.id = 29;
      ev.type = ScenarioEventType::dialogue;
      ev.dialogue.speakingCharacter = "Hermes";
      ev.dialogue.speech = "Select spell 14.";
      ev.conditions.tutorialCommand = "SPELL_SELECTED";
      ev.conditions.tutorialSpell = 14;
      script.events.push_back(ev);
    }
    {
      ScenarioEvent ev;
      ev.id = 93;
      ev.type = ScenarioEventType::flag;
      ev.completeIds = {29};
      ev.conditions.interfaceCommand = "ROOF_REMOVAL";
      ev.flag.setFlag = 21;
      script.events.push_back(ev);
    }

    ScenarioRunnerConfig rcfg;
    rcfg.autoCompleteDialogue = false;
    CampaignMissionConfig mcfg;
    mcfg.playerName = "Cornelius";
    mcfg.playerArmy = "Cornelius";
    mcfg.startEnemyWizardDormant = true;

    ScenarioRunner runner(script, areas, ScenarioDiplomacyState::fromRegion(region), rcfg);
    auto mission = CampaignMissionSession::create(profile, 85u, std::move(runner), mcfg);
    (void)mission.step();
    require(mission.pausedForDialogue() && mission.pendingDialogue().has_value() &&
                mission.pendingDialogue()->eventId == 29u,
            "tutorial dialogue 29 must pause mission");
    require(mission.highlightedTutorialSpell().has_value() &&
                *mission.highlightedTutorialSpell() == 14,
            "0x005680d3 SPELL_SELECTED tutorial dialogue must latch highlightedTutorialSpell=14");

    // Wrong spell does not dismiss
    const auto miss = mission.dispatchInterfaceCommand("SPELL_SELECTED", 71);
    require(!miss.dismissedDialogueEventId.has_value() && mission.pausedForDialogue(),
            "wrong spell must not auto-dismiss tutorial dialogue");
    require(mission.highlightedTutorialSpell().has_value() &&
                *mission.highlightedTutorialSpell() == 14,
            "wrong spell selection must preserve highlightedTutorialSpell=14");

    // Right spell auto-dismisses headlessly (without Qt)
    const auto hit = mission.dispatchInterfaceCommand("SPELL_SELECTED", 14);
    require(hit.dismissedDialogueEventId == 29u && !mission.pausedForDialogue() &&
                mission.runner().isCompleted(29),
            "0x0056c060 must auto-dismiss matching tutorial dialogue headlessly");

    // Transient ROOF_REMOVAL fires Event 93 immediately and sets flag 21
    const auto roof = mission.dispatchInterfaceCommand("ROOF_REMOVAL");
    require(roof.triggeredActions.size() == 1u && mission.runner().hasFlag(21) &&
                !mission.runner().hasTutorialWatch(),
            "0x0056c060 must transiently fire InterfaceCommand event and clear tutorial watch");
  }
}

void testKind5ScriptedArtefactInteractions(const std::filesystem::path &installRoot) {
  // Test Kind-5 scripted artefact interactions (GiveArtefact + TargetCharacter,
  // DropArtefact at destination, DestinationType=ARTEFACT pickup, and MNMMIS01 v3 cold resume).
  {
    RealmBattleRequest req;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = {1u, 5u, 10u};
    req.poolCapacity = 16;
    req.startingMana = 150;
    req.humanPlayer = true;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.difficulty = 1u;

    const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));
    const auto p0 = profile.initial.world.creatures[0].ai.position;
    const int maxX = std::max(4, profile.initial.world.dimensions.x - 4);
    const Point giverPos{std::clamp(p0.x + 6, 2, maxX), p0.y, p0.z};
    const Point dropperPos{std::clamp(p0.x + 5, 2, maxX),
                           std::clamp(p0.y + 2, 2, profile.initial.world.dimensions.y - 3), p0.z};
    const Point dropTargetPos{std::clamp(p0.x + 2, 2, maxX),
                              std::clamp(p0.y + 2, 2, profile.initial.world.dimensions.y - 3), p0.z};

    ScenarioAreaIndex areas;
    areas.addArea("GiverSpawn", giverPos, giverPos);
    areas.addArea("DropperSpawn", dropperPos, dropperPos);
    areas.addArea("DropHere", dropTargetPos, dropTargetPos);

    ScenarioDiplomacyState dip;
    dip.addArmy("Cornelius", 0);
    dip.addArmy("Twigkindle", 1);
    dip.addArmy("Kay", 1);
    dip.setRelation("Cornelius", "Twigkindle", ArmyRelation::friendly, true);
    dip.setRelation("Cornelius", "Kay", ArmyRelation::friendly, true);
    dip.setRelation("Twigkindle", "Kay", ArmyRelation::friendly, true);

    ScenarioScript script;
    // Event 1: Deploy Twigkindle carrying artefact 26 (Seven League Boots)
    {
      ScenarioEvent ev;
      ev.id = 1;
      ev.valid = true;
      ev.type = ScenarioEventType::deployment;
      ev.numberOfActions = 1;
      ev.timeElapsed = 1;
      ev.deployment.deployedCharacter = "Twigkindle";
      ev.deployment.deployedArmy = "Twigkindle";
      ev.deployment.deploymentLocation = "GiverSpawn";
      ev.deployment.creatureType = 1; // Brownie
      ev.deployment.artefacts = {26};
      script.events.push_back(ev);
    }
    // Event 2: Deploy Sir Kay carrying artefact 19 (for DropArtefact)
    {
      ScenarioEvent ev;
      ev.id = 2;
      ev.valid = true;
      ev.type = ScenarioEventType::deployment;
      ev.numberOfActions = 1;
      ev.timeElapsed = 1;
      ev.deployment.deployedCharacter = "Kay";
      ev.deployment.deployedArmy = "Kay";
      ev.deployment.deploymentLocation = "DropperSpawn";
      ev.deployment.creatureType = 5;
      ev.deployment.artefacts = {19};
      script.events.push_back(ev);
    }
    // Event 3: CelticScript6 EVENT_24 pattern — GiveArtefact=True + TargetCharacter=Cornelius
    // Must walk over and transfer artefact 26 (NOT attack Cornelius!).
    {
      ScenarioEvent ev;
      ev.id = 3;
      ev.valid = true;
      ev.type = ScenarioEventType::command;
      ev.numberOfActions = 1;
      ev.timeElapsed = 20;
      ev.command.commandCharacter = "Twigkindle";
      ev.command.destinationType = "CHARACTER";
      ev.command.destinationCharacter = "Cornelius";
      ev.command.targetCharacter = "Cornelius";
      ev.command.commandArtefact = 26;
      ev.command.giveArtefact = true;
      script.events.push_back(ev);
    }
    // Event 4: Follow-up gate verifying Cornelius now possesses artefact 26 (CelticScript6 EVENT_25).
    {
      ScenarioEvent ev;
      ev.id = 4;
      ev.valid = true;
      ev.type = ScenarioEventType::experience;
      ev.numberOfActions = 1;
      ev.completeIds = {3};
      ev.conditions.dependentArtefact = 26;
      ev.conditions.artefactStatus = "POSSESSED";
      ev.conditions.possessingArmy = "Cornelius";
      ev.experience.experiencePoints = 15;
      ev.experience.experienceCharacter = "Cornelius";
      script.events.push_back(ev);
    }
    // Event 5: CelticScript5 pattern — Kay walks to DropHere and drops artefact 19.
    {
      ScenarioEvent ev;
      ev.id = 5;
      ev.valid = true;
      ev.type = ScenarioEventType::command;
      ev.numberOfActions = 1;
      ev.timeElapsed = 20;
      ev.command.commandCharacter = "Kay";
      ev.command.destinationType = "LOCATION";
      ev.command.destinationLocation = "DropHere";
      ev.command.commandArtefact = 19;
      ev.command.dropArtefact = true;
      script.events.push_back(ev);
    }
    // Event 6: MedievalScript13 EVENT_37 pattern — Kay picks up ground artefact 19.
    {
      ScenarioEvent ev;
      ev.id = 6;
      ev.valid = true;
      ev.type = ScenarioEventType::command;
      ev.numberOfActions = 1;
      ev.completeIds = {5};
      ev.timeElapsed = 120;
      ev.command.commandCharacter = "Kay";
      ev.command.destinationType = "ARTEFACT";
      ev.command.destinationArtefact = 19;
      ev.conditions.rangeToArtefact = 15;
      script.events.push_back(ev);
    }

    CampaignMissionConfig cfg;
    cfg.playerName = "Cornelius";
    cfg.playerArmy = "Cornelius";
    cfg.startEnemyWizardDormant = true;

    ScenarioRunnerConfig rcfg;
    rcfg.autoCompleteDialogue = true;
    ScenarioRunner runner(script, areas, dip, rcfg);

    auto mission = CampaignMissionSession::create(profile, 77u, runner, cfg);
    const unsigned initialCornHp =
        mission.continuation().world.creatures[0].ai.health;

    // Step to tick 22 so Events 3 & 5 enqueue pending Kind 5 interactions mid-travel.
    for (int t = 0; t < 22; ++t)
      (void)mission.step();
    require(!mission.pendingInteractions().empty(),
            "Kind 5 GiveArtefact/DropArtefact must queue pending travel interactions");

    // Cold-resume mid-interaction via MNMMIS01 v3 checkpoint!
    const auto midBytes = mission.exportCheckpointBytes();
    const auto decodedMid = decodeMissionCheckpoint(midBytes);
    require(decodedMid.pendingInteractions.size() == mission.pendingInteractions().size(),
            "MNMMIS01 v3 checkpoint must preserve pending Kind 5 interactions");
    auto resumed = CampaignMissionSession::fromCheckpointBytes(
        profile, ScenarioRunner(script, areas, dip, rcfg), midBytes);

    bool sawGroundDrop19 = false;
    for (int t = 0; t < 160; ++t) {
      (void)resumed.step();
      for (const auto &obj : resumed.continuation().native.worldObjects) {
        if (obj.active && obj.objectType == 19u)
          sawGroundDrop19 = true;
      }
    }

    const auto *corn = resumed.findActor("Cornelius");
    const auto *twig = resumed.findActor("Twigkindle");
    const auto *kay = resumed.findActor("Kay");
    require(corn && twig && kay, "Kind 5 test actors must remain registered");
    require(resumed.continuation().world.creatures[0].ai.health == initialCornHp,
            "GiveArtefact + TargetCharacter must NOT attack Cornelius");
    require(std::find(corn->artefacts.begin(), corn->artefacts.end(), 26) !=
                corn->artefacts.end(),
            "Kind 5 GiveArtefact must transfer artefact 26 to Cornelius");
    require(std::find(twig->artefacts.begin(), twig->artefacts.end(), 26) ==
                twig->artefacts.end(),
            "Kind 5 GiveArtefact must remove artefact 26 from Twigkindle");
    require(resumed.runner().isCompleted(4) && resumed.totalExperience() >= 15,
            "Follow-up POSSESSED event 4 must fire after GiveArtefact transfer");
    require(sawGroundDrop19,
            "Kind 5 DropArtefact must spawn ground NativeWorldObject 19 on arrival");
    require(std::find(kay->artefacts.begin(), kay->artefacts.end(), 19) !=
                kay->artefacts.end(),
            "Kind 5 DestinationType=ARTEFACT must pick up artefact 19 into Kay's inventory");
    require(std::find(corn->artefacts.begin(), corn->artefacts.end(), 19) ==
                corn->artefacts.end(),
            "NPC artefact pickup must NOT falsely credit artefact 19 to Cornelius");
  }
}

void testGroup2TutorialAndSlice1BRegressions(const std::filesystem::path &installRoot) {
  // Group 2 (100-249 B): Tutorial restriction gate (0x0056c1b0), TriggerType10
  // dialogue chaining (0x00568100), and EVT trap animated-tile flag clear (0x004f2eb0).
  {
    RealmBattleRequest req;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = {1u, 10u};
    req.poolCapacity = 8;
    req.startingMana = 100;
    req.humanPlayer = true;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = false;
    req.difficulty = 1u;

    const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));
    const auto p0 = profile.initial.world.creatures[0].ai.position;
    const Point trapCell{std::clamp(p0.x + 2, 2, profile.initial.world.dimensions.x - 3),
                         p0.y, p0.z};

    ScenarioAreaIndex areas;
    areas.addArea("AnimTrapCell", trapCell, trapCell);

    ScenarioDiplomacyState dip;
    dip.addArmy("Cornelius", 0);

    ScenarioScript script;
    // Event 1: Tutorial dialogue restricting SPELL_CAST to spell 14
    {
      ScenarioEvent ev;
      ev.id = 1;
      ev.valid = true;
      ev.type = ScenarioEventType::dialogue;
      ev.dialogue.speakingCharacter = "Hermes";
      ev.dialogue.speech = "Cast Brownie.";
      ev.conditions.tutorialCommand = "SPELL_CAST";
      ev.conditions.tutorialSpell = 14;
      script.events.push_back(ev);
    }
    // Event 2: Chained dialogue (Complete1=1, PrePause=0)
    {
      ScenarioEvent ev;
      ev.id = 2;
      ev.valid = true;
      ev.type = ScenarioEventType::dialogue;
      ev.completeIds = {1};
      ev.dialogue.speakingCharacter = "Hermes";
      ev.dialogue.speech = "Chained next dialogue.";
      script.events.push_back(ev);
    }
    // Event 3: DESTRUCTION terrain trap on AnimTrapCell (Complete1=2)
    {
      ScenarioEvent ev;
      ev.id = 3;
      ev.valid = true;
      ev.type = ScenarioEventType::trap;
      ev.completeIds = {2};
      ev.trap.trapTarget = "LOCATION";
      ev.trap.trapTargetLocation = "AnimTrapCell";
      ev.trap.terrainEvent = "DESTRUCTION";
      script.events.push_back(ev);
    }

    ScenarioRunnerConfig rcfg;
    rcfg.autoCompleteDialogue = false;
    CampaignMissionConfig mcfg;
    mcfg.playerName = "Cornelius";
    mcfg.playerArmy = "Cornelius";
    mcfg.startEnemyWizardDormant = true;

    Profile modProfile = profile;
    const auto dims = modProfile.initial.world.dimensions;
    const std::size_t cellIdx =
        (static_cast<std::size_t>(trapCell.z) * static_cast<std::size_t>(dims.y) +
         static_cast<std::size_t>(trapCell.y)) *
            static_cast<std::size_t>(dims.x) +
        static_cast<std::size_t>(trapCell.x);
    modProfile.initial.native.cells[cellIdx].flags = static_cast<std::uint16_t>(
        modProfile.initial.native.cells[cellIdx].flags | mnm::game::kPe32MapCellFlagAnimated);

    auto mission = CampaignMissionSession::create(
        modProfile, 91u, ScenarioRunner(script, areas, dip, rcfg), mcfg);

    require((mission.continuation().native.cells[cellIdx].flags &
             mnm::game::kPe32MapCellFlagAnimated) != 0u,
            "animated bit 0x0008 seeded on target cell");

    // Tick 1: Event 1 tutorial dialogue opens and restricts SPELL_CAST != 14.
    const auto r1 = mission.step();
    require(r1.pausedForDialogue && r1.pendingDialogueEventId == 1u,
            "Event 1 tutorial dialogue must pause mission");
    require(!mission.isInterfaceCommandRestricted("SPELL_CAST", 14, -1),
            "0x0056c1b0 allows matching SPELL_CAST(14)");
    require(mission.isInterfaceCommandRestricted("SPELL_CAST", 71, -1),
            "0x0056c1b0 restricts non-matching SPELL_CAST(71)");

    // Acknowledge Event 1 via 0x00568100 dialogue chain -> immediately chains Event 2!
    const auto chain = mission.acknowledgeDialogueAndChain(1u, false);
    require(chain.keepDialogueBoxOpen && chain.chainedActions.size() == 1u &&
                chain.chainedActions[0].eventId == 2u &&
                mission.runner().pendingDialogueEventId() == 2u,
            "0x00568100 acknowledgeDialogueAndChain immediately chains Event 2");

    // Acknowledge Event 2 and step -> Event 3 DESTRUCTION trap clears bit 0x0008 (0x004f2eb0).
    require(mission.acknowledgeDialogue(2u), "ack chained Event 2");
    (void)mission.step();
    require(mission.runner().isCompleted(3u), "Event 3 DESTRUCTION trap completed");
    require((mission.continuation().native.cells[cellIdx].flags &
             mnm::game::kPe32MapCellFlagAnimated) == 0u,
            "0x0056a542 -> 0x004f2eb0 DESTRUCTION trap must clear animated flag bit 0x0008");

    // Slice 1B EVT Script VM fixes:
    //   - applyExperience ItemGained awards live wizard ingredient (Celtic2 E40 / Celtic4 E43)
    //   - applyTerrainTrap CREATION selects rotated terrainDef variant (+0x84/+0x90/+0x8c/+0x88)
    //     without setting 0x4000, and runs sequentially with PoisonCharacter
    //   - applyDeployment wires Equipment=BOW, Artefact1 -> actor.inventory, WanderMode -> roamKind
    //   - buildWorldView projects unspawned script roster as ALIVE_IN_CAMPAIGN
    {
      ScenarioScript s1bScript;
      ScenarioAreaIndex s1bAreas;
      const auto &baseCont = profile.initial;
      const auto s1bDims = baseCont.world.dimensions;
      const Point createPt = trapCell; // Open cell with initial (flags & 0x4000) == 0
      // Section rotation 1 -> must select terrainDef +0x90 variant!
      s1bAreas.addArea("RotatedWall", createPt, createPt, /*sectionRotation=*/1);
      s1bAreas.addArea("AllySpawn", {std::min(s1bDims.x - 2, 5), std::min(s1bDims.y - 2, 5), 1},
                       {std::min(s1bDims.x - 2, 5), std::min(s1bDims.y - 2, 5), 1}, 0);

      // Event 1: EXPERIENCE with ItemGained=2 (Tincal)
      {
        ScenarioEvent ev;
        ev.id = 1;
        ev.type = ScenarioEventType::experience;
        ev.experience.experiencePoints = 40;
        ev.experience.experienceCharacter = "Cornelius";
        ev.conditions.itemGained = 2;
        s1bScript.events.push_back(ev);
      }
      // Event 2: DEPLOYMENT gated by ALIVE_IN_CAMPAIGN (unspawned roster character)
      //          with Equipment=BOW, Artefact1=16, WanderMode=2
      {
        ScenarioEvent ev;
        ev.id = 2;
        ev.type = ScenarioEventType::deployment;
        ev.conditions.dependentCharacter = "Galahad";
        ev.conditions.dependentCharacterStatus = "ALIVE_IN_CAMPAIGN";
        ev.deployment.deployedCharacter = "Galahad";
        ev.deployment.deployedArmy = "Cornelius";
        ev.deployment.deploymentLocation = "AllySpawn";
        ev.deployment.creatureType = 10;
        ev.deployment.equipment = "BOW";
        ev.deployment.artefacts = {16};
        ev.deployment.wanderMode = 2;
        s1bScript.events.push_back(ev);
      }
      // Find a real TTD terrain kind with distinct rotation-1 (+0x90) variant so we
      // test 0x0056a429 against immutable authentic Celtic Forest TTD data.
      std::uint16_t rotBaseKind = 1u;
      std::uint16_t expectedRot1Kind = 1u;
      for (std::size_t k = 1u; k < profile.native.terrain.size(); ++k) {
        const auto *raw = profile.native.terrain[k].unknown_00.data();
        std::int32_t t84 = 0, t88 = 0, t8c = 0, t90 = 0;
        std::memcpy(&t84, raw + 0x84, sizeof(t84));
        std::memcpy(&t88, raw + 0x88, sizeof(t88));
        std::memcpy(&t8c, raw + 0x8c, sizeof(t8c));
        std::memcpy(&t90, raw + 0x90, sizeof(t90));
        if (t90 > 0 && static_cast<std::size_t>(t90) < profile.native.terrain.size() &&
            t90 != static_cast<std::int32_t>(k)) {
          rotBaseKind = static_cast<std::uint16_t>(k);
          expectedRot1Kind = static_cast<std::uint16_t>(t90);
          break;
        }
      }

      // Event 3: TRAP combining CREATION (rotated tile variant) + PoisonCharacter on Cornelius
      {
        ScenarioEvent ev;
        ev.id = 3;
        ev.type = ScenarioEventType::trap;
        ev.completeIds = {2};
        ev.trap.trapTarget = "CHARACTER";
        ev.trap.trapTargetCharacter = "Cornelius";
        ev.trap.trapTargetLocation = "RotatedWall";
        ev.trap.terrainEvent = "CREATION";
        ev.trap.createdTerrain = static_cast<std::int32_t>(rotBaseKind);
        ev.trap.poisonCharacter = 15;
        s1bScript.events.push_back(ev);
      }

      ScenarioDiplomacyState s1bDip;
      s1bDip.addArmy("Cornelius", 0);
      ScenarioRunnerConfig s1bRcfg;
      s1bRcfg.autoCompleteDialogue = true;
      CampaignMissionConfig s1bMcfg;
      s1bMcfg.playerName = "Cornelius";
      s1bMcfg.playerArmy = "Cornelius";
      s1bMcfg.startEnemyWizardDormant = true;

      auto s1bMission = CampaignMissionSession::create(
          profile, 97u, ScenarioRunner(s1bScript, s1bAreas, s1bDip, s1bRcfg), s1bMcfg);
      (void)s1bMission.step();

      require(s1bMission.awardedIngredients().count(2u) == 1u,
              "applyExperience ItemGained=2 must award live ingredient 2");
      require(s1bMission.runner().isCompleted(2u),
              "unspawned script roster character must satisfy ALIVE_IN_CAMPAIGN");
      const auto *galahad = s1bMission.findActor("Galahad");
      require(galahad != nullptr && galahad->slot < s1bMission.continuation().world.creatures.size(),
              "Galahad deployed via ALIVE_IN_CAMPAIGN");
      const auto &gCreature = s1bMission.continuation().world.creatures[galahad->slot];
      require(gCreature.rangedDistance ==
                  static_cast<unsigned>(mnm::game::kPe32ScythianBowDefaultRangeTiles),
              "Equipment=BOW must configure Scythian Bow range");
      bool hasInvArt16 = false;
      for (const auto &sl : gCreature.inventory) {
        if (sl.available && sl.kind == 16u)
          hasInvArt16 = true;
      }
      require(hasInvArt16, "DEPLOYMENT Artefact1=16 must populate creature inventory");
      require(galahad->slot < s1bMission.continuation().execution.size() &&
                  s1bMission.continuation().execution[galahad->slot].roamKind == 2,
              "DEPLOYMENT WanderMode=2 must populate roamKind");

      require(s1bMission.runner().isCompleted(3u), "Event 3 CREATION+Poison trap completed");
      const std::size_t cIdx =
          (static_cast<std::size_t>(createPt.z) * static_cast<std::size_t>(s1bDims.y) +
           static_cast<std::size_t>(createPt.y)) *
              static_cast<std::size_t>(s1bDims.x) +
          static_cast<std::size_t>(createPt.x);
      require(s1bMission.continuation().native.cells[cIdx].kind == expectedRot1Kind,
              "0x0056a429 CREATION trap at sectionRotation=1 must write terrainDef +0x90 variant");
      require((s1bMission.continuation().native.cells[cIdx].flags & 0x4000u) == 0u,
              "0x0056a466 CREATION trap must NOT set 0x4000 map-border seal bit");
      require(!s1bMission.continuation().maintenance.empty() &&
                  s1bMission.continuation().maintenance[0].status8d5 == 0u,
              "0x0056a6a9 TerrainEvent CREATION jumps to 0x0056a07c CompleteEvent and skips PoisonCharacter");
    }

    // 14. Exact Chaos.exe 0x0056c290 ScriptManager::OnActorDeath:
    //     A hostile KeyCharacter with a PortalCharacter Death Portal (e.g. GreekScript3
    //     EVENT_1/33 Ariadne) must NOT trigger mission defeat upon death; instead, the
    //     Death Portal opens and transitions them to EXITED_FROM_BATTLE after 25 ticks,
    //     while a KeyCharacter WITHOUT a Death Portal still triggers mission defeat.
    {
      ScenarioAreaIndex dpAreas;
      const auto dims = profile.initial.world.dimensions;
      dpAreas.setMapDimensions(dims.x, dims.y);
      dpAreas.addArea("RivalSpawn", {12, 12, 2}, {14, 14, 4});
      dpAreas.addArea("AllySpawn", {8, 8, 2}, {10, 10, 4});

      ScenarioScript dpScript;
      {
        ScenarioEvent ev;
        ev.id = 1;
        ev.type = ScenarioEventType::deployment;
        ev.deployment.deployedCharacter = "Ariadne";
        ev.deployment.deployedArmy = "Ariadne";
        ev.deployment.deploymentLocation = "RivalSpawn";
        ev.deployment.wizard = true;
        ev.deployment.keyCharacter = true;
        dpScript.events.push_back(ev);
      }
      {
        ScenarioEvent ev;
        ev.id = 2;
        ev.type = ScenarioEventType::portal;
        ev.conditions.dependentCharacter = "Ariadne";
        ev.conditions.dependentCharacterStatus = "DEAD_IN_BATTLE";
        ev.portal.portalPosition = "CHARACTER";
        ev.portal.portalCharacter = "Ariadne";
        dpScript.events.push_back(ev);
      }
      {
        ScenarioEvent ev;
        ev.id = 3;
        ev.type = ScenarioEventType::dialogue;
        ev.conditions.dependentCharacter = "Ariadne";
        ev.conditions.dependentCharacterStatus = "EXITED_FROM_BATTLE";
        ev.dialogue.speakingCharacter = "Ariadne";
        ev.dialogue.speakerStatus = "EXITED_FROM_BATTLE";
        ev.dialogue.speech = "My father will hear of this!";
        dpScript.events.push_back(ev);
      }
      {
        ScenarioEvent ev;
        ev.id = 4;
        ev.type = ScenarioEventType::deployment;
        ev.deployment.deployedCharacter = "Lucan";
        ev.deployment.deployedArmy = "Cornelius";
        ev.deployment.deploymentLocation = "AllySpawn";
        ev.deployment.creatureType = 10;
        ev.deployment.keyCharacter = true;
        dpScript.events.push_back(ev);
      }

      ScenarioDiplomacyState dpDip;
      dpDip.addArmy("Cornelius", 0);
      dpDip.addArmy("Ariadne", 5);
      dpDip.setRelation("Cornelius", "Ariadne", ArmyRelation::enemy);
      ScenarioRunnerConfig dpRcfg;
      dpRcfg.autoCompleteDialogue = true;
      CampaignMissionConfig dpMcfg;
      dpMcfg.playerName = "Cornelius";
      dpMcfg.playerArmy = "Cornelius";
      dpMcfg.startEnemyWizardDormant = true;

      auto dpMission = CampaignMissionSession::create(
          profile, 101u, ScenarioRunner(dpScript, dpAreas, dpDip, dpRcfg), dpMcfg);
      (void)dpMission.step();
      require(dpMission.findActor("Ariadne") != nullptr &&
                  dpMission.findActor("Ariadne")->keyCharacter,
              "Ariadne deployed with KeyCharacter=True");
      require(dpMission.defeatActor("Ariadne"), "Ariadne defeated");
      require(dpMission.outcome() == MissionOutcome::inProgress,
              "0x0056c290: KeyCharacter with pending Death Portal must not trigger defeat");
      require(dpMission.runner().hasExitedEventFor("Ariadne"),
              "RBF-15: ScenarioRunner detects Ariadne EXITED_FROM_BATTLE escape dialogue");
      bool sawUprightEscape = false;
      bool sawRippleVanish = false;
      const unsigned ariadneSlot = dpMission.findActor("Ariadne")->slot;
      for (int t = 0; t < 27; ++t) {
        (void)dpMission.step();
        require(dpMission.outcome() == MissionOutcome::inProgress,
                "0x0056c290: KeyCharacter exiting through Death Portal must stay inProgress");
        const auto &cNow = dpMission.continuation();
        if (t == 2 && ariadneSlot < cNow.world.creatures.size()) {
          const auto &w = cNow.world.creatures[ariadneSlot];
          if (w.ai.active && w.ai.health >= 1u && w.mode == 3)
            sawUprightEscape = true;
        }
        if (t == 17 && ariadneSlot < cNow.maintenance.size() &&
            cNow.maintenance[ariadneSlot].status8cd == -1) {
          sawRippleVanish = true;
        }
      }
      require(sawUprightEscape && sawRippleVanish,
              "RBF-15: escaping boss stays upright (health>=1) and runs PRINTFX_8 vanish before exit");
      require(!dpMission.portals().empty(), "Ariadne Death Portal opened");
      require(dpMission.findActor("Ariadne")->exited,
              "Ariadne transitioned to EXITED_FROM_BATTLE via Death Portal");
      require(dpMission.continuation().world.creatures[ariadneSlot].ai.health >= 1u &&
                  !dpMission.continuation().world.creatures[ariadneSlot].ai.active,
              "RBF-15: escaping boss dematerializes without corpse health==0");
      require(dpMission.runner().isCompleted(3u),
              "Ariadne EXITED_FROM_BATTLE dialogue fired after Death Portal");

      // RBF-15 oracle parity opt-in: strictPe32BossDeathPortal=true preserves raw health==0.
      {
        CampaignMissionConfig strictMcfg = dpMcfg;
        strictMcfg.strictPe32BossDeathPortal = true;
        auto strictDp = CampaignMissionSession::create(
            profile, 101u, ScenarioRunner(dpScript, dpAreas, dpDip, dpRcfg), strictMcfg);
        (void)strictDp.step();
        require(strictDp.defeatActor("Ariadne"), "strict Ariadne defeated");
        (void)strictDp.step();
        const unsigned sSlot = strictDp.findActor("Ariadne")->slot;
        require(strictDp.continuation().world.creatures[sSlot].ai.health == 0u,
                "RBF-15 strictPe32BossDeathPortal preserves raw PE32 health==0 during exit delay");
      }

      // Contrast: KeyCharacter Lucan WITHOUT a Death Portal must still trigger mission defeat.
      require(dpMission.defeatActor("Lucan"), "Lucan defeated");
      require(dpMission.outcome() == MissionOutcome::defeat,
              "0x0056c290: KeyCharacter without Death Portal must trigger mission defeat");

      // RBF-14: Scattered boss death portal (RangeFromCharacter > 0) landing inside a
      // solid impassable wall block must snap to a legal ground tile by default, while
      // strictPe32PortalScatter=true reproduces the raw impassable scattered cell.
      {
        ScenarioScript scScript;
        {
          ScenarioEvent ev;
          ev.id = 1;
          ev.type = ScenarioEventType::portal;
          ev.portal.portalPosition = "CHARACTER";
          ev.portal.portalCharacter = "Cornelius";
          ev.conditions.rangeFromCharacter = "15";
          scScript.events.push_back(ev);
        }
        // Pick a seed whose RangeFromCharacter=15 scatter lands inside a reachable
        // region >= 3 tiles from Cornelius so surrounding it with a 5x5 solid wall
        // leaves strictPe32PortalScatter=true stranded on the impassable cell (dxy > 1)
        // while RBF-14 (strictPe32PortalScatter=false) rescues it to a legal ground stand.
        const auto p0 = profile.initial.world.creatures[0].ai.position;
        const auto wDims = profile.initial.world.dimensions;
        std::uint16_t solidKind = 1u;
        for (std::size_t k = 1u; k < profile.native.terrain.size(); ++k) {
          if (profile.native.terrain[k].classification_94 == 16u) {
            solidKind = static_cast<std::uint16_t>(k);
            break;
          }
        }
        CampaignMissionConfig probeCfg = dpMcfg;
        probeCfg.strictPe32PortalScatter = true;
        bool verifiedRbf14 = false;
        if (!profile.initial.native.cells.empty()) {
          for (unsigned s = 101u; s < 200u && !verifiedRbf14; ++s) {
            auto probeMission = CampaignMissionSession::create(
                profile, s, ScenarioRunner(scScript, dpAreas, dpDip, dpRcfg), probeCfg);
            (void)probeMission.step();
            if (probeMission.portals().size() != 1u)
              continue;
            const auto rawScatterPos = probeMission.portals()[0].arenaPosition;
            if (std::max(std::abs(rawScatterPos.x - p0.x), std::abs(rawScatterPos.y - p0.y)) < 3)
              continue;
            Profile wallProf = profile;
            wallProf.initial.native.geometryCache.reset();
            ++wallProf.initial.native.cellEpoch;
            for (int dy = -2; dy <= 2; ++dy) {
              for (int dx = -2; dx <= 2; ++dx) {
                const int wx = rawScatterPos.x + dx;
                const int wy = rawScatterPos.y + dy;
                if (wx < 0 || wx >= wDims.x || wy < 0 || wy >= wDims.y)
                  continue;
                if (wx == p0.x && wy == p0.y)
                  continue;
                for (int wz = 0; wz < wDims.z; ++wz) {
                  const std::size_t idx =
                      (std::size_t(wz) * std::size_t(wDims.y) + std::size_t(wy)) *
                          std::size_t(wDims.x) +
                      std::size_t(wx);
                  if (idx < wallProf.initial.native.cells.size()) {
                    wallProf.initial.native.cells[idx].kind = solidKind;
                    wallProf.initial.native.cells[idx].flags |= 0x0001u;
                  }
                }
              }
            }
            auto strictSc = CampaignMissionSession::create(
                wallProf, s, ScenarioRunner(scScript, dpAreas, dpDip, dpRcfg), probeCfg);
            (void)strictSc.step();
            if (strictSc.portals().size() != 1u)
              continue;
            auto strictCont = strictSc.continuation();
            mnm::command_session::NativeCreatureGeometry strictGeom(strictCont, wallProf.native);
            const auto strictPortalPos = strictSc.portals()[0].arenaPosition;
            if (strictGeom.legal(strictCont.world.creatures[0], strictPortalPos))
              continue;

            // Strict mode stranded on impassable wall; verify native RBF-14 rescues it!
            CampaignMissionConfig fixedCfg = dpMcfg;
            fixedCfg.strictPe32PortalScatter = false;
            auto fixedSc = CampaignMissionSession::create(
                wallProf, s, ScenarioRunner(scScript, dpAreas, dpDip, dpRcfg), fixedCfg);
            (void)fixedSc.step();
            require(fixedSc.portals().size() == 1u, "RBF-14 native scattered portal opened");
            auto fixedCont = fixedSc.continuation();
            mnm::command_session::NativeCreatureGeometry fixedGeom(fixedCont, wallProf.native);
            const auto fixedPortalPos = fixedSc.portals()[0].arenaPosition;
            require(fixedGeom.legal(fixedCont.world.creatures[0], fixedPortalPos) &&
                        fixedGeom.ground(fixedCont.world.creatures[0], fixedPortalPos),
                    "RBF-14 native default snaps impassable scattered portal to legal ground stand");
            verifiedRbf14 = true;
          }
          require(verifiedRbf14,
                  "RBF-14 exercised impassable scatter cell (strict stranded vs native rescued)");
        }
      }
    }

    // 15. Regression for combat_damage.cpp slot-0 behavior interrupt vs shared A* search:
    //     c.native.search[0] is the shared multi-tick route continuation buffer owned by
    //     c.native.route (not slot 0's private search). A pain/behavior interrupt on slot 0
    //     (Cornelius) must NOT zero c.native.search[0] while a shared continuation is active,
    //     which previously crashed with "native shared search absent" on Medieval R13.
    {
      RealmBattleRequest req;
      req.realm = "Celtic/Forest";
      req.section = "CFsec01";
      req.summonRoster = {10u};
      req.initialGuards = {{10u, 1u}};
      req.poolCapacity = 8u;
      req.startingMana = 50u;
      req.powerPointsOnly = true;
      req.enableFullSpellbook = true;
      req.humanPlayer = true;
      const auto prof = decodeInputs(loadRealmBattleInputs(installRoot, req));
      auto live = createLive(prof, 107u);
      // Place hostile guard adjacent to slot 0 and seed a live shared route continuation.
      live.mutate([&](cs::Continuation &c) {
        cs::NativeCreatureGeometry geom(c, prof.native);
        geom.reserve(c.world.creatures[1], c.world.creatures[1].ai.position, false);
        c.world.creatures[1].ai.active = false;
        c.world.creatures[1].ai.health = 0;
        const auto p0 = c.world.creatures[0].ai.position;
        auto &enemy = c.world.creatures[2];
        cs::model::Cell adj = p0;
        for (int dz : {0, -1, 1}) {
          for (int dy = -1; dy <= 1 && (adj == p0); ++dy) {
            for (int dx = -1; dx <= 1 && (adj == p0); ++dx) {
              if (dx == 0 && dy == 0)
                continue;
              const cs::model::Cell cand{p0.x + dx, p0.y + dy, p0.z + dz};
              if (cand.z >= 1 && cand.z < c.world.dimensions.z - 1 &&
                  geom.legal(enemy, cand) && geom.ground(enemy, cand)) {
                adj = cand;
              }
            }
          }
        }
        geom.reserve(enemy, enemy.ai.position, false);
        enemy.ai.position = adj;
        enemy.ai.home = enemy.destination = enemy.chosenDestination = adj;
        geom.snap(enemy, adj);
        geom.reserve(enemy, adj, true);
        enemy.ai.visible.fill(30);
        c.world.creatures[0].ai.visible.fill(30);
        enemy.ai.target = 0;
        c.native.search.at(0).initialized = true;
        c.native.route.active = 1;
        c.native.route.scratchDirty = false;
        c.scheduler.continuation = true;
      });
      // Step until slot 0 takes damage from the enemy and verify c.native.search[0] stays intact.
      const unsigned startHp = live.continuation().world.creatures[0].ai.health;
      bool damaged = false;
      for (int t = 0; t < 80; ++t) {
        live.step();
        if (live.continuation().world.creatures[0].ai.health < startHp) {
          damaged = true;
          require(live.continuation().native.search.at(0).initialized ||
                      live.continuation().native.route.scratchDirty,
                  "slot-0 combat interrupt must never leave shared search uninitialized with !scratchDirty");
          break;
        }
      }
      require(damaged, "hostile guard must hit slot 0 to exercise combat_damage behavior path");
    }
  }
}

void testPe32CfgGuardRegressionsA(const std::filesystem::path &installRoot) {
    // 16. Concrete PE32 CFG guard-clause parity fixes (GAP-03, GAP-06, GAP-09):
    //     - GAP-06 (0x0057a550): AllowedTargets 14-entry bitmask switch (0x0057b608) & upper clamps
    //     - GAP-03 (0x00568be0): InitialHealth=0 death + roster/brain skip, Levitation/GorgonStare/EarthBind
    //     - GAP-09 (0x00566e60): Dialogue suppression, dead player wizard auto-complete, Illuminate, tutorial focus
    {
      // GAP-06: verify all 14 entries of 0x0057b608 + clamp bounds.
      static constexpr unsigned kExpectedMasks[14] = {
          0x01u, 0x02u, 0x04u, 0x08u, 0x0cu, 0x0eu, 0x0du,
          0x0au, 0x05u, 0x09u, 0x0bu, 0x0fu, 0x20u, 0x2cu,
      };
      for (int raw = 1; raw <= 14; ++raw) {
        require(mnm::encounter::pe32DecodeAllowedTargetsMask(raw) == kExpectedMasks[raw - 1],
                "0x0057b608 AllowedTargets bitmask mismatch");
      }
      require(mnm::encounter::pe32DecodeAllowedTargetsMask(-5) == 0x01u &&
                  mnm::encounter::pe32DecodeAllowedTargetsMask(0) == 0x01u &&
                  mnm::encounter::pe32DecodeAllowedTargetsMask(15) == 0u &&
                  mnm::encounter::pe32DecodeAllowedTargetsMask(99) == 0u,
              "0x0057a9f3 AllowedTargets [1,44] clamp & >14 zero fallthrough mismatch");

      const std::string synthSpellsText =
          "[SPELL_71]\r\n"
          "Damage = 999\r\n"
          "SpellStrength = 999\r\n"
          "AllowedTargets = 14\r\n"
          "BalanceAmount = 250\r\n"
          "Data1 = 12345\r\n"
          "AI_Adjustment = -3.5\r\n"
          "[SPELL_72]\r\n"
          "Damage = -10\r\n"
          "SpellStrength = -5\r\n"
          "AllowedTargets = 20\r\n"
          "Data1 = -4\r\n"
          "AI_Adjustment = 2.25\r\n";
      const mnm::assets::Bytes synthSpellsBytes(synthSpellsText.begin(), synthSpellsText.end());
      const mnm::assets::Bytes synthEmptyBytes;
      auto synthSpellsRes = mnm::assets::decodeConfig(synthSpellsBytes);
      auto synthEmptyRes = mnm::assets::decodeConfig(synthEmptyBytes);
      require(std::holds_alternative<mnm::assets::Config>(synthSpellsRes) &&
                  std::holds_alternative<mnm::assets::Config>(synthEmptyRes),
              "synthetic spells.cfg decode");
      const auto &synthSpells = std::get<mnm::assets::Config>(synthSpellsRes);
      const auto &synthEmpty = std::get<mnm::assets::Config>(synthEmptyRes);
      mnm::command_session::NativeWizardState synthState;
      synthState.admission.spells.resize(104);
      mnm::encounter::loadSpellCatalogMetadata(synthSpells, synthEmpty, synthEmpty, synthState);
      require(synthState.spellMeta[71].damage == 255 &&
                  synthState.spellMeta[71].strength == 500 &&
                  synthState.spellMeta[71].allowedTargets == 0x2cu &&
                  synthState.spellMeta[71].balanceAmount == 100u,
              "0x0057a550 upper clamps and AllowedTargets=14->0x2c mismatch");
      require(synthState.spellMeta[72].damage == 0 &&
                  synthState.spellMeta[72].strength == 0 &&
                  synthState.spellMeta[72].allowedTargets == 0u,
              "0x0057a550 lower clamps and AllowedTargets=20->0 mismatch");
      mnm::encounter::Profile synthProf;
      mnm::encounter::loadProfileSpellCfg(synthSpells, synthProf);
      require(synthProf.spellCfg[71].data1 == 9999 &&
                  synthProf.spellCfg[71].aiAdjustment == 0.0 &&
                  synthProf.spellCfg[72].data1 == 0 &&
                  synthProf.spellCfg[72].aiAdjustment == 2.25,
              "0x0057a550 Data1 [0,9999] and AI_Adjustment >= 0.0 clamps mismatch");

      // GAP-03 + GAP-09 live mission script checks on Celtic Region 1.
      const std::string gapScript =
          "[EVENT_1]\r\n"
          "Valid = True\r\n"
          "EventType = DEPLOYMENT\r\n"
          "DeployedCharacter = DeadOnSpawn\r\n"
          "DeployedArmy = Enemies\r\n"
          "CreatureType = 10\r\n"
          "InitialHealth = 0\r\n"
          "[EVENT_2]\r\n"
          "Valid = True\r\n"
          "EventType = DEPLOYMENT\r\n"
          "DeployedCharacter = PetrifiedStatue\r\n"
          "DeployedArmy = Enemies\r\n"
          "CreatureType = 10\r\n"
          "GorgonStare = 500\r\n"
          "Levitation = 120\r\n"
          "[EVENT_3]\r\n"
          "Valid = True\r\n"
          "EventType = DEPLOYMENT\r\n"
          "DeployedCharacter = GroundedScout\r\n"
          "DeployedArmy = Cornelius\r\n"
          "CreatureType = 10\r\n"
          "EarthBind = 80\r\n"
          "[EVENT_4]\r\n"
          "Valid = True\r\n"
          "EventType = DIALOGUE\r\n"
          "Complete1 = 2\r\n"
          "SpeakingCharacter = PetrifiedStatue\r\n"
          "Speech = Illuminate check\r\n"
          "Illuminate = True\r\n"
          "[EVENT_5]\r\n"
          "Valid = True\r\n"
          "EventType = DIALOGUE\r\n"
          "Complete1 = 4\r\n"
          "Speech = Focus player redcap\r\n"
          "TutorialCommand = CREATURE_SELECTED\r\n"
          "TutorialSelected = 10\r\n"
          "[EVENT_6]\r\n"
          "Valid = True\r\n"
          "EventType = DIALOGUE\r\n"
          "Complete1 = 5\r\n"
          "SpeakingCharacter = PetrifiedStatue\r\n"
          "Speech = Already visible speaker illuminate check\r\n"
          "Illuminate = True\r\n";

      mnm::encounter::InstalledMissionLoadOptions gapOpts;
      gapOpts.realm = "Celtic";
      gapOpts.regionId = 1;
      gapOpts.seed = 41u;
      gapOpts.stitchFullRegion = false;
      gapOpts.autoCompleteDialogue = false;
      gapOpts.scriptOverrideText = gapScript;
      auto loadedGap = mnm::encounter::loadInstalledCampaignMission(installRoot, gapOpts);
      auto gapMission = mnm::encounter::CampaignMissionSession::create(
          loadedGap.profile, gapOpts.seed,
          mnm::game::ScenarioRunner(loadedGap.script, loadedGap.areas, loadedGap.diplomacy,
                                    loadedGap.runnerConfig),
          loadedGap.missionConfig);

      // Step 1 executes EVENT_1..3 deployments and pauses on EVENT_4 dialogue.
      gapMission.step();
      require(gapMission.findActor("DeadOnSpawn") == nullptr,
              "0x0056933f InitialHealth=0 must skip script roster registration");
      const auto *statue = gapMission.findActor("PetrifiedStatue");
      require(statue != nullptr, "PetrifiedStatue must deploy");
      require(gapMission.pausedForDialogue() &&
                  gapMission.pendingDialogue().has_value() &&
                  gapMission.pendingDialogue()->eventId == 4u,
              "EVENT_4 dialogue must pause when not suppressed and player wizard alive");
      {
        const auto &c = gapMission.continuation();
        const auto &sa = c.world.creatures[statue->slot];
        require(sa.ai.active && sa.ai.health > 0u &&
                    sa.ai.behavior == 8u && sa.mode == 1u &&
                    c.execution[statue->slot].absorptionTimer >= 499u &&
                    sa.flag104 == 1u && c.maintenance[statue->slot].status819 >= 119u,
                "0x00568e51/0x00568f0d deployment Levitation and GorgonStare must apply");
        require(sa.ai.visible[0] >= 29,
                "0x00567094 Illuminate=True dialogue must reveal unseen speaker (visible[0]>=29)");
        bool foundRevealStamp = false;
        for (const auto &sc : gapMission.illuminationStamps()) {
          if (sc == sa.ai.position) {
            foundRevealStamp = true;
            break;
          }
        }
        require(foundRevealStamp,
                "0x005670b1 Illuminate=True must record one-shot FOW illumination stamp");
        bool spuriousObsPoint = false;
        for (const auto &op : c.native.observationPoints) {
          if (op.owner == 0 && op.position == sa.ai.position) {
            spuriousObsPoint = true;
            break;
          }
        }
        require(!spuriousObsPoint,
                "0x005670b1 Illuminate=True must NOT inject a persistent 30-tick observation point");
        // Verify MNMMIS01 v14 checkpoint preserves custom saved EventAreas (including toroidal wrap)
        // and saved in-flight Bury ET 44/45 [ANI_51] blast-wave sparkles.
        auto cp = gapMission.exportCheckpoint();
        mnm::game::ScenarioAreaBox wrappedBox;
        wrappedBox.name = "MM00 Hermes Start Talk";
        wrappedBox.minPoint = {98, 48, 18};
        wrappedBox.maxPoint = {2, 48, 18};
        wrappedBox.sectionRotation = 2;
        cp.eventAreas = {wrappedBox};
        mnm::encounter::CampaignMissionCheckpoint::SavedBlastSparkle savedSparkle;
        savedSparkle.cell = {81, 58, 7};
        savedSparkle.fine = {2608, 1872, 124};
        savedSparkle.delayTicks = 3u;
        savedSparkle.startFrame = 2u;
        cp.savedBlastSparkles = {savedSparkle};
        const auto rtBytes = mnm::encounter::encodeMissionCheckpoint(cp);
        const auto rtCp = mnm::encounter::decodeMissionCheckpoint(rtBytes);
        require(rtCp.eventAreas.size() == 1u &&
                    rtCp.eventAreas[0].name == "MM00 Hermes Start Talk" &&
                    rtCp.eventAreas[0].minPoint.x == 98 &&
                    rtCp.eventAreas[0].maxPoint.x == 2 &&
                    rtCp.eventAreas[0].sectionRotation == 2,
                "MNMMIS01 v14 checkpoint must round-trip wrapped EventAreas cleanly");
        require(rtCp.savedBlastSparkles.size() == 1u &&
                    rtCp.savedBlastSparkles[0].cell.x == 81 &&
                    rtCp.savedBlastSparkles[0].cell.y == 58 &&
                    rtCp.savedBlastSparkles[0].fine.z == 124 &&
                    rtCp.savedBlastSparkles[0].delayTicks == 3u &&
                    rtCp.savedBlastSparkles[0].startFrame == 2u,
                "MNMMIS01 v14 checkpoint must round-trip savedBlastSparkles cleanly");
      }
      const auto *grounded = gapMission.findActor("GroundedScout");
      require(grounded != nullptr, "GroundedScout must deploy");
      {
        const auto &c = gapMission.continuation();
        const auto &ga = c.world.creatures[grounded->slot];
        require(ga.flag104 == 0u && ga.ai.flying == 0 &&
                    c.maintenance[grounded->slot].flight110 >= 79u,
                "0x00568f22 deployment EarthBind must ground actor and set flight110");
      }
      require(gapMission.acknowledgeDialogue(4u), "acknowledge EVENT_4");

      // Step into EVENT_5 tutorial CREATURE_SELECTED focus dialogue.
      gapMission.step();
      require(gapMission.pausedForDialogue() &&
                  gapMission.pendingDialogue().has_value() &&
                  gapMission.pendingDialogue()->eventId == 5u &&
                  gapMission.pendingDialogue()->action.resolvedLocation.has_value(),
              "0x00567cfe tutorial CREATURE_SELECTED dialogue must resolve living player creature position");
      const std::size_t stampsBeforeVisibleSpeaker = gapMission.illuminationStamps().size();
      require(gapMission.acknowledgeDialogue(5u), "acknowledge EVENT_5");

      // Exact Chaos.exe 0x00567075..0x0056707b (Celtic R1 EVENT_9 Camulos regression):
      // when a living speaking character is ALREADY visible (visible[0] != 0),
      // Illuminate = True skips Map::StampFowCircle and emits no illumination stamp.
      gapMission.step();
      require(gapMission.pausedForDialogue() &&
                  gapMission.pendingDialogue().has_value() &&
                  gapMission.pendingDialogue()->eventId == 6u,
              "EVENT_6 already-visible speaker dialogue must trigger");
      require(gapMission.illuminationStamps().size() == stampsBeforeVisibleSpeaker,
              "0x0056707b Illuminate=True must skip Map::StampFowCircle when living speaker is already visible");

      // GAP-09: verify suppressDialogues=true auto-completes without pausing/emitting.
      auto loadedSup = mnm::encounter::loadInstalledCampaignMission(installRoot, gapOpts);
      loadedSup.missionConfig.suppressDialogues = true;
      auto supMission = mnm::encounter::CampaignMissionSession::create(
          loadedSup.profile, gapOpts.seed,
          mnm::game::ScenarioRunner(loadedSup.script, loadedSup.areas, loadedSup.diplomacy,
                                    loadedSup.runnerConfig),
          loadedSup.missionConfig);
      supMission.step();
      supMission.step();
      require(!supMission.pausedForDialogue() && supMission.dialogueHistory().empty() &&
                  supMission.runner().completedEventCount() >= 5u,
              "0x00566e9a suppressDialogues must auto-complete dialogues without pausing or emitting");

      // GAP-09: verify dead player wizard auto-completes dialogues without pausing/emitting.
      auto loadedDeadWiz = mnm::encounter::loadInstalledCampaignMission(installRoot, gapOpts);
      auto deadWizMission = mnm::encounter::CampaignMissionSession::create(
          loadedDeadWiz.profile, gapOpts.seed,
          mnm::game::ScenarioRunner(loadedDeadWiz.script, loadedDeadWiz.areas,
                                    loadedDeadWiz.diplomacy, loadedDeadWiz.runnerConfig),
          loadedDeadWiz.missionConfig);
      require(deadWizMission.defeatActor(loadedDeadWiz.missionConfig.playerName),
              "defeat player wizard for 0x00566ed1 test");
      deadWizMission.step();
      deadWizMission.step();
      require(!deadWizMission.pausedForDialogue() && deadWizMission.dialogueHistory().empty(),
              "0x00566ed1 dead player wizard must auto-complete dialogues without pausing or emitting");

      // GAP-1K-13 (#12 0x005695c0 ExecutePortal & #19 0x005685a0 ExecuteDeployment):
      // Verify portal SFX (soundDelay == 0 vs > 0), PortalRadius PRNG scatter,
      // moving-character waypoint snap, and DeployLocationType=ARTEFACT anchor.
      {
        const std::string portalGapScript =
            "[EVENT_1]\r\n"
            "Valid = True\r\n"
            "EventType = PORTAL\r\n"
            "PortalPosition = CHARACTER\r\n"
            "PortalCharacter = Cornelius\r\n"
            "RangeFromCharacter = 6\r\n"
            "Sound = 731\r\n"
            "SoundDelay = 0\r\n"
            "[EVENT_2]\r\n"
            "Valid = True\r\n"
            "EventType = PORTAL\r\n"
            "PortalPosition = CHARACTER\r\n"
            "PortalCharacter = Cornelius\r\n"
            "RangeFromCharacter = 0\r\n"
            "Sound = 732\r\n"
            "SoundDelay = 10\r\n";
        mnm::encounter::InstalledMissionLoadOptions pOpts = gapOpts;
        pOpts.autoCompleteDialogue = true;
        pOpts.scriptOverrideText = portalGapScript;
        auto loadedP = mnm::encounter::loadInstalledCampaignMission(installRoot, pOpts);
        auto pMission = mnm::encounter::CampaignMissionSession::create(
            loadedP.profile, pOpts.seed,
            mnm::game::ScenarioRunner(loadedP.script, loadedP.areas, loadedP.diplomacy,
                                      loadedP.runnerConfig),
            loadedP.missionConfig);
        // Issue a real move order for Cornelius and verify both portals open + SFX gate.
        const auto wizPos = pMission.continuation().world.creatures[0].ai.position;
        const mnm::game::Point moveDest{
            std::min(wizPos.x + 2, std::max(1, pMission.continuation().world.dimensions.x - 2)),
            wizPos.y, wizPos.z};
        mnm::game::CreatureIntent moveIntent{};
        moveIntent.actor = {0u, pMission.continuation().generations[0]};
        moveIntent.kind = mnm::game::CreatureOrderKind::move;
        moveIntent.position = moveDest;
        try {
          pMission.command(moveIntent);
        } catch (const std::exception &) {
        }
        (void)mnm::encounter::drainSimulationCues(pMission.continuation());
        pMission.step();
        require(pMission.portals().size() == 2u,
                "GAP-1K-13: both portal events must open");
        const auto cues = mnm::encounter::drainSimulationCues(pMission.continuation());
        bool sawImmediate731 = false;
        bool sawDelayed732 = false;
        for (const auto &cue : cues) {
          if (cue.kind == mnm::encounter::SimulationCueKind::actionAudio &&
              cue.spellOrCueId == 731u) {
            sawImmediate731 = true;
          }
          if (cue.kind == mnm::encounter::SimulationCueKind::actionAudio &&
              cue.spellOrCueId == 732u) {
            sawDelayed732 = true;
          }
        }
        require(sawImmediate731 && !sawDelayed732,
                "0x00569c33: portal SFX must fire immediately for SoundDelay==0 and skip when SoundDelay>0");
        // Verify EVENT_2 snapped near Cornelius / his active movement waypoint.
        const auto &p2Pos = pMission.portals()[1].arenaPosition;
        require(std::max(std::abs(p2Pos.x - wizPos.x), std::abs(p2Pos.y - wizPos.y)) <= 3,
                "0x005698ce: RangeFromCharacter==0 portal must snap near Cornelius or active waypoint");
      }

      // Hermes world-actor spawn & lifecycle (Chaos.exe 0x0056748b..0x00567a80, species 27):
      // (a) Unmodified Celtic Region 2 (CelticScript2.CFG) spawns flying Hermes at [55,17,4]
      //     with status8cd=200 on EVENT_47 (t=40), flies upward and despawns cleanly.
      {
        mnm::encounter::InstalledMissionLoadOptions hOpts;
        hOpts.realm = "Celtic";
        hOpts.regionId = 2;
        hOpts.difficulty = 1;
        hOpts.seed = 18u;
        hOpts.loadCampaignWizardProfiles = true;
        auto loadedH = mnm::encounter::loadInstalledCampaignMission(installRoot, hOpts);
        loadedH.missionConfig.populateMpsWorldObjects = true;
        loadedH.missionConfig.populateMpsWanderingCreatures = true;
        auto hMission = loadedH.start(hOpts.seed);
        bool sawEvent47Hermes = false;
        int hermesMaxZ = 0;
        bool hermesDespawned = false;
        for (unsigned t = 1; t <= 160; ++t) {
          hMission.step();
          if (const auto pd = hMission.pendingDialogue()) {
            if (pd->eventId == 47u) {
              const auto *hb = hMission.findActor("Hermes");
              require(hb != nullptr && hb->speciesId == 27 && hb->owner == 0,
                      "EVENT_47 must bind Hermes actor (species 27, owner 0)");
              const auto &hc = hMission.continuation();
              const auto &ha = hc.world.creatures.at(hb->slot);
              const auto &hm = hc.maintenance.at(hb->slot);
              require(ha.ai.active && ha.ai.type == 27u && ha.ai.health == 500u &&
                          ha.ai.position.x == 55 && ha.ai.position.y == 17 &&
                          ha.ai.position.z == 4 && ha.ai.flying != 0u &&
                          ha.flag104 != 0u && ha.ai.behavior == 2u &&
                          ha.block723 == 0u && ha.block71c == 0u &&
                          hm.status8cd == 200,
                      "EVENT_47 must spawn flying Hermes at [55,17,4] with status8cd=200 and depart Move");
              sawEvent47Hermes = true;
              hermesMaxZ = ha.ai.position.z;
            }
            require(hMission.acknowledgeDialogue(pd->eventId),
                    "acknowledge EVENT_47 Hermes dialogue");
          }
          if (sawEvent47Hermes) {
            const auto *hb = hMission.findActor("Hermes");
            const auto &hc = hMission.continuation();
            if (hb && hb->slot < hc.world.creatures.size()) {
              const auto &ha = hc.world.creatures[hb->slot];
              if (ha.ai.active) {
                hermesMaxZ = std::max(hermesMaxZ, ha.ai.position.z);
                require(ha.block723 == 0u && ha.block71c == 0u,
                        "Hermes must never be petrified/frozen while status8cd counts down");
              } else {
                hermesDespawned = true;
              }
            }
          }
        }
        require(sawEvent47Hermes && hermesMaxZ >= 18 && hermesDespawned,
                "Celtic Region 2 EVENT_47 Hermes must spawn at [55,17,4], fly to sky, and despawn cleanly");
      }

      // (b) Disembodied=True skips spawn; HermesWait=True waits until status8cd=200 + PRINTFX_8
      //     fade-out despawns Hermes; subsequent Hermes dialogue reuses the same pool slot.
      {
        const std::string hermesLifecycleScript =
            "[EVENT_1]\r\n"
            "Valid = True\r\n"
            "EventType = DIALOGUE\r\n"
            "TimeElapsed = 1\r\n"
            "SpeakingCharacter = Hermes\r\n"
            "Disembodied = True\r\n"
            "Speech = Disembodied voice only.\r\n"
            "[EVENT_2]\r\n"
            "Valid = True\r\n"
            "EventType = DIALOGUE\r\n"
            "TimeElapsed = 5\r\n"
            "SpeakingCharacter = Hermes\r\n"
            "HermesWait = True\r\n"
            "Speech = Waiting Hermes.\r\n"
            "[EVENT_3]\r\n"
            "Valid = True\r\n"
            "EventType = DIALOGUE\r\n"
            "TimeElapsed = 230\r\n"
            "SpeakingCharacter = Hermes\r\n"
            "HermesWait = False\r\n"
            "Speech = Departing Hermes.\r\n";
        mnm::encounter::InstalledMissionLoadOptions hlOpts = gapOpts;
        hlOpts.scriptOverrideText = hermesLifecycleScript;
        auto loadedHl = mnm::encounter::loadInstalledCampaignMission(installRoot, hlOpts);
        auto hlMission = mnm::encounter::CampaignMissionSession::create(
            loadedHl.profile, hlOpts.seed,
            mnm::game::ScenarioRunner(loadedHl.script, loadedHl.areas, loadedHl.diplomacy,
                                      loadedHl.runnerConfig),
            loadedHl.missionConfig);
        unsigned firstHermesSlot = UINT32_MAX;
        bool sawDisembodied = false;
        bool sawWaiting = false;
        bool sawTimedDespawn = false;
        bool sawRespawnDepart = false;
        for (unsigned t = 1; t <= 240; ++t) {
          hlMission.step();
          if (const auto pd = hlMission.pendingDialogue()) {
            if (pd->eventId == 1u) {
              require(hlMission.findActor("Hermes") == nullptr,
                      "Disembodied=True Hermes dialogue must not spawn world-actor");
              sawDisembodied = true;
            } else if (pd->eventId == 2u) {
              const auto *hb = hlMission.findActor("Hermes");
              require(hb != nullptr && hb->speciesId == 27,
                      "HermesWait=True dialogue must spawn Hermes world-actor");
              firstHermesSlot = hb->slot;
              const auto &hc = hlMission.continuation();
              const auto &ha = hc.world.creatures.at(firstHermesSlot);
              const auto &hm = hc.maintenance.at(firstHermesSlot);
              require(ha.ai.active && ha.ai.behavior == 1u && hm.status8cd == 200 &&
                          ha.block723 == 0u && ha.block71c == 0u,
                      "HermesWait=True must keep Hermes waiting (beh=1) with status8cd=200 unfrozen");
              sawWaiting = true;
            } else if (pd->eventId == 3u) {
              const auto *hb = hlMission.findActor("Hermes");
              require(hb != nullptr && hb->slot == firstHermesSlot,
                      "Subsequent Hermes dialogue must reuse Hermes's pool slot");
              const auto &hc = hlMission.continuation();
              const auto &ha = hc.world.creatures.at(hb->slot);
              const auto &hm = hc.maintenance.at(hb->slot);
              require(ha.ai.active && ha.ai.behavior == 2u && hm.status8cd == 200,
                      "Respawned departing Hermes must issue Move (beh=2) with status8cd=200");
              require(ha.cooldown == 0 && ha.routeMode == 0u,
                      "Respawned Hermes reusing existing slot must clear stale cooldown/routeMode");
              sawRespawnDepart = true;
            }
            require(hlMission.acknowledgeDialogue(pd->eventId),
                    "acknowledge Hermes lifecycle dialogue");
          }
          if (sawWaiting && !sawRespawnDepart && t == 220u) {
            const auto &hc = hlMission.continuation();
            const auto &ha = hc.world.creatures.at(firstHermesSlot);
            const auto &hm = hc.maintenance.at(firstHermesSlot);
            require(!ha.ai.active && ha.ai.health == 0u && hm.status8cd == 0,
                    "Waiting Hermes must despawn cleanly after status8cd=200 + PRINTFX_8 fade-out");
            // Seed stale cooldown/routeMode on the despawned slot to verify respawn clears them.
            const_cast<mnm::command_session::LiveSession &>(hlMission.session())
                .mutate([&](mnm::command_session::Continuation &mc) {
                  mc.world.creatures.at(firstHermesSlot).cooldown = 7;
                  mc.world.creatures.at(firstHermesSlot).routeMode = 1u;
                });
            sawTimedDespawn = true;
          }
        }
        require(sawDisembodied && sawWaiting && sawTimedDespawn && sawRespawnDepart,
                "Hermes Disembodied / HermesWait / timed despawn / respawn lifecycle incomplete");
      }

      // (c) HermesAtCharacter=True with SpeakingCharacter=Cornelius (Chaos.exe 0x00566fd1 /
      //     0x0056729c..0x005673f4, e.g. Camelot MedievalScript9 EVENT_9..21): must spawn Hermes
      //     (species 27, owner 0) perched on HermesWait=True and departing on HermesWait=False,
      //     and MNMMIS01 v8 checkpoints must round-trip savedFowShroudGrid().
      {
        const std::string hermesAtCharScript =
            "[EVENT_1]\r\n"
            "Valid = True\r\n"
            "EventType = DIALOGUE\r\n"
            "TimeElapsed = 2\r\n"
            "SpeakingCharacter = Cornelius\r\n"
            "HermesAtCharacter = True\r\n"
            "HermesWait = True\r\n"
            "Illuminate = True\r\n"
            "SpeakerName = Hermes\r\n"
            "Speech = Mordred has tricked you, Cornelius.\r\n"
            "[EVENT_2]\r\n"
            "Valid = True\r\n"
            "EventType = DIALOGUE\r\n"
            "TimeElapsed = 8\r\n"
            "SpeakingCharacter = Cornelius\r\n"
            "HermesAtCharacter = True\r\n"
            "HermesWait = False\r\n"
            "SpeakerName = Hermes\r\n"
            "Speech = Departing now.\r\n";
        mnm::encounter::InstalledMissionLoadOptions hcOpts = gapOpts;
        hcOpts.scriptOverrideText = hermesAtCharScript;
        auto loadedHc = mnm::encounter::loadInstalledCampaignMission(installRoot, hcOpts);
        auto hcMission = mnm::encounter::CampaignMissionSession::create(
            loadedHc.profile, hcOpts.seed,
            mnm::game::ScenarioRunner(loadedHc.script, loadedHc.areas, loadedHc.diplomacy,
                                      loadedHc.runnerConfig),
            loadedHc.missionConfig);
        bool sawPerched = false;
        bool sawDeparting = false;
        for (unsigned t = 1; t <= 12; ++t) {
          hcMission.step();
          if (const auto pd = hcMission.pendingDialogue()) {
            const auto *hb = hcMission.findActor("Hermes");
            require(hb != nullptr && hb->speciesId == 27 && hb->owner == 0,
                    "HermesAtCharacter=True must spawn Hermes even when SpeakingCharacter=Cornelius");
            const auto &ha = hcMission.continuation().world.creatures.at(hb->slot);
            if (pd->eventId == 1u) {
              require(ha.ai.active && ha.ai.behavior == 1u,
                      "HermesAtCharacter + HermesWait=True must keep Hermes perched (beh=1)");
              sawPerched = true;
            } else if (pd->eventId == 2u) {
              require(ha.ai.active && ha.ai.behavior == 2u,
                      "HermesAtCharacter + HermesWait=False must issue Hermes departure Move (beh=2)");
              sawDeparting = true;
            }
            require(hcMission.acknowledgeDialogue(pd->eventId),
                    "acknowledge HermesAtCharacter dialogue");
          }
        }
        require(sawPerched && sawDeparting,
                "HermesAtCharacter perched + departing lifecycle incomplete");

        // Verify MNMMIS01 v9 checkpoint preserves savedFowShroudGrid() and savedWorldCounter().
        const std::vector<std::int8_t> shroudPattern = {-128, -60, -30, 0, -60, -128};
        hcMission.setSavedFowShroudGrid(shroudPattern);
        hcMission.setSavedWorldCounter(527u);
        const auto cpBytes = hcMission.exportCheckpointBytes();
        auto resumedHc = mnm::encounter::CampaignMissionSession::fromCheckpointBytes(
            loadedHc.profile,
            mnm::game::ScenarioRunner(loadedHc.script, loadedHc.areas, loadedHc.diplomacy,
                                      loadedHc.runnerConfig),
            cpBytes);
        require(resumedHc.savedFowShroudGrid() == shroudPattern,
                "MNMMIS01 v9 checkpoint must round-trip savedFowShroudGrid()");
        require(resumedHc.savedWorldCounter() == 527u,
                "MNMMIS01 v9 checkpoint must round-trip savedWorldCounter()");
      }

      // Death inventory drop (0x005137d0) + PortalPosition=CHARACTER nudging:
      // Killing a wizard carrying Artefact1=99 (Tincal) whose death immediately spawns a
      // portal on their tile must drop Tincal onto an adjacent free cell (not buried under
      // the portal), let Cornelius pick it up without prematurely entering the portal, and
      // credit awardedIngredients (id 2), spellbook.ingredients[2], and CharactersArtefact=99 XP.
      {
        const std::string dropPortalScript =
            "[EVENT_1]\r\n"
            "Valid = True\r\n"
            "EventType = DEPLOYMENT\r\n"
            "TimeElapsed = 1\r\n"
            "DeployedCharacter = Camulos\r\n"
            "DeploymentType = LOCATION\r\n"
            "DeployedArmy = Camulos\r\n"
            "Temporary = False\r\n"
            "DeploymentLocation = CF54 PoP\r\n"
            "Wizard = True\r\n"
            "Artefact1 = 99\r\n"
            "[EVENT_2]\r\n"
            "Valid = True\r\n"
            "EventType = PORTAL\r\n"
            "DependentCharacter = Camulos\r\n"
            "DependentCharacterStatus = DEAD_IN_BATTLE\r\n"
            "PortalPosition = CHARACTER\r\n"
            "PortalCharacter = Camulos\r\n"
            "[EVENT_3]\r\n"
            "Valid = True\r\n"
            "EventType = EXPERIENCE\r\n"
            "DependentCharacter = Cornelius\r\n"
            "DependentCharacterStatus = ALIVE_IN_BATTLE\r\n"
            "CharactersArtefact = 99\r\n"
            "DependentArtefactStatus = POSSESSED\r\n"
            "ExperiencePoints = 40\r\n"
            "ExperienceType = CHARACTER\r\n"
            "ExperienceCharacter = Cornelius\r\n";
        mnm::encounter::InstalledMissionLoadOptions dpOpts = gapOpts;
        dpOpts.stitchFullRegion = true;
        dpOpts.scriptOverrideText = dropPortalScript;
        auto loadedDp = mnm::encounter::loadInstalledCampaignMission(installRoot, dpOpts);
        auto dpMission = mnm::encounter::CampaignMissionSession::create(
            loadedDp.profile, dpOpts.seed,
            mnm::game::ScenarioRunner(loadedDp.script, loadedDp.areas, loadedDp.diplomacy,
                                      loadedDp.runnerConfig),
            loadedDp.missionConfig);
        for (unsigned t = 0; t < 4 && dpMission.findActor("Camulos") == nullptr; ++t)
          dpMission.step();
        const auto *cam = dpMission.findActor("Camulos");
        require(cam != nullptr, "Camulos with Artefact1=99 failed to deploy");
        require(dpMission.defeatActor("Camulos"), "failed to defeat Camulos with Artefact1=99");
        dpMission.step();
        require(!dpMission.portals().empty() && dpMission.portals().front().open,
                "portal did not open on defeated Camulos");
        const auto portalPos = dpMission.portals().front().arenaPosition;
        std::optional<mnm::command_session::model::Cell> tincalPos;
        for (const auto &obj : dpMission.continuation().native.worldObjects) {
          if (obj.active && obj.objectType == 99u) {
            tincalPos = obj.position;
            break;
          }
        }
        require(tincalPos.has_value(),
                "defeating Camulos carrying Artefact1=99 did not drop Tincal world object");
        require(!(*tincalPos == portalPos),
                "dropped ingredient was left buried on the open portal tile instead of nudged beside it");
        const auto *camAfter = dpMission.findActor("Camulos");
        require(camAfter != nullptr && camAfter->artefacts.empty(),
                "dead Camulos binding still listed dropped artefact 99");
        const mnm::game::Point tincalScript =
            dpMission.config().coordTransform.toScript(*tincalPos);
        require(dpMission.relocateActor("Cornelius", tincalScript),
                "failed to move Cornelius onto dropped Tincal beside portal");
        dpMission.step();
        dpMission.step();
        require(dpMission.awardedIngredients().count(2u) == 1u,
                "picking up dropped ingredient 99 did not record awardedIngredients id 2");
        require(dpMission.gainedItems().count(99) == 1u &&
                    dpMission.gainedItems().count(2) == 1u,
                "picking up dropped ingredient 99 did not record gainedItems 99 and 2");
        require(dpMission.continuation().native.wizards &&
                    dpMission.continuation().native.wizards->controllers[0].spellbook.ingredients[2] > 0u,
                "picking up dropped ingredient 99 did not increment wizard spellbook ingredient 2");
        require(dpMission.totalExperience() >= 40,
                "picking up dropped Tincal did not trigger CharactersArtefact=99 XP event");
        require(dpMission.outcome() == mnm::encounter::MissionOutcome::inProgress &&
                    !dpMission.playerExitedViaPortal(),
                "picking up ingredient adjacent to portal prematurely sucked Cornelius into exit portal");
        // Verify Batch 2 ExecutePortal G04/G06: dead grounded Camulos portal sets ET 0x41 and status8cd == 0x37.
        require(dpMission.portals().front().effectType == 0x41u,
                "0x00569c0d G06: direct portal on grounded defeated Camulos must record effectType 0x41");
        require(camAfter->slot < dpMission.continuation().maintenance.size() &&
                    dpMission.continuation().maintenance[camAfter->slot].status8cd == 0x37,
                "0x00569934 G04: dead-character capture portal must set status8cd == 0x37");
      }

      // Batch 2 campaign script runtime parity:
      //  - 0x005606f0 (#04 G06): TriggerLocation stamps cell.links |= 0x4000 without setting wall flag
      //  - 0x005685a0 (#19 G01): DeployedArtefact is mutually exclusive with character spawn
      //  - 0x00568be0 (#36 G02): Equipment=BOW allocates ET 0x34 / spell 78 effect slot
      //  - 0x00569c80 (#26 G03/G04/G05): Teleport trap records discovery 55; DirectUnsummon records
      //    discovery 60 + emits sound 0x2d8; named missing TrapTargetLocation TerrainEvent is a no-op.
      {
        const std::string b2Script =
            "[EVENT_1]\r\n"
            "Valid = True\r\n"
            "EventType = DEPLOYMENT\r\n"
            "DeployedCharacter = IgnoredRedcap\r\n"
            "DeployedArmy = Wandering\r\n"
            "DeploymentLocation = CF52 PoP\r\n"
            "CreatureType = 10\r\n"
            "DeployedArtefact = 98\r\n"
            "[EVENT_2]\r\n"
            "Valid = True\r\n"
            "EventType = DEPLOYMENT\r\n"
            "DeployedCharacter = BowCamulos\r\n"
            "DeployedArmy = Camulos\r\n"
            "DeploymentLocation = CF52 PoP\r\n"
            "Wizard = True\r\n"
            "Equipment = BOW\r\n"
            "[EVENT_3]\r\n"
            "Valid = True\r\n"
            "EventType = TRAP\r\n"
            "Complete1 = 2\r\n"
            "PrePause = 2\r\n"
            "TrapTarget = CHARACTER\r\n"
            "TrapTargetCharacter = Cornelius\r\n"
            "SourceLocation = CF52 PoP\r\n"
            "TrapSpell = 55\r\n"
            "[EVENT_4]\r\n"
            "Valid = True\r\n"
            "EventType = TRAP\r\n"
            "Complete1 = 3\r\n"
            "PrePause = 15\r\n"
            "TrapTarget = CHARACTER\r\n"
            "TrapTargetCharacter = BowCamulos\r\n"
            "TrapSpell = 60\r\n"
            "[EVENT_5]\r\n"
            "Valid = True\r\n"
            "EventType = TRAP\r\n"
            "Complete1 = 4\r\n"
            "TerrainEvent = DESTRUCTION\r\n"
            "TrapTargetLocation = NonExistentAreaBox\r\n"
            "[EVENT_6]\r\n"
            "Valid = True\r\n"
            "EventType = FLAG\r\n"
            "TriggerLocation = CF52 Bridge Trigger\r\n"
            "Flag1 = 7\r\n"
            "[EVENT_7]\r\n"
            "Valid = True\r\n"
            "EventType = DIPLOMACY\r\n"
            "DiplomaticArmy1 = Cornelius\r\n"
            "DiplomaticArmy2 = Camulos\r\n"
            "AllianceStatus = FRIENDLY\r\n";
        mnm::encounter::InstalledMissionLoadOptions b2Opts = gapOpts;
        b2Opts.stitchFullRegion = true;
        b2Opts.scriptOverrideText = b2Script;
        auto loadedB2 = mnm::encounter::loadInstalledCampaignMission(installRoot, b2Opts);
        auto b2Mission = mnm::encounter::CampaignMissionSession::create(
            loadedB2.profile, b2Opts.seed,
            mnm::game::ScenarioRunner(loadedB2.script, loadedB2.areas, loadedB2.diplomacy,
                                      loadedB2.runnerConfig),
            loadedB2.missionConfig);

        // 0x005606f0 G06: TriggerLocation cells stamped with links |= 0x4000 at load.
        bool sawStampedTriggerCell = false;
        const auto trigBoxes = loadedB2.areas.findAreas("CF52 Bridge Trigger");
        const auto &c0 = b2Mission.continuation();
        for (const auto &box : trigBoxes) {
          const auto lo = b2Mission.config().coordTransform.toArena(box.minPoint, c0.world.dimensions.z);
          const std::size_t idx =
              (static_cast<std::size_t>(lo.z) * static_cast<std::size_t>(c0.world.dimensions.y) +
               static_cast<std::size_t>(lo.y)) *
                  static_cast<std::size_t>(c0.world.dimensions.x) +
              static_cast<std::size_t>(lo.x);
          if (idx < c0.native.cells.size() && (c0.native.cells[idx].links & 0x4000u) != 0u &&
              (c0.native.cells[idx].flags & 0x4000u) == 0u) {
            sawStampedTriggerCell = true;
          }
        }
        require(sawStampedTriggerCell,
                "0x005606f0 G06: PostLoadInit must stamp cell.links |= 0x4000 on TriggerLocation boxes");

        // Make BowCamulos visible to owner 0 so Teleport(55) & Unsummon(60) traps record discovery.
        b2Mission.step();
        require(b2Mission.findActor("IgnoredRedcap") == nullptr,
                "0x005685a0 G01: DeployedArtefact must be mutually exclusive with character spawn");
        const auto *bowCam = b2Mission.findActor("BowCamulos");
        require(bowCam != nullptr, "BowCamulos failed to deploy");
        bool sawBowEffect = false;
        for (const auto &ef : b2Mission.continuation().native.wizards->effects) {
          if (ef.active && ef.spell == 78u && ef.placement.type == 0x34u)
            sawBowEffect = true;
        }
        require(sawBowEffect,
                "0x00568be0 G02: Equipment=BOW must allocate ET 0x34 / spell 78 tracking effect");

        // Place Cornelius beside BowCamulos so BowCamulos is visible to owner 0, then step
        // so E3 (Teleport 55), E4 (DirectUnsummon 60), and E5 (missing area no-op) fire.
        const auto bowPosScript =
            b2Mission.config().coordTransform.toScript(
                b2Mission.continuation().world.creatures[bowCam->slot].ai.position);
        require(b2Mission.relocateActor("Cornelius", bowPosScript),
                "failed to relocate Cornelius near BowCamulos for trap visibility");
        const std::uint32_t editsBefore = b2Mission.stats().terrainEditsExecuted;
        for (int t = 0; t < 60 && !b2Mission.runner().isCompleted(5u); ++t)
          b2Mission.step();
        require(b2Mission.runner().isCompleted(3u) &&
                    b2Mission.runner().isCompleted(4u) &&
                    b2Mission.runner().isCompleted(5u),
                "Batch 2 trap events E3..E5 did not complete within 60 ticks");
        const auto journal = mnm::encounter::spellJournalState(b2Mission.continuation());
        require(journal.discoveredSpells[55] == 1u,
                "0x00569c80 G03: Teleport trap must record spell-journal discovery for Spell 55");
        require(journal.discoveredSpells[60] == 1u,
                "0x00569c80 G04: DirectUnsummon trap must record spell-journal discovery for Spell 60");
        require(!b2Mission.continuation().world.creatures[bowCam->slot].ai.active,
                "0x00569c80 G04: DirectUnsummon trap under originalRules must not exclude wizard species");
        bool sawUnsummonSfx = false;
        for (const auto &cue : mnm::encounter::simulationCues(b2Mission.continuation())) {
          if ((cue.kind == mnm::encounter::SimulationCueKind::effectCue ||
               cue.kind == mnm::encounter::SimulationCueKind::actionAudio) &&
              cue.spellOrCueId == 0x2d8u) {
            sawUnsummonSfx = true;
          }
        }
        require(sawUnsummonSfx,
                "0x00569c80 G04: DirectUnsummon trap must emit 3D audio cue 0x2d8 (728)");
        require(b2Mission.stats().terrainEditsExecuted == editsBefore,
                "0x00569c80 G05: TerrainEvent with non-matching named TrapTargetLocation must be a no-op");
      }

      // Live 37-region engine bugfix regressions (Bugs #8, #14, #15, #16):
      //  - Bug #16: toroidal seam-crossing EVT box (lo.x > hi.x) in applyTerrainTrap must
      //    collapse only the seam tiles [dims.x-2..dims.x-1, 0..1], never the interior [2..dims.x-3].
      //  - Bug #15: applyDeployment for Wizard=True / KeyCharacter=True must bypass the 32-slot
      //    hasFreeEffect cap when all 32 wizard effect slots are temporarily full.
      //  - Bug #8:  script InitialPoison must leave status8dd == UINT32_MAX (unattributed).
      //  - Bug #14: capturePlayerPortalEntry must capture Cornelius when stopped adjacent (dxy==1)
      //    to an open portal whose exact center cell is blocked/occupied.
      {
        const std::string regScriptText =
            "[EVENT_1]\r\n"
            "Valid = True\r\n"
            "EventType = TRAP\r\n"
            "TimeElapsed = 1\r\n"
            "TrapTarget = LOCATION\r\n"
            "TerrainEvent = DESTRUCTION\r\n"
            "TrapTargetLocation = SeamCollapseBox\r\n"
            "[EVENT_2]\r\n"
            "Valid = True\r\n"
            "EventType = DEPLOYMENT\r\n"
            "TimeElapsed = 2\r\n"
            "DeployedCharacter = Morgause\r\n"
            "DeploymentType = LOCATION\r\n"
            "DeployedArmy = Cornelius\r\n"
            "Temporary = False\r\n"
            "DeploymentLocation = CF54 PoP\r\n"
            "Wizard = True\r\n"
            "KeyCharacter = True\r\n"
            "InitialPoison = 60\r\n"
            "[EVENT_3]\r\n"
            "Valid = True\r\n"
            "EventType = PORTAL\r\n"
            "TimeElapsed = 3\r\n"
            "PortalPosition = LOCATION\r\n"
            "PortalLocation = CF54 PoP\r\n";
        mnm::encounter::InstalledMissionLoadOptions regOpts = gapOpts;
        regOpts.stitchFullRegion = true;
        regOpts.scriptOverrideText = regScriptText;
        auto loadedReg = mnm::encounter::loadInstalledCampaignMission(installRoot, regOpts);
        const auto regDims = loadedReg.profile.initial.world.dimensions;
        mnm::game::ScenarioAreaIndex regAreas = loadedReg.areas;
        const int seamY = std::clamp(regDims.y / 2, 2, regDims.y - 3);
        const int seamZ = 1;
        // Seam-crossing box: minPoint.x > maxPoint.x (wraps across x = regDims.x - 1 -> 0).
        const auto seamLoScript = loadedReg.missionConfig.coordTransform.toScript(
            mnm::command_session::model::Cell{regDims.x - 2, seamY, seamZ});
        const auto seamHiScript = loadedReg.missionConfig.coordTransform.toScript(
            mnm::command_session::model::Cell{1, seamY, seamZ});
        regAreas.addWrappedArea("SeamCollapseBox", seamLoScript, seamHiScript, 0);
        const auto cellIdx = [&](int x, int y, int z) -> std::size_t {
          return static_cast<std::size_t>(z) * static_cast<std::size_t>(regDims.x * regDims.y) +
                 static_cast<std::size_t>(y) * static_cast<std::size_t>(regDims.x) +
                 static_cast<std::size_t>(x);
        };
        const auto interiorIdx = cellIdx(regDims.x / 2, seamY, seamZ);
        const auto seamIdxA = cellIdx(regDims.x - 1, seamY, seamZ);
        const auto seamIdxB = cellIdx(0, seamY, seamZ);
        loadedReg.profile.initial.native.cells[interiorIdx].kind = 4u;
        loadedReg.profile.initial.native.cells[interiorIdx].flags =
            mnm::game::kPe32MapCellFlagAnimated;
        loadedReg.profile.initial.native.cells[seamIdxA].kind = 4u;
        loadedReg.profile.initial.native.cells[seamIdxA].flags =
            mnm::game::kPe32MapCellFlagAnimated;
        loadedReg.profile.initial.native.cells[seamIdxB].kind = 4u;
        loadedReg.profile.initial.native.cells[seamIdxB].flags =
            mnm::game::kPe32MapCellFlagAnimated;
        // Saturate all 32 wizard effect slots with valid persistentZone entries to verify
        // Bug #15 wizard/keyCharacter immunity to the 32-slot hasFreeEffect cap.
        if (loadedReg.profile.initial.native.wizards) {
          mnm::command_session::NativeExtendedEffect fillEx{};
          fillEx.kind = mnm::command_session::NativeExtendedEffectKind::persistentZone;
          fillEx.remainingTicks = 40u;
          for (auto &ef : loadedReg.profile.initial.native.wizards->effects) {
            ef = {};
            ef.active = true;
            ef.generation = 1u;
            ef.spell = 33u;
            ef.extended = fillEx;
          }
        }
        auto regMission = mnm::encounter::CampaignMissionSession::create(
            loadedReg.profile, regOpts.seed,
            mnm::game::ScenarioRunner(loadedReg.script, regAreas, loadedReg.diplomacy,
                                      loadedReg.runnerConfig),
            loadedReg.missionConfig);
        for (int t = 0; t < 4; ++t)
          regMission.step();
        require((regMission.continuation().native.cells[seamIdxA].flags &
                 mnm::game::kPe32MapCellFlagAnimated) == 0u &&
                    (regMission.continuation().native.cells[seamIdxB].flags &
                     mnm::game::kPe32MapCellFlagAnimated) == 0u,
                "Bug #16: toroidal seam-crossing DESTRUCTION trap did not clear seam tiles");
        require((regMission.continuation().native.cells[interiorIdx].flags &
                 mnm::game::kPe32MapCellFlagAnimated) != 0u,
                "Bug #16: toroidal seam-crossing DESTRUCTION trap erroneously collapsed interior tiles");
        const auto *morgause = regMission.findActor("Morgause");
        require(morgause != nullptr,
                "Bug #15: Wizard=True/KeyCharacter=True deployment was blocked by full 32-slot effect pool");
        require(morgause->slot < regMission.continuation().maintenance.size() &&
                    regMission.continuation().maintenance[morgause->slot].status8d5 > 0u &&
                    regMission.continuation().maintenance[morgause->slot].status8dd == UINT32_MAX,
                "Bug #8: script InitialPoison must set status8d5 > 0 with unattributed status8dd == UINT32_MAX");
        require(!regMission.portals().empty() && regMission.portals().front().open,
                "Bug #14 setup: portal did not open");
        // Bug #14: portal opened on an unstandable/blocked center tile (e.g. pillar/rock)
        // must resolve an adjacent entry stand (dxy==1) and capture Cornelius once stopped there.
        {
          std::uint16_t solidKind = 1u;
          for (std::size_t k = 1u; k < loadedReg.profile.native.terrain.size(); ++k) {
            if (loadedReg.profile.native.terrain[k].classification_94 == 16) {
              solidKind = static_cast<std::uint16_t>(k);
              break;
            }
          }
          mnm::encounter::InstalledMissionLoadOptions bOpts = gapOpts;
          bOpts.stitchFullRegion = true;
          bOpts.scriptOverrideText =
              "[EVENT_1]\r\n"
              "Valid = True\r\n"
              "EventType = PORTAL\r\n"
              "TimeElapsed = 1\r\n"
              "PortalPosition = LOCATION\r\n"
              "PortalLocation = CF54 PoP\r\n"
              "[EVENT_2]\r\n"
              "Valid = True\r\n"
              "EventType = TRAP\r\n"
              "TimeElapsed = 2\r\n"
              "TrapTarget = LOCATION\r\n"
              "TerrainEvent = CREATION\r\n"
              "CreatedTerrain = " + std::to_string(solidKind) + "\r\n"
              "TrapTargetLocation = BlockPortalCenter\r\n";
          auto bLoaded = mnm::encounter::loadInstalledCampaignMission(installRoot, bOpts);
          mnm::game::ScenarioAreaIndex bAreas = bLoaded.areas;
          const auto cf54Boxes = bLoaded.areas.findAreas("CF54 PoP");
          require(!cf54Boxes.empty(), "Bug #14 setup: CF54 PoP missing");
          const auto cf54Center = cf54Boxes.front().center(regDims.x, regDims.y);
          bAreas.addArea("BlockPortalCenter",
                         mnm::game::Point{cf54Center.x, cf54Center.y, 0},
                         mnm::game::Point{cf54Center.x, cf54Center.y, regDims.z - 1}, 0);
          auto bMission = mnm::encounter::CampaignMissionSession::create(
              bLoaded.profile, bOpts.seed,
              mnm::game::ScenarioRunner(bLoaded.script, bAreas, bLoaded.diplomacy,
                                        bLoaded.runnerConfig),
              bLoaded.missionConfig);
          for (int t = 0; t < 4; ++t)
            bMission.step();
          require(!bMission.portals().empty() && bMission.portals().front().open,
                  "Bug #14 setup: blocked-center portal did not open");
          const auto bPortalPos = bMission.portals().front().arenaPosition;
          const auto adjStand = bMission.resolvePortalEntryStand(bMission.portals().front());
          require(adjStand.has_value() && !(*adjStand == bPortalPos),
                  "Bug #14: blocked-center portal must resolve an adjacent entry stand");
          // Place Cornelius 1 tile beyond adjStand and walk him onto adjStand so he genuinely
          // arrives and stops at dxy==1 with destination==adjStand!
          const mnm::command_session::model::Cell approach{
              (adjStand->x + (adjStand->x - bPortalPos.x) + regDims.x) % regDims.x,
              (adjStand->y + (adjStand->y - bPortalPos.y) + regDims.y) % regDims.y,
              adjStand->z};
          require(bMission.relocateActor("Cornelius",
                                         bMission.config().coordTransform.toScript(approach)),
                  "Bug #14 setup: failed to place Cornelius on approach cell");
          const auto bGen = bMission.continuation().generations[0];
          bMission.command({{0u, bGen},
                            mnm::game::CreatureOrderKind::move,
                            mnm::game::Point{adjStand->x, adjStand->y, adjStand->z},
                            {}});
          for (int t = 0; t < 90 && !bMission.playerExitedViaPortal(); ++t)
            bMission.step();
          require(bMission.playerExitedViaPortal(),
                  "Bug #14: Cornelius stopped on adjacent stand beside blocked portal center was not captured");
        }
      }
    }
}

void testPe32CfgGuardRegressionsB(const std::filesystem::path &installRoot) {
    mnm::encounter::InstalledMissionLoadOptions gapOpts;
    gapOpts.realm = "Celtic";
    gapOpts.regionId = 1;
    gapOpts.seed = 41u;
    gapOpts.stitchFullRegion = false;
    gapOpts.autoCompleteDialogue = false;
    {
      // Regression 1 (Greek R9 Mount Erymanthos Army_0=Wandering, Army_1=Cornelius):
      // applyOriginalSavedWorld must NOT force PE32 slot 0 ("Wandering", isHuman=false)
      // to native owner 0 when slot 1 is explicitly Cornelius (isHuman=true).
      {
        mnm::encounter::InstalledMissionLoadOptions gr9Opts;
        gr9Opts.realm = "Greek";
        gr9Opts.regionId = 9;
        gr9Opts.difficulty = 1;
        gr9Opts.seed = 209u;
        gr9Opts.regionSeed = 209u;
        gr9Opts.stitchFullRegion = true;
        gr9Opts.loadCampaignWizardProfiles = true;
        gr9Opts.startEnemyWizardDormant = true;
        gr9Opts.autoCompleteDialogue = true;
        auto gr9Loaded = mnm::encounter::loadInstalledCampaignMission(installRoot, gr9Opts);
        auto gr9Session = gr9Loaded.start(209u);

        mnm::assets::SavedCampaignProgress gr9Camp;
        gr9Camp.realmName = "Greek";
        gr9Camp.activeBattleRegionId = 9u;
        gr9Camp.playerWizard.name = "Cornelius";

        const auto pCell = gr9Session.continuation().world.creatures[0].ai.position;
        const auto pScript = gr9Session.config().coordTransform.toScript(pCell);
        mnm::assets::SavedWorld gr9World;
        gr9World.stateSlots.push_back({0u, false, "Wandering", -1});
        gr9World.stateSlots.push_back({1u, true, "Cornelius", 0});
        gr9World.stateSlots.push_back({2u, false, "Theseus", 1});

        mnm::assets::SavedWorldCreature cornelius;
        cornelius.creatureId = 0u;
        cornelius.speciesId = 0u;
        cornelius.tileX = pScript.x;
        cornelius.tileY = pScript.y;
        cornelius.tileZ = pScript.z;
        cornelius.health = 295;
        cornelius.maxHealth = 380;
        cornelius.manaFp8 = 115 * 256;
        cornelius.maxMana = 115;
        cornelius.owner = 1; // PE32 Army_1 = Cornelius!
        gr9World.creatures.push_back(cornelius);

        mnm::assets::SavedWorldCreature giant;
        giant.creatureId = 3u;
        giant.speciesId = 21u;
        giant.tileX = pScript.x + 1;
        giant.tileY = pScript.y;
        giant.tileZ = pScript.z;
        giant.health = 420;
        giant.owner = 0; // PE32 Army_0 = Wandering (hostile!)
        gr9World.creatures.push_back(giant);

        const auto rep = gr9Session.applyOriginalSavedWorld(gr9World, gr9Camp);
        require(rep.restoredWizards == 1u && rep.restoredCreatures == 1u,
                "Greek R9 SavedWorld did not restore Cornelius + Wandering Giant");
        const auto &cAfter = gr9Session.continuation();
        require(cAfter.world.creatures[0].ai.owner == 0,
                "PE32 Army_1 Cornelius must map to native owner 0");
        bool sawHostileGiant = false;
        for (unsigned s = 1u; s < cAfter.world.creatures.size(); ++s) {
          const auto &a = cAfter.world.creatures[s];
          if (a.ai.active && a.ai.type == 21u) {
            require(a.ai.owner != 0,
                    "PE32 Army_0 Wandering Giant was wrongly mapped to player owner 0");
            require(cAfter.world.relation[0][unsigned(a.ai.owner)] == 0,
                    "Restored Wandering Giant must remain hostile to Cornelius");
            sawHostileGiant = true;
          }
        }
        require(sawHostileGiant, "Restored Wandering Giant missing from active creatures");
      }

      // Regression 2 (Celtic R6 The Misty Marshes):
      // Allied AI wizard (Percival) picking up Mana Sprite (19) must project into
      // ScenarioActorState::artefacts and trigger PossessingArmy=Percival EVENT_6 -> 7 -> 97.
      {
        mnm::encounter::InstalledMissionLoadOptions cr6Opts;
        cr6Opts.realm = "Celtic";
        cr6Opts.regionId = 6;
        cr6Opts.difficulty = 1;
        cr6Opts.seed = 106u;
        cr6Opts.regionSeed = 106u;
        cr6Opts.stitchFullRegion = true;
        cr6Opts.loadCampaignWizardProfiles = true;
        cr6Opts.startEnemyWizardDormant = true;
        cr6Opts.autoCompleteDialogue = true;
        auto cr6Loaded = mnm::encounter::loadInstalledCampaignMission(installRoot, cr6Opts);
        auto cr6Session = cr6Loaded.start(106u);
        for (unsigned t = 0u; t < 120u; ++t) {
          if (cr6Session.pausedForDialogue()) {
            if (auto dlg = cr6Session.pendingDialogue())
              cr6Session.acknowledgeDialogue(dlg->eventId);
          }
          cr6Session.step();
        }
        require(cr6Session.runner().isCompleted(6u) && cr6Session.runner().isCompleted(7u),
                "Celtic R6 Percival Mana Sprite pickup failed to complete EVENT_6 / EVENT_7 (PossessingArmy=Percival)");
      }

      // #15 ExecuteDialogue G03 (dead roster speaker cached lastScriptPosition + non-roster
      // "Redcap portrait" & SpeechArtefact focus) & #26 ExecuteTrap G03/G04 (TeleportSwap
      // performTeleport + cast cue 55 + discovery; DirectUnsummon sound 0x2d8 + no wizard exclusion):
      {
        const std::string dlgTrapScript =
            "[EVENT_1]\r\n"
            "Valid = True\r\n"
            "EventType = DEPLOYMENT\r\n"
            "TimeElapsed = 1\r\n"
            "DeployedCharacter = Camulos\r\n"
            "DeploymentType = LOCATION\r\n"
            "DeployedArmy = Camulos\r\n"
            "Temporary = False\r\n"
            "DeploymentLocation = CF54 PoP\r\n"
            "Wizard = True\r\n"
            "Levitation = 50\r\n"
            "[EVENT_2]\r\n"
            "Valid = True\r\n"
            "EventType = TRAP\r\n"
            "TimeElapsed = 2\r\n"
            "TrapTarget = CHARACTER\r\n"
            "TrapTargetCharacter = Camulos\r\n"
            "SourceLocation = CF54 PoP\r\n"
            "TrapSpell = 55\r\n"
            "[EVENT_3]\r\n"
            "Valid = True\r\n"
            "EventType = TRAP\r\n"
            "TimeElapsed = 3\r\n"
            "TrapTarget = CHARACTER\r\n"
            "TrapTargetCharacter = Camulos\r\n"
            "TrapSpell = 60\r\n"
            "[EVENT_4]\r\n"
            "Valid = True\r\n"
            "EventType = DIALOGUE\r\n"
            "TimeElapsed = 4\r\n"
            "SpeakingCharacter = Camulos\r\n"
            "SpeakerStatus = DEAD_IN_BATTLE\r\n"
            "Speech = Dead roster speaker cached coord test\r\n"
            "[EVENT_5]\r\n"
            "Valid = True\r\n"
            "EventType = DEPLOYMENT\r\n"
            "TimeElapsed = 4\r\n"
            "DeploymentType = LOCATION\r\n"
            "DeploymentLocation = CF54 PoP\r\n"
            "DeployedArtefact = 99\r\n"
            "[EVENT_6]\r\n"
            "Valid = True\r\n"
            "EventType = DIALOGUE\r\n"
            "TimeElapsed = 5\r\n"
            "SpeakingCharacter = MysteriousVoice\r\n"
            "SpeechArtefact = 99\r\n"
            "Speech = Non-roster Redcap portrait and artefact focus test\r\n";
        mnm::encounter::InstalledMissionLoadOptions dtOpts = gapOpts;
        dtOpts.stitchFullRegion = true;
        dtOpts.scriptOverrideText = dlgTrapScript;
        auto loadedDt = mnm::encounter::loadInstalledCampaignMission(installRoot, dtOpts);
        loadedDt.runnerConfig.autoCompleteDialogue = true;
        auto dtMission = mnm::encounter::CampaignMissionSession::create(
            loadedDt.profile, dtOpts.seed,
            mnm::game::ScenarioRunner(loadedDt.script, loadedDt.areas, loadedDt.diplomacy,
                                      loadedDt.runnerConfig),
            loadedDt.missionConfig);
        // Tick 1: deploy Camulos (levitating via Levitation=50).
        dtMission.step();
        const auto *cam1 = dtMission.findActor("Camulos");
        require(cam1 != nullptr, "G03/G04 parity test: Camulos failed to deploy");
        const unsigned camSlot = cam1->slot;
        require(dtMission.continuation().maintenance[camSlot].status819 > 0u,
                "G03/G04 parity test: Levitation=50 should initialize status819 > 0");
        // Tick 2: Teleport trap (Spell 55) -> full performTeleport (clears Levitation) + discovered + cast cue 55.
        dtMission.step();
        {
          const auto &c2 = dtMission.continuation();
          const auto *cam2 = dtMission.findActor("Camulos");
          require(cam2 && cam2->discovered,
                  "0x0056a093 ExecuteTrap G03: Teleport trap must unlock actor discovery");
          require(c2.maintenance[camSlot].status819 == 0u,
                  "0x0056a093 ExecuteTrap G03: Teleport trap must run full performTeleport (clearing Levitation)");
          bool sawTeleCue = false;
          for (const auto &cue : mnm::encounter::simulationCues(c2)) {
            if (cue.kind == mnm::encounter::SimulationCueKind::cast &&
                cue.spellOrCueId == 55u && cue.actorSlot == camSlot) {
              sawTeleCue = true;
              break;
            }
          }
          require(sawTeleCue, "0x0056a093 ExecuteTrap G03: Teleport trap must emit Spell 55 cast cue");
        }
        // Tick 3: DirectUnsummon trap (Spell 60) on wizard Camulos (NO wizard exclusion!) + sound 0x2d8.
        dtMission.step();
        const mnm::game::Point camCachedPos = dtMission.findActor("Camulos")->lastScriptPosition;
        {
          const auto &c3 = dtMission.continuation();
          require(!c3.world.creatures[camSlot].ai.active &&
                      c3.world.creatures[camSlot].ai.health == 0u,
                  "0x00569f97 ExecuteTrap G04: DirectUnsummon trap must unsummon wizards without exclusion");
          bool sawUnsummonSound = false;
          for (const auto &cue : mnm::encounter::simulationCues(c3)) {
            if (cue.kind == mnm::encounter::SimulationCueKind::effectCue &&
                cue.spellOrCueId == 0x2d8u && cue.actorSlot == camSlot) {
              sawUnsummonSound = true;
              break;
            }
          }
          require(sawUnsummonSound,
                  "0x00569f97 ExecuteTrap G04: DirectUnsummon trap must emit sound cue 0x2d8 (728)");
        }
        // Tick 4: Dead roster speaker dialogue (EVENT_4) + standalone artefact 99 drop (EVENT_5).
        dtMission.step();
        std::optional<mnm::command_session::model::Cell> art99Cell;
        if (dtMission.continuation().native.wizards) {
          for (const auto &item :
               dtMission.continuation().native.wizards->strategic.items) {
            if (item.active &&
                item.kind == mnm::command_session::NativeMapItemKind::ingredient &&
                item.itemId == 2u) {
              art99Cell = item.position;
              break;
            }
          }
        }
        require(art99Cell.has_value(),
                "G03/G04 parity test: DeployedArtefact=99 should spawn ingredient 2 on tick 4");
        // Tick 5..6: Non-roster SpeechArtefact dialogue (EVENT_6).
        for (int s = 0; s < 3 && dtMission.dialogueHistory().size() < 2u; ++s)
          dtMission.step();
        const auto &dlgs = dtMission.dialogueHistory();
        require(dlgs.size() >= 2u, "G03 ExecuteDialogue test expected 2 emitted dialogues");
        const auto &dRoster = dlgs[dlgs.size() - 2u].action;
        const auto &dNonRoster = dlgs[dlgs.size() - 1u].action;
        require(dRoster.resolvedLocation.has_value() &&
                    *dRoster.resolvedLocation == camCachedPos,
                "0x0056717a ExecuteDialogue G03: dead roster speaker must fall back to cached lastScriptPosition");
        require(dNonRoster.portrait == "Redcap portrait",
                "0x00567ac6 ExecuteDialogue G03: non-roster speaker with empty portrait must default to 'Redcap portrait'");
        const mnm::game::Point expectedArt99Script =
            dtMission.config().coordTransform.toScript(*art99Cell);
        require(dNonRoster.resolvedLocation.has_value() &&
                    *dNonRoster.resolvedLocation == expectedArt99Script,
                "0x00567ac6 ExecuteDialogue G03: non-roster dialogue with SpeechArtefact must focus artefact position");
      }

      // Regression 3 (Mid-battle SavedWorld restoration gaps):
      // applyOriginalSavedWorld must restore active worldObjects, open exit portals (ET 62),
      // door open/unlocked states from mapCells, and per-region completed EVT events (so
      // already-completed events do not re-fire after mid-battle .sav load).
      {
        const std::string restoreScript =
            "[EVENT_1]\r\n"
            "Valid = True\r\n"
            "EventType = EXPERIENCE\r\n"
            "TimeElapsed = 1\r\n"
            "DependentCharacter = Cornelius\r\n"
            "DependentCharacterStatus = ALIVE_IN_BATTLE\r\n"
            "ExperiencePoints = 50\r\n"
            "ExperienceType = CHARACTER\r\n"
            "ExperienceCharacter = Cornelius\r\n"
            "[EVENT_2]\r\n"
            "Valid = True\r\n"
            "EventType = PORTAL\r\n"
            "Complete1 = 1\r\n"
            "PortalPosition = LOCATION\r\n"
            "PortalLocation = CF54 PoP\r\n";
        mnm::encounter::InstalledMissionLoadOptions ropts = gapOpts;
        ropts.stitchFullRegion = true;
        ropts.scriptOverrideText = restoreScript;
        auto rLoaded = mnm::encounter::loadInstalledCampaignMission(installRoot, ropts);
        auto rSess = mnm::encounter::CampaignMissionSession::create(
            rLoaded.profile, ropts.seed,
            mnm::game::ScenarioRunner(rLoaded.script, rLoaded.areas, rLoaded.diplomacy,
                                      rLoaded.runnerConfig),
            rLoaded.missionConfig);

        // Register a closed door and verify SavedWorld mapCells opening restores it.
        const auto dims = rSess.continuation().world.dimensions;
        const auto pCell = rSess.continuation().world.creatures[0].ai.position;
        mnm::game::DoorInstance testDoor;
        testDoor.name = "SavedGate";
        testDoor.minCorner = {std::min(dims.x - 2, pCell.x + 2), pCell.y, pCell.z};
        testDoor.maxCorner = testDoor.minCorner;
        testDoor.tileHeight = 1;
        testDoor.state = mnm::game::DoorState::closed;
        testDoor.lockMode = mnm::game::DoorLockMode::keyObject;
        testDoor.requiredObjectNum = 51;
        const auto doorId = rSess.addDoor(testDoor);

        mnm::assets::SavedCampaignProgress scamp;
        scamp.realmName = "Celtic";
        scamp.activeBattleRegionId = 1u;
        scamp.playerWizard.name = "Cornelius";

        mnm::assets::SavedWorld sw;
        sw.counter = 249u;
        sw.mapWidth = static_cast<std::uint32_t>(dims.x);
        sw.mapHeight = static_cast<std::uint32_t>(dims.y);
        sw.mapDepth = static_cast<std::uint32_t>(dims.z);
        sw.mapCells.resize(static_cast<std::size_t>(dims.x) * dims.y * dims.z, {1u, 0x4100u});
        // Mark testDoor's cell as cleared/open (tileKind=0, flags=0).
        const std::size_t dIdx =
            (static_cast<std::size_t>(testDoor.minCorner.z) * static_cast<std::size_t>(dims.y) +
             static_cast<std::size_t>(testDoor.minCorner.y)) *
                static_cast<std::size_t>(dims.x) +
            static_cast<std::size_t>(testDoor.minCorner.x);
        sw.mapCells[dIdx] = {0u, 0u};

        // State slots with mid-mission diplomacy flip: Cornelius (0) & Camulos (1)
        // start HOSTILE in Celtic.cfg R1, but saved state flipped them to FRIENDLY +
        // shared vision + alliance lock!
        mnm::assets::SavedWorldStateSlot slotCorn;
        slotCorn.slot = 0u;
        slotCorn.isHuman = true;
        slotCorn.name = "Cornelius";
        slotCorn.wizardIndex = 0;
        slotCorn.hasDiplomacy = true;
        slotCorn.friendly[0] = 1u;
        slotCorn.friendly[1] = 1u;
        slotCorn.canView[1] = 1u;
        slotCorn.allianceLocked[1] = 1u;
        sw.stateSlots.push_back(slotCorn);

        mnm::assets::SavedWorldStateSlot slotCam;
        slotCam.slot = 1u;
        slotCam.isHuman = false;
        slotCam.name = "Camulos";
        slotCam.wizardIndex = 1;
        slotCam.hasDiplomacy = true;
        slotCam.friendly[0] = 1u;
        slotCam.friendly[1] = 1u;
        slotCam.canView[0] = 1u;
        slotCam.allianceLocked[0] = 1u;
        sw.stateSlots.push_back(slotCam);

        const auto pScr = rSess.config().coordTransform.toScript(pCell);
        mnm::assets::SavedWorldCreature cw;
        cw.creatureId = 0u;
        cw.speciesId = 0u;
        cw.tileX = pScr.x;
        cw.tileY = pScr.y;
        cw.tileZ = pScr.z;
        cw.health = 180;
        cw.maxHealth = 200;
        cw.manaFp8 = 40 * 256;
        cw.maxMana = 50;
        cw.owner = 0;
        // Carried inventory: key (51, 2 charges), Garlic ingredient (101 -> ing 4), relic (118)
        cw.inventory.push_back({0u, 51u, 0u, 0u, 0u, 2u, 1u});
        cw.inventory.push_back({1u, 101u, 0u, 0u, 0u, 1u, 1u});
        cw.inventory.push_back({2u, 118u, 0u, 0u, 0u, 1u, 1u});
        sw.creatures.push_back(cw);

        // Non-ordinary flying creature (Dragon, species 18): must NOT desync
        // Runtime::project generation identity or combat.cpp encounter experience.
        mnm::assets::SavedWorldCreature dragon{};
        dragon.creatureId = 7u;
        dragon.speciesId = 18u;
        dragon.tileX = std::min(dims.x - 2, pScr.x + 2);
        dragon.tileY = pScr.y;
        dragon.tileZ = std::min(dims.z - 2, pScr.z + 1);
        dragon.health = 120;
        dragon.owner = 1;
        sw.creatures.push_back(dragon);

        // 1 dropped relic (Tincal=99) + 1 Mana Sprite (19)
        mnm::assets::SavedWorldObject wo1{};
        wo1.objectId = 0u;
        wo1.objectType = 99u;
        wo1.tileX = pScr.x + 1;
        wo1.tileY = pScr.y;
        wo1.tileZ = pScr.z;
        wo1.charges = 1;
        sw.worldObjects.push_back(wo1);
        mnm::assets::SavedWorldObject wo2{};
        wo2.objectId = 1u;
        wo2.objectType = 19u;
        wo2.tileX = pScr.x + 3;
        wo2.tileY = pScr.y;
        wo2.tileZ = pScr.z;
        wo2.dataA = 30;
        sw.worldObjects.push_back(wo2);

        // 1 open portal (EffectType 62)
        mnm::assets::SavedWorldEffect pe{};
        pe.effectId = 126u;
        pe.effectType = 62u;
        pe.tileX = pScr.x + 4;
        pe.tileY = pScr.y;
        pe.tileZ = pScr.z;
        sw.effects.push_back(pe);

        // Mark EVENT_1 and EVENT_2 already completed (state == 2)
        sw.events.push_back({1u, true, 8u, 2u, 0, 0, 0});
        sw.events.push_back({2u, true, 4u, 2u, 0, 0, 0});

        const auto rep = rSess.applyOriginalSavedWorld(sw, scamp);
        require(rep.restoredWorldObjects == 2u, "expected 2 restored worldObjects");
        require(rep.restoredPortals == 1u && rSess.portals().size() == 1u &&
                    rSess.portals().front().open && rSess.portals().front().eventId == 2u,
                "expected 1 open restored portal bound to EVENT_2");
        require(rep.restoredOpenDoors == 1u &&
                    rSess.doors().findDoor(doorId)->state == mnm::game::DoorState::open,
                "expected door cleared in SavedWorld mapCells to restore as open");
        require(rep.restoredCompletedEvents == 2u && rSess.runner().isCompleted(1u) &&
                    rSess.runner().isCompleted(2u) && rSess.runner().elapsedTicks() == 249u,
                "expected EVENT_1 and EVENT_2 restored as completed at tick 249");
        require(rep.restoredInventoryItems == 3u &&
                    rSess.continuation().world.creatures[0].inventoryCount == 3u &&
                    rSess.actorHasDoorKey(0u, 51) &&
                    rSess.awardedIngredients().count(4u) == 1u &&
                    rSess.gainedItems().count(118) == 1u &&
                    rSess.continuation().native.wizards->controllers[0].spellbook.ingredients[4] >= 1u,
                "expected carried key/ingredient/relic inventory restored onto Cornelius");
        const int camOwner = rSess.ownerForArmy("Camulos");
        require(rep.restoredDiplomacyPairs == 2u &&
                    rSess.runner().diplomacy().areFriendly("Cornelius", "Camulos") &&
                    rSess.runner().diplomacy().canView("Cornelius", "Camulos") &&
                    rSess.runner().diplomacy().isAllianceLocked("Cornelius", "Camulos") &&
                    camOwner >= 0 && camOwner < 8 &&
                    rSess.continuation().world.relation[0][static_cast<std::size_t>(camOwner)] == 1u,
                "expected mid-mission diplomacy flip + shared vision + alliance lock restored");

        // Stepping must NOT re-fire already-completed EVENT_1 (+50 XP)!
        rSess.step();
        rSess.step();
        require(rSess.totalExperience() == 0,
                "already-completed EVENT_1 re-fired after mid-battle SavedWorld restore");
      }

      // Regression: EventManager::Save (0x0056cbe0) stores BOTH prePause (+0x10) and
      // postPause (+0x18) under state == 1. A repeating (NumberOfActions=-1) or one-shot
      // (NumberOfActions=1) event saved mid-postPause (state=1, prePause=0, postPause>0)
      // MUST wait out postPauseRemaining instead of immediately re-firing on tick 1.
      {
        const std::string postPauseScript =
            "[EVENT_1]\r\n"
            "Valid = True\r\n"
            "EventType = EXPERIENCE\r\n"
            "NumberOfActions = -1\r\n"
            "PostPause = 10\r\n"
            "TimeElapsed = 1\r\n"
            "ExperiencePoints = 25\r\n"
            "ExperienceType = CHARACTER\r\n"
            "ExperienceCharacter = Cornelius\r\n"
            "[EVENT_2]\r\n"
            "Valid = True\r\n"
            "EventType = EXPERIENCE\r\n"
            "NumberOfActions = 1\r\n"
            "PostPause = 10\r\n"
            "TimeElapsed = 1\r\n"
            "ExperiencePoints = 100\r\n"
            "ExperienceType = CHARACTER\r\n"
            "ExperienceCharacter = Cornelius\r\n";
        mnm::encounter::InstalledMissionLoadOptions ppOpts = gapOpts;
        ppOpts.scriptOverrideText = postPauseScript;
        auto loadedPp = mnm::encounter::loadInstalledCampaignMission(installRoot, ppOpts);
        auto ppSess = loadedPp.start(17u);
        mnm::assets::SavedCampaignProgress ppCamp{};
        ppCamp.difficulty = 1u;
        mnm::assets::SavedWorld ppWorld{};
        ppWorld.counter = 50u;
        // EVENT_1: repeating, state=1, rem=-1, prePause=0, postPause=4 (4 ticks of cooldown left)
        ppWorld.events.push_back({1u, true, 8u, 1u, -1, 0, 4});
        // EVENT_2: one-shot, state=1, rem=1, prePause=0, postPause=3 (3 ticks left before completing)
        ppWorld.events.push_back({2u, true, 8u, 1u, 1, 0, 3});
        const auto ppRep = ppSess.applyOriginalSavedWorld(ppWorld, ppCamp);
        require(ppRep.restoredActiveEvents == 2u,
                "expected 2 active postPause events restored");
        // Ticks 1..4: neither EVENT_1 nor EVENT_2 may re-fire; EVENT_2 completes on tick 3.
        for (int t = 1; t <= 4; ++t) {
          ppSess.step();
          require(ppSess.totalExperience() == 0,
                  "event saved in state=1 postPause must NOT re-fire before cooldown expires");
        }
        require(ppSess.runner().isCompleted(2u),
                "one-shot EVENT_2 must complete once restored postPause expires");
        // Tick 5: EVENT_1 is now idle again (repeating) and fires once (+25 XP), then re-enters postPause.
        ppSess.step();
        require(ppSess.totalExperience() == 25 && !ppSess.runner().isCompleted(1u) &&
                    ppSess.runner().isCompleted(2u),
                "repeating EVENT_1 should fire once after postPause expires; one-shot EVENT_2 must stay completed");
      }

      // Regression: mid-battle SavedWorld restore preserves finePosition, airborne flyers,
      // dead corpses, live FSM/timers (substate, routePhase, cooldown, rangedLatch, absorptionTimer,
      // fallStartZA4, visible[0..7]), PE32 phase slots & scheduler cadence, two-pass moving-actor
      // occupancy transfers, terrain edits (kind/links/flags), and active Gooey Blob (ET 26) zones.
      {
        mnm::encounter::InstalledMissionLoadOptions midOpts = gapOpts;
        midOpts.stitchFullRegion = true;
        auto loadedMid = mnm::encounter::loadInstalledCampaignMission(installRoot, midOpts);
        auto midSess = loadedMid.start(17u);
        const auto dims = midSess.continuation().world.dimensions;
        const auto p0 = midSess.continuation().world.creatures[0].ai.position;

        mnm::assets::SavedCampaignProgress midCamp{};
        midCamp.difficulty = 1u;
        mnm::assets::SavedWorld midWorld{};
        midWorld.counter = 42u;
        midWorld.hasCreatureScheduler = true;
        midWorld.schedulerCursor = 1u;
        midWorld.schedulerPhase20 = 2u;
        midWorld.schedulerVisPhase = 6u;
        midWorld.schedulerPhase90 = 42u;
        midWorld.mapWidth = static_cast<std::uint32_t>(dims.x);
        midWorld.mapHeight = static_cast<std::uint32_t>(dims.y);
        midWorld.mapDepth = static_cast<std::uint32_t>(dims.z);
        midWorld.mapCells.resize(midSess.continuation().native.cells.size());
        for (std::size_t idx = 0; idx < midWorld.mapCells.size(); ++idx) {
          midWorld.mapCells[idx].tileKind = midSess.continuation().native.cells[idx].kind;
          midWorld.mapCells[idx].links = midSess.continuation().native.cells[idx].links;
          midWorld.mapCells[idx].flags = midSess.continuation().native.cells[idx].flags;
        }
        // Carve a crater tile edit at an adjacent cell if in bounds.
        const int craterX = std::clamp(p0.x + 3, 0, dims.x - 1);
        const int craterY = std::clamp(p0.y, 0, dims.y - 1);
        const int craterZ = std::clamp(p0.z, 0, dims.z - 1);
        const std::size_t craterIdx =
            (static_cast<std::size_t>(craterZ) * static_cast<std::size_t>(dims.y) +
             static_cast<std::size_t>(craterY)) *
                static_cast<std::size_t>(dims.x) +
            static_cast<std::size_t>(craterX);
        midWorld.mapCells[craterIdx].tileKind = 0u;
        midWorld.mapCells[craterIdx].links = 0x0080u;
        midWorld.mapCells[craterIdx].flags = 0x0001u;

        mnm::assets::SavedWorldStateSlot st0{};
        st0.slot = 0u; st0.isHuman = true; st0.hasDiplomacy = true; st0.name = "Cornelius";
        st0.friendly[0] = 1u; st0.friendly[2] = 0u;
        mnm::assets::SavedWorldStateSlot st2{};
        st2.slot = 2u; st2.isHuman = false; st2.hasDiplomacy = true; st2.name = "Wandering";
        st2.friendly[2] = 1u; st2.friendly[0] = 0u;
        midWorld.stateSlots = {st0, st2};

        // Player wizard (PE32 ID 0) moving mid-stride from p0 -> p0 + (1,0,0)
        mnm::assets::SavedWorldCreature wiz{};
        wiz.creatureId = 0u; wiz.speciesId = 0u; wiz.owner = 0;
        wiz.tileX = p0.x; wiz.tileY = p0.y; wiz.tileZ = p0.z;
        wiz.worldX = p0.x * 32 + 7; wiz.worldY = p0.y * 32 - 3; wiz.worldZ = p0.z * 16 + 1;
        wiz.health = 180; wiz.maxHealth = 200; wiz.manaFp8 = 10240; wiz.maxMana = 50;
        wiz.behavior = 2u; wiz.action = 2u; wiz.motion618 = 1u; wiz.routePresentB8b = 1u;
        wiz.hasVisible = true; wiz.visible = {30, 0, 16, 0, 0, 0, 0, 0};
        wiz.hasRouteSnapshot = true;
        wiz.routeSnapshot[0] = static_cast<std::uint32_t>(std::clamp(p0.x + 1, 0, dims.x - 1));
        wiz.routeSnapshot[1] = static_cast<std::uint32_t>(p0.y);
        wiz.routeSnapshot[2] = static_cast<std::uint32_t>(p0.z);
        wiz.routeSnapshot[3] = 0u; wiz.routeSnapshot[4] = 1u;
        wiz.routeSnapshot[5] = wiz.routeSnapshot[0];
        wiz.routeSnapshot[6] = wiz.routeSnapshot[1];
        wiz.routeSnapshot[7] = wiz.routeSnapshot[2];
        wiz.routeSnapshot[117] = 40u; wiz.routeSnapshot[126] = 185u;
        wiz.routeSnapshot[127] = 234u; wiz.routeSnapshot[128] = 90u;

        // Allied creature (PE32 ID 2) right behind wiz moving INTO p0 (tests two-pass occupancy transfer!)
        // plus active stun/cooldown/rangedLatch/fallStartZA4/substate/routePhase/visible fields.
        mnm::assets::SavedWorldCreature ally{};
        ally.creatureId = 2u; ally.speciesId = 10u; ally.owner = 0;
        ally.tileX = std::clamp(p0.x - 1, 0, dims.x - 1); ally.tileY = p0.y; ally.tileZ = p0.z;
        ally.worldX = ally.tileX * 32 + 5; ally.worldY = ally.tileY * 32; ally.worldZ = ally.tileZ * 16 + 1;
        ally.health = 60; ally.behavior = 11u; ally.action = 2u; ally.substate684 = 5u;
        ally.routePhase688 = 1u; ally.cooldown66c = 7u; ally.rangedLatch670 = 1u;
        ally.routeRenewal6ac = 1u; ally.recent6b0 = 7u; ally.isUndeadF8 = 1u;
        ally.suspension9c = 12; ally.suspensionDdf = -3; ally.fallStartZA4 = 6u;
        ally.motion618 = 1u; ally.routePresentB8b = 1u;
        ally.hasVisible = true; ally.visible = {30, 0, 24, 0, 0, 0, 0, 0};
        ally.hasRouteSnapshot = true;
        ally.routeSnapshot[0] = static_cast<std::uint32_t>(p0.x);
        ally.routeSnapshot[1] = static_cast<std::uint32_t>(p0.y);
        ally.routeSnapshot[2] = static_cast<std::uint32_t>(p0.z);
        ally.routeSnapshot[3] = 0u; ally.routeSnapshot[4] = 1u;
        ally.routeSnapshot[5] = static_cast<std::uint32_t>(p0.x);
        ally.routeSnapshot[6] = static_cast<std::uint32_t>(p0.y);
        ally.routeSnapshot[7] = static_cast<std::uint32_t>(p0.z);
        ally.routeSnapshot[126] = 185u; ally.routeSnapshot[127] = 234u;

        // Dead corpse (PE32 ID 4) at (p0.x + 2, p0.y, p0.z)
        mnm::assets::SavedWorldCreature corpse{};
        corpse.creatureId = 4u; corpse.speciesId = 1u; corpse.owner = 2;
        corpse.tileX = std::clamp(p0.x + 2, 0, dims.x - 1); corpse.tileY = p0.y; corpse.tileZ = p0.z;
        corpse.worldX = corpse.tileX * 32; corpse.worldY = corpse.tileY * 32; corpse.worldZ = corpse.tileZ * 16 + 1;
        corpse.health = 0; corpse.corpseState = {180u, 1u, 0u};
        corpse.behavior = 5u; corpse.action = 3u;

        midWorld.creatures = {wiz, ally, corpse};

        // Active Gooey Blob (ET 26) at (craterX, craterY, craterZ)
        mnm::assets::SavedWorldEffect gooey{};
        gooey.effectId = 9u; gooey.effectType = 26u; gooey.spellId = 33; gooey.owner = 0;
        gooey.tileX = craterX; gooey.tileY = craterY; gooey.tileZ = craterZ;
        gooey.fineX = craterX * 32 + 16; gooey.fineY = craterY * 32 + 16; gooey.fineZ = craterZ * 16 + 8;
        gooey.sourceCreatureId = 0; gooey.remainingTicks = 120; gooey.aux1d6 = 9;
        midWorld.effects.push_back(gooey);

        // Active ET 30 Ornithopter (spell 84) warmup targeting wizard 0 (remainingTicks = 2 -> equips at +3 ticks).
        mnm::assets::SavedWorldEffect orni{};
        orni.effectId = 10u; orni.effectType = 30u; orni.spellId = 84; orni.owner = 0;
        orni.tileX = p0.x; orni.tileY = p0.y; orni.tileZ = p0.z;
        orni.fineX = p0.x * 32 + 16; orni.fineY = p0.y * 32 + 16; orni.fineZ = p0.z * 16 + 8;
        orni.sourceCreatureId = 0; orni.targetCreatureId = 0; orni.remainingTicks = 2;
        midWorld.effects.push_back(orni);

        const auto midRep = midSess.applyOriginalSavedWorld(midWorld, midCamp);
        midSess.setSimulationTick(42u);
        const auto &mc = midSess.continuation();
        require(midRep.restoredWizards == 1u && midRep.restoredCreatures == 1u &&
                    midRep.restoredDeadCorpses == 1u && midRep.restoredActiveEffects == 2u,
                "expected wizard, creature, dead corpse, Gooey Blob, and ET 30 Ornithopter restored");
        require(mc.native.tick == 42u && mc.scheduler.phase20 == 2 &&
                    mc.scheduler.phase90 == 42 &&
                    mc.native.ownerVisibility->scan.phase == 6u,
                "expected exact tick and CreatureManager scheduler phases restored");
        require(mc.world.creatures[0].finePosition.x == wiz.worldX &&
                    mc.world.creatures[0].finePosition.y == wiz.worldY &&
                    mc.world.creatures[0].ai.motion,
                "expected exact sub-tile finePosition and active motion preserved on wizard");
        require((mc.native.cells[craterIdx].flags & 0x20u) != 0u &&
                    mc.native.cells[craterIdx].links == 0x0080u,
                "expected crater cell links and Gooey Blob 0x20 flag restored");

        unsigned allySlot = UINT32_MAX;
        unsigned corpseSlot = UINT32_MAX;
        for (unsigned s = 1u; s < mc.world.creatures.size(); ++s) {
          if (mc.world.creatures[s].ai.active && mc.world.creatures[s].ai.type == 10u)
            allySlot = s;
          if (mc.world.creatures[s].ai.active && mc.world.creatures[s].ai.health == 0u)
            corpseSlot = s;
        }
        require(allySlot != UINT32_MAX && corpseSlot != UINT32_MAX,
                "expected restored ally and corpse slots");
        const auto &ra = mc.world.creatures[allySlot];
        require(mc.native.pe32PhaseSlots[allySlot] == 2u &&
                    mc.native.pe32PhaseSlots[corpseSlot] == 4u &&
                    ra.substate == 5u && ra.routePhase == 1u && ra.cooldown == 7u &&
                    mc.execution[allySlot].rangedLatch == 1u &&
                    mc.execution[allySlot].routeRenewal == 1u &&
                    mc.maintenance[allySlot].recent6b0 == 0u &&
                    ra.ai.physical == 1u &&
                    mc.execution[allySlot].absorptionTimer == 12u &&
                    mc.maintenance[allySlot].suspension == -3 &&
                    mc.movement[allySlot].landingKind == 6u &&
                    ra.ai.visible[0] == 30 && ra.ai.visible[2] == 24,
                "expected PE32 phase slots, FSM timers, fallStartZA4, and observer visibility preserved");
        require(mc.world.creatures[corpseSlot].ai.corpseA == 180u &&
                    mc.world.creatures[corpseSlot].ai.corpseB == 1u,
                "expected dead corpse timers restored");
        // Verify restored Gooey Blob action object & extended persistent zone.
        bool foundGooeyZone = false;
        for (const auto &ef : mc.native.wizards->effects) {
          if (ef.active && ef.spell == 33u && ef.extended &&
              ef.extended->kind == mnm::command_session::NativeExtendedEffectKind::persistentZone &&
              ef.extended->remainingTicks == 120u && ef.extended->pulseCounter == 9u &&
              ef.extended->appliedCount == 1u) {
            foundGooeyZone = true;
          }
        }
        require(foundGooeyZone, "expected active Gooey Blob persistentZone restored with exact timers");
        bool foundOrniEt30 = false;
        for (const auto &ef : mc.native.wizards->effects) {
          if (ef.active && ef.spell == 84u && ef.extended &&
              ef.extended->kind == mnm::command_session::NativeExtendedEffectKind::castDelivery &&
              ef.extended->hopsRemaining == 30u && ef.extended->pulseInterval == 3u &&
              ef.extended->target == 0u && ef.placement.active && ef.placement.initialized) {
            foundOrniEt30 = true;
          }
        }
        require(foundOrniEt30, "expected active ET 30 Ornithopter castDelivery restored with valid placement");
        // Stepping forward after mid-battle restore must not throw or violate invariants,
        // and must complete the restored ET 30 Ornithopter warmup cleanly.
        for (int k = 0; k < 5; ++k)
          midSess.step();
        require(midSess.continuation().world.creatures[0].animationKind == 3u &&
                    midSess.continuation().maintenance[0].flight809 > 0u,
                "expected restored ET 30 Ornithopter to equip wizard 0 after remainingTicks+1");

        // Regression: .sav modeKind == 1 (Excalibur) with saved modeAnim (+0x7d5) must restore
        // native.animation[slot].overlay with exact Anim::Load (0x00465370) pc/displayedRecord
        // and survive MNMMIS01 checkpoint round-trip.
        auto exWorld = midWorld;
        exWorld.creatures[1].modeKind = 1u;
        exWorld.creatures[1].status821 = 0u;
        exWorld.creatures[1].modeAnim = {41u, 0u, 0u, 6u};
        auto exSess = loadedMid.start(11u);
        exSess.applyOriginalSavedWorld(exWorld, midCamp);
        const auto &exc = exSess.continuation();
        unsigned exAllySlot = UINT32_MAX;
        for (unsigned s = 1u; s < exc.world.creatures.size(); ++s) {
          if (exc.world.creatures[s].ai.active && exc.world.creatures[s].ai.type == 10u) {
            exAllySlot = s;
            break;
          }
        }
        require(exAllySlot != UINT32_MAX, "expected Excalibur ally slot restored");
        const auto &exOv = exc.native.animation[exAllySlot].overlay;
        require(exc.world.creatures[exAllySlot].animationKind == 1u &&
                    exOv.bound && exOv.sequence == 41u &&
                    exOv.state.forward.pc == 6u &&
                    exOv.state.forward.displayedRecord == std::optional<std::size_t>{5u},
                "expected .sav Excalibur modeAnim (+0x7d5) restored into native overlay channel");
        const auto exCpBytes = exSess.exportCheckpointBytes();
        const auto exRestored = loadedMid.resume(exCpBytes);
        const auto &exRtOv = exRestored.continuation().native.animation[exAllySlot].overlay;
        require(exRtOv.bound && exRtOv.sequence == 41u &&
                    exRtOv.state.forward.pc == 6u &&
                    exRtOv.state.forward.displayedRecord == std::optional<std::size_t>{5u},
                "expected restored Excalibur modeAnim overlay state to survive MNMMIS01 round-trip");
      }

      // Regression: validateNativeOwnerSources must allow expandedPool + mixedSourceSplits
      // continuations that yield across a tick boundary mid-stage-4 (split-after-merge with
      // splitFirst == false), while still rejecting that state when !expandedPool or
      // !mixedSourceSplits.
      {
        const std::string mergeSplitScript =
            "[EVENT_1]\r\n"
            "Valid = True\r\n"
            "EventType = DEPLOYMENT\r\n"
            "TimeElapsed = 1\r\n"
            "DeployedCharacter = SplitRedcap1\r\n"
            "DeploymentType = LOCATION\r\n"
            "DeployedArmy = Camulos\r\n"
            "CreatureType = 5\r\n"
            "DeploymentLocation = CF54 PoP\r\n"
            "[EVENT_2]\r\n"
            "Valid = True\r\n"
            "EventType = DEPLOYMENT\r\n"
            "TimeElapsed = 1\r\n"
            "DeployedCharacter = SplitRedcap2\r\n"
            "DeploymentType = LOCATION\r\n"
            "DeployedArmy = Camulos\r\n"
            "CreatureType = 5\r\n"
            "DeploymentLocation = CF54 PoP\r\n";
        mnm::encounter::InstalledMissionLoadOptions msOpts = gapOpts;
        msOpts.startEnemyWizardDormant = false;
        msOpts.stitchFullRegion = true;
        msOpts.poolCapacity = 48u;
        msOpts.scriptOverrideText = mergeSplitScript;
        auto loadedMs = mnm::encounter::loadInstalledCampaignMission(installRoot, msOpts);
        auto msSess = loadedMs.start(17u);
        for (int t = 0; t < 3; ++t)
          msSess.step();
        auto cont = msSess.continuation();
        require(cont.native.wizards.has_value() && cont.native.ownerSources.has_value() &&
                    cont.native.ownerSources->expandedPool && cont.native.mixedSourceSplits,
                "expected expandedPool + mixedSourceSplits on stitched mission");
        auto &os = *cont.native.ownerSources;
        // Find or build a multi-member source node to synthesize a stage-4 split-after-merge yield.
        std::optional<unsigned> multiSource;
        for (const auto &row : os.planners) {
          if (row.planner && row.planner->members.size() >= 2u) {
            multiSource = row.source;
            break;
          }
        }
        if (!multiSource) {
          std::map<unsigned, std::vector<unsigned>> byOwner;
          for (const auto &row : os.planners) {
            if (row.planner && !row.planner->members.empty())
              byOwner[row.planner->owner].push_back(row.source);
          }
          for (const auto &[own, srcs] : byOwner) {
            if (srcs.size() >= 2u) {
              const auto ch = mnm::command_session::model::mergeOwnerSources(
                  os.storage, srcs[0], srcs[1]);
              for (auto task : ch.retiredTasks) {
                if (task < os.planners.size() && os.planners[task].planner &&
                    os.planners[task].planner->activeSerial) {
                  ++os.retirements;
                }
              }
              mnm::command_session::updateNativeWorldPlannerSources(cont);
              multiSource = ch.root;
              break;
            }
          }
        }
        require(multiSource.has_value(), "expected a multi-member owner source for stage-4 test");
        const auto mems = mnm::command_session::model::ownerSourceMembers(
            os.storage.sources.graph, *multiSource, 3);
        require(mems.size() >= 2u, "merged source must have >= 2 members");
        mnm::command_session::NativeOwnerSourceSearch srch{};
        srch.source = *multiSource;
        srch.decision.reset = false;
        srch.decision.stage = 4u;
        srch.inputs.members = mems;
        srch.inputs.speeds.assign(mems.size(), 1u);
        srch.inputs.splitFirst = false; // entered stage 4 via continueToSplitAfterMerge
        srch.inputs.weighted = false;
        const auto splitMems =
            mnm::command_session::model::ownerSourceSplitMembers(srch.inputs, 125u);
        srch.scratch = *cont.native.ownerPlanner;
        srch.scratch.actor = splitMems.front();
        srch.scratch.owner = static_cast<unsigned>(cont.world.creatures.at(mems.front()).ai.owner);
        srch.scratch.members = splitMems;
        srch.scratch.random = os.storage.sources.random;
        srch.scratch.selection = {};
        srch.scratch.selection.weighted = false;
        srch.scratch.active = std::nullopt;
        srch.scratch.grouped->perMember = true;
        srch.scratch.grouped->active = std::nullopt;
        srch.scratch.grouped->replanning->previous = std::nullopt;
        os.search = srch;

        // Valid under expandedPool + mixedSourceSplits:
        mnm::command_session::validateNativeOwnerSources(cont, false);

        // Must fail when mixedSourceSplits is disabled:
        auto noSplits = cont;
        noSplits.native.mixedSourceSplits = false;
        bool threwNoSplits = false;
        try {
          mnm::command_session::validateNativeOwnerSources(noSplits, false);
        } catch (const std::exception &) {
          threwNoSplits = true;
        }
        require(threwNoSplits, "stage-4 search must still fail when mixedSourceSplits is false");

        // Must fail when expandedPool is disabled (continueToSplitAfterMerge is expandedPool-only):
        auto nonExpanded = cont;
        nonExpanded.native.ownerSources->expandedPool = false;
        if (mems.size() <= 3u) {
          bool threwNonExp = false;
          try {
            mnm::command_session::validateNativeOwnerSources(nonExpanded, false);
          } catch (const std::exception &) {
            threwNonExp = true;
          }
          require(threwNonExp,
                  "non-expandedPool !splitFirst stage-4 search must still fail validation");
        }
      }

      // #49 0x00487570 Doors::LoadConfig G07/G08 (post-load unlocked-door 0x0080 tile flag pass)
      // & #12 0x005695c0 ExecutePortal G04 (DependentCharacter==PortalCharacter && DEAD_IN_BATTLE ->
      // status8cd=0x37 + airborne flying!=0 ET 0x3e forcedAirbornePortal override):
      {
        const std::string portalG04Script =
            "[EVENT_1]\r\n"
            "Valid = True\r\n"
            "EventType = DEPLOYMENT\r\n"
            "TimeElapsed = 1\r\n"
            "DeployedCharacter = Camulos\r\n"
            "DeploymentType = LOCATION\r\n"
            "DeployedArmy = Camulos\r\n"
            "Temporary = False\r\n"
            "DeploymentLocation = CF54 PoP\r\n"
            "Wizard = True\r\n"
            "[EVENT_2]\r\n"
            "Valid = True\r\n"
            "EventType = PORTAL\r\n"
            "DependentCharacter = Camulos\r\n"
            "DependentCharacterStatus = DEAD_IN_BATTLE\r\n"
            "PortalPosition = CHARACTER\r\n"
            "PortalCharacter = Camulos\r\n";
        mnm::encounter::InstalledMissionLoadOptions pgOpts = gapOpts;
        pgOpts.stitchFullRegion = true;
        pgOpts.scriptOverrideText = portalG04Script;
        auto loadedPg = mnm::encounter::loadInstalledCampaignMission(installRoot, pgOpts);
        // Find two existing door terrain definitions (TerrainDef[+0xac] != 0xff) in the
        // loaded profile without mutating immutable profile.native.terrain, configure one
        // unlocked (ObjectNum=-1) and one locked (ObjectNum=51) in doorCatalog, and verify
        // #49 G07/G08 post-load scan sets flags |= 0x0080 only on the unlocked door cell.
        std::uint16_t unlockedKind = 0u, lockedKind = 0u;
        std::uint32_t unlockedDoorId = UINT32_MAX, lockedDoorId = UINT32_MAX;
        for (std::size_t k = 1u; k < loadedPg.profile.native.terrain.size(); ++k) {
          const std::uint8_t dIdx = std::to_integer<std::uint8_t>(
              loadedPg.profile.native.terrain[k].unknown_98[0x14]);
          if (dIdx == 0xffu)
            continue;
          if (unlockedKind == 0u) {
            unlockedKind = static_cast<std::uint16_t>(k);
            unlockedDoorId = dIdx;
          } else if (dIdx != unlockedDoorId && lockedKind == 0u) {
            lockedKind = static_cast<std::uint16_t>(k);
            lockedDoorId = dIdx;
            break;
          }
        }
        auto doorProf = loadedPg.profile;
        std::size_t unlockedCellIdx = 0u, lockedCellIdx = 1u;
        if (unlockedKind != 0u && lockedKind != 0u) {
          loadedPg.missionConfig.doorCatalog.specs.clear();
          mnm::game::DoorRuleSpec uSpec{};
          uSpec.doorTypeId = unlockedDoorId;
          uSpec.requiredObjectNum = std::nullopt;
          mnm::game::DoorRuleSpec lSpec{};
          lSpec.doorTypeId = lockedDoorId;
          lSpec.requiredObjectNum = 51;
          loadedPg.missionConfig.doorCatalog.specs.push_back(uSpec);
          loadedPg.missionConfig.doorCatalog.specs.push_back(lSpec);
          std::sort(loadedPg.missionConfig.doorCatalog.specs.begin(),
                    loadedPg.missionConfig.doorCatalog.specs.end(),
                    [](const mnm::game::DoorRuleSpec &a, const mnm::game::DoorRuleSpec &b) {
                      return a.doorTypeId < b.doorTypeId;
                    });
          doorProf.initial.native.cells[unlockedCellIdx].kind = unlockedKind;
          doorProf.initial.native.cells[unlockedCellIdx].flags = 0x0001u;
          doorProf.initial.native.cells[lockedCellIdx].kind = lockedKind;
          doorProf.initial.native.cells[lockedCellIdx].flags = 0x0001u;
        }

        auto pgMission = mnm::encounter::CampaignMissionSession::create(
            doorProf, pgOpts.seed,
            mnm::game::ScenarioRunner(loadedPg.script, loadedPg.areas, loadedPg.diplomacy,
                                      loadedPg.runnerConfig),
            loadedPg.missionConfig);
        if (unlockedKind != 0u && lockedKind != 0u) {
          require((pgMission.continuation().native.cells[unlockedCellIdx].flags & 0x0080u) != 0u,
                  "0x004879d8 Doors::LoadConfig G08: post-load pass must set 0x0080 on unlocked door tile");
          require((pgMission.continuation().native.cells[lockedCellIdx].flags & 0x0080u) == 0u,
                  "0x004879d8 Doors::LoadConfig G08: post-load pass must NOT set 0x0080 on locked door tile");
        }

        // Now verify #12 ExecutePortal G04: defeating Camulos opens portal with status8cd = 0x37.
        pgMission.step();
        const auto *cam = pgMission.findActor("Camulos");
        require(cam != nullptr, "#12 G04 test: Camulos failed to deploy");
        const unsigned camSlot = cam->slot;
        require(pgMission.defeatActor("Camulos"), "#12 G04 test: failed to defeat Camulos");
        pgMission.step();
        require(!pgMission.portals().empty() && !pgMission.portals().front().forcedAirbornePortal &&
                    pgMission.portals().front().entryStarted,
                "0x00569934 ExecutePortal G04: grounded dead-character portal must capture character");
        require(pgMission.continuation().maintenance[camSlot].status8cd == 0x37,
                "0x00569934 ExecutePortal G04: DependentCharacter==PortalCharacter dead capture must set status8cd = 0x37 (55)");
      }
    }
}

void testCheckpointFidelityV38AndV5(const std::filesystem::path &installRoot) {
  // Regression suite for CMD1 v38 + MNMMIS01 v5 + cold-resume visibility preservation:
  //   1. CMD1 v38 persists NativeWizardController::lastCastTick & castSpellsThisTick so
  //      saving and reloading mid-tick cannot bypass RBF-08 ("Already cast this spell this tick").
  //   2. MNMMIS01 v5 persists keyUsesRemaining_ so a partially-used 3-use Hand of Glory (16)
  //      retains 2 remaining uses across reload and depletes on its 3rd unlock.
  //   3. CampaignMissionSession::fromCheckpoint preserves persisted actor.ai.visible decay
  //      timers instead of overwriting them back to 30.
  mnm::encounter::InstalledMissionLoadOptions opts;
  opts.realm = "Celtic";
  opts.regionId = 1;
  opts.seed = 91u;
  opts.stitchFullRegion = false;
  opts.autoCompleteDialogue = true;
  opts.startEnemyWizardDormant = true;
  opts.startingMana = 200u;
  opts.extraSpells = {74u};
  opts.scriptOverrideText = "[EVENT_1]\r\nValid = True\r\nEventType = EXPERIENCE\r\nTimeElapsed = 9999\r\nExperiencePoints = 10\r\n";
  auto loaded = mnm::encounter::loadInstalledCampaignMission(installRoot, opts);
  auto sess = loaded.start(opts.seed);
  sess.step();

  // (1) CMD1 v38: Cast Iron Skin (74) on Cornelius, export + cold-resume MNMMIS01 on the
  //     exact same tick, and confirm a duplicate Iron Skin cast is STILL rejected!
  {
    const auto &c = sess.continuation();
    const auto p0 = c.world.creatures[0].ai.position;
    mnm::game::CreatureIntent cast74;
    cast74.actor = mnm::game::Handle{0u, c.generations.at(0)};
    cast74.kind = mnm::game::CreatureOrderKind::cast;
    cast74.spell = 74u;
    cast74.target = cast74.actor;
    cast74.position = {p0.x, p0.y, p0.z};
    sess.command(cast74);

    const auto cpBytes = sess.exportCheckpointBytes();
    auto resumed = loaded.resume(cpBytes);
    bool dupRejected = false;
    try {
      resumed.command(cast74);
    } catch (const std::exception &ex) {
      dupRejected = std::string(ex.what()).find("Already cast this spell this tick") != std::string::npos;
    }
    require(dupRejected,
            "CMD1 v38: RBF-08 duplicate-cast guard must persist across cold MNMMIS01 reload");
  }

  // (2) MNMMIS01 v5: Grant 3-use Hand of Glory (16), unlock Door 1 (leaving 2 uses),
  //     cold-reload MNMMIS01, unlock Door 2 & Door 3 (depleting key), and confirm Door 4
  //     remains locked (key uses did NOT reset to 3 on reload).
  {
    auto kSess = loaded.start(opts.seed);
    const auto dims = kSess.continuation().world.dimensions;
    const auto p0 = kSess.continuation().world.creatures[0].ai.position;
    std::array<std::uint32_t, 4> doorIds{};
    const std::array<std::pair<int, int>, 4> offsets{{{1, 0}, {-1, 0}, {0, 1}, {0, -1}}};
    for (std::size_t i = 0; i < 4u; ++i) {
      mnm::game::DoorInstance d;
      d.name = "HogDoor_" + std::to_string(i);
      d.minCorner = {std::clamp(p0.x + offsets[i].first, 1, std::max(1, dims.x - 2)),
                     std::clamp(p0.y + offsets[i].second, 1, std::max(1, dims.y - 2)), p0.z};
      d.maxCorner = d.minCorner;
      d.tileHeight = 1;
      d.state = mnm::game::DoorState::closed;
      d.lockMode = mnm::game::DoorLockMode::keyObject;
      d.requiredObjectNum = mnm::game::kPe32DoorKeyMultiUseObjectId; // 16 = Hand of Glory (3 uses)
      d.consumeKeyOnUnlock = true;
      doorIds[i] = kSess.addDoor(d);
    }
    kSess.grantItem(mnm::game::kPe32DoorKeyMultiUseObjectId);
    require(kSess.interactDoor(doorIds[0], 0u) == mnm::game::DoorInteractionResult::unlockedAndOpened,
            "Hand of Glory use 1/3 should unlock Door 0");

    const auto cpBytes = kSess.exportCheckpointBytes();
    auto resumed = loaded.resume(cpBytes);
    require(resumed.interactDoor(doorIds[1], 0u) == mnm::game::DoorInteractionResult::unlockedAndOpened,
            "Hand of Glory use 2/3 should unlock Door 1 after reload");
    require(resumed.interactDoor(doorIds[2], 0u) == mnm::game::DoorInteractionResult::unlockedAndOpened,
            "Hand of Glory use 3/3 should unlock Door 2 and deplete key");
    require(resumed.interactDoor(doorIds[3], 0u) == mnm::game::DoorInteractionResult::lockedMissingKey,
            "MNMMIS01 v5: depleted Hand of Glory must NOT unlock Door 3 (key uses must persist across reload)");
  }

  // (3) Cold resume must preserve exact actor.ai.visible decay values (e.g., 26 != 30).
  {
    auto vSess = loaded.start(opts.seed);
    vSess.step();
    auto cp = vSess.exportCheckpoint();
    auto cont = mnm::command_session::decode(cp.simulationState.systems);
    cont.world.creatures[0].ai.visible[0] = 26;
    cp.simulationState.systems = mnm::command_session::encode(cont);
    const auto cpBytes = mnm::encounter::encodeMissionCheckpoint(cp);
    auto resumed = loaded.resume(cpBytes);
    require(resumed.continuation().world.creatures[0].ai.visible[0] == 26,
            "fromCheckpoint must preserve persisted actor.ai.visible decay timers instead of clobbering to 30");
  }
}

void testAll37All4DifficultySweepFixes(const std::filesystem::path &installRoot) {
  // (1) High-HP boss valuation & path danger domain (Greek R7 D2 12,500 HP boss:
  //     combatValue[5] = 1,036,867 > legacy 1,000,000 ceiling).
  {
    mnm::reconstruction::combat::OwnerPlannerActor boss{};
    boss.position = {10, 10, 4};
    boss.speed = 400;
    boss.combatValue = {187500, 187500, 187500, 187500, 75000, 1036867};
    boss.danger = 2500000;
    mnm::reconstruction::combat::validateOwnerPlannerActor(boss);
    const auto feats = mnm::reconstruction::combat::hostileTaskCandidateFeatures(
        boss, boss, {64, 64, 16}, 64, {20, 2500000, 2500000}, false);
    require(feats.size() == 72u, "high-HP boss candidate feature vector size");

    mnm::reconstruction::combat::OwnerTaskPathTotals totals{};
    mnm::reconstruction::combat::addOwnerTaskPath(totals, 400, 300, 0, 2500000, 2500000);
    require(totals.danger == 2500000 && totals.risk == 2500000,
            "high-danger boss path accumulation must accept >1M regional danger");

    bool negativeRejected = false;
    try {
      auto bad = boss;
      bad.combatValue[5] = -1;
      mnm::reconstruction::combat::validateOwnerPlannerActor(bad);
    } catch (const std::invalid_argument &) {
      negativeRejected = true;
    }
    require(negativeRejected, "negative combatValue must remain rejected");
  }

  // (2) Spell 86 (Illusion) cloning a Wizard into a previously-used dynamic summon pool
  //     slot (Medieval R9/R11/R12/R14): Runtime::project must publish the reborn generation
  //     even when worldSummonGenerations[slot] is cleared to 0 for the wizard clone,
  //     usedSummonSlots[slot] must also clear to 0, and cold MNMMIS01 reload must pass
  //     validateNativeWizardConfiguration and continue bit-exact.
  {
    mnm::encounter::InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 1;
    opts.difficulty = 0;
    opts.seed = 97u;
    opts.stitchFullRegion = false;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = true;
    opts.startingMana = 500u;
    opts.extraSpells = {10u, 86u};
    opts.scriptOverrideText =
        "[EVENT_1]\r\nValid = True\r\nEventType = EXPERIENCE\r\nTimeElapsed = 9999\r\nExperiencePoints = 10\r\n";
    auto loaded = mnm::encounter::loadInstalledCampaignMission(installRoot, opts);
    auto sess = loaded.start(opts.seed);
    sess.step();

    // Step A: Summon a Brownie (spell 10) into a dynamic pool slot so usedSummonSlots[S] == 1.
    const auto p0 = sess.continuation().world.creatures[0].ai.position;
    {
      mnm::game::CreatureIntent cast10;
      cast10.actor = mnm::game::Handle{0u, sess.continuation().generations.at(0)};
      cast10.kind = mnm::game::CreatureOrderKind::cast;
      cast10.spell = 10u;
      cast10.position = {p0.x, p0.y, p0.z};
      sess.command(cast10);
    }
    unsigned reusedSlot = UINT32_MAX;
    for (int t = 0; t < 40 && reusedSlot == UINT32_MAX; ++t) {
      sess.step();
      const auto &c = sess.continuation();
      for (unsigned s = 2u; s < c.world.creatures.size(); ++s) {
        if (c.world.creatures[s].ai.active && c.world.creatures[s].ai.health > 0u &&
            c.native.wizards && c.native.wizards->usedSummonSlots.at(s) != 0u) {
          reusedSlot = s;
          break;
        }
      }
    }
    require(reusedSlot != UINT32_MAX, "spell 10 must populate a dynamic summon pool slot");
    const unsigned genBeforeReuse = sess.continuation().generations.at(reusedSlot);

    // Step B: Kill that summon cleanly and wait for its cast delivery effect to clear so
    //         slot `reusedSlot` is the first available pool slot with usedSummonSlots == 1.
    {
      auto cp = sess.exportCheckpoint();
      auto c = mnm::command_session::decode(cp.simulationState.systems);
      auto &victim = c.world.creatures.at(reusedSlot);
      mnm::command_session::NativeCreatureGeometry geom(c, sess.profile().native);
      geom.reserve(victim, victim.ai.position, false);
      victim.ai.active = false;
      victim.ai.health = 0u;
      cp.simulationState.systems = mnm::command_session::encode(c);
      sess = loaded.resume(mnm::encounter::encodeMissionCheckpoint(cp));
    }
    for (int t = 0; t < 20; ++t) {
      sess.step();
      if (mnm::command_session::nativeWorldSummonAvailable(sess.continuation(), reusedSlot))
        break;
    }
    require(mnm::command_session::nativeWorldSummonAvailable(sess.continuation(), reusedSlot),
            "dead summon slot must become reusable");

    // Step C: Cast Spell 86 (Illusion) targeting Wizard 0 -> must reuse `reusedSlot`
    //         without throwing "native command publication identity differs".
    {
      const auto wizPos = sess.continuation().world.creatures[0].ai.position;
      mnm::game::CreatureIntent cast86;
      cast86.actor = mnm::game::Handle{0u, sess.continuation().generations.at(0)};
      cast86.kind = mnm::game::CreatureOrderKind::cast;
      cast86.spell = 86u;
      cast86.target = cast86.actor;
      cast86.position = {wizPos.x, wizPos.y, wizPos.z};
      sess.command(cast86);
    }
    bool foundWizardIllusion = false;
    for (int t = 0; t < 40 && !foundWizardIllusion; ++t) {
      sess.step();
      const auto &c = sess.continuation();
      const auto &clone = c.world.creatures.at(reusedSlot);
      if (clone.ai.active && clone.ai.kind == 0u && clone.block7c != 0u) {
        foundWizardIllusion = true;
        require(c.generations.at(reusedSlot) == genBeforeReuse + 1u,
                "reused wizard-clone slot must increment generation");
        require(c.native.worldSummonGenerations &&
                    c.native.worldSummonGenerations->at(reusedSlot) == 0u,
                "wizard clone must clear worldSummonGenerations[slot] to 0");
        require(c.native.wizards && c.native.wizards->usedSummonSlots.at(reusedSlot) == 0u,
                "wizard clone must clear usedSummonSlots[slot] to 0 for reload validation");
      }
    }
    require(foundWizardIllusion, "Spell 86 Illusion must spawn a wizard clone into reused slot");

    // Step D: Cold MNMMIS01 checkpoint reload must pass validateNativeWizardConfiguration
    //         and step cleanly with matching wizard-clone state.
    const auto cpBytes = sess.exportCheckpointBytes();
    auto resumed = loaded.resume(cpBytes);
    for (int t = 0; t < 5; ++t) {
      sess.step();
      resumed.step();
    }
    require(sess.continuation().world.creatures.at(reusedSlot).ai.health ==
                resumed.continuation().world.creatures.at(reusedSlot).ai.health &&
            sess.continuation().generations.at(reusedSlot) ==
                resumed.continuation().generations.at(reusedSlot),
            "wizard Illusion clone must reload and continue bit-exact across MNMMIS01");
  }

  // (3) Special summon (Spell 86 Illusion) must NOT call geometry.reserve() on an occupied
  //     fallback cell returned by pe32FindNearestValidPlacement when all cells in r=0..5
  //     are occupied (Medieval R14 occupancy reservation conflict).
  {
    mnm::encounter::InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 1;
    opts.difficulty = 0;
    opts.seed = 98u;
    opts.stitchFullRegion = false;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = true;
    opts.startingMana = 300u;
    opts.extraSpells = {86u};
    opts.scriptOverrideText =
        "[EVENT_1]\r\nValid = True\r\nEventType = EXPERIENCE\r\nTimeElapsed = 9999\r\nExperiencePoints = 10\r\n";
    auto loaded = mnm::encounter::loadInstalledCampaignMission(installRoot, opts);
    auto sess = loaded.start(opts.seed);
    sess.step();

    // Cast Spell 86 (Illusion) first so its cast-delivery effect is in flight, then mark
    // every cell in a 13x13x5 volume around Cornelius as occupied by an unrelated slot
    // so both pe32FindNearestValidPlacement (occupied fallback) and findLegalStandNear
    // (r<=6) find zero unoccupied cells when the delivery resolves.
    const auto wizPos = sess.continuation().world.creatures[0].ai.position;
    mnm::game::CreatureIntent cast86;
    cast86.actor = mnm::game::Handle{0u, sess.continuation().generations.at(0)};
    cast86.kind = mnm::game::CreatureOrderKind::cast;
    cast86.spell = 86u;
    cast86.target = cast86.actor;
    cast86.position = {wizPos.x, wizPos.y, wizPos.z};
    sess.command(cast86);

    {
      auto cp = sess.exportCheckpoint();
      auto c = mnm::command_session::decode(cp.simulationState.systems);
      const auto d = c.world.dimensions;
      for (int dz = -2; dz <= 3; ++dz) {
        const int z = wizPos.z + dz;
        if (z < 0 || z >= d.z)
          continue;
        for (int dy = -6; dy <= 6; ++dy) {
          for (int dx = -6; dx <= 6; ++dx) {
            const int x = (wizPos.x + dx + d.x) % d.x;
            const int y = (wizPos.y + dy + d.y) % d.y;
            const std::size_t idx =
                (std::size_t(z) * std::size_t(d.y) + std::size_t(y)) * std::size_t(d.x) +
                std::size_t(x);
            auto &cell = c.native.cells.at(idx);
            if (cell.occupant == 0xffffu) {
              cell.flags |= 1u;
              cell.occupant = 2u; // occupied by another slot
            }
          }
        }
      }
      ++c.native.cellEpoch;
      cp.simulationState.systems = mnm::command_session::encode(c);
      sess = loaded.resume(mnm::encounter::encodeMissionCheckpoint(cp));
    }

    for (int t = 0; t < 40; ++t)
      sess.step(); // Must NOT throw "native occupancy reservation conflicts"
  }

  // (4) Exact Chaos.exe EVT TriggerCreatureType=0 / ExcludeCreatureType=0 matching ALL
  //     wizard species {0, 24, 25, 26}, not only player species 0 (Engine Bug #20:
  //     Medieval R4 EVENT_87 ExcludeCreatureType=0 TrapSpell=60 Unsummon must never
  //     unsummon rival wizard Ariadne whose speciesId is 24).
  {
    ScenarioAreaIndex areas;
    areas.addArea("TrapPad", {10, 10, 2}, {12, 12, 4});
    for (const std::int32_t wizSpecies : {0, 24, 25, 26}) {
      ScenarioScript script;
      {
        ScenarioEvent excl;
        excl.id = 1;
        excl.type = ScenarioEventType::trap;
        excl.conditions.triggerLocation = "TrapPad";
        excl.conditions.triggerTarget = "CREATURE_TYPE";
        excl.conditions.excludeCreatureType = 0;
        excl.trap.trapSpell = 60;
        excl.trap.trapTargetLocation = "TrapPad";
        script.events.push_back(excl);
      }
      {
        ScenarioEvent incl;
        incl.id = 2;
        incl.type = ScenarioEventType::experience;
        incl.conditions.triggerLocation = "TrapPad";
        incl.conditions.triggerTarget = "CREATURE_TYPE";
        incl.conditions.triggerCreatureType = 0;
        incl.experience.experiencePoints = 10;
        script.events.push_back(incl);
      }
      ScenarioRunner runner(script, areas);
      ScenarioWorldView world;
      ScenarioActorState wiz;
      wiz.name = "RivalWiz";
      wiz.army = "Ariadne";
      wiz.speciesId = wizSpecies;
      wiz.isWizard = true;
      wiz.position = {11, 11, 2};
      world.actors.push_back(wiz);
      (void)runner.step(world);
      require(!runner.isCompleted(1u),
              "ExcludeCreatureType=0 must exclude rival wizard species 0/24/25/26");
      require(runner.isCompleted(2u),
              "TriggerCreatureType=0 must match rival wizard species 0/24/25/26");

      // A non-wizard creature (species 10 Redcap) on the same pad must still trigger ExcludeCreatureType=0.
      ScenarioActorState redcap;
      redcap.name = "ScoutRedcap";
      redcap.army = "Ariadne";
      redcap.speciesId = 10;
      redcap.isWizard = false;
      redcap.position = {11, 11, 2};
      world.actors.push_back(redcap);
      (void)runner.step(world);
      require(runner.isCompleted(1u),
              "ExcludeCreatureType=0 must still trigger for non-wizard creature species");
    }

    // End-to-end Medieval R4 (Altaripa) verification: Ariadne deploys with rival wizard
    // speciesId=24; walking her directly into EVENT_87 (ExcludeCreatureType=0, TrapSpell=60
    // Unsummon) must leave her alive at full HP.
    InstalledMissionLoadOptions m4Opts;
    m4Opts.realm = "Medieval";
    m4Opts.regionId = 4;
    m4Opts.difficulty = 0;
    m4Opts.seed = 18u;
    m4Opts.regionSeed = 18u;
    m4Opts.autoCompleteDialogue = true;
    m4Opts.startEnemyWizardDormant = true;
    m4Opts.stitchFullRegion = true;
    m4Opts.loadCampaignWizardProfiles = true;
    auto loadedM4 = loadInstalledCampaignMission(installRoot, m4Opts);
    const ScenarioEvent *ev87 = nullptr;
    for (const auto &ev : loadedM4.script.events) {
      if (ev.id == 87u) {
        ev87 = &ev;
        break;
      }
    }
    require(ev87 != nullptr && ev87->conditions.excludeCreatureType == 0 &&
                ev87->trap.trapSpell == 60 && ev87->conditions.triggerLocation.has_value(),
            "Medieval R4 EVENT_87 must be ExcludeCreatureType=0 TrapSpell=60");
    const auto trapCenter =
        loadedM4.areas.centerOf(*ev87->conditions.triggerLocation);
    require(trapCenter.has_value(), "Medieval R4 EVENT_87 triggerLocation must resolve");

    auto m4 = loadedM4.start(18u);
    unsigned ariadneSlot = UINT32_MAX;
    std::int32_t ariadneSpecies = -1;
    for (int t = 0; t < 200 && ariadneSlot == UINT32_MAX; ++t) {
      (void)m4.step();
      for (const auto &act : m4.actors()) {
        if (act.name == "Ariadne") {
          ariadneSlot = act.slot;
          ariadneSpecies = act.speciesId;
          break;
        }
      }
    }
    require(ariadneSlot != UINT32_MAX && ariadneSpecies >= 24 && ariadneSpecies <= 26,
            "Medieval R4 Ariadne must deploy with rival wizard speciesId in 24..26");
    require(m4.relocateActor("Ariadne", *trapCenter),
            "failed to relocate Ariadne into Medieval R4 EVENT_87 trap zone");
    for (int t = 0; t < 30; ++t)
      (void)m4.step();
    const auto &ar = m4.continuation().world.creatures.at(ariadneSlot);
    require(ar.ai.active && ar.ai.health > 0u,
            "Medieval R4 EVENT_87 (ExcludeCreatureType=0 Unsummon) must not unsummon Ariadne");
  }
  // 5) Engine Bug #21: Dynamic terrain mutation (doors, script traps, Fire burn-out, BlastWave
  //    collapse) changing c.native.cells[cell].kind underneath an active Type-3 projectile must
  //    refresh state.movement.terrain from live MapCell::kind instead of throwing
  //    "Effect transition terrain reference mismatch".
  {
    InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 1;
    opts.difficulty = 1;
    opts.seed = 18u;
    opts.regionSeed = 18u;
    auto loaded = loadInstalledCampaignMission(installRoot, opts);
    if (loaded.profile.initial.native.wizards &&
        !loaded.profile.initial.native.wizards->controllers.empty()) {
      loaded.profile.initial.native.wizards->controllers[0].maximumMana =
          std::max(loaded.profile.initial.native.wizards->controllers[0].maximumMana, 200u);
      loaded.profile.initial.native.wizards->admission.resource[0] = 100u * 256u;
    }
    auto live = createLive(loaded.profile, 18u);
    for (int t = 0; t < 4; ++t)
      (void)live.step();
    const auto wizPos = live.continuation().world.creatures.at(0).ai.position;
    const auto dims = live.continuation().world.dimensions;
    CreatureIntent cast71;
    cast71.actor = Handle{0u, live.continuation().generations.at(0)};
    cast71.kind = CreatureOrderKind::cast;
    cast71.spell = 71u;
    cast71.position = Point{(wizPos.x + 12) % dims.x, wizPos.y, wizPos.z};
    live.command(cast71);
    bool mutatedUnderProjectile = false;
    for (int t = 0; t < 30; ++t) {
      (void)live.step();
      if (!mutatedUnderProjectile && live.continuation().native.wizards) {
        for (const auto &ef : live.continuation().native.wizards->effects) {
          if (ef.active && ef.placement.active &&
              (ef.placement.type == 2u || ef.placement.type == 3u) &&
              ef.placement.cell < live.continuation().native.cells.size()) {
            const unsigned cellIdx = ef.placement.cell;
            const std::uint16_t curKind = live.continuation().native.cells[cellIdx].kind;
            const std::uint16_t altKind =
                (curKind == 0u && loaded.profile.native.terrain.size() > 1u) ? 1u : 0u;
            live.mutate([&](cs::Continuation &cont) {
              cont.native.cells[cellIdx].kind = altKind;
              ++cont.native.cellEpoch;
            });
            mutatedUnderProjectile = true;
            break;
          }
        }
      }
    }
    require(mutatedUnderProjectile,
            "Bug #21 test expected an active Type-3 Fireball projectile to mutate terrain under");
  }
  // 6) Engine Bug #22: SPELL_86 (Illusion) cloning a non-ordinary creature (type=27, kind=1,
  //    not isWizardKind and not isOrdinaryCombatType) into a dynamic summon slot must clear
  //    worldSummonGenerations[slot] and usedSummonSlots[slot] instead of throwing
  //    "World summon slot generation".
  {
    InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 1;
    opts.difficulty = 1;
    opts.seed = 18u;
    opts.regionSeed = 18u;
    auto loaded = loadInstalledCampaignMission(installRoot, opts);
    if (loaded.profile.initial.native.wizards &&
        !loaded.profile.initial.native.wizards->controllers.empty()) {
      loaded.profile.initial.native.wizards->controllers[0].learned[86u] = true;
      loaded.profile.initial.native.wizards->controllers[0].maximumMana =
          std::max(loaded.profile.initial.native.wizards->controllers[0].maximumMana, 200u);
    }
    auto live = createLive(loaded.profile, 18u);
    for (int t = 0; t < 4; ++t)
      (void)live.step();
    unsigned targetSlot = UINT32_MAX;
    const auto &initCont = live.continuation();
    for (unsigned i = 1u; i < initCont.world.creatures.size(); ++i) {
      const auto &cr = initCont.world.creatures[i];
      if (!cr.ai.active || cr.ai.health == 0u || cr.ai.kind != 1u)
        continue;
      if (initCont.native.ownerPlanner &&
          (initCont.native.ownerPlanner->actor == i ||
           std::find(initCont.native.ownerPlanner->members.begin(),
                     initCont.native.ownerPlanner->members.end(),
                     i) != initCont.native.ownerPlanner->members.end())) {
        continue;
      }
      targetSlot = i;
      break;
    }
    require(targetSlot != UINT32_MAX, "Bug #22 test requires a living non-planner creature");
    const auto wizPos = live.continuation().world.creatures.at(0).ai.position;
    live.mutate([&](cs::Continuation &cont) {
      cs::NativeCreatureGeometry geom(cont, loaded.profile.native);
      auto &tgt = cont.world.creatures.at(targetSlot);
      geom.reserve(tgt, tgt.ai.position, false);
      const auto &nt27 = loaded.profile.native.types.at(27u);
      tgt.ai.type = 27u;
      tgt.ai.kind = 1u;
      tgt.width = static_cast<unsigned>(nt27.width);
      tgt.height = static_cast<unsigned>(nt27.height);
      tgt.movementKind = static_cast<unsigned>(nt27.movementKind);
      const cs::model::Cell nearPos{wizPos.x + 1, wizPos.y, wizPos.z};
      tgt.ai.position = nearPos;
      geom.snap(tgt, nearPos);
      geom.reserve(tgt, nearPos, true);
      if (cont.native.worldSummonGenerations &&
          targetSlot < cont.native.worldSummonGenerations->size()) {
        (*cont.native.worldSummonGenerations)[targetSlot] = 0u;
      }
      if (cont.native.wizards && targetSlot < cont.native.wizards->usedSummonSlots.size()) {
        cont.native.wizards->usedSummonSlots[targetSlot] = 0u;
      }
      if (cont.native.ownerSources)
        cs::updateNativeWorldPlannerSources(cont);
      if (cont.native.wizards && !cont.native.wizards->admission.resource.empty()) {
        cont.native.wizards->admission.resource[0] = 100u * 256u;
      }
    });
    CreatureIntent cast86;
    cast86.actor = Handle{0u, live.continuation().generations.at(0)};
    cast86.kind = CreatureOrderKind::cast;
    cast86.spell = 86u;
    cast86.target = Handle{targetSlot, live.continuation().generations.at(targetSlot)};
    live.command(cast86);
    bool foundType27Illusion = false;
    for (int t = 0; t < 45; ++t) {
      (void)live.step();
      const auto &cont = live.continuation();
      for (unsigned i = 1u; i < cont.world.creatures.size(); ++i) {
        const auto &cr = cont.world.creatures[i];
        if (i != targetSlot && cr.ai.active && cr.block7c != 0u && cr.ai.type == 27u) {
          foundType27Illusion = true;
          require(!cont.native.worldSummonGenerations ||
                      (*cont.native.worldSummonGenerations)[i] == 0u,
                  "Bug #22: type=27 Illusion clone must have worldSummonGenerations == 0");
          require(!cont.native.wizards || cont.native.wizards->usedSummonSlots[i] == 0u,
                  "Bug #22: type=27 Illusion clone must have usedSummonSlots == 0");
        }
      }
    }
    require(foundType27Illusion,
            "Bug #22 test expected SPELL_86 to spawn a type=27 Illusion clone without throwing");
  }
}

void testSavedWorldTripleCheckRegressionFixes(const std::filesystem::path &installRoot) {
  // 1. OracleTapeRecorder unit check (pe32PhaseSlots remapping + command syntax).
  {
    mnm::test_oracle::OracleTapeRecorder rec(true, 2u, true);
    rec.setBaseTick(25u);
    rec.recordReseed(25u, 12345u);
    mnm::command_session::Continuation c;
    c.world.creatures.resize(4);
    c.native.pe32PhaseSlots = {0u, 29u, 30u, 31u};
    CreatureIntent mv;
    mv.actor = Handle{1u, 1u};
    mv.kind = CreatureOrderKind::move;
    mv.position = Point{10, 12, 3};
    rec.recordIntent(32u, c, mv);
    CreatureIntent atk;
    atk.actor = Handle{1u, 1u};
    atk.kind = CreatureOrderKind::attack;
    atk.target = Handle{2u, 1u};
    rec.recordIntent(37u, c, atk);
    CreatureIntent cst;
    cst.actor = Handle{0u, 1u};
    cst.kind = CreatureOrderKind::cast;
    cst.spell = 72u;
    cst.position = Point{14, 15, 3};
    rec.recordIntent(42u, c, cst);
    rec.recordStop(44u, c, 1u);
    rec.recordIface(45u, "MAP_ROTATED", std::nullopt, std::nullopt);
    const std::string text = rec.render();
    require(text.find("reseed 25 12345\n") != std::string::npos,
            "OracleTapeRecorder must emit reseed directive");
    require(text.find("move 30 29 10 12 3\n") != std::string::npos,
            "OracleTapeRecorder must map native slot 1 -> pe32 slot 29");
    require(text.find("attack 35 29 30\n") != std::string::npos,
            "OracleTapeRecorder must map target slot 2 -> pe32 slot 30");
    require(text.find("cast 40 72 0 -1 -1 -1 -1 14 15 3\n") != std::string::npos,
            "OracleTapeRecorder must emit cast directive");
    require(text.find("stop 42 29\n") != std::string::npos,
            "OracleTapeRecorder must emit stop directive");
    require(text.find("iface 45 9 -1 -1\n") != std::string::npos,
            "OracleTapeRecorder must map MAP_ROTATED -> iface 9");
  }

  // 2. applyOriginalSavedWorld regressions caught by the 37-region triple-check:
  //    (a) scripted InitialHealth (> base species HP, non-Lord/King e.g. 405) preserved & passes step()
  //    (b) rival wizard speciesId (25) preserved and ownerController rebuilt cleanly
  //    (c) SavedWorldObject objectType==61 syncs strategic.powerPoints
  //    (d) moving actor reserves destination so stationary actor on its vacated source cell isn't pushed
  //    (e) long scripted status timers (9976 / 65535) preserved without 2000-tick truncation
  InstalledMissionLoadOptions opts;
  opts.realm = "Celtic";
  opts.regionId = 1;
  opts.difficulty = 1;
  opts.seed = 42u;
  opts.regionSeed = 42u;
  opts.autoCompleteDialogue = true;
  auto loaded = loadInstalledCampaignMission(installRoot, opts);
  auto session = loaded.start(42u);
  const auto dims = session.continuation().world.dimensions;
  const auto basePos = session.continuation().world.creatures[0].ai.position;

  SavedCampaignProgress scamp{};
  scamp.realmName = "Celtic";
  scamp.activeBattleRegionId = 1u;
  scamp.difficulty = 1u;

  SavedWorld sw{};
  sw.counter = 25u;
  {
    SavedWorldStateSlot s0{};
    s0.slot = 0u;
    s0.isHuman = true;
    s0.name = "Cornelius";
    s0.wizardIndex = 0;
    sw.stateSlots.push_back(s0);
    SavedWorldStateSlot s1{};
    s1.slot = 1u;
    s1.isHuman = false;
    s1.name = "RivalArmy";
    s1.wizardIndex = 5;
    sw.stateSlots.push_back(s1);
    SavedWorldStateSlot s2{};
    s2.slot = 2u;
    s2.isHuman = false;
    s2.name = "Wandering";
    s2.wizardIndex = 1;
    sw.stateSlots.push_back(s2);
  }
  {
    SavedWorldCreature pw{};
    pw.creatureId = 0u;
    pw.active = true;
    pw.speciesId = 0u;
    pw.owner = 0;
    pw.health = 200;
    pw.maxHealth = 200;
    pw.manaFp8 = 12800;
    pw.maxMana = 100;
    pw.tileX = basePos.x;
    pw.tileY = basePos.y;
    pw.tileZ = basePos.z;
    pw.behavior = 1u;
    pw.action = 1u;
    sw.creatures.push_back(pw);
  }
  const mnm::command_session::model::Cell wizSrc{std::clamp(basePos.x + 3, 2, dims.x - 5), basePos.y, basePos.z};
  const mnm::command_session::model::Cell wizDst{wizSrc.x + 1, wizSrc.y, wizSrc.z};
  {
    SavedWorldCreature rw{};
    rw.creatureId = 1u;
    rw.active = true;
    rw.speciesId = 25u;
    rw.owner = 1;
    rw.health = 250;
    rw.maxHealth = 250;
    rw.manaFp8 = 10240;
    rw.maxMana = 100;
    rw.tileX = wizSrc.x;
    rw.tileY = wizSrc.y;
    rw.tileZ = wizSrc.z;
    rw.behavior = 2u;
    rw.action = 2u;
    rw.motion618 = 1u;
    rw.hasRouteSnapshot = true;
    rw.routeSnapshot[0] = static_cast<std::uint32_t>(wizDst.x);
    rw.routeSnapshot[1] = static_cast<std::uint32_t>(wizDst.y);
    rw.routeSnapshot[2] = static_cast<std::uint32_t>(wizDst.z);
    rw.routeSnapshot[3] = 0u;
    rw.routeSnapshot[4] = 1u;
    rw.routeSnapshot[5] = static_cast<std::uint32_t>(wizDst.x);
    rw.routeSnapshot[6] = static_cast<std::uint32_t>(wizDst.y);
    rw.routeSnapshot[7] = static_cast<std::uint32_t>(wizDst.z);
    rw.routeSnapshot[127] = 10u;
    sw.creatures.push_back(rw);
  }
  {
    SavedWorldCreature hero{};
    hero.creatureId = 2u;
    hero.active = true;
    hero.speciesId = 1u;
    hero.owner = 2;
    hero.health = 405;
    hero.maxHealth = 405;
    hero.tileX = wizSrc.x;
    hero.tileY = wizSrc.y;
    hero.tileZ = wizSrc.z;
    hero.behavior = 1u;
    hero.action = 1u;
    hero.status778 = 9976u;
    hero.mitigation90 = 65535u;
    hero.printFxStepIndex = 1u;
    hero.printFxStepTick = 2u;
    hero.printFxStack = {0u, 5u};
    hero.colorLutStack = {0u};
    hero.colorLutPalette = 0u;
    sw.creatures.push_back(hero);
  }
  const mnm::command_session::model::Cell savedPop{std::clamp(basePos.x + 6, 2, dims.x - 3), basePos.y, basePos.z};
  {
    SavedWorldObject pop{};
    pop.objectType = 61u;
    pop.tileX = savedPop.x;
    pop.tileY = savedPop.y;
    pop.tileZ = savedPop.z;
    sw.worldObjects.push_back(pop);
  }

  (void)session.applyOriginalSavedWorld(sw, scamp);
  const auto &c = session.continuation();

  bool foundRivalBinding = false;
  int rivalOwner = -1;
  unsigned heroSlot = UINT32_MAX;
  int wanderingOwner = -1;
  for (const auto &b : session.actors()) {
    if (b.isWizard && b.slot != 0u) {
      require(b.speciesId == 25, "restoreSavedWizards must preserve saved wizard speciesId (25)");
      rivalOwner = b.owner;
      foundRivalBinding = true;
    } else if (!b.isWizard && b.speciesId == 1) {
      heroSlot = b.slot;
      wanderingOwner = b.owner;
    }
  }
  require(foundRivalBinding && rivalOwner > 0, "rival wizard binding must exist");
  require(c.environment.ownerController[static_cast<std::size_t>(rivalOwner)] >= 0,
          "applyOriginalSavedWorld must bind ownerController for restored rival wizard");
  require(wanderingOwner > 0 &&
              c.environment.ownerController[static_cast<std::size_t>(wanderingOwner)] == -1,
          "Wandering army without wizard must have ownerController == -1");

  require(heroSlot < c.world.creatures.size(), "restored hero creature slot must be valid");
  require(session.hasOwnerMarkerColors(),
          "applyOriginalSavedWorld must populate ownerMarkerColors from stateSlots.wizardIndex");
  require(session.ownerMarkerColors()[0] == 0u &&
              session.ownerMarkerColors()[static_cast<std::size_t>(rivalOwner)] == 5u &&
              session.ownerMarkerColors()[static_cast<std::size_t>(wanderingOwner)] == 1u,
          "applyOriginalSavedWorld must map PE32 army +0x150 marker colors to native owners");
  require(session.savedCreaturePrintFx().count(heroSlot) == 1u &&
              session.savedCreaturePrintFx().at(heroSlot).programId == 5u &&
              session.savedCreaturePrintFx().at(heroSlot).stepIndex == 1u &&
              session.savedCreaturePrintFx().at(heroSlot).stepTick == 2u,
          "applyOriginalSavedWorld must retain saved CColorEffect PrintFX state per native slot");
  const auto &heroActor = c.world.creatures[heroSlot];
  require(heroActor.ai.maximumHealth == 405u && heroActor.ai.health == 405u,
          "restoreSavedCreatures must preserve scripted InitialHealth (405) without clamping");
  require(heroActor.ai.position == wizSrc,
          "stationary creature on moving wizard's vacated source tile must not be displaced");
  require(c.maintenance[heroSlot].status778 == 9976u,
          "long scripted Haste timer (9976) must not be clamped to 2000");
  require(c.execution[heroSlot].mitigation90 == 65535u,
          "long scripted IronSkin timer (65535) must not be clamped to 2000");

  require(c.native.wizards && c.native.wizards->strategic.powerPoints.size() == 1u &&
              c.native.wizards->strategic.powerPoints[0] == savedPop,
          "restoreSavedWorldObjects must sync objectType==61 Place of Power into strategic.powerPoints");

  (void)session.step();

  // (f) Pass-3 moving-creature occupancy transfer must compare 1-based occupant IDs
  //     (slot + 1u), never 0-based slot index. Regression for forest-post-load-presentation.sav
  //     where moving creature in slot S stood on a source tile owned by slot S-1 (occupant == S).
  {
    auto loaded2 = loadInstalledCampaignMission(installRoot, opts);
    auto session2 = loaded2.start(42u);
    const auto d2 = session2.continuation().world.dimensions;
    const auto p0 = session2.continuation().world.creatures[0].ai.position;
    const mnm::command_session::model::Cell cSrc{std::clamp(p0.x + 2, 2, d2.x - 6), p0.y, p0.z};
    const mnm::command_session::model::Cell cBlockedDst{cSrc.x + 1, cSrc.y, cSrc.z};

    SavedWorld sw2{};
    sw2.counter = 10u;
    sw2.stateSlots = sw.stateSlots;
    sw2.creatures.push_back(sw.creatures[0]);
    {
      SavedWorldCreature blocker{};
      blocker.creatureId = 10u;
      blocker.active = true;
      blocker.speciesId = 1u;
      blocker.owner = 2;
      blocker.health = 50;
      blocker.maxHealth = 50;
      blocker.tileX = cBlockedDst.x;
      blocker.tileY = cBlockedDst.y;
      blocker.tileZ = cBlockedDst.z;
      blocker.behavior = 1u;
      blocker.action = 1u;
      sw2.creatures.push_back(blocker);
    }
    {
      SavedWorldCreature prevSlot{};
      prevSlot.creatureId = 11u;
      prevSlot.active = true;
      prevSlot.speciesId = 1u;
      prevSlot.owner = 2;
      prevSlot.health = 50;
      prevSlot.maxHealth = 50;
      prevSlot.tileX = cSrc.x;
      prevSlot.tileY = cSrc.y;
      prevSlot.tileZ = cSrc.z;
      prevSlot.behavior = 1u;
      prevSlot.action = 1u;
      sw2.creatures.push_back(prevSlot);
    }
    {
      SavedWorldCreature mover{};
      mover.creatureId = 12u;
      mover.active = true;
      mover.speciesId = 1u;
      mover.owner = 2;
      mover.health = 50;
      mover.maxHealth = 50;
      mover.tileX = cSrc.x;
      mover.tileY = cSrc.y;
      mover.tileZ = cSrc.z;
      mover.behavior = 2u;
      mover.action = 2u;
      mover.motion618 = 1u;
      mover.hasRouteSnapshot = true;
      mover.routeSnapshot[0] = static_cast<std::uint32_t>(cBlockedDst.x);
      mover.routeSnapshot[1] = static_cast<std::uint32_t>(cBlockedDst.y);
      mover.routeSnapshot[2] = static_cast<std::uint32_t>(cBlockedDst.z);
      mover.routeSnapshot[3] = 0u;
      mover.routeSnapshot[4] = 1u;
      mover.routeSnapshot[5] = static_cast<std::uint32_t>(cBlockedDst.x);
      mover.routeSnapshot[6] = static_cast<std::uint32_t>(cBlockedDst.y);
      mover.routeSnapshot[7] = static_cast<std::uint32_t>(cBlockedDst.z);
      mover.routeSnapshot[127] = 10u;
      sw2.creatures.push_back(mover);
    }
    // Verify ET 44 (rem=0 -> delayTicks=1) and ET 45 (frameIndex=5 -> delayTicks=0, startFrame=5)
    // Bury (SPELL_38) blast-wave sparkle cells restore at tile center (+16, +16, +0).
    {
      mnm::assets::SavedWorldEffect et44{};
      et44.effectId = 701u;
      et44.effectType = 44u;
      et44.spellId = 38;
      et44.tileX = 12;
      et44.tileY = 14;
      et44.tileZ = 3;
      et44.fineX = 12 * 32;
      et44.fineY = 14 * 32;
      et44.fineZ = 3 * 16;
      et44.remainingTicks = 0;
      sw2.effects.push_back(et44);

      mnm::assets::SavedWorldEffect et45{};
      et45.effectId = 702u;
      et45.effectType = 45u;
      et45.spellId = 38;
      et45.tileX = 13;
      et45.tileY = 15;
      et45.tileZ = 3;
      et45.fineX = 13 * 32;
      et45.fineY = 15 * 32;
      et45.fineZ = 3 * 16;
      et45.remainingTicks = -1;
      et45.anim.animId = 8u;
      et45.anim.frameIndex = 5u;
      sw2.effects.push_back(et45);
    }
    const auto rep2 = session2.applyOriginalSavedWorld(sw2, scamp);
    require(rep2.restoredCreatures == 3u,
            "Pass-3 moving-creature occupancy transfer must not conflict on slot-1 occupant");
    require(session2.savedBlastSparkles().size() == 2u &&
                session2.savedBlastSparkles()[0].delayTicks == 1u &&
                session2.savedBlastSparkles()[0].startFrame == 0u &&
                session2.savedBlastSparkles()[0].fine.x == 12 * 32 &&
                session2.savedBlastSparkles()[0].fine.y == 14 * 32 &&
                session2.savedBlastSparkles()[0].fine.z == 3 * 16 &&
                session2.savedBlastSparkles()[1].delayTicks == 0u &&
                session2.savedBlastSparkles()[1].startFrame == 5u &&
                session2.savedBlastSparkles()[1].fine.x == 13 * 32 &&
                session2.savedBlastSparkles()[1].fine.y == 15 * 32 &&
                session2.savedBlastSparkles()[1].fine.z == 3 * 16,
            "applyOriginalSavedWorld must restore ET 44/45 Bury sparkles with rem+1 delay and tile-corner fine coords");
    require(session2.continuation().native.wizards.has_value() &&
                session2.continuation().native.wizards->holyWaterNodes.size() == 2u &&
                session2.continuation().native.wizards->holyWaterNodes[0].fireTick == sw2.counter + 14u &&
                session2.continuation().native.wizards->holyWaterNodes[1].fireTick == sw2.counter + 8u &&
                session2.continuation().native.wizards->blastPoolLeases.size() == 1u &&
                session2.continuation().native.wizards->blastPoolLeases[0].admitted == 2u,
            "applyOriginalSavedWorld must restore ET 44/45 Bury holyWaterNodes and BlastWave pool lease");
    (void)session2.step();
  }
}

void test37RegionVictoryEngineFixes(const std::filesystem::path &installRoot) {
  // 1. originalRules Place of Power mana pulse (Chaos.exe 0x00509f90..0x0050a035):
  //    (a) Living non-illusion creature directly on a PoP pulses mana even when a
  //        hostile creature stands adjacent at d == 1 (adjacent enemies do NOT contest).
  //    (b) Living illusion (block7c != 0) on a PoP does NOT pulse mana.
  {
    InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 1;
    opts.difficulty = 1;
    opts.seed = 42u;
    opts.regionSeed = 42u;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = true;
    opts.stitchFullRegion = true;
    auto loaded = loadInstalledCampaignMission(installRoot, opts);
    require(loaded.profile.mps && !loaded.profile.mps->powerPoints.empty(),
            "Celtic R1 must have at least one Place of Power");
    const auto pop0 = loaded.profile.mps->powerPoints.front();
    const auto startPos = loaded.profile.initial.world.creatures.at(0).ai.position;
    const auto dims = loaded.profile.initial.world.dimensions;
    const int adjX = (pop0.x + 1 < dims.x) ? (pop0.x + 1) : (pop0.x - 1);

    SavedCampaignProgress scamp{};
    scamp.realmName = "Celtic";
    scamp.activeBattleRegionId = 1u;
    scamp.difficulty = 1u;

    SavedWorld sw{};
    sw.counter = 20u;
    {
      SavedWorldStateSlot s0{};
      s0.slot = 0u;
      s0.isHuman = true;
      s0.name = "Cornelius";
      s0.hasDiplomacy = true;
      s0.friendly = {1, 0, 0, 0, 0, 0, 0, 0};
      sw.stateSlots.push_back(s0);
      SavedWorldStateSlot s1{};
      s1.slot = 1u;
      s1.isHuman = false;
      s1.name = "Camulos";
      s1.hasDiplomacy = true;
      s1.friendly = {0, 1, 0, 0, 0, 0, 0, 0};
      sw.stateSlots.push_back(s1);
    }
    // (a) Cornelius on PoP, hostile creature at d == 1.
    {
      SavedWorld swAdj = sw;
      SavedWorldCreature pw{};
      pw.creatureId = 0u;
      pw.active = true;
      pw.speciesId = 0u;
      pw.owner = 0;
      pw.health = 200;
      pw.maxHealth = 200;
      pw.manaFp8 = 10 << 8;
      pw.maxMana = 100;
      pw.tileX = pop0.x;
      pw.tileY = pop0.y;
      pw.tileZ = pop0.z;
      pw.behavior = 1u;
      pw.action = 1u;
      swAdj.creatures.push_back(pw);

      SavedWorldCreature hostile{};
      hostile.creatureId = 1u;
      hostile.active = true;
      hostile.speciesId = 1u;
      hostile.owner = 1;
      hostile.health = 80;
      hostile.maxHealth = 80;
      hostile.tileX = adjX;
      hostile.tileY = pop0.y;
      hostile.tileZ = pop0.z;
      hostile.behavior = 1u;
      hostile.action = 1u;
      swAdj.creatures.push_back(hostile);

      auto session = loaded.start(42u);
      (void)session.applyOriginalSavedWorld(swAdj, scamp);
      const unsigned manaBefore = session.continuation().native.wizards->admission.resource.at(0);
      const unsigned popTicksBefore = session.continuation().native.wizards->economy.powerPointTicks;
      // Chaos.exe ManaRecoveryDelay (30) fires PoP pulses every 31 ticks (tick 32, 63, ...).
      for (int t = 0; t < 40; ++t)
        (void)session.step();
      const unsigned manaAfter = session.continuation().native.wizards->admission.resource.at(0);
      const unsigned popTicksAfter = session.continuation().native.wizards->economy.powerPointTicks;
      require(popTicksAfter > popTicksBefore && manaAfter > manaBefore,
              "originalRules PoP must still pulse mana when a hostile creature stands adjacent (d==1)");
    }
    // (b) Cornelius off PoP, owner-0 illusion (block7c != 0) directly on PoP -> 0 mana gain.
    {
      SavedWorld swIll = sw;
      SavedWorldCreature pw{};
      pw.creatureId = 0u;
      pw.active = true;
      pw.speciesId = 0u;
      pw.owner = 0;
      pw.health = 200;
      pw.maxHealth = 200;
      pw.manaFp8 = 10 << 8;
      pw.maxMana = 100;
      pw.tileX = startPos.x;
      pw.tileY = startPos.y;
      pw.tileZ = startPos.z;
      pw.behavior = 1u;
      pw.action = 1u;
      swIll.creatures.push_back(pw);

      SavedWorldCreature ill{};
      ill.creatureId = 1u;
      ill.active = true;
      ill.speciesId = 1u;
      ill.owner = 0;
      ill.block7c = 1u;
      ill.health = 80;
      ill.maxHealth = 80;
      ill.tileX = pop0.x;
      ill.tileY = pop0.y;
      ill.tileZ = pop0.z;
      ill.behavior = 1u;
      ill.action = 1u;
      swIll.creatures.push_back(ill);

      auto session = loaded.start(42u);
      (void)session.applyOriginalSavedWorld(swIll, scamp);
      const auto wizPosAfterLoad = session.continuation().world.creatures.at(0).ai.position;
      for (const auto &pp : loaded.profile.mps->powerPoints) {
        require(!(wizPosAfterLoad == pp),
                "Cornelius must be positioned off all PoPs for illusion exclusion test");
      }
      const unsigned popTicksBefore = session.continuation().native.wizards->economy.powerPointTicks;
      for (int t = 0; t < 40; ++t)
        (void)session.step();
      const unsigned popTicksAfter = session.continuation().native.wizards->economy.powerPointTicks;
      const std::string illMsg =
          "originalRules PoP must NOT pulse mana for an illusion (block7c != 0) [popTicks " +
          std::to_string(popTicksBefore) + "->" + std::to_string(popTicksAfter) + "]";
      require(popTicksAfter == popTicksBefore, illMsg.c_str());
    }
  }

  // 2. populateLoadOptionsFromSavedBattle hydrates player stats, talismans, ingredients,
  //    spellbox assignments, non-summon unlocked spells, and poolCapacity.
  {
    SavedCampaignProgress scamp{};
    scamp.playerWizard.maxMana = 320;
    scamp.playerWizard.maxHealth = 410;
    scamp.playerWizard.controlLimit = 18;
    scamp.playerWizard.talismanCounts = {2u, 3u, 1u};
    scamp.playerWizard.ingredients = {0u, 3u, 7u};
    scamp.playerWizard.unlockedSpells = {1u, 41u, 71u, 84u};
    scamp.spellbox.populated = true;
    scamp.spellbox.assignments = {
        SavedTalismanAssignment{0u, 0u, 0u},
        SavedTalismanAssignment{1u, 1u, 3u},
    };
    SavedWorld sw{};
    for (unsigned i = 0u; i < 30u; ++i) {
      SavedWorldCreature c{};
      c.creatureId = i;
      c.active = true;
      c.health = 50;
      sw.creatures.push_back(c);
    }
    InstalledMissionLoadOptions opts{};
    populateLoadOptionsFromSavedBattle(opts, scamp, sw);
    require(opts.poolCapacity >= 38u, "populateLoadOptionsFromSavedBattle must size poolCapacity");
    require(opts.startingMana == 320u, "populateLoadOptionsFromSavedBattle must copy maxMana");
    require(opts.playerMaxHealth == 410u, "populateLoadOptionsFromSavedBattle must copy maxHealth");
    require(opts.playerControlLimit == 18u,
            "populateLoadOptionsFromSavedBattle must copy controlLimit");
    require(opts.talismans.has_value() && (*opts.talismans == std::array<unsigned, 3>{2u, 3u, 1u}),
            "populateLoadOptionsFromSavedBattle must copy talisman counts");
    require(opts.grantIngredients == std::vector<unsigned>({0u, 3u, 7u}),
            "populateLoadOptionsFromSavedBattle must copy ingredients");
    require(opts.extraSpells == std::vector<unsigned>({41u, 71u, 84u}),
            "populateLoadOptionsFromSavedBattle must copy non-summon unlocked spells");
    require(opts.playerTalismanAssignments.has_value() &&
                (*opts.playerTalismanAssignments)[0] == 0 &&
                (*opts.playerTalismanAssignments)[22] == 3,
            "populateLoadOptionsFromSavedBattle must copy spellbox assignments");
  }

  // 3. applyOriginalSavedWorld preserves KeyCharacter metadata from mission script
  //    and hydrates controller(0).learned[] from savedCampaign even without pre-populating opts.
  {
    InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 6;
    opts.difficulty = 1;
    opts.seed = 42u;
    opts.regionSeed = 42u;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = true;
    opts.stitchFullRegion = true;
    auto loaded = loadInstalledCampaignMission(installRoot, opts);
    auto session = loaded.start(42u);
    const auto basePos = session.continuation().world.creatures[0].ai.position;
    const auto dims = session.continuation().world.dimensions;

    SavedCampaignProgress scamp{};
    scamp.realmName = "Celtic";
    scamp.activeBattleRegionId = 6u;
    scamp.difficulty = 1u;
    scamp.playerWizard.unlockedSpells = {41u, 84u};
    scamp.scriptState.populated = true;
    scamp.scriptState.characters.push_back(SavedScriptCharacter{0u, "Cornelius", 1, 0});
    scamp.scriptState.characters.push_back(SavedScriptCharacter{1u, "Percival", 1, 2});

    SavedWorld sw{};
    sw.counter = 20u;
    {
      SavedWorldStateSlot s0{};
      s0.slot = 0u;
      s0.isHuman = true;
      s0.name = "Cornelius";
      sw.stateSlots.push_back(s0);
      SavedWorldStateSlot s1{};
      s1.slot = 1u;
      s1.isHuman = false;
      s1.name = "Percival";
      sw.stateSlots.push_back(s1);
    }
    {
      SavedWorldCreature pw{};
      pw.creatureId = 0u;
      pw.active = true;
      pw.speciesId = 0u;
      pw.owner = 0;
      pw.health = 200;
      pw.maxHealth = 200;
      pw.manaFp8 = 100 << 8;
      pw.maxMana = 100;
      pw.tileX = basePos.x;
      pw.tileY = basePos.y;
      pw.tileZ = basePos.z;
      pw.behavior = 1u;
      pw.action = 1u;
      sw.creatures.push_back(pw);

      SavedWorldCreature perc{};
      perc.creatureId = 2u;
      perc.active = true;
      perc.speciesId = 1u;
      perc.owner = 1;
      perc.health = 150;
      perc.maxHealth = 150;
      perc.tileX = std::clamp(basePos.x + 2, 2, dims.x - 3);
      perc.tileY = basePos.y;
      perc.tileZ = basePos.z;
      perc.behavior = 1u;
      perc.action = 1u;
      sw.creatures.push_back(perc);
    }

    (void)session.applyOriginalSavedWorld(sw, scamp);
    const auto *percActor = session.findActor("Percival");
    require(percActor != nullptr && percActor->keyCharacter,
            "applyOriginalSavedWorld must preserve KeyCharacter=true for Percival from mission script");
    require(session.continuation().native.wizards &&
                session.continuation().native.wizards->controllers[0].learned[41u] &&
                session.continuation().native.wizards->controllers[0].learned[84u],
            "applyOriginalSavedWorld must hydrate controller(0).learned[] from savedCampaign");
  }
}

} // namespace

int main(int argc, char **argv) try {
  if (argc != 2)
    throw std::invalid_argument("usage: native-campaign-mission-test <install-root>");
  const std::filesystem::path installRoot(argv[1]);
  testAllEightActionTypesAndCheckpoints(installRoot);
  testCelticForestOfPainFullPlaythrough(installRoot);
  testAutoWalkPortalExitAndRewards(installRoot);
  testGreekRegion6InitialManaClampAndDifficultyXp(installRoot);
  testInteractiveDoorsGatesAndCheckpoints(installRoot);
  testPe32BattleRulesWiring(installRoot);
  testPe32BattleRulesWiringMissionRating(installRoot);
  testPe32TrapsPoisonPromotionAndCollapseDoors(installRoot);
  testPe32WorldTickOrderInvariants(installRoot);
  testOriginalMidBattleSavCheckpointImport(installRoot);
  testCampaignNoPassiveManaRegen(installRoot);
  testBallisticCreatureProjectilesAndColdResume(installRoot);
  testAuthenticCampaignManaFireballAndCombatParity(installRoot);
  testScriptOverrideAndCatalogTrapSpells(installRoot);
  testHealthBurnCombatModifierAndRankPromotionParity(installRoot);
  testOracleSimParityRegressions(installRoot);
  testCampaignVisionSharingMatchesPe32(installRoot);
  testPe32BrainAdmissionSummonAndWzdTasking(installRoot);
  testHumanWizardDoesNotLeakSourceGraphPastTick2500(installRoot);
  testLevel1UnmodifiedParityRegressions(installRoot);
  testGroupCPe32PostLoadInitAndQuickBattleParity(installRoot);
  testEnemyScriptedSpellToCast(installRoot);
  testKind5ScriptedArtefactInteractions(installRoot);
  testGroup1Pe32MissionOutcomeAndEvtParity(installRoot);
  testGroup2TutorialAndSlice1BRegressions(installRoot);
  testPe32CfgGuardRegressionsA(installRoot);
  testPe32CfgGuardRegressionsB(installRoot);
  testCheckpointFidelityV38AndV5(installRoot);
  // Full-map milestone parity regressions:
  // 1) Medieval 7 floor button CREATION trap (EVENT_64, tile 2162) must NOT set 0x4000u
  //    or soft-lock Cornelius on top of the button, while EVENT_65 opens the Main Gate.
  // 2) Portal entry (Death Portal + Player Portal) must emit Chaos.exe 0x00493433 / 0x00493481
  //    SFX 1040 (0x410) at entry start and 1041 (0x411) 15 ticks later.
  // 3) Active moving Type-3 projectiles occupying a flags & 0x4000u cell must not throw
  //    "Moving effect is absent from its cell chain".
  {
    {
      InstalledMissionLoadOptions m7Opts;
      m7Opts.realm = "Medieval";
      m7Opts.regionId = 7;
      m7Opts.difficulty = 0;
      m7Opts.seed = 18u;
      m7Opts.regionSeed = 18u;
      m7Opts.autoCompleteDialogue = true;
      m7Opts.startEnemyWizardDormant = true;
      m7Opts.stitchFullRegion = true;
      m7Opts.loadCampaignWizardProfiles = true;
      m7Opts.poolCapacity = 96u;
      auto loadedM7 = loadInstalledCampaignMission(installRoot, m7Opts);
      if (loadedM7.profile.initial.native.wizards &&
          !loadedM7.profile.initial.native.wizards->controllers.empty()) {
        loadedM7.profile.initial.native.wizards->controllers[0].learned[41u] = true;
        loadedM7.profile.initial.native.wizards->controllers[0].learned[71u] = true;
      }
      // 4) Healing a wizard by an amount >= before+1 (e.g., HP=99 healed by +100 via Heal 41)
      //    must pass post-heal HP as `level` into contributionAccount rather than throwing
      //    "account quantity divisor" when `before - healed + 1 == 0`.
      if (!loadedM7.profile.initial.world.creatures.empty()) {
        loadedM7.profile.initial.world.creatures[0].ai.health = 99u;
      }
      auto m7 = loadedM7.start(18u);
      (void)m7.step();
      {
        const auto pos0 = m7.continuation().world.creatures.at(0).ai.position;
        CreatureIntent healSelf;
        healSelf.actor = Handle{0u, m7.continuation().generations.at(0)};
        healSelf.kind = CreatureOrderKind::cast;
        healSelf.spell = 41u;
        healSelf.target = healSelf.actor;
        healSelf.position = Point{pos0.x, pos0.y, pos0.z};
        m7.command(healSelf);
        for (int t = 0; t < 35; ++t)
          (void)m7.step();
        const unsigned healedHp = m7.continuation().world.creatures.at(0).ai.health;
        const std::string healMsg =
            "Heal (41) on wizard at 99 HP must succeed without contributionAccount divisor throw (hp=" +
            std::to_string(healedHp) + ")";
        require(healedHp > 99u, healMsg.c_str());
      }
      require(m7.doors().findDoorByLocation("M102 Gate Button") == nullptr,
              "Medieval 7 M102 Gate Button must not be registered as a blocking door");
      // Fire a Fireball directly across the closed Main Gate (46..53, 69, 6..14 which has
      // flags & 0x4000u) to verify SparseType3ProjectilePool::step() never throws on unlinked
      // 0x4000u cells.
      require(m7.relocateActor("Cornelius", Point{49, 71, 6}),
              "failed to relocate Cornelius in front of Medieval 7 Main Gate");
      {
        CreatureIntent fbGate;
        fbGate.actor = Handle{0u, m7.continuation().generations.at(0)};
        fbGate.kind = CreatureOrderKind::cast;
        fbGate.spell = 71u;
        fbGate.position = Point{49, 68, 6};
        m7.command(fbGate);
        for (int t = 0; t < 18; ++t)
          (void)m7.step();
      }
      require(m7.relocateActor("Cornelius", Point{44, 71, 7}),
              "failed to relocate Cornelius onto Medieval 7 gate button");
      bool sawBtn = false;
      bool sawGate = false;
      for (int t = 0; t < 40 && !(sawBtn && sawGate); ++t) {
        (void)m7.step();
        sawBtn = m7.runner().isCompleted(64u);
        sawGate = m7.runner().isCompleted(65u);
      }
      require(sawBtn && sawGate, "Medieval 7 EVENT_64 (button) and EVENT_65 (main gate) must complete");
      const auto &c = m7.continuation();
      const std::size_t btnIdx =
          (static_cast<std::size_t>(6) * static_cast<std::size_t>(c.world.dimensions.y) +
           static_cast<std::size_t>(71)) *
              static_cast<std::size_t>(c.world.dimensions.x) +
          static_cast<std::size_t>(44);
      require(c.native.cells.at(btnIdx).kind == 2162u,
              "Medieval 7 EVENT_64 CREATION must set button cell (44,71,6) to tile 2162");
      require((c.native.cells.at(btnIdx).flags & 0x4000u) == 0u,
              "Medieval 7 EVENT_64 CREATION must NOT set 0x4000u on floor button cell");
      CreatureIntent walkOff;
      walkOff.actor = Handle{0u, c.generations.at(0)};
      walkOff.kind = CreatureOrderKind::move;
      walkOff.position = Point{50, 67, 6};
      m7.command(walkOff);
      for (int t = 0; t < 60; ++t)
        (void)m7.step();
      const auto endPos = m7.continuation().world.creatures.at(0).ai.position;
      require(endPos.x != 44 || endPos.y != 71,
              "Cornelius must walk cleanly off Medieval 7 gate button without soft-lock");
    }
    {
      InstalledMissionLoadOptions c1Opts;
      c1Opts.realm = "Celtic";
      c1Opts.regionId = 1;
      c1Opts.difficulty = 3;
      c1Opts.seed = 18u;
      c1Opts.regionSeed = 18u;
      c1Opts.autoCompleteDialogue = true;
      c1Opts.startEnemyWizardDormant = true;
      c1Opts.stitchFullRegion = true;
      auto loadedC1 = loadInstalledCampaignMission(installRoot, c1Opts);
      auto c1 = loadedC1.start(18u);
      (void)c1.step();
      (void)drainSimulationCues(c1.continuation());

      // Defeat Camulos -> Death Portal EVENT_16 must emit authentic PE32 1040 (t=0) and 1041 (t+15).
      require(c1.defeatActor("Camulos"), "failed to defeat Camulos for portal SFX check");
      bool saw1040 = false;
      bool saw1041 = false;
      for (int t = 0; t < 35; ++t) {
        (void)c1.step();
        for (const auto &cue : drainSimulationCues(c1.continuation())) {
          if (cue.kind == SimulationCueKind::actionAudio && cue.auxArg == 0u) {
            if (cue.spellOrCueId == 1040u) saw1040 = true;
            if (cue.spellOrCueId == 1041u) saw1041 = true;
          }
        }
      }
      require(saw1040 && saw1041,
              "Death Portal entry must emit authentic Chaos.exe SFX 1040 (0x410) and 1041 (0x411)");
    }
    // 4) Exact Chaos.exe ET 35/36 (0x0049813e / 0x004958f8) + ApplySpellDamage (0x0048ed40):
    //    Meteor Shower (34) must emit explosion SFX 1013 (0x3f5) on land impact and must NOT
    //    destroy regular terrain/hedges (e.g. Medieval 7 "M102 Check For Destroyed").
    {
      InstalledMissionLoadOptions m7Opts;
      m7Opts.realm = "Medieval";
      m7Opts.regionId = 7;
      m7Opts.difficulty = 0;
      m7Opts.seed = 18u;
      m7Opts.regionSeed = 18u;
      m7Opts.autoCompleteDialogue = true;
      m7Opts.startEnemyWizardDormant = true;
      m7Opts.stitchFullRegion = true;
      auto loadedM7 = loadInstalledCampaignMission(installRoot, m7Opts);
      if (loadedM7.profile.initial.native.wizards &&
          !loadedM7.profile.initial.native.wizards->controllers.empty()) {
        loadedM7.profile.initial.native.wizards->controllers[0].learned[34u] = true;
      }
      auto m7 = loadedM7.start(18u);
      const auto dims = m7.continuation().world.dimensions;
      const auto p0 = m7.continuation().world.creatures[0].ai.position;
      // Pick a nearby destructible non-water cell (or snapshot all cells in radius 4 around aim).
      const mnm::command_session::model::Cell aim{
          std::clamp(p0.x + 3, 2, std::max(2, dims.x - 3)),
          std::clamp(p0.y, 2, std::max(2, dims.y - 3)),
          p0.z};
      std::vector<std::pair<std::size_t, std::uint16_t>> baseline;
      for (int z = 0; z < dims.z; ++z) {
        for (int dy = -4; dy <= 4; ++dy) {
          for (int dx = -4; dx <= 4; ++dx) {
            const int x = aim.x + dx;
            const int y = aim.y + dy;
            if (x < 0 || x >= dims.x || y < 0 || y >= dims.y)
              continue;
            const std::size_t idx =
                (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) * std::size_t(dims.x) +
                std::size_t(x);
            if (idx < m7.continuation().native.cells.size()) {
              const auto kind = m7.continuation().native.cells[idx].kind;
              if (kind != 0u && kind < m7.profile().native.terrain.size())
                baseline.emplace_back(idx, kind);
            }
          }
        }
      }
      (void)drainSimulationCues(m7.continuation());
      mnm::game::CreatureIntent cast34;
      cast34.actor = {0u, m7.continuation().generations[0]};
      cast34.kind = mnm::game::CreatureOrderKind::cast;
      cast34.spell = 34u;
      cast34.position = {aim.x, aim.y, aim.z};
      m7.command(cast34);
      bool sawExplode1013 = false;
      for (int t = 0; t < 80; ++t) {
        (void)m7.step();
        for (const auto &cue : drainSimulationCues(m7.continuation())) {
          if (cue.kind == SimulationCueKind::actionAudio && cue.spellOrCueId == 1013u)
            sawExplode1013 = true;
        }
      }
      require(sawExplode1013,
              "Meteor Shower (34) land impact must emit authentic Chaos.exe ET 36 SFX 1013 (0x3f5)");
      for (const auto &[idx, oldKind] : baseline) {
        (void)oldKind;
        const auto &cell = m7.continuation().native.cells[idx];
        require(cell.kind != 0u && (cell.flags & 0x10u) == 0u,
                "Meteor Shower (34) must NOT destroy or ignite regular terrain/hedges (Chaos.exe 0x00498146)");
      }
    }
    // 5) Exact Chaos.exe 0x0051ff00 (Creature::EquipWizardMode mode 3 Ornithopter):
    //    Casting Ornithopter (84) on Cornelius on Greek 1 must unconditionally set flag104=1,
    //    animationKind=3, flight809>0 (without spurious fire immunity protection8c9) and let
    //    Cornelius actually fly airborne over cliffs.
    {
      InstalledMissionLoadOptions g1Opts;
      g1Opts.realm = "Greek";
      g1Opts.regionId = 1;
      g1Opts.difficulty = 1;
      g1Opts.seed = 18u;
      g1Opts.regionSeed = 18u;
      g1Opts.autoCompleteDialogue = true;
      g1Opts.startEnemyWizardDormant = true;
      g1Opts.stitchFullRegion = true;
      auto loadedG1 = loadInstalledCampaignMission(installRoot, g1Opts);
      if (loadedG1.profile.initial.native.wizards &&
          !loadedG1.profile.initial.native.wizards->controllers.empty()) {
        loadedG1.profile.initial.native.wizards->controllers[0].learned[84u] = true;
      }
      auto g1 = loadedG1.start(18u);
      for (int t = 0; t < 4; ++t)
        (void)g1.step();
      CreatureIntent cast84;
      cast84.actor = Handle{0u, g1.continuation().generations.at(0)};
      cast84.kind = CreatureOrderKind::cast;
      cast84.spell = 84u;
      cast84.target = Handle{0u, g1.continuation().generations.at(0)};
      g1.command(cast84);
      // Wait for authentic Chaos.exe ET 30 cast delivery countdown (0x004e321f, ~27 ticks).
      for (int t = 0; t < 40 && g1.continuation().maintenance.at(0).flight809 == 0u; ++t)
        (void)g1.step();
      const auto &c0 = g1.continuation().world.creatures.at(0);
      require(c0.flag104 == 1u && c0.animationKind == 3u &&
                  g1.continuation().maintenance.at(0).flight809 > 0u &&
                  c0.protection8c9 == 0u,
              "Ornithopter (84) on Greek 1 wizard must set flag104=1, animationKind=3, flight809>0");
      CreatureIntent flyOrder;
      flyOrder.actor = Handle{0u, g1.continuation().generations.at(0)};
      flyOrder.kind = CreatureOrderKind::move;
      flyOrder.position = Point{15, 15, 7};
      g1.command(flyOrder);
      bool becameAirborne = false;
      for (int t = 0; t < 120; ++t) {
        (void)g1.step();
        if (g1.continuation().world.creatures.at(0).ai.flying != 0u) {
          becameAirborne = true;
          break;
        }
      }
      require(becameAirborne,
              "Ornithopter (84) equipped wizard must become airborne when flying over cliffs");
    }
    // 6) Exact Chaos.exe 0x00494221 -> 0x0048a270 (EffectType 0x15 SPELL_72 Lightning sky-drop):
    //    Casting Lightning (72) on an indoor target sheltered under a solid roof (Yeorick inside
    //    the Celtic 4 Tavern at z=5 under roof z=13) must strike the roof and deal 0 damage to
    //    the indoor target.
    {
      InstalledMissionLoadOptions c4Opts;
      c4Opts.realm = "Celtic";
      c4Opts.regionId = 4;
      c4Opts.difficulty = 0;
      c4Opts.seed = 18u;
      c4Opts.regionSeed = 18u;
      c4Opts.autoCompleteDialogue = true;
      c4Opts.startEnemyWizardDormant = true;
      c4Opts.stitchFullRegion = true;
      auto loadedC4 = loadInstalledCampaignMission(installRoot, c4Opts);
      if (loadedC4.profile.initial.native.wizards &&
          !loadedC4.profile.initial.native.wizards->controllers.empty()) {
        loadedC4.profile.initial.native.wizards->controllers[0].learned[72u] = true;
      }
      auto c4 = loadedC4.start(18u);
      // Step until Yeorick deploys inside the Tavern (EVENT_10 at tick ~240), then relocate
      // Cornelius outside the Tavern entrance and verify Lightning (72) is blocked by the roof.
      unsigned yeoSlot = UINT32_MAX;
      for (int t = 0; t < 280 && yeoSlot == UINT32_MAX; ++t) {
        (void)c4.step();
        for (const auto &cr : c4.continuation().world.creatures) {
          if (cr.ai.active && cr.ai.health > 0u &&
              mnm::command_session::model::isWizardKind(cr.ai.kind) && cr.ai.slot != 0u) {
            yeoSlot = cr.ai.slot;
            break;
          }
        }
      }
      require(yeoSlot != UINT32_MAX, "Celtic 4 must deploy Yeorick indoors");
      const auto yeoPos = c4.continuation().world.creatures.at(yeoSlot).ai.position;
      const auto dims = c4.continuation().world.dimensions;
      const Point castStand{yeoPos.x, std::clamp(yeoPos.y + 3, 2, std::max(2, dims.y - 3)), yeoPos.z};
      require(c4.relocateActor("Cornelius", castStand),
              "failed to relocate Cornelius outside Celtic 4 Tavern");
      bool hasSolidRoofAbove = false;
      for (int z = yeoPos.z + 3; z < dims.z; ++z) {
        const std::size_t idx =
            (std::size_t(z) * std::size_t(dims.y) + std::size_t(yeoPos.y)) * std::size_t(dims.x) +
            std::size_t(yeoPos.x);
        if (idx < c4.continuation().native.cells.size() &&
            c4.continuation().native.cells[idx].kind != 0u) {
          hasSolidRoofAbove = true;
          break;
        }
      }
      require(hasSolidRoofAbove, "Yeorick must be sheltered under the Celtic 4 Tavern roof");
      const unsigned yeoHpBefore = c4.continuation().world.creatures.at(yeoSlot).ai.health;
      CreatureIntent cast72;
      cast72.actor = Handle{0u, c4.continuation().generations.at(0)};
      cast72.kind = CreatureOrderKind::cast;
      cast72.spell = 72u;
      cast72.target = Handle{yeoSlot, c4.continuation().generations.at(yeoSlot)};
      c4.command(cast72);
      for (int t = 0; t < 15; ++t)
        (void)c4.step();
      require(c4.continuation().world.creatures.at(yeoSlot).ai.health == yeoHpBefore,
              "Direct Lightning (72) must be blocked by Tavern roof above indoor Yeorick");
      // Verify the roof tile above Yeorick (z > yeoPos.z + 2) received the fire hazard flag 0x10.
      bool roofStruck = false;
      for (int z = yeoPos.z + 3; z < dims.z; ++z) {
        const std::size_t idx =
            (std::size_t(z) * std::size_t(dims.y) + std::size_t(yeoPos.y)) * std::size_t(dims.x) +
            std::size_t(yeoPos.x);
        if (idx < c4.continuation().native.cells.size() &&
            (c4.continuation().native.cells[idx].flags & 0x10u) != 0u) {
          roofStruck = true;
          break;
        }
      }
      require(roofStruck,
              "Direct Lightning (72) blocked by Tavern roof must strike/ignite the roof layer above Yeorick");
    }
  }
  testAll37All4DifficultySweepFixes(installRoot);
  testSavedWorldTripleCheckRegressionFixes(installRoot);
  test37RegionVictoryEngineFixes(installRoot);

  // Regression tests for 37-region mid-action save/reload parity fixes:
  // 1) MNMMIS01 v7 preserves MissionPendingInteraction::eventId and MissionActorBinding::prevHealth.
  // 2) CampaignMissionSession::fromCheckpoint preserves live c.world.relation mutations
  //    (e.g. friendly-fire betrayals from Army::RecordDamage) without clobbering via diplomacy sync.
  // 3) Runtime::read restores immutable spellMeta[].data1 and strategic.powerPointRegions.
  {
    InstalledMissionLoadOptions opts;
    opts.realm = "Medieval";
    opts.regionId = 4;
    opts.difficulty = 1;
    opts.seed = 1971u;
    opts.regionSeed = 1971u;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = true;
    opts.stitchFullRegion = true;
    auto loaded = loadInstalledCampaignMission(installRoot, opts);
    auto sess = loaded.start(1971u);
    for (int t = 0; t < 15; ++t)
      (void)sess.step();

    // Verify spellMeta[].data1 and powerPointRegions survive cold reload.
    std::vector<int> origData1;
    std::vector<int> origPopRegions;
    if (sess.continuation().native.wizards) {
      for (const auto &sm : sess.continuation().native.wizards->spellMeta)
        origData1.push_back(sm.data1);
      origPopRegions = sess.continuation().native.wizards->strategic.powerPointRegions;
    }

    auto cp = sess.exportCheckpoint();
    // Inject a live friendly-fire betrayal in CMD1 relation[0][1] (mutated at runtime
    // independently of ScenarioDiplomacyState) and verify fromCheckpoint preserves it!
    {
      auto cont = mnm::command_session::decode(cp.simulationState.systems);
      const unsigned flipped = cont.world.relation[0][1] ? 0u : 1u;
      cont.world.relation[0][1] = flipped;
      cont.world.relation[1][0] = flipped;
      cp.simulationState.systems = mnm::command_session::encode(cont);
    }
    // Inject pendingInteraction.eventId and actor.prevHealth into MNMMIS01 v7.
    MissionPendingInteraction pi;
    pi.eventId = 777u;
    pi.actorName = "Cornelius";
    pi.actionKind = MissionInteractionActionKind::moveOnly;
    pi.destination = {10, 10, 4};
    pi.hasDestination = true;
    cp.pendingInteractions.push_back(pi);
    require(!cp.actors.empty(), "Medieval R4 checkpoint must have actors");
    cp.actors[0].prevHealth = 177u;

    const auto cpBytes = encodeMissionCheckpoint(cp);
    const auto dec = decodeMissionCheckpoint(cpBytes);
    require(!dec.pendingInteractions.empty() && dec.pendingInteractions.back().eventId == 777u,
            "MNMMIS01 v7 must persist MissionPendingInteraction::eventId");
    require(dec.actors[0].prevHealth == 177u,
            "MNMMIS01 v7 must persist MissionActorBinding::prevHealth");

    auto resumed = loaded.resume(cpBytes);
    const auto postBytes = resumed.exportCheckpointBytes();
    require(postBytes == cpBytes,
            "CampaignMissionSession::fromCheckpoint must be byte-idempotent and preserve live c.world.relation");
    if (resumed.continuation().native.wizards) {
      require(resumed.continuation().native.wizards->spellMeta.size() == origData1.size(),
              "resumed spellMeta size mismatch");
      for (std::size_t i = 0; i < origData1.size(); ++i) {
        require(resumed.continuation().native.wizards->spellMeta[i].data1 == origData1[i],
                "Runtime::read must restore immutable spellMeta[].data1 across cold reload");
      }
      require(resumed.continuation().native.wizards->strategic.powerPointRegions == origPopRegions,
              "Runtime::read must restore immutable strategic.powerPointRegions across cold reload");
    }
  }

  // Verify Celtic R6 (The Misty Marshes) Army_N faction marker pin colors populate from
  // Celtic.cfg (Dagda=1, Percival=5, Twigkindle=6, Wandering=3) and survive MNMMIS01 v12
  // checkpoint export/resume (fixes swapped purple/white pins on fresh + .sav re-anchors).
  {
    InstalledMissionLoadOptions r6Opts;
    r6Opts.realm = "Celtic";
    r6Opts.regionId = 6;
    r6Opts.stitchFullRegion = true;
    r6Opts.regionSeed = 17u;
    auto loadedR6 = loadInstalledCampaignMission(installRoot, r6Opts);
    auto sessR6 = loadedR6.start(17u);
    require(sessR6.hasOwnerMarkerColors(),
            "Celtic R6 must populate ownerMarkerColors from Celtic.cfg Army_N controlCodes");
    const int dagdaOwner = sessR6.ownerForArmy("Dagda");
    const int percivalOwner = sessR6.ownerForArmy("Percival");
    const int twigOwner = sessR6.ownerForArmy("Twigkindle");
    const int wanderingOwner = sessR6.ownerForArmy("Wandering");
    require(dagdaOwner > 0 && percivalOwner > 0 && twigOwner > 0 && wanderingOwner > 0,
            "Celtic R6 must bind Dagda, Percival, Twigkindle, and Wandering owners");
    const auto &colors = sessR6.ownerMarkerColors();
    require(colors[static_cast<std::size_t>(dagdaOwner)] == 1u,
            "Celtic R6 Dagda markerColor must be 1");
    require(colors[static_cast<std::size_t>(percivalOwner)] == 5u,
            "Celtic R6 Percival markerColor must be 5");
    require(colors[static_cast<std::size_t>(twigOwner)] == 6u,
            "Celtic R6 Twigkindle markerColor must be 6");
    require(colors[static_cast<std::size_t>(wanderingOwner)] == 3u,
            "Celtic R6 Wandering markerColor must be 3");
    const auto cpBytes = sessR6.exportCheckpointBytes();
    const auto dec = decodeMissionCheckpoint(cpBytes);
    require(dec.hasOwnerMarkerColors,
            "MNMMIS01 v12 must persist hasOwnerMarkerColors");
    require(dec.ownerMarkerColors == colors,
            "MNMMIS01 v12 must persist ownerMarkerColors verbatim");
    auto resumedR6 = loadedR6.resume(cpBytes);
    require(resumedR6.hasOwnerMarkerColors() && resumedR6.ownerMarkerColors() == colors,
            "Resumed Celtic R6 mission must preserve authentic Army_N marker pin colors");
  }

  // Verify Greek R1/R5 .sav re-anchor fixes:
  //   1. Exited/dead player wizard (absent from savedWorld.creatures) deactivates slot 0
  //      instead of resurrecting Cornelius at spawn (Greek_R1 t=5526 [REANCHOR]).
  //   2. Active ET 21 Lightning ([FXA_21]) + 0x004e0fd0 (records-40) Pe32LightningPool
  //      segments restore and round-trip through MNMMIS01 v13 (Greek_R5 t=531 [REANCHOR]).
  //   3. Open portals restored from .sav register a permanent owner-0 ObservationPoint (range 6).
  {
    InstalledMissionLoadOptions grOpts;
    grOpts.realm = "Greek";
    grOpts.regionId = 5;
    grOpts.stitchFullRegion = true;
    grOpts.regionSeed = 17u;
    auto loadedGr = loadInstalledCampaignMission(installRoot, grOpts);
    auto sessGr = loadedGr.start(17u);
    const auto basePos = sessGr.continuation().world.creatures[0].ai.position;

    SavedCampaignProgress scamp{};
    scamp.realmName = "Greek";
    scamp.activeBattleRegionId = 5u;
    scamp.difficulty = 1u;
    scamp.activeBattlePrngSeed = 17u;

    SavedWorld sw{};
    sw.counter = 531u;
    SavedWorldStateSlot s0{};
    s0.slot = 0u;
    s0.isHuman = true;
    s0.name = "Cornelius";
    sw.stateSlots.push_back(s0);
    SavedWorldStateSlot s1{};
    s1.slot = 1u;
    s1.isHuman = false;
    s1.name = "Wandering";
    sw.stateSlots.push_back(s1);
    // Only a non-player creature is alive in savedWorld.creatures -> player exited/dead!
    SavedWorldCreature foe{};
    foe.creatureId = 7u;
    foe.active = true;
    foe.speciesId = 1u;
    foe.owner = 1;
    foe.health = 60;
    foe.maxHealth = 60;
    foe.tileX = basePos.x;
    foe.tileY = basePos.y;
    foe.tileZ = basePos.z;
    sw.creatures.push_back(foe);
    // Active ET 21 Lightning effect + saved 0x004e0fd0 lightning pool segment.
    SavedWorldEffect bolt{};
    bolt.effectId = 12u;
    bolt.effectType = 21u;
    bolt.spellId = 72;
    bolt.owner = 0;
    bolt.tileX = basePos.x;
    bolt.tileY = basePos.y;
    bolt.tileZ = basePos.z;
    bolt.worldX = basePos.x * 32 + 16;
    bolt.worldY = basePos.y * 32 + 16;
    bolt.worldZ = basePos.z * 16 + 16;
    bolt.remainingTicks = 3;
    sw.effects.push_back(bolt);
    // Active ET 22 WIZARD_DIE effect (Celtic_R1 t=1043 [REANCHOR]).
    SavedWorldEffect wizDie{};
    wizDie.effectId = 14u;
    wizDie.effectType = 22u;
    wizDie.owner = 0;
    wizDie.tileX = basePos.x;
    wizDie.tileY = basePos.y;
    wizDie.tileZ = basePos.z;
    wizDie.worldX = basePos.x * 32 + 16;
    wizDie.worldY = basePos.y * 32 + 16;
    wizDie.worldZ = basePos.z * 16 + 48;
    wizDie.anim.animId = 1u;
    wizDie.anim.frameIndex = 5u;
    sw.effects.push_back(wizDie);
    // Attach PrintFX + ColorLUT to the living creature so MNMMIS01 v14 persistence is verified.
    sw.creatures[0].printFxStack = {0u, 7u};
    sw.creatures[0].printFxStepIndex = 2u;
    sw.creatures[0].printFxStepTick = 4u;
    sw.creatures[0].colorLutPalette = 3u;
    // Open exit portal effect (ET 62).
    SavedWorldEffect portalEff{};
    portalEff.effectId = 13u;
    portalEff.effectType = 62u;
    portalEff.tileX = basePos.x;
    portalEff.tileY = basePos.y;
    portalEff.tileZ = basePos.z;
    sw.effects.push_back(portalEff);
    SavedWorldLightningSegment lseg{};
    lseg.x0 = basePos.x * 32 + 16;
    lseg.y0 = basePos.y * 32 + 16;
    lseg.z0 = basePos.z * 16 + 216;
    lseg.x1 = basePos.x * 32 + 16;
    lseg.y1 = basePos.y * 32 + 16;
    lseg.z1 = basePos.z * 16 + 16;
    lseg.remainingTicks = 3;
    lseg.style = 0;
    sw.lightningSegments.push_back(lseg);

    const auto rep = sessGr.applyOriginalSavedWorld(sw, scamp);
    const auto &cAfter = sessGr.continuation();
    require(!cAfter.world.creatures[0].ai.active && cAfter.world.creatures[0].ai.health == 0u,
            "Absent/exited player wizard in non-empty savedWorld must deactivate slot 0");
    require(cAfter.environment.ownerController[0] == -1,
            "Absent/exited player wizard must leave ownerController[0] == -1");
    require(cAfter.environment.localOwner == -1,
            "Absent/exited player wizard in campaign originalRules .sav must clear localOwner to -1 (0x004667c0 spectator FOW)");
    require(rep.restoredPortals == 1u, "Open portal ET 62 must be restored");
    bool hasPortalObs = false;
    for (const auto &op : cAfter.native.observationPoints) {
      if (op.permanent && op.owner == 0 && op.range == 6) {
        hasPortalObs = true;
        break;
      }
    }
    require(hasPortalObs,
            "restoreSavedOpenPortals must add a permanent owner-0 ObservationPoint (range 6)");
    bool hasEt21 = false;
    bool hasEt22 = false;
    require(cAfter.native.wizards.has_value(), "Greek R5 must have wizard state");
    for (const auto &ef : cAfter.native.wizards->effects) {
      if (ef.active && ef.placement.active && ef.placement.type == 21u &&
          ef.extended && ef.extended->kind == mnm::command_session::NativeExtendedEffectKind::lightning &&
          ef.extended->resolved && ef.extended->remainingTicks == 3u) {
        hasEt21 = true;
      }
      if (ef.active && ef.placement.active && ef.placement.type == 22u &&
          ef.extended && ef.extended->kind == mnm::command_session::NativeExtendedEffectKind::terrainEdit &&
          ef.extended->resolved && ef.extended->hopsRemaining == 22u &&
          ef.extended->remainingTicks == 24u) {
        hasEt22 = true;
      }
    }
    require(hasEt21,
            "restoreSavedActiveEffects must restore active ET 21 Lightning for [FXA_21] dynamic light");
    require(hasEt22,
            "restoreSavedActiveEffects must restore active ET 22 WIZARD_DIE for [FXA_22] dynamic light");
    require(sessGr.savedLightningSegments().size() == 1u &&
                sessGr.savedLightningSegments()[0].remainingTicks == 3 &&
                sessGr.savedLightningSegments()[0].z0 == lseg.z0,
            "applyOriginalSavedWorld must retain saved 0x004e0fd0 lightning segments");
    require(sessGr.savedCreaturePrintFx().size() == 1u &&
                sessGr.savedCreaturePrintFx().begin()->second.programId == 7u &&
                sessGr.savedCreaturePrintFx().begin()->second.stepIndex == 2u &&
                sessGr.savedCreaturePrintFx().begin()->second.stepTick == 4u &&
                sessGr.savedCreaturePrintFx().begin()->second.colorLutPalette == 3u,
            "applyOriginalSavedWorld must populate savedCreaturePrintFx from creature-word-lists");
    const auto cpBytes = sessGr.exportCheckpointBytes();
    const auto dec = decodeMissionCheckpoint(cpBytes);
    require(dec.savedLightningSegments.size() == 1u &&
                dec.savedLightningSegments[0].x0 == lseg.x0 &&
                dec.savedLightningSegments[0].remainingTicks == 3,
            "MNMMIS01 v13 must persist savedLightningSegments verbatim");
    require(dec.savedCreaturePrintFx.size() == 1u &&
                dec.savedCreaturePrintFx.begin()->second.programId == 7u &&
                dec.savedCreaturePrintFx.begin()->second.colorLutPalette == 3u,
            "MNMMIS01 v14 must persist savedCreaturePrintFx verbatim");
    auto resumedGr = loadedGr.resume(cpBytes);
    require(resumedGr.savedLightningSegments().size() == 1u &&
                resumedGr.savedCreaturePrintFx().size() == 1u &&
                resumedGr.savedCreaturePrintFx().begin()->second.programId == 7u &&
                !resumedGr.continuation().world.creatures[0].ai.active,
            "Resumed mission must preserve savedLightningSegments, savedCreaturePrintFx, and inactive slot 0");
  }

  // Regression test for Chaos.exe 0x0046b133..0x0046b1b7 & 0x0056c290 (s668):
  // When the local player wizard does NOT have KeyCharacter = True in the scenario
  // script (e.g. Greek R8), dying clears localOwner (-1) without wiping surviving
  // army units and triggers MissionOutcome::defeat after the 120-tick World::Update
  // countdown (deathTick + 119), NOT immediately on death.
  {
    InstalledMissionLoadOptions opts;
    opts.realm = "Greek";
    opts.regionId = 8;
    opts.difficulty = 1;
    opts.seed = 668u;
    opts.regionSeed = 668u;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = true;
    opts.stitchFullRegion = true;
    auto loaded = loadInstalledCampaignMission(installRoot, opts);
    auto sess = loaded.start(668u);
    require(!sess.actors().empty() && !sess.actors()[0].keyCharacter,
            "Greek R8 player wizard without KeyCharacter=True must not set keyCharacter=true");
    (void)sess.step();
    const std::uint32_t deathTick = sess.continuation().native.tick;
    // Kill player wizard directly on deathTick (deactivated corpse: localPlayer == -1).
    auto cp = sess.exportCheckpoint();
    {
      auto cont = mnm::command_session::decode(cp.simulationState.systems);
      cont.world.creatures.at(0).ai.health = 0u;
      cont.world.creatures.at(0).ai.active = false;
      cp.simulationState.systems = mnm::command_session::encode(cont);
    }
    auto resumed = loaded.resume(encodeMissionCheckpoint(cp));
    // First tick after deactivation (startTick = deathTick + 1): still ongoing.
    auto rep = resumed.step();
    require(rep.outcome == MissionOutcome::inProgress,
            "non-KeyCharacter player death must not trigger immediate defeat on tick 0");
    // Step through startTick + 120 (deathTick + 121): must still be ongoing
    // (Chaos.exe 0x0046b191 tests old == 0 before decrementing after World::Update;
    // confirmed by Medieval_R12 Wine oracle: localPlayer=-1 at t=1070, defeat at t=1191).
    while (resumed.continuation().native.tick < deathTick + 121u) {
      rep = resumed.step();
      require(rep.outcome == MissionOutcome::inProgress,
              "non-KeyCharacter player defeat must wait for full 120-tick countdown (0x0046b133)");
    }
    // Next tick (startTick + 121 = deathTick + 122): defeat!
    rep = resumed.step();
    require(rep.outcome == MissionOutcome::defeat,
            "non-KeyCharacter player defeat must trigger after 120-tick countdown");
  }

  // Regression test for rm_s807 (Greek R1 EVENT_36 GM12 Pot Bang, Chaos.exe 0x0056094c):
  // applyOriginalSavedWorld must re-snapshot ChangedLocation baselines AFTER restoring
  // saved map cells / mapEventAreas so a ChangedLocation trap whose saved cell kind
  // differs from fresh-init random map sections does not spuriously fire on tick base+1.
  {
    InstalledMissionLoadOptions opts;
    opts.realm = "Greek";
    opts.regionId = 1;
    opts.difficulty = 1;
    opts.seed = 807u;
    opts.regionSeed = 807u;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = true;
    opts.stitchFullRegion = true;
    auto loaded = loadInstalledCampaignMission(installRoot, opts);
    const auto potBoxes = loaded.areas.findAreas("GM12 Pot Bang");
    require(!potBoxes.empty(), "Greek R1 must define GM12 Pot Bang ChangedLocation area");
    auto sess = loaded.start(807u);
    const auto &initC = sess.continuation();
    const auto dims = initC.world.dimensions;
    const auto &pb = potBoxes.front();
    const std::size_t cellCount =
        std::size_t(dims.x) * std::size_t(dims.y) * std::size_t(dims.z);
    SavedWorld sw{};
    sw.mapWidth = static_cast<std::uint32_t>(dims.x);
    sw.mapHeight = static_cast<std::uint32_t>(dims.y);
    sw.mapDepth = static_cast<std::uint32_t>(dims.z);
    sw.mapCells.resize(cellCount);
    for (std::size_t i = 0; i < cellCount && i < initC.native.cells.size(); ++i) {
      sw.mapCells[i].tileKind = initC.native.cells[i].kind;
      sw.mapCells[i].links = initC.native.cells[i].links;
      sw.mapCells[i].flags = 0u;
    }
    // Mutate a cell inside GM12 Pot Bang in the saved map (simulating a different
    // random map section baked into the .sav) without changing anything after load.
    const std::size_t mutIdx =
        (std::size_t(pb.minPoint.z) * std::size_t(dims.y) + std::size_t(pb.minPoint.y)) *
            std::size_t(dims.x) +
        std::size_t(pb.minPoint.x);
    require(mutIdx < sw.mapCells.size(), "GM12 Pot Bang cell index must be in bounds");
    sw.mapCells[mutIdx].tileKind = (sw.mapCells[mutIdx].tileKind == 0u) ? 1u : 0u;
    mnm::assets::SavedCampaignProgress scamp{};
    (void)sess.applyOriginalSavedWorld(sw, scamp);
    (void)sess.step();
    require(!sess.runner().isCompleted(36u) && sess.runner().actionsExecuted(36u) == 0u,
            "rm_s807: applyOriginalSavedWorld must re-snapshot ChangedLocation baselines so unchanged .sav map cells do not fire EVENT_36");
  }

  // Regression test for Medieval_R13 seg 1 (EVENT_51 offCourse LOCATION re-issue,
  // EVENT_33 PostPause+2 same-tick LOCATION re-fire) and Medieval_R11 seg 1
  // (EVENT_2 stationary-at-dest state==1 preservation):
  {
    InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 1;
    opts.difficulty = 0;
    opts.seed = 42u;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = true;
    opts.stitchFullRegion = false;

    auto baseLoaded = loadInstalledCampaignMission(installRoot, opts);
    auto baseSess = baseLoaded.start(42u);
    const auto &bc = baseSess.continuation();
    const auto dims = bc.world.dimensions;
    const auto p0 = bc.world.creatures[0].ai.position;
    const auto altDest = cs::model::Cell{
        std::clamp(p0.x + 2, 1, std::max(1, dims.x - 2)),
        p0.y,
        p0.z};
    const auto scriptP0 = baseSess.config().coordTransform.toScript(p0);
    const auto scriptAlt = baseSess.config().coordTransform.toScript(altDest);

    // (a) Restored state==1 DestinationType=LOCATION with stationary actor at dest
    //     must NOT spuriously complete via stoppedAtDest on tick+1 (Medieval_R11 EVENT_2).
    {
      InstalledMissionLoadOptions o = opts;
      o.scriptOverrideText =
          "[EVENT_1]\n"
          "Valid = True\n"
          "EventType = COMMAND\n"
          "NumberOfActions = -1\n"
          "PostPause = 4\n"
          "CommandCharacter = Cornelius\n"
          "Rating = 100\n"
          "DestinationType = LOCATION\n"
          "DestinationLocation = TestLocAtP0\n";
      auto loaded = loadInstalledCampaignMission(installRoot, o);
      loaded.areas.addArea("TestLocAtP0", scriptP0, scriptP0);
      auto sess = loaded.start(42u);
      SavedWorld sw{};
      sw.counter = 10u;
      sw.events.push_back({1u, true, 1u, 1u, -1, 0, 0});
      mnm::assets::SavedCampaignProgress scamp{};
      (void)sess.applyOriginalSavedWorld(sw, scamp);
      sess.preserveRestoredActiveCommands();
      (void)sess.step();
      require(sess.runner().snapshot().slots[0].activeCommand,
              "stationary restored state==1 LOCATION COMMAND must not prematurely complete on tick+1");
    }

    // (b) Restored state==1 DestinationType=LOCATION with non-stationary destination:
    //     20-tick periodic offCourse check re-issues MoveTo back to task dest (0x00441dbc),
    //     and after arrival a repeatable PostPause=4 LOCATION COMMAND waits PostPause+2
    //     ticks (6 ticks) and re-fires same-tick even while already at dest (0x00441c9f).
    {
      InstalledMissionLoadOptions o = opts;
      o.scriptOverrideText =
          "[EVENT_1]\n"
          "Valid = True\n"
          "EventType = COMMAND\n"
          "NumberOfActions = -1\n"
          "PostPause = 4\n"
          "CommandCharacter = Cornelius\n"
          "Rating = 100\n"
          "DestinationType = LOCATION\n"
          "DestinationLocation = TestLocAlt\n";
      auto loaded = loadInstalledCampaignMission(installRoot, o);
      loaded.areas.addArea("TestLocAlt", scriptAlt, scriptAlt);
      auto sess = loaded.start(42u);
      SavedWorld sw{};
      sw.counter = 10u;
      sw.events.push_back({1u, true, 1u, 1u, -1, 0, 0});
      mnm::assets::SavedCampaignProgress scamp{};
      (void)sess.applyOriginalSavedWorld(sw, scamp);
      sess.preserveRestoredActiveCommands();
      require(!sess.pendingInteractions().empty() &&
                  sess.pendingInteractions()[0].eventId == 1u,
              "moving/remote restored state==1 LOCATION COMMAND must reconstruct pending TaskKind5");

      // Step to tick 20 (periodicTick) with Cornelius off-course at p0: must re-issue MoveTo.
      std::uint32_t cmdsBefore = sess.stats().commandsIssued;
      while (sess.continuation().native.tick < 20u) {
        (void)sess.step();
      }
      require(sess.stats().commandsIssued > cmdsBefore ||
                  sess.continuation().world.creatures[0].ai.position == altDest ||
                  !sess.runner().snapshot().slots[0].activeCommand,
              "restored LOCATION TaskKind5 must actively drive/re-issue MoveTo by tick 20");
    }
  }

  std::cout << "native-campaign-mission-test: all checks passed\n";
  return 0;
} catch (const std::exception &error) {
  std::cerr << "native-campaign-mission-test failed: " << error.what() << '\n';
  return 1;
}
