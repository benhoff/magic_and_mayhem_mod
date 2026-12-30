#include "../apps/command-session/native_owner_sources.hpp"
#include "../apps/native-encounter/campaign_mission.hpp"
#include "../apps/native-encounter/encounter.hpp"
#include "../game/persistence/snapshot.hpp"
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace mnm::encounter;
using namespace mnm::game;

void require(bool condition, const char *message) {
  if (!condition)
    throw std::runtime_error(message);
}

void testMultiplayerRegionEnumeration(const std::filesystem::path &installRoot) {
  const auto regions = listMultiplayerRegions(installRoot);
  require(regions.size() >= 10u,
          "Multiplayer.cfg must expose at least 10 multiplayer regions");

  const MultiplayerRegionInfo *r1 = nullptr;
  const MultiplayerRegionInfo *r2 = nullptr;
  for (const auto &r : regions) {
    if (r.id == 1u)
      r1 = &r;
    else if (r.id == 2u)
      r2 = &r;
  }
  require(r1 != nullptr && r1->columns == 4u && r1->rows == 4u &&
              r1->waterLevel == 3u && r1->path == "Realms/Celtic/Forest" &&
              r1->name.find("Celtic Forest") != std::string::npos,
          "Multiplayer REGION1 metadata matches Celtic Forest (small) 4x4");
  require(r2 != nullptr && r2->columns == 5u && r2->rows == 5u &&
              r2->waterLevel == 3u && r2->path == "Realms/Celtic/Forest",
          "Multiplayer REGION2 metadata matches Celtic Forest (large) I 5x5");
}

void testFourWayFfaMultiplayerRegion1(const std::filesystem::path &installRoot) {
  RealmBattleRequest req;
  req.realm = "Multiplayer";
  req.regionId = 1u;
  req.regionSeed = 17u;
  req.summonRoster = {1u, 3u, 10u, 11u, 13u, 15u, 16u, 21u};
  req.poolCapacity = 24u;
  req.startingMana = 100u;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = true;
  req.wizards = {
      {"Wizards/_start.wzd", 0u, true, true},
      {"Wizards/Celtic11.wzd", 1u, false, true},
      {"Wizards/Greek11.wzd", 2u, false, true},
      {"Wizards/Medieval11.wzd", 3u, false, true},
  };

  const Bytes batBytes = loadRealmBattleInputs(installRoot, req);
  require(isRealmBattle(batBytes), "4-wizard MNMBAT01 header valid");
  const Profile p = decodeInputs(batBytes);

  // 1. Stitched 4x4 = 80x80 Multiplayer REGION1 geometry (empty Specific + Random).
  const auto dims = p.initial.world.dimensions;
  require(dims.x == 80 && dims.y == 80 && dims.z >= 10,
          "Multiplayer REGION1 stitched to full 80x80");
  require(p.regionPlan.has_value() && p.regionPlan->columns == 4u &&
              p.regionPlan->rows == 4u && p.regionPlan->blocks.size() == 16u,
          "Multiplayer REGION1 solved 16 blocks");
  require(p.waterLevel == 3u, "Multiplayer REGION1 water level is 3");
  require(!p.initial.native.regions.empty() &&
              p.initial.native.regions.size() <= 2048u,
          "Multiplayer REGION1 regional navigation graph within bound");

  // 2. All 4 wizards decoded with distinct authentic WZD stats & spellbooks.
  require(p.allWizardNames.size() == 4u &&
              p.allWizardNames[0] == "Cornelius" &&
              p.allWizardNames[1] == "Camulos" &&
              p.allWizardNames[2] == "Odysseus" &&
              p.allWizardNames[3] == "Gurgurant",
          "all 4 wizard names match installed WZD profiles");
  require(p.wizardNames[0] == "Cornelius" && p.wizardNames[1] == "Camulos",
          "legacy wizardNames[0..1] preserved for compatibility");
  require(p.allWizardAnimFiles.size() == 4u &&
              p.allWizardAnimFiles[1] == "CelticWizard" &&
              p.allWizardAnimFiles[3] == "Medwizard01",
          "wizard animation file hints preserved for all 4 slots");
  require(p.wizardTeams.size() == 4u && p.wizardTeams[0] == 0u &&
              p.wizardTeams[1] == 1u && p.wizardTeams[2] == 2u &&
              p.wizardTeams[3] == 3u,
          "4-way FFA wizard teams recorded");

  require(p.initial.native.wizards.has_value(), "native wizard state present");
  const auto &ws = *p.initial.native.wizards;
  require(ws.controllers.size() == 4u, "4 simultaneous wizard controllers initialized");
  require(p.initial.world.creatures.size() == 24u, "pool capacity 24 preserved");
  const std::array<unsigned, 4> expectedHp{{200u, 100u, 600u, 870u}};
  const std::array<unsigned, 4> expectedCtrl{{15u, 4u, 10u, 14u}};
  for (unsigned w = 0; w < 4u; ++w) {
    const auto &actor = p.initial.world.creatures[w];
    require(actor.ai.active && actor.ai.type == 0u && actor.ai.owner == int(w),
            "wizard actor active with matching owner");
    require(actor.ai.maximumHealth == expectedHp[w],
            "wizard maxHealth matches WZD profile");
    require(ws.controllers[w].actor == w &&
                ws.controllers[w].spellbook.controlLimit == expectedCtrl[w],
            "wizard controlLimit matches WZD profile");
  }
  // Distinct authentic spellbooks per wizard:
  require(ws.controllers[0].learned[1u], "Cornelius knows Brownie (1)");
  require(ws.controllers[1].learned[10u] && ws.controllers[1].learned[11u] &&
              ws.controllers[1].learned[71u] && !ws.controllers[1].learned[78u],
          "Camulos knows authentic Celtic11 spells (10,11,71) and not 78");
  require(ws.controllers[2].learned[15u] && ws.controllers[2].learned[16u] &&
              ws.controllers[2].learned[21u] && ws.controllers[2].learned[75u],
          "Odysseus knows authentic Greek11 spells (15,16,21,75)");
  require(ws.controllers[3].learned[3u] && ws.controllers[3].learned[13u] &&
              ws.controllers[3].learned[73u] && ws.controllers[3].learned[78u],
          "Gurgurant knows authentic Medieval11 spells (3,13,73,78)");

  // 3. 4 auto-spawned guards at slots 4..7 (one per wizard), dormant pool at 8..23.
  for (unsigned w = 0; w < 4u; ++w) {
    const auto &g = p.initial.world.creatures[4u + w];
    require(g.ai.active && g.ai.type != 0u && g.ai.owner == int(w),
            "auto-spawned guard active for each of the 4 wizards");
  }
  for (unsigned s = 8u; s < 24u; ++s) {
    require(!p.initial.world.creatures[s].ai.active,
            "dormant summon pool slots start inactive");
  }

  // 4. Full 4x4 FFA relation & vision matrices.
  require(p.initial.native.ownerVisibility.has_value(),
          "ownerVisibility initialized");
  for (unsigned a = 0; a < 4u; ++a) {
    for (unsigned b = 0; b < 4u; ++b) {
      require(p.initial.world.relation[a][b] == (a == b ? 1 : 0),
              "4-way FFA relation matrix is identity");
      require(p.initial.native.ownerVisibility->sharing[a][b] == 0,
              "4-way FFA has no cross-owner vision sharing");
    }
  }
  require(p.initial.world.human[0] && !p.initial.world.human[1] &&
              !p.initial.world.human[2] && !p.initial.world.human[3],
          "only slot 0 is human in 1H+3AI FFA");

  // 5. Step LiveSession 30 ticks and verify CMD1 v33 cold snapshot round-trip.
  auto live = createLive(p, 17u);
  for (int t = 0; t < 30; ++t)
    (void)live.step();
  require(live.tick() == 30u, "4-way FFA stepped 30 ticks cleanly");
  require(live.continuation().native.wizards->controllers.size() == 4u,
          "all 4 wizard controllers intact after 30 ticks");

  Limits lim;
  lim.bytes = 16u * 1024u * 1024u;
  const Bytes snapBytes = encodeSnapshot(live.exportState(), lim);
  const State decodedState = decodeSnapshot(snapBytes, lim);
  auto resumed = cs::LiveSession::fromState(decodedState, runtime(p));
  require(resumed.tick() == 30u &&
              resumed.continuation().native.wizards->controllers.size() == 4u,
          "4-way FFA CMD1 v33 snapshot round-trip preserved 4 controllers");
  for (unsigned a = 0; a < 4u; ++a) {
    for (unsigned b = 0; b < 4u; ++b) {
      require(resumed.continuation().world.relation[a][b] == (a == b ? 1 : 0),
              "4-way FFA relation matrix preserved across snapshot");
    }
  }
  for (int t = 0; t < 10; ++t)
    (void)resumed.step();
  require(resumed.tick() == 40u, "resumed 4-way FFA stepped 10 more ticks");
}

void testTwoVsTwoTeamBattle(const std::filesystem::path &installRoot) {
  RealmBattleRequest req;
  req.realm = "Celtic/Forest";
  req.section = "CFsec50";
  req.summonRoster = {1u, 3u, 10u, 11u, 15u, 16u};
  req.poolCapacity = 20u;
  req.startingMana = 100u;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = true;
  req.wizards = {
      {"Wizards/_start.wzd", 0u, true, false},
      {"Wizards/Greek11.wzd", 0u, false, true},
      {"Wizards/Celtic11.wzd", 1u, false, true},
      {"Wizards/Medieval11.wzd", 1u, false, true},
  };

  const Profile p = decodeInputs(loadRealmBattleInputs(installRoot, req));
  require(p.wizardTeams.size() == 4u && p.wizardTeams[0] == 0u &&
              p.wizardTeams[1] == 0u && p.wizardTeams[2] == 1u &&
              p.wizardTeams[3] == 1u,
          "2v2 teams recorded as {0,0,1,1}");

  // Verify allied vs hostile relations.
  require(p.initial.world.relation[0][1] == 1 &&
              p.initial.world.relation[1][0] == 1 &&
              p.initial.world.relation[2][3] == 1 &&
              p.initial.world.relation[3][2] == 1,
          "2v2 teammates are mutually allied");
  require(p.initial.world.relation[0][2] == 0 &&
              p.initial.world.relation[0][3] == 0 &&
              p.initial.world.relation[1][2] == 0 &&
              p.initial.world.relation[1][3] == 0 &&
              p.initial.world.relation[2][0] == 0 &&
              p.initial.world.relation[3][1] == 0,
          "2v2 opposing teams are mutually hostile");

  // Verify allied vision sharing and regionalDanger sharing.
  require(p.initial.native.ownerVisibility.has_value() &&
              p.initial.native.regionalDanger.has_value(),
          "2v2 visibility and regionalDanger initialized");
  const auto &vis = *p.initial.native.ownerVisibility;
  require(vis.sharing[0][1] == 1 && vis.sharing[1][0] == 1 &&
              vis.sharing[2][3] == 1 && vis.sharing[3][2] == 1,
          "2v2 teammates share owner visibility");
  require(vis.sharing[0][2] == 0 && vis.sharing[0][3] == 0 &&
              vis.sharing[1][2] == 0 && vis.sharing[1][3] == 0,
          "2v2 enemies do not share owner visibility");
  const auto &shared = p.initial.native.regionalDanger->inputs.shared;
  require(shared[0][1] == 1 && shared[1][0] == 1 &&
              shared[2][3] == 1 && shared[3][2] == 1 &&
              shared[0][2] == 0 && shared[1][3] == 0,
          "2v2 regionalDanger sharing matches allied teams");
  require(p.initial.world.creatures[1].ai.visible[0] == 30 &&
              p.initial.world.creatures[0].ai.visible[1] == 30 &&
              p.initial.world.creatures[3].ai.visible[2] == 30,
          "2v2 allied wizards immediately visible to teammates at tick 0");

  auto live = createLive(p, 42u);
  for (int t = 0; t < 25; ++t)
    (void)live.step();
  require(live.tick() == 25u, "2v2 team battle stepped 25 ticks cleanly");
  require(live.continuation().world.relation[0][1] == 1 &&
              live.continuation().world.relation[2][3] == 1 &&
              live.continuation().native.ownerVisibility->sharing[0][1] == 1,
          "2v2 allied relations & vision sharing intact after 25 ticks");
}

void testThreeWayFfaLargeMultiplayerRegion2(const std::filesystem::path &installRoot) {
  RealmBattleRequest req;
  req.realm = "Multiplayer";
  req.regionId = 2u;
  req.regionSeed = 29u;
  req.summonRoster = {10u, 11u, 12u, 15u};
  req.poolCapacity = 18u;
  req.startingMana = 100u;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = true;
  // All 3 wizards AI-controlled (0 human owners).
  req.wizards = {
      {"Wizards/Celtic11.wzd", 0u, false, true},
      {"Wizards/Greek11.wzd", 1u, false, true},
      {"Wizards/Medieval11.wzd", 2u, false, true},
  };

  const Profile p = decodeInputs(loadRealmBattleInputs(installRoot, req));
  const auto dims = p.initial.world.dimensions;
  require(dims.x == 100 && dims.y == 100 && dims.z >= 10,
          "Multiplayer REGION2 stitched to 5x5 = 100x100");
  require(p.regionPlan.has_value() && p.regionPlan->columns == 5u &&
              p.regionPlan->rows == 5u && p.regionPlan->blocks.size() == 25u,
          "Multiplayer REGION2 solved 25 blocks");
  require(!p.initial.native.regions.empty() &&
              p.initial.native.regions.size() <= 4096u,
          "Multiplayer REGION2 100x100 regional graph within 4096 bound");
  require(p.initial.native.wizards->controllers.size() == 3u,
          "3-way FFA initialized 3 controllers");
  require(!p.initial.world.human[0] && !p.initial.world.human[1] &&
              !p.initial.world.human[2],
          "all-AI 3-way FFA sets human[0..2] = false");

  auto live = createLive(p, 29u);
  for (int t = 0; t < 15; ++t)
    (void)live.step();
  require(live.tick() == 15u, "3-way FFA 100x100 stepped 15 ticks cleanly");

  Limits lim;
  lim.bytes = 16u * 1024u * 1024u;
  const State decoded = decodeSnapshot(encodeSnapshot(live.exportState(), lim), lim);
  auto resumed = cs::LiveSession::fromState(decoded, runtime(p));
  require(resumed.tick() == 15u &&
              resumed.continuation().native.wizards->controllers.size() == 3u,
          "3-way FFA 100x100 CMD1 v33 snapshot round-trip succeeded");
}

void testStrictRefusals(const std::filesystem::path &installRoot) {
  RealmBattleRequest base;
  base.realm = "Celtic/Forest";
  base.section = "CFsec50";
  base.summonRoster = {10u, 11u};
  base.poolCapacity = 16u;
  base.enableFullSpellbook = true;
  base.wizards = {
      {"Wizards/_start.wzd", 0u, true, true},
      {"Wizards/Celtic11.wzd", 1u, false, true},
      {"Wizards/Greek11.wzd", 2u, false, true},
  };
  const Bytes validBytes = loadRealmBattleInputs(installRoot, base);

  auto expectLoadReject = [&](const RealmBattleRequest &r, const char *msg) {
    bool rejected = false;
    try {
      (void)loadRealmBattleInputs(installRoot, r);
    } catch (const std::invalid_argument &) {
      rejected = true;
    }
    require(rejected, msg);
  };
  auto expectDecodeReject = [&](const Bytes &b, const char *msg) {
    bool rejected = false;
    try {
      (void)decodeInputs(b);
    } catch (const std::invalid_argument &) {
      rejected = true;
    }
    require(rejected, msg);
  };

  {
    auto r = base;
    r.wizards.resize(1u);
    expectLoadReject(r, "single-wizard multi-wizard request rejected");
  }
  {
    auto r = base;
    r.wizards.push_back({"Wizards/Medieval11.wzd", 3u, false, true});
    r.wizards.push_back({"Wizards/Greek41.wzd", 4u, false, true});
    r.wizards.push_back({"Wizards/Celtic81.wzd", 5u, false, true});
    r.wizards.push_back({"Wizards/Celtic82.wzd", 6u, false, true});
    r.wizards.push_back({"Wizards/Celtic83.wzd", 7u, false, true});
    r.wizards.push_back({"Wizards/Celtic84.wzd", 0u, false, true});
    expectLoadReject(r, "9-wizard request rejected (max 8)");
  }
  {
    auto r = base;
    r.wizards[2].team = 8u;
    expectLoadReject(r, "team >= 8 rejected");
  }
  {
    auto r = base;
    r.initialGuards = {{10u, 0u}, {11u, 3u}};
    expectLoadReject(r, "guard owner >= wizardCount rejected");
  }
  {
    auto r = base;
    for (auto &w : r.wizards)
      w.human = true;
    // All-human multiplayer battles are admitted without an AI owner planner (aafc7a05c6).
    const auto allHumanBytes = loadRealmBattleInputs(installRoot, r);
    const auto allHumanProf = decodeInputs(allHumanBytes);
    require(!allHumanProf.initial.native.ownerPlanner.has_value(),
            "all-human battle should omit AI ownerPlanner");
  }
  {
    auto r = base;
    r.poolCapacity = 6u; // 3 wizards + 3 auto-guards = 6 (no summon slot!)
    expectLoadReject(r, "poolCapacity without summon headroom rejected");
  }
  {
    Bytes badFlag = validBytes;
    badFlag[9] |= 4u; // bit 1024 (outside 0..1023)
    expectDecodeReject(badFlag, "unknown MNMBAT01 flag bit 1024 rejected");
  }
  {
    Bytes truncated(validBytes.begin(), validBytes.end() - 12);
    expectDecodeReject(truncated, "truncated multi-wizard MNMBAT01 rejected");
  }
  {
    Bytes trailing = validBytes;
    trailing.push_back(0xAAu);
    expectDecodeReject(trailing, "trailing byte on multi-wizard MNMBAT01 rejected");
  }
}

void testEightWizardFfaAndPoPAndOutcome(const std::filesystem::path &installRoot) {
  // 1. 8-wizard FFA (engine maximum: 8 controllers + 8 auto-guards + 8 summon slots = 24).
  {
    RealmBattleRequest req;
    req.realm = "Celtic/Forest";
    req.section = "CFsec50";
    req.summonRoster = {1u, 3u, 10u, 11u, 15u, 16u};
    req.poolCapacity = 24u;
    req.startingMana = 100u;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.wizards = {
        {"Wizards/_start.wzd", 0u, true, true},
        {"Wizards/Celtic11.wzd", 1u, false, true},
        {"Wizards/Greek11.wzd", 2u, false, true},
        {"Wizards/Medieval11.wzd", 3u, false, true},
        {"Wizards/Celtic81.wzd", 4u, false, true},
        {"Wizards/Celtic82.wzd", 5u, false, true},
        {"Wizards/Celtic83.wzd", 6u, false, true},
        {"Wizards/Medieval165.wzd", 7u, false, true},
    };

    const Profile p = decodeInputs(loadRealmBattleInputs(installRoot, req));
    require(p.allWizardNames.size() == 8u &&
                p.initial.native.wizards->controllers.size() == 8u,
            "8-wizard FFA initialized all 8 controllers");
    for (unsigned w = 0; w < 8u; ++w) {
      require(p.initial.world.creatures[w].ai.active &&
                  p.initial.world.creatures[w].ai.type == 0u &&
                  p.initial.world.creatures[w].ai.owner == int(w),
              "all 8 wizard actors active with owner 0..7");
      require(p.initial.world.creatures[8u + w].ai.active &&
                  p.initial.world.creatures[8u + w].ai.owner == int(w),
              "all 8 auto-spawned guards active in slots 8..15");
    }
    auto live = createLive(p, 91u);
    for (int t = 0; t < 15; ++t)
      (void)live.step();
    require(live.tick() == 15u &&
                live.continuation().native.wizards->controllers.size() == 8u,
            "8-wizard FFA stepped 15 ticks cleanly");
    Limits lim;
    lim.bytes = 16u * 1024u * 1024u;
    const State decoded = decodeSnapshot(encodeSnapshot(live.exportState(), lim), lim);
    auto resumed = cs::LiveSession::fromState(decoded, runtime(p));
    require(resumed.tick() == 15u &&
                resumed.continuation().native.wizards->controllers.size() == 8u,
            "8-wizard FFA CMD1 v33 snapshot round-trip succeeded");
  }

  // 2. 8-owner Places of Power capture/co-occupation/contest + evaluateBattleOutcome.
  {
    RealmBattleRequest req;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01"; // Contains real MPS Places of Power!
    req.summonRoster = {10u, 11u};
    req.poolCapacity = 16u;
    req.startingMana = 20u;
    req.powerPointsOnly = true;
    req.enableFullSpellbook = true;
    req.wizards = {
        {"Wizards/_start.wzd", 0u, true, false},
        {"Wizards/Greek11.wzd", 0u, false, true},
        {"Wizards/Celtic11.wzd", 1u, false, true},
        {"Wizards/Medieval11.wzd", 1u, false, true},
    };
    Profile p = decodeInputs(loadRealmBattleInputs(installRoot, req));
    require(p.mps.has_value() && !p.mps->powerPoints.empty(),
            "CFsec54 exposes at least one MPS Place of Power");
    const auto pop = p.mps->powerPoints.front();

    // Move everyone far from PoP, then place Owner 2's wizard on the PoP with 0 mana
    // (so neither AI wizard can cast) and step past chaos.cfg ManaRecoveryDelay (30 ticks).
    auto live = createLive(p, 55u);
    live.mutate([&](cs::Continuation &c) {
      for (auto &a : c.world.creatures) {
        if (a.ai.active) {
          // Separate Team 0 (owners 0,1) and Team 1 (owners 2,3) far from the PoP
          // so hostile guards stacked on the same tile don't brawl and trigger death
          // mana refunds during the pure PoP mana isolation check.
          const bool team1 = (a.ai.owner == 2 || a.ai.owner == 3);
          a.ai.position = {team1 ? std::max(1, c.world.dimensions.x - 2) : 1, 1, a.ai.position.z};
        }
      }
      c.world.creatures[2].ai.position = pop;
      c.native.wizards->admission.resource[2] = 0u;
      c.native.wizards->admission.resource[3] = 0u;
    });
    const auto sitesOwner2 = realmPowerSites(live.continuation(), p);
    require(!sitesOwner2.empty() && !sitesOwner2[0].contested &&
                sitesOwner2[0].controllingOwner == 2 &&
                sitesOwner2[0].control == ManaControl::enemy &&
                (sitesOwner2[0].ownerMask & (1u << 2u)) != 0u,
            "Owner 2 captures Place of Power uncontested");
    const unsigned mana2Before = live.continuation().native.wizards->admission.resource[2];
    const unsigned mana3Before = live.continuation().native.wizards->admission.resource[3];
    for (int t = 0; t < 35; ++t) {
      live.mutate([&](cs::Continuation &c) { c.world.creatures[2].ai.position = pop; });
      (void)live.step();
    }
    const unsigned mana2After = live.continuation().native.wizards->admission.resource[2];
    const unsigned mana3After = live.continuation().native.wizards->admission.resource[3];
    const std::string popMsg =
        "Owner 2 earns PoP mana while non-occupying Owner 3 earns none in powerPointsOnly"
        " (m2=" + std::to_string(mana2Before) + "->" + std::to_string(mana2After) +
        " m3=" + std::to_string(mana3Before) + "->" + std::to_string(mana3After) +
        " refunds=" + std::to_string(live.continuation().native.wizards->economy.creatureDeathsRefunded) +
        " popTicks=" + std::to_string(live.continuation().native.wizards->economy.powerPointTicks) + ")";
    require(mana2After > mana2Before && mana3After == mana3Before, popMsg.c_str());

    // Allied co-occupation (Owners 0 & 1 on Team 0): NOT contested!
    live.mutate([&](cs::Continuation &c) {
      c.world.creatures[2].ai.position = {1, 1, c.world.creatures[2].ai.position.z};
      c.world.creatures[0].ai.position = pop;
      c.world.creatures[1].ai.position = pop;
    });
    const auto sitesAllied = realmPowerSites(live.continuation(), p);
    require(!sitesAllied[0].contested &&
                sitesAllied[0].control == ManaControl::player &&
                (sitesAllied[0].ownerMask & 0x03u) == 0x03u,
            "Allied 2v2 teammates co-occupy Place of Power without contesting");

    // Hostile Owner 2 joins -> CONTESTED!
    live.mutate([&](cs::Continuation &c) { c.world.creatures[2].ai.position = pop; });
    const auto sitesContested = realmPowerSites(live.continuation(), p);
    require(sitesContested[0].contested &&
                sitesContested[0].control == ManaControl::contested &&
                sitesContested[0].controllingOwner == -1,
            "Hostile owner entering allied PoP marks it contested");

    // evaluateBattleOutcome for 2v2 teams:
    auto out = evaluateBattleOutcome(live.continuation(), 0);
    require(out.result == BattleResult::ongoing && out.livingWizards == 4u &&
                out.survivingFactions == 2u,
            "2v2 battle with 4 living wizards is ongoing across 2 factions");
    live.mutate([&](cs::Continuation &c) { c.world.creatures[0].ai.health = 0; });
    out = evaluateBattleOutcome(live.continuation(), 0);
    require(out.result == BattleResult::ongoing && out.livingWizards == 3u &&
                out.survivingFactions == 2u,
            "2v2 stays ongoing when Owner 0 falls while allied Owner 1 still fights");
    live.mutate([&](cs::Continuation &c) {
      c.world.creatures[2].ai.health = 0;
      c.world.creatures[3].ai.health = 0;
    });
    out = evaluateBattleOutcome(live.continuation(), 0);
    require(out.result == BattleResult::victory && out.winningOwner == 1 &&
                out.survivingFactions == 1u,
            "2v2 yields team victory when allied Owner 1 is last faction standing");
    live.mutate([&](cs::Continuation &c) { c.world.creatures[1].ai.health = 0; });
    out = evaluateBattleOutcome(live.continuation(), 0);
    require(out.result == BattleResult::draw && out.livingWizards == 0u,
            "all wizards fallen yields draw");
  }
}

void testSevenWizardCampaignMissions(const std::filesystem::path &installRoot) {
  // 1. Medieval REGION16 (Dinas Emrys): 7 simultaneous wizards + 8 armies!
  {
    const auto roster = resolveCampaignWizardRoster(installRoot, "Medieval", 16u);
    require(roster.playerWizardPath == "Wizards/_startMEDIEVAL.wzd" &&
                roster.npcWizardPaths.size() == 6u,
            "Medieval REGION16 resolves player + 6 NPC WZD profiles (7 wizards total)");

    InstalledMissionLoadOptions opts;
    opts.realm = "Medieval";
    opts.regionId = 16;
    opts.poolCapacity = 24u;
    opts.stitchFullRegion = true;
    opts.startEnemyWizardDormant = false;
    opts.loadCampaignWizardProfiles = true;
    opts.autoCompleteDialogue = true;

    const auto loaded = loadInstalledCampaignMission(installRoot, opts);
    require(loaded.profile.initial.world.dimensions.x == 100 &&
                loaded.profile.initial.world.dimensions.y == 100,
            "Medieval REGION16 (Dinas Emrys, empty Random) stitched to 100x100");
    require(loaded.profile.allWizardNames.size() == 7u &&
                loaded.profile.initial.native.wizards->controllers.size() == 7u,
            "Medieval REGION16 initialized all 7 simultaneous wizard controllers");
    require(loaded.missionConfig.playerName == "Cornelius",
            "Medieval REGION16 player is Cornelius");
    // Verify authentic Boss/Ally stats from Medieval161..166.wzd
    // (RBF-09 applies SP1's UndeadLucan rename to Medieval164.wzd / REGION16 Army_3):
    require(loaded.profile.allWizardNames[1] == "ChaosOverlord" &&
                loaded.profile.initial.world.creatures[1].ai.maximumHealth == 2000u &&
                loaded.profile.allWizardNames[2] == "NeutralOverlord" &&
                loaded.profile.initial.world.creatures[2].ai.maximumHealth == 2500u &&
                loaded.profile.allWizardNames[3] == "LawOverlord" &&
                loaded.profile.initial.world.creatures[3].ai.maximumHealth == 3000u &&
                loaded.profile.allWizardNames[4] == "UndeadLucan" &&
                loaded.profile.allWizardNames[5] == "Ariadne" &&
                loaded.profile.allWizardNames[6] == "Percival",
            "Medieval REGION16 loaded all 6 authentic NPC wizards with exact HP");

    auto mission = loaded.start(17u);
    require(mission.ownerForArmy("Cornelius") == 0 &&
                mission.ownerForArmy("ChaosOverlord") == 1 &&
                mission.ownerForArmy("NeutralOverlord") == 2 &&
                mission.ownerForArmy("LawOverlord") == 3 &&
                mission.ownerForArmy("UndeadLucan") == 4 &&
                mission.ownerForArmy("Ariadne") == 5 &&
                mission.ownerForArmy("Percival") == 6 &&
                mission.ownerForArmy("Wandering") == 7,
            "Medieval REGION16 mapped all 8 armies cleanly to owners 0..7");

    // Verify authentic F/E diplomacy synced into LiveSession:
    const auto &rel = mission.session().continuation().world.relation;
    require(rel[0][4] == 1 && rel[0][5] == 1 && rel[0][6] == 1 &&
                rel[1][2] == 1 && rel[2][3] == 1 &&
                rel[0][1] == 0 && rel[0][2] == 0 && rel[0][3] == 0,
            "Medieval REGION16 synced 4v3 wizard alliance (Cornelius/Lucan/Ariadne/Percival vs 3 Overlords)");

    for (int t = 0; t < 15; ++t)
      (void)mission.step();
    require(mission.session().tick() == 15u,
            "Medieval REGION16 7-wizard campaign mission stepped 15 ticks cleanly");

    const Bytes cpBytes = mission.exportCheckpointBytes();
    auto resumed = loaded.resume(cpBytes);
    require(resumed.session().tick() == 15u &&
                resumed.session().continuation().native.wizards->controllers.size() == 7u &&
                resumed.ownerForArmy("Ariadne") == 5 &&
                resumed.ownerForArmy("LawOverlord") == 3,
            "Medieval REGION16 MNMMIS01 checkpoint preserved all 7 controllers & 8-army owners");
  }

  // 2. Celtic REGION8 (Army_0 = WANDERING, Army_1 = Cornelius; 5 wizards, dormant NPCs):
  {
    InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 8;
    opts.poolCapacity = 24u;
    opts.stitchFullRegion = true;
    opts.startEnemyWizardDormant = true;
    opts.loadCampaignWizardProfiles = true;
    opts.autoCompleteDialogue = true;

    const auto loaded = loadInstalledCampaignMission(installRoot, opts);
    require(loaded.missionConfig.playerName == "Cornelius",
            "Celtic REGION8 resolves Cornelius as player even when Army_0 is WANDERING");
    require(loaded.profile.allWizardNames.size() == 5u &&
                loaded.profile.allWizardNames[1] == "Bertilak" &&
                loaded.profile.allWizardNames[2] == "Percival" &&
                loaded.profile.allWizardNames[3] == "Lucan" &&
                loaded.profile.allWizardNames[4] == "Overlord" &&
                loaded.profile.initial.world.creatures[4].ai.maximumHealth == 10000u,
            "Celtic REGION8 loaded all 5 authentic wizard profiles including 10000-HP Overlord");

    auto mission = loaded.start(23u);
    const auto &c = mission.session().continuation();
    require(c.world.creatures[0].ai.active, "Cornelius starts active");
    for (unsigned w = 1u; w < 5u; ++w) {
      require(!c.world.creatures[w].ai.active,
              "Celtic REGION8 dormant NPC wizards 1..4 start inactive until script deployment");
    }
    require(c.world.relation[0][2] == 1 && c.world.relation[0][3] == 1 &&
                c.world.relation[0][1] == 0 && c.world.relation[0][4] == 0,
            "Celtic REGION8 synced Cornelius/Percival/Lucan vs Bertilak/Overlord diplomacy");

    for (int t = 0; t < 15; ++t)
      (void)mission.step();
    require(mission.session().tick() == 15u,
            "Celtic REGION8 5-wizard campaign mission stepped 15 ticks cleanly");
  }

  // 3. Opt-in SP1 (v1.1) balance overlay on Greek REGION3 (The Elysian Fields):
  //    default sp1Balance=false preserves v1.000 stats; sp1Balance=true applies SP1
  //    creature HP (Elf/Vampire/Eye), spell costs/ranges, and Greek31/32 wizard caps.
  {
    InstalledMissionLoadOptions baseOpts;
    baseOpts.realm = "Greek";
    baseOpts.regionId = 3;
    baseOpts.poolCapacity = 24u;
    baseOpts.stitchFullRegion = true;
    baseOpts.loadCampaignWizardProfiles = true;
    baseOpts.autoCompleteDialogue = true;

    baseOpts.sp1Balance = false;
    const auto v100 = loadInstalledCampaignMission(installRoot, baseOpts);

    InstalledMissionLoadOptions sp1Opts = baseOpts;
    sp1Opts.sp1Balance = true;
    const auto sp1 = loadInstalledCampaignMission(installRoot, sp1Opts);

    require(v100.profile.dynamicSpecies.at(3u).maximumHealth == 70u &&
                sp1.profile.dynamicSpecies.at(3u).maximumHealth == 75u &&
                v100.profile.dynamicSpecies.at(12u).maximumHealth == 130u &&
                sp1.profile.dynamicSpecies.at(12u).maximumHealth == 120u &&
                v100.profile.dynamicSpecies.at(22u).maximumHealth == 125u &&
                sp1.profile.dynamicSpecies.at(22u).maximumHealth == 170u,
            "SP1 balance overlay updates Elf (70->75), Vampire (130->120), Eye (125->170) HP");
    const auto &v100W = v100.profile.initial.native.wizards;
    const auto &sp1W = sp1.profile.initial.native.wizards;
    require(v100W && sp1W &&
                v100W->admission.spells.at(69u).cost == 90u &&
                sp1W->admission.spells.at(69u).cost == 45u &&
                v100W->admission.spells.at(71u).cost == 6u &&
                sp1W->admission.spells.at(71u).cost == 7u &&
                v100W->spells.at(99u).range == 16 &&
                sp1W->spells.at(99u).range == 12,
            "SP1 balance overlay updates spell mana costs and Fire Attack range");
    require(v100W->controllers.size() >= 3u && sp1W->controllers.size() >= 3u &&
                v100W->controllers[1].maximumMana == 140u &&
                sp1W->controllers[1].maximumMana == 120u &&
                v100W->controllers[1].spellbook.controlLimit == 12u &&
                sp1W->controllers[1].spellbook.controlLimit == 8u &&
                v100W->controllers[2].maximumMana == 250u &&
                sp1W->controllers[2].maximumMana == 200u,
            "SP1 balance overlay updates Greek31 (Dionysus) and Greek32 (Ariadne) wizard caps");
  }
}

void testQuickBattlePe32StatHandicapLivesAndManaSpriteParity(
    const std::filesystem::path &installRoot) {
  // 1. 4-wizard Quick Battle with Handicap (0x00592450), zero initial guards, PoP spawning,
  //    Mana Sprite respawn tracking, and multiplayer flag (0x68991c).
  {
    RealmBattleRequest req;
    req.realm = "Multiplayer";
    req.regionId = 1u;
    req.regionSeed = 18u;
    req.summonRoster = allCreatureSpecies();
    req.poolCapacity = 24u;
    req.startingMana = 160u;
    req.humanPlayer = true;
    req.powerPointsOnly = true;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.quickBattlePlacesOfPower = 4u;
    req.quickBattleManaSprites = 6u;
    req.quickBattleArtefacts = 10u;
    req.quickBattleHealth = 400u;
    req.quickBattleControlLimit = 20u;
    req.quickBattleLives = 3u;
    req.quickBattleGameTime = 15u;
    req.quickBattleHandicaps = std::array<unsigned, 8>{12u, 0u, 5u, 50u, 0u, 0u, 0u, 0u};
    req.quickBattleNoInitialGuards = true;
    req.wizards = {
        {"", 0u, true, false},
        {"", 1u, false, false},
        {"", 2u, false, false},
        {"", 3u, false, false},
    };

    const Profile p = decodeInputs(loadRealmBattleInputs(installRoot, req));
    require(p.multiplayer, "Quick Battle must set Profile::multiplayer (0x68991c)");
    require(p.quickBattleLives == 3u && p.quickBattleGameTime == 15u &&
                p.maxManaSprites == 6u && p.manaSpriteRegenRate > 0u,
            "Quick Battle rules propagated onto Profile");

    // Zero fake starting guards: exactly 4 active creatures (the 4 wizards).
    unsigned activeCount = 0u;
    for (const auto &a : p.initial.world.creatures)
      if (a.ai.active)
        ++activeCount;
    require(activeCount == 4u, "Quick Battle spawns wizards alone with zero fake starting guards");

    // Exact Chaos.exe 0x00592450 handicap scaling across all 4 wizards:
    // val - (val * handicap) / 100
    const std::array<unsigned, 4> expHp{{352u, 400u, 380u, 200u}};
    const std::array<unsigned, 4> expMana{{141u, 160u, 152u, 80u}};
    const std::array<unsigned, 4> expCtrl{{18u, 20u, 19u, 10u}};
    const auto &ws = *p.initial.native.wizards;
    require(ws.controllers.size() == 4u && ws.quickBattleRuntimes.size() == 4u,
            "Quick Battle runtimes initialized for all 4 wizards");
    require(p.mps && p.mps->powerPoints.size() == 4u, "4 Places of Power deployed");
    for (unsigned w = 0u; w < 4u; ++w) {
      const auto &a = p.initial.world.creatures[w];
      require(a.ai.active && a.ai.health == expHp[w] && a.ai.maximumHealth == expHp[w],
              "Quick Battle wizard HP matches 0x00592450 handicap formula");
      require(ws.controllers[w].maximumMana == expMana[w] &&
                  ws.admission.resource[w] == expMana[w] * 256u,
              "Quick Battle wizard mana matches 0x00592450 handicap formula");
      require(ws.controllers[w].spellbook.controlLimit == expCtrl[w],
              "Quick Battle wizard control limit matches 0x00592450 handicap formula");
      require(ws.quickBattleRuntimes[w].remainingLives == 3u &&
                  ws.quickBattleRuntimes[w].handicapPct == (*req.quickBattleHandicaps)[w],
              "Quick Battle runtime tracks lives and handicap");
      bool onPop = false;
      for (const auto &pt : p.mps->powerPoints) {
        if (pt == a.ai.position) {
          onPop = true;
          break;
        }
      }
      require(onPop, "Quick Battle wizard spawned directly on a Place of Power");
    }
    require(p.initial.native.activeManaSpriteCount == 6u &&
                !p.initial.native.manaSpriteRespawnCells.empty(),
            "Quick Battle tracks activeManaSpriteCount and manaSpriteRespawnCells");

    // Verify CMD1 v43 snapshot round-trip preserves quickBattleRuntimes.
    auto live = createLive(p, 18u);
    for (int t = 0; t < 5; ++t)
      (void)live.step();
    Limits lim;
    lim.bytes = 16u * 1024u * 1024u;
    const State decoded = decodeSnapshot(encodeSnapshot(live.exportState(), lim), lim);
    auto resumed = cs::LiveSession::fromState(decoded, runtime(p));
    require(resumed.continuation().native.wizards->quickBattleRuntimes.size() == 4u &&
                resumed.continuation().native.wizards->quickBattleRuntimes[0].remainingLives == 3u &&
                resumed.continuation().native.wizards->quickBattleRuntimes[3].handicapPct == 50u,
            "CMD1 v43 snapshot round-trip preserves quickBattleRuntimes");
  }

  // 2. Quick Battle Lives > 1: lethal wizard kill updates kills/deaths/score, keeps battle
  //    ongoing during 50-tick respawn timer, respawns wizard at full HP/mana, and ends
  //    battle once remainingLives reaches 0. Also verify ManaSpriteRegenRate respawn.
  {
    RealmBattleRequest req;
    req.realm = "Multiplayer";
    req.regionId = 4u;
    req.regionSeed = 19u;
    req.summonRoster = {1u, 3u, 10u};
    req.poolCapacity = 16u;
    req.startingMana = 120u;
    req.humanPlayer = true;
    req.powerPointsOnly = true;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = false;
    req.quickBattlePlacesOfPower = 2u;
    req.quickBattleManaSprites = 4u;
    req.quickBattleArtefacts = 5u;
    req.quickBattleHealth = 300u;
    req.quickBattleControlLimit = 15u;
    req.quickBattleLives = 2u;
    req.quickBattleNoInitialGuards = true;
    req.wizards = {
        {"", 0u, true, false},
        {"", 1u, false, false},
    };

    const Profile p = decodeInputs(loadRealmBattleInputs(installRoot, req));
    auto live = createLive(p, 19u);
    // Simulate lethal kill of Wizard 1 by Wizard 0 via combat damage service.
    live.mutateWithCommands([&](cs::Continuation &c, cs::model::OwnedCreatureCommands &cmds) {
      auto fx = consequences(p)(c);
      if (fx.bindCommands)
        fx.bindCommands(cmds);
      fx.damage(c.world.creatures[1], 500, 0, 0u);
    });
    {
      const auto &c = live.continuation();
      const auto &qb = c.native.wizards->quickBattleRuntimes;
      require(c.world.creatures[1].ai.health == 0u, "killed wizard 1 has 0 HP while respawning");
      // Exact Chaos.exe 0x00507a60 (damage score +/-300) + 0x0050778c (kill bonus +/-300) = +/-600.
      require(qb[1].deaths == 1u && qb[1].remainingLives == 1u &&
                  qb[1].respawnTimerTicks == 50u && qb[1].score == -600,
              "victim deaths/lives/50-tick respawn timer/score updated on death");
      require(qb[0].kills == 1u && qb[0].score == 600,
              "killer kills and damage+kill bonus score updated on wizard kill");
      const auto outcomeMid = evaluateBattleOutcome(c, 0);
      require(outcomeMid.result == BattleResult::ongoing,
              "battle stays ongoing while killed wizard has remaining lives & respawn timer");
    }
    for (int t = 0; t < 49; ++t)
      (void)live.step();
    require(live.continuation().world.creatures[1].ai.health == 0u &&
                live.continuation().native.wizards->quickBattleRuntimes[1].respawnTimerTicks == 1u,
            "wizard 1 still awaiting final tick of 50-tick respawn timer");
    (void)live.step();
    {
      const auto &c = live.continuation();
      const auto &w1 = c.world.creatures[1];
      const unsigned w1Mana = c.native.wizards->admission.resource[1];
      if (!w1.ai.active || w1.ai.health != 300u || w1Mana == 0u || w1Mana > 120u * 256u) {
        throw std::runtime_error("wizard 1 respawn mismatch: active=" +
                                 std::to_string(w1.ai.active) +
                                 " hp=" + std::to_string(w1.ai.health) +
                                 " manaFp8=" + std::to_string(w1Mana));
      }
      // Exact Chaos.exe 0x00507880..0x005078d7 + 0x004f3930: respawn grants
      // (initialLives - remBeforeDec) + otherHeldPoPs + 1 = 0 + 1 + 1 = 2 catch-up Mana Sprites.
      unsigned spriteSlots = 0u;
      for (const auto &it : w1.inventory)
        if (it.available != 0u && it.kind == 19u)
          spriteSlots += (it.count > 0u ? it.count : 1u);
      require(spriteSlots == 2u,
              "0x00507880: respawned wizard must receive exact catch-up Mana Sprites (2)");
    }
    // Partial non-lethal 50-HP hit updates Quick Battle damage score (+/-50) without kill bonus.
    live.mutateWithCommands([&](cs::Continuation &c, cs::model::OwnedCreatureCommands &cmds) {
      auto fx = consequences(p)(c);
      if (fx.bindCommands)
        fx.bindCommands(cmds);
      fx.damage(c.world.creatures[1], 50, 0, 0u);
    });
    require(live.continuation().native.wizards->quickBattleRuntimes[0].score == 650 &&
                live.continuation().native.wizards->quickBattleRuntimes[1].score == -650 &&
                live.continuation().native.wizards->quickBattleRuntimes[0].kills == 1u,
            "0x00507a60: non-lethal wizard hit must update Quick Battle damage score (+/-50)");
    // Second kill exhausts final life (remaining 250 HP damage + 300 kill bonus = +550 -> 1200) -> Victory!
    live.mutateWithCommands([&](cs::Continuation &c, cs::model::OwnedCreatureCommands &cmds) {
      auto fx = consequences(p)(c);
      if (fx.bindCommands)
        fx.bindCommands(cmds);
      fx.damage(c.world.creatures[1], 500, 0, 0u);
    });
    {
      const auto &c = live.continuation();
      const auto &qb = c.native.wizards->quickBattleRuntimes;
      require(qb[0].remainingLives == 0u && qb[1].remainingLives == 0u &&
                  qb[1].respawnTimerTicks == 0u &&
                  qb[1].deaths == 2u && qb[0].kills == 2u && qb[0].score == 1200 &&
                  qb[1].score == -1200,
              "0x0046f000: final kill zeroes all remainingLives and accumulates kills/deaths/score");
      const auto outcomeEnd = evaluateBattleOutcome(c, 0);
      require(outcomeEnd.result == BattleResult::victory && outcomeEnd.winningOwner == 0,
              "battle ends in victory once rival exhausts all Quick Battle lives");
    }

    // Verify periodic ManaSpriteRegenRate respawn (0x0046b8b9 -> 0x004f7540) replenishes activeManaSpriteCount.
    live.mutateWithCommands([&](cs::Continuation &c, cs::model::OwnedCreatureCommands &) {
      for (auto &wo : c.native.worldObjects) {
        if (wo.active && wo.objectType == 19u) {
          wo.active = false;
          if (c.native.activeManaSpriteCount > 0u)
            --c.native.activeManaSpriteCount;
          break;
        }
      }
      c.native.wizards->manaSpriteRegenTicks = p.manaSpriteRegenRate;
    });
    const unsigned beforeRegen = live.continuation().native.activeManaSpriteCount;
    for (int t = 0; t < 16 && live.continuation().native.activeManaSpriteCount == beforeRegen; ++t)
      (void)live.step();
    require(live.continuation().native.activeManaSpriteCount == beforeRegen + 1u,
            "ManaSpriteRegenRate periodic respawn replenished missing Mana Sprite");
  }

  // 4. Mid-match AI wizard death (T20) -> 50-tick respawn (T70) -> second kill (T85)
  //    with strategic AI active (regression for stale CommandBehaviorBinding::death
  //    deleting respawned wizard on respawn tick and task-serial conservation).
  {
    RealmBattleRequest req;
    req.realm = "Multiplayer";
    req.regionId = 4u;
    req.regionSeed = 18u;
    req.summonRoster = allCreatureSpecies();
    req.poolCapacity = 64u;
    req.startingMana = 120u;
    req.difficulty = 0u;
    req.humanPlayer = true;
    req.powerPointsOnly = true;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.talismans = {3u, 3u, 3u};
    req.quickBattlePlacesOfPower = 2u;
    req.quickBattleManaSprites = 4u;
    req.quickBattleArtefacts = 4u;
    req.quickBattleHealth = 200u;
    req.quickBattleControlLimit = 15u;
    req.quickBattleLives = 3u;
    req.quickBattleMagicItems = 15u;
    req.quickBattleNoInitialGuards = true;
    req.wizards = {{"", 0u, true, false}, {"", 1u, false, false}};

    const Profile p = decodeInputs(loadRealmBattleInputs(installRoot, req));
    auto live = createLive(p, 18u);
    auto killW1 = [&]() {
      live.mutateWithCommands([&](cs::Continuation &c, cs::model::OwnedCreatureCommands &cmds) {
        auto fx = consequences(p)(c);
        if (fx.bindCommands)
          fx.bindCommands(cmds);
        fx.damage(c.world.creatures[1], 9999, 0, 0u);
        cs::updateNativeWorldPlannerSources(c);
      });
    };
    for (int t = 1; t <= 20; ++t)
      (void)live.step();
    killW1();
    require(live.continuation().native.wizards->quickBattleRuntimes[1].remainingLives == 2u &&
                live.continuation().native.wizards->quickBattleRuntimes[1].respawnTimerTicks == 50u &&
                live.continuation().native.wizards->quickBattleRuntimes[0].score == 400,
            "mid-match T20 kill schedules 50-tick respawn and awards +400 score");
    for (int t = 21; t <= 70; ++t)
      (void)live.step();
    {
      const auto &c = live.continuation();
      const auto &w1 = c.world.creatures[1];
      require(w1.ai.active && w1.ai.health == 200u,
              "mid-match AI wizard must remain alive with full 200 HP after T70 respawn");
      require(evaluateBattleOutcome(c, 0).result == BattleResult::ongoing,
              "match stays ongoing after T70 respawn with 2 lives remaining");
      unsigned sprites = 0u;
      for (const auto &it : w1.inventory)
        if (it.available != 0u && it.kind == 19u)
          sprites += (it.count > 0u ? it.count : 1u);
      require(sprites == 2u,
              "T70 respawned wizard receives exact 2 catch-up Mana Sprites");
    }
    for (int t = 71; t <= 85; ++t)
      (void)live.step();
    killW1();
    {
      const auto &qb = live.continuation().native.wizards->quickBattleRuntimes;
      require(qb[0].kills == 2u && qb[0].score == 800 &&
                  qb[1].deaths == 2u && qb[1].score == -800 &&
                  qb[1].remainingLives == 1u && qb[1].respawnTimerTicks == 50u,
              "second mid-match kill at T85 accumulates +800/-800 and schedules next respawn");
    }
  }

  // 5. Quick Battle edge mechanics: GameTime expiry (win & tie + CMD1 v44 roundtrip),
  //    self-kill & environment-kill scoring with escalating catch-up Mana Sprites,
  //    and drop-artefact / skip-Mana-Sprite on Quick Battle death (0x005137d0).
  {
    RealmBattleRequest req;
    req.realm = "Multiplayer";
    req.regionId = 4u;
    req.regionSeed = 18u;
    req.summonRoster = allCreatureSpecies();
    req.poolCapacity = 64u;
    req.startingMana = 120u;
    req.difficulty = 0u;
    req.humanPlayer = true;
    req.powerPointsOnly = true;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = false;
    req.talismans = {3u, 3u, 3u};
    req.quickBattlePlacesOfPower = 2u;
    req.quickBattleManaSprites = 4u;
    req.quickBattleArtefacts = 4u;
    req.quickBattleHealth = 200u;
    req.quickBattleControlLimit = 15u;
    req.quickBattleLives = 3u;
    req.quickBattleGameTime = 5u;
    req.quickBattleMagicItems = 0u;
    req.quickBattleNoInitialGuards = true;
    req.wizards = {{"", 0u, true, false}, {"", 1u, false, false}};

    const Profile p = decodeInputs(loadRealmBattleInputs(installRoot, req));
    // 5a. GameTime expiry win (+50 partial hit -> victory on expiry, all remainingLives zeroed) + v44 roundtrip
    {
      auto live = createLive(p, 18u);
      require(live.continuation().native.wizards->quickBattleRemainingTicks == 5u * 60u * 15u &&
                  !live.continuation().native.wizards->quickBattleTimeExpired,
              "GameTime=5 initializes 4500 ticks (5 min * 60s * 15Hz)");
      live.mutateWithCommands([&](cs::Continuation &c, cs::model::OwnedCreatureCommands &cmds) {
        auto fx = consequences(p)(c);
        if (fx.bindCommands) fx.bindCommands(cmds);
        fx.damage(c.world.creatures[1], 50, 0, 0u);
        c.native.wizards->quickBattleRemainingTicks = 1u;
      });
      (void)live.step();
      const auto &c = live.continuation();
      const auto &ws = *c.native.wizards;
      require(ws.quickBattleTimeExpired && ws.quickBattleRemainingTicks == 0u,
              "0x0046ba24: GameTime expiry sets quickBattleTimeExpired");
      require(ws.quickBattleRuntimes[0].remainingLives == 0u &&
                  ws.quickBattleRuntimes[1].remainingLives == 0u &&
                  ws.quickBattleRuntimes[0].score == 50 &&
                  ws.quickBattleRuntimes[1].score == -50,
              "0x0046bb5f: GameTime expiry zeroes all remainingLives and preserves scores");
      const auto out = evaluateBattleOutcome(c, 0);
      require(out.result == BattleResult::victory && out.winningOwner == 0,
              "GameTime expiry awards victory to highest-scoring owner");
      const auto rtBytes = cs::encode(c);
      const auto rtDecoded = cs::decode(rtBytes);
      require(rtDecoded.native.wizards &&
                  rtDecoded.native.wizards->quickBattleTimeExpired &&
                  rtDecoded.native.wizards->quickBattleRemainingTicks == 0u &&
                  rtDecoded.native.wizards->quickBattleRuntimes[0].score == 50,
              "CMD1 v44 roundtrip preserves Quick Battle timer expiry state");
    }
    // 5b. GameTime expiry tie (0 == 0 -> draw)
    {
      auto live = createLive(p, 18u);
      live.mutateWithCommands([&](cs::Continuation &c, cs::model::OwnedCreatureCommands &) {
        c.native.wizards->quickBattleRemainingTicks = 1u;
      });
      (void)live.step();
      const auto out = evaluateBattleOutcome(live.continuation(), 0);
      require(out.result == BattleResult::draw && out.winningOwner == -1,
              "GameTime expiry with tied top scores resolves to draw");
    }
    // 5c. Self-kill (killer=1), env-kill (killer=-1), escalating catch-up sprites (2 -> 3),
    //     and drop carried artefact (15) while skipping Mana Sprite (19) on death (0x005137d0)
    {
      auto live = createLive(p, 18u);
      auto countActiveWo = [](const cs::Continuation &c) -> unsigned {
        unsigned n = 0u;
        for (const auto &wo : c.native.worldObjects)
          if (wo.active) ++n;
        return n;
      };
      const unsigned baseWo = countActiveWo(live.continuation());
      const unsigned baseMs = live.continuation().native.activeManaSpriteCount;
      // Give Wizard 1 both a Mana Sprite (19) and Glasses of Vision (15), then self-kill (killer=1).
      live.mutateWithCommands([&](cs::Continuation &c, cs::model::OwnedCreatureCommands &cmds) {
        auto &w1 = c.world.creatures[1];
        w1.inventory[0] = {19u, 30u, 1u, 1u};
        w1.inventory[1] = {15u, 1u, 1u, 1u};
        w1.inventoryCount = 2u;
        auto fx = consequences(p)(c);
        if (fx.bindCommands) fx.bindCommands(cmds);
        fx.damage(w1, 9999, 1, 1u);
        cs::updateNativeWorldPlannerSources(c);
      });
      {
        const auto &c = live.continuation();
        const auto &qb = c.native.wizards->quickBattleRuntimes;
        require(qb[0].kills == 0u && qb[0].score == 0 &&
                    qb[1].kills == 0u && qb[1].deaths == 1u && qb[1].score == -400 &&
                    qb[1].remainingLives == 2u && qb[1].respawnTimerTicks == 50u,
                "0x005077d3: self-kill penalizes victim -400 without crediting any killer");
        bool foundDroppedGlasses = false;
        for (const auto &wo : c.native.worldObjects)
          if (wo.active && wo.objectType == 15u)
            foundDroppedGlasses = true;
        require(foundDroppedGlasses && countActiveWo(c) == baseWo + 1u &&
                    c.native.activeManaSpriteCount == baseMs,
                "0x0051381b: Quick Battle death drops carried artefact (15) and skips Mana Sprite (19)");
      }
      for (int t = 0; t < 50; ++t)
        (void)live.step();
      {
        const auto &w1 = live.continuation().world.creatures[1];
        unsigned sprites = 0u;
        for (const auto &it : w1.inventory)
          if (it.available != 0u && it.kind == 19u)
            sprites += (it.count > 0u ? it.count : 1u);
        require(w1.ai.active && w1.ai.health == 200u && sprites == 2u,
                "first respawn after self-kill grants 2 catch-up Mana Sprites");
      }
      // Second kill by environment (killer=-1) -> no killer credit, 3 catch-up Mana Sprites on respawn.
      live.mutateWithCommands([&](cs::Continuation &c, cs::model::OwnedCreatureCommands &cmds) {
        auto fx = consequences(p)(c);
        if (fx.bindCommands) fx.bindCommands(cmds);
        fx.damage(c.world.creatures[1], 9999, -1, UINT32_MAX);
        cs::updateNativeWorldPlannerSources(c);
      });
      for (int t = 0; t < 50; ++t)
        (void)live.step();
      {
        const auto &c = live.continuation();
        const auto &qb = c.native.wizards->quickBattleRuntimes;
        const auto &w1 = c.world.creatures[1];
        unsigned sprites = 0u;
        for (const auto &it : w1.inventory)
          if (it.available != 0u && it.kind == 19u)
            sprites += (it.count > 0u ? it.count : 1u);
        require(qb[0].kills == 0u && qb[0].score == 0 &&
                    qb[1].deaths == 2u && qb[1].score == -800 &&
                    qb[1].remainingLives == 1u && w1.ai.active && w1.ai.health == 200u &&
                    sprites == 3u,
                "0x005077ce: environment kill gives 0 killer credit and escalates respawn sprites to 3");
      }
    }
  }
}

void testQuickBattleMagicItemsAndTick1BootstrapParity(
    const std::filesystem::path &installRoot) {
  // 1. quickBattleMagicItems == 0 -> AI wizards start with 0 learned spells,
  //    no phantom strat.items mana shards, and 0 casts/summons over 35 ticks.
  {
    RealmBattleRequest req;
    req.realm = "Multiplayer";
    req.regionId = 1u;
    req.regionSeed = 18u;
    req.summonRoster = allCreatureSpecies();
    req.poolCapacity = 24u;
    req.startingMana = 120u;
    req.humanPlayer = true;
    req.powerPointsOnly = true;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.talismans = {3u, 3u, 3u};
    req.quickBattlePlacesOfPower = 4u;
    req.quickBattleManaSprites = 5u;
    req.quickBattleArtefacts = 5u;
    req.quickBattleHealth = 400u;
    req.quickBattleControlLimit = 20u;
    req.quickBattleLives = 1u;
    req.quickBattleMagicItems = 0u;
    req.quickBattleNoInitialGuards = true;
    req.wizards = {{"", 0u, true, false}, {"", 1u, false, false}};

    const Profile p = decodeInputs(loadRealmBattleInputs(installRoot, req));
    const auto &ws0 = *p.initial.native.wizards;
    require(ws0.strategic.items.empty(),
            "Quick Battle must not populate synthetic phantom strat.items");
    unsigned aiLearned = 0u;
    for (unsigned sp = 0u; sp < ws0.controllers[1].learned.size(); ++sp)
      if (ws0.controllers[1].learned[sp])
        ++aiLearned;
    require(aiLearned == 0u,
            "Quick Battle magicItems==0 must leave AI wizard with 0 learned spells");

    auto live = createLive(p, 18u);
    for (int t = 0; t < 35; ++t)
      (void)live.step();
    const auto &c = live.continuation();
    require(c.native.wizards->admission.resource[1] == 120u * 256u &&
                c.native.wizards->casts == 0u,
            "Quick Battle magicItems==0 AI wizard must not cast or summon");
  }

  // 2. 4-wizard Quick Battle with quickBattleMagicItems == 15 -> each AI wizard
  //    receives its own sampled & optimized talisman spellbook and casts on Tick 1
  //    (0x0046b598 unlimited bootstrap), materializing opening summons by Tick 3.
  {
    RealmBattleRequest req;
    req.realm = "Multiplayer";
    req.regionId = 5u;
    req.regionSeed = 18u;
    req.summonRoster = allCreatureSpecies();
    req.poolCapacity = 24u;
    req.startingMana = 160u;
    req.humanPlayer = true;
    req.powerPointsOnly = true;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.talismans = {3u, 3u, 3u};
    req.quickBattlePlacesOfPower = 6u;
    req.quickBattleManaSprites = 10u;
    req.quickBattleArtefacts = 15u;
    req.quickBattleHealth = 500u;
    req.quickBattleControlLimit = 25u;
    req.quickBattleLives = 1u;
    req.quickBattleMagicItems = 15u;
    req.quickBattleNoInitialGuards = true;
    req.wizards = {
        {"", 0u, true, false},
        {"", 1u, false, false},
        {"", 2u, false, false},
        {"", 3u, false, false},
    };

    const Profile p = decodeInputs(loadRealmBattleInputs(installRoot, req));
    const auto &ws0 = *p.initial.native.wizards;
    require(ws0.strategic.items.empty(),
            "4-wizard Quick Battle must not populate synthetic phantom strat.items");
    for (unsigned w = 1u; w < 4u; ++w) {
      unsigned cnt = 0u;
      for (unsigned sp = 0u; sp < ws0.controllers[w].learned.size(); ++sp)
        if (ws0.controllers[w].learned[sp])
          ++cnt;
      require(cnt >= 1u && cnt <= 9u,
              "Quick Battle magicItems==15 with 3/3/3 talismans must learn 1..9 spells");
    }

    auto live = createLive(p, 18u);
    (void)live.step(); // Tick 1 bootstrap
    const auto &c1 = live.continuation();
    for (unsigned w = 1u; w < 4u; ++w) {
      require(c1.native.wizards->admission.resource[w] < 160u * 256u,
              "4-wizard Quick Battle AI wizards must cast on Tick 1 bootstrap");
    }
    for (int t = 2; t <= 4; ++t)
      (void)live.step();
    const auto &c4 = live.continuation();
    unsigned activeCreatures = 0u;
    for (const auto &a : c4.world.creatures)
      if (a.ai.active && a.ai.health > 0u)
        ++activeCreatures;
    require(activeCreatures >= 7u,
            "4-wizard Quick Battle Tick-1 AI casts must materialize opening summons by Tick 4");
  }

  // 3. Shared match magic-item pool (0x004ae6a8 -> 0x005751b0) + long-run invariants:
  //    a) All wizards in a Quick Battle share the same sampled match ingredient pool
  //       even under asymmetric handicaps, while each AI wizard independently optimizes
  //       its 9 talisman spells against its own handicap-scaled maxMana.
  //    b) Zero-PoP Quick Battle produces 0 powerPointTicks while allowing casting/summoning.
  //    c) 4-wizard 160-tick skirmish preserves mana/HP/controlLimit/manaSprite bounds.
  {
    RealmBattleRequest req;
    req.realm = "Multiplayer";
    req.regionId = 13u;
    req.regionSeed = 18u;
    req.summonRoster = allCreatureSpecies();
    req.poolCapacity = 64u;
    req.startingMana = 160u;
    req.difficulty = 0u;
    req.humanPlayer = true;
    req.powerPointsOnly = true;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.talismans = {3u, 3u, 3u};
    req.quickBattlePlacesOfPower = 4u;
    req.quickBattleManaSprites = 6u;
    req.quickBattleArtefacts = 10u;
    req.quickBattleHealth = 400u;
    req.quickBattleControlLimit = 20u;
    req.quickBattleLives = 2u;
    req.quickBattleMagicItems = 15u;
    req.quickBattleHandicaps = std::array<unsigned, 8>{25u, 0u, 50u, 0u, 0u, 0u, 0u, 0u};
    req.quickBattleNoInitialGuards = true;
    req.wizards = {
        {"", 0u, true, false},
        {"", 1u, false, false},
        {"", 2u, false, false},
    };

    const Profile p = decodeInputs(loadRealmBattleInputs(installRoot, req));
    const auto &ws0 = *p.initial.native.wizards;
    require(ws0.controllers.size() == 3u, "3-wizard handicap Quick Battle has 3 controllers");
    // Exact Chaos.exe 0x004ae6a8..0x004ae749: Quick Battle samples one shared
    // match ingredient pool and grants each wizard the prefix of length
    // `baseCount - (baseCount * handicap[w]) / 100`.
    auto countOwned = [](const std::array<unsigned, 21> &ing) {
      unsigned n = 0u;
      for (unsigned v : ing)
        n += v;
      return n;
    };
    auto isSubsetOf = [](const std::array<unsigned, 21> &sub,
                         const std::array<unsigned, 21> &sup) {
      for (std::size_t i = 0u; i < sub.size(); ++i)
        if (sub[i] > sup[i])
          return false;
      return true;
    };
    const auto &ing0 = ws0.controllers[0].spellbook.ingredients; // 25% handicap
    const auto &ing1 = ws0.controllers[1].spellbook.ingredients; //  0% handicap (full match pool)
    const auto &ing2 = ws0.controllers[2].spellbook.ingredients; // 50% handicap
    const unsigned baseCount = countOwned(ing1);
    require(baseCount > 0u && baseCount <= 15u,
            "0x004ae710: unhandicapped Quick Battle wizard must receive sampled match pool");
    require(countOwned(ing0) == baseCount - (baseCount * 25u) / 100u && isSubsetOf(ing0, ing1),
            "0x004ae749: 25% handicap wizard must receive exact 75% prefix of shared match pool");
    require(countOwned(ing2) == baseCount - (baseCount * 50u) / 100u && isSubsetOf(ing2, ing0),
            "0x004ae749: 50% handicap wizard must receive exact 50% prefix of shared match pool");
    // Wizard 2 (50% handicap, maxMana=80, controlLimit=10) obeys bounds over 160 ticks.
    auto live = createLive(p, 18u);
    for (int t = 1; t <= 160; ++t) {
      (void)live.step();
      const auto &ct = live.continuation();
      require(ct.native.activeManaSpriteCount <= 6u,
              "Quick Battle activeManaSpriteCount must never exceed quickBattleManaSprites");
      for (unsigned w = 0u; w < 3u; ++w) {
        const auto &wa = ct.world.creatures[w];
        const auto &ctrl = ct.native.wizards->controllers[w];
        require(wa.ai.health <= wa.ai.maximumHealth,
                "Quick Battle wizard HP must stay within [0, maxHealth]");
        require(ct.native.wizards->admission.resource[w] <= ctrl.maximumMana * 256u,
                "Quick Battle wizard mana must stay within [0, handicapMaxMana * 256]");
        unsigned owned = 0u;
        for (const auto &cr : ct.world.creatures) {
          if (cr.ai.active && cr.ai.health > 0u &&
              !mnm::command_session::model::isWizardKind(cr.ai.kind) &&
              cr.ai.owner == int(w)) {
            ++owned;
          }
        }
        require(owned <= ctrl.spellbook.controlLimit,
                "Quick Battle AI wizard owned creatures must respect handicap controlLimit");
      }
    }
  }
  {
    RealmBattleRequest req;
    req.realm = "Multiplayer";
    req.regionId = 4u;
    req.regionSeed = 18u;
    req.summonRoster = allCreatureSpecies();
    req.poolCapacity = 64u;
    req.startingMana = 120u;
    req.difficulty = 0u;
    req.humanPlayer = true;
    req.powerPointsOnly = true;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.talismans = {3u, 3u, 3u};
    req.quickBattlePlacesOfPower = 0u;
    req.quickBattleManaSprites = 10u;
    req.quickBattleArtefacts = 10u;
    req.quickBattleHealth = 300u;
    req.quickBattleControlLimit = 15u;
    req.quickBattleLives = 1u;
    req.quickBattleMagicItems = 15u;
    req.quickBattleNoInitialGuards = true;
    req.wizards = {
        {"", 0u, true, false},
        {"", 1u, false, false},
        {"", 2u, false, false},
    };

    const Profile p = decodeInputs(loadRealmBattleInputs(installRoot, req));
    auto live = createLive(p, 18u);
    for (int t = 1; t <= 100; ++t)
      (void)live.step();
    const auto &ct = live.continuation();
    require(ct.native.wizards->economy.powerPointTicks == 0u,
            "Zero-PoP Quick Battle must never credit PoP mana regen ticks");
    require(ct.native.wizards->casts >= 2u,
            "Zero-PoP Quick Battle AI wizards with magicItems=15 must still cast spells");
  }
}

void testQuickBattleWizardDisplayNamesRoundTrip(const std::filesystem::path &installRoot) {
  // 1. 2-wizard battle (non-multi-wizard path) with custom Quick Battle display names.
  {
    RealmBattleRequest req;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = {1u, 3u, 17u, 19u};
    req.poolCapacity = 16u;
    req.startingMana = 100u;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.quickBattleNoInitialGuards = true;
    req.wizardDisplayNames = {"The Initiate", "The Overlord"};

    const auto bytes = loadRealmBattleInputs(installRoot, req);
    const auto p = decodeInputs(bytes);
    require(p.allWizardNames.size() == 2u &&
                p.allWizardNames[0] == "The Initiate" &&
                p.allWizardNames[1] == "The Overlord" &&
                p.wizardNames[0] == "The Initiate" &&
                p.wizardNames[1] == "The Overlord",
            "2-wizard Quick Battle display names must round-trip through MNMBAT01");
  }

  // 2. 4-wizard battle with wizardDisplayNames overrides.
  {
    RealmBattleRequest req;
    req.realm = "Multiplayer";
    req.regionId = 1u;
    req.regionSeed = 17u;
    req.summonRoster = {1u, 3u, 17u, 19u};
    req.poolCapacity = 20u;
    req.startingMana = 100u;
    req.enableFullSpellbook = true;
    req.enableStrategicAI = true;
    req.quickBattleNoInitialGuards = true;
    req.wizards = {
        {"", 0u, true, false},
        {"", 1u, false, false},
        {"", 2u, false, false},
        {"", 3u, false, false},
    };
    req.wizardDisplayNames = {"The Initiate", "The Overlord", "The Archmage", "The Druid"};

    const auto bytes = loadRealmBattleInputs(installRoot, req);
    const auto p = decodeInputs(bytes);
    require(p.allWizardNames.size() == 4u &&
                p.allWizardNames[0] == "The Initiate" &&
                p.allWizardNames[1] == "The Overlord" &&
                p.allWizardNames[2] == "The Archmage" &&
                p.allWizardNames[3] == "The Druid" &&
                p.wizardNames[0] == "The Initiate" &&
                p.wizardNames[1] == "The Overlord",
            "4-wizard Quick Battle display names must round-trip through MNMBAT01");
  }
}

} // namespace

int main(int argc, char **argv) try {
  if (argc != 2)
    throw std::invalid_argument("usage: native-multi-wizard-test <install-root>");
  const std::filesystem::path installRoot(argv[1]);
  auto run = [](const char *name, auto fn) {
    try {
      fn();
    } catch (const std::exception &e) {
      throw std::runtime_error(std::string(name) + ": " + e.what());
    }
  };
  run("enumeration", [&] { testMultiplayerRegionEnumeration(installRoot); });
  run("4way-ffa-region1", [&] { testFourWayFfaMultiplayerRegion1(installRoot); });
  run("2v2-teams", [&] { testTwoVsTwoTeamBattle(installRoot); });
  run("3way-ffa-region2", [&] { testThreeWayFfaLargeMultiplayerRegion2(installRoot); });
  run("8way-pop-outcome", [&] { testEightWizardFfaAndPoPAndOutcome(installRoot); });
  run("7wiz-campaign", [&] { testSevenWizardCampaignMissions(installRoot); });
  run("qb-pe32-parity", [&] { testQuickBattlePe32StatHandicapLivesAndManaSpriteParity(installRoot); });
  run("qb-magic-items-tick1", [&] { testQuickBattleMagicItemsAndTick1BootstrapParity(installRoot); });
  run("qb-wizard-names", [&] { testQuickBattleWizardDisplayNamesRoundTrip(installRoot); });
  run("refusals", [&] { testStrictRefusals(installRoot); });
  std::cout << "native-multi-wizard-test: all checks passed\n";
  return 0;
} catch (const std::exception &error) {
  std::cerr << "native-multi-wizard-test failed: " << error.what() << '\n';
  return 1;
}
