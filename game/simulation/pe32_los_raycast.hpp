#pragma once

#include "pe32_spatial_types.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace mnm::game {

// Exact 0x004e14a0 quarter-sub-tile 3D LOS raymarcher with Magic Mist penalty (0x006becc6).
bool pe32TraceLineOfSightQuarterSub(Pe32IntVec3 subStart,
                                    Pe32IntVec3 subEnd,
                                    std::int32_t maxSubRange,
                                    std::int32_t mapWidthTiles,
                                    std::int32_t mapHeightTiles,
                                    const Pe32VoxelSolidProbe& isVoxelBlocked,
                                    const Pe32MistProbe& hasMist = {},
                                    bool ignoreMist = false,
                                    std::int32_t mistPenalty = kPe32MagicMistLosPenalty);

// ---------------------------------------------------------------------------
// Creature 3D Hitbox (0x004e1200, 0x004e1260)
// ---------------------------------------------------------------------------

struct Pe32CreatureHitbox {
    std::array<std::uint16_t, 16> rows{};
    std::int32_t heightTiles = 1;

    static Pe32CreatureHitbox init(std::int32_t heightTiles, bool isBig);

    // Exact 0x004e1200 Hitbox::Contains(dx, dy, dz) in sub-tile units.
    bool contains(std::int32_t dx, std::int32_t dy, std::int32_t dz) const;
};

// ---------------------------------------------------------------------------
// Linear, Vertical-Drop & Sky-Drop Projectile Sweeps (0x004883f0, 0x00488bd0, 0x0048a270)
// ---------------------------------------------------------------------------

enum class Pe32ProjectileOutcome : std::uint8_t {
    HitCreature = 0, // 0x00488b82
    HitTerrain = 1,  // 0x00488b70
    OutOfZBounds = 2, // 0x00488bb5
    InFlight = 3,    // 0x00488b91
    RangeExceeded = 4, // 0x00488ba3
};

struct Pe32ProjectileTarget {
    std::int32_t creatureId = -1;
    std::int32_t speciesId = 0; // species 0x1b skipped at 0x00488a14
    Pe32IntVec3 subPos{};
    Pe32CreatureHitbox hitbox{};
};

struct Pe32ProjectileStepResult {
    Pe32ProjectileOutcome outcome = Pe32ProjectileOutcome::InFlight;
    Pe32IntVec3 finalSubPos{};
    std::int32_t hitCreatureId = -1;
    std::int32_t accumulatedDist = 0;
};

// Exact 0x004883f0 sub-step linear sweep checking Z bounds, 8x8x4 terrain voxels,
// type-0x23 (35) terrain-destruction continuation (0x00488995),
// creature 16x16 hitboxes (skipping caster unless SPELL_34, skipping all for SPELL_68,
// skipping species 0x1b), and max range (dist/2 > spellRange + 32).
using Pe32Type35TerrainHitFn =
    std::function<bool(std::int32_t tx, std::int32_t ty, std::int32_t tz)>;

Pe32ProjectileStepResult pe32SweepLinearProjectileSegment(
    Pe32IntVec3 startSub,
    Pe32IntVec3 targetSub,
    std::int32_t maxSteps,
    std::int32_t spellId,
    std::int32_t casterId,
    std::int32_t spellSubRange,
    std::int32_t initialDist,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles,
    std::int32_t mapDepthTiles,
    const Pe32VoxelSolidProbe& isVoxelBlocked,
    const Pe32ProjectileTarget* targets,
    std::size_t targetCount,
    std::int32_t effectType = 0,
    const Pe32Type35TerrainHitFn& onType35TerrainHit = {});

// Exact 0x00488BD0 Spell::StepVerticalDrop (GAP-1K-10):
// Steps a falling effect downward by `steps` fine-Z units (1 fineZ per step),
// gathering up to 27 neighbor creatures (0x5e1780, skipping casterId),
// checking quarter-Z terrain solidity (0x4e10e0) and tile wall flag 0x40,
// signaling destination cell effect-chain relink unless cellFlags & 0x40,
// and continuing past creature hits when mode == 3 (0x00489008).
struct Pe32VerticalDropCellInfo {
    std::uint16_t tileId = 0u;
    std::uint16_t occupant = 0xffffu;
    std::uint8_t flags0b = 0u; // bit 0x40 blocks chain relink and stops fall
};

struct Pe32VerticalDropResult {
    // 0 = creature hit (or mode==3 hit), 1 = solid terrain / Z<0, 2 = still falling
    std::int32_t returnCode = 2;
    Pe32IntVec3 finalSubPos{};
    std::int32_t hitCreatureId = -1;
    std::vector<std::int32_t> hitCreatures;
    bool relinkedCell = false;
    bool skippedRelinkOnWall40 = false;
};

using Pe32VerticalDropCellProbe =
    std::function<Pe32VerticalDropCellInfo(std::int32_t tx, std::int32_t ty, std::int32_t tz)>;

Pe32VerticalDropResult pe32StepVerticalDrop(
    Pe32IntVec3 startSub,
    std::int32_t steps,
    std::int32_t mode,
    std::int32_t casterId,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles,
    std::int32_t mapDepthTiles,
    const Pe32VerticalDropCellProbe& probeCell,
    const Pe32VoxelSolidProbe& isVoxelSolid,
    const Pe32ProjectileTarget* targets,
    std::size_t targetCount);

// ===========================================================================
// PE32 Effect::TraceSkyDropImpact (0x0048A270, EffectType 21 / 0x15, GAP-512B-36)
// ===========================================================================
struct Pe32SkyDropCellInfo {
    std::uint16_t tileId = 0u;
    std::uint16_t occupant = 0xffffu; // 0xffff == empty; else 0-based creature slot
};

struct Pe32SkyDropResult {
    bool valid = false;             // false -> abort Effect::Init (0x0048a52b OOB)
    std::int32_t state = 3;         // 1 == terrain/end-Z impact, 3 == creature hitbox hit
    std::int32_t impactFineZ = 0;   // latched [esi+0x40] (0x20 on target end-Z arrival)
    std::int32_t resetStartFineZ = 0; // [esi+0x34] reset to mapDepth*16 - 1 on return 1
    std::int32_t hitCreatureSlot = -1; // [esi+0x48] (-1 if terrain/end-Z, else creature slot)
    bool hitTerrainVoxel = false;
    bool reachedTargetEndZ = false;
    std::uint32_t zLayerRefreshes = 0u; // G02 (0x0048a33e) layer-change refresh count
};

using Pe32SkyDropCellProbe =
    std::function<Pe32SkyDropCellInfo(std::int32_t tx, std::int32_t ty, std::int32_t tz)>;
using Pe32SkyDropVoxelProbe =
    std::function<bool(std::uint16_t tileId, std::int32_t vx, std::int32_t vy, std::int32_t vz)>;
using Pe32SkyDropCreatureLookup =
    std::function<std::optional<Pe32ProjectileTarget>(std::int32_t creatureSlot)>;

// Exact Chaos.exe 0x0048A270 Effect::TraceSkyDropImpact:
//  - G01 (0x0048a2f6..0x0048a32a): OOB column/Z returns valid=false (0)
//  - G02 (0x0048a33e): refreshes cell/tileDef only when fineZ>>4 changes Z layer
//  - G03 (0x0048a398): fineZ == targetSub.z latches impactFineZ=0x20, hitCreatureSlot=-1, state=1
//  - G04 (0x0048a3d0): 8x8x4 voxel probe (0x4e10e0) on vz change latches impactFineZ=fineZ, state=1
//  - G05 (0x0048a455): 27-neighbor scan skips nz < 0 || nz >= mapDepth
//  - G06 (0x0048a4a1): excludes occupant == casterSlot
//  - G07 (0x0048a4e9): 3D creature hitbox hit (0x4e1200) latches impactFineZ & creatureSlot and returns 1
//  - G08 (0x0048a4fa): continues descending while state == 3; resets startZ = mapDepth*16 - 1 on return 1
Pe32SkyDropResult pe32TraceSkyDropImpact(
    Pe32IntVec3 targetSub,
    std::int32_t casterSlot,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles,
    std::int32_t mapDepthTiles,
    const Pe32SkyDropCellProbe& getCell,
    const Pe32SkyDropVoxelProbe& isVoxelSolid,
    const Pe32SkyDropCreatureLookup& getCreature,
    std::optional<Pe32IntVec3> neighborAnchorCell = std::nullopt,
    bool strictPe32CenterCellOnly = false);

} // namespace mnm::game
