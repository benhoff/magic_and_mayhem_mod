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
    expectLoadReject(r, "5-wizard request rejected (max 4)");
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
    expectLoadReject(r, "all-human request without AI guard rejected");
  }
  {
    auto r = base;
    r.poolCapacity = 6u; // 3 wizards + 3 auto-guards = 6 (no summon slot!)
    expectLoadReject(r, "poolCapacity without summon headroom rejected");
  }
  {
    Bytes badFlag = validBytes;
    badFlag[9] |= 2u; // bit 512 (outside 0..511)
    expectDecodeReject(badFlag, "unknown MNMBAT01 flag bit 512 rejected");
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

} // namespace

int main(int argc, char **argv) try {
  if (argc != 2)
    throw std::invalid_argument("usage: native-multi-wizard-test <install-root>");
  const std::filesystem::path installRoot(argv[1]);
  testMultiplayerRegionEnumeration(installRoot);
  testFourWayFfaMultiplayerRegion1(installRoot);
  testTwoVsTwoTeamBattle(installRoot);
  testThreeWayFfaLargeMultiplayerRegion2(installRoot);
  testStrictRefusals(installRoot);
  std::cout << "native-multi-wizard-test: all checks passed\n";
  return 0;
} catch (const std::exception &error) {
  std::cerr << "native-multi-wizard-test failed: " << error.what() << '\n';
  return 1;
}
