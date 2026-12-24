#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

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

// Exact Chaos.exe 0x0057b710 / 0x00491b30 / 0x00503456 PE32 effect type & ballistic classification
// for creature & weapon ranged projectiles (SPELL_93..102).
//   93 Arrow        -> 4 (DIRECTTHROW, ballistic, default speed 28, range 11)
//   94 Stone        -> 5 (INDIRECTTHROW, ballistic, default speed 16, range 6)
//   95 Spear        -> 4 (DIRECTTHROW, ballistic, default speed 28, range 7)
//   96 Quill        -> 5 (INDIRECTTHROW, ballistic, default speed 28, range 6)
//   97 HypnoticGaze -> 34 (0x22, instant beam, default speed 28, range 6)
//   98 Magic Arrow  -> 4 (DIRECTTHROW, ballistic, default speed 28, range 11; Scythian Bow)
//   99 Fire Attack  -> 2 (EXPLODINGMISSILE, linear, default speed 28, range 16; Dragon)
//  100 BoltLightng  -> 46 (0x2e, unimplemented default:ret in 0x0048b0f0, range 20)
//  101 Law Beam     -> 34 (0x22, instant paralysis ray, range 20; Champion of Law)
//  102 Chaos Plague -> 5 (INDIRECTTHROW, ballistic pestilence bolt, range 20; Champion of Chaos)
constexpr std::uint32_t pe32CreatureProjectileEffectType(std::uint32_t spellId) noexcept {
    switch (spellId) {
    case 93u:
    case 95u:
    case 98u:
        return 4u; // DIRECTTHROW
    case 94u:
    case 96u:
    case 102u:
        return 5u; // INDIRECTTHROW
    case 97u:
    case 101u:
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
    case 101u: return 20;
    case 102u: return 20;
    default: return 12;
    }
}

// Exact 0x004e327f..0x004e3380 moving-caster velocity lead (GAP-1K-15, #35 G08):
// When casterAction == 2 (moving), adds ((motionSpeed * 4) / (72 * dist)) * (nextWp - pos)
// to launch velocity (vx, vy, vz).
struct Pe32MovingCasterLeadInput {
    std::int32_t casterAction = 0; // 2 == moving
    std::int32_t motionSpeed = 0;  // [esi+0xb63]
    Pe32IntVec3 casterTile{};      // [esi+0x08/+0x0c/+0x10]
    Pe32IntVec3 nextWaypoint{};    // [esi+0x97f + idx*0x1c]
    std::int32_t mapWidthTiles = 0;
    std::int32_t mapHeightTiles = 0;
};

bool pe32ApplyMovingCasterVelocityLead(float& vx,
                                       float& vy,
                                       float& vz,
                                       const Pe32MovingCasterLeadInput& lead) noexcept;

// Exact Chaos.exe 0x004e2642..0x004e289f creature obstacle probe inside 0x004e1db0.
// Called for each (cx, cy, zCell) column cell along the 2D XY line before terrain checks;
// invokes blockSpan(zStartPx, zHeightPx) for any blocking non-source, non-target occupant.
using Pe32BallisticCreatureProbe = std::function<void(
    std::int32_t cx,
    std::int32_t cy,
    std::int32_t zCell,
    std::int32_t cellGx,
    std::int32_t cellGy,
    bool fineCheck,
    const std::function<void(std::int32_t zStartPx, std::int32_t zHeightPx)>& blockSpan)>;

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
    float gravity = kPe32BallisticGravity,
    const Pe32MovingCasterLeadInput* movingLead = nullptr,
    const Pe32BallisticCreatureProbe& isCreatureBlocking = {});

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

// ---------------------------------------------------------------------------
// 7. Ranged Creature 3D Kiting / Back-Away Selection (0x0050b650, 0x004eac10, 0x004eacc0)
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

// Exact 0x0050b650 ranged creature 3D kiting step selector:
// Scans all 27 offsets in kPe32RetreatOffsets27 (0x005e50a0), skips out-of-bounds Z
// (cand.z <= 0 || cand.z >= mapDepthTiles), filters candidate steps via `canStepTo`
// (0x00514360 + cell flags & 0x30 == 0), measures minimum 0x004eac10 distance across
// all visible hostiles within distance <= 20, scores gain / (2|3|4), and verifies
// ranged range (0x004e1400 for spells 93..96) + clear shot from the candidate muzzle.
Pe32RangedKiteResult pe32SelectRangedKiteStep(const Pe32RangedKiteInput& input,
                                              const Pe32IntVec3* visibleHostileTiles,
                                              std::size_t visibleHostileCount,
                                              const Pe32KiteStepAllowedFn& canStepTo,
                                              const Pe32KiteClearShotFn& hasClearShot);

// ---------------------------------------------------------------------------
// 8. Cone + 3D DDA Wind / Vortex Pushback Query (0x004f6390, 0x00492f73..0x00492fb1)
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

// Exact 0x00492f73..0x00492fb1 Tornado full-vortex pushback parameter builder:
// computes 8-way direction from vortex->victim via 0x004eacc0, sets srcTile = victim + 0x5dfe58[dir],
// dirTiles = 0x5dfe98[dir], and maxRangeTiles = 300 (0x12c).
Pe32ConePushbackInput pe32MakeTornadoPushbackInput(Pe32IntVec3 vortexTile,
                                                   Pe32IntVec3 victimTile,
                                                   std::int32_t footprintWidth,
                                                   std::int32_t footprintHeight,
                                                   std::int32_t mapWidthTiles,
                                                   std::int32_t mapHeightTiles,
                                                   std::int32_t mapDepthTiles,
                                                   std::int32_t minLayerZ = 0);

// Exact 0x004f6390 60-degree forward cone + 3D toroidal DDA LOS + 1-step-past pushback
// tile finder (probing candidate at z, z-1, z+1 via `canMoveTo`).
Pe32ConePushbackResult pe32FindConePushbackTile(const Pe32ConePushbackInput& input,
                                                const Pe32WallTileProbe& isWallTile,
                                                const Pe32PushMoveAllowedFn& canMoveTo);

// ---------------------------------------------------------------------------
// 9. 3D Voxel-Surface Normal & Projectile Ricochet Reflection (0x004f6ae0, 0x0048ee40)
// ---------------------------------------------------------------------------

// Exact 0x004f6940 sub-tile solid probe (in sub-tile units: x in [0, w*32), y in [0, h*32), z in [0, d*16)).
using Pe32SubVoxelSolidProbe = std::function<bool(std::int32_t subX, std::int32_t subY, std::int32_t subZ)>;

struct Pe32RicochetReflectionResult {
    bool reflected = false;
    float vx = 0.0f;
    float vy = 0.0f;
    float vz = 0.0f;
    std::int32_t surfaceNeighborCount = 0;
};

// Exact 0x004f6ae0 3D voxel-boundary walk + 3x3x3 exposed-neighbor surface normal estimation
// and velocity reflection with restitution `restitution`.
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

// Exact 0x0048ee40 projectile ricochet trajectory rebuilder:
// computes incoming displacement (targetSub - originSub), reflects via 0x004f6ae0 with
// restitution (1.0f in Chaos.exe), clamps vertical scale `t` to [0, mapDepthTiles*16 - 1],
// and returns the new reflected segment (nextStartSub -> nextTargetSub).
Pe32RicochetTrajectoryResult pe32ComputeRicochetTrajectory(Pe32IntVec3 prevOpenSub,
                                                           Pe32IntVec3 hitSub,
                                                           Pe32IntVec3 segmentOriginSub,
                                                           Pe32IntVec3 segmentTargetSub,
                                                           std::int32_t mapWidthTiles,
                                                           std::int32_t mapHeightTiles,
                                                           std::int32_t mapDepthTiles,
                                                           const Pe32SubVoxelSolidProbe& isSubSolid,
                                                           float restitution = 1.0f,
                                                           std::int32_t minSubZ = 0);

// ===========================================================================
// 10. PE32 3D Terrain-Attenuated Blast/Spell Wave Propagation
//     (0x0049F6E0, 0x0049F7E0, 0x0049FF00, 0x0049FFA0, 0x004A08F0, 0x004A0BD0)
// ===========================================================================
inline constexpr std::int32_t kPe32BlastGridDim = 19;                       // [-9..+9]
inline constexpr std::int32_t kPe32BlastGridCenter = 9;
inline constexpr std::size_t kPe32BlastGridCells = 19u * 19u * 19u;         // 6859 (0x1ACB)
inline constexpr std::uint32_t kPe32BlastIndestructibleResistance = 0xffu;

// Exact 0x00634750 3-axis voxel block opacity percentages [0..100] computed by
// 0x004A08F0..0x004A0B8F from TerrainValidityRecord::unknown_00 (32-byte 8x8x4 mask).
struct Pe32BlastTerrainAtten {
    std::int32_t attenY = 0; // [+0]: Y-axis travel opacity
    std::int32_t attenX = 0; // [+4]: X-axis travel opacity
    std::int32_t attenZ = 0; // [+8]: Z-axis travel opacity
};

Pe32BlastTerrainAtten pe32ComputeBlastTerrainAtten(const std::byte* voxelMask32) noexcept;

struct Pe32BlastCellInfo {
    bool blockedFlag0x40 = false; // map cell flags & 0x4000 (byte [+0xb] & 0x40)
    Pe32BlastTerrainAtten atten{};
    std::uint32_t blastResistance = kPe32BlastIndestructibleResistance; // TTD +0x9C (0xFF = indestructible)
    std::uint32_t destroyedTileId = 0u;                                 // TTD +0xA4 (optional breach target)
};

// Query world tile (wx in [0, mapW), wy in [0, mapH), wz in [0, mapD)).
using Pe32BlastCellQuery =
    std::function<Pe32BlastCellInfo(std::int32_t wx, std::int32_t wy, std::int32_t wz)>;

// Exact 0x0049FF00 single-axis attenuation (axis: 0=Y, 1=X, 2=Z).
std::int32_t pe32BlastAttenuateAxis(std::int32_t axis,
                                    std::int32_t power,
                                    const Pe32BlastTerrainAtten& atten,
                                    std::uint32_t blastResistance,
                                    bool ignoreResistance) noexcept;

// Exact 0x0049FFA0 2D XY diagonal split-path attenuation at local Z.
std::int32_t pe32BlastAttenuateDiagonalXY(std::int32_t fromLocalX,
                                          std::int32_t fromLocalY,
                                          std::int32_t toLocalX,
                                          std::int32_t toLocalY,
                                          std::int32_t localZ,
                                          std::int32_t power,
                                          Pe32IntVec3 blastCenter,
                                          std::int32_t mapWidthTiles,
                                          std::int32_t mapHeightTiles,
                                          std::int32_t mapDepthTiles,
                                          bool ignoreResistance,
                                          const Pe32BlastCellQuery& queryCell);

// Exact 0x0049F7E0 single-step 3D blast wave attenuation from local cell `fromLocal`
// to `toLocal` (in [0..18]^3 centered at (9,9,9)).
std::int32_t pe32BlastWaveStep(Pe32IntVec3 fromLocal,
                               Pe32IntVec3 toLocal,
                               std::int32_t inPower,
                               Pe32IntVec3 blastCenter,
                               std::int32_t falloffPerTile,
                               bool ignoreResistance,
                               std::int32_t mapWidthTiles,
                               std::int32_t mapHeightTiles,
                               std::int32_t mapDepthTiles,
                               const Pe32BlastCellQuery& queryCell);

struct Pe32BlastWaveGrid {
    Pe32IntVec3 center{};
    std::array<std::int32_t, kPe32BlastGridCells> power{};

    static constexpr std::size_t index(std::int32_t gx, std::int32_t gy, std::int32_t gz) noexcept {
        return static_cast<std::size_t>((gx * kPe32BlastGridDim + gy) * kPe32BlastGridDim + gz);
    }

    std::int32_t atLocal(std::int32_t gx, std::int32_t gy, std::int32_t gz) const noexcept {
        if (gx < 0 || gx >= kPe32BlastGridDim || gy < 0 || gy >= kPe32BlastGridDim ||
            gz < 0 || gz >= kPe32BlastGridDim)
            return 0;
        return power[index(gx, gy, gz)];
    }

    std::int32_t atOffset(std::int32_t dx, std::int32_t dy, std::int32_t dz) const noexcept {
        return atLocal(kPe32BlastGridCenter + dx,
                       kPe32BlastGridCenter + dy,
                       kPe32BlastGridCenter + dz);
    }
};

// Exact 0x004A0BD0..0x004A0CE8 + 0x0059C02F (MSVC6 qsort) sorted 19x19x19
// blast offsets (rx, ry, rz in [-9..9]) matching Chaos.exe 0x00605908 entry-for-entry.
const std::vector<Pe32IntVec3>& pe32BlastOrderMsvcOffsets();

// Exact 0x0049F6E0 full 19x19x19 3D terrain-attenuated blast wave propagation
// using the sorted DDA predecessor table matching 0x004A0BD0..0x004A0CE8.
Pe32BlastWaveGrid pe32PropagateBlastWave(Pe32IntVec3 blastCenter,
                                         std::int32_t initialPower,
                                         std::int32_t falloffPerTile,
                                         bool ignoreResistance,
                                         std::int32_t mapWidthTiles,
                                         std::int32_t mapHeightTiles,
                                         std::int32_t mapDepthTiles,
                                         const Pe32BlastCellQuery& queryCell);

// ===========================================================================
// 10b. PE32 Destructible Terrain Blast Morphing & Chain Destruction
//      (0x004A02E0 -> 0x004EB040 / 0x004EB490 / 0x004EB710)
// ===========================================================================
inline constexpr std::uint32_t kPe32BlastNoChainGroup = 0xffu;

// Relevant fields extracted from a 356-byte (0x164) Chaos.exe TTD terrain record.
struct Pe32BlastTerrainRecord {
    std::int32_t classification94 = 0;                                   // TTD +0x94 (16 = full solid)
    std::uint32_t blastResistance = kPe32BlastIndestructibleResistance;  // TTD +0x9C (0xFF = indestructible)
    std::uint32_t destroyedMorphKind = 0u;                               // TTD +0xA4 (new kind; 0 = air)
    std::uint32_t chainGroup = kPe32BlastNoChainGroup;                   // TTD +0xAC (0xFF = single-cell)
    std::uint8_t flagsB0 = 0u;                                           // TTD +0xB0 (bit 0x08 = occupied-morph ok)
};

// Decodes a 356-byte raw TTD record (e.g. TerrainValidityRecord) into Pe32BlastTerrainRecord.
Pe32BlastTerrainRecord pe32DecodeBlastTerrainRecord(const void* rawTtd356Bytes) noexcept;

struct Pe32BlastMorphCellState {
    std::uint16_t kind = 0u;
    std::uint16_t occupant = 0xffffu;
    std::uint16_t links = 0u;
    std::uint16_t flags = 0u;
};

struct Pe32BlastTerrainEdit {
    Pe32IntVec3 cell{};
    std::uint16_t oldKind = 0u;
    std::uint16_t newKind = 0u;
    std::uint16_t oldFlags = 0u;
    std::uint16_t newFlags = 0u;
    bool chainDestroyed = false;
};

using Pe32BlastMorphCellGetter =
    std::function<Pe32BlastMorphCellState(std::int32_t wx, std::int32_t wy, std::int32_t wz)>;
using Pe32BlastMorphCellSetter =
    std::function<void(std::int32_t wx, std::int32_t wy, std::int32_t wz, const Pe32BlastMorphCellState&)>;

// Exact 0x004EB710 occupied-cell morph admissibility check (0x004EB71F..0x004EB782).
bool pe32CanMorphTerrainCell(const Pe32BlastMorphCellState& cell,
                             std::uint32_t newKind,
                             const std::vector<Pe32BlastTerrainRecord>& terrain) noexcept;

// Exact 0x004EB784..0x004EB7E3 morph kind + flags update (preserving creature
// occupancy bits 0x0003 when cell.occupant != 0xFFFF).
bool pe32ApplyTerrainMorphFlags(Pe32BlastMorphCellState& cell,
                                std::uint32_t newKind,
                                const std::vector<Pe32BlastTerrainRecord>& terrain) noexcept;

// Optional 0x004EB040 effect teardown hooks (GAP-1K-09):
//  - collapseTotemColumn (0x004eb1b9): called when blasted tile is in totem
//    range [0x14d..0x16e]; returns true if an active totem pillar collapsed.
//  - onTileDestroyed (0x004eb3f6): called after morphing a tile so attached
//    totem (0x21) can collapse and attached Fire (0x0e) can be destroyed if air.
struct Pe32BlastEffectCallbacks {
    std::function<bool(std::int32_t wx, std::int32_t wy, std::int32_t wz)> collapseTotemColumn;
    std::function<void(std::int32_t wx, std::int32_t wy, std::int32_t wz, bool becameAir)> onTileDestroyed;
};

// Exact 0x004EB040 (MapCell::ApplyBlastDamage) + 0x004EB490 (10-neighbor
// chain destruction) + cascading residual-power morphing (0x004EB457..0x004EB46B)
// + totem-column collapse (0x004EB1B9) and attached effect teardown (0x004EB3F6).
std::vector<Pe32BlastTerrainEdit> pe32ApplyBlastDamageToCell(
    Pe32IntVec3 pos,
    std::int32_t blastPower,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles,
    std::int32_t mapDepthTiles,
    const std::vector<Pe32BlastTerrainRecord>& terrain,
    const Pe32BlastMorphCellGetter& getCell,
    const Pe32BlastMorphCellSetter& setCell,
    const Pe32BlastEffectCallbacks* effectCallbacks = nullptr);

// Exact 0x004A02E0 outer blast-wave mode (mode 0 = explosive, mode 1 = fire wave).
enum class Pe32BlastWaveMode : std::uint32_t {
    explosive = 0u,
    fireWave = 1u,
};

// Optional callbacks for full 0x004A02E0 (BlastWave::ApplyBlastWave) dispatch:
//  - spawnDelayedBlastCell (G03 0x004a03d2): returns true if EffectType 0x2c was
//    allocated with delay = (dist3D(|dx|,|dy|,|dz|/2) / 2) + 1; returns false on
//    effect-pool exhaustion to fall back to immediate mode-0 / mode-1 application.
//  - probeCreatureMidHeightMatch (G05/G07 0x004a0503/0x004a05f0): returns true iff
//    the cell occupant creature's mid-height cell (x, y, z + (height >> 1)) matches
//    (wx, wy, wz).
//  - damageCreature (G07 0x004a05fb): mode-0 immediate 0x00514860(power, -1, 0).
//  - drainGooeyBlob (G08 0x004a065c): mode-0 immediate EffectType 0x1a drain
//    (returns true if an active blob was drained).
//  - spawnFireEffect (G05 0x004a04a8): mode-1 non-air EffectType 0x0e spawn.
//  - igniteCreature (G05 0x004a0503): mode-1 air creature 0x0050d9f0(casterOwner).
struct Pe32BlastWaveDispatchCallbacks {
    std::function<bool(std::int32_t wx, std::int32_t wy, std::int32_t wz,
                       std::int32_t power, std::int32_t delayTicks,
                       Pe32BlastWaveMode mode)> spawnDelayedBlastCell;
    std::function<bool(std::int32_t wx, std::int32_t wy, std::int32_t wz)>
        probeCreatureMidHeightMatch;
    std::function<void(std::int32_t wx, std::int32_t wy, std::int32_t wz,
                       std::int32_t power, std::int32_t ownerId,
                       std::int32_t sourceId)> damageCreature;
    std::function<bool(std::int32_t wx, std::int32_t wy, std::int32_t wz,
                       std::int32_t power)> drainGooeyBlob;
    std::function<bool(std::int32_t wx, std::int32_t wy, std::int32_t wz,
                       std::int32_t power)> spawnFireEffect;
    std::function<void(std::int32_t wx, std::int32_t wy, std::int32_t wz,
                       std::int32_t casterOwner)> igniteCreature;
};

struct Pe32BlastWaveApplySummary {
    std::vector<Pe32BlastTerrainEdit> terrainEdits;
    std::uint32_t delayedCellsSpawned = 0u;
    std::uint32_t immediateFallbackCells = 0u;
    std::uint32_t creaturesDamaged = 0u;
    std::uint32_t gooeyBlobsDrained = 0u;
    std::uint32_t fireEffectsSpawned = 0u;
    std::uint32_t creaturesIgnited = 0u;
};

// Exact 0x004A02E0 (BlastWave::ApplyBlastWave) full dispatcher over all 6,859
// sorted radial DDA entries: delayed EffectType 0x2c allocation with pool-exhausted
// fallback to mode 0 (terrain + creature + Gooey Blob drain) or mode 1 (Fire 0x0e
// on non-air / creature ignition on air).
Pe32BlastWaveApplySummary pe32ApplyBlastWave(
    const Pe32BlastWaveGrid& wave,
    Pe32BlastWaveMode mode,
    std::int32_t casterOwner,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles,
    std::int32_t mapDepthTiles,
    const std::vector<Pe32BlastTerrainRecord>& terrain,
    const Pe32BlastMorphCellGetter& getCell,
    const Pe32BlastMorphCellSetter& setCell,
    const Pe32BlastEffectCallbacks* effectCallbacks = nullptr,
    const Pe32BlastWaveDispatchCallbacks* dispatchCallbacks = nullptr);

// Exact 0x004A02E0 outer blast-wave terrain application loop over the 6,859-entry
// sorted radial DDA table, applying 0x004EB040 to every cell with wavePower > 0.
std::vector<Pe32BlastTerrainEdit> pe32ApplyBlastWaveToTerrain(
    const Pe32BlastWaveGrid& wave,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles,
    std::int32_t mapDepthTiles,
    const std::vector<Pe32BlastTerrainRecord>& terrain,
    const Pe32BlastMorphCellGetter& getCell,
    const Pe32BlastMorphCellSetter& setCell,
    const Pe32BlastEffectCallbacks* effectCallbacks = nullptr);

// ===========================================================================
// 10c. PE32 Terrain Cell Reset (0x004EB8A0)
// ===========================================================================
struct Pe32TerrainResetResult {
    std::uint16_t oldKind = 0u;
    std::uint16_t newKind = 0u;
    std::uint16_t oldFlags = 0u;
    std::uint16_t newFlags = 0u;
    std::uint16_t oldLinks = 0u;
    std::uint16_t newLinks = 0u;
    bool unlinkedAnimated = false;
    bool morphBlockedByOccupant = false;
};

// Exact 0x004EB94A..0x004EBA21 cell reset body:
// - If TTD[kind].classification94 == 0x10, clears flags &= 0xfffc.
// - If animated bit (flags & 0x0008) is set, clears 0x0008, morphs kind -> 0
//   through 0x004EB710 (pe32ApplyTerrainMorphFlags), and signals animated unlink.
// - Otherwise directly zeroes cell.kind = 0.
// - Applies reset masks flags &= 0xfe6f, links &= 0x80fc.
// - Recomputes empty-cell links bit 0x0080 (kind==0, occupant==0xffff,
//   !(flags & 0x2000), and no effects/artifacts/objects on the cell).
Pe32TerrainResetResult pe32ResetTerrainCellState(
    Pe32BlastMorphCellState& cell,
    const std::vector<Pe32BlastTerrainRecord>& terrain,
    bool cellEmptyOfEffectsAndArtifacts) noexcept;

// ===========================================================================
// 11. PE32 Coordinate-Targeted Creature Ranged / Ballistic Fire Check
//     (0x00515350, called by Status 4 0x0050CCD0)
// ===========================================================================
struct Pe32CoordRangedFireInput {
    Pe32IntVec3 shooterFinePos{};   // [esi+0x14/+0x18/+0x1c]
    std::int32_t shooterAimXY = 0;  // [creatureDef+0x198]
    std::int32_t shooterAimZ = 0;   // [creatureDef+0x19c]
    Pe32IntVec3 muzzleOffset{};     // [creatureDef + dir*12 + 0x520/0x524/0x528]
    Pe32IntVec3 targetFinePos{};    // [esp+0x114/+0x118/+0x11c]
    std::int32_t rangeFine = 0;     // FireRange << 5
    std::uint32_t rangedSpellId = 0u; // [esi+0x570]; 93..96 (0x5d..0x60) => ballistic
    std::int32_t projectileSpeed = 28; // SpellDef[spell].Speed (0x6b13bd)
    std::int32_t mapWidthTiles = 0;
    std::int32_t mapHeightTiles = 0;
    std::int32_t mapDepthTiles = 0;
};

// Optional direct-fire 0x004E1740 callback returning PE32 ray status (0 or 5 => clear).
using Pe32DirectRayCheckFn = std::function<std::int32_t(
    Pe32IntVec3 muzzleSub, Pe32IntVec3 targetSub, std::int32_t rangeFine)>;

// Exact 0x00515350 wrapper:
// - Ballistic spells 93..96 (0x5d..0x60): checks 0x004E1400 sub-tile range,
//   then runs 0x004E1DB0 parabolic throw-arc solver.
// - All other spells: runs 0x004E1740 direct-fire ray check (accepts 0 or 5),
//   defaulting to sub-tile range + 3D voxel raycast if directRayCheck is empty.
bool pe32CanCreatureFireAtPoint(
    const Pe32CoordRangedFireInput& input,
    const Pe32VoxelSolidProbe& isVoxelSolid,
    const Pe32DirectRayCheckFn& directRayCheck = {});

// ===========================================================================
// 12. PE32 17-Slot Spiral Group-Move Destination Spreader (0x00517A50)
// ===========================================================================
// Exact 16 non-zero XY offsets decoded from Chaos.exe 0x005E53C8 & 0x005E5388:
//   1..4:   1x diag  (1,-1), (1,1), (-1,1), (-1,-1)
//   5..8:   2x card  (0,-2), (2,0), (0,2), (-2,0)
//   9..12:  2x diag  (2,-2), (2,2), (-2,2), (-2,-2)
//   13..16: 4x card  (0,-4), (4,0), (0,4), (-4,0)
inline constexpr std::array<std::pair<std::int32_t, std::int32_t>, 16>
    kPe32GroupSpreadSpiral16 = {{
        {1, -1},  {1, 1},   {-1, 1},  {-1, -1},
        {0, -2},  {2, 0},   {0, 2},   {-2, 0},
        {2, -2},  {2, 2},   {-2, 2},  {-2, -2},
        {0, -4},  {4, 0},   {0, 4},   {-4, 0},
    }};

struct Pe32GroupSpreadResult {
    Pe32IntVec3 destination{};
    std::int32_t nextCursor = 0; // Updated 0x006E985C spiral index
    bool found = false;          // True if a spiral slot succeeded (false => fell back to anchor)
};

using Pe32GroupCellPredicate = std::function<bool(Pe32IntVec3 cell)>;
using Pe32GroupLinePredicate = std::function<bool(Pe32IntVec3 anchor, Pe32IntVec3 candidate)>;

// Exact 0x00517A50 group destination spreader with 3-level Z probe:
// - Slot 0 returns anchor directly.
// - Slots 1..16 wrap XY around toroidal map dims and test:
//   * if legal(cx, cy, z): accept if ground && line; else try z-1 (when z > 1)
//   * else (!legal): try z+1 (when z+1 < mapDepthTiles)
// - Always increments cursor after each probe (0x00517D73); falls back to anchor if exhausted.
Pe32GroupSpreadResult pe32SpreadGroupDestination(
    Pe32IntVec3 anchor,
    std::int32_t cursor,
    bool resetSpiral,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles,
    std::int32_t mapDepthTiles,
    const Pe32GroupCellPredicate& isLegal,
    const Pe32GroupCellPredicate& hasGround,
    const Pe32GroupLinePredicate& hasLine);

// ===========================================================================
// 13. PE32 Map Observation-Point (Place of Power) Proximity Intel Tracker
//     (0x0052B8A0, 0x004F3840, 0x004F38D0, 0x004F3900)
// ===========================================================================
inline constexpr std::size_t kPe32MaxMapObservationPoints = 15u;
inline constexpr std::size_t kPe32ObservationOwners = 8u;
inline constexpr std::uint32_t kPe32ObservationPointUnseenAge = 0x7fffffffu;

struct Pe32MapObservationIntel {
    // map+0x1b0: [pointIdx][observerOwner] -> last observed holder owner (-1 if unoccupied)
    std::array<std::array<std::int32_t, kPe32ObservationOwners>,
               kPe32MaxMapObservationPoints>
        lastSeenHolderOwner;
    // map+0x390: [pointIdx][observerOwner] -> ticks since last observed (0x7fffffff => unseen)
    std::array<std::array<std::uint32_t, kPe32ObservationOwners>,
               kPe32MaxMapObservationPoints>
        ticksSinceSeen;
    // 0x006E9864: round-robin point index advanced once per 0x0052B8A0 call
    std::int32_t scanCursor = 0;

    Pe32MapObservationIntel() noexcept { reset(); }

    void reset() noexcept {
        for (auto& row : lastSeenHolderOwner)
            row.fill(-1);
        for (auto& row : ticksSinceSeen)
            row.fill(kPe32ObservationPointUnseenAge);
        scanCursor = 0;
    }
};

struct Pe32ObservationPointActor {
    Pe32IntVec3 tile{};
    std::int32_t owner = -1;
    bool active = false;
    bool canClaimObservationPoint = false; // [creature+0xfc] != 0
};

// Exact 0x004F3840 toroidal X/Y wrap for a map observation point (Z preserved).
Pe32IntVec3 pe32WrapMapObservationPoint(Pe32IntVec3 rawPoint,
                                        std::int32_t mapWidthTiles,
                                        std::int32_t mapHeightTiles) noexcept;

// Exact 0x004F38D0: records holderOwner for (pointIndex, observerOwner) and zeroes age.
void pe32RecordObservationPointIntel(Pe32MapObservationIntel& intel,
                                     std::size_t pointIndex,
                                     std::int32_t observerOwner,
                                     std::int32_t holderOwner) noexcept;

// Exact 0x004F3900: increments age for all 15x8 entries (saturating at 0x7fffffff).
void pe32AgeObservationPointIntel(Pe32MapObservationIntel& intel) noexcept;

// Exact 0x0052B8A0: round-robin visibility pass over map observation points:
// - Pass 1: first active canClaimObservationPoint actor within tile radius 3 (0x004E1380)
//   sets holderOwner (else -1).
// - Pass 2: every active actor within tile radius 10 (0x004E1380) records holderOwner
//   for its own owner via 0x004F38D0.
// - Advances scanCursor.
void pe32StepMapObservationPointVisibility(
    Pe32MapObservationIntel& intel,
    const Pe32IntVec3* points,
    std::size_t pointCount,
    const Pe32ObservationPointActor* actors,
    std::size_t actorCount,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles) noexcept;

// Exact 0x0040E6CA..0x0040E6E8 query: returns lastSeenHolderOwner if observed
// (ticksSinceSeen < 0x7fffffff), otherwise std::nullopt.
std::optional<std::int32_t> pe32ObservedPointHolder(
    const Pe32MapObservationIntel& intel,
    std::size_t pointIndex,
    std::int32_t observerOwner) noexcept;

// ===========================================================================
// 14. PE32 Petrified / Frozen Fall-Shatter Check (0x00513AF0, 0x00513E40)
// ===========================================================================

inline constexpr std::int32_t kPe32PetrifyShatterThreshold = 80; // SpellDef[46].Damage (0x006B9577)
inline constexpr std::int32_t kPe32FreezeShatterThreshold = 20;  // SpellDef[101].Damage (0x006C305E)

struct Pe32FallShatterInput {
    std::int32_t species = 0;       // CreatureDef+0x00 (rejects 0, 24, 25, 26; 0x513e40 rejects 27)
    std::int32_t mode = 0;          // Creature+0xa0 (1=petrified, 2=frozen)
    std::int32_t startZ = 0;        // Creature+0xa4 (landingKind / fall start Z)
    std::int32_t landZ = 0;         // Creature+0x10 (current landing Z)
    std::int32_t waterline = 0;     // DAT_006c5c80
    bool softGround = false;        // TerrainDef[kind]+0xf0 == 1 (halves chance via signed / 2)
};

struct Pe32FallShatterOutcome {
    bool eligible = false;          // Passed species != {0,24,25,26} && mode == {1,2}
    bool rngConsumed = false;       // Exact 0x00513bb7 RNG draw happened
    std::int32_t chancePct = 0;     // (startZ - landZ) * 10 (halved if softGround; 0 if landZ <= waterline)
    std::int32_t roll = 0;          // 1..99 when rngConsumed
    bool triggered = false;         // 0x00513af0 return value (roll < chancePct)
    bool shattered = false;         // 0x00513e40 destroys actor (triggered && species != 27)
    std::int32_t shatterDamageArg = 0; // Argument passed to 0x00513e40
};

Pe32FallShatterOutcome pe32EvaluateFallShatter(
    const Pe32FallShatterInput& input,
    const std::function<std::uint32_t()>& nextRandom,
    std::int32_t petrifyShatterThreshold = kPe32PetrifyShatterThreshold,
    std::int32_t freezeShatterThreshold = kPe32FreezeShatterThreshold);

// ===========================================================================
// 15. PE32 6-Face Voxel Contact & Floating-Terrain Collapse
//     (0x004E3990, 0x00501810, 0x0046F2F0, 0x0046F800)
// ===========================================================================

struct Pe32FaceNeighbor6 {
    std::int32_t dx = 0;
    std::int32_t dy = 0;
    std::int32_t dz = 0;
    std::uint16_t linkMask = 0;
};

// Exact 6-face neighbor deltas and link bitmasks at 0x005C5D58..0x005C5DB8.
inline constexpr std::array<Pe32FaceNeighbor6, 6> kPe32FaceNeighbors6 = {{
    {-1,  0,  0, 0x2000u},
    { 1,  0,  0, 0x0800u},
    { 0, -1,  0, 0x0400u},
    { 0,  1,  0, 0x1000u},
    { 0,  0, -1, 0x0200u},
    { 0,  0,  1, 0x0100u},
}};

// Exact 0x004E3990: counts touching voxel pairs across the shared face between
// block A and neighbor block B at relative offset (dx, dy, dz).
std::int32_t pe32CountVoxelFaceContact(const Pe32VoxelMask32& shapeA,
                                       const Pe32VoxelMask32& shapeB,
                                       std::int32_t dx,
                                       std::int32_t dy,
                                       std::int32_t dz) noexcept;

using Pe32CellKindProbe =
    std::function<std::uint16_t(std::int32_t x, std::int32_t y, std::int32_t z)>;
using Pe32BlockVoxelProbe =
    std::function<const Pe32VoxelMask32*(std::uint16_t kind)>;
using Pe32CellAnchoredProbe =
    std::function<bool(std::int32_t x, std::int32_t y, std::int32_t z)>;

// Exact 0x00501810: bounds-checked map-cell 6-face voxel contact query delegating to 0x004E3990.
std::int32_t pe32CountMapVoxelFaceContact(std::int32_t x1,
                                          std::int32_t y1,
                                          std::int32_t z1,
                                          std::int32_t x2,
                                          std::int32_t y2,
                                          std::int32_t z2,
                                          std::int32_t mapWidthTiles,
                                          std::int32_t mapHeightTiles,
                                          std::int32_t mapDepthTiles,
                                          const Pe32CellKindProbe& cellKindAt,
                                          const Pe32BlockVoxelProbe& blockMaskAt);

// Exact 0x0046F2F0 + 0x0046F800..0x0046F939 floating-terrain island collapse detector.
// Given cells already removed/cleared on the map, finds all neighboring non-empty,
// non-anchored terrain islands that have lost 6-face voxel-contact connectivity to
// every anchored cell (z==0, flags&0x4000, or indestructible terrain +0x9c==0xff).
std::vector<Pe32IntVec3> pe32FindFloatingTerrainCollapse(
    const std::vector<Pe32IntVec3>& removedCells,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles,
    std::int32_t mapDepthTiles,
    const Pe32CellKindProbe& cellKindAt,
    const Pe32BlockVoxelProbe& blockMaskAt,
    const Pe32CellAnchoredProbe& isAnchored,
    std::size_t maxVisitNodes = 512u);

// ===========================================================================
// 16. PE32 Gooey Blob Action-18 HTH[22] Strike (0x0050EC80)
// ===========================================================================

inline constexpr std::size_t kPe32GooeyBlobHthColumn = 22u; // CreatureDef+0x1F8 = 0x1A0 + 22*4

struct Pe32GooeyBlobStrikeOutcome {
    bool struck = false;
    std::int32_t damage = 0;       // (rng & 0x7fffffff) % hth22 + hth22
    std::int32_t newHp = 0;        // blobHp - damage (and extra -10 when < 11)
    bool destroyed = false;        // blobHp - damage < 11 -> sets actor+0x688 = 1 (routePhase)
    bool playHitAnimation = false; // blobHp - damage >= 11 -> calls 0x0049A560
};

// Exact 0x0050EC80 Creature::StrikeGooeyBlob.
Pe32GooeyBlobStrikeOutcome pe32EvaluateGooeyBlobStrike(
    std::uint16_t cellFlags,
    bool hasGooeyBlobObject,
    std::int32_t blobHp,
    std::int32_t hthAgainstGooeyBlob,
    const std::function<std::uint32_t()>& nextRandom);

// ===========================================================================
// 17. PE32 Falling Corpse Cell Flag Update (0x00509630)
// ===========================================================================

struct Pe32CellFlagUpdate {
    std::uint16_t links = 0; // cell+0x8 (bit 0x0080 = empty/open cell flag)
    std::uint16_t flags = 0; // cell+0xa (bit 0x2000 = corpse-present flag)
};

struct Pe32CorpseRelocateOldCellInput {
    std::uint16_t kind = 0;
    std::uint16_t objSlot = 0xffffu;
    std::uint16_t occupant = 0xffffu;
    std::uint16_t auxSlot = 0xffffu;
    std::uint16_t links = 0;
    std::uint16_t flags = 0;
    std::uint32_t actorsAtOldCell = 1u;
    bool mistAllowsOpenBit = true; // 0x00534520(0x6a49c0, cell) != 0
};

// Exact 0x005096B3..0x005096F9 old-cell flag transition when a falling corpse leaves oldCell.
Pe32CellFlagUpdate pe32RelocateDeadOldCellFlags(
    const Pe32CorpseRelocateOldCellInput& oldCell) noexcept;

// Exact 0x0050973F..0x0050974B new-cell flag transition when a falling corpse enters newCell.
Pe32CellFlagUpdate pe32RelocateDeadNewCellFlags(
    std::uint16_t newLinks,
    std::uint16_t newFlags) noexcept;

// ===========================================================================
// 18. PE32 3D Toroidal Bresenham Path Check (0x004F61F0, 0x004DF6E0, 0x004DF500)
// ===========================================================================

using Pe32StepMovePredicate =
    std::function<bool(Pe32IntVec3 prevCell, Pe32IntVec3 nextCell)>;

// Exact 0x004F61F0 Map::CheckBresenhamPath3D (called from 0x0050EFC0 -> 0x0050B3BB).
bool pe32CheckBresenhamPath3D(Pe32IntVec3 from,
                              Pe32IntVec3 to,
                              std::int32_t mapWidthTiles,
                              std::int32_t mapHeightTiles,
                              const Pe32StepMovePredicate& testStep);

// ===========================================================================
// 19. PE32 RNG Unused-PoP Allocation (0x004F0E70)
// ===========================================================================

struct Pe32PoPSpawnSlot {
    std::int32_t x = 0; // map+0x84 + i*0x14
    std::int32_t y = 0; // map+0x88 + i*0x14
    std::int32_t z = 0; // map+0x8c + i*0x14
    bool used = false;  // map+0x90 + i*0x14
};

struct Pe32PoPAllocationResult {
    bool allocated = false;
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t z = 0;
    std::size_t slotIndex = 0;
    std::uint32_t rngDraws = 0;
};

// Exact 0x004F0E70 Map::AllocateRandomUnusedPoP:
// Randomly selects an unused Place of Power slot via simulation PRNG, wraps XY
// modulo (mapWidthTiles, mapHeightTiles), marks the slot used, and increments Z
// by 1 when TerrainDef[277]+0x94 == 0x10 (0x0065660C + 0x181C8).
Pe32PoPAllocationResult pe32AllocateRandomUnusedPoP(
    std::vector<Pe32PoPSpawnSlot>& slots,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles,
    bool popBlockClassIs16,
    const std::function<std::uint32_t()>& nextRandom);

// ===========================================================================
// 20. PE32 Map::IsFootprintBlocked (0x004F13F0) &
//     Map::FindNearestValidPlacement (0x004F5230) (GAP-1K-12)
// ===========================================================================

struct Pe32FootprintCellState {
    std::uint16_t tileId = 0u;
    std::uint16_t occupant = 0xffffu;
    std::uint16_t flags = 0u; // bit 0x0003 occupied, bit 0x0080 unlocked door
    std::int32_t classification94 = 0;
};

using Pe32FootprintCellProbe =
    std::function<Pe32FootprintCellState(std::int32_t tx, std::int32_t ty, std::int32_t tz)>;

// Exact 0x004F13F0 Map::IsFootprintBlocked:
//  - G03 (0x004f1465): base flags & 0x80 unlocked-door bypasses occupancy check
//  - G05 (0x004f14ae): upper slice z + k >= mapDepth returns true (blocked)
//  - G06 (0x004f14ba): upper slice flags & 0x80 bypasses both occupant & terrain
//  - G07 (0x004f14f0): upper slice tileId != 0 with classification_94 > 0 returns true
//    (classification_94 == 0 above base is passable)
bool pe32IsFootprintBlocked(Pe32IntVec3 pos,
                            std::int32_t footprintWidth,
                            std::int32_t footprintHeight,
                            std::int32_t ignoreSlot,
                            std::int32_t mapWidthTiles,
                            std::int32_t mapHeightTiles,
                            std::int32_t mapDepthTiles,
                            const Pe32FootprintCellProbe& probeCell);

struct Pe32NearestPlacementInput {
    Pe32IntVec3 anchor{};
    std::int32_t speciesId = 0;       // species 0x16 (22) never latches occupied fallback
    bool canFly = false;              // [edi+8] != 0 bypasses gravity/support
    std::int32_t movementKind = 0;    // 2 == aquatic (bypasses support when z < waterLevel)
    std::int32_t waterLevel = 0;
    std::int32_t mapWidthTiles = 0;
    std::int32_t mapHeightTiles = 0;
    std::int32_t mapDepthTiles = 0;
    bool wrapToroidal = true;
};

struct Pe32NearestPlacementResult {
    bool found = false;
    bool usedOccupiedFallback = false;
    Pe32IntVec3 cell{};
};

// Exact 0x004F5230 Map::FindNearestValidPlacement:
//  - Concentric rings r = 0..5, k = 0..r, 8-octant local R250 bag
//  - G03 (0x004f5503): dz in 0..3 probing z + dz < mapDepth then z - dz >= 0 (incl z=0)
//  - G04 (0x004f561c): flying or aquatic (movementKind==2 && z < waterLevel) bypasses drop
//  - G05 (0x004f5665): downward gravity drop while z > 0 && !isSupported && below legal+unblocked
//  - G06 (0x004f57cd): occupied cell latches first fallback (unless species==22);
//    subsequent unoccupied cell requires isReachable(latched, cand) when latched.
Pe32NearestPlacementResult pe32FindNearestValidPlacement(
    const Pe32NearestPlacementInput& in,
    const std::function<std::uint32_t()>& rngNext,
    const std::function<bool(Pe32IntVec3)>& isLegalCell,
    const std::function<bool(Pe32IntVec3)>& isBlockedCell,
    const std::function<bool(Pe32IntVec3)>& isSupportedGround,
    const std::function<bool(Pe32IntVec3)>& isUnoccupiedCell,
    const std::function<bool(Pe32IntVec3, Pe32IntVec3)>& isReachable = {});

// ===========================================================================
// 21. PE32 Effect::TraceSkyDropImpact (0x0048A270, EffectType 21 / 0x15, GAP-512B-36)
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
    std::optional<Pe32IntVec3> neighborAnchorCell = std::nullopt);
// 13. PE32 Ballistic Throw Apex Fallback & Moving-Caster Lead
//     (0x004E1DB0, G07 0x004E2B56 & G08 0x004E2C53..0x004E2E19)
// ===========================================================================
struct Pe32BallisticApexCandidate {
    bool blocked = false;
    float vx = 0.0f;
    float vy = 0.0f;
    float vz = 0.0f;
    float speedSquared = 0.0f;
};

struct Pe32MovingCasterMotion {
    std::int32_t casterSlot = -1;     // valid iff [0, 125) (0x004e2c53/0x004e2c5c)
    std::uint32_t casterAction = 0u;  // [esi+0x5fc] == 2 (0x004e2c84)
    Pe32IntVec3 casterCell{};         // [esi+0x08/+0x0c/+0x10]
    Pe32IntVec3 waypointCell{};       // route[cursor] ([esi+0x97f..0x987])
    std::uint32_t moveSpeed = 0u;     // [esi+0xb63]
    std::int32_t mapWidthTiles = 0;
    std::int32_t mapHeightTiles = 0;
};

struct Pe32BallisticThrowSolution {
    bool unobstructed = false;
    bool usedBlockedFallback = false;
    bool appliedCasterLead = false;
    std::size_t selectedIndex = 0u;
    float vx = 0.0f;
    float vy = 0.0f;
    float vz = 0.0f;
};

// Exact 0x004E2B56..0x004E2E19 apex selection + moving-caster velocity lead:
// - Picks first unobstructed apex candidate (unobstructed = true); if all
//   candidates are blocked, picks the blocked candidate with highest speedSquared
//   (usedBlockedFallback = true).
// - When 0 <= casterSlot < 125 && casterAction == 2 && moveSpeed > 0, adds
//   wrapped segment velocity scale = (moveSpeed * 4.0f) / (dist * 72.0f) * (dx, dy, dz).
Pe32BallisticThrowSolution pe32SolveBallisticThrowVelocity(
    const std::vector<Pe32BallisticApexCandidate>& candidates,
    const Pe32MovingCasterMotion& caster = {}) noexcept;

} // namespace mnm::game
