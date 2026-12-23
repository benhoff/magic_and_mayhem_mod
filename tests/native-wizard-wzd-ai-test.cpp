#include "../apps/command-session/native_owner_planner.hpp"
#include "../apps/native-encounter/campaign_mission.hpp"
#include "../apps/native-encounter/encounter.hpp"
#include "../apps/native-encounter/strategic_ai.hpp"
#include "../assets/wizard.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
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

void testInstalledWzdCatalogAndResolver(const std::filesystem::path &installRoot) {
  const auto wizDir = installRoot / "Wizards";
  require(std::filesystem::exists(wizDir), "Wizards directory exists");
  unsigned decodedCount = 0;
  for (const auto &entry : std::filesystem::directory_iterator(wizDir)) {
    if (!entry.is_regular_file())
      continue;
    std::string ext = entry.path().extension().string();
    for (char &c : ext)
      if (c >= 'A' && c <= 'Z')
        c = char(c - 'A' + 'a');
    if (ext != ".wzd")
      continue;
    std::ifstream in(entry.path(), std::ios::binary);
    require(bool(in), "open .wzd file");
    Bytes bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto res = decodeWizard(bytes);
    require(std::holds_alternative<WizardDefinition>(res), "decode installed .wzd file");
    ++decodedCount;
  }
  require(decodedCount >= 90u, "decoded all 90+ installed .wzd profiles");

  const auto celtic1 = resolveCampaignWizardPaths(installRoot, "Celtic", 1);
  require(celtic1.playerWizardPath == "Wizards/_start.wzd" &&
              celtic1.enemyWizardPath == "Wizards/Celtic11.wzd",
          "Celtic REGION1 resolves Cornelius + Camulos");
  const auto greek1 = resolveCampaignWizardPaths(installRoot, "Greek", 1);
  require(greek1.playerWizardPath == "Wizards/_startGREEK.wzd" &&
              greek1.enemyWizardPath == "Wizards/Greek11.wzd",
          "Greek REGION1 resolves Greek start + Odysseus");
  const auto medieval1 = resolveCampaignWizardPaths(installRoot, "Medieval", 1);
  require(medieval1.playerWizardPath == "Wizards/_startMEDIEVAL.wzd" &&
              medieval1.enemyWizardPath == "Wizards/Medieval11.wzd",
          "Medieval REGION1 resolves Medieval start + Gurgurant");
}

void testAuthenticRivalBossProfilesAndRefusals(const std::filesystem::path &installRoot) {
  // 1. Cornelius (_start.wzd) vs Camulos (Celtic11.wzd)
  {
    RealmBattleRequest req;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = allCreatureSpecies();
    req.poolCapacity = 16;
    req.startingMana = 150;
    req.humanPlayer = true;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.playerWizardPath = "Wizards/_start.wzd";
    req.enemyWizardPath = "Wizards/Celtic11.wzd";
    req.useAuthenticEnemySpellbook = true;

    const Bytes batBytes = loadRealmBattleInputs(installRoot, req);
    const Profile p = decodeInputs(batBytes);
    require(p.wizardNames[0] == "Cornelius" && p.wizardNames[1] == "Camulos",
            "wizard names decoded from WZD");
    require(p.wizardAnimFiles[1] == "CelticWizard", "Camulos anim file preserved");

    const auto &c = p.initial;
    const auto &ws = *c.native.wizards;
    require(c.world.creatures[0].ai.maximumHealth == 200u, "Cornelius MaxHealth=200");
    require(c.world.creatures[1].ai.maximumHealth == 100u, "Camulos MaxHealth=100");
    require(ws.controllers[0].spellbook.controlLimit == 15u, "Cornelius ControlLimit=15");
    require(ws.controllers[1].maximumMana == 45u, "Camulos MaxMana=45");
    require(ws.controllers[1].spellbook.controlLimit == 4u, "Camulos ControlLimit=4");
    require(ws.controllers[1].spellbook.magicResistance == 40u &&
                ws.controllers[1].spellbook.intelligence == 30u,
            "Camulos MR=40 IT=30");
    require(ws.controllers[1].spellbook.occupyPowerPoint == 120 &&
                ws.controllers[1].spellbook.collectMana == 0 &&
                ws.controllers[1].spellbook.collectFood == 90,
            "Camulos AI weights loaded");
    // Authentic Celtic11.wzd [START_SPELLS]: 10 (Redcap), 11 (Goblin), 71 (Fireball)
    require(ws.controllers[1].learned[10] && ws.controllers[1].learned[11] &&
                ws.controllers[1].learned[71],
            "Camulos learned authentic Redcap/Goblin/Fireball");
    require(!ws.controllers[1].learned[18] && !ws.controllers[1].learned[41],
            "Camulos does not learn unrelated Dragon/Cure spells");

    // Refusal controls on MNMBAT01 wizard profile tail
    {
      Bytes truncated(batBytes.begin(), batBytes.end() - 12);
      bool rejected = false;
      try { (void)decodeInputs(truncated); }
      catch (const std::invalid_argument &) { rejected = true; }
      require(rejected, "truncated enemy WZD tail rejected");
    }
    {
      RealmBattleRequest badReq = req;
      badReq.enemyWizardPath = "Wizards/NoSuchWizard999.wzd";
      bool rejected = false;
      try { (void)loadRealmBattleInputs(installRoot, badReq); }
      catch (const std::invalid_argument &) { rejected = true; }
      require(rejected, "missing enemy .wzd path rejected");
    }
  }

  // 2. Odysseus (Greek11.wzd): MaxHealth=600, MaxMana=100, ControlLimit=10,
  //    authentic spells include Bat(15), Elf(16), Zombie(21), Fireball(71), IronSkin(74), Tornado(75), Haste(82).
  {
    RealmBattleRequest req;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = allCreatureSpecies();
    req.poolCapacity = 16;
    req.startingMana = 120;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.playerWizardPath = "Wizards/_startGREEK.wzd";
    req.enemyWizardPath = "Wizards/Greek11.wzd";
    req.useAuthenticEnemySpellbook = true;

    const Profile p = decodeInputs(loadRealmBattleInputs(installRoot, req));
    const auto &c = p.initial;
    const auto &ws = *c.native.wizards;
    require(p.wizardNames[1] == "Odysseus", "Greek11 name is Odysseus");
    require(c.world.creatures[1].ai.maximumHealth == 600u &&
                ws.controllers[1].maximumMana == 100u &&
                ws.controllers[1].spellbook.controlLimit == 10u,
            "Odysseus stats match Greek11.wzd");
    for (unsigned sp : {15u, 16u, 21u, 71u, 74u, 75u, 82u})
      require(ws.controllers[1].learned[sp], "Odysseus learned authentic Greek11 spell");
    require(!ws.controllers[1].learned[10], "Odysseus did not learn Redcap");

    // Verify tactical AI can summon Odysseus's non-ordinary-ground species (Bat/Elf/Zombie)
    // when only summon spells are ready!
    auto live = createLive(p, 7u);
    live.mutate([](cs::Continuation &cont) {
      cont.world.creatures[0].ai.visible[1] = 30;
      auto &ctrl = cont.native.wizards->controllers[1];
      // Disable non-summon spells temporarily to verify 23-species summon selection.
      for (unsigned sp = 24; sp < 104; ++sp)
        ctrl.learned[sp] = false;
      cont.native.wizards->admission.resource[1] = 100u * 256u;
    });
    const auto &cont = live.continuation();
    const auto plan = selectFullWizardTacticalPlan(
        cont, p, cont.native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; });
    require(plan.has_value() && (plan->spell == 15u || plan->spell == 16u || plan->spell == 21u),
            "Odysseus tactical AI selects authentic 23-species summon (Bat/Elf/Zombie)");
  }

  // 3. Gurgurant (Medieval11.wzd): MaxHealth=870, MaxMana=200, ControlLimit=14,
  //    WizardAnimFile=Medwizard01, authentic spells {3,13,41,69,70,73,74,78}.
  {
    RealmBattleRequest req;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = allCreatureSpecies();
    req.poolCapacity = 16;
    req.startingMana = 200;
    req.enableFullSpellbook = true;
    req.playerWizardPath = "Wizards/_startMEDIEVAL.wzd";
    req.enemyWizardPath = "Wizards/Medieval11.wzd";
    req.useAuthenticEnemySpellbook = true;

    const Profile p = decodeInputs(loadRealmBattleInputs(installRoot, req));
    const auto &c = p.initial;
    const auto &ws = *c.native.wizards;
    require(p.wizardNames[1] == "Gurgurant" && p.wizardAnimFiles[1] == "Medwizard01",
            "Medieval11 name & anim file");
    require(c.world.creatures[1].ai.maximumHealth == 870u &&
                ws.controllers[1].maximumMana == 200u &&
                ws.controllers[1].spellbook.controlLimit == 14u,
            "Gurgurant stats match Medieval11.wzd");
    for (unsigned sp : {3u, 13u, 41u, 69u, 70u, 73u, 74u, 78u})
      require(ws.controllers[1].learned[sp], "Gurgurant learned authentic Medieval11 spell");
  }
}

void testPersonalityWeightDifferentiation(const std::filesystem::path &installRoot) {
  RealmBattleRequest req;
  req.realm = "Celtic/Forest";
  req.section = "CFsec01";
  req.summonRoster = {10, 12, 16};
  req.initialGuards = {{10, 0}, {10, 1}};
  req.poolCapacity = 12;
  req.startingMana = 150;
  req.humanPlayer = true;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = true;

  const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));

  // --- A. Tactical casting personality differentiation (Aggressive vs Cautious vs Evasive) ---
  auto evalPlanWithWeights = [&](int agg, int caut, int evade, int retreat, int protect) {
    auto live = createLive(profile, 11u);
    live.mutate([&](cs::Continuation &c) {
      // Make player wizard visible and in range 4 of enemy wizard 1.
      c.world.creatures[0].ai.visible[1] = 30;
      const auto w1pos = c.world.creatures[1].ai.position;
      c.world.creatures[0].ai.position = {
          std::clamp(w1pos.x + 3, 1, c.world.dimensions.x - 2), w1pos.y, w1pos.z};
      // Ensure wizard 1 knows ONLY Fireball(71), Iron Skin(74), and Invisibility(85).
      auto &ctrl = c.native.wizards->controllers[1];
      ctrl.learned.fill(false);
      ctrl.learned[71] = true;
      ctrl.learned[74] = true;
      ctrl.learned[85] = true;
      ctrl.spellbook.aggressiveAttack = agg;
      ctrl.spellbook.cautiousAttack = caut;
      ctrl.spellbook.evadeDetection = evade;
      ctrl.spellbook.retreat = retreat;
      ctrl.spellbook.protectWizard = protect;
      c.native.wizards->admission.resource[1] = 150u * 256u;
    });
    const auto &c = live.continuation();
    return selectFullWizardTacticalPlan(
        c, profile, c.native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; });
  };

  const auto aggPlan = evalPlanWithWeights(150, 0, 0, 80, 20);
  const auto cautPlan = evalPlanWithWeights(0, 140, 0, 80, 140);
  const auto evadePlan = evalPlanWithWeights(0, 0, 140, 140, 40);
  require(aggPlan.has_value() && aggPlan->spell == 71u,
          "Aggressive WZD personality chooses Fireball (71)");
  require(cautPlan.has_value() && cautPlan->spell == 74u,
          "Cautious/Defensive WZD personality chooses Iron Skin (74)");
  require(evadePlan.has_value() && evadePlan->spell == 85u,
          "Evasive WZD personality proactively chooses Invisibility (85)");

  // --- B. Strategic task selection (OccupyPoP vs CollectMana vs CollectFood vs Retreat) ---
  auto runStrategicArm = [&](int occ, int mana, int food, int scout, int retreat,
                             bool injureGuard, bool placeNearEnemy) {
    auto live = createLive(profile, 19u);
    live.mutate([&](cs::Continuation &c) {
      auto &ws = *c.native.wizards;
      auto &sb = ws.controllers[1].spellbook;
      sb.occupyPowerPoint = occ;
      sb.collectMana = mana;
      sb.collectFood = food;
      sb.scout = scout;
      sb.retreat = retreat;
      sb.protectWizard = 0;
      sb.evadeDetection = 0;

      // Clear existing strategic state and place equidistant PoP, Mana Shard, and Food item.
      ws.strategic.orders.clear();
      ws.strategic.powerPoints.clear();
      ws.strategic.items.clear();
      ws.strategic.kind8Installs = ws.strategic.kind9Installs =
          ws.strategic.kind11Installs = ws.strategic.kind12Installs = 0;

      const auto gPos = c.world.creatures[3].ai.position; // AI guard (owner 1)
      const auto dims = c.world.dimensions;
      const cs::model::Cell popCell{std::clamp(gPos.x + 5, 1, dims.x - 2), gPos.y, gPos.z};
      const cs::model::Cell manaCell{std::clamp(gPos.x - 5, 1, dims.x - 2), gPos.y, gPos.z};
      const cs::model::Cell foodCell{gPos.x, std::clamp(gPos.y + 5, 1, dims.y - 2), gPos.z};
      ws.strategic.powerPoints.push_back(popCell);
      ws.strategic.items.push_back({manaCell, true, cs::NativeMapItemKind::manaShard, 0, 30});
      ws.strategic.items.push_back({foodCell, true, cs::NativeMapItemKind::food, 0, 30});

      if (injureGuard)
        c.world.creatures[3].ai.health = std::max(1u, c.world.creatures[3].ai.maximumHealth / 4u);
      if (placeNearEnemy) {
        c.world.creatures[2].ai.position = {std::clamp(gPos.x + 2, 1, dims.x - 2), gPos.y, gPos.z};
      } else {
        // Keep enemies far away so guard doesn't engage in melee or retreat.
        c.world.creatures[0].ai.position = {2, 2, gPos.z};
        c.world.creatures[2].ai.position = {3, 2, gPos.z};
      }
    });
    for (int t = 0; t < 5; ++t)
      (void)live.step();
    return live.continuation().native.wizards->strategic;
  };

  // Camulos-like (occupy=120, collectMana=0, collectFood=90) -> chooses Kind 8 PoP, never mana.
  const auto popArm = runStrategicArm(120, 0, 90, 90, 100, false, false);
  require(popArm.kind8Installs >= 1 && popArm.kind9Installs == 0,
          "OccupyPoP=120 CollectMana=0 chooses Kind 8 PoP over mana shard");

  // Mana-hoarder (occupy=30, collectMana=180) -> chooses Kind 9 Mana Shard over PoP.
  const auto manaArm = runStrategicArm(30, 180, 0, 0, 100, false, false);
  require(manaArm.kind9Installs >= 1 && manaArm.kind8Installs == 0,
          "CollectMana=180 OccupyPoP=30 chooses Kind 9 mana shard over PoP");

  // Verify all 7 Brain.dat models (Kinds 6, 8, 9, 11, 12, 13, 14) are decoded and score cleanly.
  for (unsigned kind : {6u, 8u, 9u, 11u, 12u, 13u, 14u}) {
    require(profile.native.brainModels.count(kind) == 1u,
            "Brain.dat model decoded onto profile.native.brainModels");
  }
  {
    auto liveBrain = createLive(profile, 23u);
    const auto &cb = liveBrain.continuation();
    const auto gPos = cb.world.creatures[3].ai.position;
    const auto s8 = mnm::command_session::scoreNativeCampaignTask(
        cb, profile.native, 8u, 1u, {3u}, gPos, {10, 0, 14, 0, 0, 0}, 120);
    const auto s9 = mnm::command_session::scoreNativeCampaignTask(
        cb, profile.native, 9u, 1u, {1u}, gPos, {14, 0, 0, 0}, 180);
    const auto s11 = mnm::command_session::scoreNativeCampaignTask(
        cb, profile.native, 11u, 1u, {3u}, gPos, {14, 0, 0, 0}, 90);
    const auto s12 = mnm::command_session::scoreNativeCampaignTask(
        cb, profile.native, 12u, 1u, {3u}, gPos, {14, 0, 0, 0}, 100);
    const auto s13 = mnm::command_session::scoreNativeCampaignTask(
        cb, profile.native, 13u, 1u, {3u}, gPos, {40, 110, 14, 0, 0, 0}, 120);
    const auto s14 = mnm::command_session::scoreNativeCampaignTask(
        cb, profile.native, 14u, 1u, {3u}, gPos, {10, 0, 14, 0, 0, 0}, 90);
    for (const auto &sc : {s8, s9, s11, s12, s13, s14}) {
      require(sc.has_value() && *sc >= -1.0f && *sc <= 1.0f,
              "Brain.dat Kinds 8-14 produce bounded [-1,1] ownerTaskValue scores");
    }
  }

  // Injured food-seeker (occupy=0, collectMana=0, collectFood=120) -> chooses Kind 9 Food.
  const auto foodArm = runStrategicArm(0, 0, 120, 0, 0, true, false);
  require(foodArm.kind9Installs >= 1,
          "CollectFood=120 sends injured AI unit to food item");

  // Retreat comparison: retreat=0 vs retreat=150 on injured threatened unit.
  const auto noRetreat = runStrategicArm(0, 0, 0, 0, 0, true, true);
  const auto yesRetreat = runStrategicArm(0, 0, 0, 0, 150, true, true);
  require(noRetreat.kind12Installs == 0 && yesRetreat.kind12Installs >= 1,
          "WZD retreat weight gates Kind 12 retreat behavior");
}

void testScriptedDeploymentDirectives(const std::filesystem::path &installRoot) {
  RealmBattleRequest req;
  req.realm = "Celtic/Forest";
  req.section = "CFsec01";
  req.summonRoster = {10, 12};
  req.poolCapacity = 12;
  req.startingMana = 100;
  req.enableFullSpellbook = true;

  const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));
  const auto dims = profile.initial.world.dimensions;
  ScenarioAreaIndex areas;
  areas.addArea("Pad", {dims.x / 2 - 2, dims.y / 2 - 2, 2}, {dims.x / 2 + 2, dims.y / 2 + 2, 2});

  ScenarioScript script;
  // Guard unit (guard=true -> roamRange=0)
  {
    ScenarioEvent ev;
    ev.id = 1;
    ev.type = ScenarioEventType::deployment;
    ev.deployment.deployedCharacter = "PostGuard";
    ev.deployment.deployedArmy = "Wandering";
    ev.deployment.deploymentLocation = "Pad";
    ev.deployment.creatureType = 10;
    ev.deployment.guard = true;
    script.events.push_back(ev);
  }
  // Roaming scout (wanderRange=12, wanderDelay=25)
  {
    ScenarioEvent ev;
    ev.id = 2;
    ev.type = ScenarioEventType::deployment;
    ev.deployment.deployedCharacter = "Scout";
    ev.deployment.deployedArmy = "Wandering";
    ev.deployment.deploymentLocation = "Pad";
    ev.deployment.creatureType = 10;
    ev.deployment.wanderRange = 12;
    ev.deployment.wanderDelay = 25;
    script.events.push_back(ev);
  }
  // Pacifist (aggression=0) vs Berserker (aggression=180)
  {
    ScenarioEvent ev;
    ev.id = 3;
    ev.type = ScenarioEventType::deployment;
    ev.deployment.deployedCharacter = "Pacifist";
    ev.deployment.deployedArmy = "Wandering";
    ev.deployment.deploymentLocation = "Pad";
    ev.deployment.creatureType = 10;
    ev.deployment.aggression = 0;
    script.events.push_back(ev);
  }
  {
    ScenarioEvent ev;
    ev.id = 4;
    ev.type = ScenarioEventType::deployment;
    ev.deployment.deployedCharacter = "Berserker";
    ev.deployment.deployedArmy = "Wandering";
    ev.deployment.deploymentLocation = "Pad";
    ev.deployment.creatureType = 10;
    ev.deployment.aggression = 180;
    script.events.push_back(ev);
  }

  ScenarioRunner runner(script, areas);
  auto mission = CampaignMissionSession::create(profile, 55u, std::move(runner));
  (void)mission.step();

  const auto &c = mission.continuation();
  const auto *guard = mission.findActor("PostGuard");
  const auto *scout = mission.findActor("Scout");
  const auto *pacifist = mission.findActor("Pacifist");
  const auto *berserker = mission.findActor("Berserker");
  require(guard && scout && pacifist && berserker, "all 4 scripted directive actors deployed");
  require(c.execution[guard->slot].roamRange == 0, "Guard directive sets roamRange=0");
  require(c.execution[guard->slot].fearBias == 5,
          "Guard=True without Aggression defaults fearBias=5 (Chaos.exe 0x00569186)");
  require(c.execution[scout->slot].roamRange == 12 &&
              c.execution[scout->slot].roamInterval == 25,
          "WanderRange/WanderDelay applied to execution state");

  // Exact Chaos.exe EVT DEPLOYMENT (0x005691c9..0x005691d3):
  // evt.Aggression (+0x3c0) sets actor.fearBias (+0xbef) directly without mutating bravery.
  require(c.execution[pacifist->slot].fearBias == 0,
          "aggression=0 keeps fearBias=0");
  require(c.execution[berserker->slot].fearBias == 180 &&
              c.world.creatures[berserker->slot].ai.bravery ==
                  c.world.creatures[pacifist->slot].ai.bravery,
          "aggression=180 sets fearBias=180 while preserving base species bravery");
}

void testDifficultyArtifactsAndAiCfgWiring(const std::filesystem::path &installRoot) {
  auto makeReq = [](std::uint32_t difficulty) {
    RealmBattleRequest req;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = {10u, 11u};
    req.initialGuards = {{10u, 0u}, {10u, 1u}};
    req.poolCapacity = 10u;
    req.startingMana = 80u;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.humanPlayer = true;
    req.playerWizardPath = "Wizards/_start.wzd";
    req.enemyWizardPath = "Wizards/Greek62.wzd"; // MaxMana = 170
    req.useAuthenticEnemySpellbook = true;
    req.difficulty = difficulty;
    return req;
  };

  const auto profInit = decodeInputs(loadRealmBattleInputs(installRoot, makeReq(0u)));
  const auto profWiz = decodeInputs(loadRealmBattleInputs(installRoot, makeReq(3u)));

  require(profInit.difficulty == mnm::game::CampaignDifficulty::initiate &&
              profWiz.difficulty == mnm::game::CampaignDifficulty::wizard,
          "MNMBAT01 round-tripped difficulty tier");
  require(profInit.artifactCatalog.artifacts.size() == 123u &&
              profWiz.artifactCatalog.artifacts.size() == 123u,
          "MNMBAT01 decoded installed 123-object objects.cfg catalog");
  require(profInit.aiDecisionProfile.populatedCurveCount() == 58u &&
              profWiz.aiDecisionProfile.populatedCurveCount() == 58u,
          "MNMBAT01 decoded installed 58-curve ai.cfg decision profile");
  require(profWiz.aiDecisionProfile.effectiveCadenceTicks(4u) <
              profInit.aiDecisionProfile.effectiveCadenceTicks(4u),
          "Wizard difficulty AI cadence faster than Initiate");

  const unsigned initStartMana = profInit.initial.native.wizards->admission.resource.at(1);
  const unsigned wizStartMana = profWiz.initial.native.wizards->admission.resource.at(1);
  // Greek62.wzd MaxMana = 170 with PE32 ManaModify (-25% Initiate -> 170 - 42 = 128, +50% Wizard -> 255).
  require(initStartMana == 128u * 256u && wizStartMana == 255u * 256u,
          "Enemy starting mana must match exact PE32 ManaModify scaling without double-scaling");

  // Authentic Chaos.exe 0x00509fb0: Place of Power regen is ManaRecovery << 8 (+1/30 ticks)
  // regardless of difficulty (g_difficulty never scales PoP regen).
  auto measureRegen = [](const Profile &prof) {
    auto live = createLive(prof, 71u);
    live.mutate([](cs::Continuation &c) {
      c.native.wizards->admission.resource.at(1) = 10u * 256u;
      c.native.wizards->controllers[1].learned.fill(false); // Prevent spending during regen check
      c.native.wizards->strategic.enabled = false;
      c.native.wizards->strategic.items.clear(); // Exclude map mana-shard pickups
    });
    for (int t = 0; t < 35; ++t)
      (void)live.step();
    return live.continuation().native.wizards->admission.resource.at(1);
  };
  const unsigned regenInit = measureRegen(profInit);
  const unsigned regenWiz = measureRegen(profWiz);
  require(regenInit > 10u * 256u && regenWiz == regenInit,
          "Authentic PE32 PoP mana regen must pulse identically across difficulties");

  // Verify live objects.cfg artifact activation (Cloak 8, Gauntlet 7, Boots 26, Thor's Hammer 10).
  {
    auto live = createLive(profInit, 73u);
    const auto wizPos = live.continuation().world.creatures.at(0).ai.position;
    const auto enemyPos = live.continuation().world.creatures.at(1).ai.position;
    live.mutate([&](cs::Continuation &c) {
      // Place enemy guard right next to player wizard for Thor's Hammer AoE test.
      auto &enemyGuard = c.world.creatures.at(3);
      enemyGuard.ai.position = {std::clamp(wizPos.x + 2, 1, c.world.dimensions.x - 2),
                                wizPos.y, wizPos.z};
      enemyGuard.ai.health = enemyGuard.ai.maximumHealth;
      (void)enemyPos;
      for (unsigned objId : {8u, 7u, 26u, 10u}) {
        cs::NativeWorldObject obj;
        obj.position = wizPos;
        obj.category = cs::NativeWorldObjectKind::manaArtifact;
        obj.objectType = objId;
        obj.active = true;
        addWorldObject(c, obj);
      }
    });
    const unsigned enemyHpBefore = live.continuation().world.creatures.at(3).ai.health;
    (void)live.step();
    auto findInv = [](const cs::Continuation &cont, unsigned slot, unsigned kind) -> unsigned {
      const auto &inv = cont.world.creatures.at(slot).inventory;
      for (unsigned idx = 0u; idx < inv.size(); ++idx) {
        if (inv[idx].available && inv[idx].count > 0u && inv[idx].kind == kind)
          return idx;
      }
      return UINT32_MAX;
    };
    const unsigned cloakSlot = findInv(live.continuation(), 0u, 8u);
    const unsigned gauntletSlot = findInv(live.continuation(), 0u, 7u);
    const unsigned bootsSlot = findInv(live.continuation(), 0u, 26u);
    const unsigned hammerSlot = findInv(live.continuation(), 0u, 10u);
    require(cloakSlot != UINT32_MAX && gauntletSlot != UINT32_MAX &&
                bootsSlot != UINT32_MAX && hammerSlot != UINT32_MAX,
            "Wizard pickup stored Cloak/Gauntlet/Boots/Thor's Hammer in inventory");
    require(activateInventoryArtifact(live, profInit, 0u, cloakSlot),
            "Cloak of Invisibility (object 8) activated from inventory");
    require(activateInventoryArtifact(live, profInit, 0u, gauntletSlot),
            "Gauntlet of Might (object 7) activated from inventory");
    require(activateInventoryArtifact(live, profInit, 0u, bootsSlot),
            "Seven League Boots (object 26) activated from inventory");
    require(activateInventoryArtifact(live, profInit, 0u, hammerSlot),
            "Thor's Hammer (object 10) activated from inventory");
    const auto &after = live.continuation();
    require(after.world.creatures.at(0).specialVision > 0u,
            "Cloak of Invisibility (object 8) granted live invisibility");
    require(after.maintenance.at(0).status81d > 0u,
            "Gauntlet of Might (object 7) granted live melee boost");
    require(after.maintenance.at(0).status77c > 0u,
            "Seven League Boots (object 26) granted live speed boost");
    require(after.world.creatures.at(3).ai.health < enemyHpBefore,
            "Thor's Hammer (object 10) dealt live AoE magic damage to nearby enemy");
  }
}

} // namespace

int main(int argc, char **argv) try {
  if (argc != 2)
    throw std::invalid_argument("usage: native-wizard-wzd-ai-test <install-root>");
  const std::filesystem::path installRoot(argv[1]);
  testInstalledWzdCatalogAndResolver(installRoot);
  testAuthenticRivalBossProfilesAndRefusals(installRoot);
  testPersonalityWeightDifferentiation(installRoot);
  testScriptedDeploymentDirectives(installRoot);
  testDifficultyArtifactsAndAiCfgWiring(installRoot);
  std::cout << "native-wizard-wzd-ai-test: all checks passed\n";
  return 0;
} catch (const std::exception &error) {
  std::cerr << "native-wizard-wzd-ai-test failed: " << error.what() << '\n';
  return 1;
}
