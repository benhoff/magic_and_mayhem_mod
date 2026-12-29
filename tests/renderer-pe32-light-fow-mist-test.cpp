#include "pe32_light_fow_mist.hpp"
#include "spell_vfx.hpp"

#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void check(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(std::string("renderer-pe32-light-fow-mist-test failed: ") + message);
    }
}

void testConfigClampsAndRadiusTable() {
    using namespace mnm::render;
    check(clampPe32AmbientLight(50) == -50, "AmbientLight=50 negates to -50");
    check(clampPe32AmbientLight(300) == -127, "AmbientLight upper clamp");
    check(clampPe32AmbientLight(-300) == 127, "AmbientLight lower clamp");
    check(clampPe32LightRamp(7) == 7, "LightRamp=7");
    check(clampPe32LightRamp(999) == 127, "LightRamp upper clamp");
    check(clampPe32LightRamp(-999) == -127, "LightRamp lower clamp");
    check(clampPe32NegativeLightLevel(-68) == -68, "IndicatorLightLevel=-68");
    check(clampPe32NegativeLightLevel(42) == 0, "NegativeLightLevel upper clamp 0");
    check(clampPe32NegativeLightLevel(-200) == -127, "NegativeLightLevel lower clamp -127");

    const auto retail = Pe32LightConfig::retailDefaults();
    check(retail.ambientLight == -50 && retail.lightRamp == 7 &&
              retail.indicatorLightLevel == -68 && retail.objectLightLevel == -90,
          "retailDefaults match encrypted chaos.cfg");
    const auto binDef = Pe32LightConfig::binaryDataDefaults();
    check(binDef.ambientLight == -108 && binDef.lightRamp == -16 &&
              binDef.indicatorLightLevel == -64 && binDef.objectLightLevel == -50,
          "binaryDataDefaults match Chaos.exe .data");

    check(pe32KernelRadiusForIndex(1) == 1, "idx 1 -> R=1");
    check(pe32KernelRadiusForIndex(2) == 2 && pe32KernelRadiusForIndex(3) == 2, "idx 2..3 -> R=2");
    check(pe32KernelRadiusForIndex(16) == 9 && pe32KernelRadiusForIndex(17) == 9, "idx 16..17 -> R=9");
    check(pe32KernelRadiusForIndex(32) == 17 && pe32KernelRadiusForIndex(33) == 17, "idx 32..33 -> R=17");
}

void test3DKernelAndBlendPrimitives() {
    using namespace mnm::render;
    Pe32LightKernelTable table(7);
    // Retail LightRamp=7, FOW radius=17: 127 - 17*7 = 8 -> center=-8, dx=1 -> -15, edge=-127.
    check(table.sampleByIndex(33, 0, 0, 0) == -8, "FOW R=17 center == -8");
    check(table.sampleByIndex(33, 1, 0, 0) == -15, "FOW R=17 dx=1 == -15");
    check(table.sampleByIndex(33, 0, 1, 0) == -15, "FOW R=17 dy=1 == -15");
    check(table.sampleByIndex(33, 0, 0, 1) == -15, "FOW R=17 dz=1 == -15");
    check(pe32KernelVoxelValue(17, 0, 0, 17, 7) == -127, "FOW R=17 edge == -127");
    check(table.sampleByRadius(10, 0, 0, 0) == -57, "R=10 center == -57");
    check(pe32KernelVoxelValue(10, 0, 0, 10, 7) == -127, "R=10 edge == -127");
    check(pe32KernelVoxelValue(10, 10, 0, 10, 7) == -127, "R=10 diagonal clamps to -127");

    // Saturating additive blend in [-127, 0].
    check(pe32BlendDynamicLight(-127, -127) == -127, "dark + dark == -127");
    check(pe32BlendDynamicLight(-127, -50) == -50, "dark + (-50) == -50");
    check(pe32BlendDynamicLight(-50, -50) == 0, "(-50) + (-50) saturates to 0");
    check(pe32BlendDynamicLight(-100, -100) == -73, "(-100) + (-100) == -73");
    check(pe32BlendDynamicLight(0, -100) == 0, "0 + (-100) == 0");

    // FOW live-max and shroud cap.
    std::int8_t live = -127;
    std::int8_t shroud = -127;
    pe32ApplyFowSample(live, shroud, -8, -50);
    check(live == -8 && shroud == -50, "bright sample lifts live to -8 and shroud to -50");
    live = -40;
    pe32ApplyFowSample(live, shroud, -90, -50);
    check(live == -40 && shroud == -50, "dim sample never darkens live or explored shroud");
    std::int8_t live2 = -127;
    std::int8_t shroud2 = -127;
    pe32ApplyFowSample(live2, shroud2, -90, -50);
    check(live2 == -90 && shroud2 == -90, "peripheral sample caps shroud to -90");
}

void testFowAmortizationSharedVisionAndToroidalWrap() {
    using namespace mnm::render;
    Pe32LightFowGrid grid(64, 64, 8, Pe32LightConfig::retailDefaults());
    check(grid.forceRefreshPending(), "initial forceRefresh is true (0x005e41a8)");

    Pe32VisionRelations vision;
    vision.localPlayer = 0;
    vision.alliedSharedVision = [](int owner, int local) { return owner == 2 && local == 0; };

    std::vector<Pe32FowUnitProbe> units = {
        {0, 0, 2, 0, true, true, 33},     // local player on toroidal seam (0,0)
        {24, 24, 2, 1, true, true, 33},   // enemy -> no vision (distance > 17 from all friendlies)
        {48, 12, 2, 2, true, true, 33},   // allied shared vision -> included
        {40, 44, 2, 3, true, true, 33},   // unshared ally/neutral -> no vision
    };

    // Tick 1: forceRefresh completes entire pass in 1 tick and commits directly to displayGrid.
    auto r1 = grid.stepTick(units, vision, {});
    check(!grid.forceRefreshPending(), "forceRefresh cleared after 0x004f27a0");
    check(r1.fowUnitsEligible == 2 && r1.fowUnitsProcessed == 2 && r1.fowCommitted,
          "forceRefresh processes both eligible units and commits in 1 tick");
    check(grid.displayAt(0, 0, 2) == -8, "local unit center visible (-8)");
    check(grid.shroudAt(0, 0, 2) == -50, "local unit center shroud capped at -50");
    // Toroidal wraparound: x=-1 wraps to x=63, y=-1 wraps to y=63.
    check(grid.displayAt(63, 0, 2) == -15, "toroidal X wraparound reveals x=63");
    check(grid.displayAt(0, 63, 2) == -15, "toroidal Y wraparound reveals y=63");
    check(grid.displayAt(48, 12, 2) == -8, "allied shared-vision unit reveals tile");
    check(grid.displayAt(24, 24, 2) == -127, "enemy unit does not reveal FOW");
    check(grid.displayAt(40, 44, 2) == -127, "unshared unit does not reveal FOW");

    // Move local unit away and advance 8 ticks (amortised pass): old tile drops to shroud (-50).
    units[0].x = 22;
    units[0].y = 22;
    bool committedOnTick8 = false;
    for (int t = 0; t < kPe32FowAmortizedTicks; ++t) {
        auto r = grid.stepTick(units, vision, {});
        if (t < kPe32FowAmortizedTicks - 1) {
            check(!r.fowCommitted, "FOW does not commit before tick 8 of amortised cycle");
        } else {
            committedOnTick8 = r.fowCommitted;
        }
    }
    check(committedOnTick8, "FOW commits on tick 8");
    check(grid.displayAt(0, 0, 2) == -50, "vacated explored tile settles to AmbientLight shroud (-50)");
    check(grid.displayAt(22, 22, 2) == -8, "new unit position becomes fully visible (-8)");

    // Spectator fallback (localPlayer == -1) reveals around camera.
    Pe32VisionRelations spectator;
    spectator.localPlayer = -1;
    spectator.spectatorCameraX = 12;
    spectator.spectatorCameraY = 36;
    grid.requestForceRefresh();
    auto rs = grid.stepTick({}, spectator, {});
    check(rs.fowCommitted && grid.displayAt(12, 36, 4) == -8,
          "spectator fallback illuminates camera center");
}

void testDynamicLighting2TickCompositorAndIsoBridge() {
    using namespace mnm::render;
    Pe32LightFowGrid grid(64, 64, 4, Pe32LightConfig::retailDefaults());
    Pe32VisionRelations vision;
    vision.localPlayer = 0;

    // Place unit at (5, 5); on a 64x64 toroidal grid both (32, 32) and (48, 48)
    // are strictly beyond FOW radius 17 (toroidal distances 38.2 and 29.7).
    std::vector<Pe32FowUnitProbe> units = {{5, 5, 0, 0, true, true, 33}};
    // Place dynamic light (idx 18 -> R=10, center -57 -> brightness +70) at (32, 32),
    // and one off-viewport light at (48, 48) which must be culled.
    std::vector<Pe32DynamicLightSource> lights = {
        {32, 32, 0, 18, true, true},
        {48, 48, 0, 18, true, false},
    };

    // First tick with forceRefresh commits both FOW and dynamic light.
    auto r1 = grid.stepTick(units, vision, lights);
    check(r1.fowCommitted && r1.lightsCommitted, "forceRefresh commits FOW and dynamic lights");
    check(r1.lightsEligible == 1 && r1.lightsProcessed == 1, "viewport-culled light skipped");
    // Center of light (32, 32): -127 + (-57) + 127 = -57 (no double-blending on axes!).
    check(grid.displayAt(32, 32, 0) == -57, "dynamic light center exact without axis double-blend");
    check(grid.displayAt(48, 48, 0) == -127, "off-viewport light does not illuminate");
    // Add a second overlapping light at (32, 32) -> (-57) + (-57) + 127 = +13 -> saturates to 0!
    lights.push_back({32, 32, 0, 18, true, true});
    auto r2 = grid.stepTick(units, vision, lights);
    check(!r2.lightsCommitted, "dynamic light amortised over 2 ticks (tick 1 no commit)");
    auto r3 = grid.stepTick(units, vision, lights);
    check(r3.lightsCommitted, "dynamic light commits on tick 2");
    check(grid.displayAt(32, 32, 0) == 0, "two overlapping R=10 lights saturate cleanly to 0");

    // Regression (Celtic_R1 t=856 flicker): a single dynamic light running across multiple
    // 2-tick passes after a direct FOW commit must NEVER self-compound onto displayGrid_
    // and must clear cleanly back to FOW when extinguished.
    {
        Pe32LightFowGrid g2(64, 64, 4, Pe32LightConfig::retailDefaults());
        // Establish clean FOW with no lights (0x004f2c78: 0-light forceRefresh
        // takes 2 ticks to clear lightPassActive_, so settle one extra empty tick).
        (void)g2.stepTick(units, vision, {});
        (void)g2.stepTick(units, vision, {});
        check(g2.displayAt(32, 32, 0) == kPe32LightDarkest, "unexplored tile starts dark");
        const std::vector<Pe32DynamicLightSource> oneLight = {{32, 32, 0, 18, true, true}};
        // Run 3 full 2-tick passes (6 ticks) with a single light at (32, 32).
        for (int pass = 0; pass < 3; ++pass) {
            (void)g2.stepTick(units, vision, oneLight);
            const auto rep = g2.stepTick(units, vision, oneLight);
            check(rep.lightsCommitted, "single light commits on tick 2 of pass");
            check(g2.displayAt(32, 32, 0) == -57,
                  "single dynamic light must stay exact -57 across passes without self-compounding");
        }
        // Extinguish the light -> next 2-tick pass restores dark FOW cleanly.
        (void)g2.stepTick(units, vision, {});
        const auto clearRep = g2.stepTick(units, vision, {});
        check(clearRep.lightsCommitted && g2.displayAt(32, 32, 0) == kPe32LightDarkest,
              "extinguished dynamic light clears cleanly back to FOW without ghost trail");

        // Regression: stampImmediateFowReveal called mid-dynamic-light-pass (lightSubTick == 1)
        // must NOT be clobbered back to dark on the very next tick when lightScratch_ commits.
        const auto midRep = g2.stepTick(units, vision, oneLight);
        check(!midRep.lightsCommitted, "dynamic light pass in flight at lightSubTick == 1");
        g2.stampImmediateFowReveal(44, 44, 0, kPe32FowRadiusIndex);
        check(g2.displayAt(44, 44, 0) > -50, "immediate reveal lights displayGrid immediately");
        const auto commitRep = g2.stepTick(units, vision, oneLight);
        check(commitRep.lightsCommitted && g2.displayAt(44, 44, 0) > -50,
              "in-flight dynamic light commit must not clobber stampImmediateFowReveal");
    }

    // Verify bridge to emitIsometricFogOfWarDraws produces valid <=64x64 draws.
    const auto visU8 = grid.exportLayerVisibilityU8(0);
    check(visU8.size() == 64u * 64u, "exported visibility layer size");
    check(visU8[32 * 64 + 32] == 255, "saturated dynamic light maps to brightness 255");
    check(visU8[48 * 64 + 48] == 0, "unexplored tile maps to brightness 0");

    IsometricFogTransform xform;
    xform.centerX = 160.0f;
    xform.centerY = 120.0f;
    xform.originCellX = 32.0f;
    xform.originCellY = 32.0f;
    xform.dCellX_dx = 0.05f;
    xform.dCellY_dy = 0.05f;
    const auto draws = emitIsometricFogOfWarDraws(64, 64, visU8, xform, Rect{0, 0, 320, 240});
    check(!draws.empty(), "emitIsometricFogOfWarDraws emits tiles from PE32 brightness layer");
    for (const auto& d : draws) {
        check(d.colourRectangle.has_value(), "emitted draw has colourRectangle");
        check(d.colourRectangle->pixels.width <= 64 && d.colourRectangle->pixels.height <= 64,
              "emitted FOW tile respects <=64x64 SceneRenderer limit");
    }
}

void testMagicMist2TickHalfGridDecay() {
    using namespace mnm::render;
    Pe32MagicMistGrid mist(2, 2, /*frameCount=*/3, /*delayReload=*/4);
    check(!mist.active(), "empty mist grid starts inactive");

    // 4 cells: [0..2) updated on phase 0, [2..4) updated on phase 1.
    mist.setCell(0, 0, 4, 2, 6, 0, 2);
    mist.setCell(0, 1, 1, 1, 3, 2, 1);
    mist.setCell(1, 1, 3, 0, 4, 0, 3);
    check(mist.active(), "setting mist activates grid");
    check(mist.isInMist(0, 0, 4) && !mist.isInMist(0, 0, 7), "isInMist vertical range");
    check(mist.isOnMistBoundary(0, 0, 2) && mist.isOnMistBoundary(0, 0, 6) &&
              !mist.isOnMistBoundary(0, 0, 4),
          "isOnMistBoundary exact zMin/zMax check");

    // Tick 1 (phase 0): updates first half [0, 2).
    mist.stepTick();
    check(mist.parityPhase() == 1 && mist.activeCellCount() == 1, "phase 0 count");
    check(mist.cellAt(0, 0).ttl == 2 && mist.cellAt(0, 0).animFrame == 1 &&
              mist.cellAt(0, 0).animDelay == 4,
          "phase 0 cell (0,0) decayed by 2 and reloaded delay");
    check(mist.cellAt(0, 1).ttl == 1, "second half untouched on phase 0");

    // Tick 2 (phase 1): updates second half [2, 4).
    mist.stepTick();
    check(mist.parityPhase() == 0 && mist.activeCellCount() == 3, "phase 1 count");
    check(mist.cellAt(0, 1).ttl == 0 && mist.cellAt(0, 1).animFrame == 0 &&
              mist.cellAt(0, 1).animDelay == 4,
          "phase 1 cell (0,1) expired to 0 and wrapped animFrame 2->0");
    check(mist.cellAt(1, 1).ttl == 1 && mist.cellAt(1, 1).animDelay == 1,
          "phase 1 cell (1,1) decayed by 2");

    // Ticks 3 & 4: remaining cells expire to ttl == 0.
    mist.stepTick();
    mist.stepTick();
    check(mist.cellAt(0, 0).ttl == 0 && mist.cellAt(1, 1).ttl == 0, "all mist cells expired");
    check(!mist.isInMist(0, 0, 4), "expired cell no longer in mist");

    // Ticks 5 & 6: full empty pass detects 0 active cells and turns grid inactive.
    mist.stepTick();
    mist.stepTick();
    check(!mist.active() && mist.activeCellCount() == 0, "idle short-circuit deactivates mist grid");

    // Disk stamp helper populates circular footprint and activates grid.
    mist.stampDisk(1, 1, 1, 10, 0, 2);
    check(mist.active() && mist.cellAt(1, 1).ttl == 10 && mist.cellAt(0, 1).ttl == 10 &&
              mist.cellAt(0, 0).ttl == 0,
          "stampDisk populates exact integer radius disk");
}

void testChaosCfgParserAndSection5Schedulers() {
    using namespace mnm::render;
    const std::string sampleIni =
        "[OTHER]\n"
        "AmbientLight = 99\n"
        "[GLOBAL_OPTIONS]\n"
        "AmbientLight = 50 ; retail shroud\n"
        "LightRamp = 7\n"
        "IndicatorLightLevel = -68\n"
        "ObjectLightLevel = -90\n"
        "; NoLightSources = TRUE\n";
    const auto cfg = parsePe32LightConfigFromChaosCfg(sampleIni, Pe32LightConfig::binaryDataDefaults());
    check(cfg.ambientLight == -50 && cfg.lightRamp == 7 &&
              cfg.indicatorLightLevel == -68 && cfg.objectLightLevel == -90 &&
              cfg.fowAndLightsEnabled,
          "parsePe32LightConfigFromChaosCfg matches retail [GLOBAL_OPTIONS]");

    const auto disabledCfg = parsePe32LightConfigFromChaosCfg(
        "[GLOBAL_OPTIONS]\nNoLightSources = true\n", cfg);
    check(!disabledCfg.fowAndLightsEnabled, "NoLightSources=TRUE disables FOW & dynamic lights");

    // Verify max-column brightness export across multiple Z layers.
    Pe32LightFowGrid multiZ(16, 16, 8, Pe32LightConfig::retailDefaults());
    Pe32VisionRelations rel;
    rel.localPlayer = 0;
    multiZ.stepTick({{4, 4, 6, 0, true, true, 33}}, rel, {});
    const auto maxCol = multiZ.exportMaxColumnVisibilityU8();
    check(maxCol.size() == 16u * 16u && maxCol[4u * 16u + 4u] > 200u,
          "exportMaxColumnVisibilityU8 preserves elevated unit brightness");
    const auto overlay = multiZ.exportFowOverlayVisibilityU8();
    check(overlay.size() == 16u * 16u && overlay[4u * 16u + 4u] == 255u,
          "exportFowOverlayVisibilityU8 maps bright center to band-0 visible (255)");

    // Section 5.1: Animated map tiles (0x004f2e20) clear bit 0x0008 and unlink on finish.
    Pe32AnimatedTileScheduler anims;
    Pe32AnimatedTileNode node;
    node.x = 3;
    node.y = 5;
    node.z = 1;
    node.tileFlags = 0x0009u;
    node.currentFrame = 0;
    node.finalFrame = 4;
    node.ticksRemaining = 2;
    node.ticksPerFrame = 1;
    anims.enqueue(node);
    check(anims.activeCount() == 1u, "enqueued animated tile active");
    auto rep1 = anims.stepTick();
    check(rep1.stepped == 1u && rep1.completed == 0u && anims.activeCount() == 1u &&
              anims.nodes()[0].currentFrame == 1,
          "animated tile advances frame on tick 1");
    auto rep2 = anims.stepTick();
    check(rep2.stepped == 1u && rep2.completed == 1u && anims.activeCount() == 0u &&
              rep2.finishedNodes.size() == 1u &&
              (rep2.finishedNodes[0].tileFlags & kPe32AnimatedTileFlagBit) == 0u &&
              rep2.finishedNodes[0].tileFlags == 0x0001u &&
              rep2.finishedNodes[0].currentFrame == 4,
          "animated tile clears bit 0x0008, applies final frame, and unlinks");

    // Section 5.2: Places-of-Power 15x8 timer matrix (0x004f3900).
    Pe32PowerPointTimers pp;
    pp.resetAll();
    pp.stepTick();
    pp.stepTick();
    check(pp.timer(0, 0) == 2u && pp.timer(14, 7) == 2u, "15x8 power point timers increment by +1/tick");
    pp.resetTimer(3, 2);
    pp.stepTick();
    check(pp.timer(3, 2) == 1u && pp.timer(0, 0) == 3u, "single power point timer reset independent");

    // Section 5.3: Periodic Mana Sprite spawner (0x004f7540 / 0x0052db54).
    Pe32ManaSpriteSpawnerConfig spCfg;
    spCfg.maxManaSprites = 2u;
    spCfg.manaSpriteRegenRate = 0u; // must default to 4000 ticks (0x0fa0)
    Pe32ManaSpriteSpawner spawner(spCfg);
    check(spawner.config().manaSpriteRegenRate == kPe32DefaultManaSpriteRegenTicks,
          "zero ManaSpriteRegenRate defaults to 4000 ticks");
    spawner.reset(100u);
    std::vector<Pe32ManaSpriteAnchor> anchors = {
        {10, 12, 1, false, 0u},                        // occupied objectHead -> blocked
        {14, 16, 1, true, kPe32BlockedTerrainProp94},  // prop94 == 0x10 -> blocked
        {20, 22, 2, true, 0u},                         // valid spawn anchor
    };
    auto beforeGate = spawner.stepTick(100u, anchors, []() { return 2u; });
    check(!beforeGate.timerFired && !beforeGate.spawned, "strict gameTick > nextSpawnTick gate");
    auto blockedOcc = spawner.stepTick(101u, anchors, []() { return 0u; });
    check(blockedOcc.timerFired && !blockedOcc.spawned && spawner.nextSpawnTick() == 4101u,
          "occupied anchor rejected and nextSpawnTick rescheduled +4000");
    auto blockedTerr = spawner.stepTick(4102u, anchors, []() { return 1u; });
    check(blockedTerr.timerFired && !blockedTerr.spawned && spawner.nextSpawnTick() == 8102u,
          "terrain prop94==0x10 anchor rejected");
    auto okSpawn = spawner.stepTick(8103u, anchors, []() { return 2u; });
    check(okSpawn.timerFired && okSpawn.spawned &&
              okSpawn.objectId == kPe32ManaSpriteObjectId &&
              okSpawn.x == 20 && okSpawn.y == 22 && okSpawn.z == 2 &&
              spawner.activeManaSprites() == 1u,
          "valid anchor spawns Object ID 19 Mana Sprite and increments active count");
    spawner.setActiveManaSprites(2u);
    auto capped = spawner.stepTick(12104u, anchors, []() { return 2u; });
    check(capped.timerFired && !capped.spawned, "MaxManaSprites cap prevents excess spawn");
}

void testPersistentShroudGridRestore() {
    using namespace mnm::render;
    Pe32LightConfig cfg;
    cfg.ambientLight = -60;
    cfg.lightRamp = 14;
    Pe32LightFowGrid grid(16, 16, 6, cfg);
    const std::size_t expectedSize = 16u * 16u * static_cast<std::size_t>(grid.halfDepth());
    check(grid.shroudGrid().size() == expectedSize, "shroudGrid size matches w*h*halfDepth");

    // Seed a persistent explored patch at (12, 12, zHalf=1) representing Map+0x7dc from .sav.
    std::vector<std::int8_t> saved(expectedSize, kPe32LightDarkest);
    const std::size_t exploredIdx = (1u * 16u + 12u) * 16u + 12u;
    saved[exploredIdx] = -60;
    grid.loadShroudGrid(saved);
    check(grid.shroudGrid()[exploredIdx] == -60 &&
              grid.displayAt(12, 12, 2) == -60 &&
              grid.displayAt(2, 2, 2) == kPe32LightDarkest,
          "loadShroudGrid restores persistent 3D explored shroud into shroud and display buffers");

    // Wrong-sized buffer must be ignored safely without corrupting restored shroud.
    grid.loadShroudGrid(std::vector<std::int8_t>(4u, 0));
    check(grid.shroudGrid()[exploredIdx] == -60, "mismatched loadShroudGrid size is ignored");

    // Stepping with a unit far away at (2, 2, 2) must preserve explored shroud at (12, 12, 2)
    // while also illuminating and exploring around (2, 2, 2).
    Pe32VisionRelations rel;
    rel.localPlayer = 0;
    std::vector<Pe32FowUnitProbe> units = {{2, 2, 2, 0, true, true, 15}};
    for (int t = 0; t < kPe32FowAmortizedTicks; ++t) {
        (void)grid.stepTick(units, rel, {});
    }
    check(grid.shroudGrid()[exploredIdx] == -60 &&
              grid.displayAt(12, 12, 2) == -60,
          "restored explored shroud persists across FOW ticks far from living units");
    check(grid.displayAt(2, 2, 2) > -60 &&
              grid.shroudGrid()[(1u * 16u + 2u) * 16u + 2u] == -60,
          "living unit illuminates and explores new cells on top of restored shroud");

    // Verify setFowSubTick aligns the 8-tick amortised FOW commit cycle with savedWorld.counter.
    grid.setFowSubTick(kPe32FowAmortizedTicks - 2);
    check(grid.fowSubTick() == kPe32FowAmortizedTicks - 2, "setFowSubTick sets exact phase");
    grid.setFowSubTick(-1);
    check(grid.fowSubTick() == kPe32FowAmortizedTicks - 1, "setFowSubTick wraps negative phase");
    const auto repA = grid.stepTick(units, rel, {});
    check(repA.fowCommitted && grid.fowSubTick() == 0,
          "setFowSubTick(N-1) commits on the very next tick");

    // Dialogue Illuminate=True one-shot reveal (0x005670b1..0x005670d4):
    // immediately illuminates displayGrid + explores shroudGrid at (10, 4, 2) on the
    // same tick without adding a persistent observation point, then drops back to
    // explored ambient shroud (-60) on the next 8-tick FOW cycle when unguarded.
    check(grid.displayAt(10, 4, 2) == kPe32LightDarkest &&
              grid.shroudAt(10, 4, 2) == kPe32LightDarkest,
          "far dialogue target starts unexplored before stampImmediateFowReveal");
    grid.stampImmediateFowReveal(10, 4, 2, 15);
    check(grid.displayAt(10, 4, 2) > -60 && grid.shroudAt(10, 4, 2) == -60,
          "stampImmediateFowReveal immediately lights displayGrid and explores shroudGrid");
    for (int t = 0; t < 2 * kPe32FowAmortizedTicks; ++t) {
        (void)grid.stepTick(units, rel, {});
    }
    check(grid.displayAt(10, 4, 2) == -60 && grid.shroudAt(10, 4, 2) == -60,
          "unguarded Illuminate=True area drops cleanly to explored shroud on next FOW cycle");

    // 3. alignMidCycleCursor(): resuming at mid-cycle subTick=3 fast-forwards
    //    fowRemaining_/fowCursor_ via pe32AmortizedBatchSize without stamping, so
    //    ticks 3..7 stamp the exact remaining units into shroudGrid_.
    Pe32LightFowGrid continuous(48, 48, 8, cfg);
    Pe32VisionRelations relCont;
    relCont.localPlayer = 0;
    std::vector<Pe32FowUnitProbe> tenUnits;
    for (int i = 0; i < 10; ++i) {
        tenUnits.push_back({4 + i * 4, 4 + (i % 5) * 8, 2, 0, true, true, kPe32FowRadiusIndex});
    }
    // Complete the initial Map::Load force-refresh pass, then step sub=0,1,2 (leaving subTick == 3).
    (void)continuous.stepTick(tenUnits, relCont, {});
    check(continuous.fowSubTick() == 0, "continuous grid completed initial force-refresh");
    for (int t = 0; t < 3; ++t) {
        (void)continuous.stepTick(tenUnits, relCont, {});
    }
    check(continuous.fowSubTick() == 3, "continuous grid reached subTick 3");
    // Now construct a resumed grid from continuous's shroudGrid at subTick=3, move unit 9,
    // and verify both grids produce bit-exact identical shroudGrid on ticks 3..7.
    Pe32LightFowGrid resumed(48, 48, 8, cfg);
    resumed.loadShroudGrid(continuous.shroudGrid());
    resumed.alignMidCycleCursor(3, tenUnits, relCont);
    check(resumed.fowSubTick() == 3, "alignMidCycleCursor sets subTick to 3");
    tenUnits[9].x = 42;
    tenUnits[9].y = 42;
    for (int t = 3; t < kPe32FowAmortizedTicks; ++t) {
        (void)continuous.stepTick(tenUnits, relCont, {});
        (void)resumed.stepTick(tenUnits, relCont, {});
        check(resumed.shroudGrid() == continuous.shroudGrid(),
              "alignMidCycleCursor matches continuous shroudGrid bit-for-bit on remaining sub-ticks");
    }
}

} // namespace

int main() {
    testConfigClampsAndRadiusTable();
    test3DKernelAndBlendPrimitives();
    testFowAmortizationSharedVisionAndToroidalWrap();
    testDynamicLighting2TickCompositorAndIsoBridge();
    testMagicMist2TickHalfGridDecay();
    testChaosCfgParserAndSection5Schedulers();
    testPersistentShroudGridRestore();
    std::cout << "renderer-pe32-light-fow-mist-test: PASS\n";
    return 0;
}
