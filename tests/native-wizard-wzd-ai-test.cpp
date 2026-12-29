#include "../apps/command-session/native_owner_planner.hpp"
#include "../apps/command-session/native_owner_visibility.hpp"
#include "../apps/native-encounter/campaign_mission.hpp"
#include "../apps/native-encounter/combat_internal.hpp"
#include "../apps/native-encounter/encounter.hpp"
#include "../apps/native-encounter/strategic_ai.hpp"
#include "../assets/wizard.hpp"
#include "../game/persistence/snapshot.hpp"
#include "../game/simulation/pe32_spell_ai_scoring.hpp"
#include "../game/simulation/pe32_terrain_placement_intel.hpp"
#include "../reconstruction/combat/autonomy.hpp"
#include "../reconstruction/creature-ai/owner_task6_feature_inputs.hpp"
#include <algorithm>
#include <cmath>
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
    req.enablePe32DualOwnerBrain = false;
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

    // Verify exact Chaos.exe SpellDef::Load (+0x289..+0x2cd) 18 AI_* weights decoded from spells.cfg.
    require(p.native.hasSpellAiWeights, "spells.cfg AI_* weights loaded onto profile");
    require(p.native.spellAiWeights[1][2] == 5, "SPELL_1 Brownie AI_OtherCreature=5");
    require(p.native.spellAiWeights[10][2] == 7, "SPELL_10 Redcap AI_OtherCreature=7");
    require(p.native.spellAiWeights[11][1] == 8, "SPELL_11 Skeleton AI_UndeadCreature=8");
    require(p.native.spellAiWeights[41][4] == 10, "SPELL_41 Cure AI_DefensivePowerUp=10");
    require(p.native.spellAiWeights[71][5] == 10 && p.native.spellAiWeights[71][11] == 5,
            "SPELL_71 Fireball AI_Missile=10 AI_AntiFlying=5");
    require(p.native.spellAiWeights[72][5] == 18 && p.native.spellAiWeights[72][11] == 5,
            "SPELL_72 Lightning AI_Missile=18 AI_AntiFlying=5");
    require(p.native.spellAiWeights[74][3] == 20 && p.native.spellAiWeights[74][4] == 25,
            "SPELL_74 Iron Skin AI_OffensivePowerUp=20 AI_DefensivePowerUp=25");

    // Verify Brain.dat 67-feature prefix population for Camulos (mana=45, spells 10/11/71).
    {
      auto live = createLive(p, 29u);
      const auto &cont = live.continuation();
      const auto prefix = mnm::command_session::buildNativeCampaignFeaturePrefix(
          cont, p.native, 1u, {1u}, 50);
      // hostileTaskFeatureIds[12]=35 (resources), [13]=36 (cast), [14..31]=37..54 (18 AI_*),
      // [33]=57 (blocked), [34]=58 (wizardHealth).
      require(prefix[12] >= 45, "Camulos resources feature >= 45 mana");
      require(prefix[13] == 1, "Camulos cast feature == 1");
      require(prefix[14 + 1] == 8, "Camulos AI_UndeadCreature == 8 (Skeleton)");
      require(prefix[14 + 2] == 7, "Camulos AI_OtherCreature == 7 (Redcap)");
      require(prefix[14 + 5] == 10, "Camulos AI_Missile == 10 (Fireball)");
      require(prefix[14 + 11] == 5, "Camulos AI_AntiFlying == 5 (Fireball)");
      require(prefix[33] == 0, "Camulos blocked == 0");
      require(prefix[34] == 100, "Camulos wizardHealth == 100");
      for (std::size_t i = 35u; i < 67u; ++i)
        require(prefix[i] == 0, "empty enemy context leaves enemy features zero");

      // Verify mana/lifetime gating on spell weights (lifetime=0).
      live.mutate([](cs::Continuation &m) {
        m.native.wizards->admission.resource[1] = 5u * 256u; // below Fireball(6), Skeleton(11), Redcap(14)
      });
      const auto lowPrefix = mnm::command_session::buildNativeCampaignFeaturePrefix(
          live.continuation(), p.native, 1u, {1u}, 0);
      for (std::size_t j = 0u; j < 18u; ++j)
        require(lowPrefix[14u + j] == 0, "mana=5 at lifetime=0 yields zero ready spell weights");

      live.mutate([](cs::Continuation &m) {
        m.native.wizards->admission.resource[1] = 12u * 256u; // Fireball(6) + Skeleton(11) ready, Redcap(14) not
      });
      const auto midPrefix = mnm::command_session::buildNativeCampaignFeaturePrefix(
          live.continuation(), p.native, 1u, {1u}, 0);
      require(midPrefix[14 + 1] == 8 && midPrefix[14 + 5] == 10 &&
                  midPrefix[14 + 11] == 5 && midPrefix[14 + 2] == 0,
              "mana=12 enables Skeleton+Fireball weights while excluding Redcap(14)");

      // Verify Brain.dat Kind 9 responds directly to Camulos's real spell weights & mana
      // without needing layer-prior smoothing.
      const auto camPos = cont.world.creatures[1].ai.position;
      live.mutate([](cs::Continuation &m) {
        m.native.wizards->admission.resource[1] = 0u;
      });
      const auto s9Empty = mnm::command_session::scoreNativeCampaignTask(
          live.continuation(), p.native, 9u, 1u, {1u}, camPos, {14, 0, 0, 0}, 100);
      live.mutate([](cs::Continuation &m) {
        m.native.wizards->admission.resource[1] = 45u * 256u;
      });
      const auto s9Full = mnm::command_session::scoreNativeCampaignTask(
          live.continuation(), p.native, 9u, 1u, {1u}, camPos, {14, 0, 0, 0}, 100);
      require(s9Empty.has_value() && s9Full.has_value() &&
                  std::fabs(*s9Empty - *s9Full) > 1e-4f && *s9Full > -0.9f,
              "Brain.dat Kind 9 responds to mana/spell readiness without prior smoothing");

      // Verify enemy fog-of-war spell observation: enemy wizard spells stay 0 until observed.
      const auto preObs = mnm::command_session::buildNativeCampaignFeaturePrefix(
          live.continuation(), p.native, 1u, {1u}, 0, {0u});
      for (std::size_t j = 0u; j < 18u; ++j)
        require(preObs[49u + j] == 0, "unobserved enemy spells stay zero in enemy prefix");
      live.mutate([](cs::Continuation &m) {
        m.native.wizards->admission.resource[0] = 50u * 256u;
        m.native.wizards->admission.spells[71].observed[1][0] = 1u;
      });
      const auto postObs = mnm::command_session::buildNativeCampaignFeaturePrefix(
          live.continuation(), p.native, 1u, {1u}, 0, {0u});
      require(postObs[49 + 5] == 10 && postObs[49 + 11] == 5,
              "observed enemy Fireball populates enemy AI_Missile=10 AI_AntiFlying=5");

      // Exact 0x0040BB33/0x0040BB57/0x0040BB97/0x0040BBBB per-creature +0x7C halving:
      // in a mixed real+illusion friendly group, only the illusion's combatValue[0..3]
      // is halved before summing (OG_DEFENCE [31] is never halved).
      {
        mnm::reconstruction::combat::OwnerPlannerActor realStats{};
        realStats.position = {1, 1, 0};
        realStats.combatValue = {100, 40, 80, 20, 60, 0};
        mnm::reconstruction::combat::OwnerTask6ResourceActor realRes{};
        realRes.mana.owner = 0;
        realRes.castingBlocked = false;

        mnm::reconstruction::combat::OwnerPlannerActor illStats{};
        illStats.position = {2, 1, 0};
        illStats.combatValue = {100, 40, 80, 20, 60, 0};
        mnm::reconstruction::combat::OwnerTask6ResourceActor illRes{};
        illRes.mana.owner = 0;
        illRes.castingBlocked = true;

        mnm::reconstruction::combat::OwnerTask6FeatureWorld world{};
        const auto mixed = mnm::reconstruction::combat::hostileTaskGroupFeaturePrefix(
            {{realStats, realRes}, {illStats, illRes}},
            {{realStats, realRes}}, {8, 8, 4}, 50, world);
        // hostileTaskFeatureIds[0..3] = {28, 29, 30, 31}:
        //   28 (OG_GENERAL_COMBAT): 100 + (100/2) = 150 (NOT (100+100)/2 = 100)
        //   29 (OG_ANTI_UNDEAD):     80 +  (80/2) = 120
        //   30 (OG_RANGED_COMBAT):   40 +  (40/2) =  60
        //   31 (OG_DEFENCE):         60 +   60    = 120 (unhalved)
        require(mixed[0] == 150 && mixed[1] == 120 && mixed[2] == 60 && mixed[3] == 120,
                "0x0040BB33..0x0040BBBB halves +0x7C combat values per creature before summing");
      }

      // Refusal control: hostileTask6FeaturePrefix still rejects empty targets.
      mnm::reconstruction::combat::OwnerPlannerActor dummyStats{};
      dummyStats.position = {1, 1, 0};
      mnm::reconstruction::combat::OwnerTask6ResourceActor dummyRes{};
      mnm::reconstruction::combat::OwnerTask6FeatureWorld dummyWorld{};
      bool rejectedEmpty = false;
      try {
        (void)mnm::reconstruction::combat::hostileTask6FeaturePrefix(
            {dummyStats, dummyRes}, {}, {8, 8, 4}, 50, dummyWorld);
      } catch (const std::invalid_argument &) {
        rejectedEmpty = true;
      }
      require(rejectedEmpty, "hostileTask6FeaturePrefix still rejects empty targets");
    }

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
    req.enablePe32DualOwnerBrain = false;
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
    req.enablePe32DualOwnerBrain = false;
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
  req.enablePe32DualOwnerBrain = false;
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
      // Exact Chaos.exe 0x0045b70a: Invisibility (85) admits moving actors (behavior == 2).
      c.world.creatures[1].ai.behavior = 2u;
      // Native personality-biased Brain-1 mode (!originalRules); under Chaos.exe
      // originalRules, 0x0040edb0 personality bias applies only to Brain-0 tasks 6..14.
      c.native.wizards->economy.originalRules = false;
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
                             bool injureGuard, bool placeNearEnemy,
                             bool origRules = true) {
    auto live = createLive(profile, 19u);
    live.mutate([&](cs::Continuation &c) {
      auto &ws = *c.native.wizards;
      ws.economy.originalRules = origRules;
      auto &sb = ws.controllers[1].spellbook;
      sb.occupyPowerPoint = occ;
      sb.collectMana = mana;
      sb.collectFood = food;
      sb.scout = scout;
      sb.retreat = retreat;
      sb.protectWizard = 0;
      sb.evadeDetection = 0;

      // Isolate strategic guard task selection from wizard summon casts.
      ws.admission.resource[1] = 0u;

      // Clear existing strategic state and place equidistant PoP, Mana Shard, and Food item.
      ws.strategic.orders.clear();
      ws.strategic.powerPoints.clear();
      ws.strategic.items.clear();
      ws.strategic.kind8Installs = ws.strategic.kind9Installs =
          ws.strategic.kind11Installs = ws.strategic.kind12Installs = 0;

      const auto gPos = c.world.creatures[3].ai.position; // AI guard (owner 1)
      const auto dims = c.world.dimensions;
      // Place equidistant (Chebyshev 5), ground-reachable PoP, Mana Shard, and Food on the
      // same side of CFsec01's terrain cliff as gPos so personality weight differentiation
      // isn't confounded by regional A* unreachability across the west cliff.
      const cs::model::Cell popCell{std::clamp(gPos.x + 5, 1, dims.x - 2), gPos.y, gPos.z};
      const cs::model::Cell manaCell{std::clamp(gPos.x + 5, 1, dims.x - 2),
                                     std::clamp(gPos.y - 2, 1, dims.y - 2), gPos.z};
      const cs::model::Cell foodCell{std::clamp(gPos.x + 5, 1, dims.x - 2),
                                     std::clamp(gPos.y + 2, 1, dims.y - 2), gPos.z};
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

  // Mana-hoarder (occupy=30, collectMana=180):
  //   - Outside originalRules, guard (slot 3) chooses Kind 9 Mana Shard over PoP.
  //   - Under originalRules (Chaos.exe Kind 9 CollectItem), non-food Mana Sprites
  //     are wizard-only (slot 1), never assigned to combat guards (slot 3).
  const auto manaArm = runStrategicArm(30, 180, 0, 0, 100, false, false, false);
  const bool guardChoseKind9 = std::any_of(
      manaArm.orders.begin(), manaArm.orders.end(), [](const auto &ord) {
        return ord.kind == 9u &&
               std::find(ord.members.begin(), ord.members.end(), 3u) !=
                   ord.members.end();
      });
  const bool guardChoseKind8 = std::any_of(
      manaArm.orders.begin(), manaArm.orders.end(), [](const auto &ord) {
        return ord.kind == 8u &&
               std::find(ord.members.begin(), ord.members.end(), 3u) !=
                   ord.members.end();
      });
  require(manaArm.kind9Installs >= 1 && guardChoseKind9 && !guardChoseKind8,
          "CollectMana=180 OccupyPoP=30 chooses Kind 9 mana shard over PoP for guard");
  const auto manaOrigArm = runStrategicArm(30, 180, 0, 0, 100, false, false, true);
  const bool guardOrigKind9 = std::any_of(
      manaOrigArm.orders.begin(), manaOrigArm.orders.end(), [](const auto &ord) {
        return ord.kind == 9u &&
               std::find(ord.members.begin(), ord.members.end(), 3u) !=
                   ord.members.end();
      });
  require(!guardOrigKind9,
          "Under originalRules, combat guard must not take wizard-only Kind 9 mana shard");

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
  req.enablePe32DualOwnerBrain = false;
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
    req.enablePe32DualOwnerBrain = false;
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
      // Place enemy guard right next to player wizard with synced finePosition, occupancy, & clear LOS for Thor's Hammer.
      auto &enemyGuard = c.world.creatures.at(3);
      cs::NativeCreatureGeometry geom(c, profInit.native);
      geom.reserve(enemyGuard, enemyGuard.ai.position, false);
      enemyGuard.ai.position = {std::clamp(wizPos.x + 2, 1, c.world.dimensions.x - 2),
                                wizPos.y, wizPos.z};
      enemyGuard.finePosition = {enemyGuard.ai.position.x * 32,
                                 enemyGuard.ai.position.y * 32,
                                 enemyGuard.ai.position.z * 16};
      enemyGuard.ai.visible[0] = 30;
      geom.snap(enemyGuard, enemyGuard.ai.position);
      geom.reserve(enemyGuard, enemyGuard.ai.position, true);
      if (!c.native.cells.empty() && c.world.dimensions.x > 0 && c.world.dimensions.y > 0) {
        for (int tx = std::min(wizPos.x, enemyGuard.ai.position.x);
             tx <= std::max(wizPos.x, enemyGuard.ai.position.x); ++tx) {
          for (int tz = wizPos.z; tz <= std::min(wizPos.z + 2, c.world.dimensions.z - 1); ++tz) {
            const std::size_t idx =
                (std::size_t(tz) * std::size_t(c.world.dimensions.y) + std::size_t(wizPos.y)) *
                    std::size_t(c.world.dimensions.x) +
                std::size_t(tx);
            if (idx < c.native.cells.size())
              c.native.cells[idx].kind = 0u;
          }
        }
        ++c.native.cellEpoch;
      }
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
    // Exact Chaos.exe 0x00466f40: Thor's Hammer spawns EffectType 0x39 (57) projectile
    // with OBJECT[10].Data3 (10) and speed 20; advance a few ticks for flight + impact.
    bool sawHammerEffect39 = false;
    if (live.continuation().native.wizards) {
      for (const auto &ef : live.continuation().native.wizards->effects) {
        if (ef.active && ef.extended && ef.extended->hopsRemaining == 0x39u)
          sawHammerEffect39 = true;
      }
    }
    require(sawHammerEffect39,
            "Thor's Hammer (object 10) must spawn EffectType 0x39 (57) projectile");
    for (int t = 0; t < 12; ++t) {
      (void)live.step();
      if (live.continuation().world.creatures.at(3).ai.health < enemyHpBefore)
        break;
    }
    const auto &after = live.continuation();
    require(after.world.creatures.at(0).specialVision > 0u,
            "Cloak of Invisibility (object 8) granted live invisibility");
    require(after.maintenance.at(0).status81d > 0u,
            "Gauntlet of Might (object 7) granted live melee boost");
    require(after.maintenance.at(0).status778 > 0u,
            "Seven League Boots (object 26) granted live speed boost");
    require(after.world.creatures.at(3).ai.health < enemyHpBefore,
            "Thor's Hammer (object 10) ET 0x39 projectile dealt live magic damage to nearby enemy");
  }
}

void testPe32SpeciesProfileScoringInStrategicAi(const std::filesystem::path &installRoot) {
  RealmBattleRequest req;
  req.enablePe32DualOwnerBrain = false;
  req.realm = "Celtic/Forest";
  req.section = "CFsec01";
  // Brownie(1), Griffin(4, flier), Unicorn(7, high MR + strong anti-undead),
  // Skeleton(11, undead), Bat(15, flier AI_Adjustment=0.8), Troll(21, heavy tank).
  req.summonRoster = {1u, 4u, 7u, 11u, 15u, 21u};
  req.initialGuards = {{1u, 0u}, {21u, 0u}, {1u, 1u}, {21u, 1u}};
  req.poolCapacity = 16;
  req.startingMana = 200;
  req.humanPlayer = true;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = true;
  req.difficulty = 3u; // Wizard difficulty: AIRandomness == 0 (deterministic optimal choice)

  const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));

  // 1. Verify spells.cfg AI_Adjustment decoded accurately onto Profile::spellCfg.
  require(profile.spellCfg[15].loaded &&
              std::fabs(profile.spellCfg[15].aiAdjustment - 0.8) < 1e-6,
          "SPELL_15 Bat AI_Adjustment must decode as 0.8");
  require(profile.spellCfg[11].loaded &&
              std::fabs(profile.spellCfg[11].aiAdjustment - 1.0) < 1e-6,
          "SPELL_11 Skeleton AI_Adjustment must decode as 1.0");
  require(profile.spellCfg[54].loaded &&
              profile.spellCfg[54].aiAdjustment > 1.0,
          "SPELL_54 Subversion AI_Adjustment must decode > 1.0");

  // 2. Kind-15 Summon (0x0044256f GAP-512B-32): common rank-0 enemy Brownie (slot 2)
  //    does NOT trigger the King-only -0.25 mirror penalty (cheap Brownie wins on cost),
  //    whereas promoting slot 2 to King (rank == 2) triggers -0.25 and flips choice to Unicorn (7).
  {
    auto live = createLive(profile, 91u);
    live.mutate([](cs::Continuation &c) {
      auto &ctrl = c.native.wizards->controllers[1];
      ctrl.learned.fill(false);
      ctrl.learned[1] = true;  // Brownie
      ctrl.learned[7] = true;  // Unicorn
      c.native.wizards->admission.resource[1] = 200u * 256u;
      c.world.creatures[2].ai.visible[1] = 30;
      c.world.creatures[2].ai.target = 1;
      c.world.creatures[2].ai.behavior = 3;
      c.world.creatures[2].ai.engaged = 1;
    });
    const auto planCommon = selectFullWizardTacticalPlan(
        live.continuation(), profile, live.continuation().native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; });
    require(planCommon.has_value() && planCommon->spell == 1u,
            "0x0044256f: common rank-0 enemy Brownie must NOT trigger King -0.25 mirror penalty");

    live.mutate([&](cs::Continuation &c) {
      require(grantPe32TrapPromotion(c, profile, {2u, c.generations[2]},
                                     mnm::game::Pe32TrapPromotion::King),
              "promote enemy Brownie(2) to King");
    });
    require(pe32CreatureRank(live.continuation(), profile,
                             {2u, live.continuation().generations[2]}) == 2u,
            "enemy Brownie(2) must be rank 2 (King)");
    const auto planKing = selectFullWizardTacticalPlan(
        live.continuation(), profile, live.continuation().native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; });
    require(planKing.has_value() && planKing->spell == 7u,
            "0x0044256f: visible enemy King Brownie must trigger -0.25 mirror penalty -> Unicorn(7)");
  }

  // 3. Observed hostile Gooey Blob(33) + Tangle Vine(35) (+18 OG_NFLIERS, center=1, spread=1)
  //    penalize ground creatures (Troll 21) relative to fliers (Griffin 4), whereas observed
  //    Earthbind(44) (-18 OG_NFLIERS) rewards ground creatures relative to fliers.
  {
    auto scoreSpecies = [&](unsigned speciesId, bool observeGooeyAndVine, bool observeEarthbind) {
      auto live = createLive(profile, 92u);
      live.mutate([&](cs::Continuation &c) {
        auto &ctrl = c.native.wizards->controllers[1];
        ctrl.learned.fill(false);
        ctrl.learned[speciesId] = true;
        c.native.wizards->admission.resource[1] = 200u * 256u;
        if (observeGooeyAndVine) {
          c.native.wizards->admission.spells[33].observed[1][0] = 1u;
          c.native.wizards->admission.spells[35].observed[1][0] = 1u;
        }
        if (observeEarthbind) {
          c.native.wizards->admission.spells[44].observed[1][0] = 1u;
        }
      });
      const auto &cont = live.continuation();
      const auto plan = selectFullWizardTacticalPlan(
          cont, profile, cont.native.wizards->controllers[1],
          [](unsigned, unsigned, unsigned) { return 0; },
          [](unsigned, unsigned) { return true; });
      require(plan.has_value() && plan->spell == speciesId, "Expected species summon plan");
      return plan->score;
    };
    const float griffinAntiGround = scoreSpecies(4u, true, false);
    const float trollAntiGround = scoreSpecies(21u, true, false);
    const float griffinAntiAir = scoreSpecies(4u, false, true);
    const float trollAntiAir = scoreSpecies(21u, false, true);
    require(trollAntiAir > trollAntiGround &&
                (griffinAntiGround - trollAntiGround) > (griffinAntiAir - trollAntiAir),
            "Observed Gooey Blob+Tangle Vine must shift preference toward flier vs Earthbind");
  }

  // 4. Kind-27 Subversion (spell 54): picks stronger enemy Troll (slot 3) over earlier Brownie (slot 2).
  {
    auto live = createLive(profile, 93u);
    live.mutate([](cs::Continuation &c) {
      auto &ctrl = c.native.wizards->controllers[1];
      ctrl.learned.fill(false);
      ctrl.learned[54] = true; // Subversion only
      c.native.wizards->admission.resource[1] = 200u * 256u;
      const auto w1 = c.world.creatures[1].ai.position;
      // Place both enemy Brownie (slot 2) and enemy Troll (slot 3) equidistant and visible.
      c.world.creatures[2].ai.position = {std::clamp(w1.x + 3, 1, c.world.dimensions.x - 2), w1.y, w1.z};
      c.world.creatures[2].ai.visible[1] = 30;
      c.world.creatures[3].ai.position = {std::clamp(w1.x - 3, 1, c.world.dimensions.x - 2), w1.y, w1.z};
      c.world.creatures[3].ai.visible[1] = 30;
    });
    const auto &cont = live.continuation();
    require(cont.world.creatures[2].ai.type == 1u && cont.world.creatures[3].ai.type == 21u,
            "fixture slots 2=Brownie, 3=Troll");
    const auto plan = selectFullWizardTacticalPlan(
        cont, profile, cont.native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; });
    require(plan.has_value() && plan->spell == 54u && plan->target == 3u,
            "Kind-27 Subversion must select stronger enemy Troll(3) over earlier Brownie(2)");
  }

  // 5. Kind-57 Illusion (spell 86, 0x004618f0 GAP-512B-51):
  //    - Permits wizard clones while < 2 allied wizard illusions exist (0x00461b80).
  //    - Excludes wizards once 2 allied wizard illusions exist, cloning stronger Troll(5) over Brownie(4).
  //    - Clones visible hostile creatures when stronger than allies (0x0046198e).
  //    - Rejects when used + 2 >= controlLimit (0x00461979).
  {
    auto live = createLive(profile, 94u);
    live.mutate([](cs::Continuation &c) {
      auto &ctrl = c.native.wizards->controllers[1];
      ctrl.learned.fill(false);
      ctrl.learned[86] = true; // Illusion only
      ctrl.spellbook.controlLimit = 10u;
      c.native.wizards->admission.resource[1] = 200u * 256u;
      const auto w1 = c.world.creatures[1].ai.position;
      c.world.creatures[2].ai.visible[1] = 30;
      c.world.creatures[4].ai.position = {std::clamp(w1.x + 2, 1, c.world.dimensions.x - 2), w1.y, w1.z};
      c.world.creatures[5].ai.position = {std::clamp(w1.x - 2, 1, c.world.dimensions.x - 2), w1.y, w1.z};
    });
    const auto &cont = live.continuation();
    require(cont.world.creatures[4].ai.type == 1u && cont.world.creatures[5].ai.type == 21u,
            "fixture slots 4=friendly Brownie, 5=friendly Troll");
    // With 0 wizard illusions, wizard 1 (slot 1) is an admissible target (decoy wizard).
    const auto planWithWiz = selectFullWizardTacticalPlan(
        cont, profile, cont.native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; });
    require(planWithWiz.has_value() && planWithWiz->spell == 86u,
            "Kind-57 Illusion must admit casting when < 2 wizard illusions exist and used + 2 < limit");

    // Add 2 allied wizard illusions (slots 6 and 7) -> wizard cap reached (0x00461b80),
    // so Illusion must exclude wizards and clone stronger friendly Troll(5) over Brownie(4).
    cs::Continuation cIll = cont;
    for (unsigned slot : {6u, 7u}) {
      auto &ill = cIll.world.creatures.at(slot);
      ill = cIll.world.creatures[1];
      ill.ai.slot = slot;
      ill.ai.active = true;
      ill.ai.health = 100u;
      ill.block7c = 1u;
    }
    const auto planNoWiz = selectFullWizardTacticalPlan(
        cIll, profile, cIll.native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; });
    require(planNoWiz.has_value() && planNoWiz->spell == 86u && planNoWiz->target == 5u,
            "Kind-57 Illusion with >= 2 wizard illusions must clone stronger friendly Troll(5) over Brownie(4)");

    // With friendly Troll(5) inactive and hostile Troll(3) visible in range, Illusion clones enemy Troll(3).
    {
      const auto w1 = cIll.world.creatures[1].ai.position;
      cIll.world.creatures[5].ai.active = false;
      cIll.world.creatures[3].ai.visible[1] = 30;
      cIll.world.creatures[3].ai.position = {std::clamp(w1.x - 2, 1, cIll.world.dimensions.x - 2), w1.y, w1.z};
    }
    const auto planEnemy = selectFullWizardTacticalPlan(
        cIll, profile, cIll.native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; });
    require(planEnemy.has_value() && planEnemy->spell == 86u && planEnemy->target == 3u,
            "Kind-57 Illusion (0x0046198e) must be able to clone stronger visible hostile Troll(3)");

    // Capacity headroom guard (0x00461979): used + 2 >= controlLimit rejects Illusion.
    cIll.native.wizards->controllers[1].spellbook.controlLimit = 3u;
    const auto planCapBlocked = selectFullWizardTacticalPlan(
        cIll, profile, cIll.native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; });
    require(!planCapBlocked.has_value(),
            "Kind-57 Illusion (0x00461979) must reject when used + 2 >= controlLimit");
  }
}

void testBossDefensiveCastingAndExponentialTaskReplacement(
    const std::filesystem::path &installRoot) {
  // 1. Verify exact PE32 exponential + travel duration curves (non-constant across RNG draws).
  {
    auto rng = cs::model::seedRandom(12345u);
    std::vector<unsigned> d8, d12, d14;
    for (int i = 0; i < 12; ++i) {
      d8.push_back(campaignStrategicTaskDuration(8u, 30, rng));
      d12.push_back(campaignStrategicTaskDuration(12u, 30, rng));
      d14.push_back(campaignStrategicTaskDuration(14u, 30, rng));
    }
    require(*std::min_element(d8.begin(), d8.end()) >= 400u,
            "Kind 8 duration floor is max(travel, 400)");
    require(*std::min_element(d12.begin(), d12.end()) >= 30u &&
                *std::min_element(d12.begin(), d12.end()) < 400u,
            "Kind 12 retreat uses shorter exponential(20) + travel curve");
    require(*std::min_element(d14.begin(), d14.end()) >= 630u,
            "Kind 14 guard duration floor is travel + 600");
    require(*std::min_element(d8.begin(), d8.end()) !=
                *std::max_element(d8.begin(), d8.end()),
            "Kind 8 exponential duration varies across RNG draws (not fixed timer)");
  }

  // 2. Verify rushed boss defensive Iron Skin (Odysseus), PE32 Teleport gate (Mordred),
  //    and brain1 spell task pacing (Gurgurant does not dump mana in 2-3 tick bursts).
  {
    RealmBattleRequest req;
    req.enablePe32DualOwnerBrain = false;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = allCreatureSpecies();
    req.initialGuards = {{10, 0}, {10, 1}};
    req.poolCapacity = 16;
    req.startingMana = 260;
    req.humanPlayer = true;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.playerWizardPath = "Wizards/_startMEDIEVAL.wzd";
    req.enemyWizardPath = "Wizards/Medieval91.wzd"; // Mordred: Cure 41, Teleport 55, Invis 85, Fireball 71
    req.useAuthenticEnemySpellbook = true;

    const Profile p = decodeInputs(loadRealmBattleInputs(installRoot, req));
    auto live = createLive(p, 41u);
    live.mutate([](cs::Continuation &c) {
      const auto mPos = c.world.creatures[1].ai.position;
      c.world.creatures[1].ai.health = (c.world.creatures[1].ai.maximumHealth * 40u) / 100u;
      c.world.creatures[2].ai.position = {
          std::clamp(mPos.x + 2, 1, c.world.dimensions.x - 2), mPos.y, mPos.z};
      c.world.creatures[2].ai.visible[1] = 30;
      c.native.wizards->admission.resource[1] = 260u * 256u;
    });
    // Stationary wounded Mordred at 40% HP chooses Cure (41), NOT blind Teleport (55).
    const auto planStationary = selectFullWizardTacticalPlan(
        live.continuation(), p, live.continuation().native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; });
    require(planStationary.has_value() && planStationary->spell == 41u,
            "Stationary wounded Mordred heals with Cure (41) instead of blind Teleport");

    // Under native tactical personality mode (!originalRules), retreating Mordred
    // (behavior == 2, distance > 4) at 75% HP selects Teleport (55) to destination;
    // under authentic originalRules (0x004511a0), Teleport (55) is admitted when
    // moving (dist > 4) and rejected when stationary without synthetic tpPref bias.
    live.mutate([](cs::Continuation &c) {
      c.native.wizards->economy.originalRules = false;
      auto &m = c.world.creatures[1];
      m.ai.health = (m.ai.maximumHealth * 75u) / 100u;
      m.ai.behavior = 2;
      m.destination = {std::clamp(m.ai.position.x + 7, 1, c.world.dimensions.x - 2),
                       m.ai.position.y, m.ai.position.z};
    });
    const auto planRetreating = selectFullWizardTacticalPlan(
        live.continuation(), p, live.continuation().native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; });
    if (!planRetreating.has_value() || planRetreating->spell != 55u) {
      throw std::runtime_error(
          "Retreating Mordred (behavior == 2, dist > 4) selects PE32 Teleport (55) (got spell=" +
          std::to_string(planRetreating ? int(planRetreating->spell) : -1) +
          " score=" + std::to_string(planRetreating ? planRetreating->score : -9.0f) + ")");
    }
    live.mutate([](cs::Continuation &c) {
      c.native.wizards->economy.originalRules = true;
      auto &ctrl = c.native.wizards->controllers[1];
      ctrl.learned.fill(false);
      ctrl.learned[55u] = true;
      c.world.creatures[2].ai.target = 1;
    });
    const auto planOrigTp = selectFullWizardTacticalPlan(
        live.continuation(), p, live.continuation().native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; });
    require(planOrigTp.has_value() && planOrigTp->spell == 55u,
            "0x004511a0: moving Mordred under originalRules admits Teleport (55)");
    live.mutate([](cs::Continuation &c) {
      c.world.creatures[1].ai.behavior = 0u;
    });
    const auto planOrigStatTp = selectFullWizardTacticalPlan(
        live.continuation(), p, live.continuation().native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; });
    require(!planOrigStatTp.has_value(),
            "0x004511a0: stationary Mordred under originalRules rejects Teleport (55)");
  }

  // 3. Verify mid-task strategic order replacement via replaceOwnerTask (passive low-score
  //    Kind 11 Scout replaced immediately when commander is rushed -> Kind 14 Guard Wizard).
  {
    RealmBattleRequest req;
    req.enablePe32DualOwnerBrain = false;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = {10, 11};
    req.initialGuards = {{10, 0}, {10, 1}};
    req.poolCapacity = 12;
    req.startingMana = 150;
    req.humanPlayer = true;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;

    const Profile p = decodeInputs(loadRealmBattleInputs(installRoot, req));
    auto live = createLive(p, 47u);
    live.mutate([](cs::Continuation &c) {
      auto &ws = *c.native.wizards;
      ws.strategic.orders.clear();
      ws.strategic.kind14Installs = 0;
      const auto wPos = c.world.creatures[1].ai.position;
      // Place hostile player guard right next to enemy wizard (visible to owner 1).
      auto &pGuard = c.world.creatures[2];
      pGuard.ai.position = {std::clamp(wPos.x + 2, 1, c.world.dimensions.x - 2), wPos.y, wPos.z};
      pGuard.ai.visible[1] = 30;
      // Pre-install a long low-score Kind 11 Scout order on AI guard's ownerSource.
      unsigned srcId = 3u;
      if (c.native.ownerSources) {
        for (const auto &row : c.native.ownerSources->planners) {
          if (row.planner && row.planner->owner == 1u && !row.planner->members.empty()) {
            srcId = row.source;
            break;
          }
        }
      }
      cs::NativeStrategicOrder passiveScout;
      passiveScout.source = srcId;
      passiveScout.owner = 1u;
      passiveScout.kind = 11u;
      passiveScout.serial = 1u;
      passiveScout.started = ws.tick;
      passiveScout.expires = ws.tick + 500u;
      passiveScout.destination = {2, 2, wPos.z};
      passiveScout.members = {3u};
      passiveScout.score = -0.75f; // realistic Brain.dat Kind 11 Scout score
      ws.strategic.orders.push_back(passiveScout);
      ws.controllers[1].spellbook.protectWizard = 150;
    });
    for (int t = 0; t < 5; ++t)
      (void)live.step();
    require(live.continuation().native.wizards->strategic.kind14Installs >= 1u,
            "replaceOwnerTask replaces passive long Kind 11 Scout with urgent Kind 14 GuardWizard");
  }
}

void testKind7AndBrain1SpellAimers(const std::filesystem::path &installRoot) {
  // 1. Task Kind 7 Cautious Attack (Medieval152.wzd has CautiousAttack = 100 + Brain.dat 72-dim model).
  {
    RealmBattleRequest req;
    req.enablePe32DualOwnerBrain = false;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = {1u, 10u, 11u, 21u};
    req.initialGuards = {{10u, 0u}, {21u, 1u}, {11u, 1u}};
    req.poolCapacity = 12;
    req.startingMana = 150;
    req.humanPlayer = true;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.enemyWizardPath = "Wizards/Medieval152.wzd";
    req.difficulty = 3u;

    const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));
    // Shipped Brain.dat provides {6(72), 8(73), 9(71), 11(71), 12(71), 13(73), 14(73)};
    // Kind 7 shares the exact 72-feature schema of Kind 6 (falls back to key 6 when key 7 is absent).
    require(profile.native.brainModels.count(6u) == 1u &&
                profile.native.brainModels.at(6u).dimension == 72u,
            "Brain.dat must provide 72-dim model for Kind 6/7 hostile evaluation");
    require(profile.initial.native.wizards->controllers[1].spellbook.cautiousAttack == 100,
            "Medieval152.wzd must decode CautiousAttack = 100");

    auto live = createLive(profile, 95u);
    live.mutate([](cs::Continuation &c) {
      auto &sb = c.native.wizards->controllers[1].spellbook;
      sb.occupyPowerPoint = 0;
      sb.collectMana = 0;
      sb.collectFood = 0;
      sb.scout = 0;
      sb.protectWizard = 0;
      sb.cautiousAttack = 150;
      c.native.wizards->controllers[1].learned.fill(false);
      // Place hostile cluster on the same ground-connected plateau as enemy guards
      // (single-section CFsec01 has a height-2 cliff choke separating west x<=14 from east x>=17).
      const auto w1 = c.world.creatures[1].ai.position;
      const int maxX = std::max(4, c.world.dimensions.x - 4);
      c.world.creatures[0].ai.position = {std::clamp(w1.x + 5, 2, maxX), w1.y, w1.z};
      c.world.creatures[2].ai.position = {std::clamp(w1.x + 6, 2, maxX), w1.y, w1.z};
      c.world.creatures[0].ai.visible[1] = 30;
      c.world.creatures[2].ai.visible[1] = 30;
    });

    const auto k7Score = mnm::command_session::scoreNativeCampaignTask(
        live.continuation(), profile.native, 7u, 1u, {3u, 4u},
        live.continuation().world.creatures[2].ai.position,
        {2, 20, 0, 0, 0}, 150, {2u});
    require(k7Score.has_value() && std::isfinite(*k7Score),
            "Brain.dat Kind 7 scoring must produce a finite value");

    for (int t = 0; t < 16; ++t)
      (void)live.step();
    require(live.continuation().native.wizards->strategic.kind7Installs > 0u,
            "Strategic AI must install and execute Task Kind 7 Cautious Attack");
  }

  // 2. Brain1 spell aimers: Sloth(68) cone direction (0x00412630) & Totem(69/70) cluster centroid (0x00413940).
  {
    RealmBattleRequest req;
    req.enablePe32DualOwnerBrain = false;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = {1u, 10u, 21u};
    req.initialGuards = {{1u, 0u}, {10u, 0u}, {21u, 0u}, {1u, 1u}, {21u, 1u}};
    req.poolCapacity = 14;
    req.startingMana = 200;
    req.humanPlayer = true;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.difficulty = 3u;

    const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));

    // A. Sloth(68) picks the direction containing 2 aligned unslowed enemies over 1 isolated enemy,
    //    and skips enemies already slowed (status77c > 0).
    {
      auto live = createLive(profile, 96u);
      live.mutate([](cs::Continuation &c) {
        auto &ctrl = c.native.wizards->controllers[1];
        ctrl.learned.fill(false);
        ctrl.learned[68] = true; // Sloth only
        c.native.wizards->admission.resource[1] = 200u * 256u;
        const auto w1 = c.world.creatures[1].ai.position;
        const int maxX = std::max(4, c.world.dimensions.x - 4);
        const int maxY = std::max(4, c.world.dimensions.y - 4);
        c.world.creatures[5].ai.position = {1, 1, w1.z};
        c.world.creatures[6].ai.position = {1, 2, w1.z};
        for (auto &cell : c.native.cells) {
          if (cell.occupant == 6u || cell.occupant == 7u)
            cell.occupant = 0xffffu;
        }
        c.world.creatures[0].ai.visible[1] = 0;
        // Place isolated enemy south of w1 (outside east +-60 deg cone, on open plateau).
        c.world.creatures[2].ai.position = {w1.x, std::clamp(w1.y + 3, 2, maxY), w1.z};
        c.world.creatures[2].ai.visible[1] = 30;
        c.world.creatures[3].ai.position = {std::clamp(w1.x + 3, 2, maxX), w1.y, w1.z};
        c.world.creatures[3].ai.visible[1] = 30;
        c.world.creatures[4].ai.position = {std::clamp(w1.x + 5, 2, maxX), w1.y, w1.z};
        c.world.creatures[4].ai.visible[1] = 30;
      });
      const auto &cont = live.continuation();
      const auto plan = selectFullWizardTacticalPlan(
          cont, profile, cont.native.wizards->controllers[1],
          [](unsigned, unsigned, unsigned) { return 0; },
          [](unsigned, unsigned) { return true; });
      require(plan.has_value() && plan->spell == 68u &&
                  (plan->target == 3u || plan->target == 4u),
              "0x00412630 Sloth cone must prefer the 2-enemy east cluster over isolated west enemy");

      live.mutate([](cs::Continuation &c) {
        c.maintenance[3].status77c = 100u;
        c.maintenance[4].status77c = 100u;
      });
      const auto plan2 = selectFullWizardTacticalPlan(
          live.continuation(), profile, live.continuation().native.wizards->controllers[1],
          [](unsigned, unsigned, unsigned) { return 0; },
          [](unsigned, unsigned) { return true; });
      require(plan2.has_value() && plan2->spell == 68u && plan2->target == 2u,
              "0x00412630 Sloth cone must skip already-slowed enemies and target slot 2");
    }

    // B. Totem of Life(69) places at the clustered centroid of hurt allies rather than wizard cell.
    {
      auto live = createLive(profile, 97u);
      live.mutate([](cs::Continuation &c) {
        auto &ctrl = c.native.wizards->controllers[1];
        ctrl.learned.fill(false);
        ctrl.learned[69] = true; // Totem of Life only
        c.native.wizards->admission.resource[1] = 200u * 256u;
        const auto w1 = c.world.creatures[1].ai.position;
        const int maxX = std::max(4, c.world.dimensions.x - 4);
        // Place the 2 wounded allies on clear open tiles (2 tiles apart with
        // unobstructed 4-tile headroom so 0x00413940 -> 0x004f4ba0 merges them).
        c.world.creatures[5].ai.position = {std::clamp(w1.x - 4, 2, maxX), w1.y, w1.z};
        c.world.creatures[5].ai.health = std::max(1u, c.world.creatures[5].ai.maximumHealth / 3u);
        c.world.creatures[6].ai.position = {std::clamp(w1.x - 2, 2, maxX), w1.y, w1.z};
        c.world.creatures[6].ai.health = std::max(1u, c.world.creatures[6].ai.maximumHealth / 3u);
      });
      const auto &cont = live.continuation();
      const auto w1 = cont.world.creatures[1].ai.position;
      const auto expectedCentroidX =
          (cont.world.creatures[5].ai.position.x + cont.world.creatures[6].ai.position.x) / 2;
      const auto plan = selectFullWizardTacticalPlan(
          cont, profile, cont.native.wizards->controllers[1],
          [](unsigned, unsigned, unsigned) { return 0; },
          [](unsigned, unsigned) { return true; });
      require(plan.has_value() && plan->spell == 69u &&
                  std::abs(plan->aim.x - expectedCentroidX) <= 1 &&
                  plan->aim.x != w1.x,
              "0x00413940/0x00412fc0 Totem of Life must aim at wounded ally cluster centroid");
    }

    // C. Guardian(70) places at the 2-enemy cluster centroid rather than isolated enemy.
    {
      auto live = createLive(profile, 98u);
      live.mutate([](cs::Continuation &c) {
        auto &ctrl = c.native.wizards->controllers[1];
        ctrl.learned.fill(false);
        ctrl.learned[70] = true; // Guardian only
        c.native.wizards->admission.resource[1] = 200u * 256u;
        const auto w1 = c.world.creatures[1].ai.position;
        const int maxX = std::max(4, c.world.dimensions.x - 4);
        c.world.creatures[0].ai.visible[1] = 0;
        c.world.creatures[2].ai.position = {std::clamp(w1.x + 6, 2, maxX), w1.y, w1.z};
        c.world.creatures[2].ai.visible[1] = 30;
        c.world.creatures[3].ai.position = {std::clamp(w1.x - 4, 2, maxX), w1.y, w1.z};
        c.world.creatures[3].ai.visible[1] = 30;
        c.world.creatures[4].ai.position = {std::clamp(w1.x - 2, 2, maxX), w1.y, w1.z};
        c.world.creatures[4].ai.visible[1] = 30;
      });
      const auto &cont = live.continuation();
      const auto w1 = cont.world.creatures[1].ai.position;
      const auto expectedX =
          (cont.world.creatures[3].ai.position.x + cont.world.creatures[4].ai.position.x) / 2;
      const auto plan = selectFullWizardTacticalPlan(
          cont, profile, cont.native.wizards->controllers[1],
          [](unsigned, unsigned, unsigned) { return 0; },
          [](unsigned, unsigned) { return true; });
      require(plan.has_value() && plan->spell == 70u &&
                  std::abs(plan->aim.x - expectedX) <= 2 && plan->aim.x < w1.x,
              "0x00413940/0x00412fc0 Guardian must place at the 2-enemy cluster centroid");
    }
  }
}

void testRegionalAStarTaskProbes(const std::filesystem::path &installRoot) {
  RealmBattleRequest req;
  req.enablePe32DualOwnerBrain = false;
  req.realm = "Celtic/Forest";
  req.section = "CFsec01";
  req.summonRoster = {10, 15}; // Redcap (ground) + Bat (flier)
  req.initialGuards = {{10, 0}, {10, 1}};
  req.poolCapacity = 12;
  req.startingMana = 150;
  req.humanPlayer = true;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = true;

  const Profile p = decodeInputs(loadRealmBattleInputs(installRoot, req));
  auto live = createLive(p, 53u);

  auto makeConn = [](int dest, int cost, bool groundOk, bool airOk) {
    cs::model::RegionConnection conn;
    conn.destination = dest;
    conn.cost = cost;
    if (groundOk) {
      conn.clearance[0] = 8;
      conn.clearance[1] = 8;
      conn.clearance[2] = 8;
    }
    if (airOk) {
      conn.clearance[3] = 8;
      conn.clearance[4] = 8;
      conn.clearance[5] = 8;
    }
    return conn;
  };

  // Build synthetic Labyrinth/Styx regional graph sorted by position.x:
  //   0: (4, 4, 2)   -- start
  //   1: (4, 16, 2)  -- safe detour corner 1
  //   2: (10, 4, 2)  -- short dangerous bridge (dangerBase = 40)
  //   3: (10, 10, 2) -- island across Styx river (air-only connection from 0!)
  //   4: (16, 4, 2)  -- goal across wall (straight-line = 12 tiles, detour = 36 tiles)
  //   5: (16, 16, 2) -- safe detour corner 2
  cs::Continuation c = live.continuation();
  c.native.regions.clear();
  c.native.regions.resize(6);
  c.native.regions[0].position = {4, 4, 2};
  c.native.regions[1].position = {4, 16, 2};
  c.native.regions[2].position = {10, 4, 2};
  c.native.regions[2].dangerBase = 40;
  c.native.regions[3].position = {10, 10, 2};
  c.native.regions[4].position = {16, 4, 2};
  c.native.regions[5].position = {16, 16, 2};

  // Safe U-shaped detour: 0 <-> 1 <-> 5 <-> 4 (cost 120 per hop = 360 total)
  c.native.regions[0].connections[0] = makeConn(1, 120, true, true);
  c.native.regions[1].connections[0] = makeConn(0, 120, true, true);
  c.native.regions[1].connections[1] = makeConn(5, 120, true, true);
  c.native.regions[5].connections[0] = makeConn(1, 120, true, true);
  c.native.regions[5].connections[1] = makeConn(4, 120, true, true);
  c.native.regions[4].connections[0] = makeConn(5, 120, true, true);

  // Air-only river crossing: 0 <-> 3 (ground blocked, air admitted)
  c.native.regions[0].connections[1] = makeConn(3, 80, false, true);
  c.native.regions[3].connections[0] = makeConn(0, 80, false, true);

  auto &guard = c.world.creatures[3];
  guard.ai.position = {4, 4, 2};
  guard.region = 0;
  guard.flag104 = 0; // ground unit

  // 1. Multi-hop maze detour: A* reflects 3-hop detour (cost 360) instead of 12-tile straight line.
  {
    const auto m = cs::probeNativeCampaignTailMetrics(
        c, p.native, 1u, {3u}, {16, 4, 2}, false, 200);
    const int directCost = cs::model::regionHeuristic({4, 4, 2}, {16, 4, 2}, c.world.dimensions);
    const int directTravel = cs::model::ownerTaskTravelTime(directCost, 720);
    require(m.usedRegionalProbe && m.reachable,
            "U-shaped maze destination reached via multi-hop regional A*");
    require(m.travel > directTravel * 2,
            "Multi-hop regional A* travel exceeds straight-line Chebyshev estimate");
  }

  // 2. Water/river barrier: ground unit cannot reach air-only island, while flyer CAN.
  {
    const auto groundIsland = cs::probeNativeCampaignTailMetrics(
        c, p.native, 1u, {3u}, {10, 10, 2}, false, 200);
    require(!groundIsland.reachable,
            "Ground unit proves air-only island across water barrier unreachable");

    guard.flag104 = 1; // flying
    const auto flyerIsland = cs::probeNativeCampaignTailMetrics(
        c, p.native, 1u, {3u}, {10, 10, 2}, false, 200);
    require(flyerIsland.usedRegionalProbe && flyerIsland.reachable,
            "Flying unit crosses air-only regional edge cleanly");
    guard.flag104 = 0;
  }

  // 3. Danger-weighted A* (Kind 12 Retreat / wizard route):
  //    Add short high-danger bridge 0 <-> 2 <-> 4 (cost 60+60=120, danger=40).
  //    dangerPenalty=false takes short dangerous bridge; dangerPenalty=true detours safely!
  c.native.regions[0].connections[2] = makeConn(2, 60, true, true);
  c.native.regions[2].connections[0] = makeConn(0, 60, true, true);
  c.native.regions[2].connections[1] = makeConn(4, 60, true, true);
  c.native.regions[4].connections[1] = makeConn(2, 60, true, true);
  {
    const auto fastProbe = cs::probeNativeCampaignTailMetrics(
        c, p.native, 1u, {3u}, {16, 4, 2}, false, 200);
    const auto safeProbe = cs::probeNativeCampaignTailMetrics(
        c, p.native, 1u, {3u}, {16, 4, 2}, true, 200);
    require(fastProbe.usedRegionalProbe && safeProbe.usedRegionalProbe,
            "Both unweighted and danger-weighted probes reach goal");
    require(fastProbe.destDanger >= 40 && safeProbe.destDanger == 0,
            "Danger-weighted A* detours around high-danger region 2");
    require(safeProbe.travel > fastProbe.travel,
            "Safe detour has higher travel cost than short dangerous bridge");
  }

  // 4. Air-only forest canopy/treetop node hovering right beside a ground target
  //    (mirrors CFsec01 .nod canopy nodes with clearance[0..2]==0): ground probe must
  //    prefer the nearby ground-admitted region (within XY <= 5) instead of falsely
  //    declaring the ground destination unreachable.
  c.native.regions.resize(7);
  c.native.regions[6].position = {17, 4, 6};
  c.native.regions[6].connections[0] = makeConn(4, 20, false, true);
  {
    const auto canopyNearGround = cs::probeNativeCampaignTailMetrics(
        c, p.native, 1u, {3u}, {17, 4, 2}, false, 200);
    require(canopyNearGround.usedRegionalProbe && canopyNearGround.reachable,
            "Ground probe skips air-only canopy node and snaps to nearby ground region");
  }
}

void testPe32FullSpellbookAiEvaluators(const std::filesystem::path &installRoot) {
  RealmBattleRequest req;
  req.enablePe32DualOwnerBrain = false;
  req.realm = "Celtic/Forest";
  req.section = "CFsec01";
  req.summonRoster = {1u, 4u, 21u}; // Brownie(1), Griffin(4 flier), Troll(21 tank)
  req.initialGuards = {{1u, 0u}, {4u, 0u}, {4u, 0u}, {21u, 1u}, {1u, 1u}};
  req.poolCapacity = 14;
  req.startingMana = 200;
  req.humanPlayer = true;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = true;
  req.difficulty = 3u; // Deterministic optimal selection (AIRandomness == 0)

  const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));

  // 1. Lucifer's Farewell (79): refuses sacrificing healthy Troll(slot 5) against single
  //    weak Brownie(slot 2) (net <= 0), while firing on weak Brownie(slot 6) next to enemy cluster.
  {
    auto live = createLive(profile, 101u);
    live.mutate([](cs::Continuation &c) {
      auto &ctrl = c.native.wizards->controllers[1];
      ctrl.learned.fill(false);
      ctrl.learned[79] = true;
      c.native.wizards->admission.resource[1] = 200u * 256u;
      const auto w1 = c.world.creatures[1].ai.position;
      const int maxX = std::max(4, c.world.dimensions.x - 4);
      // Put enemies 0,3,4 far/hidden; only weak enemy Brownie(slot 2, 20 HP) next to healthy ally Troll(slot 5).
      c.world.creatures[0].ai.visible[1] = 0;
      c.world.creatures[3].ai.visible[1] = 0;
      c.world.creatures[4].ai.visible[1] = 0;
      c.world.creatures[6].ai.position = {1, 1, w1.z};
      c.world.creatures[5].ai.position = {std::clamp(w1.x + 3, 2, maxX), w1.y, w1.z};
      c.world.creatures[5].ai.health = c.world.creatures[5].ai.maximumHealth;
      c.world.creatures[2].ai.position = {std::clamp(w1.x + 4, 2, maxX), w1.y, w1.z};
      c.world.creatures[2].ai.health = 20u;
      c.world.creatures[2].ai.visible[1] = 30;
    });
    const auto badTrade = selectFullWizardTacticalPlan(
        live.continuation(), profile, live.continuation().native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; });
    require(!badTrade.has_value(),
            "Lucifer's Farewell must refuse negative net-damage trade (healthy Troll vs 20-HP Brownie)");

    // Now place low-HP ally Brownie(slot 6, 15 HP) next to 2 healthy enemies (slots 3 & 4).
    live.mutate([](cs::Continuation &c) {
      const auto w1 = c.world.creatures[1].ai.position;
      const int maxX = std::max(4, c.world.dimensions.x - 4);
      c.world.creatures[5].ai.position = {1, 1, w1.z};
      c.world.creatures[6].ai.position = {std::clamp(w1.x + 3, 2, maxX), w1.y, w1.z};
      c.world.creatures[6].ai.health = 15u;
      c.world.creatures[3].ai.position = {std::clamp(w1.x + 4, 2, maxX), w1.y, w1.z};
      c.world.creatures[3].ai.visible[1] = 30;
      c.world.creatures[4].ai.position = {std::clamp(w1.x + 4, 2, maxX), w1.y + 1, w1.z};
      c.world.creatures[4].ai.visible[1] = 30;
    });
    const auto goodTrade = selectFullWizardTacticalPlan(
        live.continuation(), profile, live.continuation().native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; });
    require(goodTrade.has_value() && goodTrade->spell == 79u && goodTrade->target == 6u,
            "Lucifer's Farewell must fire on 15-HP Brownie surrounded by healthy enemy cluster");
  }

  // 2. Earthbind (44): prefers high-altitude Griffin(slot 4, z=8) over identical low Griffin(slot 3, z=2).
  {
    auto live = createLive(profile, 102u);
    live.mutate([](cs::Continuation &c) {
      auto &ctrl = c.native.wizards->controllers[1];
      ctrl.learned.fill(false);
      ctrl.learned[44] = true;
      c.native.wizards->admission.resource[1] = 200u * 256u;
      const auto w1 = c.world.creatures[1].ai.position;
      const int maxX = std::max(4, c.world.dimensions.x - 4);
      c.world.creatures[0].ai.visible[1] = 0;
      c.world.creatures[2].ai.visible[1] = 0;
      c.world.creatures[3].ai.position = {std::clamp(w1.x + 4, 2, maxX), w1.y, 2};
      c.world.creatures[3].ai.visible[1] = 30;
      c.world.creatures[3].flag104 = 1u;
      c.world.creatures[4].ai.position = {std::clamp(w1.x - 4, 2, maxX), w1.y, 8};
      c.world.creatures[4].ai.visible[1] = 30;
      c.world.creatures[4].flag104 = 1u;
    });
    const auto plan = selectFullWizardTacticalPlan(
        live.continuation(), profile, live.continuation().native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; });
    require(plan.has_value() && plan->spell == 44u && plan->target == 4u,
            "Earthbind must prefer high-altitude Griffin(slot 4) due to PE32 drop-damage factor");
  }

  // 3. Lightning (72): prioritizes killable enemy wizard (slot 0) over closer Brownie (slot 2).
  {
    auto live = createLive(profile, 103u);
    live.mutate([](cs::Continuation &c) {
      auto &ctrl = c.native.wizards->controllers[1];
      ctrl.learned.fill(false);
      ctrl.learned[72] = true;
      c.native.wizards->admission.resource[1] = 200u * 256u;
      const auto w1 = c.world.creatures[1].ai.position;
      const int maxX = std::max(4, c.world.dimensions.x - 4);
      c.world.creatures[3].ai.visible[1] = 0;
      c.world.creatures[4].ai.visible[1] = 0;
      c.world.creatures[2].ai.position = {std::clamp(w1.x + 2, 2, maxX), w1.y, w1.z};
      c.world.creatures[2].ai.visible[1] = 30;
      c.world.creatures[0].ai.position = {std::clamp(w1.x + 5, 2, maxX), w1.y, w1.z};
      c.world.creatures[0].ai.health = 40u;
      c.world.creatures[0].ai.visible[1] = 30;
      // Ensure open sky above both synthetic placements on CFsec01 (0x00522610).
      const auto dims = c.world.dimensions;
      for (unsigned sid : {0u, 2u}) {
        const auto &cr = c.world.creatures[sid];
        for (int z = cr.ai.position.z + int(std::max(1u, cr.height)); z < dims.z; ++z) {
          const std::size_t idx =
              (std::size_t(z) * std::size_t(dims.y) + std::size_t(cr.ai.position.y)) *
                  std::size_t(dims.x) +
              std::size_t(cr.ai.position.x);
          if (idx < c.native.cells.size()) {
            c.native.cells[idx].kind = 0u;
            c.native.cells[idx].occupant = 0xffffu;
          }
        }
      }
    });
    const auto plan = selectFullWizardTacticalPlan(
        live.continuation(), profile, live.continuation().native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; });
    require(plan.has_value() && plan->spell == 72u && plan->target == 0u,
            "Lightning must prioritize killable enemy wizard(slot 0) via exact PE32 instant-1.0 rule");
  }

  // 4. Disenchant (43): skips unbuffed enemies and targets Iron-Skinned enemy (slot 3).
  {
    auto live = createLive(profile, 104u);
    live.mutate([](cs::Continuation &c) {
      auto &ctrl = c.native.wizards->controllers[1];
      ctrl.learned.fill(false);
      ctrl.learned[43] = true;
      c.native.wizards->admission.resource[1] = 200u * 256u;
      const auto w1 = c.world.creatures[1].ai.position;
      const int maxX = std::max(4, c.world.dimensions.x - 4);
      const int maxY = std::max(4, c.world.dimensions.y - 4);
      c.world.creatures[0].ai.visible[1] = 0;
      c.world.creatures[4].ai.visible[1] = 0;
      c.world.creatures[2].ai.position = {std::clamp(w1.x + 3, 2, maxX), w1.y, w1.z};
      c.world.creatures[2].ai.visible[1] = 30;
      c.world.creatures[3].ai.position = {w1.x, std::clamp(w1.y + 3, 2, maxY), w1.z};
      c.world.creatures[3].ai.visible[1] = 30;
    });
    const auto unbuffed = selectFullWizardTacticalPlan(
        live.continuation(), profile, live.continuation().native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; });
    require(!unbuffed.has_value(),
            "Disenchant must skip when no hostile buffs/illusions/effects exist");
    live.mutate([](cs::Continuation &c) {
      c.execution[3].mitigation90 = 50u;
      c.maintenance[3].timer94 = 200u;
    });
    const auto buffed = selectFullWizardTacticalPlan(
        live.continuation(), profile, live.continuation().native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; });
    require(buffed.has_value() && buffed->spell == 43u && buffed->target == 3u,
            "Disenchant must target buffed enemy(slot 3) with positive PE32 status benefit");
  }
}

void testUnifiedBrain0SchedulerAndDynamicSplitMerge(
    const std::filesystem::path &installRoot) {
  // 1. Unified ownerSources serial binding, execution, CMD1 roundtrip, and
  //    dynamic mid-battle MERGE (s.merges >= 1) across two nearby same-owner guards.
  {
    RealmBattleRequest req;
    req.enablePe32DualOwnerBrain = false;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = {10u, 11u, 21u};
    req.initialGuards = {{10u, 0u}, {10u, 1u}, {10u, 1u}};
    req.poolCapacity = 12;
    req.startingMana = 150;
    req.humanPlayer = true;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.enemyWizardPath = "Wizards/Medieval152.wzd";
    req.difficulty = 3u;

    const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));
    auto live = createLive(profile, 101u);
    live.mutate([](cs::Continuation &c) {
      auto &ws = *c.native.wizards;
      auto &sb = ws.controllers[1].spellbook;
      sb.occupyPowerPoint = 0;
      sb.collectMana = 0;
      sb.collectFood = 0;
      sb.scout = 0;
      sb.protectWizard = 0;
      sb.aggressiveAttack = 100;
      sb.cautiousAttack = 150;
      ws.controllers[1].learned.fill(false);
      ws.strategic.powerPoints.clear();
      ws.strategic.items.clear();
      // Place hostile cluster on the same reachable east plateau as enemy guards 3 & 4.
      const auto w1 = c.world.creatures[1].ai.position;
      const int maxX = std::max(4, c.world.dimensions.x - 4);
      c.world.creatures[0].ai.position = {std::clamp(w1.x + 6, 2, maxX), w1.y, w1.z};
      c.world.creatures[2].ai.position = {std::clamp(w1.x + 7, 2, maxX), w1.y, w1.z};
      c.world.creatures[0].ai.visible[1] = 30;
      c.world.creatures[2].ai.visible[1] = 30;
    });

    bool sawUnifiedBoundStrategic = false;
    bool sawMergedSquad = false;
    for (int t = 0; t < 24; ++t) {
      (void)live.step();
      const auto &c = live.continuation();
      require(c.native.ownerSources.has_value(), "ownerSources active in strategic battle");
      cs::validateNativeOwnerSources(c);
      const auto &os = *c.native.ownerSources;
      for (const auto &ord : c.native.wizards->strategic.orders) {
        if (ord.source >= 0x8000u || ord.complete)
          continue;
        bool matchedPlanner = false;
        for (const auto &row : os.planners) {
          if (row.planner && row.source == ord.source &&
              row.planner->activeSerial == ord.serial &&
              row.planner->grouped && row.planner->grouped->fallbackActive) {
            matchedPlanner = true;
            break;
          }
        }
        require(matchedPlanner,
                "Unified brain0 strategic order must bind to ownerSources activeSerial");
        sawUnifiedBoundStrategic = true;
      }
      if (os.merges >= 1u) {
        for (const auto &row : os.planners) {
          if (row.planner && row.planner->owner == 1u &&
              row.planner->members.size() >= 2u) {
            sawMergedSquad = true;
            break;
          }
        }
      }
    }
    const auto &finalCont = live.continuation();
    require(sawUnifiedBoundStrategic,
            "Unified brain0 scheduler must bind Kind 7-14 strategic tasks onto ownerSources");
    require(finalCont.native.ownerSources->merges >= 1u && sawMergedSquad,
            "Unified brain0 advanceOwnerSourceDecision must dynamically merge nearby squads");
    require(finalCont.native.ownerSources->executions >= 1u,
            "Unified brain0 driver must execute installed strategic/hostile tasks");
    const auto encoded = cs::encode(finalCont);
    require(cs::encode(cs::decode(encoded)) == encoded,
            "Unified brain0 continuation must roundtrip cleanly through CMD1 codec");
  }

  // 2. Dynamic mid-battle SPLIT (s.splits >= 1): a merged 2-member squad with one
  //    member stationed on a PoP and a second objective nearby splits via
  //    advanceOwnerSourceDecision (stage 4) so the detached member replans independently.
  {
    RealmBattleRequest req;
    req.enablePe32DualOwnerBrain = false;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = {10u, 11u};
    req.initialGuards = {{10u, 0u}, {10u, 1u}, {11u, 1u}};
    req.poolCapacity = 12;
    req.startingMana = 150;
    req.humanPlayer = true;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.difficulty = 3u;

    const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));
    auto live = createLive(profile, 102u);
    live.mutate([](cs::Continuation &c) {
      auto &ws = *c.native.wizards;
      auto &os = *c.native.ownerSources;
      ws.controllers[1].learned.fill(false);
      auto &sb = ws.controllers[1].spellbook;
      sb.occupyPowerPoint = 150;
      sb.collectMana = 120;
      sb.aggressiveAttack = 100;
      // Merge enemy guards 3 & 4 into a single 2-member source root.
      std::vector<unsigned> roots;
      for (const auto &row : os.planners) {
        if (row.planner && row.planner->owner == 1u)
          roots.push_back(row.source);
      }
      require(roots.size() >= 2u, "Expected two enemy guard roots for split test");
      cs::mergeNativeOwnerSources(c, roots[0], roots[1]);
      // Place PoP #1 directly under guard 3 and PoP #2 reachable 5 tiles east.
      const auto g3Pos = c.world.creatures[3].ai.position;
      const auto dims = c.world.dimensions;
      ws.strategic.orders.clear();
      ws.strategic.powerPoints.clear();
      ws.strategic.items.clear();
      ws.strategic.powerPoints.push_back(g3Pos);
      ws.strategic.powerPoints.push_back(
          {std::clamp(g3Pos.x + 5, 1, dims.x - 2), g3Pos.y, g3Pos.z});
      // Keep enemies far away so squad focuses on PoP split.
      c.world.creatures[0].ai.position = {2, 2, g3Pos.z};
      c.world.creatures[2].ai.position = {3, 2, g3Pos.z};
    });

    for (int t = 0; t < 20; ++t) {
      (void)live.step();
      cs::validateNativeOwnerSources(live.continuation());
    }
    const auto &c = live.continuation();
    require(c.native.ownerSources->splits >= 1u,
            "Unified brain0 scheduler must dynamically split a 2-member squad across PoP objectives");
    unsigned owner1Roots = 0u;
    for (const auto &row : c.native.ownerSources->planners) {
      if (row.planner && row.planner->owner == 1u && !row.planner->members.empty())
        ++owner1Roots;
    }
    require(owner1Roots >= 2u,
            "After dynamic split, detached member must remain an independent source root");
    const auto encoded = cs::encode(c);
    require(cs::encode(cs::decode(encoded)) == encoded,
            "Post-split unified brain0 state must roundtrip cleanly through CMD1 codec");
  }

  // 3. PoP-holder merge protection: a guard stationed on a PoP with active Kind 8
  //    must NOT be absorbed into a neighbor's merge proposal.
  {
    RealmBattleRequest req;
    req.enablePe32DualOwnerBrain = false;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = {10u};
    req.initialGuards = {{10u, 0u}, {10u, 1u}, {10u, 1u}};
    req.poolCapacity = 12;
    req.startingMana = 150;
    req.humanPlayer = true;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.difficulty = 3u;

    const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));
    auto live = createLive(profile, 103u);
    cs::model::Cell popPos{};
    live.mutate([&](cs::Continuation &c) {
      auto &ws = *c.native.wizards;
      ws.controllers[1].learned.fill(false);
      auto &sb = ws.controllers[1].spellbook;
      sb.occupyPowerPoint = 150;
      sb.aggressiveAttack = 100;
      popPos = c.world.creatures[3].ai.position;
      ws.strategic.orders.clear();
      ws.strategic.powerPoints.clear();
      ws.strategic.powerPoints.push_back(popPos);
      // Place visible enemies on same plateau so guard 4 wants to fight/merge.
      const auto w1 = c.world.creatures[1].ai.position;
      const int maxX = std::max(4, c.world.dimensions.x - 4);
      c.world.creatures[0].ai.position = {std::clamp(w1.x + 6, 2, maxX), w1.y, w1.z};
      c.world.creatures[2].ai.position = {std::clamp(w1.x + 7, 2, maxX), w1.y, w1.z};
      c.world.creatures[0].ai.visible[1] = 30;
      c.world.creatures[2].ai.visible[1] = 30;
    });
    for (int t = 0; t < 16; ++t) {
      (void)live.step();
      cs::validateNativeOwnerSources(live.continuation());
    }
    const auto &c = live.continuation();
    require(c.native.ownerSources->merges == 0u,
            "PoP-stationed guard must not be absorbed into another guard's merge");
    require(c.world.creatures[3].ai.position == popPos,
            "PoP-stationed guard must remain stationed on its Place of Power");
  }
}

void testStandaloneKind10EvadeDetection(
    const std::filesystem::path &installRoot) {
  RealmBattleRequest req;
  req.enablePe32DualOwnerBrain = false;
  req.realm = "Celtic/Forest";
  req.section = "CFsec01";
  req.summonRoster = {10u};
  req.initialGuards = {{10u, 0u}, {10u, 1u}};
  req.poolCapacity = 12;
  req.startingMana = 150;
  req.humanPlayer = true;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = true;
  req.difficulty = 3u;

  const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));

  // 1. Brain.dat Kind 10 scoring (fallback to 71-dim model key 12) + PE32 0x438828 duration.
  {
    auto live = createLive(profile, 110u);
    const auto &c = live.continuation();
    const auto wPos = c.world.creatures[1].ai.position;
    const auto s0 = cs::scoreNativeCampaignTask(
        c, profile.native, 10u, 1u, {1u}, wPos, {40, 0, 0, 0}, 0);
    const auto s160 = cs::scoreNativeCampaignTask(
        c, profile.native, 10u, 1u, {1u}, wPos, {40, 0, 0, 0}, 160);
    require(s0.has_value() && s160.has_value() && std::isfinite(*s160),
            "Brain.dat Kind 10 EvadeDetection scoring must produce a finite value");
    require(*s160 > *s0,
            "Kind 10 EvadeDetection score must increase with EvadeDetection weight");
    auto rng = c.native.wizards->random;
    const unsigned dur = campaignStrategicTaskDuration(10u, 80, rng);
    require(dur >= 180u,
            "PE32 0x438828 Kind 10 duration must be >= travel + 100");
  }

  // 2. Full-health (100% HP) evasive wizard (EvadeDetection=160, Retreat=0) installs
  //    standalone Kind 10 EvadeDetection (never Kind 12 Retreat!) toward a
  //    concealed LOS-broken destination when spotted by a hostile enemy.
  {
    auto live = createLive(profile, 111u);
    live.mutate([](cs::Continuation &c) {
      auto &ws = *c.native.wizards;
      ws.controllers[1].learned.fill(false);
      auto &sb = ws.controllers[1].spellbook;
      sb.evadeDetection = 160;
      sb.retreat = 0;
      sb.occupyPowerPoint = 0;
      sb.collectMana = 0;
      sb.collectFood = 0;
      sb.scout = 0;
      sb.aggressiveAttack = 0;
      sb.cautiousAttack = 0;
      sb.protectWizard = 0;
      ws.strategic.orders.clear();
      ws.strategic.powerPoints.clear();
      ws.strategic.items.clear();
      // Place hostile player wizard 5 tiles east spotting our full-health AI wizard.
      const auto w1 = c.world.creatures[1].ai.position;
      const int maxX = std::max(4, c.world.dimensions.x - 4);
      c.world.creatures[0].ai.position = {std::clamp(w1.x + 5, 2, maxX), w1.y, w1.z};
      c.world.creatures[1].ai.visible[0] = 30;
      c.world.creatures[0].ai.visible[1] = 30;
      // Keep AI wizard at 100% HP to verify Kind 10 triggers without injury.
      c.world.creatures[1].ai.health = c.world.creatures[1].ai.maximumHealth;
    });

    bool sawWizardKind10 = false;
    bool sawConcealedDest = false;
    for (int t = 0; t < 10; ++t) {
      (void)live.step();
      const auto &c = live.continuation();
      for (const auto &ord : c.native.wizards->strategic.orders) {
        if (ord.kind == 10u && ord.source == 0x8000u + 1u) {
          sawWizardKind10 = true;
          if (!cs::nativeCellObservedByOwner(c, profile.native, 0, ord.destination))
            sawConcealedDest = true;
        }
      }
    }
    const auto &c = live.continuation();
    require(sawWizardKind10 && c.native.wizards->strategic.kind10Installs >= 1u,
            "Full-health evasive wizard must install standalone Kind 10 EvadeDetection");
    require(c.native.wizards->strategic.kind12Installs == 0u,
            "EvadeDetection=160 Retreat=0 at 100% HP must not fall back to Kind 12 Retreat");
    require(sawConcealedDest,
            "Kind 10 EvadeDetection must pick a destination outside hostile LOS");
    const auto encoded = cs::encode(c);
    require(cs::encode(cs::decode(encoded)) == encoded,
            "Kind 10 EvadeDetection continuation must roundtrip cleanly through CMD1 codec");
  }

  // 3. Unified ownerSources combat squad with EvadeDetection=160, Retreat=0 binds
  //    Kind 10 onto ownerSources activeSerial; EvadeDetection=0 never installs Kind 10.
  {
    auto runSquadArm = [&](int evadeWeight) {
      auto live = createLive(profile, 112u);
      live.mutate([&](cs::Continuation &c) {
        auto &ws = *c.native.wizards;
        ws.controllers[1].learned.fill(false);
        auto &sb = ws.controllers[1].spellbook;
        sb.evadeDetection = evadeWeight;
        sb.retreat = 0;
        sb.occupyPowerPoint = 0;
        sb.collectMana = 0;
        sb.collectFood = 0;
        sb.scout = 0;
        sb.aggressiveAttack = 0;
        sb.cautiousAttack = 0;
        sb.protectWizard = 0;
        ws.strategic.orders.clear();
        ws.strategic.powerPoints.clear();
        ws.strategic.items.clear();
        const auto g3 = c.world.creatures[3].ai.position;
        const int maxX = std::max(4, c.world.dimensions.x - 4);
        c.world.creatures[2].ai.position = {std::clamp(g3.x + 5, 2, maxX), g3.y, g3.z};
        c.world.creatures[3].ai.visible[0] = 30;
        c.world.creatures[2].ai.visible[1] = 30;
      });
      bool boundKind10 = false;
      for (int t = 0; t < 12; ++t) {
        (void)live.step();
        const auto &c = live.continuation();
        cs::validateNativeOwnerSources(c);
        for (const auto &ord : c.native.wizards->strategic.orders) {
          if (ord.kind == 10u && ord.source < 0x8000u) {
            for (const auto &row : c.native.ownerSources->planners) {
              if (row.planner && row.source == ord.source &&
                  row.planner->activeSerial == ord.serial &&
                  row.planner->grouped && row.planner->grouped->fallbackActive) {
                boundKind10 = true;
              }
            }
          }
        }
      }
      return std::pair<unsigned, bool>{
          live.continuation().native.wizards->strategic.kind10Installs,
          boundKind10};
    };

    const auto [evadeInstalls, boundKind10] = runSquadArm(160);
    require(evadeInstalls >= 1u && boundKind10,
            "Spotted squad with EvadeDetection=160 must bind Kind 10 onto ownerSources");
    const auto [zeroInstalls, zeroBound] = runSquadArm(0);
    require(zeroInstalls == 0u && !zeroBound,
            "EvadeDetection=0 must never install Kind 10 EvadeDetection");
  }
}

void testUnifiedStrategicFallbackAndItemCollection(
    const std::filesystem::path &installRoot) {
  RealmBattleRequest req;
  req.enablePe32DualOwnerBrain = false;
  req.realm = "Celtic/Forest";
  req.section = "CFsec01";
  req.summonRoster = {10u};
  req.initialGuards = {{10u, 0u}, {10u, 1u}};
  req.poolCapacity = 12;
  req.startingMana = 150;
  req.humanPlayer = true;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = true;
  req.difficulty = 3u;

  const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));

  // 1. Non-ownerSources fallback (ownerSources cleared while strategic.enabled=true)
  //    must still evaluate & install Kind 8 PoP occupation via the single shared
  //    evaluateStrategicCandidatesForMembers path (retired advanceStrategicTaskFamilies).
  {
    auto fallbackLive = createLive(profile, 113u);
    fallbackLive.mutate([&](cs::Continuation &c) {
      c.native.ownerSources.reset();
      c.native.mixedSourceSplits = false;
      auto &ws = *c.native.wizards;
      ws.strategic.enabled = true;
      ws.strategic.orders.clear();
      ws.strategic.powerPoints.clear();
      ws.strategic.items.clear();
      ws.controllers[1].learned.fill(false);
      auto &sb = ws.controllers[1].spellbook;
      sb.enabled = true;
      sb.occupyPowerPoint = 180;
      sb.aggressiveAttack = 0;
      sb.cautiousAttack = 0;
      sb.scout = 0;
      sb.collectMana = 0;
      sb.collectFood = 0;
      sb.evadeDetection = 0;
      sb.retreat = 0;
      sb.protectWizard = 0;
      const auto dims = c.world.dimensions;
      const auto g3 = c.world.creatures[3].ai.position;
      const cs::model::Cell popPos{
          std::clamp(g3.x + 2, 2, std::max(2, dims.x - 3)), g3.y, g3.z};
      ws.strategic.powerPoints.push_back(popPos);
      // Keep hostile wizard and guard out of immediate sight so PoP claim dominates.
      c.world.creatures[0].ai.visible[1] = 0;
      c.world.creatures[2].ai.visible[1] = 0;
    });
    for (int t = 0; t < 8; ++t)
      (void)fallbackLive.step();
    const auto &cAfter = fallbackLive.continuation();
    require(!cAfter.native.ownerSources.has_value(),
            "Fallback test keeps ownerSources disabled");
    require(cAfter.native.wizards->strategic.kind8Installs >= 1u,
            "Non-ownerSources fallback must install Kind 8 PoP order via shared evaluator");
    const auto encoded = cs::encode(cAfter);
    require(cs::encode(cs::decode(encoded)) == encoded,
            "Fallback strategic order must roundtrip cleanly through CMD1");
  }

  // 2. strategic.enabled=false with script-deployed strategic.items must still
  //    collect touched items without installing any strategic orders.
  {
    auto itemOnlyLive = createLive(profile, 114u);
    itemOnlyLive.mutate([&](cs::Continuation &c) {
      auto &ws = *c.native.wizards;
      ws.strategic.enabled = false;
      ws.strategic.orders.clear();
      ws.strategic.items.clear();
      ws.strategic.itemsCollected = 0u;
      const auto wizPos = c.world.creatures[0].ai.position;
      ws.strategic.items.push_back(
          {wizPos, true, cs::NativeMapItemKind::manaShard, 0u, 25u});
    });
    (void)itemOnlyLive.step();
    const auto &cItem = itemOnlyLive.continuation();
    require(cItem.native.wizards->strategic.itemsCollected >= 1u,
            "Map items must still be collected when strategic.enabled=false");
    require(cItem.native.wizards->strategic.orders.empty(),
            "No strategic orders may install when strategic.enabled=false");
  }
}

void testPe32Brain1StandSearchAndOrderRestore(const std::filesystem::path &installRoot) {
  RealmBattleRequest req;
  req.enablePe32DualOwnerBrain = false;
  req.realm = "Celtic/Forest";
  req.section = "CFsec01";
  req.summonRoster = {1u, 4u, 21u};
  req.poolCapacity = 8;
  req.startingMana = 200;
  req.humanPlayer = true;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = false;
  req.playerWizardPath = "Wizards/_start.wzd";
  req.enemyWizardPath = "Wizards/Celtic11.wzd";
  req.useAuthenticEnemySpellbook = false;
  req.difficulty = 3u; // Deterministic optimal selection

  const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));

  auto relocateCreature = [](cs::Continuation &c, unsigned slot,
                             mnm::reconstruction::combat::Cell pos) {
    const auto dims = c.world.dimensions;
    auto cellIdx = [&](mnm::reconstruction::combat::Cell p) -> std::size_t {
      return (std::size_t(p.z) * std::size_t(dims.y) + std::size_t(p.y)) *
                 std::size_t(dims.x) +
             std::size_t(p.x);
    };
    auto &a = c.world.creatures.at(slot);
    const auto oldIdx = cellIdx(a.ai.position);
    if (oldIdx < c.native.cells.size() &&
        c.native.cells[oldIdx].occupant == slot + 1u) {
      c.native.cells[oldIdx].occupant = 0xffffu;
    }
    a.ai.position = pos;
    a.finePosition = {pos.x * 32, pos.y * 32, pos.z * 16};
    const auto newIdx = cellIdx(pos);
    if (newIdx < c.native.cells.size())
      c.native.cells[newIdx].occupant = static_cast<std::uint16_t>(slot + 1u);
  };

  auto findOpenTileAtDistance = [](const cs::Continuation &c, const Profile &p,
                                   const mnm::reconstruction::combat::AutonomousCreature &wiz,
                                   int minDist, int maxDist,
                                   std::optional<mnm::reconstruction::combat::Cell> avoid =
                                       std::nullopt)
      -> std::optional<mnm::reconstruction::combat::Cell> {
    cs::NativeCreatureGeometry geom(const_cast<cs::Continuation &>(c), p.native);
    const auto dims = c.world.dimensions;
    const auto w = wiz.ai.position;
    for (int d = std::max(1, (minDist * 2) / 3); d <= maxDist; ++d) {
      for (int dx = -d; dx <= d; ++dx) {
        for (int dy = -d; dy <= d; ++dy) {
          if (std::max(std::abs(dx), std::abs(dy)) != d)
            continue;
          const int nx = w.x + dx;
          const int ny = w.y + dy;
          if (nx < 2 || nx >= dims.x - 2 || ny < 2 || ny >= dims.y - 2)
            continue;
          const mnm::reconstruction::combat::Cell cand{nx, ny, w.z};
          const int octDist = mnm::reconstruction::combat::creatureDistance(
              w, cand, dims);
          if (octDist < minDist * 2 || octDist > maxDist * 2)
            continue;
          if (avoid && cand == *avoid)
            continue;
          const std::size_t idx =
              (std::size_t(cand.z) * std::size_t(dims.y) + std::size_t(cand.y)) *
                  std::size_t(dims.x) +
              std::size_t(cand.x);
          if (idx < c.native.cells.size() &&
              c.native.cells[idx].occupant != 0xffffu)
            continue;
          if (geom.legal(wiz, cand) && geom.ground(wiz, cand))
            return cand;
        }
      }
    }
    return std::nullopt;
  };

  // 1. Peek around cover: when clearShotFn reports blocked LOS from wizard's current
  //    tile, 0x0042ED60 stand-search steps onto an adjacent walkable tile with clear LOS.
  {
    auto live = createLive(profile, 201u);
    const auto enemyPos = findOpenTileAtDistance(
        live.continuation(), profile, live.continuation().world.creatures[1], 3, 5);
    require(enemyPos.has_value(), "open tile 3..5 tiles from wizard 1 found");
    live.mutate([&](cs::Continuation &c) {
      auto &ctrl = c.native.wizards->controllers[1];
      ctrl.learned.fill(false);
      ctrl.learned[71] = true; // Fireball
      c.native.wizards->admission.resource[1] = ctrl.maximumMana * 256u;
      for (unsigned i = 0; i < c.world.creatures.size(); ++i)
        if (c.world.creatures[i].ai.owner == 0)
          c.world.creatures[i].ai.visible[1] = 0;
      relocateCreature(c, 0u, *enemyPos);
      c.world.creatures[0].ai.visible[1] = 30;
    });
    const auto startPos = live.continuation().world.creatures[1].ai.position;
    const auto plan = selectFullWizardTacticalPlan(
        live.continuation(), profile, live.continuation().native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return false; });
    require(plan.has_value() && plan->spell == 71u && plan->target == 0u &&
                !(plan->stand == startPos) && plan->summonWait > 0,
            "0x0042ED60 peek-around-cover must pick an alternate Fireball stand with travel delay");
  }

  // Find an open tile that is out of spellRange from wStart, yet in range from a
  // genuinely accept_creature_move-walkable tile 1..3 steps from wStart.
  auto findReachableStandTestSetup =
      [](const cs::Continuation &c, const Profile &p,
         const mnm::reconstruction::combat::AutonomousCreature &wiz,
         int spellRange)
      -> std::pair<std::optional<mnm::reconstruction::combat::Cell>,
                   std::optional<mnm::reconstruction::combat::Cell>> {
    cs::NativeCreatureGeometry geom(const_cast<cs::Continuation &>(c), p.native);
    const auto dims = c.world.dimensions;
    const auto w = wiz.ai.position;
    // Collect cells reachable in 1..3 real accept_creature_move steps from w.
    std::vector<mnm::reconstruction::combat::Cell> reachable{w};
    for (int hop = 0; hop < 3; ++hop) {
      const std::size_t n = reachable.size();
      for (std::size_t i = 0; i < n && reachable.size() < 48u; ++i) {
        const auto cur = reachable[i];
        constexpr int kDirs[8][2] = {{0, -1}, {1, 0}, {0, 1}, {-1, 0},
                                     {1, -1}, {1, 1}, {-1, 1}, {-1, -1}};
        for (const auto &d : kDirs) {
          const int nx = cur.x + d[0], ny = cur.y + d[1];
          if (nx < 2 || nx >= dims.x - 2 || ny < 2 || ny >= dims.y - 2)
            continue;
          for (int dz : {0, 1, -1}) {
            const int nz = cur.z + dz;
            if (nz < 1 || nz >= dims.z - 1)
              continue;
            const mnm::reconstruction::combat::Cell q{nx, ny, nz};
            unsigned cat = 0u;
            if (geom.move(wiz, cur, q, cat)) {
              if (std::find(reachable.begin(), reachable.end(), q) == reachable.end())
                reachable.push_back(q);
              break;
            }
          }
        }
      }
    }
    std::optional<mnm::reconstruction::combat::Cell> enemyPos;
    std::optional<mnm::reconstruction::combat::Cell> prevDest;
    for (int y = 2; y < dims.y - 2 && !enemyPos; ++y) {
      for (int x = 2; x < dims.x - 2 && !enemyPos; ++x) {
        const mnm::reconstruction::combat::Cell cand{x, y, w.z};
        const int curOct = mnm::reconstruction::combat::creatureDistance(w, cand, dims);
        if (curOct <= spellRange * 2 || curOct > (spellRange + 3) * 2)
          continue;
        const std::size_t idx =
            (std::size_t(cand.z) * std::size_t(dims.y) + std::size_t(cand.y)) *
                std::size_t(dims.x) +
            std::size_t(cand.x);
        if (idx >= c.native.cells.size() || c.native.cells[idx].occupant != 0xffffu)
          continue;
        if (!geom.legal(wiz, cand) || !geom.ground(wiz, cand))
          continue;
        for (std::size_t i = 1; i < reachable.size(); ++i) {
          if (mnm::reconstruction::combat::creatureDistance(reachable[i], cand, dims) <=
              spellRange * 2) {
            enemyPos = cand;
            break;
          }
        }
      }
    }
    for (std::size_t i = reachable.size(); i-- > 1;) {
      if (!(reachable[i] == w) && (!enemyPos || !(reachable[i] == *enemyPos))) {
        prevDest = reachable[i];
        break;
      }
    }
    return {enemyPos, prevDest};
  };

  // 2. Step into range + live move-to-stand + cast + restoreOrder + mid-walk cold determinism.
  {
    auto live = createLive(profile, 202u);
    const int spellRange = std::max(1, live.continuation().native.wizards->spells.at(87u).range);
    const auto wStart = live.continuation().world.creatures[1].ai.position;
    const auto setup = findReachableStandTestSetup(
        live.continuation(), profile, live.continuation().world.creatures[1], spellRange);
    const auto enemyPos = setup.first;
    const auto prevDest = setup.second;
    require(enemyPos.has_value() && prevDest.has_value(),
            "open tiles found for step-into-range and prior move order");

    live.mutate([&](cs::Continuation &c) {
      auto &ctrl = c.native.wizards->controllers[1];
      ctrl.learned.fill(false);
      ctrl.learned[87] = true; // Chain Lightning (45 mana)
      ctrl.nextThink = 0u;
      // Celtic11.wzd (Camulos) has MaxMana=45, so a 45-mana Chain Lightning is
      // 100% of maxMana and legitimately loses to PE32 Kind-59 Mana Reserve under
      // originalRules; match req.startingMana=200 so 0x0042ED60 stand-search runs.
      ctrl.maximumMana = std::max(ctrl.maximumMana, 200u);
      c.native.wizards->admission.resource[1] = ctrl.maximumMana * 256u;
      for (unsigned i = 0; i < c.world.creatures.size(); ++i)
        if (c.world.creatures[i].ai.owner == 0)
          c.world.creatures[i].ai.visible[1] = 0;
      relocateCreature(c, 0u, *enemyPos);
      c.world.creatures[0].ai.visible[1] = 30;
      // Install an active move order toward prevDest on wizard 1 before brain1 thinks.
      auto &w = c.world.creatures[1];
      w.ai.behavior = 2u;
      w.destination = *prevDest;
      w.routePhase = 1u;
    });

    // Verify pure selector picks a closer stand within Chain Lightning range.
    const auto selPlan = selectFullWizardTacticalPlan(
        live.continuation(), profile, live.continuation().native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; });
    require(selPlan.has_value() && selPlan->spell == 87u && !(selPlan->stand == wStart) &&
                mnm::reconstruction::combat::creatureDistance(
                    selPlan->stand, *enemyPos, live.continuation().world.dimensions) <=
                    spellRange * 2 &&
                selPlan->summonWait > 0,
            "0x0042ED60 step-into-range must find walkable stand within Chain Lightning range");

    // Step 1 tick: WizardFrame::select installs stand-move + [standLeg, resume(prevDest)].
    live.step();
    const auto &c1 = live.continuation();
    const auto &ctrl1 = c1.native.wizards->controllers[1];
    require(ctrl1.active.has_value() && ctrl1.active->spell == 87u &&
                !(ctrl1.active->stand == wStart) && !ctrl1.active->issued,
            "live WizardFrame::select installed stand-move plan");
    require(c1.execution[1].orders.size() == 2u && c1.execution[1].queuedFlag == 0u &&
                c1.execution[1].orders.front().destination == ctrl1.active->stand &&
                c1.execution[1].orders.back().destination == *prevDest,
            "snapshotOrder queued exact non-cycling [standLeg, resume(prevDest)]");

    // Cold-resume determinism mid-walk-to-stand:
    const auto midWalkSnap = encodeSnapshot(live.exportState());
    const auto restored = decodeSnapshot(midWalkSnap);
    const auto coldProfile = decodeInputs(restored.campaign);
    auto coldLive = cs::LiveSession::fromState(restored, runtime(coldProfile));

    bool castFired = false;
    bool orderRestored = false;
    for (int t = 0; t < 160; ++t) {
      live.step();
      coldLive.step();
      const auto &cw = live.continuation();
      if (cw.native.wizards->casts > 0u)
        castFired = true;
      if (castFired &&
          ((cw.world.creatures[1].ai.behavior == 2u &&
            cw.world.creatures[1].destination == *prevDest) ||
           cw.world.creatures[1].ai.position == *prevDest)) {
        orderRestored = true;
      }
      if (castFired && orderRestored)
        break;
    }
    require(castFired, "wizard walked to stand and fired Chain Lightning");
    require(orderRestored, "prior move order toward prevDest was restored after stand cast");
    require(encodeSnapshot(live.exportState()) == encodeSnapshot(coldLive.exportState()),
            "mid-walk-to-stand cold checkpoint must remain bit-exact deterministic");
  }

  // 3. Early abort when target dies mid-walk restores prior move order cleanly.
  {
    auto live = createLive(profile, 203u);
    const int spellRange = std::max(1, live.continuation().native.wizards->spells.at(87u).range);
    const auto setup = findReachableStandTestSetup(
        live.continuation(), profile, live.continuation().world.creatures[1], spellRange);
    const auto enemyPos = setup.first;
    const auto prevDest = setup.second;
    require(enemyPos.has_value() && prevDest.has_value(),
            "open tiles found for abort-restore test");
    live.mutate([&](cs::Continuation &c) {
      auto &ctrl = c.native.wizards->controllers[1];
      ctrl.learned.fill(false);
      ctrl.learned[87] = true;
      ctrl.nextThink = 0u;
      ctrl.maximumMana = std::max(ctrl.maximumMana, 200u);
      c.native.wizards->admission.resource[1] = ctrl.maximumMana * 256u;
      for (unsigned i = 0; i < c.world.creatures.size(); ++i)
        if (c.world.creatures[i].ai.owner == 0)
          c.world.creatures[i].ai.visible[1] = 0;
      relocateCreature(c, 0u, *enemyPos);
      c.world.creatures[0].ai.visible[1] = 30;
      auto &w = c.world.creatures[1];
      w.ai.behavior = 2u;
      w.destination = *prevDest;
      w.routePhase = 1u;
    });
    live.step();
    require(live.continuation().native.wizards->controllers[1].active.has_value() &&
                live.continuation().execution[1].orders.size() == 2u,
            "stand-move active before target death");
    // Kill target before wizard reaches stand:
    live.mutate([](cs::Continuation &c) { c.world.creatures[0].ai.health = 0u; });
    live.step();
    const auto &after = live.continuation();
    require(after.native.wizards->casts == 0u &&
                after.execution[1].orders.empty() &&
                after.world.creatures[1].destination == *prevDest,
            "dead-target abort must cancel stand-move and restore prior move destination");
  }
}

void testPe32SpellObservationManaReserveAndLookahead(
    const std::filesystem::path &installRoot) {
  RealmBattleRequest req;
  req.enablePe32DualOwnerBrain = false;
  req.realm = "Celtic/Forest";
  req.section = "CFsec01";
  req.summonRoster = {4u, 21u}; // Griffin (flier) & Troll (ground)
  req.initialGuards = {{4u, 1u}};
  req.poolCapacity = 10;
  req.startingMana = 150;
  req.humanPlayer = true;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = false;
  req.playerWizardPath = "Wizards/_start.wzd";
  req.enemyWizardPath = "Wizards/Celtic11.wzd";
  req.useAuthenticEnemySpellbook = false;
  req.difficulty = 3u;

  const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));

  // 1. Live fog-of-war spell observation: player 0 casts Earthbind (44) while hidden
  //    from owner 1, targeting owner 1's Griffin -> admission.spells[44].observed[1][0]
  //    becomes 1, persists across CMD1 snapshot round-trip, and penalizes Griffin (4)
  //    in owner 1's 0x0040f1b0 species scoring!
  {
    auto live = createLive(profile, 301u);
    live.mutate([](cs::Continuation &c) {
      auto &ws = *c.native.wizards;
      ws.controllers[0].learned[44] = true;
      ws.controllers[1].learned.fill(false);
      ws.controllers[1].learned[4] = true; // Griffin only so we can measure exact score delta
      ws.controllers[1].nextThink = 9999u;
      ws.admission.resource[0] = ws.controllers[0].maximumMana * 256u;
      ws.admission.resource[1] = ws.controllers[1].maximumMana * 256u;
      ws.admission.spells[44].observed[1][0] = 0u;
      // Place owner 1's Griffin (slot 2) in player 0's range, while player 0 stays unseen by owner 1.
      const auto p0 = c.world.creatures[0].ai.position;
      c.world.creatures[2].ai.position = {p0.x + 2, p0.y, p0.z};
      c.world.creatures[2].finePosition = {(p0.x + 2) * 32, p0.y * 32, p0.z * 16};
      c.world.creatures[2].ai.visible[0] = 30;
      c.world.creatures[0].ai.visible[1] = 0;
    });

    const auto beforePlan = selectFullWizardTacticalPlan(
        live.continuation(), profile, live.continuation().native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; });
    require(beforePlan.has_value() && beforePlan->spell == 4u,
            "AI wizard 1 baseline Griffin summon plan available");

    // Player 0 casts Earthbind (44) on AI owner 1's Griffin (slot 2):
    CreatureIntent cast;
    cast.actor = {0u, live.continuation().generations[0]};
    cast.kind = CreatureOrderKind::cast;
    cast.spell = 44u;
    cast.target = Handle{2u, live.continuation().generations[2]};
    live.command(cast);
    for (int t = 0; t < 12; ++t)
      live.step();

    require(live.continuation().native.wizards->admission.spells[44].observed[1][0] == 1u,
            "Casting Earthbind on owner 1's Griffin must mark observed[1][0]=1 even from fog");

    // Verify CMD1 persistence of observed[1][0]:
    const auto snap = encodeSnapshot(live.exportState());
    const auto restored = decodeSnapshot(snap);
    const auto coldProf = decodeInputs(restored.campaign);
    auto coldLive = cs::LiveSession::fromState(restored, runtime(coldProf));
    require(coldLive.continuation().native.wizards->admission.spells[44].observed[1][0] == 1u,
            "admission.spells[44].observed[1][0] must persist across CMD1 round-trip");

    // Re-score Griffin summon for AI wizard 1 with observed[1][0]==1 vs ==0:
    live.mutate([](cs::Continuation &c) {
      c.native.wizards->admission.resource[1] =
          c.native.wizards->controllers[1].maximumMana * 256u;
    });
    const auto afterObserved = selectFullWizardTacticalPlan(
        live.continuation(), profile, live.continuation().native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; });
    require(afterObserved.has_value() && afterObserved->spell == 4u &&
                afterObserved->score < beforePlan->score,
            "Observing hostile Earthbind (44) must lower Griffin summon score via 0x0040f1b0 -18 counter");
  }

  // 2. Mana-wait lookahead (0 < wait <= 45 feeds -SC_MANA_DELAY and summonWait; > 45 refused).
  {
    auto live = createLive(profile, 302u);
    live.mutate([](cs::Continuation &c) {
      auto &ws = *c.native.wizards;
      ws.controllers[1].learned.fill(false);
      ws.controllers[1].learned[72] = true; // Lightning
      ws.admission.resource[1] = ws.controllers[1].maximumMana * 256u;
      const auto w1 = c.world.creatures[1].ai.position;
      c.world.creatures[0].ai.position = {w1.x + 3, w1.y, w1.z};
      c.world.creatures[0].ai.visible[1] = 30;
    });
    const auto instantPlan = selectFullWizardTacticalPlan(
        live.continuation(), profile, live.continuation().native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; });
    const auto soonPlan = selectFullWizardTacticalPlan(
        live.continuation(), profile, live.continuation().native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 20; },
        [](unsigned, unsigned) { return true; });
    const auto tooFarPlan = selectFullWizardTacticalPlan(
        live.continuation(), profile, live.continuation().native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 100; },
        [](unsigned, unsigned) { return true; });
    require(instantPlan.has_value() && soonPlan.has_value() &&
                soonPlan->spell == 72u && soonPlan->summonWait == 20 &&
                instantPlan->score >= soonPlan->score,
            "Mana-wait lookahead must admit near-ready spell (wait=20) with summonWait=20");
    require(!tooFarPlan.has_value(),
            "Mana-wait lookahead must refuse spell requiring > 45 wait ticks");
  }

  // 3. Kind 59 Mana Reserve baseline suppresses low-value casts when unpressured at very
  //    low mana, while permitting urgent casts when pressured or in emergency self-Cure.
  {
    auto live = createLive(profile, 303u);
    live.mutate([](cs::Continuation &c) {
      auto &ws = *c.native.wizards;
      ws.controllers[1].learned.fill(false);
      ws.controllers[1].learned[77] = true; // Magic Mist (low-utility vs distant lone enemy)
      ws.controllers[1].maximumMana = 100u;
      ws.admission.resource[1] = 5u * 256u; // 5% mana -> reserveScore ~ +0.375 when unpressured
      c.world.creatures[1].inventory.fill({});
      const auto w1 = c.world.creatures[1].ai.position;
      const int maxX = std::max(4, c.world.dimensions.x - 4);
      // Place non-wizard enemy (slot 2 flipped to owner 0) at distance 8 (unpressured:
      // > 6 tiles, still in Magic Mist range; 0x00410860 Magic Mist excludes wizards).
      c.world.creatures[0].ai.visible[1] = 0;
      c.world.creatures[2].ai.owner = 0;
      c.world.creatures[2].ai.position = {std::clamp(w1.x + 8, 2, maxX), w1.y, w1.z};
      c.world.creatures[2].ai.visible[1] = 30;
    });
    const auto conserved = selectFullWizardTacticalPlan(
        live.continuation(), profile, live.continuation().native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; });
    require(!conserved.has_value(),
            "Kind 59 Mana Reserve must suppress low-value cast at 5% unpressured mana");

    // Moving enemy adjacent (pressured: -0.7 reserve drop) unlocks casting immediately:
    live.mutate([](cs::Continuation &c) {
      const auto w1 = c.world.creatures[1].ai.position;
      c.world.creatures[2].ai.position = {w1.x + 2, w1.y, w1.z};
    });
    const auto pressuredPlan = selectFullWizardTacticalPlan(
        live.continuation(), profile, live.continuation().native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; });
    require(pressuredPlan.has_value() && pressuredPlan->spell == 77u,
            "Kind 59 Mana Reserve pressure penalty (-0.7) must allow combat cast when pressured");
  }
}

void testUnifiedWizardBrain1AndDefensiveMovement(
    const std::filesystem::path &installRoot) {
  RealmBattleRequest req;
  req.enablePe32DualOwnerBrain = false;
  req.realm = "Celtic/Forest";
  req.section = "CFsec01";
  req.summonRoster = {10u};
  req.initialGuards = {{10u, 0u}, {10u, 1u}};
  req.poolCapacity = 12;
  req.startingMana = 150;
  req.humanPlayer = true;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = true;
  req.difficulty = 3u;

  const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));

  // 1. Stand-walk protection: while walking to an unissued brain1 casting stand
  //    (v.active && !v.active->issued && pos != p.stand), a non-emergency wizard
  //    defensive order (Kind 10 / 12) must pause instead of stomping destination.
  {
    auto live = createLive(profile, 120u);
    cs::model::Cell standDest{};
    live.mutate([&](cs::Continuation &c) {
      auto &ws = *c.native.wizards;
      auto &w1 = c.world.creatures[1];
      const auto dims = c.world.dimensions;
      standDest = {std::clamp(w1.ai.position.x + 2, 2, std::max(2, dims.x - 3)),
                   w1.ai.position.y, w1.ai.position.z};
      const cs::model::Cell evadeDest{
          std::clamp(w1.ai.position.x - 4, 2, std::max(2, dims.x - 3)),
          w1.ai.position.y, w1.ai.position.z};
      ws.controllers[1].learned.fill(false);
      ws.controllers[1].learned[41u] = true;
      auto &sb = ws.controllers[1].spellbook;
      sb.evadeDetection = 160;
      sb.retreat = 0;
      ws.strategic.orders.clear();
      ws.strategic.powerPoints.clear();
      ws.strategic.items.clear();

      // Seed an active unissued walk-to-stand brain1 plan on wizard 1 (walking to standDest).
      cs::NativeWizardPlan plan;
      plan.spell = 41u;
      plan.target = 1u;
      plan.stand = standDest;
      plan.aim = standDest;
      plan.serial = c.native.ownerSources->nextSerial++;
      ++ws.nextSerial;
      plan.started = ws.tick;
      plan.expires = ws.tick + 40u;
      plan.score = 0.90f;
      plan.issued = false;
      ws.controllers[1].active = plan;
      w1.ai.behavior = 2u;
      w1.destination = standDest;
      w1.routePhase = 1u;

      // Also seed a non-emergency Kind 10 wizard defensive order in opposite direction.
      cs::NativeStrategicOrder ord;
      ord.source = 0x8000u + 1u;
      ord.owner = 1u;
      ord.kind = 10u;
      ord.serial = 0x80000011u;
      ord.started = ws.tick;
      ord.expires = ws.tick + 50u;
      ord.targetIndex = 0u;
      ord.destination = evadeDest;
      ord.members = {1u};
      ord.score = 0.60f;
      ws.strategic.orders.push_back(ord);

      const int maxX = std::max(4, dims.x - 4);
      c.world.creatures[0].ai.position = {std::clamp(w1.ai.position.x + 7, 2, maxX),
                                          w1.ai.position.y, w1.ai.position.z};
      c.world.creatures[1].ai.visible[0] = 30;
    });

    (void)live.step();
    const auto &c1 = live.continuation();
    const auto &w1 = c1.world.creatures[1];
    require(w1.destination == standDest || w1.ai.position == standDest,
            "Non-emergency wizard defense must pause while walking to brain1 stand");
  }

  // 2. Emergency Kind 13 AoE hazard override: dropping a hostile Fire hazard onto
  //    a wizard walking to an unissued brain1 stand immediately aborts the stand
  //    walk and installs emergency Kind 13 Hazard Escape.
  {
    auto live = createLive(profile, 121u);
    live.mutate([&](cs::Continuation &c) {
      auto &ws = *c.native.wizards;
      auto &w1 = c.world.creatures[1];
      const auto dims = c.world.dimensions;
      const cs::model::Cell standDest{
          std::clamp(w1.ai.position.x + 3, 2, std::max(2, dims.x - 3)),
          w1.ai.position.y, w1.ai.position.z};
      ws.strategic.orders.clear();
      ws.strategic.powerPoints.clear();
      ws.strategic.items.clear();
      ws.controllers[1].learned[71u] = true;

      cs::NativeWizardPlan plan;
      plan.spell = 71u;
      plan.target = 0u;
      plan.stand = standDest;
      plan.aim = c.world.creatures[0].ai.position;
      plan.serial = c.native.ownerSources->nextSerial++;
      ++ws.nextSerial;
      plan.started = ws.tick;
      plan.expires = ws.tick + 40u;
      plan.score = 0.55f;
      plan.issued = false;
      ws.controllers[1].active = plan;

      // Drop a hostile Fire (58) AoE hazard right on top of AI wizard 1.
      cs::NativeWizardEffect haz;
      haz.active = true;
      haz.generation = 1u;
      haz.spell = 58u;
      cs::NativeExtendedEffect ext;
      ext.kind = cs::NativeExtendedEffectKind::persistentZone;
      ext.source = 0u;
      ext.owner = 0u;
      ext.origin = w1.ai.position;
      ext.aim = w1.ai.position;
      ext.radius = 3u;
      ext.remainingTicks = 40u;
      haz.extended = ext;
      ws.effects.at(0u) = haz;
    });

    (void)live.step();
    const auto &c2 = live.continuation();
    require(c2.native.wizards->strategic.kind13Installs >= 1u,
            "Hostile AoE hazard on wizard walking to brain1 stand must trigger emergency Kind 13");
    bool hasWizardKind13 = false;
    for (const auto &ord : c2.native.wizards->strategic.orders) {
      if (ord.source == 0x8000u + 1u && ord.kind == 13u)
        hasWizardKind13 = true;
    }
    require(hasWizardKind13,
            "Emergency Kind 13 hazard escape must bind to wizard source 0x8000 + actor");
    require(!c2.native.wizards->controllers[1].active.has_value() ||
                c2.native.wizards->controllers[1].active->spell != 71u,
            "Unissued walk-to-stand offensive spell must be aborted when emergency Kind 13 fires");
    const auto encoded = cs::encode(c2);
    require(cs::encode(cs::decode(encoded)) == encoded,
            "Unified wizard brain1 + emergency Kind 13 state must roundtrip cleanly through CMD1");
  }

  // 3. In-place defensive cast + post-cast Retreat harmony: an injured AI boss
  //    with Cure (41) and Retreat=140 casts Cure cleanly and also installs Kind 12
  //    Retreat when threatened without conflict.
  {
    auto live = createLive(profile, 122u);
    live.mutate([&](cs::Continuation &c) {
      auto &ws = *c.native.wizards;
      auto &w1 = c.world.creatures[1];
      const auto dims = c.world.dimensions;
      ws.controllers[1].learned.fill(false);
      ws.controllers[1].learned[41u] = true;
      auto &sb = ws.controllers[1].spellbook;
      sb.enabled = true;
      sb.retreat = 140;
      sb.evadeDetection = 0;
      sb.occupyPowerPoint = 0;
      sb.collectMana = 0;
      sb.collectFood = 0;
      sb.scout = 0;
      sb.aggressiveAttack = 0;
      sb.cautiousAttack = 0;
      sb.protectWizard = 0;
      ws.strategic.orders.clear();
      ws.strategic.powerPoints.clear();
      ws.strategic.items.clear();
      ws.admission.resource.at(1u) = 120u * 256u;
      w1.ai.health = std::max(1u, w1.ai.maximumHealth / 3u);
      const int maxX = std::max(4, dims.x - 4);
      c.world.creatures[0].ai.position = {std::clamp(w1.ai.position.x + 5, 2, maxX),
                                          w1.ai.position.y, w1.ai.position.z};
      c.world.creatures[0].ai.visible[1] = 30;
      c.world.creatures[1].ai.visible[0] = 30;
    });

    bool sawCure = false;
    bool sawRetreat = false;
    for (int t = 0; t < 16; ++t) {
      (void)live.step();
      const auto &c = live.continuation();
      if (c.native.wizards->controllers[1].active &&
          c.native.wizards->controllers[1].active->spell == 41u)
        sawCure = true;
      if (c.native.wizards->strategic.kind12Installs >= 1u)
        sawRetreat = true;
    }
    require(sawCure && sawRetreat,
            "Injured boss wizard must coordinate in-place Cure cast with post-cast Kind 12 Retreat");
  }
}

void testPe32SpyingEyeAndGroupHasteLive(const std::filesystem::path &installRoot) {
  // 1. Kind 16 Spying Eye (spell 22) vs Kind 15 exclusion:
  //    - When otherOwned < 3 (e.g. solo wizard + 1 guard), Kind 15 must NOT summon spell 22
  //      and Kind 16 must NOT admit spell 22.
  //    - When otherOwned >= 3 (wizard + 2 guards) and controlLimit > used + 4 with no hostile
  //      in direct sight, Kind 16 admits and picks an open column aim != wizard position!
  {
    RealmBattleRequest req;
    req.enablePe32DualOwnerBrain = false;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = {10u, 22u};
    req.initialGuards = {{10u, 1u}, {10u, 1u}};
    req.poolCapacity = 16;
    req.startingMana = 200;
    req.humanPlayer = true;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.difficulty = 3u;

    const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));
    auto live = createLive(profile, 141u);
    live.mutate([](cs::Continuation &c) {
      auto &ctrl = c.native.wizards->controllers[1];
      ctrl.learned.fill(false);
      ctrl.learned[22] = true; // Spying Eye only
      ctrl.spellbook.controlLimit = 10u;
      c.native.wizards->admission.resource[1] = 200u * 256u;
      c.world.creatures[0].ai.visible[1] = 0; // No hostile visible
    });

    // Wizard + 2 guards = 3 other owned units, used=2, limit=10 (10 > 6) -> Kind 16 admits!
    const auto plan = selectFullWizardTacticalPlan(
        live.continuation(), profile, live.continuation().native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; });
    require(plan.has_value() && plan->spell == 22u,
            "Kind 16 Spying Eye must select spell 22 when capacity/ratio/sight gates pass");
    require(!(plan->aim == live.continuation().world.creatures[1].ai.position),
            "Kind 16 Spying Eye must choose a scouting perch away from the wizard's own tile");

    // Tight capacity (limit=6 <= used(2) + 4) -> Kind 15 must NOT fall back to summoning spell 22!
    live.mutate([](cs::Continuation &c) {
      c.native.wizards->controllers[1].spellbook.controlLimit = 6u;
    });
    const auto rejected = selectFullWizardTacticalPlan(
        live.continuation(), profile, live.continuation().native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; });
    require(!rejected.has_value(),
            "Kind 15 must exclude species 22 and Kind 16 must enforce limit > used + 4");
  }

  // 2. Kind 54 Group Haste (spell 82):
  //    With 2 unhurried moving allies (behavior == 2) heading far across the map,
  //    selectFullWizardTacticalPlan picks the furthest-traveling ally for spell 82
  //    and chains to the remaining moving ally once the first is hasted (status778 > 0).
  {
    RealmBattleRequest req;
    req.enablePe32DualOwnerBrain = false;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = {10u};
    req.initialGuards = {{10u, 1u}, {10u, 1u}};
    req.poolCapacity = 12;
    req.startingMana = 200;
    req.humanPlayer = true;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.difficulty = 3u;

    const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));
    auto live = createLive(profile, 142u);
    live.mutate([](cs::Continuation &c) {
      auto &ctrl = c.native.wizards->controllers[1];
      ctrl.learned.fill(false);
      ctrl.learned[82] = true; // Haste only
      c.native.wizards->admission.resource[1] = 200u * 256u;
      const auto w1 = c.world.creatures[1].ai.position;
      const int farX = (w1.x >= c.world.dimensions.x / 2) ? 2 : (c.world.dimensions.x - 3);
      const int nearFarX = farX + ((w1.x >= c.world.dimensions.x / 2) ? 2 : -2);
      c.world.creatures[0].ai.visible[1] = 30;
      c.world.creatures[0].ai.position = {farX, w1.y, w1.z};
      // Place two moving allied guards right beside wizard heading far across the map
      // (slot 3 travels further than slot 2).
      c.world.creatures[2].ai.position = {std::clamp(w1.x + 1, 2, c.world.dimensions.x - 3), w1.y, w1.z};
      c.world.creatures[2].ai.behavior = 2u;
      c.world.creatures[2].destination = {nearFarX, w1.y, w1.z};
      c.world.creatures[3].ai.position = {w1.x, std::clamp(w1.y + 1, 2, c.world.dimensions.y - 3), w1.z};
      c.world.creatures[3].ai.behavior = 2u;
      c.world.creatures[3].destination = {farX, std::clamp(w1.y + 1, 2, c.world.dimensions.y - 3), w1.z};
    });

    const auto p1 = selectFullWizardTacticalPlan(
        live.continuation(), profile, live.continuation().native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; });
    require(p1.has_value() && p1->spell == 82u && p1->target == 3u,
            "Kind 54 Group Haste must select spell 82 targeting the furthest-traveling ally (slot 3)");

    // Mark slot 3 hasted (status778 > 0) -> chains immediately onto slot 2.
    live.mutate([](cs::Continuation &c) {
      c.maintenance[3].status778 = 120u;
    });
    const auto p2 = selectFullWizardTacticalPlan(
        live.continuation(), profile, live.continuation().native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; });
    require(p2.has_value() && p2->spell == 82u && p2->target == 2u,
            "Kind 54 Group Haste must chain onto the next unhurried moving squad member (slot 2)");
  }
}

void testPe32Group4StrategicTacticalWiring(const std::filesystem::path &installRoot) {
  RealmBattleRequest req;
  req.enablePe32DualOwnerBrain = false;
  req.realm = "Celtic/Forest";
  req.section = "CFsec01";
  req.summonRoster = {10u, 11u};
  req.initialGuards = {{10u, 0u}, {11u, 0u}, {10u, 1u}};
  req.poolCapacity = 12;
  req.startingMana = 180;
  req.humanPlayer = true;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = true;
  req.difficulty = 3u;

  const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));
  const auto zeroWait = [](unsigned, unsigned, unsigned) { return 0; };
  const auto clearLos = [](unsigned, unsigned) { return true; };

  // Helper to configure wizard 1 with a single spell and a single visible hostile creature.
  // Slot 2 is owner-0 living Redcap (species 10); slot 3 is owner-0 undead Skeleton (species 11).
  auto setupSingleSpellScene = [&](auto &live, unsigned spellId,
                                   bool targetUndead, bool targetHermes,
                                   bool addRoofAboveTarget, bool routeIntoTarget) {
    live.mutate([&](cs::Continuation &c) {
      auto &ws = *c.native.wizards;
      auto &w1 = c.world.creatures[1];
      const unsigned activeSlot = targetUndead ? 3u : 2u;
      const unsigned hiddenSlot = targetUndead ? 2u : 3u;
      auto &tgt = c.world.creatures[activeSlot];
      const auto dims = c.world.dimensions;
      ws.controllers[1].learned.fill(false);
      ws.controllers[1].learned[spellId] = true;
      auto &sb = ws.controllers[1].spellbook;
      sb.enabled = true;
      sb.aggressiveAttack = 150;
      sb.retreat = 0;
      sb.evadeDetection = 0;
      sb.occupyPowerPoint = 0;
      sb.collectMana = 0;
      sb.collectFood = 0;
      sb.scout = 0;
      sb.protectWizard = 0;
      ws.strategic.orders.clear();
      ws.strategic.powerPoints.clear();
      ws.strategic.items.clear();
      ws.admission.resource.at(1u) = 160u * 256u;

      c.world.creatures[0].ai.visible[1] = 0;
      c.world.creatures[hiddenSlot].ai.visible[1] = 0;

      const int maxX = std::max(4, dims.x - 4);
      tgt.ai.position = {std::clamp(w1.ai.position.x + 6, 2, maxX),
                         w1.ai.position.y, w1.ai.position.z};
      if (targetHermes)
        tgt.ai.type = 27u; // Hermes
      tgt.ai.health = 100u;
      tgt.ai.maximumHealth = 100u;
      tgt.ai.visible[1] = 30;
      w1.ai.visible[0] = 30;

      // Clear column above synthetic target on CFsec01 so open-sky tests are deterministic.
      for (int z = tgt.ai.position.z + int(std::max(1u, tgt.height)); z < dims.z; ++z) {
        const std::size_t idx =
            (std::size_t(z) * std::size_t(dims.y) + std::size_t(tgt.ai.position.y)) *
                std::size_t(dims.x) +
            std::size_t(tgt.ai.position.x);
        if (idx < c.native.cells.size()) {
          c.native.cells[idx].kind = 0u;
          c.native.cells[idx].occupant = 0xffffu;
        }
      }
      if (addRoofAboveTarget) {
        const int roofZ = std::min(dims.z - 1, tgt.ai.position.z + int(std::max(1u, tgt.height)));
        const std::size_t idx =
            (std::size_t(roofZ) * std::size_t(dims.y) + std::size_t(tgt.ai.position.y)) *
                std::size_t(dims.x) +
            std::size_t(tgt.ai.position.x);
        if (idx < c.native.cells.size())
          c.native.cells[idx].kind = 1u; // solid roof above target
      }
      if (routeIntoTarget) {
        w1.ai.behavior = 2u;
        w1.destination = tgt.ai.position;
      }
    });
  };

  // 1. 0x0040F9E0 Hermes exclusion: Lightning (72) must ignore Hermes (species 27).
  {
    auto live = createLive(profile, 201u);
    setupSingleSpellScene(live, 72u, false, false, false, false);
    cs::Continuation hermesCopy = live.continuation();
    hermesCopy.world.creatures[2].ai.type = 27u; // Hermes
    const auto plan = selectFullWizardTacticalPlan(
        hermesCopy, profile, hermesCopy.native.wizards->controllers[1],
        zeroWait, clearLos);
    require(!plan.has_value(), "0x0040F9E0 must exclude Hermes (type 27) from hostile targeting");
  }

  // 1b. Exact Chaos.exe 0x0045d4d0 (Self Haste 82): a moving wizard with
  //     ProtectWizard = CautiousAttack = 0 (Greek104.wzd Ariadne) still casts Haste on
  //     itself, because Brain-1 spell tasks never apply the 0x0040edb0 personality bias.
  {
    auto live = createLive(profile, 212u);
    setupSingleSpellScene(live, 82u, false, false, false, false);
    live.mutate([](cs::Continuation &c) {
      for (unsigned i = 0; i < c.world.creatures.size(); ++i)
        if (c.world.creatures[i].ai.owner != 1)
          c.world.creatures[i].ai.visible[1] = 0;
      auto &sb = c.native.wizards->controllers[1].spellbook;
      sb.protectWizard = 0;
      sb.cautiousAttack = 0;
      auto &w1 = c.world.creatures[1];
      w1.ai.behavior = 2u;
      // Exact 0x0045d4d0 requires wrapped octMetric3(2*dx, 2*dy, dz) > obsRange (16).
      w1.destination = {std::clamp(w1.ai.position.x + 12, 1, c.world.dimensions.x - 2),
                        w1.ai.position.y, w1.ai.position.z};
    });
    const auto &c = live.continuation();
    const auto plan = selectFullWizardTacticalPlan(
        c, profile, c.native.wizards->controllers[1], zeroWait, clearLos);
    require(plan.has_value() && plan->spell == 82u && plan->target == 1u,
            "0x0045d4d0 Self Haste (82) is not suppressed by zero defensive personality");
  }

  // 2. 0x004100B0 / 0x00522610 open-sky check: Lightning (72) admits open-sky target, rejects roofed target.
  {
    auto liveOpen = createLive(profile, 202u);
    setupSingleSpellScene(liveOpen, 72u, false, false, false, false);
    const auto openPlan = selectFullWizardTacticalPlan(
        liveOpen.continuation(), profile, liveOpen.continuation().native.wizards->controllers[1],
        zeroWait, clearLos);
    require(openPlan.has_value() && openPlan->spell == 72u,
            "0x00522610 must allow Lightning (72) on unobstructed open-sky hostile");

    auto liveRoof = createLive(profile, 203u);
    setupSingleSpellScene(liveRoof, 72u, false, false, true, false);
    const auto roofPlan = selectFullWizardTacticalPlan(
        liveRoof.continuation(), profile, liveRoof.continuation().native.wizards->controllers[1],
        zeroWait, clearLos);
    require(!roofPlan.has_value(),
            "0x00522610 must reject Lightning (72) when solid roof tile sits above target");
  }

  // 3. 0x00410EA0 Bury (38) undead-only vs 0x00410390 Pestilence (65) non-undead.
  {
    auto liveBuryLiving = createLive(profile, 204u);
    setupSingleSpellScene(liveBuryLiving, 38u, false, false, false, false);
    const auto buryLiving = selectFullWizardTacticalPlan(
        liveBuryLiving.continuation(), profile,
        liveBuryLiving.continuation().native.wizards->controllers[1],
        zeroWait, clearLos);
    require(!buryLiving.has_value(),
            "0x00410EA0 Bury (38) must reject non-undead target");

    auto liveBuryUndead = createLive(profile, 205u);
    setupSingleSpellScene(liveBuryUndead, 38u, true, false, false, false);
    const auto buryUndead = selectFullWizardTacticalPlan(
        liveBuryUndead.continuation(), profile,
        liveBuryUndead.continuation().native.wizards->controllers[1],
        zeroWait, clearLos);
    require(buryUndead.has_value() && buryUndead->spell == 38u,
            "0x00410EA0 Bury (38) must accept undead Skeleton target");

    // Already-buried / sinking undead (block723 != 0) must not be re-targeted by Bury (38).
    auto liveBurySinking = createLive(profile, 2051u);
    setupSingleSpellScene(liveBurySinking, 38u, true, false, false, false);
    liveBurySinking.mutate([&](cs::Continuation &c) {
      for (auto &cr : c.world.creatures) {
        if (cr.ai.active && cr.ai.owner == 0 && !mnm::reconstruction::combat::isWizardKind(cr.ai.kind))
          cr.block723 = 1u;
      }
    });
    const auto burySinking = selectFullWizardTacticalPlan(
        liveBurySinking.continuation(), profile,
        liveBurySinking.continuation().native.wizards->controllers[1],
        zeroWait, clearLos);
    require(!burySinking.has_value(),
            "Bury (38) AI must skip already-buried/sinking undead (block723 != 0)");

    // Active in-flight Bury BlastWave in holyWaterNodes near the undead target
    // must suppress duplicate Bury (38) casts (fixes Greek_R10 Bury AI spam).
    auto liveBuryInFlight = createLive(profile, 2052u);
    setupSingleSpellScene(liveBuryInFlight, 38u, true, false, false, false);
    liveBuryInFlight.mutate([&](cs::Continuation &c) {
      for (const auto &cr : c.world.creatures) {
        if (cr.ai.active && cr.ai.owner == 0 && cr.ai.visible[1] > 0 &&
            !mnm::reconstruction::combat::isWizardKind(cr.ai.kind)) {
          c.native.wizards->holyWaterNodes.push_back(
              {c.native.tick + 10u, cr.ai.position, 35, 1u});
          break;
        }
      }
    });
    const auto buryInFlight = selectFullWizardTacticalPlan(
        liveBuryInFlight.continuation(), profile,
        liveBuryInFlight.continuation().native.wizards->controllers[1],
        zeroWait, clearLos);
    require(!buryInFlight.has_value(),
            "Bury (38) AI must not re-cast while holyWaterNodes are in flight near target");

    auto livePestUndead = createLive(profile, 206u);
    setupSingleSpellScene(livePestUndead, 65u, true, false, false, false);
    const auto pestUndead = selectFullWizardTacticalPlan(
        livePestUndead.continuation(), profile,
        livePestUndead.continuation().native.wizards->controllers[1],
        zeroWait, clearLos);
    require(!pestUndead.has_value(),
            "0x00410390 Pestilence (65) must reject undead target");
  }

  // 4. 0x00414CC0 route-aware caster-in-effect suppression for self-harming Fire (58).
  {
    auto liveRoute = createLive(profile, 207u);
    setupSingleSpellScene(liveRoute, 58u, false, false, false, true);
    const auto plan = selectFullWizardTacticalPlan(
        liveRoute.continuation(), profile,
        liveRoute.continuation().native.wizards->controllers[1],
        zeroWait, clearLos);
    require(!plan.has_value(),
            "0x00414CC0 must suppress self-harming Fire (58) when caster route enters effect");
  }

  // 5. 0x00414BC0 hostile totem fallback targeting for Lightning (72) when no enemy creature is present.
  {
    auto liveTotem = createLive(profile, 208u);
    liveTotem.mutate([&](cs::Continuation &c) {
      auto &ws = *c.native.wizards;
      auto &w1 = c.world.creatures[1];
      const auto dims = c.world.dimensions;
      ws.controllers[1].learned.fill(false);
      ws.controllers[1].learned[72u] = true;
      auto &sb = ws.controllers[1].spellbook;
      sb.enabled = true;
      sb.aggressiveAttack = 150;
      ws.admission.resource.at(1u) = 160u * 256u;
      c.world.creatures[0].ai.visible[1] = 0; // hide enemy creatures so only hostile totem is visible
      c.world.creatures[2].ai.visible[1] = 0;
      c.world.creatures[3].ai.visible[1] = 0;
      const int maxX = std::max(4, dims.x - 4);
      const cs::model::Cell totemPos{std::clamp(w1.ai.position.x + 6, 2, maxX),
                                     w1.ai.position.y, w1.ai.position.z};
      for (int z = totemPos.z + 2; z < dims.z; ++z) {
        const std::size_t idx =
            (std::size_t(z) * std::size_t(dims.y) + std::size_t(totemPos.y)) *
                std::size_t(dims.x) +
            std::size_t(totemPos.x);
        if (idx < c.native.cells.size()) {
          c.native.cells[idx].kind = 0u;
          c.native.cells[idx].occupant = 0xffffu;
        }
      }
      cs::NativeWizardEffect tot;
      tot.active = true;
      tot.generation = 1u;
      tot.spell = 70u; // Hostile Guardian totem
      cs::NativeExtendedEffect ext;
      ext.kind = cs::NativeExtendedEffectKind::totem;
      ext.source = 0u;
      ext.owner = 0u;
      ext.origin = totemPos;
      ext.aim = totemPos;
      ext.radius = 5u;
      ext.remainingTicks = 80u;
      tot.extended = ext;
      ws.effects.at(0u) = tot;
    });
    const auto plan = selectFullWizardTacticalPlan(
        liveTotem.continuation(), profile,
        liveTotem.continuation().native.wizards->controllers[1],
        zeroWait, clearLos);
    require(plan.has_value() && plan->spell == 72u,
            "0x00414BC0 must enable Lightning (72) hostile-totem fallback targeting");
  }
}

void testCfgGuardTrapMutualExclusionAndDisenchantParity(
    const std::filesystem::path &installRoot) {
  // 1. GAP-02 (0x00569c80 ExecuteTrap): TrapSpell != -1, TerrainEvent != 0, and
  //    Poison/Promotion are mutually exclusive if / else if / else arms.
  {
    InstalledMissionLoadOptions opts;
    opts.enablePe32DualOwnerBrain = false;
    opts.realm = "Celtic";
    opts.regionId = 1;
    opts.difficulty = 1;
    opts.seed = 23u;
    opts.regionSeed = 23u;
    opts.autoCompleteDialogue = true;
    opts.startEnemyWizardDormant = true;
    opts.stitchFullRegion = true;
    opts.loadCampaignWizardProfiles = true;
    opts.scriptOverrideText =
        "[EVENT_1]\r\n"
        "Valid = True\r\n"
        "EventType = TRAP\r\n"
        "NumberOfActions = 1\r\n"
        "TimeElapsed = 2\r\n"
        "TrapTarget = CHARACTER\r\n"
        "TrapTargetCharacter = Cornelius\r\n"
        "SourceLocation = CF50 Fireball Source\r\n"
        "TrapSpell = 41\r\n"
        "PoisonCharacter = 50\r\n"
        "\r\n"
        "[EVENT_2]\r\n"
        "Valid = True\r\n"
        "EventType = TRAP\r\n"
        "NumberOfActions = 1\r\n"
        "TimeElapsed = 5\r\n"
        "TrapTarget = CHARACTER\r\n"
        "TrapTargetCharacter = Cornelius\r\n"
        "TerrainEvent = DESTRUCTION\r\n"
        "PoisonCharacter = 50\r\n"
        "\r\n"
        "[EVENT_3]\r\n"
        "Valid = True\r\n"
        "EventType = TRAP\r\n"
        "NumberOfActions = 1\r\n"
        "TimeElapsed = 8\r\n"
        "TrapTarget = CHARACTER\r\n"
        "TrapTargetCharacter = Cornelius\r\n"
        "PoisonCharacter = 25\r\n";

    auto loaded = loadInstalledCampaignMission(installRoot, opts);
    auto session = loaded.start(opts.seed);
    unsigned poisonAfterSpellTrap = 999u;
    unsigned poisonAfterTerrainTrap = 999u;
    unsigned poisonAfterStatusTrap = 0u;
    for (unsigned step = 0; step < 12; ++step) {
      session.step();
      const auto &c = session.continuation();
      const unsigned poison = c.maintenance.empty() ? 0u : c.maintenance[0].status8d5;
      if (step == 3)
        poisonAfterSpellTrap = poison;
      if (step == 6)
        poisonAfterTerrainTrap = poison;
      if (step == 10)
        poisonAfterStatusTrap = poison;
    }
    require(poisonAfterSpellTrap == 0u,
            "0x00569cc4/0x0056a1c2: TrapSpell must skip PoisonCharacter");
    require(poisonAfterTerrainTrap == 0u,
            "0x0056a1cd/0x0056a6a9: TerrainEvent must skip PoisonCharacter");
    require(poisonAfterStatusTrap > 0u,
            "0x0056a6ae: Trap without Spell or TerrainEvent must apply PoisonCharacter");
  }

  // 2. GAP-08 (0x004571c0 Disenchant live scoring): ManaCost-weighted status
  //    valuation selects Disenchant against buffed enemies and rejects enemies
  //    carrying only negative debuffs (Sloth/Earthbind/Lure).
  {
    RealmBattleRequest req;
    req.enablePe32DualOwnerBrain = false;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = {1u, 11u};
    req.poolCapacity = 16;
    req.startingMana = 200;
    req.humanPlayer = false;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    const Bytes batBytes = loadRealmBattleInputs(installRoot, req);
    const Profile profile = decodeInputs(batBytes);
    auto zeroWait = [](unsigned, unsigned, unsigned) -> int { return 0; };
    auto clearLos = [](unsigned, unsigned) -> bool { return true; };

    auto runDisenchantCase = [&](bool positiveBuffs) {
      auto session = createLive(profile, 41u);
      session.mutate([&](cs::Continuation &c) {
        auto &ws = *c.native.wizards;
        auto &w1 = c.world.creatures[1];
        auto &ctrl = ws.controllers[1];
        ctrl.learned.fill(false);
        ctrl.learned[43] = true;
        ctrl.spellbook.innateSpells.fill(false);
        ctrl.spellbook.innateSpells[43] = true;
        ctrl.spellbook.assignments.fill(-1);
        ws.admission.resource.at(1u) = 200u * 256u;
        // Put enemy slot 0 within Disenchant range and visible to owner 1.
        auto &e0 = c.world.creatures[0];
        e0.ai.position = {std::min(c.world.dimensions.x - 3, w1.ai.position.x + 3),
                          w1.ai.position.y, w1.ai.position.z};
        e0.ai.visible[1] = 1;
        e0.block7c = 0u;
        c.maintenance[0].lifespan = 0;
        c.execution[0].mitigation90 = positiveBuffs ? 200u : 0u;
        c.maintenance[0].status778 = positiveBuffs ? 200u : 0u;
        e0.animationKind = positiveBuffs ? 1u : 0u;
        c.maintenance[0].status77c = positiveBuffs ? 0u : 200u;
        c.maintenance[0].flight110 = positiveBuffs ? 0u : 200u;
        c.maintenance[0].status780 = positiveBuffs ? 0u : 200u;
        for (std::size_t i = 2; i < c.world.creatures.size(); ++i)
          c.world.creatures[i].ai.visible[1] = 0;
      });
      return selectFullWizardTacticalPlan(
          session.continuation(), profile,
          session.continuation().native.wizards->controllers[1], zeroWait, clearLos);
    };

    const auto buffedPlan = runDisenchantCase(true);
    require(buffedPlan.has_value() && buffedPlan->spell == 43u,
            "0x004571c0: live Disenchant must fire against positively buffed enemy");
    const auto debuffedPlan = runDisenchantCase(false);
    require(!debuffedPlan.has_value() || debuffedPlan->spell != 43u,
            "0x004571c0: live Disenchant must not fire when enemy only has negative debuffs");
  }
}

void testPe32Gap1k16AndTacticalAiDriftParity(const std::filesystem::path &installRoot) {
  namespace g = mnm::game;
  const auto table = g::pe32CanonicalAiSlotTable();
  const auto zeroWait = [](unsigned, unsigned, unsigned) -> int { return 0; };
  const auto clearLos = [](unsigned, unsigned) -> bool { return true; };

  // --- A. Pure-native PE32 scoring formula & obs-filter parity ---
  {
    g::Pe32AiCreatureMetrics wiz{};
    wiz.species = 0u;
    wiz.isWizard = true;
    wiz.health = 100;
    wiz.maxSpeed = 600;
    wiz.hthRow.fill(15);
    wiz.lrcRow.fill(10);

    g::Pe32AiCreatureMetrics ally{};
    ally.species = 10u;
    ally.health = 120;
    ally.maxSpeed = 600;
    ally.hthRow.fill(25);
    ally.lrcRow.fill(5);

    g::Pe32AiCreatureMetrics enemy{};
    enemy.species = 21u;
    enemy.health = 160;
    enemy.maxSpeed = 500;
    enemy.hthRow.fill(35);
    enemy.lrcRow.fill(0);

    g::Pe32AiGroupEvalContext gctx{};
    gctx.waMana = 150;
    gctx.waMaxMana = 200;
    gctx.waWizardHealth = 100;
    gctx.waWizardMaxHealth = 200;
    g::Pe32AiSpellCastCommon cast{};
    cast.manaFp8 = 150 * 256;
    cast.spellManaCost = 25;

    // 1. GAP-512B-25 (0x0044630d): Cure curePriority does NOT bypass urgent || missing >= healing.
    {
      g::Pe32AiCureInput ci{};
      ci.target = ally;
      ci.target.health = 110;
      ci.maxHealth = 120;
      ci.healing = 100;
      ci.recentDamage = 0;
      ci.curePriority = true;
      ci.ctx = gctx;
      ci.cast = cast;
      require(!g::pe32AiScoreCure(ci, table).admissible,
              "0x0044630d: Cure must reject non-urgent low-missing ally even when curePriority=true");
      // High poison (recentDamage = 120 -> 110 - 60 = 50 < 60) makes it urgent and admissible.
      ci.recentDamage = 120;
      require(g::pe32AiScoreCure(ci, table).admissible,
              "0x00446309: high poison recentDamage must make Cure urgent and admissible");
    }

    // 2. GAP-512B-27 (0x0045d6b9 / 0x0045d6d5): Self Haste rejects excess <= 0 and skips
    //    enemy factor fold when enemyGroup is empty.
    {
      g::Pe32AiHasteInput hi{};
      hi.isSelfMoveHaste = true;
      hi.travelDistance = 0;
      hi.bonusCount = 1;
      hi.targetGroup = {wiz};
      hi.ctx = gctx;
      hi.cast = cast;
      require(!g::pe32AiScoreHaste(hi, table).admissible,
              "0x0045d6b9: Self Haste must reject travelDistance <= 0");
      hi.travelDistance = 12;
      const auto noEnemy = g::pe32AiScoreHaste(hi, table);
      require(noEnemy.admissible && noEnemy.totalWeight < 5.0,
              "0x0045d6d5: Self Haste with empty enemyGroup must skip +10 weight enemy factor fold");
    }

    // 3. GAP-1K-16 #02 (0x00445085 / 0x00444d2a): Lightning petrified gate & Totem effectScore.
    {
      g::Pe32AiBoltInput bi{};
      bi.caster = wiz;
      bi.target = enemy;
      bi.baseDamage = 20; // below kPe32PetrifyShatterThreshold (30, SpellDef[46].Data1)
      bi.targetPetrified = true;
      bi.petrifiedThreshold = g::kPe32PetrifyShatterThreshold;
      bi.contextEnemies = {enemy};
      bi.ctx = gctx;
      bi.cast = cast;
      const auto subThresh = g::pe32AiScoreLightning(bi, table);
      bi.baseDamage = 30; // >= 30 shatters for exact health (160)
      const auto shatter = g::pe32AiScoreLightning(bi, table);
      require(shatter.finalScore > subThresh.finalScore,
              "0x00445085: Lightning against petrified target must shatter at >= threshold vs 0 below");

      const auto lifeWithEnemies = g::pe32AiScoreLightningTotemEffect(
          true, 40, {}, {enemy, enemy}, gctx, cast, table);
      const auto guardianWithEnemies = g::pe32AiScoreLightningTotemEffect(
          false, 40, {}, {enemy, enemy}, gctx, cast, table);
      require(lifeWithEnemies.admissible && guardianWithEnemies.admissible &&
                  lifeWithEnemies.finalScore > guardianWithEnemies.finalScore,
              "0x00444d2a: Lightning Totem of Life (69) vs Guardian (70) must use opposite area sign tables");
    }

    // 4. GAP-1K-16 #26 (0x00451544 / 0x004516b5): Teleport rejects travel <= 4 & skips empty allies fold.
    {
      g::Pe32AiTeleportInput ti{};
      ti.caster = wiz;
      ti.casterHealth = 100;
      ti.casterMaxHealth = 200;
      ti.travelDistance = 4;
      ti.ctx = gctx;
      ti.cast = cast;
      require(!g::pe32AiScoreTeleport(ti, table).admissible,
              "0x004516b5: Teleport must reject travelDistance <= 4");
      ti.travelDistance = 16;
      const auto noAllies = g::pe32AiScoreTeleport(ti, table);
      require(noAllies.admissible && noAllies.totalWeight < 8.0,
              "0x00451544: Teleport with empty areaAllies must skip 8-factor area fold");
    }

    // 5. GAP-1K-16 #59 (0x0044f5dd) & #58 (0x004432ed): Iron Skin empty-threats & Fireball else fold.
    {
      g::Pe32AiAllyBuffInput bi{};
      bi.target = ally;
      bi.areaAllies = {ally};
      bi.areaEnemies = {enemy};
      bi.ctx = gctx;
      bi.cast = cast;
      const auto isNoThreats = g::pe32AiScoreIronSkin(bi, table);
      require(isNoThreats.admissible && isNoThreats.totalWeight >= 24.0,
              "0x0044f5dd: Iron Skin must still fold 8 target features (w=16) + 8 area features (w=8) when threats is empty");

      g::Pe32AiBoltInput fb{};
      fb.caster = wiz;
      fb.target = enemy;
      fb.baseDamage = 30;
      fb.ctx = gctx;
      fb.cast = cast;
      const auto fbEmpty = g::pe32AiScoreFireball(fb, table);
      require(fbEmpty.admissible && fbEmpty.totalWeight >= 12.0,
              "0x004432ed: Fireball with empty contextAllies must still run 4-feature else fold");
    }

    // 6. GAP-512B-33 & GAP-512B-52 (0x00411e70/0x004121c0/0x00412cc0):
    //    Ally collectors require BOTH visibleToOwner AND strict owner equality; Lure elevates LOS Z.
    {
      g::Pe32AiObsCandidateState cnd{};
      cnd.alive = true;
      cnd.visibleToOwner = true;
      cnd.isAlliedToOwner = true;
      cnd.isStrictOwnedByOwner = false; // allied team, NOT strict owner
      cnd.creatureHeight = 2;
      cnd.position = {7, 5, 1};
      auto okLos = [](g::Pe32AiGridCell, g::Pe32AiGridCell) { return true; };

      for (const auto &f : {g::pe32AiObsFilterForLure(true),
                            g::pe32AiObsFilterForMagicMist(true),
                            g::pe32AiObsFilterForTotem(true)}) {
        require(!g::pe32AiMatchesObsGroupFilter(f, cnd, {5, 5, 1}, 6, {16, 16, 8}, true, okLos),
                "GAP-512B-33: ally obs collector must reject non-owned allied team unit");
      }
      cnd.isStrictOwnedByOwner = true;
      cnd.visibleToOwner = false;
      for (const auto &f : {g::pe32AiObsFilterForLure(true),
                            g::pe32AiObsFilterForMagicMist(true),
                            g::pe32AiObsFilterForTotem(true)}) {
        require(!g::pe32AiMatchesObsGroupFilter(f, cnd, {5, 5, 1}, 6, {16, 16, 8}, true, okLos),
                "GAP-512B-33: ally obs collector must reject unseen strict-owned unit");
      }
      cnd.visibleToOwner = true;
      auto lureF = g::pe32AiObsFilterForLure(true);
      lureF.aimLosZOffset = 2;
      int observedFromZ = -1;
      auto captureFromZ = [&](g::Pe32AiGridCell fromCell, g::Pe32AiGridCell) {
        observedFromZ = fromCell.z;
        return true;
      };
      require(g::pe32AiMatchesObsGroupFilter(lureF, cnd, {5, 5, 1}, 6, {16, 16, 8}, true, captureFromZ) &&
                  observedFromZ == 3,
              "GAP-512B-52: Lure LOS origin Z must include aimLosZOffset (target.height - 1)");
    }
  }

  // --- B. Live selectFullWizardTacticalPlan parity guards ---
  {
    RealmBattleRequest req;
    req.enablePe32DualOwnerBrain = false;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = {1u, 10u, 11u, 15u, 21u, 22u};
    req.initialGuards = {{10u, 0u}, {10u, 1u}, {15u, 1u}};
    req.poolCapacity = 16;
    req.startingMana = 200;
    req.humanPlayer = true;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.difficulty = 3u;
    const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));
    const auto baseLive = createLive(profile, 311u);
    const auto &baseC = baseLive.continuation();

    auto prepWizardOnlySpell = [&](cs::Continuation &c, unsigned spellId) {
      auto &ws = *c.native.wizards;
      auto &ctrl = ws.controllers[1];
      ctrl.learned.fill(false);
      ctrl.learned[spellId] = true;
      ws.admission.resource[1] = 200u * 256u;
      ctrl.spellbook.aggressiveAttack = 100;
      ctrl.spellbook.cautiousAttack = 100;
      ctrl.spellbook.protectWizard = 100;
      ctrl.spellbook.evadeDetection = 120;
      ctrl.spellbook.retreat = 120;
      for (std::size_t i = 0; i < c.world.creatures.size(); ++i)
        c.world.creatures[i].ai.visible[1] = 0;
    };

    // 7. GAP-512B-25 live Cure: excludes Lucifer's Farewell (+0x78c) on self & allies.
    {
      cs::Continuation c = baseC;
      prepWizardOnlySpell(c, 41u);
      c.world.creatures[1].ai.health = c.world.creatures[1].ai.maximumHealth / 3u;
      c.maintenance[1].status78c = 50u;
      const auto blocked = selectFullWizardTacticalPlan(
          c, profile, c.native.wizards->controllers[1], zeroWait, clearLos);
      require(!blocked.has_value(),
              "0x00446281: Cure must exclude actor carrying Lucifer's Farewell (+0x78c)");
      c.maintenance[1].status78c = 0u;
      const auto allowed = selectFullWizardTacticalPlan(
          c, profile, c.native.wizards->controllers[1], zeroWait, clearLos);
      require(allowed.has_value() && allowed->spell == 41u,
              "0x00446210: Cure must admit wounded wizard once +0x78c is clear");
    }

    // 8. GAP-512B-28 live Raise Dead: refuses when no corpse and no graveyard within range/2.
    {
      cs::Continuation c = baseC;
      prepWizardOnlySpell(c, 52u);
      // Fresh tick-0 battle has no registered corpses; ensure no graveyard tiles exist.
      const auto &w1 = c.world.creatures[1];
      c.world.creatures[0].ai.visible[1] = 30;
      c.world.creatures[0].ai.position = {
          std::clamp(w1.ai.position.x + 3, 1, c.world.dimensions.x - 2),
          w1.ai.position.y, w1.ai.position.z};
      // Strip graveyard terrain flag check by clearing any graveyard cells on test map.
      for (auto &cell : c.native.cells) {
        if (cell.kind < profile.native.terrain.size() &&
            (profile.native.terrain[cell.kind].flags_b0 & g::kPe32TerrainFlagGraveyard) != 0u) {
          cell.kind = 0u;
        }
      }
      const auto noTarget = selectFullWizardTacticalPlan(
          c, profile, c.native.wizards->controllers[1], zeroWait, clearLos);
      require(!noTarget.has_value(),
              "0x0044922a: Raise Dead must NOT cast when no corpse or graveyard in range/2 exists");
    }

    // 9. GAP-1K-16 #26 live Teleport: excludes motion mode 9 and 10 (0x004511e8).
    {
      cs::Continuation c = baseC;
      prepWizardOnlySpell(c, 55u);
      auto &w1 = c.world.creatures[1];
      w1.ai.behavior = 2u;
      w1.destination = {std::clamp(w1.ai.position.x + 8, 1, c.world.dimensions.x - 2),
                        w1.ai.position.y, w1.ai.position.z};
      w1.ai.action = 9u;
      const auto m9 = selectFullWizardTacticalPlan(
          c, profile, c.native.wizards->controllers[1], zeroWait, clearLos);
      require(!m9.has_value(), "0x004511e8: Teleport must reject motion mode 9");
      w1.ai.action = 10u;
      const auto m10 = selectFullWizardTacticalPlan(
          c, profile, c.native.wizards->controllers[1], zeroWait, clearLos);
      require(!m10.has_value(), "0x00451202: Teleport must reject motion mode 10");
    }

    // 10. GAP-1K-16 #32 live Levitate: rejects target with solid overhead tile (x, y, z+1).
    {
      cs::Continuation c = baseC;
      prepWizardOnlySpell(c, 80u);
      const auto w1 = c.world.creatures[1].ai.position;
      auto &e2 = c.world.creatures[2];
      e2.ai.visible[1] = 30;
      e2.ai.position = {std::clamp(w1.x + 3, 1, c.world.dimensions.x - 2), w1.y, w1.z};
      const auto dims = c.world.dimensions;
      const int az = std::min(dims.z - 1, e2.ai.position.z + 1);
      const std::size_t aboveIdx =
          (std::size_t(az) * std::size_t(dims.y) + std::size_t(e2.ai.position.y)) *
              std::size_t(dims.x) +
          std::size_t(e2.ai.position.x);
      c.native.cells.at(aboveIdx).kind = 1u;
      const auto roofBlocked = selectFullWizardTacticalPlan(
          c, profile, c.native.wizards->controllers[1], zeroWait, clearLos);
      require(!roofBlocked.has_value(),
              "0x0044c8a5: Levitate must reject target with solid tile directly overhead");
    }

    // 11. GAP-1K-16 #38/#53/#54 live Ornithopter, Scythian Bow, & Invisibility guards.
    {
      // Scythian Bow (78): rejects ally already holding Excalibur overlay (0x51fef0 != 0) or +0x78c.
      cs::Continuation c = baseC;
      prepWizardOnlySpell(c, 78u);
      const auto w1 = c.world.creatures[1].ai.position;
      c.world.creatures[2].ai.visible[1] = 30;
      c.world.creatures[2].ai.position = {
          std::clamp(w1.x + 3, 1, c.world.dimensions.x - 2), w1.y, w1.z};
      for (unsigned slot : {1u, 3u, 4u})
        c.maintenance[slot].status821 = 50u; // active Excalibur overlay
      const auto bowBlocked = selectFullWizardTacticalPlan(
          c, profile, c.native.wizards->controllers[1], zeroWait, clearLos);
      require(!bowBlocked.has_value(),
              "0x0045031d: Scythian Bow must reject allies already carrying an overlay (0x51fef0 != 0)");

      // Invisibility (85): admits moving non-caster ally (behavior == 2) and rejects stationary allies.
      cs::Continuation cInv = baseC;
      prepWizardOnlySpell(cInv, 85u);
      cInv.world.creatures[2].ai.visible[1] = 30;
      cInv.world.creatures[2].ai.position = {
          std::clamp(w1.x + 3, 1, cInv.world.dimensions.x - 2), w1.y, w1.z};
      cInv.world.creatures[1].ai.behavior = 1u; // stationary wizard
      cInv.world.creatures[3].ai.behavior = 1u; // stationary guard
      cInv.world.creatures[4].ai.behavior = 1u; // stationary guard
      const auto invNone = selectFullWizardTacticalPlan(
          cInv, profile, cInv.native.wizards->controllers[1], zeroWait, clearLos);
      require(!invNone.has_value(),
              "0x0045b70a: Invisibility must reject stationary allies (behavior != 2)");
      cInv.world.creatures[3].ai.behavior = 2u; // moving non-caster ally
      cInv.world.creatures[3].ai.position = {
          std::clamp(w1.x + 1, 1, cInv.world.dimensions.x - 2), w1.y, w1.z};
      const auto invAlly = selectFullWizardTacticalPlan(
          cInv, profile, cInv.native.wizards->controllers[1], zeroWait, clearLos);
      require(invAlly.has_value() && invAlly->spell == 85u && invAlly->target == 3u,
              "0x0045b690: Invisibility must evaluate and admit moving non-caster allies");

      // Iron Skin (74): rejects when all visible enemies are outside max(SPELL[93..95].Range)
      // (no global enemy fallback).
      cs::Continuation cIs = baseC;
      prepWizardOnlySpell(cIs, 74u);
      const int farX = (w1.x < cIs.world.dimensions.x / 2)
                           ? std::min(cIs.world.dimensions.x - 2, w1.x + 28)
                           : std::max(1, w1.x - 28);
      cIs.world.creatures[2].ai.visible[1] = 30;
      cIs.world.creatures[2].ai.position = {farX, w1.y, w1.z};
      for (unsigned slot : {3u, 4u})
        cIs.world.creatures[slot].ai.position = w1;
      const auto isFar = selectFullWizardTacticalPlan(
          cIs, profile, cIs.native.wizards->controllers[1], zeroWait, clearLos);
      require(!isFar.has_value(),
              "0x0044f7fe: Iron Skin must skip allies when no opponents exist within local observation range");
    }
  }
}

void testChasedRivalWizardCastsInsteadOfEndlessRetreat(
    const std::filesystem::path &installRoot) {
  // Regression for Celtic 1 Camulos endless-retreat cast lockout:
  // Camulos (Wizards/Celtic11.wzd) has Retreat=100, AggressiveAttack=100,
  // and START_SPELLS={11, 10, 71} (Skeleton, Redcap, Fireball).
  // When Cornelius chases him inside HTH FearHate_Matrix=-9 radius (9 tiles),
  // Camulos must yield from autonomous fear retreat (behavior==11, substate==2)
  // and Kind-12 strategic retreat (even below 35% HP) to actually cast spells.
  auto runChaseScenario = [&](unsigned rivalHpPercent, const char *label) {
    RealmBattleRequest req;
    req.enablePe32DualOwnerBrain = false;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = allCreatureSpecies();
    req.poolCapacity = 16;
    req.startingMana = 200;
    req.humanPlayer = true;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.playerWizardPath = "Wizards/_start.wzd";
    req.enemyWizardPath = "Wizards/Celtic11.wzd";
    req.useAuthenticEnemySpellbook = true;
    req.difficulty = 1u;

    const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));
    auto live = createLive(profile, rivalHpPercent == 100u ? 101u : 102u);
    live.mutate([&](cs::Continuation &c) {
      cs::NativeCreatureGeometry geom(c, profile.native);
      auto &w0 = c.world.creatures.at(0u);
      auto &w1 = c.world.creatures.at(1u);
      // Place Cornelius 4 tiles from Camulos on a legal walkable stand with clear LOS.
      const auto cPos = w1.ai.position;
      cs::model::Cell chasePos = w0.ai.position;
      for (int dist = 3; dist <= 6; ++dist) {
        const std::array<cs::model::Cell, 4> probes{{
            {cPos.x + dist, cPos.y, cPos.z},
            {cPos.x - dist, cPos.y, cPos.z},
            {cPos.x, cPos.y + dist, cPos.z},
            {cPos.x, cPos.y - dist, cPos.z},
        }};
        bool found = false;
        for (const auto &p : probes) {
          if (p.x >= 2 && p.x < c.world.dimensions.x - 2 && p.y >= 2 &&
              p.y < c.world.dimensions.y - 2 && geom.legal(w0, p) &&
              geom.ground(w0, p)) {
            chasePos = p;
            found = true;
            break;
          }
        }
        if (found)
          break;
      }
      geom.reserve(w0, w0.ai.position, false);
      w0.ai.position = chasePos;
      w0.destination = chasePos;
      w0.ai.home = chasePos;
      w0.ai.motion = false;
      w0.finePosition = {chasePos.x * 32, chasePos.y * 32, chasePos.z * 16};
      geom.reserve(w0, chasePos, true);

      w1.ai.health = std::max(1u, (w1.ai.maximumHealth * rivalHpPercent) / 100u);
      w0.ai.visible[1] = 30u;
      w1.ai.visible[0] = 30u;
      c.native.wizards->admission.resource.at(1u) =
          c.native.wizards->controllers.at(1u).maximumMana * 256u;
    });

    const unsigned castsBefore = live.continuation().native.wizards->casts;
    for (int t = 0; t < 120; ++t) {
      if (t % 4 == 0) {
        const auto &cur = live.continuation();
        if (cur.world.creatures.at(0u).ai.active &&
            cur.world.creatures.at(0u).ai.health > 0u &&
            cur.world.creatures.at(1u).ai.active &&
            cur.world.creatures.at(1u).ai.health > 0u) {
          const auto camPos = cur.world.creatures.at(1u).ai.position;
          live.command({{0u, cur.generations.at(0u)},
                        mnm::game::CreatureOrderKind::move,
                        {camPos.x, camPos.y, camPos.z},
                        {}});
        }
      }
      live.step();
      if (live.continuation().native.wizards->casts > castsBefore)
        break;
    }
    if (live.continuation().native.wizards->casts <= castsBefore) {
      const auto &cur = live.continuation();
      const auto &w1 = cur.world.creatures.at(1u);
      const auto &ctrl = cur.native.wizards->controllers.at(1u);
      std::string learnedList;
      for (unsigned sp = 0; sp < ctrl.learned.size(); ++sp)
        if (ctrl.learned[sp])
          learnedList += std::to_string(sp) + ",";
      std::string diag = "Chased Camulos (" + std::string(label) +
                         ") remained locked in endless retreat without casting any spell"
                         " [beh=" + std::to_string(w1.ai.behavior) +
                         " sub=" + std::to_string(w1.substate) +
                         " act=" + std::to_string(w1.ai.action) +
                         " mot=" + std::to_string(w1.ai.motion) +
                         " res=" + std::to_string(cur.native.wizards->admission.resource.at(1u)) +
                         " dec=" + std::to_string(cur.native.wizards->decisions) +
                         " ref=" + std::to_string(cur.native.wizards->refusedCasts) +
                         " active=" + (ctrl.active ? std::to_string(ctrl.active->spell) : "none") +
                         " learned=" + learnedList +
                         " vis0=" + std::to_string(cur.world.creatures.at(0u).ai.visible[1]) +
                         " ownerCtrl1=" + std::to_string(cur.environment.ownerController[1]) + "]";
      throw std::runtime_error(diag);
    }
  };

  runChaseScenario(100u, "full HP autonomous fear retreat");
  runChaseScenario(25u, "low HP <35% Kind-12 + fear retreat");
}

void testPe32CfgGuard512bWave2CombatDoorsQbParity(const std::filesystem::path &installRoot) {
  // 1. GAP-512B-45 (0x00516220 Creature::SelectImmediateOpponent): bestScore = -1 admits score == 0.
  {
    namespace rc = mnm::reconstruction::combat;
    rc::AutonomousWorld world;
    world.dimensions = {16, 16, 8};
    // relation == 0 means hostile; 1 means allied.
    world.relation[0][0] = 1u;
    world.relation[1][1] = 1u;
    world.relation[0][1] = 0u;
    world.relation[1][0] = 0u;

    rc::AutonomousCreature actor;
    actor.ai.slot = 0u;
    actor.ai.active = true;
    actor.ai.owner = 0;
    actor.ai.type = 1u;
    actor.ai.position = {5, 5, 1};
    actor.ai.health = 500;
    actor.ai.maximumHealth = 500;

    rc::AutonomousCreature enemy;
    enemy.ai.slot = 1u;
    enemy.ai.active = true;
    enemy.ai.owner = 1;
    enemy.ai.type = 1u;
    enemy.ai.position = {6, 5, 1};
    enemy.ai.health = 500;
    enemy.ai.maximumHealth = 500;
    enemy.ai.visible[0] = 30;
    // score == 0: health >= 500 (max(0,500-hp)==0), hth == 0, non-wizard (0), rng == 0.
    world.creatures = {actor, enemy};

    rc::AiGeometry geom;
    geom.reach = [](const rc::AutonomousCreature &, const rc::AutonomousCreature &,
                    rc::Cell) { return true; };
    geom.hazardous = [](const rc::AutonomousCreature &, rc::Cell) { return false; };
    geom.legal = [](const rc::AutonomousCreature &, rc::Cell, rc::Cell, unsigned) {
      return true;
    };
    geom.lineOfSight = [](const rc::AutonomousCreature &, rc::Cell) { return true; };
    const bool picked = rc::immediateOpponent(
        world.creatures[0], world, geom, []() -> std::uint32_t { return 0u; });
    require(picked && world.creatures[0].ai.target == 1,
            "GAP-512B-45 (0x00516220): bestScore=-1 must admit valid enemy with score == 0");
  }

  // 2. GAP-512B-10 (0x005164f0 FindRangedOpponent), GAP-512B-11 (0x00515620 HasClearShot visibility),
  //    and GAP-512B-16 (0x00466f40 Thor's Hammer visibility + LOS guard).
  {
    RealmBattleRequest req;
    req.enablePe32DualOwnerBrain = false;
    req.realm = "Celtic/Plains";
    req.section = "CPsec01";
    req.summonRoster = {1u, 9u}; // Brownie(1), Elf(9, ranged)
    req.initialGuards = {{9u, 0u}, {1u, 1u}};
    req.poolCapacity = 8;
    req.startingMana = 200;
    req.humanPlayer = true;
    const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));
    auto profPtr = std::make_shared<Profile>(profile);
    cs::Continuation c = profile.initial;

    // Position Elf (slot 2, owner 0) and enemy Brownie (slot 3, owner 1) 2 tiles apart in open air
    // with Brownie stamped into cell occupancy so 0x004e1740 projectile collision sees it.
    auto &elf = c.world.creatures[2];
    auto &brownie = c.world.creatures[3];
    const auto p0 = elf.ai.position;
    const auto dims = c.world.dimensions;
    const int bx = std::clamp(p0.x + 2, 1, dims.x - 2);
    brownie.ai.position = {bx, p0.y, p0.z};
    brownie.finePosition = {brownie.ai.position.x * 32, brownie.ai.position.y * 32,
                            brownie.ai.position.z * 16};
    elf.finePosition = {p0.x * 32, p0.y * 32, p0.z * 16};
    for (int x = std::min(p0.x, bx); x <= std::max(p0.x, bx); ++x) {
      for (int dz = 0; dz < 4 && p0.z + dz < dims.z; ++dz) {
        const std::size_t idx =
            (std::size_t(p0.z + dz) * std::size_t(dims.y) + std::size_t(p0.y)) *
                std::size_t(dims.x) +
            std::size_t(x);
        if (idx < c.native.cells.size()) {
          c.native.cells[idx].kind = 0u;
          c.native.cells[idx].flags &= std::uint16_t(~0x4000u);
          if (x == bx && dz < int(brownie.height))
            c.native.cells[idx].occupant = std::uint16_t(brownie.ai.slot + 1u);
        }
      }
    }
    elf.rangedDistance = 320;
    elf.mode = 0u;
    elf.blockDE3 = 0u;
    elf.cooldown = 0;

    combat_detail::Combat combat(c, profPtr);
    const unsigned spell = combat.effectiveRangedSpell(elf);
    require(spell != 0u, "Elf must have an active rangedSpell");

    // GAP-512B-11: invisible target (visible[owner] == 0) must fail rangedInRange & FindRangedOpponent.
    brownie.ai.visible[0] = 0;
    c.world.creatures[1].ai.visible[0] = 0; // hide rival wizard too
    require(!combat.rangedInRange(elf, brownie, 320u),
            "GAP-512B-11 (0x00515620): rangedInRange must reject target with visible[owner] == 0");
    require(combat.bestRangedOpponentSlot(elf, spell) == -1,
            "GAP-512B-11: FindRangedOpponent must reject invisible targets");

    // Make enemy Brownie visible -> rangedInRange & FindRangedOpponent succeed.
    brownie.ai.visible[0] = 30;
    require(combat.rangedInRange(elf, brownie, 320u),
            "GAP-512B-11: rangedInRange must accept visible in-range target with clear LOS");
    require(combat.bestRangedOpponentSlot(elf, spell) == 3,
            "GAP-512B-10: FindRangedOpponent must pick visible enemy Elf target");

    // GAP-512B-10 pre-scan guards: mode != 0, blockDE3 != 0, levitated non-flier must reject.
    elf.mode = 2u;
    require(combat.bestRangedOpponentSlot(elf, spell) == -1,
            "GAP-512B-10 (0x00516512): mode != 0 must block FindRangedOpponent");
    elf.mode = 0u;
    elf.blockDE3 = 1u;
    require(combat.bestRangedOpponentSlot(elf, spell) == -1,
            "GAP-512B-10 (0x00516549): blockDE3 != 0 must block FindRangedOpponent");
    elf.blockDE3 = 0u;
    elf.form = 1u;
    elf.formCapability = 0u;
    elf.animationKind = 0u;
    require(combat.bestRangedOpponentSlot(elf, spell) == -1,
            "GAP-512B-10 (0x00516523): levitated non-flier must block FindRangedOpponent");
    elf.form = 0u;

    // GAP-512B-16 (0x00466f40 Thor's Hammer): enemy with visible[owner] == 0 must not be hit!
    auto live = createLive(profile, 91u);
    const auto wizPos = live.continuation().world.creatures.at(0).ai.position;
    live.mutate([&](cs::Continuation &cont) {
      auto &eg = cont.world.creatures.at(3);
      eg.ai.position = {std::clamp(wizPos.x + 2, 1, cont.world.dimensions.x - 2),
                        wizPos.y, wizPos.z};
      eg.finePosition = {eg.ai.position.x * 32, eg.ai.position.y * 32, eg.ai.position.z * 16};
      eg.ai.health = eg.ai.maximumHealth;
      cs::NativeWorldObject obj;
      obj.position = wizPos;
      obj.category = cs::NativeWorldObjectKind::manaArtifact;
      obj.objectType = 10u; // Thor's Hammer
      obj.active = true;
      addWorldObject(cont, obj);
    });
    (void)live.step(); // pick up hammer
    unsigned hammerSlot = UINT32_MAX;
    for (unsigned idx = 0u; idx < live.continuation().world.creatures.at(0).inventory.size(); ++idx) {
      const auto &slot = live.continuation().world.creatures.at(0).inventory[idx];
      if (slot.available && slot.count > 0u && slot.kind == 10u) {
        hammerSlot = idx;
        break;
      }
    }
    require(hammerSlot != UINT32_MAX, "Thor's Hammer picked up for GAP-512B-16 test");
    live.mutate([&](cs::Continuation &cont) {
      cont.world.creatures.at(3).ai.health = cont.world.creatures.at(3).ai.maximumHealth;
      cont.world.creatures.at(3).ai.visible[0] = 0; // unseen by wizard 0
    });
    const unsigned unseenHpBefore = live.continuation().world.creatures.at(3).ai.health;
    require(activateInventoryArtifact(live, profile, 0u, hammerSlot),
            "Thor's Hammer activated for unseen-target guard test");
    require(live.continuation().world.creatures.at(3).ai.health == unseenHpBefore,
            "GAP-512B-16 (0x00466f40): Thor's Hammer must not damage enemies unseen by caster");
  }

  // 3. GAP-512B-18 (0x004f06b0 Map::DeployPlacesOfPower): QuickBattle mode redirects chance == 100
  //    PoP markers into the optional weighted pool, so quickBattlePlacesOfPower = 0 spawns 0 PoPs.
  {
    RealmBattleRequest qbReq;
    qbReq.enablePe32DualOwnerBrain = false;
    qbReq.realm = "Celtic/Plains";
    qbReq.section = "CPsec01";
    qbReq.summonRoster = {1u};
    qbReq.poolCapacity = 6;
    qbReq.startingMana = 120;
    qbReq.quickBattlePlacesOfPower = 0u;
    const Profile qbZero = decodeInputs(loadRealmBattleInputs(installRoot, qbReq));
    require(qbZero.mps.has_value() && qbZero.mps->powerPoints.empty(),
            "GAP-512B-18 (0x004f06b0): QuickBattle quickBattlePlacesOfPower=0 must place 0 PoPs even when map has chance==100 markers");

    qbReq.quickBattlePlacesOfPower = 3u;
    const Profile qbThree = decodeInputs(loadRealmBattleInputs(installRoot, qbReq));
    require(qbThree.mps.has_value() && !qbThree.mps->powerPoints.empty() &&
                qbThree.mps->powerPoints.size() <= 3u,
            "GAP-512B-18 (0x004f06b0): QuickBattle quickBattlePlacesOfPower=3 must respect cap");
  }
}

void testHighValueLiveAiTailsParity(const std::filesystem::path &installRoot) {
  const auto zeroWait = [](unsigned, unsigned, unsigned) -> int { return 0; };
  const auto clearLos = [](unsigned, unsigned) -> bool { return true; };

  RealmBattleRequest req;
  req.enablePe32DualOwnerBrain = false;
  req.realm = "Celtic/Forest";
  req.section = "CFsec01";
  req.summonRoster = {1u, 10u, 21u};
  req.initialGuards = {{10u, 0u}, {10u, 0u}, {10u, 1u}};
  req.poolCapacity = 16;
  req.startingMana = 200;
  req.humanPlayer = true;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = true;
  req.difficulty = 3u;
  const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));
  const auto baseLive = createLive(profile, 417u);
  const auto &baseC = baseLive.continuation();

  auto prepWizardOnlySpell = [&](cs::Continuation &c, unsigned spellId) {
    auto &ws = *c.native.wizards;
    auto &ctrl = ws.controllers[1];
    ctrl.learned.fill(false);
    ctrl.learned[spellId] = true;
    ws.admission.resource[1] = 200u * 256u;
    ctrl.spellbook.aggressiveAttack = 100;
    ctrl.spellbook.cautiousAttack = 100;
    ctrl.spellbook.protectWizard = 100;
    ctrl.spellbook.evadeDetection = 100;
    ctrl.spellbook.retreat = 100;
    for (auto &cr : c.world.creatures)
      cr.ai.visible[1] = 0;
  };

  // 1. 0x0044b260 G04 (Subversion): active Invisibility (+0x8c) and Haste (+0x778)
  //    must add 4 * (SPELL[85/82].ManaCost * chance) / 100 bonus to Subversion target benefit.
  {
    cs::Continuation c = baseC;
    prepWizardOnlySpell(c, 54u);
    const auto w1Pos = c.world.creatures[1].ai.position;
    const auto dims = c.world.dimensions;
    // Slots 2 and 3 are identical owner-0 Redcaps; place both symmetrically 4 tiles from Wizard 1.
    auto &eA = c.world.creatures[2];
    auto &eB = c.world.creatures[3];
    require(eA.ai.owner == 0 && eB.ai.owner == 0 && eA.ai.type == eB.ai.type,
            "expected two identical enemy Redcaps in slots 2 and 3");
    eA.ai.position = {(w1Pos.x + 4) % dims.x, w1Pos.y, w1Pos.z};
    eB.ai.position = {(w1Pos.x + dims.x - 4) % dims.x, w1Pos.y, w1Pos.z};
    eA.ai.health = eA.ai.maximumHealth;
    eB.ai.health = eB.ai.maximumHealth;
    eA.ai.visible[1] = 30;
    eB.ai.visible[1] = 30;
    eA.specialVision = 0u;
    eB.specialVision = 0u;
    c.maintenance[2].status778 = 0u;
    c.maintenance[3].status778 = 0u;
    c.execution[2].mitigation90 = 0u;
    c.execution[3].mitigation90 = 0u;
    c.maintenance[2].timer94 = 0u;
    c.maintenance[3].timer94 = 0u;

    // Baseline: both unbuffed; give eB Invisibility (+0x8c) -> Wizard 1 must prefer eB (slot 3).
    eB.specialVision = 200u;
    const auto invisPlan = selectFullWizardTacticalPlan(
        c, profile, c.native.wizards->controllers[1], zeroWait, clearLos);
    require(invisPlan.has_value() && invisPlan->spell == 54u && invisPlan->target == 3u,
            "0x0044b4f6 G04: Subversion must prefer enemy buffed with Invisibility (+0x8c)");

    // Clear Invisibility, give eB Haste (+0x778) -> Wizard 1 must prefer eB (slot 3).
    eB.specialVision = 0u;
    c.maintenance[3].status778 = 200u;
    const auto hastePlan = selectFullWizardTacticalPlan(
        c, profile, c.native.wizards->controllers[1], zeroWait, clearLos);
    require(hastePlan.has_value() && hastePlan->spell == 54u && hastePlan->target == 3u,
            "0x0044b53a G04: Subversion must prefer enemy buffed with Haste (+0x778)");

    // Clear Haste, give eB Iron Skin (+0x90) -> Wizard 1 must prefer eB (slot 3).
    c.maintenance[3].status778 = 0u;
    c.execution[3].mitigation90 = 200u;
    const auto ironPlan = selectFullWizardTacticalPlan(
        c, profile, c.native.wizards->controllers[1], zeroWait, clearLos);
    require(ironPlan.has_value() && ironPlan->spell == 54u && ironPlan->target == 3u,
            "0x0044b4dc G04: Subversion must prefer enemy buffed with Iron Skin (+0x90)");
  }

  // 2. 0x0045cb40 G05 (Blood Lust): unthreatened ally flips seed from -0.6 to +0.6
  //    iff caster's active task is Kind 6 (not target's engaged/behavior == 3).
  {
    cs::Continuation c = baseC;
    prepWizardOnlySpell(c, 42u);
    const auto w1Pos = c.world.creatures[1].ai.position;
    const auto dims = c.world.dimensions;
    auto &ally = c.world.creatures[4]; // owner-1 Redcap
    auto &enemy = c.world.creatures[2]; // owner-0 Redcap
    require(ally.ai.owner == 1 && enemy.ai.owner == 0,
            "expected owner-1 ally in slot 4 and owner-0 enemy in slot 2");
    ally.ai.position = {(w1Pos.x + 1) % dims.x, w1Pos.y, w1Pos.z};
    ally.ai.visible[1] = 30;
    // Place enemy 10 tiles away (> 6 threat radius so allyThreats is empty).
    enemy.ai.position = {(w1Pos.x + 10) % dims.x, w1Pos.y, w1Pos.z};
    enemy.ai.visible[1] = 30;
    c.maintenance[4].timer94 = 0u;
    // Even if ally has engaged=1 & behavior=3, without Kind-6 task on caster seed stays -0.6.
    ally.ai.engaged = 1u;
    ally.ai.behavior = 3u;
    c.native.wizards->strategic.orders.clear();
    const auto withoutKind6 = selectFullWizardTacticalPlan(
        c, profile, c.native.wizards->controllers[1], zeroWait, clearLos);

    // Clear ally engaged/behavior, attach Kind-6 Aggressive Attack order to caster (slot 1):
    // seed must flip to +0.6, strictly increasing Blood Lust score!
    ally.ai.engaged = 0u;
    ally.ai.behavior = 1u;
    cs::NativeStrategicOrder ord{};
    ord.source = 1u;
    ord.owner = 1u;
    ord.kind = 6u;
    ord.serial = 4206u;
    ord.started = c.native.wizards->tick;
    ord.expires = c.native.wizards->tick + 200u;
    ord.destination = enemy.ai.position;
    ord.members = {1u, 4u};
    c.native.wizards->strategic.orders.push_back(ord);
    const auto withKind6 = selectFullWizardTacticalPlan(
        c, profile, c.native.wizards->controllers[1], zeroWait, clearLos);
    require(withKind6.has_value() && withKind6->spell == 42u && withKind6->target == 4u,
            "0x0045ce50 G05: Blood Lust must select unthreatened ally when caster has active Kind-6 task");
    require(!withoutKind6.has_value() || withKind6->score > withoutKind6->score + 0.05,
            "0x0045ce50 G05: Blood Lust score must increase when caster has Kind-6 task rather than relying on ally engaged/behavior");
  }

  // 4. Exact Chaos.exe Kind-34 Totem of Life (owner_campaign_summon_effects.cpp:200,
  //    verified live on Greek R2 Aeolus T3): under originalRules, Totem of Life (69)
  //    evaluates strict-owned ownedObservations even when all owned units are at full HP
  //    (hurtAllies == 0) and uses raw PE32 score without non-PE32 defPref bias.
  {
    auto c = profile.initial;
    auto &ctrl = c.native.wizards->controllers[1];
    c.native.wizards->economy.originalRules = true;
    ctrl.learned.fill(false);
    ctrl.learned[69] = true;
    ctrl.maximumMana = 200u;
    c.native.wizards->admission.resource[ctrl.actor] = 200u * 256u;
    for (auto &cr : c.world.creatures) {
      if (cr.ai.active)
        cr.ai.health = cr.ai.maximumHealth;
    }
    for (auto &mt : c.maintenance) {
      mt.status8d5 = 0u;
      mt.status114 = 0u;
    }
    int brainCost = 0;
    const auto plan = selectFullWizardTacticalPlan(
        c, profile, ctrl, zeroWait, clearLos, &brainCost);
    require(plan.has_value() && plan->spell == 69u,
            "owner_campaign_summon_effects.cpp: originalRules Totem of Life (69) must evaluate ownedObservations even with hurtAllies == 0");
    require(brainCost >= 2,
            "Totem of Life (69) + Mana Reserve (59) must accrue >= 2 Brain 1 planning units");
  }

  // 5. Exact Chaos.exe owner_campaign_summon.cpp:200 (0x004426d0 -> 0x0057b915):
  //    when an AI wizard casts a self-aim summon under originalRules with no visible
  //    enemies on open terrain, ET 6 throws toward caster.finePosition (NW tile corner
  //    x*32, y*32, z*16) and lands on the NW neighbor (x-1, y-1, z or z-1) within 2-3 ticks.
  {
    RealmBattleRequest plainsReq;
    plainsReq.enablePe32DualOwnerBrain = false;
    plainsReq.realm = "Celtic/Plains";
    plainsReq.section = "CPsec01";
    plainsReq.summonRoster = {1u};
    plainsReq.poolCapacity = 8;
    plainsReq.startingMana = 200;
    plainsReq.humanPlayer = true;
    plainsReq.enableFullSpellbook = true;
    plainsReq.enableStrategicAI = false;
    plainsReq.difficulty = 3u;
    const Profile plainsProfile = decodeInputs(loadRealmBattleInputs(installRoot, plainsReq));
    const unsigned summonSp = 1u; // Brownie
    auto liveSummon = createLive(plainsProfile, 417u);
    cs::model::Cell w1Pos{};
    cs::model::Extent dims{};
    std::vector<bool> initiallyActive;
    liveSummon.mutate([&](cs::Continuation &c) {
      prepWizardOnlySpell(c, summonSp);
      c.native.wizards->economy.originalRules = true;
      dims = c.world.dimensions;
      w1Pos = c.world.creatures[1].ai.position;
      initiallyActive.resize(c.world.creatures.size(), false);
      for (std::size_t si = 0u; si < c.world.creatures.size(); ++si) {
        initiallyActive[si] = c.world.creatures[si].ai.active;
        c.world.creatures[si].ai.visible[1] = 0;
      }
      c.native.wizards->admission.profiles[1].known[summonSp] = 1u;
      c.native.wizards->controllers[1].spellbook.enabled = true;
      c.native.wizards->controllers[1].spellbook.controlLimit = 10u;
      c.native.wizards->controllers[1].nextThink = 0u;
      c.native.wizards->strategic.enabled = false;
    });
    const auto wrapCoord = [](int v, int span) {
      int r = v % span;
      return r < 0 ? r + span : r;
    };
    const int expectedNwX = wrapCoord(w1Pos.x - 1, dims.x);
    const int expectedNwY = wrapCoord(w1Pos.y - 1, dims.y);
    int castTick = -1;
    int landTick = -1;
    cs::model::Cell landPos{};
    for (int t = 0; t < 20; ++t) {
      liveSummon.mutate([](cs::Continuation &c) {
        for (auto &cr : c.world.creatures)
          cr.ai.visible[1] = 0;
      });
      liveSummon.step();
      const auto &cur = liveSummon.continuation();
      if (castTick < 0 && cur.native.wizards->casts > 0u)
        castTick = t;
      for (std::size_t si = 2u; si < cur.world.creatures.size(); ++si) {
        const auto &cr = cur.world.creatures[si];
        if (!initiallyActive[si] && cr.ai.active && cr.ai.health > 0 &&
            cr.ai.owner == 1 && cr.ai.type == summonSp) {
          landTick = t;
          landPos = cr.ai.position;
          break;
        }
      }
      if (landTick >= 0)
        break;
    }
    require(castTick >= 0 && landTick >= 0,
            "AI self-aim summon must cast and land under originalRules");
    require(landTick - castTick <= 3,
            "owner_campaign_summon.cpp:200 NW-corner self-aim throw must land within 2-3 ticks");
    require(landPos.x == expectedNwX && landPos.y == expectedNwY &&
                (landPos.z == w1Pos.z || landPos.z == w1Pos.z - 1),
            "owner_campaign_summon.cpp:200 NW-corner self-aim throw must land on (x-1, y-1, z or z-1)");

    // 6. Exact Chaos.exe Brain 0 multi-tick regional search (0x0046b5e3 -> 0x00415c40)
    //    + ET 8 materialization window: a freshly summoned creature stays idle
    //    (behavior == 1) on the ticks immediately after landing before committing a
    //    strategic order (celtic1_camulos_rival_ai T4->T8 EXACT_MATCH, T15 move).
    {
      RealmBattleRequest stratReq = plainsReq;
      stratReq.enableStrategicAI = true;
      const Profile stratProfile = decodeInputs(loadRealmBattleInputs(installRoot, stratReq));
      auto liveBrain0 = createLive(stratProfile, 417u);
      std::vector<bool> initAct;
      liveBrain0.mutate([&](cs::Continuation &c) {
        prepWizardOnlySpell(c, summonSp);
        c.native.wizards->economy.originalRules = true;
        // Keep wizard 1 sight range narrow so ownerKnowledge stays empty (no visible hostiles).
        if (c.native.ownerVisibility) {
          for (auto &def : c.native.ownerVisibility->definitions)
            def.range = 1;
        }
        initAct.resize(c.world.creatures.size(), false);
        for (std::size_t si = 0u; si < c.world.creatures.size(); ++si) {
          initAct[si] = c.world.creatures[si].ai.active;
          c.world.creatures[si].ai.visible[1] = 0;
        }
        c.native.wizards->admission.profiles[1].known[summonSp] = 1u;
        c.native.wizards->controllers[1].spellbook.enabled = true;
        c.native.wizards->controllers[1].spellbook.controlLimit = 10u;
        c.native.wizards->controllers[1].spellbook.occupyPowerPoint = 120;
        c.native.wizards->controllers[1].spellbook.scout = 90;
        c.native.wizards->controllers[1].nextThink = 0u;
        c.native.wizards->strategic.enabled = true;
      });
      unsigned spawnedSlot = UINT32_MAX;
      int spawnTick = -1;
      for (int t = 0; t < 20; ++t) {
        liveBrain0.mutate([](cs::Continuation &c) {
          for (auto &cr : c.world.creatures)
            cr.ai.visible[1] = 0;
        });
        liveBrain0.step();
        const auto &cur = liveBrain0.continuation();
        for (std::size_t si = 2u; si < cur.world.creatures.size(); ++si) {
          const auto &cr = cur.world.creatures[si];
          if (!initAct[si] && cr.ai.active && cr.ai.health > 0 &&
              cr.ai.owner == 1 && cr.ai.type == summonSp) {
            spawnedSlot = unsigned(si);
            spawnTick = t;
            break;
          }
        }
        if (spawnedSlot != UINT32_MAX)
          break;
      }
      require(spawnedSlot != UINT32_MAX && spawnTick >= 0,
              "Brain 0 multi-tick test must summon a creature");
      for (int dt = 1; dt <= 4; ++dt) {
        liveBrain0.mutate([](cs::Continuation &c) {
          for (auto &cr : c.world.creatures)
            cr.ai.visible[1] = 0;
        });
        liveBrain0.step();
        const auto &cur = liveBrain0.continuation();
        const auto &cr = cur.world.creatures.at(spawnedSlot);
        require(cr.ai.behavior == 1u,
                "Freshly summoned AI creature must stay idle (behavior==1) during initial Brain 0 multi-tick window");
      }
      bool committedLater = false;
      for (int dt = 5; dt <= 20; ++dt) {
        liveBrain0.mutate([](cs::Continuation &c) {
          for (auto &cr : c.world.creatures)
            cr.ai.visible[1] = 0;
        });
        liveBrain0.step();
        const auto &cur = liveBrain0.continuation();
        if (cur.world.creatures.at(spawnedSlot).ai.behavior == 2u ||
            cur.native.wizards->strategic.kind8Installs > 0u ||
            cur.native.wizards->strategic.kind11Installs > 0u) {
          committedLater = true;
          break;
        }
      }
      require(committedLater,
              "Freshly summoned AI creature must commit its strategic order after Brain 0 multi-tick window finishes");
    }

    // 7. Exact Chaos.exe 0x0057b710 / 0x0057c730: under originalRules, an AI wizard
    //    can cast while actively walking (a.ai.motion != 0), matching live Wine Greek R1
    //    Lucan casting during b11 PoP walks instead of blocking until arrival.
    {
      auto liveWalkCast = createLive(plainsProfile, 417u);
      cs::model::Cell walkDest{};
      bool foundDest = false;
      liveWalkCast.mutate([&](cs::Continuation &c) {
        c.native.wizards->economy.originalRules = true;
        c.native.wizards->controllers[1].learned.fill(false);
        c.native.wizards->controllers[1].nextThink = 999u;
        c.native.wizards->strategic.enabled = false;
        cs::NativeCreatureGeometry geom(c, plainsProfile.native);
        const auto &w1 = c.world.creatures[1];
        const auto d = c.world.dimensions;
        for (int dy = -4; dy <= 4 && !foundDest; ++dy) {
          for (int dx = -4; dx <= 4 && !foundDest; ++dx) {
            if (std::max(std::abs(dx), std::abs(dy)) < 3)
              continue;
            cs::model::Cell cand{(w1.ai.position.x + dx + d.x) % d.x,
                                 (w1.ai.position.y + dy + d.y) % d.y,
                                 w1.ai.position.z};
            if (geom.legal(w1, cand) && geom.ground(w1, cand)) {
              walkDest = cand;
              foundDest = true;
            }
          }
        }
        require(foundDest, "walking-cast test requires reachable destination");
        auto &ws = *c.native.wizards;
        ws.strategic.enabled = true;
        cs::NativeStrategicOrder ord;
        ord.source = 0x8000u + 1u;
        ord.owner = 1u;
        ord.kind = 11u;
        ord.serial = 0x80000011u;
        ord.started = ws.tick;
        ord.expires = ws.tick + 80u;
        ord.targetIndex = 0u;
        ord.destination = walkDest;
        ord.members = {1u};
        ord.score = 0.60f;
        ws.strategic.orders.push_back(ord);
      });
      bool reachedMotion = false;
      for (int t = 0; t < 15; ++t) {
        liveWalkCast.step();
        if (liveWalkCast.continuation().world.creatures[1].ai.motion != 0u) {
          reachedMotion = true;
          break;
        }
      }
      require(reachedMotion, "walking-cast test wizard must enter real ai.motion != 0");
      liveWalkCast.mutate([&](cs::Continuation &c) {
        c.native.wizards->strategic.enabled = false;
        prepWizardOnlySpell(c, summonSp);
        c.native.wizards->admission.profiles[1].known[summonSp] = 1u;
        c.native.wizards->controllers[1].spellbook.enabled = true;
        c.native.wizards->controllers[1].spellbook.controlLimit = 10u;
        c.native.wizards->controllers[1].nextThink = 0u;
      });
      bool sawCastWhileMoving = false;
      for (int t = 0; t < 10; ++t) {
        const auto &beforeC = liveWalkCast.continuation();
        const bool wasMoving = beforeC.world.creatures[1].ai.motion != 0u;
        const unsigned castsBefore = beforeC.native.wizards->casts;
        liveWalkCast.step();
        const auto &cur = liveWalkCast.continuation();
        if (wasMoving && cur.native.wizards->casts > castsBefore) {
          sawCastWhileMoving = true;
          break;
        }
      }
      require(sawCastWhileMoving,
              "0x0057b710/0x0057c730: AI wizard must be able to cast while walking (ai.motion != 0) under originalRules");
    }

    // 8. Exact PE32 owner_campaign_control_spells.cpp:223 (installCampaignControlLifetime):
    //    Subversion (54) task lifetime is flightTime + 15 (~16 ticks for adjacent target)
    //    rather than the 30-tick fallback, matching live Wine Mordred 17-tick Subversion pacing.
    {
      auto liveSubv = createLive(plainsProfile, 419u);
      liveSubv.mutate([](cs::Continuation &c) {
        c.native.wizards->economy.originalRules = true;
        c.native.wizards->strategic.enabled = false;
        auto &ctrl = c.native.wizards->controllers[1];
        ctrl.learned.fill(false);
        ctrl.learned[54] = true;
        ctrl.spellbook.enabled = true;
        ctrl.spellbook.controlLimit = 10u;
        ctrl.nextThink = 0u;
        c.native.wizards->admission.profiles[1].known[54] = 1u;
        c.native.wizards->admission.resource[1] = ctrl.maximumMana * 256u;
        c.world.creatures[2].ai.visible[1] = 30;
      });
      std::optional<unsigned> subvLifetime;
      for (int t = 0; t < 15; ++t) {
        liveSubv.step();
        const auto &ctrl = liveSubv.continuation().native.wizards->controllers[1];
        if (ctrl.active && ctrl.active->spell == 54u &&
            ctrl.active->expires > ctrl.active->started) {
          subvLifetime = ctrl.active->expires - ctrl.active->started;
          break;
        }
      }
      require(subvLifetime.has_value() && *subvLifetime >= 15u && *subvLifetime <= 24u,
              "Subversion (54) task lifetime must follow PE32 flightTime + 15, not 30-tick fallback");
    }

    // 9. Melee-locked wizard (behavior == 8 or 9, even with engaged == 0) must NOT run
    //    stand-search A* expansions for walk-to-stand spells that execute() immediately aborts.
    {
      auto liveMelee = createLive(plainsProfile, 421u);
      liveMelee.mutate([](cs::Continuation &c) {
        auto &ctrl = c.native.wizards->controllers[1];
        ctrl.learned.fill(false);
        ctrl.learned[71] = true; // Fireball (requires LOS -> triggers stand search if clearShot == false)
        c.native.wizards->admission.resource[1] = ctrl.maximumMana * 256u;
        c.world.creatures[2].ai.visible[1] = 30;
      });
      int idleCost = 0;
      auto idleCont = liveMelee.continuation();
      idleCont.world.creatures[1].ai.behavior = 1u;
      idleCont.world.creatures[1].ai.engaged = 0u;
      const auto idlePlan = selectFullWizardTacticalPlan(
          idleCont, plainsProfile, idleCont.native.wizards->controllers[1],
          [](unsigned, unsigned, unsigned) { return 0; },
          [](unsigned, unsigned) { return false; }, &idleCost);
      for (unsigned meleeBeh : {8u, 9u}) {
        int meleeCost = 0;
        auto meleeCont = liveMelee.continuation();
        meleeCont.world.creatures[1].ai.behavior = meleeBeh;
        meleeCont.world.creatures[1].ai.engaged = 0u;
        const auto meleePlan = selectFullWizardTacticalPlan(
            meleeCont, plainsProfile, meleeCont.native.wizards->controllers[1],
            [](unsigned, unsigned, unsigned) { return 0; },
            [](unsigned, unsigned) { return false; }, &meleeCost);
        require(!meleePlan.has_value(),
                "Melee-locked wizard (behavior 8/9) with blocked LOS must not emit walk-to-stand Fireball");
        require(meleeCost <= idleCost,
                "Melee-locked wizard (behavior 8/9) must skip wasteful stand-search brainCostUnits");
      }
      require(idlePlan.has_value() || idleCost > 1,
              "Idle wizard with blocked LOS should still probe stand search");
    }
  }
}

void testAiDuelFuzzPe32Parity(const std::filesystem::path &installRoot) {
  RealmBattleRequest req;
  req.enablePe32DualOwnerBrain = false;
  req.realm = "Celtic/Forest";
  req.section = "CFsec01";
  req.summonRoster = {10u, 11u};
  req.poolCapacity = 12;
  req.startingMana = 100;
  req.humanPlayer = true;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = true;
  req.playerWizardPath = "Wizards/_start.wzd";
  req.enemyWizardPath = "Wizards/Celtic11.wzd";
  req.useAuthenticEnemySpellbook = true;
  req.difficulty = 1u;
  const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));

  // 1. Transient blast waves (SPELL_62/89) and totems/mist (69/70/77) must NOT trigger
  //    isActorInsideHostileHazard emergency Kind-13 escape, while Fire (58) must.
  {
    auto live = createLive(profile, 4201u);
    live.mutate([&](cs::Continuation &c) {
      const auto w1Pos = c.world.creatures[1].ai.position;
      auto &ef = c.native.wizards->effects.at(0);
      ef = {};
      ef.active = true;
      ef.generation = 1u;
      ef.spell = 89u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::persistentZone;
      ex.owner = 0u;
      ex.source = 0u;
      ex.aim = w1Pos;
      ex.origin = w1Pos;
      ex.radius = 2u;
      ex.remainingTicks = 4u;
      ef.extended = ex;
      require(!isActorInsideHostileHazard(c, 1u, w1Pos),
              "AiDuelParity: transient SPELL_89 blast wave must not trigger isActorInsideHostileHazard");
      ef.spell = 69u;
      require(!isActorInsideHostileHazard(c, 1u, w1Pos),
              "AiDuelParity: SPELL_69 Totem of Life must not trigger isActorInsideHostileHazard");
      ef.spell = 58u;
      require(isActorInsideHostileHazard(c, 1u, w1Pos),
              "AiDuelParity: persistent SPELL_58 Fire must trigger isActorInsideHostileHazard");
    });
  }

  // 2. Exact Chaos.exe 0x00442105..0x00442140 Kind-15 summon capacity gate:
  //    With ownedCombatCount + 2 >= ControlLimit and dangerRatio == 0.0, an enemy
  //    within 10 tiles must NOT bypass the capacity gate under originalRules;
  //    raising ControlLimit so ownedCombatCount + 2 < ControlLimit must admit summoning.
  {
    auto live = createLive(profile, 4202u);
    live.mutate([&](cs::Continuation &c) {
      auto &ws = *c.native.wizards;
      ws.economy.originalRules = true;
      ws.strategic.enabled = false;
      auto &ctrl = ws.controllers.at(1);
      ctrl.spellbook.enabled = true;
      ctrl.learned.fill(false);
      ctrl.learned[11u] = true;
      ws.admission.profiles[1].known.fill(0u);
      ws.admission.profiles[1].known[11u] = 1u;
      ws.admission.resource[1] = 45u * 256u;
      // Place Cornelius within 6 tiles of Camulos (nearbyEnemyThreat == true)
      // while keeping regional dangerRatio == 0.0.
      const auto w1Pos = c.world.creatures[1].ai.position;
      c.world.creatures[0].ai.position = {std::max(2, w1Pos.x - 6), w1Pos.y, w1Pos.z};
      c.world.creatures[0].ai.visible[1] = 30u;
      unsigned allyCount = 0u;
      for (std::size_t i = 2u; i < c.world.creatures.size(); ++i) {
        const auto &cr = c.world.creatures[i];
        if (cr.ai.active && cr.ai.health > 0u && cr.ai.owner == 1 && !cs::model::isWizardKind(cr.ai.kind))
          ++allyCount;
      }
      require(allyCount >= 1u, "AiDuelParity: expected at least one living Camulos combat unit");
      if (c.native.regionalDanger) {
        c.native.regionalDanger->state.dangerTotals.fill(0);
        c.native.regionalDanger->state.deductionTotals.fill(100);
      }
      ctrl.spellbook.controlLimit = allyCount + 2u;
      auto planBlocked = selectFullWizardTacticalPlan(
          c, profile, ctrl,
          [](unsigned, unsigned, unsigned) { return 0; },
          [](unsigned, unsigned) { return true; });
      require(!planBlocked.has_value(),
              "AiDuelParity: 0x00442105 must block Kind-15 summon at count+2 == cap when dangerRatio<0.2");

      ctrl.spellbook.controlLimit = allyCount + 3u;
      auto planAdmitted = selectFullWizardTacticalPlan(
          c, profile, ctrl,
          [](unsigned, unsigned, unsigned) { return 0; },
          [](unsigned, unsigned) { return true; });
      require(planAdmitted.has_value() && planAdmitted->spell == 11u,
              "AiDuelParity: 0x00442105 must admit Kind-15 summon when count+2 < cap");
    });
  }

  // 3. Exact Chaos.exe owner_campaign_bolts.cpp:254 standing-cast gate:
  //    Under originalRules, an AI wizard actively walking (ai.action == 2)
  //    must NOT fire non-summon SPELL_71 Fireball mid-sprint.
  {
    auto live = createLive(profile, 4203u);
    live.mutate([&](cs::Continuation &c) {
      auto &ws = *c.native.wizards;
      ws.economy.originalRules = true;
      ws.controllers[1].learned.fill(false);
      ws.controllers[1].nextThink = 999u;
      const auto &w1 = c.world.creatures[1];
      const auto d = c.world.dimensions;
      cs::NativeCreatureGeometry geom(c, profile.native);
      cs::model::Cell walkDest = w1.ai.position;
      bool foundDest = false;
      for (int dy = -4; dy <= 4 && !foundDest; ++dy) {
        for (int dx = -4; dx <= 4 && !foundDest; ++dx) {
          if (std::max(std::abs(dx), std::abs(dy)) < 3)
            continue;
          cs::model::Cell cand{(w1.ai.position.x + dx + d.x) % d.x,
                               (w1.ai.position.y + dy + d.y) % d.y,
                               w1.ai.position.z};
          if (geom.legal(w1, cand) && geom.ground(w1, cand)) {
            walkDest = cand;
            foundDest = true;
          }
        }
      }
      require(foundDest, "AiDuelParity: walking bolt test requires reachable destination");
      ws.strategic.enabled = true;
      cs::NativeStrategicOrder ord;
      ord.source = 0x8000u + 1u;
      ord.owner = 1u;
      ord.kind = 11u;
      ord.serial = 0x80000012u;
      ord.started = ws.tick;
      ord.expires = ws.tick + 80u;
      ord.targetIndex = 0u;
      ord.destination = walkDest;
      ord.members = {1u};
      ord.score = 0.60f;
      ws.strategic.orders.push_back(ord);
    });
    bool reachedWalk = false;
    for (int t = 0; t < 15; ++t) {
      live.step();
      if (live.continuation().world.creatures[1].ai.action == 2u) {
        reachedWalk = true;
        break;
      }
    }
    require(reachedWalk, "AiDuelParity: walking bolt test wizard must enter ai.action == 2");
    live.mutate([&](cs::Continuation &c) {
      auto &ws = *c.native.wizards;
      ws.strategic.enabled = false;
      auto &ctrl = ws.controllers[1];
      ctrl.learned.fill(false);
      ctrl.learned[71u] = true;
      ws.admission.profiles[1].known.fill(0u);
      ws.admission.profiles[1].known[71u] = 1u;
      ws.admission.resource[1] = 45u * 256u;
      ctrl.nextThink = 0u;
      const auto w1Pos = c.world.creatures[1].ai.position;
      c.world.creatures[0].ai.position = {std::max(2, w1Pos.x - 4), w1Pos.y, w1Pos.z};
      c.world.creatures[0].ai.visible[1] = 30u;
    });
    for (int t = 0; t < 6; ++t) {
      const auto &beforeC = live.continuation();
      const bool walking = beforeC.world.creatures[1].ai.action == 2u;
      const unsigned castsBefore = beforeC.native.wizards->casts;
      live.step();
      const auto &afterC = live.continuation();
      if (walking && afterC.world.creatures[1].ai.action == 2u) {
        require(afterC.native.wizards->casts == castsBefore,
                "AiDuelParity: non-summon SPELL_71 must not fire while walking (action==2) under originalRules");
      }
    }
  }
}

void testSpellAndProjectileGapPe32Parity(const std::filesystem::path &installRoot) {
  namespace g = mnm::game;
  // 1. SpellDef[46/101].Data1 shatter thresholds (0x006B9577=30, 0x006C305E=60) +
  //    RBF-01 strictPe32PestilenceQuirks default=false in native gameplay.
  {
    require(g::kPe32PetrifyShatterThreshold == 30 && g::kPe32FreezeShatterThreshold == 60,
            "SpellGapParity: kPe32PetrifyShatterThreshold/Freeze must match SpellDef.Data1 (30/60)");
    RealmBattleRequest req;
    req.enablePe32DualOwnerBrain = false;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = {5u, 9u, 21u};
    req.poolCapacity = 12;
    req.startingMana = 100;
    req.humanPlayer = true;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = false;
    req.playerWizardPath = "Wizards/_startMEDIEVAL.wzd";
    req.enemyWizardPath = "Wizards/Celtic11.wzd";
    req.difficulty = 1u;
    const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));
    require(!profile.pe32StatusTick.strictPe32PestilenceQuirks,
            "SpellGapParity: RBF-01 strictPe32PestilenceQuirks must default false in native gameplay");
    auto live = createLive(profile, 5201u);
    const auto &ws0 = *live.continuation().native.wizards;
    require(ws0.spellMeta.size() > 101u &&
                ws0.spellMeta[46u].data1 == 30 &&
                ws0.spellMeta[101u].data1 == 60,
            "SpellGapParity: spells.cfg must populate spellMeta[46].data1=30 and [101].data1=60");
  }

  // 2. RBF-01 Pestilence contagion: native default uses neighbor immuneSystem (2 -> 88%),
  //    while strictPe32PestilenceQuirks=true reproduces 0x00507e85 carrier intelligence (50 -> 23%).
  {
    g::simulation::Pe32StatusTickConfig cfg{};
    g::simulation::Pe32CreatureSpeciesTraits carrier{};
    carrier.tileSizeXY = 2;
    carrier.immuneSystem = 2;
    carrier.intelligence = 50;
    const std::vector<g::simulation::Pe32PestilenceNeighbor> neighbors{
        {false, 62, 2},
    };
    g::simulation::Pe32CreatureStatusState stNative{};
    stNative.alive = true;
    stNative.pestilenceActive = true;
    stNative.pestilenceNextTick = 50u;
    const auto outNative = g::simulation::StepPe32PestilenceTick(
        stNative, carrier, cfg, 98u, 59, neighbors, false);
    require(outNative.newlyInfectedIndices.size() == 1u,
            "SpellGapParity: RBF-01 native default must infect low-immuneSystem neighbor on roll 62 < 88");

    g::simulation::Pe32CreatureStatusState stStrict{};
    stStrict.alive = true;
    stStrict.pestilenceActive = true;
    stStrict.pestilenceNextTick = 50u;
    const auto outStrict = g::simulation::StepPe32PestilenceTick(
        stStrict, carrier, cfg, 98u, 59, neighbors, true);
    require(outStrict.newlyInfectedIndices.empty(),
            "SpellGapParity: RBF-01 strictPe32PestilenceQuirks=true must use carrier intelligence (62 >= 23)");
  }

  // 3. Chaos.exe 0x00517750 (Creature::HasValidCachedAttacker) & 0x004f5230 terrain-only
  //    deployment placement: Dragon deployed atop Champ of Chaos shifts horizontally (+1 X)
  //    at z=7 instead of climbing vertically to z=8, and Manticore fires ranged action 8.
  {
    InstalledMissionLoadOptions opts;
    opts.enablePe32DualOwnerBrain = false;
    opts.realm = "Celtic";
    opts.regionId = 1u;
    opts.difficulty = 1u;
    opts.stitchFullRegion = true;
    opts.loadCampaignWizardProfiles = true;
    opts.playerWizardPathOverride = "Wizards/_startMEDIEVAL.wzd";
    opts.scriptOverrideText =
        "[EVENT_1]\r\nValid = True\r\nEventType = DEPLOYMENT\r\nNumberOfActions = 1\r\n"
        "DeployedCharacter = GapChampChaos\r\nDeploymentType = LOCATION\r\n"
        "DeployedArmy = Wandering\r\nTemporary = True\r\n"
        "DeploymentLocation = CF50 Hermes1\r\nCreatureType = 23\r\n\r\n"
        "[EVENT_2]\r\nValid = True\r\nEventType = DEPLOYMENT\r\nNumberOfActions = 1\r\n"
        "DeployedCharacter = GapDragon\r\nDeploymentType = LOCATION\r\n"
        "DeployedArmy = Wandering\r\nTemporary = True\r\n"
        "DeploymentLocation = CF50 Hermes1\r\nCreatureType = 18\r\n";
    auto loaded = loadInstalledCampaignMission(installRoot, opts);
    auto mission = loaded.start(5102u);
    mission.step();
    bool sawDragonAt14_63_7 = false;
    for (const auto &cr : mission.continuation().world.creatures) {
      if (cr.ai.active && cr.ai.type == 18u) {
        require(cr.ai.position.x == 14 && cr.ai.position.y == 63 && cr.ai.position.z == 7,
                "SpellGapParity: 0x004f5230 must place flying Dragon at (14,63,7), not climb to z=8");
        sawDragonAt14_63_7 = true;
        break;
      }
    }
    require(sawDragonAt14_63_7, "SpellGapParity: Dragon must deploy");
  }

  // 4. Chaos.exe 0x00513e40 Petrify shatter destruction (no corpse, no death mana
  //    refund) & 0x0051ff00 Excalibur replacing Scythian Bow (cancels draw-delayed arrow).
  {
    RealmBattleRequest req;
    req.enablePe32DualOwnerBrain = false;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = {5u, 9u};
    req.initialGuards = {{9u, 1u}};
    req.poolCapacity = 12;
    req.startingMana = 150;
    req.humanPlayer = true;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = false;
    req.playerWizardPath = "Wizards/_startMEDIEVAL.wzd";
    req.enemyWizardPath = "Wizards/Celtic11.wzd";
    req.difficulty = 1u;
    const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));
    auto live = createLive(profile, 5204u);

    // 4a. Petrified Manticore taking < 30 defendedDamage takes 0 HP; taking >= 30
    //     shatters via 0x00513e40 without leaving a corpse or paying death mana.
    unsigned manticoreSlot = UINT32_MAX;
    unsigned wizManaBefore = 0u;
    live.mutate([&](cs::Continuation &c) {
      for (auto &cr : c.world.creatures) {
        if (cr.ai.active && cr.ai.type == 9u && cr.ai.owner == 1) {
          manticoreSlot = cr.ai.slot;
          cr.mode = 1u; // Petrified (SpellDef[46].Data1 = 30)
          break;
        }
      }
      require(manticoreSlot != UINT32_MAX, "SpellGapParity: expected enemy Manticore");
      auto &ws = *c.native.wizards;
      ws.admission.resource[0] = 50u * 256u;
      wizManaBefore = ws.admission.resource[0];
      // Direct lightning hit of 20 (< 30 threshold): must deal 0 HP to Petrified Manticore.
      auto &weakBolt = ws.effects.at(0);
      weakBolt = {};
      weakBolt.active = true;
      weakBolt.generation = 1u;
      weakBolt.spell = 100u;
      weakBolt.extended = cs::NativeExtendedEffect{};
      weakBolt.extended->kind = cs::NativeExtendedEffectKind::lightning;
      weakBolt.extended->source = 0u;
      weakBolt.extended->target = manticoreSlot;
      weakBolt.extended->owner = 0u;
      weakBolt.extended->damage = 20;
      weakBolt.extended->remainingTicks = 2u;
    });
    live.step();
    {
      const auto &m = live.continuation().world.creatures[manticoreSlot];
      require(m.ai.active && m.ai.health == m.ai.maximumHealth,
              "SpellGapParity: Petrified creature below threshold (20 < 30) must take 0 damage");
    }
    live.mutate([&](cs::Continuation &c) {
      auto &ws = *c.native.wizards;
      ws.admission.resource[0] = wizManaBefore;
      // Direct lightning hit of 70 (>= 30 threshold): must shatter via 0x00513e40.
      auto &shatterBolt = ws.effects.at(0);
      shatterBolt = {};
      shatterBolt.active = true;
      shatterBolt.generation = 2u;
      shatterBolt.spell = 100u;
      shatterBolt.extended = cs::NativeExtendedEffect{};
      shatterBolt.extended->kind = cs::NativeExtendedEffectKind::lightning;
      shatterBolt.extended->source = 0u;
      shatterBolt.extended->target = manticoreSlot;
      shatterBolt.extended->owner = 0u;
      shatterBolt.extended->damage = 70;
      shatterBolt.extended->remainingTicks = 2u;
    });
    live.step();
    const auto &afterShatter = live.continuation();
    const auto &shattered = afterShatter.world.creatures[manticoreSlot];
    require(!shattered.ai.active && shattered.ai.health == 0u &&
                shattered.ai.corpseA == 0u && shattered.ai.corpseB == 0u,
            "SpellGapParity: 0x00513e40 shatter must remove creature without leaving a corpse");
    require(afterShatter.native.wizards->admission.resource[0] == wizManaBefore,
            "SpellGapParity: 0x00513e40 shatter must not pay death mana economy refund");

    // 4b. Equipping Excalibur (SPELL_83) while Scythian Bow (SPELL_78) is active
    //     tears down Scythian Bow and cancels pending draw-delayed SPELL_98 arrows.
    live.mutate([&](cs::Continuation &c) {
      auto &wiz = c.world.creatures[0];
      wiz.animationKind = 2u;
      wiz.rangedDistance = 9u;
      c.maintenance[0].status8c5 = 180u;
      auto &ws = *c.native.wizards;
      for (auto &ef : ws.effects) {
        ef.active = false;
        ef.extended.reset();
      }
      auto &bowFx = ws.effects.at(0);
      bowFx = {};
      bowFx.active = true;
      bowFx.generation = 1u;
      bowFx.spell = 78u;
      bowFx.extended = cs::NativeExtendedEffect{};
      bowFx.extended->kind = cs::NativeExtendedEffectKind::targetedBuff;
      bowFx.extended->source = 0u;
      bowFx.extended->target = 0u;
      bowFx.extended->owner = 0u;
      bowFx.extended->remainingTicks = 180u;
      cs::NativeCreatureProjectile delayedArrow{};
      delayedArrow.active = true;
      delayedArrow.generation = 1u;
      delayedArrow.spell = 98u;
      delayedArrow.attacker = 0u;
      delayedArrow.target = UINT32_MAX;
      delayedArrow.owner = 0;
      delayedArrow.damage = 9;
      delayedArrow.damageKind = 2u;
      delayedArrow.remaining = 48u;
      delayedArrow.placement.active = true;
      delayedArrow.placement.initialized = true;
      delayedArrow.placement.type = 4u;
      delayedArrow.placement.parameters[62] = 25u;
      delayedArrow.movement.candidate = UINT32_MAX;
      c.native.projectiles.push_back(delayedArrow);
      // Enqueue an Excalibur effect ready to apply on next step.
      auto &excFx = ws.effects.at(1);
      excFx = {};
      excFx.active = true;
      excFx.generation = 1u;
      excFx.spell = 83u;
      excFx.extended = cs::NativeExtendedEffect{};
      excFx.extended->kind = cs::NativeExtendedEffectKind::targetedBuff;
      excFx.extended->source = 0u;
      excFx.extended->target = 0u;
      excFx.extended->owner = 0u;
      excFx.extended->pulseCounter = 0u;
      excFx.extended->remainingTicks = 2u;
    });
    live.step();
    const auto &afterEquip = live.continuation();
    require(afterEquip.world.creatures[0].animationKind == 1u &&
                afterEquip.maintenance[0].status8c5 == 0u &&
                afterEquip.world.creatures[0].rangedDistance == 0u,
            "SpellGapParity: Excalibur (SPELL_83) must tear down prior Scythian Bow equip state");
    for (const auto &ef : afterEquip.native.wizards->effects) {
      require(!(ef.active && ef.spell == 78u),
              "SpellGapParity: Excalibur must deactivate prior SPELL_78 Scythian Bow effect");
    }
    for (const auto &pr : afterEquip.native.projectiles) {
      require(!(pr.active && pr.spell == 98u && pr.attacker == 0u),
              "SpellGapParity: Excalibur must cancel pending draw-delayed SPELL_98 arrow");
    }
  }
}

void testMidBattleSavedWorldRestoreParity(const std::filesystem::path &installRoot) {
  InstalledMissionLoadOptions opts;
  opts.enablePe32DualOwnerBrain = false;
  opts.realm = "Celtic";
  opts.regionId = 1;
  opts.difficulty = 1;
  opts.seed = 17u;
  opts.poolCapacity = 32u;
  auto loaded = loadInstalledCampaignMission(installRoot, opts);
  auto sess = loaded.start(17u);
  const auto dims = sess.continuation().world.dimensions;
  const auto p0 = sess.continuation().world.creatures[0].ai.position;

  SavedCampaignProgress camp{};
  camp.difficulty = 1u;
  SavedWorld sw{};
  sw.counter = 42u;
  sw.hasCreatureScheduler = true;
  sw.schedulerCursor = 1u;
  sw.schedulerPhase20 = 2u;
  sw.schedulerVisPhase = 6u;
  sw.schedulerPhase90 = 42u;
  sw.mapWidth = static_cast<std::uint32_t>(dims.x);
  sw.mapHeight = static_cast<std::uint32_t>(dims.y);
  sw.mapDepth = static_cast<std::uint32_t>(dims.z);
  sw.mapCells.resize(sess.continuation().native.cells.size());
  for (std::size_t idx = 0; idx < sw.mapCells.size(); ++idx) {
    sw.mapCells[idx].tileKind = sess.continuation().native.cells[idx].kind;
    sw.mapCells[idx].links = sess.continuation().native.cells[idx].links;
    sw.mapCells[idx].flags = sess.continuation().native.cells[idx].flags;
  }
  const int craterX = std::clamp(p0.x + 3, 0, dims.x - 1);
  const int craterY = std::clamp(p0.y, 0, dims.y - 1);
  const int craterZ = std::clamp(p0.z, 0, dims.z - 1);
  const std::size_t craterIdx =
      (static_cast<std::size_t>(craterZ) * static_cast<std::size_t>(dims.y) +
       static_cast<std::size_t>(craterY)) *
          static_cast<std::size_t>(dims.x) +
      static_cast<std::size_t>(craterX);
  sw.mapCells[craterIdx].tileKind = 0u;
  sw.mapCells[craterIdx].links = 0x0080u;
  sw.mapCells[craterIdx].flags = 0x0001u;

  SavedWorldStateSlot st0{};
  st0.slot = 0u; st0.isHuman = true; st0.hasDiplomacy = true; st0.name = "Cornelius";
  st0.friendly[0] = 1u; st0.friendly[2] = 0u;
  SavedWorldStateSlot st2{};
  st2.slot = 2u; st2.isHuman = false; st2.hasDiplomacy = true; st2.name = "Wandering";
  st2.friendly[2] = 1u; st2.friendly[0] = 0u;
  sw.stateSlots = {st0, st2};

  // Wizard (PE32 ID 0) mid-stride p0 -> p0 + (1,0,0)
  SavedWorldCreature wiz{};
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

  // Ally (PE32 ID 2) right behind wizard moving INTO p0 (tests two-pass occupancy transfer)
  // plus active FSM, range68c, cooldown66c, rangedLatch670, absorptionTimer, suspensionDdf, fallStartZA4, visible.
  SavedWorldCreature ally{};
  ally.creatureId = 2u; ally.speciesId = 10u; ally.owner = 0;
  ally.tileX = std::clamp(p0.x - 1, 0, dims.x - 1); ally.tileY = p0.y; ally.tileZ = p0.z;
  ally.worldX = ally.tileX * 32 + 5; ally.worldY = ally.tileY * 32; ally.worldZ = ally.tileZ * 16 + 1;
  ally.health = 60; ally.behavior = 11u; ally.action = 2u; ally.substate684 = 5u;
  ally.routePhase688 = 1u; ally.range68c = 14; ally.cooldown66c = 7u; ally.rangedLatch670 = 1u;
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

  // Dead corpse (PE32 ID 4)
  SavedWorldCreature corpse{};
  corpse.creatureId = 4u; corpse.speciesId = 1u; corpse.owner = 2;
  corpse.tileX = std::clamp(p0.x + 2, 0, dims.x - 1); corpse.tileY = p0.y; corpse.tileZ = p0.z;
  corpse.worldX = corpse.tileX * 32; corpse.worldY = corpse.tileY * 32; corpse.worldZ = corpse.tileZ * 16 + 1;
  corpse.health = 0; corpse.corpseState = {180u, 1u, 0u};
  corpse.behavior = 5u; corpse.action = 3u;
  sw.creatures = {wiz, ally, corpse};

  // Active Gooey Blob (ET 26)
  SavedWorldEffect gooey{};
  gooey.effectId = 9u; gooey.effectType = 26u; gooey.spellId = 33; gooey.owner = 0;
  gooey.tileX = craterX; gooey.tileY = craterY; gooey.tileZ = craterZ;
  gooey.fineX = craterX * 32 + 16; gooey.fineY = craterY * 32 + 16; gooey.fineZ = craterZ * 16 + 8;
  gooey.sourceCreatureId = 0; gooey.remainingTicks = 120; gooey.aux1d6 = 9;
  sw.effects.push_back(gooey);

  const auto rep = sess.applyOriginalSavedWorld(sw, camp);
  sess.setSimulationTick(42u);
  const auto &mc = sess.continuation();
  require(rep.restoredWizards == 1u && rep.restoredCreatures == 1u &&
              rep.restoredDeadCorpses == 1u && rep.restoredActiveEffects == 1u,
          "SavRestoreParity: expected wizard, creature, dead corpse, and Gooey Blob restored");
  require(mc.native.tick == 42u && mc.scheduler.phase20 == 2 &&
              mc.scheduler.phase90 == 42 &&
              mc.native.ownerVisibility->scan.phase == 6u,
          "SavRestoreParity: expected exact tick and CreatureManager scheduler phases restored");
  require(mc.world.creatures[0].finePosition.x == wiz.worldX &&
              mc.world.creatures[0].finePosition.y == wiz.worldY &&
              mc.world.creatures[0].ai.motion,
          "SavRestoreParity: expected exact sub-tile finePosition and active motion preserved");
  require((mc.native.cells[craterIdx].flags & 0x20u) != 0u &&
              mc.native.cells[craterIdx].links == 0x0080u,
          "SavRestoreParity: expected crater links and Gooey Blob 0x20 flag restored");

  unsigned allySlot = UINT32_MAX;
  unsigned corpseSlot = UINT32_MAX;
  for (unsigned s = 1u; s < mc.world.creatures.size(); ++s) {
    if (mc.world.creatures[s].ai.active && mc.world.creatures[s].ai.type == 10u)
      allySlot = s;
    if (mc.world.creatures[s].ai.active && mc.world.creatures[s].ai.health == 0u)
      corpseSlot = s;
  }
  require(allySlot != UINT32_MAX && corpseSlot != UINT32_MAX,
          "SavRestoreParity: expected restored ally and corpse slots");
  const auto &ra = mc.world.creatures[allySlot];
  require(mc.native.pe32PhaseSlots[allySlot] == 2u &&
              mc.native.pe32PhaseSlots[corpseSlot] == 4u &&
              ra.substate == 5u && ra.routePhase == 1u && ra.range == 14 &&
              ra.cooldown == 7u &&
              mc.execution[allySlot].rangedLatch == 1u &&
              mc.execution[allySlot].absorptionTimer == 12u &&
              mc.maintenance[allySlot].suspension == -3 &&
              mc.movement[allySlot].landingKind == 6u &&
              ra.ai.visible[0] == 30 && ra.ai.visible[2] == 24,
          "SavRestoreParity: expected phase slots, FSM timers, range, fallStartZA4, and visibility preserved");
  require(mc.world.creatures[corpseSlot].ai.corpseA == 180u &&
              mc.world.creatures[corpseSlot].ai.corpseB == 1u,
          "SavRestoreParity: expected dead corpse timers restored");
  bool foundGooeyZone = false;
  for (const auto &ef : mc.native.wizards->effects) {
    if (ef.active && ef.spell == 33u && ef.extended &&
        ef.extended->kind == cs::NativeExtendedEffectKind::persistentZone &&
        ef.extended->remainingTicks == 120u && ef.extended->pulseCounter == 9u &&
        ef.extended->appliedCount == 1u) {
      foundGooeyZone = true;
    }
  }
  require(foundGooeyZone, "SavRestoreParity: expected active Gooey Blob persistentZone restored");
  for (int k = 0; k < 5; ++k)
    sess.step();
}

void testBrain1SummonBudgetThreatAndMovingBuffParity(
    const std::filesystem::path &installRoot) {
  // 1. Self-centered AI summon (TaskKind15::ExecuteSummon 0x00442764..0x00442e65) on a
  //    partial-height terrain tile (cell.kind != 0 at wizard Z cell) must pass
  //    caster.finePosition to CastSpell so the parabolic arc succeeds instead of
  //    collapsing dx==dy==0 into the vertical floor-voxel block.
  {
    RealmBattleRequest req;
    req.enablePe32DualOwnerBrain = false;
    req.realm = "Celtic";
    req.regionId = 1u;
    req.regionSeed = 4101u;
    req.summonRoster = allCreatureSpecies();
    req.poolCapacity = 16u;
    req.startingMana = 200u;
    req.humanPlayer = true;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.playerWizardPath = "Wizards/_startMEDIEVAL.wzd";
    req.enemyWizardPath = "Wizards/Celtic11.wzd";
    req.useAuthenticEnemySpellbook = true;
    req.difficulty = 1u;
    const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));
    auto live = createLive(profile, 4101u);

    // Find a standable partial-height tile (cell.kind != 0 at stand Z) and verify
    // hasClearBallisticThrowArc with caster.finePosition succeeds while tile-center
    // fails when floor voxels exist at Z.
    live.mutate([&](cs::Continuation &c) {
      const auto dims = c.world.dimensions;
      auto &wiz = c.world.creatures[1];
      for (int y = 5; y < dims.y - 5; ++y) {
        for (int x = 5; x < dims.x - 5; ++x) {
          for (int z = 1; z < dims.z - 2; ++z) {
            const std::size_t idx =
                (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) *
                    std::size_t(dims.x) +
                std::size_t(x);
            if (c.native.cells[idx].kind == 0u)
              continue;
            cs::NativeCreatureGeometry geom(c, profile.native);
            if (geom.legal(wiz, {x, y, z}) && geom.ground(wiz, {x, y, z})) {
              geom.reserve(wiz, wiz.ai.position, false);
              wiz.ai.position = {x, y, z};
              wiz.destination = {x, y, z};
              geom.snap(wiz, {x, y, z});
              geom.reserve(wiz, {x, y, z}, true);
              goto placed_partial;
            }
          }
        }
      }
    placed_partial:;
      // Hide enemies so Kind-15 chooses self-centered summon.
      for (auto &a : c.world.creatures) {
        if (a.ai.owner != wiz.ai.owner)
          a.ai.visible[1] = 0;
      }
    });

    const unsigned startMana = live.continuation().native.wizards->admission.resource[1];
    for (int t = 0; t < 5; ++t)
      (void)live.step();
    const auto &after = live.continuation();
    require(after.native.wizards->admission.resource[1] < startMana,
            "Brain1SummonParity: AI wizard on partial-height tile must cast self-summon cleanly");
    bool spawned = false;
    for (unsigned s = 2u; s < after.world.creatures.size(); ++s) {
      if (after.world.creatures[s].ai.active && after.world.creatures[s].ai.health > 0u &&
          after.world.creatures[s].ai.owner == 1) {
        spawned = true;
        break;
      }
    }
    require(spawned,
            "Brain1SummonParity: AI self-summon on partial-height tile must materialize creature");
  }

  // 2. Direct-target in-range Cure (41) executes even while wizard is fleeing/walking
  //    (action == 2, behavior == 11), and threatsForAlly under originalRules excludes
  //    non-targeting nearby enemies (0x0044f577) so Iron Skin does not get a false threat boost.
  {
    RealmBattleRequest req;
    req.enablePe32DualOwnerBrain = false;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = {10u, 11u, 15u, 16u};
    req.initialGuards = {{10u, 0u}, {10u, 1u}};
    req.poolCapacity = 12u;
    req.startingMana = 150u;
    req.humanPlayer = true;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.enemyWizardPath = "Wizards/Medieval11.wzd"; // Has Cure (41) + Iron Skin (74)
    req.useAuthenticEnemySpellbook = true;
    req.difficulty = 1u;
    const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));
    auto live = createLive(profile, 4109u);
    live.mutate([](cs::Continuation &c) {
      auto &wiz = c.world.creatures[1];
      wiz.ai.health = (wiz.ai.maximumHealth * 40u) / 100u; // 40% HP -> Cure priority
      wiz.ai.behavior = 11u;
      wiz.ai.action = 2u;
      wiz.ai.motion = 1u;
      // Clear summons so Cure is the only relevant urgent spell.
      auto &ctrl = c.native.wizards->controllers[1];
      for (unsigned sp = 1u; sp <= 23u; ++sp)
        ctrl.learned[sp] = false;
      ctrl.learned[41u] = true;
    });
    const unsigned beforeMana = live.continuation().native.wizards->admission.resource[1];
    for (int t = 0; t < 4; ++t)
      (void)live.step();
    require(live.continuation().native.wizards->admission.resource[1] < beforeMana,
            "Brain1MovingBuffParity: fleeing wizard (action==2, beh==11) must cast in-range self-Cure");
  }
}

void testVisualParityFinal3AiRegressionChecks(
    const std::filesystem::path &installRoot) {
  RealmBattleRequest req;
  req.enablePe32DualOwnerBrain = false;
  req.realm = "Celtic/Forest";
  req.section = "CFsec01";
  req.summonRoster = {7u, 19u};
  req.initialGuards = {{19u, 0u}, {19u, 1u}};
  req.poolCapacity = 12u;
  req.startingMana = 250u;
  req.humanPlayer = true;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = true;
  req.difficulty = 3u;
  const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));

  // 1. Kind-59 ManaReserve 40-tick hold: when no spell beats ManaReserve under
  //    originalRules, wizards_ai installs an active spell=0u hold with life=40.
  {
    auto live = createLive(profile, 5101u);
    live.mutate([](cs::Continuation &c) {
      auto &ws = *c.native.wizards;
      ws.economy.originalRules = true;
      auto &ctrl = ws.controllers[1];
      ctrl.learned.fill(false);
      ctrl.learned[82u] = true; // Self-Haste (low score at low mana)
      ctrl.maximumMana = 250u;
      ws.admission.resource[1] = 20u * 256u; // low mana so reserveScore > Haste
      ctrl.nextThink = 0u;
      ctrl.active.reset();
      for (auto &a : c.world.creatures) {
        if (a.ai.owner != 1)
          a.ai.visible[1] = 0;
      }
    });
    (void)live.step();
    const auto &after = live.continuation();
    const auto &ctrl = after.native.wizards->controllers[1];
    require(ctrl.active.has_value() && ctrl.active->spell == 0u &&
                ctrl.active->issued && ctrl.active->expires > ctrl.active->started &&
                (ctrl.active->expires - ctrl.active->started) == 40u,
            "Kind-59 ManaReserve hold must install active spell=0u 40-tick hold");
    // Step again to confirm validation + execute(spell==0u) stay clean.
    (void)live.step();
    require(live.continuation().native.wizards->controllers[1].active.has_value(),
            "Kind-59 ManaReserve hold must survive subsequent tick cleanly");
  }

  // 2. Empty-enemy Excalibur (83) evaluates to raw 0.0f under originalRules
  //    (Chaos.exe 0x0040ec70 -> 0x0040ea00) and beats negative ManaReserve at full mana.
  {
    auto live = createLive(profile, 5102u);
    live.mutate([](cs::Continuation &c) {
      auto &ws = *c.native.wizards;
      ws.economy.originalRules = true;
      auto &ctrl = ws.controllers[1];
      ctrl.learned.fill(false);
      ctrl.learned[83u] = true; // Excalibur
      ctrl.maximumMana = 250u;
      ws.admission.resource[1] = 250u * 256u;
      for (auto &a : c.world.creatures) {
        if (a.ai.owner != 1)
          a.ai.visible[1] = 0;
      }
    });
    const auto plan = selectFullWizardTacticalPlan(
        live.continuation(), profile, live.continuation().native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; });
    require(plan.has_value() && plan->spell == 83u && plan->score == 0.0f,
            "Empty-enemy Excalibur under originalRules must score 0.0 and beat negative ManaReserve");
  }

  // 3. Bury (spell 38) skips living (non-undead) hostiles as aim centers (Chaos.exe 0x00455836).
  {
    auto live = createLive(profile, 5104u);
    live.mutate([](cs::Continuation &c) {
      auto &ws = *c.native.wizards;
      ws.economy.originalRules = true;
      auto &ctrl = ws.controllers[1];
      ctrl.learned.fill(false);
      ctrl.learned[38u] = true; // Bury only
      ctrl.maximumMana = 200u;
      ws.admission.resource[1] = 150u * 256u;
      const auto dims = c.world.dimensions;
      const auto w1 = c.world.creatures[1].ai.position;
      c.world.creatures[2].ai.position = {(w1.x + 3) % dims.x, w1.y, w1.z};
      c.world.creatures[2].ai.physical = 0u; // living Faun
      c.world.creatures[2].ai.visible[1] = 30;
      c.world.creatures[0].ai.visible[1] = 0;
    });
    const auto plan = selectFullWizardTacticalPlan(
        live.continuation(), profile, live.continuation().native.wizards->controllers[1],
        [](unsigned, unsigned, unsigned) { return 0; },
        [](unsigned, unsigned) { return true; });
    require(!plan.has_value(),
            "Bury (spell 38) must not target living non-undead hostiles");
  }

  // 4. Exact Chaos.exe 0x0040edb0: under originalRules, ALL Brain-1 spell evaluations
  //    (support & offense: Blood Lust 42, Ornithopter 84, Group Haste 82, Fireball 71,
  //    Lightning 72) bypass WZD personality bias uniformly (0 vs 100 vs 150 gives identical
  //    raw scores), and Ornithopter (84) evaluates even when no enemies are visible (0x00450970).
  {
    const auto zeroWait = [](unsigned, unsigned, unsigned) { return 0; };
    const auto clearLos = [](unsigned, unsigned) { return true; };

    // 4a. Empty-enemy Ornithopter (84): admitted under originalRules (self seed 0.5, w=2.0),
    //     skipped outside originalRules when enemies are absent.
    {
      auto evalOrn = [&](bool origRules, int defWeight) {
        auto live = createLive(profile, 5105u);
        live.mutate([&](cs::Continuation &c) {
          auto &ws = *c.native.wizards;
          ws.economy.originalRules = origRules;
          auto &ctrl = ws.controllers[1];
          ctrl.learned.fill(false);
          ctrl.learned[84u] = true; // Ornithopter
          ctrl.maximumMana = 250u;
          ws.admission.resource[1] = 250u * 256u;
          ctrl.spellbook.protectWizard = defWeight;
          ctrl.spellbook.cautiousAttack = defWeight;
          auto &w1 = c.world.creatures[1];
          // Guarantee clear overhead cell (x, y, z+1) for 0x00450ac1.
          const auto dims = c.world.dimensions;
          const int az = std::min(dims.z - 1, w1.ai.position.z + 1);
          const std::size_t idx =
              (std::size_t(az) * std::size_t(dims.y) + std::size_t(w1.ai.position.y)) *
                  std::size_t(dims.x) +
              std::size_t(w1.ai.position.x);
          if (idx < c.native.cells.size()) {
            c.native.cells[idx].kind = 0u;
            c.native.cells[idx].occupant = 0xffffu;
          }
          for (auto &a : c.world.creatures) {
            if (a.ai.owner != 1)
              a.ai.visible[1] = 0;
          }
        });
        const auto &c = live.continuation();
        return selectFullWizardTacticalPlan(
            c, profile, c.native.wizards->controllers[1], zeroWait, clearLos);
      };
      const auto origZero = evalOrn(true, 0);
      const auto orig150 = evalOrn(true, 150);
      const auto nonOrig = evalOrn(false, 100);
      require(origZero.has_value() && origZero->spell == 84u && origZero->target == 1u,
              "0x00450970: empty-enemy Ornithopter (84) must evaluate under originalRules even with defPref=0");
      require(orig150.has_value() && orig150->spell == 84u &&
                  std::fabs(origZero->score - orig150->score) < 1e-6f,
              "0x0040edb0: Ornithopter (84) score under originalRules must be independent of defPref");
      require(!nonOrig.has_value(),
              "Non-originalRules Ornithopter (84) skips empty-enemy evaluation");
    }

    // 4b. Support & Offense Brain-1 bias-invariance under originalRules:
    //     Blood Lust (42), Group Haste (82), Fireball (71), and Lightning (72) must return
    //     identical scores at WZD weights = 0 vs 150 under originalRules.
    auto evalSpellWithWeights = [&](unsigned spellId, int weight) {
      auto live = createLive(profile, 5106u + spellId);
      live.mutate([&](cs::Continuation &c) {
        auto &ws = *c.native.wizards;
        ws.economy.originalRules = true;
        auto &ctrl = ws.controllers[1];
        ctrl.learned.fill(false);
        ctrl.learned[spellId] = true;
        ctrl.maximumMana = 250u;
        ws.admission.resource[1] = 250u * 256u;
        ctrl.spellbook.aggressiveAttack = weight;
        ctrl.spellbook.cautiousAttack = weight;
        ctrl.spellbook.protectWizard = weight;
        ctrl.spellbook.evadeDetection = weight;
        ctrl.spellbook.retreat = weight;
        const auto dims = c.world.dimensions;
        auto &w1 = c.world.creatures[1];
        const int maxX = std::max(4, dims.x - 4);
        auto &e2 = c.world.creatures[2];
        e2.ai.position = {std::clamp(w1.ai.position.x + 4, 2, maxX),
                          w1.ai.position.y, w1.ai.position.z};
        e2.ai.visible[1] = 30;
        c.world.creatures[0].ai.visible[1] = 0;
        // Clear sky above enemy 2 for Lightning (72).
        for (int z = e2.ai.position.z + int(std::max(1u, e2.height)); z < dims.z; ++z) {
          const std::size_t idx =
              (std::size_t(z) * std::size_t(dims.y) + std::size_t(e2.ai.position.y)) *
                  std::size_t(dims.x) +
              std::size_t(e2.ai.position.x);
          if (idx < c.native.cells.size()) {
            c.native.cells[idx].kind = 0u;
            c.native.cells[idx].occupant = 0xffffu;
          }
        }
        // Moving ally (slot 3) near wizard for Group Haste (82) and Blood Lust (42).
        auto &g3 = c.world.creatures[3];
        g3.ai.position = {std::clamp(w1.ai.position.x + 1, 2, maxX),
                          w1.ai.position.y, w1.ai.position.z};
        g3.ai.behavior = 2u;
        const int farX = (w1.ai.position.x >= dims.x / 2) ? 2 : (dims.x - 3);
        g3.destination = {farX, w1.ai.position.y, w1.ai.position.z};
        if (spellId == 82u) {
          // Isolate Group Haste (82) by keeping wizard stationary while ally 3 moves far.
          w1.ai.behavior = 1u;
          w1.destination = w1.ai.position;
        }
      });
      const auto &c = live.continuation();
      return selectFullWizardTacticalPlan(
          c, profile, c.native.wizards->controllers[1], zeroWait, clearLos);
    };
    for (unsigned sp : {42u, 71u, 72u, 82u}) {
      const auto p0 = evalSpellWithWeights(sp, 0);
      const auto p100 = evalSpellWithWeights(sp, 100);
      const auto p150 = evalSpellWithWeights(sp, 150);
      require(p0.has_value() && p0->spell == sp &&
                  p100.has_value() && p100->spell == sp &&
                  p150.has_value() && p150->spell == sp &&
                  std::fabs(p0->score - p100->score) < 1e-6f &&
                  std::fabs(p0->score - p150->score) < 1e-6f,
              "0x0040edb0: Brain-1 support/offense spells must bypass WZD personality bias under originalRules");
    }
  }
}

void testOwnerBrainWave3StandBudgetAndManaReserveBrain0Parity(
    const std::filesystem::path &installRoot) {
  auto countDraws = [](const cs::model::RandomState &before,
                       const cs::model::RandomState &after) -> unsigned {
    auto cur = before;
    for (unsigned n = 0; n < 4096u; ++n) {
      if (cur == after)
        return n;
      (void)cs::model::nextRandom(cur);
    }
    return 4096u;
  };

  // 1. Exact Chaos.exe 0x00455836 (Bury) & 0x00410390 (Pestilence) undead pre-filter:
  //    Bury must skip stand search for living non-undead targets, and Pestilence
  //    must skip stand search for undead targets.
  {
    RealmBattleRequest req;
    req.enablePe32DualOwnerBrain = false;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = {10u, 11u};
    req.initialGuards = {{11u, 0u}, {10u, 1u}}; // slot 2 = owner 0 Skeleton (11 = undead)
    req.poolCapacity = 8u;
    req.startingMana = 120u;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.humanPlayer = true;
    const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));
    auto live = createLive(profile, 31u);
    live.mutate([](cs::Continuation &c) {
      c.native.wizards->economy.originalRules = true;
      auto &w1 = c.world.creatures[1];
      const auto dims = c.world.dimensions;
      const int maxX = std::max(4, dims.x - 4);
      // Place human wizard (slot 0, living) and Skeleton (slot 2, undead)
      // just outside cast range (~11 tiles away, inside 5-tile stand-search band).
      c.world.creatures[0].ai.position = {
          std::clamp(w1.ai.position.x + 11, 2, maxX), w1.ai.position.y,
          w1.ai.position.z};
      c.world.creatures[2].ai.position = {
          std::clamp(w1.ai.position.x + 11, 2, maxX),
          std::clamp(w1.ai.position.y + 1, 2, std::max(4, dims.y - 4)),
          w1.ai.position.z};
      c.world.creatures[0].ai.visible[1] = 30;
      c.world.creatures[2].ai.visible[1] = 0; // hide undead for Bury living-only check
      auto &ctrl = c.native.wizards->controllers[1];
      ctrl.learned.fill(false);
      ctrl.learned[38u] = true; // Bury only
      ctrl.spellbook.enabled = true;
      ctrl.spellbook.innateSpells.fill(false);
      ctrl.spellbook.innateSpells[38u] = true;
    });
    auto zeroWait = [](unsigned, unsigned, unsigned) { return 0; };
    auto clearLos = [](unsigned, unsigned) { return true; };
    {
      const auto &c = live.continuation();
      auto rng = cs::model::seedRandom(12345u);
      const auto before = rng;
      int cost = 0;
      (void)selectFullWizardTacticalPlan(c, profile, c.native.wizards->controllers[1],
                                         zeroWait, clearLos, &cost, &rng);
      const unsigned draws = countDraws(before, rng);
      require(draws <= 4u,
              "0x00455836: Bury must not waste stand-search Brain PRNG draws on living non-undead enemies");
    }
    // Now flip visibility: hide living wizard (slot 0), show undead Skeleton (slot 2),
    // and test Pestilence (65) only.
    live.mutate([](cs::Continuation &c) {
      c.world.creatures[0].ai.visible[1] = 0;
      c.world.creatures[2].ai.visible[1] = 30;
      auto &ctrl = c.native.wizards->controllers[1];
      ctrl.learned.fill(false);
      ctrl.learned[65u] = true; // Pestilence only
      ctrl.spellbook.innateSpells.fill(false);
      ctrl.spellbook.innateSpells[65u] = true;
    });
    {
      const auto &c = live.continuation();
      auto rng = cs::model::seedRandom(12345u);
      const auto before = rng;
      int cost = 0;
      (void)selectFullWizardTacticalPlan(c, profile, c.native.wizards->controllers[1],
                                         zeroWait, clearLos, &cost, &rng);
      const unsigned draws = countDraws(before, rng);
      require(draws <= 4u,
              "0x00410390: Pestilence must not waste stand-search Brain PRNG draws on undead enemies");
    }

    // 2. Exact Chaos.exe 0x0046b5d3 / 0x00415c9d / 0x0040b1e7: Brain 1 stand-search
    //    expansion budget cap bounds steady-state (<= 7) and default (<= 15) R250 draws.
    live.mutate([](cs::Continuation &c) {
      c.world.creatures[0].ai.visible[1] = 30;
      c.world.creatures[2].ai.visible[1] = 0;
      auto &ctrl = c.native.wizards->controllers[1];
      ctrl.learned.fill(false);
      ctrl.learned[71u] = true; // Fireball
      ctrl.spellbook.innateSpells.fill(false);
      ctrl.spellbook.innateSpells[71u] = true;
    });
    {
      const auto &c = live.continuation();
      auto noLos = [](unsigned, unsigned) { return false; };
      auto rng7 = cs::model::seedRandom(777u);
      const auto b7 = rng7;
      int cost7 = 0;
      (void)selectFullWizardTacticalPlan(c, profile, c.native.wizards->controllers[1],
                                         zeroWait, noLos, &cost7, &rng7, 7);
      const unsigned draws7 = countDraws(b7, rng7);
      auto rngDef = cs::model::seedRandom(777u);
      const auto bDef = rngDef;
      int costDef = 0;
      (void)selectFullWizardTacticalPlan(c, profile, c.native.wizards->controllers[1],
                                         zeroWait, noLos, &costDef, &rngDef, -1);
      const unsigned drawsDef = countDraws(bDef, rngDef);
      require(draws7 <= 70u && drawsDef <= 150u,
              "0x0046b5d3: Brain 1 stand-search cap must bound R250 draws (<=7 steady-state, <=15 default)");
    }
  }

  // 3. Exact Chaos.exe 0x0051ed96 (Brain 0) vs 0x0051edc2 (Brain 1):
  //    When Brain 1 installs a 40-tick ManaReserve hold on an AI wizard, Brain 0
  //    must continue sweeping that wizard every tick rather than flatlining at 0 draws.
  {
    RealmBattleRequest req;
    req.enablePe32DualOwnerBrain = false;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = {10u, 11u};
    req.initialGuards = {{10u, 0u}, {10u, 1u}};
    req.poolCapacity = 8u;
    req.startingMana = 0u;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.humanPlayer = true;
    const Profile profile = decodeInputs(loadRealmBattleInputs(installRoot, req));
    auto live = createLive(profile, 41u);
    live.mutate([](cs::Continuation &c) {
      c.native.wizards->economy.originalRules = true;
      c.native.wizards->admission.resource[1] = 0u;
      c.world.creatures[0].ai.visible[1] = 0;
      c.world.creatures[2].ai.visible[1] = 0;
      c.world.creatures[3].ai.active = false;
      c.world.creatures[3].ai.health = 0u;
      cs::updateNativeWorldPlannerSources(c);
    });
    (void)live.step(); // tick 1 installs 40-tick ManaReserve hold on wizard 1
    {
      const auto &ctrl = live.continuation().native.wizards->controllers[1];
      require(ctrl.active.has_value() && ctrl.active->spell == 0u &&
                  ctrl.active->issued && ctrl.active->expires > 30u,
              "0-mana AI wizard installs 40-tick Brain 1 ManaReserve hold on tick 1");
    }
    unsigned activeBrain0Ticks = 0u;
    for (int t = 2; t <= 11; ++t) {
      const auto before =
          live.continuation().native.ownerSources->storage.sources.random;
      (void)live.step();
      const auto after =
          live.continuation().native.ownerSources->storage.sources.random;
      if (countDraws(before, after) >= 1u)
        ++activeBrain0Ticks;
    }
    require(activeBrain0Ticks == 10u,
            "0x0051ed96: Brain 0 must remain active every tick during Brain 1's 40-tick ManaReserve hold");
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
  testPe32SpeciesProfileScoringInStrategicAi(installRoot);
  testBossDefensiveCastingAndExponentialTaskReplacement(installRoot);
  testKind7AndBrain1SpellAimers(installRoot);
  testRegionalAStarTaskProbes(installRoot);
  testPe32FullSpellbookAiEvaluators(installRoot);
  testUnifiedBrain0SchedulerAndDynamicSplitMerge(installRoot);
  testStandaloneKind10EvadeDetection(installRoot);
  testUnifiedStrategicFallbackAndItemCollection(installRoot);
  testPe32Brain1StandSearchAndOrderRestore(installRoot);
  testPe32SpellObservationManaReserveAndLookahead(installRoot);
  testUnifiedWizardBrain1AndDefensiveMovement(installRoot);
  testPe32SpyingEyeAndGroupHasteLive(installRoot);
  testPe32Group4StrategicTacticalWiring(installRoot);
  testCfgGuardTrapMutualExclusionAndDisenchantParity(installRoot);
  testPe32Gap1k16AndTacticalAiDriftParity(installRoot);
  testChasedRivalWizardCastsInsteadOfEndlessRetreat(installRoot);
  testPe32CfgGuard512bWave2CombatDoorsQbParity(installRoot);
  testHighValueLiveAiTailsParity(installRoot);
  testAiDuelFuzzPe32Parity(installRoot);
  testSpellAndProjectileGapPe32Parity(installRoot);
  testMidBattleSavedWorldRestoreParity(installRoot);
  testBrain1SummonBudgetThreatAndMovingBuffParity(installRoot);
  testVisualParityFinal3AiRegressionChecks(installRoot);
  testOwnerBrainWave3StandBudgetAndManaReserveBrain0Parity(installRoot);
  std::cout << "native-wizard-wzd-ai-test: all checks passed\n";
  return 0;
} catch (const std::exception &error) {
  std::cerr << "native-wizard-wzd-ai-test failed: " << error.what() << '\n';
  return 1;
}
