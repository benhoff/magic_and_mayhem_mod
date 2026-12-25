#include "../apps/native-encounter/campaign_mission.hpp"
#include "../apps/native-encounter/campaign_mission.hpp"
#include "../apps/native-encounter/encounter.hpp"
#include "../apps/native-encounter/region_stitch.hpp"
#include "../game/persistence/snapshot.hpp"
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <set>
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

void testSectionRotationAlgebra() {
  // Verify exact 004ef6b0 rotation formulas on square 20x20 and rectangular 40x20 sections.
  require(rotateSectionXY(3, 7, 20, 20, 0) == std::array<std::int32_t, 2>{3, 7}, "rot 0");
  require(rotateSectionXY(3, 7, 20, 20, 1) == std::array<std::int32_t, 2>{12, 3}, "rot 1");
  require(rotateSectionXY(3, 7, 20, 20, 2) == std::array<std::int32_t, 2>{16, 12}, "rot 2");
  require(rotateSectionXY(3, 7, 20, 20, 3) == std::array<std::int32_t, 2>{7, 16}, "rot 3");

  // Applying rot 1 four times on a square must return to identity.
  for (int y = 0; y < 20; y += 3) {
    for (int x = 0; x < 20; x += 4) {
      std::array<std::int32_t, 2> p{x, y};
      for (int k = 0; k < 4; ++k)
        p = rotateSectionXY(p[0], p[1], 20, 20, 1);
      require(p[0] == x && p[1] == y, "four 90-degree rotations return identity");
    }
  }

  // Rectangular 40x20 bounds check under rot 1 -> [0..19] x [0..39].
  const auto r1 = rotateSectionXY(39, 19, 40, 20, 1);
  require(r1[0] == 0 && r1[1] == 39, "rectangular rot 1 corner");
  const auto r3 = rotateSectionXY(39, 19, 40, 20, 3);
  require(r3[0] == 19 && r3[1] == 0, "rectangular rot 3 corner");
}

void testStitchedCelticRegion1AndRefusals(const std::filesystem::path &installRoot) {
  RealmBattleRequest req;
  req.realm = "Celtic";
  req.regionId = 1; // The Forest of Pain (4x4 = 80x80, 9 Specific + Random, WaterLevel=3)
  req.regionSeed = 17;
  req.summonRoster = {10, 12, 16};
  req.poolCapacity = 16;
  req.startingMana = 120;
  req.humanPlayer = true;
  req.enableFullSpellbook = true;
  req.enableStrategicAI = true;

  const Bytes batBytes = loadRealmBattleInputs(installRoot, req);
  require(isRealmBattle(batBytes), "stitched region encoded as MNMBAT01");

  const Profile p1 = decodeInputs(batBytes);
  const Profile p2 = decodeInputs(batBytes);

  const auto dims = p1.initial.world.dimensions;
  require(dims.x == 80 && dims.y == 80 && dims.z >= 16,
          "Celtic REGION1 stitched to full 80x80 multi-section dimensions");
  require(p1.waterLevel == 3u, "Celtic REGION1 WaterLevel=3 preserved");
  require(p1.regionPlan.has_value() && p1.regionPlan->columns == 4 &&
              p1.regionPlan->rows == 4 && p1.regionPlan->side == 20 &&
              p1.regionPlan->blocks.size() == 16,
          "Celtic REGION1 solved complete 4x4=16 block plan");
  require(p1.initial.native.cells.size() ==
              static_cast<std::size_t>(dims.x) * static_cast<std::size_t>(dims.y) *
                  static_cast<std::size_t>(dims.z),
          "stitched cell buffer matches 80x80xZ");
  require(p1.initial.native.cells.size() == p2.initial.native.cells.size() &&
              p1.initial.native.regions.size() == p2.initial.native.regions.size(),
          "stitched region decode is deterministic");
  require(!p1.initial.native.regions.empty() && p1.initial.native.regions.size() <= 4096,
          "regional navigation graph built within 4096 node bound on 80x80");
  require(p1.mps.has_value() && !p1.mps->powerPoints.empty() &&
              !p1.mps->wizardAnchors.empty(),
          "stitched MPS placements aggregated across sections");

  // Verify all stitched MPS coordinates are within 80x80 bounds and span multiple sections.
  std::set<std::pair<int, int>> mpsSectors;
  for (const auto &pt : p1.mps->powerPoints) {
    require(pt.x >= 0 && pt.x < 80 && pt.y >= 0 && pt.y < 80, "PoP in 80x80 bounds");
    mpsSectors.emplace(pt.x / 20, pt.y / 20);
  }
  for (const auto &pt : p1.mps->artifacts) {
    require(pt.x >= 0 && pt.x < 80 && pt.y >= 0 && pt.y < 80, "artifact in 80x80 bounds");
    mpsSectors.emplace(pt.x / 20, pt.y / 20);
  }
  require(mpsSectors.size() >= 2, "stitched MPS placements span multiple 20x20 sections");

  // Step LiveSession on 80x80 map and verify CMD1 v33 cold snapshot round-trip.
  auto live = createLive(p1, 17u);
  for (int t = 0; t < 20; ++t)
    (void)live.step();
  require(live.tick() == 20u, "stitched 80x80 LiveSession stepped 20 ticks");

  Limits lim;
  lim.bytes = 16u * 1024u * 1024u;
  const State exported = live.exportState();
  const Bytes snapBytes = encodeSnapshot(exported, lim);
  const State decodedState = decodeSnapshot(snapBytes, lim);
  auto resumed = cs::LiveSession::fromState(decodedState, runtime(p1));
  require(resumed.tick() == 20u &&
              resumed.continuation().world.dimensions.x == 80 &&
              resumed.continuation().world.dimensions.y == 80,
          "stitched 80x80 CMD1 v33 snapshot round-trip succeeded");
  (void)resumed.step();
  require(resumed.tick() == 21u, "resumed stitched 80x80 session continues stepping");

  // Verify EVT areas indexed directly from the solved 4x4 plan land in exact 80x80 coordinates.
  const auto bundle = loadInstalledRegionBundle(installRoot, "Celtic", 1, true);
  const auto sectionAssets = decodeRegionSectionAssets(
      bundle.sectionMapBytes, bundle.sectionMpsBytes, bundle.sectionEvtBytes);
  const auto evtAreas = buildStitchedEvtAreas(*p1.regionPlan, bundle.recipe, sectionAssets);
  const auto redcap1 = evtAreas.centerOf("CF50 Redcap1_1");
  const auto bridge = evtAreas.centerOf("CF52 Bridge Trigger");
  const auto pop = evtAreas.centerOf("CF54 PoP");
  require(redcap1.has_value() && redcap1->x < 20 && redcap1->y >= 60 && redcap1->y < 80,
          "CF50 Redcap1_1 EVT in section (0,3) [0..19, 60..79]");
  require(bridge.has_value() && bridge->x >= 20 && bridge->x < 40 &&
              bridge->y >= 40 && bridge->y < 60,
          "CF52 Bridge Trigger EVT in section (1,2) [20..39, 40..59]");
  require(pop.has_value() && pop->x >= 40 && pop->x < 60 && pop->y >= 20 && pop->y < 40,
          "CF54 PoP EVT in section (2,1) [40..59, 20..39]");

  // --- Strict refusal controls ---
  {
    RealmBattleRequest badReq = req;
    badReq.regionId = 999u;
    bool rejected = false;
    try { (void)loadRealmBattleInputs(installRoot, badReq); }
    catch (const std::invalid_argument &) { rejected = true; }
    require(rejected, "invalid region ID rejected");
  }
  {
    Bytes badFlag = batBytes;
    badFlag[9] |= 4u; // bit 1024 (outside defined MNMBAT01 flags 0..1023)
    bool rejected = false;
    try { (void)decodeInputs(badFlag); }
    catch (const std::invalid_argument &) { rejected = true; }
    require(rejected, "unknown MNMBAT01 flag bit rejected");
  }
  {
    Bytes trailing = batBytes;
    trailing.push_back(0x55u);
    bool rejected = false;
    try { (void)decodeInputs(trailing); }
    catch (const std::invalid_argument &) { rejected = true; }
    require(rejected, "trailing byte on stitched MNMBAT01 rejected");
  }
  {
    Bytes truncated(batBytes.begin(), batBytes.end() - 16);
    bool rejected = false;
    try { (void)decodeInputs(truncated); }
    catch (const std::invalid_argument &) { rejected = true; }
    require(rejected, "truncated stitched MNMBAT01 rejected");
  }
  {
    // Missing section MAP asset in stitchCampaignRegion must fail closed.
    auto missingSections = sectionAssets;
    missingSections.erase(missingSections.begin());
    auto ttdRes = decodeTerrainCatalog(bundle.ttdBytes);
    require(std::holds_alternative<TerrainCatalog>(ttdRes), "ttd decoded");
    bool rejected = false;
    try {
      (void)stitchCampaignRegion(bundle.recipe, missingSections,
                                 std::get<TerrainCatalog>(ttdRes), 17u, 3u);
    } catch (const std::invalid_argument &) {
      rejected = true;
    }
    require(rejected, "missing section MAP asset rejected");
  }
}

void testGreekAndMedievalStitchedRegions(const std::filesystem::path &installRoot) {
  // 1. Greek REGION1 (The Base of Olympus): 4x4 = 80x80 with wildcard (-1) Specific
  //    sections and non-zero rotations chosen by the constraint solver.
  {
    RealmBattleRequest req;
    req.realm = "Greek";
    req.regionId = 1;
    req.regionSeed = 31;
    req.summonRoster = {10, 12};
    req.poolCapacity = 12;
    req.startingMana = 100;
    req.humanPlayer = true;
    req.enableFullSpellbook = true;

    const Profile p = decodeInputs(loadRealmBattleInputs(installRoot, req));
    const auto d = p.initial.world.dimensions;
    require(d.x == 80 && d.y == 80 && d.z >= 10,
            "Greek REGION1 stitched to 80x80");
    require(p.regionPlan.has_value() && p.regionPlan->blocks.size() == 16,
            "Greek REGION1 solved 16 blocks");
    require(!p.initial.native.regions.empty() && p.initial.native.regions.size() <= 4096,
            "Greek REGION1 regional navigation graph valid");
    bool hasRotatedBlock = false;
    for (const auto &b : p.regionPlan->blocks) {
      if (b.rotation != 0)
        hasRotatedBlock = true;
    }
    require(hasRotatedBlock, "Greek REGION1 includes rotated stitched sections");

    auto live = createLive(p, 31u);
    for (int t = 0; t < 10; ++t)
      (void)live.step();
    require(live.tick() == 10u, "Greek REGION1 LiveSession stepped 10 ticks");
  }

  // 2. Medieval REGION1 (Carbonek): 5x5 = 100x100 with shared-catalog SpritePath
  //    (Path=Realms\Medieval\Carbonek, SpritePath=Realms\Medieval\Plains1).
  {
    RealmBattleRequest req;
    req.realm = "Medieval";
    req.regionId = 1;
    req.regionSeed = 77;
    req.summonRoster = {10, 12};
    req.poolCapacity = 12;
    req.startingMana = 100;
    req.humanPlayer = true;
    req.enableFullSpellbook = true;

    const Profile p = decodeInputs(loadRealmBattleInputs(installRoot, req));
    const auto d = p.initial.world.dimensions;
    require(d.x == 100 && d.y == 100 && d.z >= 10,
            "Medieval REGION1 (Carbonek) stitched to full 5x5 = 100x100");
    require(p.regionPlan.has_value() && p.regionPlan->columns == 5 &&
                p.regionPlan->rows == 5 && p.regionPlan->blocks.size() == 25,
            "Medieval REGION1 solved complete 5x5=25 block plan");
    require(!p.initial.native.regions.empty() && p.initial.native.regions.size() <= 4096,
            "Medieval 100x100 regional navigation graph valid within 4096 bound");

    auto live = createLive(p, 77u);
    for (int t = 0; t < 10; ++t)
      (void)live.step();
    require(live.tick() == 10u, "Medieval 100x100 LiveSession stepped 10 ticks");
  }
}

void testAnimatedTerrainAndStartDetailLevels(const std::filesystem::path &installRoot) {
  // Celtic REGION4 (Fiddlers Green): StartLevel=1 (peeled village cottage roofs)
  // and animated terrain tiles (campfires/braziers, flags10 & 8) resolved via terrain.ani.
  {
    InstalledMissionLoadOptions opts;
    opts.realm = "Celtic";
    opts.regionId = 4;
    opts.regionSeed = 17;
    const auto loaded = loadInstalledCampaignMission(installRoot, opts);
    require(loaded.startDetailLevel == 1u && loaded.numFlagLevels == 2u,
            "Celtic REGION4 preserves StartLevel=1 and NumFlagLevels=2");
    require(!loaded.profile.linkedTerrainAnimations.empty(),
            "Celtic REGION4 preserves animated terrain.ani tiles (campfires/braziers)");
    for (const auto &[idx, seqId] : loaded.profile.linkedTerrainAnimations) {
      require(idx < loaded.profile.initial.native.cells.size(),
              "linkedTerrainAnimations cell index in bounds");
      const auto def = loaded.profile.initial.native.cells[idx].kind;
      require(def < loaded.profile.native.terrain.size(),
              "linkedTerrainAnimations initial TTD definition in bounds");
      (void)seqId;
    }
  }

  // Medieval REGION6 (Broceliande): StartLevel=2, NumFlagLevels=3 (roofs & tall trees visible).
  {
    InstalledMissionLoadOptions opts;
    opts.realm = "Medieval";
    opts.regionId = 6;
    opts.regionSeed = 17;
    const auto loaded = loadInstalledCampaignMission(installRoot, opts);
    require(loaded.startDetailLevel == 2u && loaded.numFlagLevels == 3u,
            "Medieval REGION6 preserves StartLevel=2 and NumFlagLevels=3");
  }
}

} // namespace

int main(int argc, char **argv) try {
  if (argc != 2)
    throw std::invalid_argument("usage: native-region-stitch-test <install-root>");
  const std::filesystem::path installRoot(argv[1]);
  testSectionRotationAlgebra();
  testStitchedCelticRegion1AndRefusals(installRoot);
  testGreekAndMedievalStitchedRegions(installRoot);
  testAnimatedTerrainAndStartDetailLevels(installRoot);
  std::cout << "native-region-stitch-test: all checks passed\n";
  return 0;
} catch (const std::exception &error) {
  std::cerr << "native-region-stitch-test failed: " << error.what() << '\n';
  return 1;
}
