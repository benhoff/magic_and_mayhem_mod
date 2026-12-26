#pragma once

#include "pe32_spatial_types.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>

namespace mnm::game {

// ---------------------------------------------------------------------------
// AoE Splash Blast Radius & Toroidal Knockback (0x0048e6a0..0x0048e860)
// ---------------------------------------------------------------------------

struct Pe32SplashKnockbackResult {
    bool affected = false;
    std::int32_t distTiles = 0;
    std::int32_t knockbackDx = 0;
    std::int32_t knockbackDy = 0;
};

// Exact 0x0048e744..0x0048e860 tile-range filter + toroidal signed unit knockback * pushTiles.
Pe32SplashKnockbackResult pe32EvaluateSplashKnockback(Pe32IntVec3 blastTile,
                                                      Pe32IntVec3 targetTile,
                                                      std::int32_t radiusTiles,
                                                      std::int32_t pushTiles,
                                                      std::int32_t mapWidthTiles,
                                                      std::int32_t mapHeightTiles);

// ---------------------------------------------------------------------------
// Ranged Creature 3D Kiting / Back-Away Selection (0x0050b650, 0x004eac10, 0x004eacc0)
// ---------------------------------------------------------------------------

// Exact 27-entry 3D retreat/kiting neighbor offset table at 0x005e50a0:
// [0] = (0,0,0), [1..8] = dz=0 ring, [9..17] = dz=+1 layer, [18..26] = dz=-1 layer.
extern const std::array<Pe32IntVec3, 27> kPe32RetreatOffsets27;

inline constexpr std::int32_t kPe32RangedKiteEnemyScanMaxDist = 20; // 0x14 at 0x0050b7e7 / 0x0050b937

// Exact 0x004eac10 3D toroidal tile distance: 2*max(|dx|,|dy|,|dz|) + mid + min.
std::int32_t pe32CreatureDistance3D(Pe32IntVec3 a,
                                    Pe32IntVec3 b,
                                    std::int32_t mapWidthTiles,
                                    std::int32_t mapHeightTiles);

// Exact 0x004eacc0 8-way facing direction [0..7] from toroidal (dx, dy) via atan2(dx, -dy).
std::uint32_t pe32DirectionFromDelta(std::int32_t dx, std::int32_t dy);

// Exact 0x0050b9ca..0x0050ba3d kiting gain score:
// ((candMinEnemyDist - curMinEnemyDist) * 10) / stepCost, where stepCost is 2 (1-axis),
// 3 (2-axis), or 4 (3-axis), truncated toward zero.
std::int32_t pe32RangedKiteStepScore(std::int32_t candMinEnemyDist,
                                     std::int32_t curMinEnemyDist,
                                     Pe32IntVec3 offset);

struct Pe32RangedKiteInput {
    Pe32IntVec3 selfTile{};
    Pe32IntVec3 targetTile{};
    Pe32IntVec3 targetAimSub{};
    std::int32_t selfAimXY = 0;                   // CreatureType+0x198
    std::int32_t selfAimZ = 0;                    // CreatureType+0x19c
    std::array<Pe32IntVec3, 8> muzzleOffsets{};   // CreatureType+0x520 (8 facings)
    std::int32_t fireRangeTiles = 0;              // CreatureType+0x34 (FireRange)
    std::uint32_t rangedSpellId = 0;              // Creature+0x570
    std::int32_t mapWidthTiles = 0;
    std::int32_t mapHeightTiles = 0;
    std::int32_t mapDepthTiles = 0;
};

struct Pe32RangedKiteResult {
    bool found = false;
    Pe32IntVec3 destination{};
    std::int32_t offsetIndex = -1; // 1..26 into kPe32RetreatOffsets27 when found
    std::int32_t currentMinEnemyDist = kPe32RangedKiteEnemyScanMaxDist;
    std::int32_t bestMinEnemyDist = kPe32RangedKiteEnemyScanMaxDist;
    std::int32_t bestScore = 0;
};

using Pe32KiteStepAllowedFn = std::function<bool(Pe32IntVec3 candTile)>;
using Pe32KiteClearShotFn = std::function<bool(Pe32IntVec3 candTile,
                                               Pe32IntVec3 muzzleSub,
                                               std::uint32_t facingDir,
                                               bool ballisticBranch)>;

// Exact 0x0050b650 ranged creature 3D kiting step selector.
Pe32RangedKiteResult pe32SelectRangedKiteStep(const Pe32RangedKiteInput& input,
                                              const Pe32IntVec3* visibleHostileTiles,
                                              std::size_t visibleHostileCount,
                                              const Pe32KiteStepAllowedFn& canStepTo,
                                              const Pe32KiteClearShotFn& hasClearShot);

// ---------------------------------------------------------------------------
// Cone + 3D DDA Wind / Vortex Pushback Query (0x004f6390, 0x00492f73..0x00492fb1)
// ---------------------------------------------------------------------------

// Exact Tornado full-vortex pushback tables at 0x005dfe58 (source offset) and 0x005dfe98 (push dir).
extern const std::array<Pe32IntVec3, 8> kPe32TornadoSrcOffsets8;
extern const std::array<Pe32IntVec3, 8> kPe32TornadoPushDirs8;

struct Pe32ConePushbackInput {
    Pe32IntVec3 srcTile{};
    Pe32IntVec3 dirTiles{};          // Cone axis in tile deltas (scaled *32 XY, *16 Z)
    std::int32_t maxRangeTiles = 0;
    std::int32_t footprintWidth = 1; // Creature XY tile width (1 or 2)
    std::int32_t footprintHeight = 1;// Creature Z tile height
    Pe32IntVec3 targetTile{};
    std::int32_t mapWidthTiles = 0;
    std::int32_t mapHeightTiles = 0;
    std::int32_t mapDepthTiles = 0;
    std::int32_t minLayerZ = 0;      // DAT_006e1fa0
    bool specialState = false;       // Exact 0x0051f485/0x0051f48e: block723 != 0 || behavior == 14
};

// Exact Chaos.exe 0x0051f485..0x0051f494 (512B-1K #40 G6):
// propagate special_state = (actor.block723 != 0 || actor.behavior == 14) into chained probes.
inline constexpr bool pe32ConePushbackSpecialState(std::uint32_t block723,
                                                   std::uint32_t behavior) noexcept {
    return block723 != 0u || behavior == 14u;
}

struct Pe32ConePushbackResult {
    bool found = false;
    Pe32IntVec3 destination{};
};

// Exact 0x004f6390 wall predicate: tile kind != 0 && !(flags & 0x80) && classification_94 == 0x10.
using Pe32WallTileProbe = std::function<bool(std::int32_t tx, std::int32_t ty, std::int32_t tz)>;
// Exact 0x004f3990 creature step-move acceptance from targetTile to candTile.
using Pe32PushMoveAllowedFn = std::function<bool(Pe32IntVec3 candTile)>;

// Exact 0x00492f73..0x00492fb1 Tornado full-vortex pushback parameter builder.
Pe32ConePushbackInput pe32MakeTornadoPushbackInput(Pe32IntVec3 vortexTile,
                                                   Pe32IntVec3 victimTile,
                                                   std::int32_t footprintWidth,
                                                   std::int32_t footprintHeight,
                                                   std::int32_t mapWidthTiles,
                                                   std::int32_t mapHeightTiles,
                                                   std::int32_t mapDepthTiles,
                                                   std::int32_t minLayerZ = 0);

// Exact 0x004f6390 60-degree forward cone + 3D toroidal DDA LOS + 1-step-past pushback tile finder.
Pe32ConePushbackResult pe32FindConePushbackTile(const Pe32ConePushbackInput& input,
                                                const Pe32WallTileProbe& isWallTile,
                                                const Pe32PushMoveAllowedFn& canMoveTo);

// ---------------------------------------------------------------------------
// 3D Voxel-Surface Normal & Projectile Ricochet Reflection (0x004f6ae0, 0x0048ee40)
// ---------------------------------------------------------------------------

// Exact 0x004f6940 sub-tile solid probe (in sub-tile units: x in [0, w*32), y in [0, h*32), z in [0, d*16)).
using Pe32SubVoxelSolidProbe = std::function<bool(std::int32_t subX, std::int32_t subY, std::int32_t subZ)>;

struct Pe32RicochetReflectionResult {
    bool reflected = false;
    float vx = 0.0f;
    float vy = 0.0f;
    float vz = 0.0f;
    std::int32_t surfaceNeighborCount = 0;
    bool zeroNormalDegenerate = false; // True when count >= 2 and summed normal nLenSq == 0 (0x004f7508 div-by-zero)
};

// Exact 0x004f6ae0 3D voxel-boundary walk + 3x3x3 exposed-neighbor surface normal estimation.
Pe32RicochetReflectionResult pe32ReflectVelocityOnVoxels(Pe32IntVec3 hitSub,
                                                         float restitution,
                                                         float vx,
                                                         float vy,
                                                         float vz,
                                                         std::int32_t mapWidthTiles,
                                                         std::int32_t mapHeightTiles,
                                                         std::int32_t mapDepthTiles,
                                                         const Pe32SubVoxelSolidProbe& isSubSolid,
                                                         std::int32_t minSubZ = 0);

struct Pe32RicochetTrajectoryResult {
    bool reflected = false;
    Pe32IntVec3 nextStartSub{};
    Pe32IntVec3 nextTargetSub{};
    float reflectedVx = 0.0f;
    float reflectedVy = 0.0f;
    float reflectedVz = 0.0f;
    std::int32_t surfaceNeighborCount = 0;
};

// Exact 0x0048ee40 projectile ricochet trajectory rebuilder.
// strictPe32ZeroNormalNan (RBF-19): when false (native default), antiparallel
// surface tangents (count >= 2, nLenSq == 0) cleanly reverse velocity -(r * v);
// when true, reproduces Chaos.exe 0x004f7508 -> 0x0059bee0 (_ftol(NaN) == 0),
// targeting {0, 0, 0}.
Pe32RicochetTrajectoryResult pe32ComputeRicochetTrajectory(Pe32IntVec3 prevOpenSub,
                                                           Pe32IntVec3 hitSub,
                                                           Pe32IntVec3 segmentOriginSub,
                                                           Pe32IntVec3 segmentTargetSub,
                                                           std::int32_t mapWidthTiles,
                                                           std::int32_t mapHeightTiles,
                                                           std::int32_t mapDepthTiles,
                                                           const Pe32SubVoxelSolidProbe& isSubSolid,
                                                           float restitution = 1.0f,
                                                           std::int32_t minSubZ = 0,
                                                           bool strictPe32ZeroNormalNan = false);

} // namespace mnm::game
