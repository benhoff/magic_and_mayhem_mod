#pragma once

#include <array>
#include <cstdint>
#include <functional>

namespace mnm::game {

// Exact static PE32 3D line-of-sight raymarching, 8x8x4 terrain voxel collision,
// 16x16 creature hitbox testing, linear/vertical-drop/parabolic ballistic projectiles,
// and AoE splash radius + knockback recovered from No-CD Chaos.exe (40209ca7).
//
// Reference: research/runtime/pe32-los-projectile-physics.md
// Verifier:  tools/verify-pe32-los-projectile-physics.py
//
// Scope: pure-native C++17 static formula library with zero Qt, Wine, or PE32
// hook dependencies. Live runtime equivalence claims remain separate gates.

inline constexpr float kPe32BallisticGravity = 0.968999981880188f; // 0x005e15f0 (0x3f781062)
inline constexpr float kPe32BallisticPitchScale = 2.5464789867401123f; // 0x005c6264 = 8/pi (0x4022f983)
inline constexpr std::int32_t kPe32MagicMistLosPenalty = 100; // [SPELL_77] Data1 (0x006becc6)

struct Pe32IntVec3 {
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t z = 0;

    bool operator==(const Pe32IntVec3& o) const { return x == o.x && y == o.y && z == o.z; }
    bool operator!=(const Pe32IntVec3& o) const { return !(*this == o); }
};

// Exact 27-entry 3D neighbor search offset table at 0x005e1780 (used by 0x004883f0 & 0x00488bd0).
extern const std::array<Pe32IntVec3, 27> kPe32NeighborOffsets27;

// ---------------------------------------------------------------------------
// 1. 3D Toroidal Bresenham / DDA Ray Stepper (0x004df260, 0x004df3a0, 0x004df500)
// ---------------------------------------------------------------------------

struct Pe32Ray3D {
    std::int32_t diagX = 0;
    std::int32_t diagY = 0;
    std::int32_t straightX = 0;
    std::int32_t straightY = 0;
    std::int32_t xyErr = 0;
    std::int32_t xyAdd = 0;
    std::int32_t xySub = 0;

    std::int32_t zStraight = 0;
    std::int32_t zDiag = 0;
    bool xyOnStraight = true;
    std::int32_t zErr = 0;
    std::int32_t zAdd = 0;
    std::int32_t zSub = 0;

    static Pe32Ray3D init(std::int32_t x1,
                          std::int32_t y1,
                          std::int32_t z1,
                          std::int32_t x2,
                          std::int32_t y2,
                          std::int32_t z2,
                          std::int32_t mapWidthTiles,
                          std::int32_t mapHeightTiles,
                          std::int32_t scale,
                          std::int32_t* outDist = nullptr);

    // Exact 0x004df500 step: updates (x, y, z) and adds +1 (Z), +2 (cardinal XY), +3 (diagonal XY).
    void step(std::int32_t& x,
              std::int32_t& y,
              std::int32_t& z,
              std::int32_t& dist);
};

// ---------------------------------------------------------------------------
// 2. 3D Toroidal Tile & Sub-Tile Range Checks (0x004e1380, 0x004e1400)
// ---------------------------------------------------------------------------

std::int32_t pe32TorusSignedDelta(std::int32_t a, std::int32_t b, std::int32_t span);

struct Pe32TileRangeResult {
    bool withinRange = false;
    std::int32_t distTiles = 0;
};

// Exact 0x004e1380: distSqTiles = ((dx<<5)^2 + (dy<<5)^2 + (dz<<4)^2) >> 10 <= rangeTiles^2.
Pe32TileRangeResult pe32CheckTileRange3D(Pe32IntVec3 a,
                                         Pe32IntVec3 b,
                                         std::int32_t rangeTiles,
                                         std::int32_t mapWidthTiles,
                                         std::int32_t mapHeightTiles);

// Exact 0x004e1400: trunc(sqrt(dx^2 + dy^2 + dz^2)) < maxSubRange (strict <).
bool pe32IsWithinSubTileRange3D(Pe32IntVec3 subA,
                                Pe32IntVec3 subB,
                                std::int32_t maxSubRange,
                                std::int32_t mapWidthTiles,
                                std::int32_t mapHeightTiles);

// ---------------------------------------------------------------------------
// 3. 8x8x4 Terrain Voxel Mask (0x004e10e0) & 3D LOS Raymarcher (0x004e14a0)
// ---------------------------------------------------------------------------

using Pe32VoxelMask32 = std::array<std::uint8_t, 32>;

// Exact 0x004e10e0 TerrainBlock::IsVoxelSolid(vx, vy, vz).
bool pe32IsTerrainVoxelSolid(const Pe32VoxelMask32& mask,
                             std::int32_t vx,
                             std::int32_t vy,
                             std::int32_t vz);

// Exact 0x004e14a0 quarter-sub-tile 3D LOS raymarcher with Magic Mist penalty (0x006becc6).
using Pe32VoxelSolidProbe = std::function<bool(std::int32_t tx,
                                               std::int32_t ty,
                                               std::int32_t tz,
                                               std::int32_t vx,
                                               std::int32_t vy,
                                               std::int32_t vz)>;
using Pe32MistProbe = std::function<bool(std::int32_t tx, std::int32_t ty, std::int32_t tz)>;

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
// 4. Creature 3D Hitbox (0x004e1200, 0x004e1260)
// ---------------------------------------------------------------------------

struct Pe32CreatureHitbox {
    std::array<std::uint16_t, 16> rows{};
    std::int32_t heightTiles = 1;

    static Pe32CreatureHitbox init(std::int32_t heightTiles, bool isBig);

    // Exact 0x004e1200 Hitbox::Contains(dx, dy, dz) in sub-tile units.
    bool contains(std::int32_t dx, std::int32_t dy, std::int32_t dz) const;
};

// ---------------------------------------------------------------------------
// 5. Linear, Vertical-Drop & Parabolic Ballistic Projectiles (0x004883f0..0x004891f4)
// ---------------------------------------------------------------------------

enum class Pe32ProjectileOutcome : std::uint8_t {
    HitCreature = 0, // 0x00488b82
    HitTerrain = 1,  // 0x00488b70
    OutOfZBounds = 2, // 0x00488bb5
    InFlight = 3,    // 0x00488b91
    RangeExceeded = 4, // 0x00488ba3
};

struct Pe32BallisticArcStep {
    Pe32IntVec3 nextSubPos{};
    std::int32_t pitchFrame = 2; // 0..4 (0=steep up, 2=level, 4=steep down)
    bool outOfZBounds = false;
};

struct Pe32BallisticLaunchSolution {
    bool clear = false;
    float vx = 0.0f;
    float vy = 0.0f;
    float vz = 0.0f;
    std::int32_t apexHeight = -1;
};

// Exact Chaos.exe 0x0057b710 / 0x00491b30 PE32 effect type & ballistic classification
// for creature ranged projectiles (SPELL_93..100).
//   93 Arrow        -> 4 (DIRECTTHROW, ballistic, default speed 28, range 11)
//   94 Stone        -> 5 (INDIRECTTHROW, ballistic, default speed 16, range 6)
//   95 Spear        -> 4 (DIRECTTHROW, ballistic, default speed 28, range 7)
//   96 Quill        -> 5 (INDIRECTTHROW, ballistic, default speed 28, range 6)
//   97 HypnoticGaze -> 34 (0x22, linear, default speed 28, range 6)
//   98 Magic Arrow  -> 4 (DIRECTTHROW, ballistic, default speed 28, range 11)
//   99 Fire Attack  -> 2 (EXPLODINGMISSILE, linear, default speed 28, range 16)
//  100 BoltLightng  -> 46 (0x2e, linear, default speed 28, range 20)
constexpr std::uint32_t pe32CreatureProjectileEffectType(std::uint32_t spellId) noexcept {
    switch (spellId) {
    case 93u:
    case 95u:
    case 98u:
        return 4u; // DIRECTTHROW
    case 94u:
    case 96u:
        return 5u; // INDIRECTTHROW
    case 97u:
        return 34u; // 0x22
    case 99u:
        return 2u; // EXPLODINGMISSILE
    case 100u:
        return 46u; // 0x2e
    default:
        return 3u; // BOUNCINGMISSILE fallback
    }
}

constexpr bool pe32IsBallisticCreatureSpell(std::uint32_t spellId) noexcept {
    const std::uint32_t et = pe32CreatureProjectileEffectType(spellId);
    return et == 4u || et == 5u;
}

constexpr std::int32_t pe32DefaultCreatureProjectileRangeTiles(std::uint32_t spellId) noexcept {
    switch (spellId) {
    case 93u: return 11;
    case 94u: return 6;
    case 95u: return 7;
    case 96u: return 6;
    case 97u: return 6;
    case 98u: return 11;
    case 99u: return 16;
    case 100u: return 20;
    default: return 12;
    }
}

// Exact 0x004e1db0 / 0x004e2e70 / 0x004e33a0 parabolic throw-arc velocity solver.
// Searches for the lowest unblocked midpoint height h in [0, mapDepthTiles*16)
// reachable at launch speed < `speed` under `gravity`, returning (vx, vy, vz).
// When no clear arc is reachable, falls back to the best blocked arc or 45-degree
// max-range launch with `clear = false` (matching 0x004e2b91..0x004e2e60).
Pe32BallisticLaunchSolution pe32SolveBallisticThrowVelocity(
    Pe32IntVec3 startSub,
    Pe32IntVec3 targetSub,
    std::int32_t speed,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles,
    std::int32_t mapDepthTiles,
    const Pe32VoxelSolidProbe& isVoxelBlocked = {},
    bool fineCheck = true,
    float gravity = kPe32BallisticGravity);

// Exact 0x00489080..0x004891b3 parabolic position & 5-frame pitch angle computation.
Pe32BallisticArcStep pe32EvalBallisticArcStep(Pe32IntVec3 originSub,
                                              float vx,
                                              float vy,
                                              float vz,
                                              std::int32_t flightTick,
                                              std::int32_t mapDepthTiles,
                                              float gravity = kPe32BallisticGravity,
                                              float pitchScale = kPe32BallisticPitchScale);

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
// creature 16x16 hitboxes (skipping caster unless SPELL_34, skipping all for SPELL_68,
// skipping species 0x1b), and max range (dist/2 > spellRange + 32).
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
    std::size_t targetCount);

// ---------------------------------------------------------------------------
// 6. AoE Splash Blast Radius & Toroidal Knockback (0x0048e6a0..0x0048e860)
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

} // namespace mnm::game
