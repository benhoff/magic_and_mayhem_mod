#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>
#include <vector>

namespace mnm::game {

// Exact static PE32 master 20 Hz World::Update (0x0046afc0) tick order,
// frame-skip clamps, periodic hooks, corridor burst steps, pause/freeze guard,
// and causal phase scheduler recovered from No-CD Chaos.exe (40209ca7).
//
// Reference:
//   - research/runtime/pe32-world-tick-order.md
//   - tools/verify-pe32-world-tick-order.py
//
// Scope: pure-native C++17 static scheduling contract with zero Qt, Wine, or
// PE32 hook dependencies. Live runtime equivalence claims remain separate gates.

inline constexpr std::uint32_t kPe32SimHz = 20u;
inline constexpr std::uint64_t kPe32TickIntervalMs = 50u;
inline constexpr std::uint32_t kPe32Periodic512Mask = 0x1ffu;
inline constexpr std::uint32_t kPe32CorridorBurstSteps = 10u;
inline constexpr std::size_t kPe32PausedSpellSlotCount = 125u;
inline constexpr std::uint32_t kPe32TeamControllerCount = 8u;
inline constexpr std::int32_t kPe32MinFrameSkipDefault = 10;
inline constexpr std::int32_t kPe32MaxSkipXFramesCap = 11;
inline constexpr std::int32_t kPe32MaxCatchUpSkipCap = 16;

// Exact 0x0046b5e8 testl $0x1ff, g_gameTick == 0 (runs every 512 ticks = 25.6 s at 20 Hz).
constexpr bool pe32ShouldRunPeriodic512Hook(std::uint32_t gameTick) noexcept {
    return (gameTick & kPe32Periodic512Mask) == 0u;
}

// Exact 0x0046b7ae..0x0046b7dc corridor obstacle update step count:
// 1 step when singleFlag is set, else 10 steps when burstFlag is set, else 0.
constexpr std::uint32_t pe32CorridorStepsForTick(bool singleFlag, bool burstFlag) noexcept {
    if (singleFlag)
        return 1u;
    if (burstFlag)
        return kPe32CorridorBurstSteps;
    return 0u;
}

// Exact 0x004e4d97..0x004e4df4 chaos.cfg SkipXFrames clamp to [minFrameSkip, 11].
constexpr std::int32_t pe32ClampSkipXFrames(
    std::int32_t rawValue,
    std::int32_t minFrameSkip = kPe32MinFrameSkipDefault) noexcept {
    const std::int32_t v = rawValue > minFrameSkip ? rawValue : minFrameSkip;
    return v >= kPe32MaxSkipXFramesCap ? kPe32MaxSkipXFramesCap : v;
}

// Exact 0x004e4e28..0x004e4e70 chaos.cfg MaxSkipXFrames clamp to [0, 16].
constexpr std::int32_t pe32ClampMaxSkipXFrames(std::int32_t rawValue) noexcept {
    if (rawValue <= 0)
        return 0;
    return rawValue >= kPe32MaxCatchUpSkipCap ? kPe32MaxCatchUpSkipCap : rawValue;
}

// Exact 0x0046b805 / 0x0046b828 spell/missile slot count:
// activeMissileCount when live (world->0xfd5a == 0), or fixed 125 slots when paused.
constexpr std::size_t pe32SpellPoolSlotCount(bool paused, std::size_t activeMissileCount) noexcept {
    return paused ? kPe32PausedSpellSlotCount : activeMissileCount;
}

// Canonical phases matching Chaos.exe World::Update (0x0046afc0) and
// tools/verify-pe32-world-tick-order.py::ordered_live_tick_phases().
enum class Pe32WorldTickPhase : std::uint8_t {
    netProcessFrame = 0,       // Phase 1  (0x0046b444 -> 0x005383c0)
    incFrameCounter,           // Phase 2  (0x0046b45c, world->0xfd62)
    incGameTick,               // Phase 3  (0x0046b488, g_gameTick 0x006c4830)
    periodic512Check,          // Phase 6  (0x0046b5e8 -> 0x00477060)
    globalHousekeeping,        // Phase 7  (0x0046b60e -> 0x004a5070)
    netComposeSend,            // Phase 8  (0x0046b65c..0x0046b70c)
    creatureBaseTick,          // Phase 9  (0x0046b735 -> 0x00509e50)
    teamControllers8,          // Phase 10 (0x0046b74f..0x0046b795, 8 x 0x00464ec0)
    pathfindingScheduler,      // Phase 11 (0x0046b79f -> 0x0052a780)
    creaturePoolAiCombat,      // Phase 12 (0x0046b7a9 -> 0x0052a9f0)
    corridorObstacles,         // Phase 13 (0x0046b7bb / 0x0046b7d4 -> 0x005404a0)
    worldActorStep,            // Phase 14 (0x0046b7de -> 0x004724c0)
    spellPoolTick,             // Phase 15 (0x0046b805 / 0x0046b828 -> 0x004970e0)
    magicMist,                 // Phase 16 (0x0046b847 -> 0x00534380)
    mapTilesAndLighting,       // Phase 17 (0x0046b851, 0x0046b85b -> 0x004f2e20, 0x004f3900)
    vfxParticles,              // Phase 18 (0x0046b865 -> 0x00544d10)
    worldObjects,              // Phase 19a (0x0046b86d, 0x0046b878 -> 0x00545910, 0x004e0f00)
    battleVictoryCheck,        // Phase 19b (0x0046b87f -> 0x0046f5d0)
    soundListener,             // Phase 20 (0x0046b899 -> 0x00571300)
    netHostPump,               // Phase 21 (0x0046b8ac -> 0x00536f00)
    periodicMapUpdate,         // Phase 22 (0x0046b8ce -> 0x004f7540)
    fowGrid,                   // Phase 23 (0x0046b8f7 -> 0x004f27a0)
    evtScriptVm,               // Phase 24 (0x0046b90b, 0x0046b915 -> 0x00564e90, 0x00564b40)
    postSimHudRefresh,         // Phase 25 (0x0046b95f..0x0046ba49)
};

std::string_view pe32WorldTickPhaseName(Pe32WorldTickPhase phase) noexcept;

// Returns the exact canonical simulation-core phase list (Phases 1..24) matching
// tools/verify-pe32-world-tick-order.py::ordered_live_tick_phases(paused, fow_enabled).
std::vector<Pe32WorldTickPhase> pe32OrderedWorldTickPhases(bool paused = false,
                                                           bool fowEnabled = true);

struct Pe32WorldTickState {
    std::uint32_t frameCounter = 0u;              // world->0xfd62 (monotonic lockstep frame)
    std::uint32_t gameTick = 0u;                  // g_gameTick (0x006c4830), frozen when paused
    bool paused = false;                          // world->0xfd5a != 0
    std::uint32_t stopTickCap = 0u;               // 0x006e1f14 (0 = disabled)
    bool fowEnabled = true;                       // 0x005e1404 != 0
    bool corridorSingleFlag = false;              // 0x006e1f3c != 0
    bool corridorBurstFlag = false;               // 0x006c485b != 0
    std::size_t activeSpellSlotCount = 0u;        // g_missileCount (0x006898dc)
    std::uint32_t nextPeriodicMapUpdateTick = 0u; // world->0xfdea
    std::uint32_t mapUpdateInterval = 20u;        // g_mapUpdateInterval (0x00657cdc)
};

struct Pe32WorldTickCallbacks {
    // Pre-Phase 1 (0x0046afd8, G01): invoked once when frameCounter (world->0xfd62) == 0
    // before lockstep processing (initial lockstep event / playback log bootstrap).
    std::function<void()> firstTickBootstrap;
    // Phase 1: returns false when stalled waiting on lockstep peers (aborts tick early).
    std::function<bool(std::uint32_t frameCounter)> netProcessFrame;
    // Phase 6: periodic 512-tick hook (runs only when (gameTick & 0x1ff) == 0).
    std::function<void(std::uint32_t gameTick)> periodic512Hook;
    // Phase 7: global mana/balance/system housekeeping.
    std::function<void()> globalHousekeeping;
    // Phase 8: outgoing lockstep frame compose/send.
    std::function<void(std::uint32_t frameCounter)> netComposeSend;
    // Phase 9: per-creature base tick (mana regen, cooldowns, timers, status decay).
    std::function<void()> creatureBaseTick;
    // Phase 10: invoked for team slots i = 0..7 in ascending order.
    std::function<void(std::uint32_t teamSlot)> teamController;
    // Phase 11: pathfinding scheduler (must precede creaturePoolAiCombat).
    std::function<void()> pathfindingScheduler;
    // Phase 12: creature pool AI / movement / melee combat (immediately after pathfinding).
    std::function<void()> creaturePoolAiCombat;
    // Phase 13: corridor obstacle update (invoked 0, 1, or 10 times per tick).
    std::function<void(std::uint32_t stepIndex)> corridorObstacleStep;
    // Phase 14: world-level actor/hazard step.
    std::function<void()> worldActorStep;
    // Phase 15: spell/missile pool tick (activeCount live, fixed 125 slots paused).
    std::function<void(std::size_t slotCount)> spellPoolTick;
    // Phases 16..20 (live only, skipped when paused):
    std::function<void()> magicMist;
    std::function<void()> mapTilesAndLighting;
    std::function<void()> vfxParticles;
    std::function<void()> worldObjects;
    std::function<void()> battleVictoryCheck;
    std::function<void()> soundListener;
    // Phase 21 (live only): returns false when host stalled (skips Phases 22..24).
    std::function<bool(std::uint32_t frameCounter)> netHostPump;
    // Phase 22 (live only): invoked only when gameTick > nextPeriodicMapUpdateTick.
    std::function<void(std::uint32_t gameTick)> periodicMapUpdate;
    // Phase 23 (live only, gated on fowEnabled): FOW grid update.
    std::function<void()> fowGrid;
    // Phase 24 (live only, LAST in simulation core right after FOW): EVT Script VM tick.
    std::function<void()> evtScriptVm;
    // Phase 25: post-simulation HUD, minimap, camera, cursor refresh.
    std::function<void()> postSimHudRefresh;
};

struct Pe32WorldTickReport {
    bool firstTickBootstrapRan = false;
    bool stalledByNetClient = false;
    bool stalledByNetHost = false;
    bool quitRequested = false;
    bool periodic512Ran = false;
    bool periodicMapUpdateRan = false;
    bool fowUpdated = false;
    bool evtVmRan = false;
    std::uint32_t frameCounterAfter = 0u;
    std::uint32_t gameTickAfter = 0u;
    std::uint32_t corridorStepsRun = 0u;
    std::size_t spellSlotsProcessed = 0u;
    std::vector<Pe32WorldTickPhase> executedPhases;
};

// Executes one deterministic Chaos.exe World::Update (0x0046afc0) tick in strict
// 25-phase order, mutating `state` and invoking any supplied `callbacks`.
Pe32WorldTickReport executePe32WorldTick(Pe32WorldTickState& state,
                                         const Pe32WorldTickCallbacks& callbacks,
                                         bool recordPhases = false);

// ---------------------------------------------------------------------------
// WorldObjectManager::FindFirstObjectOfType (0x0056BF90, 101 B)
// ---------------------------------------------------------------------------
// Called by AI tasks (0x00440C3D, 0x004469CC): resets iterator on world object
// pool 0x006B1248, iterates via 0x00544D60 for the first active object matching
// [obj + 0x2a] == objectType, and returns its (x, y, z) coordinates ([+0x8..+0x10]).
struct Pe32WorldObjectCoord {
    std::int32_t x = 0; // obj + 0x08
    std::int32_t y = 0; // obj + 0x0c
    std::int32_t z = 0; // obj + 0x10

    bool operator==(const Pe32WorldObjectCoord& o) const noexcept {
        return x == o.x && y == o.y && z == o.z;
    }
    bool operator!=(const Pe32WorldObjectCoord& o) const noexcept { return !(*this == o); }
};

struct Pe32WorldObjectRecord {
    bool active = false;
    std::int32_t objectType = -1; // obj + 0x2a
    std::int32_t x = 0;           // obj + 0x08
    std::int32_t y = 0;           // obj + 0x0c
    std::int32_t z = 0;           // obj + 0x10
};

std::optional<Pe32WorldObjectCoord> pe32FindFirstWorldObjectOfType(
    const std::vector<Pe32WorldObjectRecord>& objects,
    std::int32_t objectType) noexcept;

// ---------------------------------------------------------------------------
// Priority-1 < 100 B Band Map Waterline & Terrain Morph Chain Micro-Rules
// (0x004F3230, 0x00472E30)
// ---------------------------------------------------------------------------

// Exact 0x004F3230 (35 B, caller 0x00470950 @ 0x00470B97 Map::SetWaterlineClamped):
// Clamps requestedZ to [0, mapZ - 1] (returns 0 when mapZ <= 0 or requestedZ < 0).
constexpr std::int32_t pe32ClampMapWaterline(std::int32_t requestedZ,
                                             std::int32_t mapZ) noexcept {
    const std::int32_t maxZ = mapZ - 1;
    const std::int32_t capped = requestedZ > maxZ ? maxZ : requestedZ;
    return capped < 0 ? 0 : capped;
}

// Exact 0x00472E30 (92 B, caller 0x0046F5D0 @ 0x0046F391/0x0046F7F1/0x0046FA07):
// Walks TerrainCatalog (0x00656608, stride 0x164 / 356 B) destroyedMorphKind (+0xa4)
// starting at terrainId. Returns true if any tile in the chain has indestructible
// blastResistance (+0x9c) == 0xff or loops back to itself (or forms a cycle);
// returns false when the chain terminates at morph kind 0 (destructible to air).
inline constexpr std::uint32_t kPe32TerrainIndestructibleBlastResistance = 0xffu;

struct Pe32TerrainMorphEntry {
    std::uint32_t blastResistance9c = 0u;    // TerrainDef + 0x9c (0xff = indestructible)
    std::uint32_t destroyedMorphKindA4 = 0u; // TerrainDef + 0xa4 (0 = air)
};

bool pe32TerrainMorphChainHasIndestructibleOrCycle(
    std::uint32_t terrainId,
    const std::vector<Pe32TerrainMorphEntry>& terrainCatalog) noexcept;

} // namespace mnm::game
