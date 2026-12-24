#include "../game/simulation/pe32_world_tick.hpp"

#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

namespace {

int gFailures = 0;

void check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << "\n";
        ++gFailures;
    }
}

void testConstantsAndClamps() {
    using namespace mnm::game;

    check(kPe32SimHz == 20u && kPe32TickIntervalMs == 50u, "20 Hz / 50 ms base constants");
    check(kPe32Periodic512Mask == 0x1ffu, "periodic 512-tick bitmask");
    check(kPe32CorridorBurstSteps == 10u, "corridor burst step count == 10");
    check(kPe32PausedSpellSlotCount == 125u, "paused spell slot count == 125");
    check(kPe32TeamControllerCount == 8u, "8 team/wizard controller slots");

    // Exact 0x0046b5e8 testl $0x1ff, g_gameTick == 0
    check(pe32ShouldRunPeriodic512Hook(0u), "512-tick hook fires at tick 0");
    check(!pe32ShouldRunPeriodic512Hook(1u), "512-tick hook skips tick 1");
    check(!pe32ShouldRunPeriodic512Hook(511u), "512-tick hook skips tick 511");
    check(pe32ShouldRunPeriodic512Hook(512u), "512-tick hook fires at tick 512");
    check(!pe32ShouldRunPeriodic512Hook(513u), "512-tick hook skips tick 513");
    check(pe32ShouldRunPeriodic512Hook(1024u), "512-tick hook fires at tick 1024");

    // Exact 0x0046b7ae..0x0046b7dc corridor step counts
    check(pe32CorridorStepsForTick(false, false) == 0u, "corridor steps (0,0) == 0");
    check(pe32CorridorStepsForTick(true, false) == 1u, "corridor steps (1,0) == 1");
    check(pe32CorridorStepsForTick(false, true) == 10u, "corridor steps (0,1) == 10");
    check(pe32CorridorStepsForTick(true, true) == 1u, "corridor single flag takes priority over burst");

    // Exact 0x004e4d97..0x004e4df4 SkipXFrames clamp [minFrameSkip, 11]
    check(pe32ClampSkipXFrames(-5) == 10, "SkipXFrames clamps negative to default min 10");
    check(pe32ClampSkipXFrames(0) == 10, "SkipXFrames clamps 0 to 10");
    check(pe32ClampSkipXFrames(10) == 10, "SkipXFrames preserves 10");
    check(pe32ClampSkipXFrames(11) == 11, "SkipXFrames preserves 11");
    check(pe32ClampSkipXFrames(42) == 11, "SkipXFrames clamps >11 to 11");
    check(pe32ClampSkipXFrames(5, 4) == 5, "SkipXFrames honors custom minFrameSkip");
    check(pe32ClampSkipXFrames(2, 4) == 4, "SkipXFrames clamps below custom minFrameSkip");

    // Exact 0x004e4e28..0x004e4e70 MaxSkipXFrames clamp [0, 16]
    check(pe32ClampMaxSkipXFrames(-10) == 0, "MaxSkipXFrames clamps negative to 0");
    check(pe32ClampMaxSkipXFrames(0) == 0, "MaxSkipXFrames preserves 0");
    check(pe32ClampMaxSkipXFrames(8) == 8, "MaxSkipXFrames preserves 8");
    check(pe32ClampMaxSkipXFrames(16) == 16, "MaxSkipXFrames preserves 16");
    check(pe32ClampMaxSkipXFrames(99) == 16, "MaxSkipXFrames clamps >16 to 16");

    // Spell pool slot count live vs paused
    check(pe32SpellPoolSlotCount(false, 19u) == 19u, "live spell slot count uses activeMissileCount");
    check(pe32SpellPoolSlotCount(true, 19u) == 125u, "paused spell slot count uses fixed 125");
}

void testOrderedPhaseListsMatchPythonVerifier() {
    using namespace mnm::game;

    const auto liveFow = pe32OrderedWorldTickPhases(false, true);
    const std::vector<std::string> expectedLiveFow = {
        "net_process_frame",
        "inc_frame_counter",
        "inc_game_tick",
        "periodic_512_check",
        "global_housekeeping",
        "net_compose_send",
        "creature_base_tick",
        "team_controllers_8",
        "pathfinding_scheduler",
        "creature_pool_ai_combat",
        "corridor_obstacles",
        "world_actor_step",
        "spell_pool_tick",
        "magic_mist",
        "map_tiles_and_lighting",
        "vfx_particles",
        "world_objects",
        "battle_victory_check",
        "sound_listener",
        "net_host_pump",
        "periodic_map_update",
        "fow_grid",
        "evt_script_vm",
    };
    check(liveFow.size() == expectedLiveFow.size(), "live+FOW phase count == 23");
    for (std::size_t i = 0; i < liveFow.size() && i < expectedLiveFow.size(); ++i) {
        check(pe32WorldTickPhaseName(liveFow[i]) == expectedLiveFow[i],
              "live+FOW phase name/order mismatch");
    }

    const auto liveNoFow = pe32OrderedWorldTickPhases(false, false);
    check(liveNoFow.size() == expectedLiveFow.size() - 1u, "live without FOW omits fow_grid");
    check(liveNoFow.back() == Pe32WorldTickPhase::evtScriptVm, "evt_script_vm stays last without FOW");

    const auto paused = pe32OrderedWorldTickPhases(true, true);
    const std::vector<std::string> expectedPaused = {
        "net_process_frame",
        "inc_frame_counter",
        "global_housekeeping",
        "net_compose_send",
        "creature_base_tick",
        "team_controllers_8",
        "pathfinding_scheduler",
        "creature_pool_ai_combat",
        "corridor_obstacles",
        "world_actor_step",
        "spell_pool_tick",
    };
    check(paused.size() == expectedPaused.size(), "paused phase count == 11");
    for (std::size_t i = 0; i < paused.size() && i < expectedPaused.size(); ++i) {
        check(pe32WorldTickPhaseName(paused[i]) == expectedPaused[i],
              "paused phase name/order mismatch");
    }
}

void testLiveTickExecutionAndCausality() {
    using namespace mnm::game;

    Pe32WorldTickState state;
    state.frameCounter = 511u;
    state.gameTick = 511u;
    state.paused = false;
    state.stopTickCap = 512u;
    state.fowEnabled = true;
    state.corridorSingleFlag = false;
    state.corridorBurstFlag = true;
    state.activeSpellSlotCount = 17u;
    state.nextPeriodicMapUpdateTick = 510u;
    state.mapUpdateInterval = 25u;

    std::vector<std::string> log;
    std::vector<std::uint32_t> teamsSeen;
    bool creatureMovedOnTick = false;
    bool spellHitAfterMove = false;
    bool fowSawPostSpellState = false;
    bool evtSawFreshFowAndVictory = false;
    bool victoryChecked = false;

    Pe32WorldTickCallbacks cb;
    cb.netProcessFrame = [&](std::uint32_t frame) {
        check(frame == 511u, "netProcessFrame sees pre-increment frameCounter");
        log.push_back("net_in");
        return true;
    };
    cb.periodic512Hook = [&](std::uint32_t tick) {
        check(tick == 512u, "periodic512Hook fires on tick 512");
        log.push_back("p512");
    };
    cb.creatureBaseTick = [&]() { log.push_back("creature_base"); };
    cb.teamController = [&](std::uint32_t slot) { teamsSeen.push_back(slot); };
    cb.pathfindingScheduler = [&]() { log.push_back("pathfind"); };
    cb.creaturePoolAiCombat = [&]() {
        creatureMovedOnTick = true;
        log.push_back("creature_ai");
    };
    cb.corridorObstacleStep = [&](std::uint32_t idx) {
        if (idx == 0u)
            log.push_back("corridor");
    };
    cb.spellPoolTick = [&](std::size_t slots) {
        check(slots == 17u, "live spellPoolTick receives activeSpellSlotCount");
        spellHitAfterMove = creatureMovedOnTick;
        log.push_back("spells");
    };
    cb.battleVictoryCheck = [&]() {
        victoryChecked = true;
        log.push_back("victory");
    };
    cb.netHostPump = [&](std::uint32_t frame) {
        check(frame == 512u, "netHostPump sees incremented frameCounter");
        log.push_back("net_host");
        return true;
    };
    cb.periodicMapUpdate = [&](std::uint32_t tick) {
        check(tick == 512u, "periodicMapUpdate fires at tick 512 > 510");
        log.push_back("map_periodic");
    };
    cb.fowGrid = [&]() {
        fowSawPostSpellState = spellHitAfterMove && victoryChecked;
        log.push_back("fow");
    };
    cb.evtScriptVm = [&]() {
        evtSawFreshFowAndVictory = fowSawPostSpellState && victoryChecked;
        log.push_back("evt");
    };
    cb.postSimHudRefresh = [&]() { log.push_back("hud"); };

    const auto report = executePe32WorldTick(state, cb, true);

    check(!report.stalledByNetClient && !report.stalledByNetHost, "no network stall on live tick");
    check(report.quitRequested, "stopTickCap 512 sets quitRequested");
    check(report.periodic512Ran, "periodic 512 hook ran on tick 512");
    check(report.corridorStepsRun == 10u, "corridor burst ran 10 steps");
    check(report.spellSlotsProcessed == 17u, "spellSlotsProcessed == 17");
    check(report.periodicMapUpdateRan, "periodicMapUpdate ran");
    check(state.nextPeriodicMapUpdateTick == 537u, "nextPeriodicMapUpdateTick = 512 + 25");
    check(report.fowUpdated && report.evtVmRan, "FOW and EVT ran");
    check(state.frameCounter == 512u && state.gameTick == 512u, "counters advanced to 512");
    check(teamsSeen == std::vector<std::uint32_t>({0, 1, 2, 3, 4, 5, 6, 7}),
          "8 team controllers ran in ascending order 0..7");
    check(spellHitAfterMove, "spells ran after creature AI/movement");
    check(fowSawPostSpellState, "FOW ran after spells and victory check");
    check(evtSawFreshFowAndVictory, "EVT Script VM saw same-tick FOW and battle outcome");

    const std::vector<std::string> expectedLog = {
        "net_in", "p512", "creature_base", "pathfind", "creature_ai",
        "corridor", "spells", "victory", "net_host", "map_periodic", "fow", "evt", "hud",
    };
    check(log == expectedLog, "exact causal callback execution order");
    check(report.executedPhases.size() == pe32OrderedWorldTickPhases(false, true).size() + 1u,
          "recorded phase trace includes all 23 sim phases + postSimHudRefresh");
}

void testStallsAndPauseGuard() {
    using namespace mnm::game;

    // 1. NetClient stall aborts before frameCounter or gameTick increment (0x0046b444 -> 0x0046bca3).
    {
        Pe32WorldTickState state;
        state.frameCounter = 10u;
        state.gameTick = 10u;
        bool ranAfter = false;
        Pe32WorldTickCallbacks cb;
        cb.netProcessFrame = [](std::uint32_t) { return false; };
        cb.creatureBaseTick = [&]() { ranAfter = true; };
        const auto rep = executePe32WorldTick(state, cb, true);
        check(rep.stalledByNetClient, "NetClient stall flagged");
        check(!ranAfter, "no downstream phases run on NetClient stall");
        check(state.frameCounter == 10u && state.gameTick == 10u,
              "frameCounter and gameTick frozen on NetClient stall");
        check(rep.executedPhases.size() == 1u &&
                  rep.executedPhases[0] == Pe32WorldTickPhase::netProcessFrame,
              "only netProcessFrame recorded on stall");
    }

    // 2. Pause/freeze guard (world->0xfd5a != 0) freezes gameTick, caps spells to 125, skips Phases 16..24.
    {
        Pe32WorldTickState state;
        state.frameCounter = 40u;
        state.gameTick = 30u;
        state.paused = true;
        state.activeSpellSlotCount = 7u;
        bool skippedRan = false;
        std::size_t seenSlots = 0u;
        Pe32WorldTickCallbacks cb;
        cb.spellPoolTick = [&](std::size_t slots) { seenSlots = slots; };
        cb.magicMist = [&]() { skippedRan = true; };
        cb.battleVictoryCheck = [&]() { skippedRan = true; };
        cb.fowGrid = [&]() { skippedRan = true; };
        cb.evtScriptVm = [&]() { skippedRan = true; };
        const auto rep = executePe32WorldTick(state, cb, true);
        check(state.frameCounter == 41u, "frameCounter still increments while paused");
        check(state.gameTick == 30u, "gameTick frozen while paused");
        check(seenSlots == 125u && rep.spellSlotsProcessed == 125u,
              "paused spell pool iterates fixed 125 slots");
        check(!skippedRan && !rep.fowUpdated && !rep.evtVmRan,
              "Phases 16..24 skipped when paused");
        check(rep.executedPhases == pe32OrderedWorldTickPhases(true, true),
              "paused phase trace matches canonical paused phase list");
    }

    // 3. NetHost stall (0x0046b8ac -> 0x0046bca3) skips periodicMapUpdate, FOW, and EVT VM.
    {
        Pe32WorldTickState state;
        state.frameCounter = 5u;
        state.gameTick = 5u;
        state.nextPeriodicMapUpdateTick = 0u;
        bool postHostRan = false;
        Pe32WorldTickCallbacks cb;
        cb.netHostPump = [](std::uint32_t) { return false; };
        cb.periodicMapUpdate = [&](std::uint32_t) { postHostRan = true; };
        cb.fowGrid = [&]() { postHostRan = true; };
        cb.evtScriptVm = [&]() { postHostRan = true; };
        const auto rep = executePe32WorldTick(state, cb, true);
        check(rep.stalledByNetHost, "NetHost stall flagged");
        check(!postHostRan && !rep.periodicMapUpdateRan && !rep.fowUpdated && !rep.evtVmRan,
              "Phases 22..24 skipped on NetHost stall");
        check(state.frameCounter == 6u && state.gameTick == 6u,
              "counters already advanced before Phase 21 NetHost stall");
    }

    // 4. First-tick bootstrap (0x0046afd8 G01): runs iff frameCounter == 0 before Phase 1.
    {
        Pe32WorldTickState state;
        state.frameCounter = 0u;
        int bootstrapCalls = 0;
        Pe32WorldTickCallbacks cb;
        cb.firstTickBootstrap = [&]() { ++bootstrapCalls; };
        const auto rep0 = executePe32WorldTick(state, cb, false);
        check(rep0.firstTickBootstrapRan && bootstrapCalls == 1 && state.frameCounter == 1u,
              "0x0046afd8 runs firstTickBootstrap on frameCounter == 0");
        const auto rep1 = executePe32WorldTick(state, cb, false);
        check(!rep1.firstTickBootstrapRan && bootstrapCalls == 1 && state.frameCounter == 2u,
              "0x0046afd8 skips firstTickBootstrap when frameCounter != 0");
    }
}

void testFindFirstWorldObjectOfType() {
    // Exact 0x0056bf90 WorldObjectManager::FindFirstObjectOfType
    const std::vector<mnm::game::Pe32WorldObjectRecord> pool = {
        {false, 19, 1, 2, 3},
        {true, 5, 4, 5, 6},
        {true, 19, 10, 20, 2},
        {true, 19, 30, 40, 3},
    };
    const auto found = mnm::game::pe32FindFirstWorldObjectOfType(pool, 19);
    check(found.has_value() && *found == mnm::game::Pe32WorldObjectCoord{10, 20, 2},
          "0x0056bf90 returns first active matching world object (x, y, z)");
    const auto missing = mnm::game::pe32FindFirstWorldObjectOfType(pool, 99);
    check(!missing.has_value(), "0x0056bf90 returns nullopt when no active match exists");
    check(!mnm::game::pe32FindFirstWorldObjectOfType({}, 19).has_value(),
          "0x0056bf90 empty pool returns nullopt");
}

void testMapWaterlineClampAndTerrainMorphChain() {
    // 1. Exact 0x004f3230 Map::SetWaterlineClamped
    check(mnm::game::pe32ClampMapWaterline(5, 16) == 5,
          "0x004f3230 passes through in-range z");
    check(mnm::game::pe32ClampMapWaterline(20, 16) == 15,
          "0x004f3230 clamps z >= mapZ to mapZ - 1");
    check(mnm::game::pe32ClampMapWaterline(-3, 16) == 0,
          "0x004f3230 clamps negative z to 0");
    check(mnm::game::pe32ClampMapWaterline(4, 0) == 0,
          "0x004f3230 returns 0 when mapZ == 0");

    // 2. Exact 0x00472e30 TerrainCatalog::HasIndestructibleInMorphChain
    const std::vector<mnm::game::Pe32TerrainMorphEntry> catalog = {
        {0u, 0u},      // 0: air
        {10u, 2u},     // 1 -> 2 -> 0 (destructible to air)
        {20u, 0u},     // 2 -> 0 (destructible to air)
        {15u, 4u},     // 3 -> 4 (4 is indestructible 0xff)
        {0xffu, 0u},   // 4: indestructible
        {10u, 5u},     // 5 -> 5 (self-loop)
        {10u, 7u},     // 6 -> 7 -> 6 (2-cycle)
        {10u, 6u},     // 7 -> 6
    };
    check(!mnm::game::pe32TerrainMorphChainHasIndestructibleOrCycle(1u, catalog),
          "0x00472e30 chain terminating at morph 0 returns false");
    check(mnm::game::pe32TerrainMorphChainHasIndestructibleOrCycle(3u, catalog),
          "0x00472e30 chain hitting blastResistance 0xff returns true");
    check(mnm::game::pe32TerrainMorphChainHasIndestructibleOrCycle(4u, catalog),
          "0x00472e30 directly indestructible tile returns true");
    check(mnm::game::pe32TerrainMorphChainHasIndestructibleOrCycle(5u, catalog),
          "0x00472e30 self-loop morph (next == cur) returns true");
    check(mnm::game::pe32TerrainMorphChainHasIndestructibleOrCycle(6u, catalog),
          "0x00472e30 multi-node morph cycle returns true");
    check(!mnm::game::pe32TerrainMorphChainHasIndestructibleOrCycle(99u, catalog),
          "0x00472e30 out-of-range terrain ID returns false");
}

} // namespace

int main() {
    testConstantsAndClamps();
    testOrderedPhaseListsMatchPythonVerifier();
    testLiveTickExecutionAndCausality();
    testStallsAndPauseGuard();
    testFindFirstWorldObjectOfType();
    testMapWaterlineClampAndTerrainMorphChain();
    if (gFailures != 0) {
        std::cerr << "pe32-world-tick-test FAILED (" << gFailures << " failures)\n";
        return 1;
    }
    std::cout << "pe32-world-tick-test PASS\n";
    return 0;
}
