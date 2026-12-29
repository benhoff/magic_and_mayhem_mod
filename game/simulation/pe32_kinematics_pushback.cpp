#include "pe32_kinematics_pushback.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>

namespace mnm::game {

namespace {

inline std::int32_t clampI32(std::int64_t v) noexcept {
    constexpr std::int64_t kMin = std::numeric_limits<std::int32_t>::min();
    constexpr std::int64_t kMax = std::numeric_limits<std::int32_t>::max();
    if (v < kMin)
        return static_cast<std::int32_t>(kMin);
    if (v > kMax)
        return static_cast<std::int32_t>(kMax);
    return static_cast<std::int32_t>(v);
}

inline std::int64_t absI64(std::int64_t v) noexcept {
    return v < 0 ? -v : v;
}

inline std::int32_t safeTruncI32(double v) noexcept {
    if (!std::isfinite(v))
        return 0;
    constexpr double kMin = static_cast<double>(std::numeric_limits<std::int32_t>::min());
    constexpr double kMax = static_cast<double>(std::numeric_limits<std::int32_t>::max());
    if (v <= kMin)
        return std::numeric_limits<std::int32_t>::min();
    if (v >= kMax)
        return std::numeric_limits<std::int32_t>::max();
    return static_cast<std::int32_t>(v);
}

} // namespace

// ---------------------------------------------------------------------------
// 6. AoE Splash Blast Radius & Toroidal Knockback (0x0048e6a0..0x0048e860)
// ---------------------------------------------------------------------------

Pe32SplashKnockbackResult pe32EvaluateSplashKnockback(Pe32IntVec3 blastTile,
                                                      Pe32IntVec3 targetTile,
                                                      std::int32_t radiusTiles,
                                                      std::int32_t pushTiles,
                                                      std::int32_t mapWidthTiles,
                                                      std::int32_t mapHeightTiles) {
    const Pe32TileRangeResult range =
        pe32CheckTileRange3D(blastTile, targetTile, radiusTiles, mapWidthTiles, mapHeightTiles);
    if (!range.withinRange)
        return {false, range.distTiles, 0, 0};

    const std::int32_t dx = pe32TorusSignedDelta(targetTile.x, blastTile.x, mapWidthTiles);
    const std::int32_t dy = pe32TorusSignedDelta(targetTile.y, blastTile.y, mapHeightTiles);
    const std::int32_t negPush = clampI32(-static_cast<std::int64_t>(pushTiles));
    const std::int32_t kx = (dx < 0) ? negPush : ((dx > 0) ? pushTiles : 0);
    const std::int32_t ky = (dy < 0) ? negPush : ((dy > 0) ? pushTiles : 0);
    return {true, range.distTiles, kx, ky};
}

// ---------------------------------------------------------------------------
// 7. Ranged Creature 3D Kiting / Back-Away Selection (0x0050b650, 0x004eac10, 0x004eacc0)
// ---------------------------------------------------------------------------

const std::array<Pe32IntVec3, 27> kPe32RetreatOffsets27 = {{
    {0, 0, 0},   {0, -1, 0},  {1, -1, 0},  {1, 0, 0},   {1, 1, 0},   {0, 1, 0},
    {-1, 1, 0},  {-1, 0, 0},  {-1, -1, 0}, {0, 0, 1},   {0, -1, 1},  {1, -1, 1},
    {1, 0, 1},   {1, 1, 1},   {0, 1, 1},   {-1, 1, 1},  {-1, 0, 1},  {-1, -1, 1},
    {0, 0, -1},  {0, -1, -1}, {1, -1, -1}, {1, 0, -1},  {1, 1, -1},  {0, 1, -1},
    {-1, 1, -1}, {-1, 0, -1}, {-1, -1, -1},
}};

std::int32_t pe32CreatureDistance3D(Pe32IntVec3 a,
                                    Pe32IntVec3 b,
                                    std::int32_t mapWidthTiles,
                                    std::int32_t mapHeightTiles) {
    std::int64_t dx = absI64(static_cast<std::int64_t>(a.x) - static_cast<std::int64_t>(b.x));
    std::int64_t dy = absI64(static_cast<std::int64_t>(a.y) - static_cast<std::int64_t>(b.y));
    const std::int64_t dz = absI64(static_cast<std::int64_t>(a.z) - static_cast<std::int64_t>(b.z));
    if (mapWidthTiles > 0 && dx > mapWidthTiles / 2)
        dx = static_cast<std::int64_t>(mapWidthTiles) - dx;
    if (mapHeightTiles > 0 && dy > mapHeightTiles / 2)
        dy = static_cast<std::int64_t>(mapHeightTiles) - dy;
    std::array<std::int64_t, 3> sorted{{dx, dy, dz}};
    std::sort(sorted.begin(), sorted.end());
    return clampI32(2 * sorted[2] + sorted[1] + sorted[0]);
}

std::uint32_t pe32DirectionFromDelta(std::int32_t dx, std::int32_t dy) {
    // Exact 0x004eacc0 constants: 0x005c713c = 6.2831854820251465f, 0x005c7138 = 1.2732394933700562f.
    float angle = std::atan2(static_cast<float>(dx), -static_cast<float>(dy));
    if (angle < 0.0f)
        angle += 6.2831854820251465f;
    angle *= 1.2732394933700562f;
    std::int32_t dir = static_cast<std::int32_t>(std::floor(static_cast<double>(angle) + 0.5)) % 8;
    if (dir < 0)
        dir += 8;
    return static_cast<std::uint32_t>(dir & 7);
}

std::int32_t pe32RangedKiteStepScore(std::int32_t candMinEnemyDist,
                                     std::int32_t curMinEnemyDist,
                                     Pe32IntVec3 offset) {
    const std::int64_t scaled =
        (static_cast<std::int64_t>(candMinEnemyDist) - static_cast<std::int64_t>(curMinEnemyDist)) * 10;
    const int axes = (offset.x != 0 ? 1 : 0) + (offset.y != 0 ? 1 : 0) + (offset.z != 0 ? 1 : 0);
    if (axes == 1)
        return clampI32(scaled / 2);
    if (axes == 2)
        return clampI32(scaled / 3);
    if (axes == 3)
        return clampI32(scaled / 4);
    return clampI32(scaled);
}

Pe32RangedKiteResult pe32SelectRangedKiteStep(const Pe32RangedKiteInput& input,
                                              const Pe32IntVec3* visibleHostileTiles,
                                              std::size_t visibleHostileCount,
                                              const Pe32KiteStepAllowedFn& canStepTo,
                                              const Pe32KiteClearShotFn& hasClearShot) {
    Pe32RangedKiteResult result{};
    result.destination = input.selfTile;
    if (input.mapWidthTiles <= 0 || input.mapHeightTiles <= 0 || input.mapDepthTiles <= 1)
        return result;

    auto wrapCoord = [](std::int32_t v, std::int32_t span) -> std::int32_t {
        if (v < 0)
            v += span;
        if (v >= span)
            v -= span;
        return v;
    };
    auto wrapSubCoord = [](std::int64_t v, std::int32_t span) -> std::int32_t {
        if (span <= 0)
            return clampI32(v);
        const std::int64_t s = span;
        std::int64_t m = v % s;
        return static_cast<std::int32_t>(m < 0 ? m + s : m);
    };

    const std::int32_t spanXSub = input.mapWidthTiles * 32;
    const std::int32_t spanYSub = input.mapHeightTiles * 32;
    const std::int32_t fireRangeSub = clampI32(static_cast<std::int64_t>(input.fireRangeTiles) * 32);
    const bool ballisticBranch = (input.rangedSpellId >= 93u && input.rangedSpellId <= 96u);

    std::int32_t curMinDist = 0;
    std::int32_t bestMinDist = 0;
    std::int32_t bestIdx = -1;
    std::int32_t bestScore = 0;
    Pe32IntVec3 bestDest = input.selfTile;

    for (std::int32_t idx = 0; idx < 27; ++idx) {
        const Pe32IntVec3 offset = kPe32RetreatOffsets27[static_cast<std::size_t>(idx)];
        const std::int32_t nz = input.selfTile.z + offset.z;
        // Exact 0x0050b718..0x0050b72a: requires 1 <= nz < mapDepthTiles.
        if (nz <= 0 || nz >= input.mapDepthTiles)
            continue;
        const std::int32_t nx = wrapCoord(input.selfTile.x + offset.x, input.mapWidthTiles);
        const std::int32_t ny = wrapCoord(input.selfTile.y + offset.y, input.mapHeightTiles);
        const Pe32IntVec3 cand{nx, ny, nz};

        if (idx > 0 && canStepTo && !canStepTo(cand))
            continue;

        // Exact 0x0050b7e1..0x0050b9b0: find min distance across visible hostiles within 20.
        std::int32_t candMinDist = kPe32RangedKiteEnemyScanMaxDist;
        if (visibleHostileTiles != nullptr) {
            const Pe32IntVec3 filterOrigin{input.selfTile.x, input.selfTile.y, nz};
            for (std::size_t e = 0; e < visibleHostileCount; ++e) {
                const Pe32IntVec3 enemy = visibleHostileTiles[e];
                if (pe32CreatureDistance3D(filterOrigin, enemy, input.mapWidthTiles, input.mapHeightTiles) >
                    kPe32RangedKiteEnemyScanMaxDist) {
                    continue;
                }
                const std::int32_t d =
                    pe32CreatureDistance3D(cand, enemy, input.mapWidthTiles, input.mapHeightTiles);
                if (d < candMinDist)
                    candMinDist = d;
            }
        }

        if (idx == 0) {
            curMinDist = candMinDist;
            continue;
        }

        const std::int32_t score = pe32RangedKiteStepScore(candMinDist, curMinDist, offset);
        // Exact 0x0050ba3d..0x0050ba48: strictly '>' beats an existing candidate.
        if (bestIdx != -1 && score <= bestScore)
            continue;

        // Exact 0x0050ba4e..0x0050bb11: candidate facing & muzzle sub-tile position.
        const std::int32_t dxToTarget =
            pe32TorusSignedDelta(input.targetTile.x, cand.x, input.mapWidthTiles);
        const std::int32_t dyToTarget =
            pe32TorusSignedDelta(input.targetTile.y, cand.y, input.mapHeightTiles);
        const std::uint32_t dir = pe32DirectionFromDelta(dxToTarget, dyToTarget);
        const Pe32IntVec3 muzzleOff = input.muzzleOffsets[dir & 7u];
        const Pe32IntVec3 muzzleSub{
            wrapSubCoord(static_cast<std::int64_t>(cand.x) * 32 + input.selfAimXY + muzzleOff.x, spanXSub),
            wrapSubCoord(static_cast<std::int64_t>(cand.y) * 32 + input.selfAimXY + muzzleOff.y, spanYSub),
            clampI32(static_cast<std::int64_t>(cand.z) * 16 + input.selfAimZ + muzzleOff.z)};

        if (ballisticBranch) {
            // Exact 0x0050bb2b..0x0050bb6b: 0x004e1400 strict '<' sub-tile range check first.
            if (!pe32IsWithinSubTileRange3D(
                    muzzleSub, input.targetAimSub, fireRangeSub, input.mapWidthTiles, input.mapHeightTiles)) {
                continue;
            }
        }

        if (hasClearShot && !hasClearShot(cand, muzzleSub, dir, ballisticBranch))
            continue;

        bestIdx = idx;
        bestMinDist = candMinDist;
        bestScore = score;
        bestDest = cand;
    }

    result.currentMinEnemyDist = curMinDist;
    // Exact 0x0050bc9e..0x0050bcb5: must strictly increase min enemy distance over current tile.
    if (bestIdx == -1 || bestMinDist <= curMinDist)
        return result;

    result.found = true;
    result.destination = bestDest;
    result.offsetIndex = bestIdx;
    result.bestMinEnemyDist = bestMinDist;
    result.bestScore = bestScore;
    return result;
}

// ---------------------------------------------------------------------------
// 8. Cone + 3D DDA Wind / Vortex Pushback Query (0x004f6390, 0x00492f73..0x00492fb1)
// ---------------------------------------------------------------------------

const std::array<Pe32IntVec3, 8> kPe32TornadoSrcOffsets8 = {{
    {0, 2, 0},   {-2, 2, 0},  {-2, 0, 0},  {-2, -2, 0},
    {0, -2, 0},  {2, -2, 0},  {2, 0, 0},   {2, 2, 0},
}};

const std::array<Pe32IntVec3, 8> kPe32TornadoPushDirs8 = {{
    {0, -1, 0},  {1, -1, 0},  {1, 0, 0},   {1, 1, 0},
    {0, 1, 0},   {-1, 1, 0},  {-1, 0, 0},  {-1, -1, 0},
}};

Pe32ConePushbackInput pe32MakeTornadoPushbackInput(Pe32IntVec3 vortexTile,
                                                   Pe32IntVec3 victimTile,
                                                   std::int32_t footprintWidth,
                                                   std::int32_t footprintHeight,
                                                   std::int32_t mapWidthTiles,
                                                   std::int32_t mapHeightTiles,
                                                   std::int32_t mapDepthTiles,
                                                   std::int32_t minLayerZ) {
    auto wrapTile = [](std::int64_t v, std::int32_t span) -> std::int32_t {
        if (span <= 0)
            return clampI32(v);
        const std::int64_t s = span;
        std::int64_t m = v % s;
        return static_cast<std::int32_t>(m < 0 ? m + s : m);
    };
    // Exact 0x00492f09..0x00492f73: delta is (vortex - victim) so kPe32TornadoSrcOffsets8
    // places the push origin behind the victim and kPe32TornadoPushDirs8 pulls INWARD
    // toward the vortex eye. 0x00492f89 pushes maxRangeTiles = 3 (0x12c = 300 is push speed).
    const std::int32_t dx = pe32TorusSignedDelta(vortexTile.x, victimTile.x, mapWidthTiles);
    const std::int32_t dy = pe32TorusSignedDelta(vortexTile.y, victimTile.y, mapHeightTiles);
    const std::uint32_t dir = pe32DirectionFromDelta(dx, dy);
    const Pe32IntVec3 srcOff = kPe32TornadoSrcOffsets8[dir & 7u];
    const Pe32IntVec3 pushDir = kPe32TornadoPushDirs8[dir & 7u];

    Pe32ConePushbackInput out{};
    out.srcTile = {wrapTile(static_cast<std::int64_t>(victimTile.x) + srcOff.x, mapWidthTiles),
                   wrapTile(static_cast<std::int64_t>(victimTile.y) + srcOff.y, mapHeightTiles),
                   victimTile.z};
    out.dirTiles = pushDir;
    out.maxRangeTiles = 3; // 0x00492f89 (push 3 -> Creature::Push arg8 -> 0x004f6390 maxRange)
    out.footprintWidth = std::max<std::int32_t>(1, footprintWidth);
    out.footprintHeight = std::max<std::int32_t>(1, footprintHeight);
    out.targetTile = victimTile;
    out.mapWidthTiles = mapWidthTiles;
    out.mapHeightTiles = mapHeightTiles;
    out.mapDepthTiles = mapDepthTiles;
    out.minLayerZ = minLayerZ;
    return out;
}

Pe32ConePushbackResult pe32FindConePushbackTile(const Pe32ConePushbackInput& input,
                                                const Pe32WallTileProbe& isWallTile,
                                                const Pe32PushMoveAllowedFn& canMoveTo) {
    Pe32ConePushbackResult result{};
    result.destination = input.targetTile;
    if (input.mapWidthTiles <= 0 || input.mapHeightTiles <= 0 || input.mapDepthTiles <= 0 ||
        input.maxRangeTiles < 0 || input.footprintWidth <= 0 || input.footprintHeight <= 0) {
        return result;
    }
    if (input.targetTile == input.srcTile)
        return result;

    auto wrapTile = [](std::int32_t v, std::int32_t span) -> std::int32_t {
        std::int32_t m = v % span;
        return m < 0 ? m + span : m;
    };

    // Exact 0x004f6390 footprint center delta in sub-tile units.
    const std::int64_t dxTile =
        pe32TorusSignedDelta(input.targetTile.x, input.srcTile.x, input.mapWidthTiles);
    const std::int64_t dyTile =
        pe32TorusSignedDelta(input.targetTile.y, input.srcTile.y, input.mapHeightTiles);
    const std::int64_t dzTile =
        static_cast<std::int64_t>(input.targetTile.z) - static_cast<std::int64_t>(input.srcTile.z);

    const std::int64_t vx = ((input.footprintWidth + dxTile * 2) * 32 - 32) / 2;
    const std::int64_t vy = ((input.footprintWidth + dyTile * 2) * 32 - 32) / 2;
    const std::int64_t vz = ((input.footprintHeight + dzTile * 2) * 16 - 16) / 2;
    const std::uint64_t distSqSub =
        static_cast<std::uint64_t>(vx * vx + vy * vy + vz * vz);
    const std::uint64_t maxRangeSq =
        static_cast<std::uint64_t>(input.maxRangeTiles) * static_cast<std::uint64_t>(input.maxRangeTiles);
    if ((distSqSub >> 10u) > maxRangeSq)
        return result;

    // Exact 60-degree forward cone check: dot >= 0 && dirLenSq * distSqSub <= 4 * dot^2.
    const std::int64_t dxSub = static_cast<std::int64_t>(input.dirTiles.x) * 32;
    const std::int64_t dySub = static_cast<std::int64_t>(input.dirTiles.y) * 32;
    const std::int64_t dzSub = static_cast<std::int64_t>(input.dirTiles.z) * 16;
    const std::int64_t dot = vx * dxSub + vy * dySub + vz * dzSub;
    if (dot < 0)
        return result;
    const std::uint64_t dirLenSq =
        static_cast<std::uint64_t>(dxSub * dxSub + dySub * dySub + dzSub * dzSub);
    const std::uint64_t dotU = static_cast<std::uint64_t>(dot);
    // Use double fallback only if 64-bit multiplication would overflow; values here are small.
    if (static_cast<double>(dirLenSq) * static_cast<double>(distSqSub) >
        4.0 * static_cast<double>(dotU) * static_cast<double>(dotU)) {
        return result;
    }

    const std::int32_t zMax =
        std::min(input.targetTile.z + input.footprintHeight, input.mapDepthTiles - 1);
    const std::int32_t maxRaySteps =
        std::max<std::int32_t>(input.mapWidthTiles + input.mapHeightTiles + input.mapDepthTiles, 64);

    for (std::int32_t fz = input.targetTile.z; fz <= zMax; ++fz) {
        for (std::int32_t fyOff = 0; fyOff < input.footprintWidth; ++fyOff) {
            const std::int32_t fy = wrapTile(input.targetTile.y + fyOff, input.mapHeightTiles);
            for (std::int32_t fxOff = 0; fxOff < input.footprintWidth; ++fxOff) {
                const std::int32_t fx = wrapTile(input.targetTile.x + fxOff, input.mapWidthTiles);
                std::int32_t rx = input.srcTile.x;
                std::int32_t ry = input.srcTile.y;
                std::int32_t rz = input.srcTile.z;
                std::int32_t dist = 0;
                Pe32Ray3D ray = Pe32Ray3D::init(
                    rx, ry, rz, fx, fy, fz, input.mapWidthTiles, input.mapHeightTiles, 1);

                for (std::int32_t step = 0; step < maxRaySteps; ++step) {
                    if (rx == fx && ry == fy && rz == fz) {
                        // Advance 1 DDA step past the footprint cell and map back to origin.
                        ray.step(rx, ry, rz, dist);
                        const std::int32_t shiftX =
                            pe32TorusSignedDelta(input.targetTile.x, fx, input.mapWidthTiles);
                        const std::int32_t shiftY =
                            pe32TorusSignedDelta(input.targetTile.y, fy, input.mapHeightTiles);
                        const std::int32_t candX = wrapTile(rx + shiftX, input.mapWidthTiles);
                        const std::int32_t candY = wrapTile(ry + shiftY, input.mapHeightTiles);
                        const std::int32_t candZ = rz + (input.targetTile.z - fz);

                        // Probe (candX, candY, candZ)
                        if (candZ >= input.minLayerZ && candZ < input.mapDepthTiles) {
                            const Pe32IntVec3 c0{candX, candY, candZ};
                            if (!canMoveTo || canMoveTo(c0)) {
                                result.found = true;
                                result.destination = c0;
                                return result;
                            }
                        }
                        // Probe (candX, candY, candZ - 1)
                        const std::int32_t zDownFloor =
                            std::max(input.minLayerZ, input.targetTile.z - 1);
                        if (candZ > zDownFloor) {
                            const Pe32IntVec3 cDown{candX, candY, candZ - 1};
                            if (cDown != input.targetTile && (!canMoveTo || canMoveTo(cDown))) {
                                result.found = true;
                                result.destination = cDown;
                                return result;
                            }
                        }
                        // Probe (candX, candY, candZ + 1)
                        const std::int32_t zUpCeil =
                            std::min(input.targetTile.z + 1, input.mapDepthTiles - 1);
                        if (candZ < zUpCeil) {
                            const Pe32IntVec3 cUp{candX, candY, candZ + 1};
                            if (cUp != input.targetTile && (!canMoveTo || canMoveTo(cUp))) {
                                result.found = true;
                                result.destination = cUp;
                                return result;
                            }
                        }
                        break;
                    }

                    ray.step(rx, ry, rz, dist);
                    rx = wrapTile(rx, input.mapWidthTiles);
                    ry = wrapTile(ry, input.mapHeightTiles);
                    if (rz < 0 || rz >= input.mapDepthTiles)
                        break;
                    if (isWallTile && isWallTile(rx, ry, rz))
                        break;
                }
            }
        }
    }

    return result;
}

// ---------------------------------------------------------------------------
// 9. 3D Voxel-Surface Normal & Projectile Ricochet Reflection (0x004f6ae0, 0x0048ee40)
// ---------------------------------------------------------------------------

Pe32RicochetReflectionResult pe32ReflectVelocityOnVoxels(Pe32IntVec3 hitSub,
                                                         float restitution,
                                                         float vx,
                                                         float vy,
                                                         float vz,
                                                         std::int32_t mapWidthTiles,
                                                         std::int32_t mapHeightTiles,
                                                         std::int32_t mapDepthTiles,
                                                         const Pe32SubVoxelSolidProbe& isSubSolid,
                                                         std::int32_t minSubZ) {
    Pe32RicochetReflectionResult out{};
    out.vx = vx;
    out.vy = vy;
    out.vz = vz;
    if (mapWidthTiles <= 0 || mapHeightTiles <= 0 || mapDepthTiles <= 0 || !isSubSolid ||
        !std::isfinite(restitution) || !std::isfinite(vx) || !std::isfinite(vy) || !std::isfinite(vz)) {
        return out;
    }

    const std::int32_t mapWSub = mapWidthTiles * 32;
    const std::int32_t mapHSub = mapHeightTiles * 32;
    const std::int32_t mapDSub = mapDepthTiles * 16;

    const double absVxD = std::abs(std::trunc(static_cast<double>(vx)));
    const double absVyD = std::abs(std::trunc(static_cast<double>(vy)));
    const double absVzD = std::abs(std::trunc(static_cast<double>(vz)));
    const double maxCompD = std::max({absVxD, absVyD, absVzD});
    if (maxCompD < 1.0)
        return out;

    auto wrapSub = [](std::int64_t v, std::int32_t span) -> std::int32_t {
        const std::int64_t s = span;
        std::int64_t m = v % s;
        return static_cast<std::int32_t>(m < 0 ? m + s : m);
    };

    const double stepX = (static_cast<double>(vx) * 4.0) / maxCompD; // _DAT_005c5bd4 = 4.0f
    const double stepY = (static_cast<double>(vy) * 4.0) / maxCompD;
    const double stepZ = (static_cast<double>(vz) * 4.0) / maxCompD;
    if (!std::isfinite(stepX) || !std::isfinite(stepY) || !std::isfinite(stepZ))
        return out;
    const std::int32_t maxWalkSteps = std::max({mapWSub, mapHSub, mapDSub}) + 16;

    // Phase 1: walk backwards (k = 0, -1, -2, ...) until finding a non-solid voxel.
    std::int32_t k = 0;
    std::int32_t curX = 0;
    std::int32_t curY = 0;
    std::int32_t curZ = 0;
    for (std::int32_t iter = 0; iter < maxWalkSteps; ++iter) {
        const double fk = static_cast<double>(k);
        if (std::abs(std::trunc(fk * stepY)) > static_cast<double>(mapHSub))
            return out;
        const std::int64_t z64 = static_cast<std::int64_t>(hitSub.z) +
                                 static_cast<std::int64_t>(std::floor(fk * stepZ + 0.5));
        if (z64 < 0 || z64 >= mapDSub)
            return out;
        curZ = static_cast<std::int32_t>(z64);
        curX = wrapSub(
            static_cast<std::int64_t>(hitSub.x) + static_cast<std::int64_t>(std::floor(fk * stepX + 0.5)),
            mapWSub);
        curY = wrapSub(
            static_cast<std::int64_t>(hitSub.y) + static_cast<std::int64_t>(std::floor(fk * stepY + 0.5)),
            mapHSub);
        if (!isSubSolid(curX, curY, curZ))
            break;
        --k;
        if (std::abs(std::trunc(static_cast<double>(k) * stepX)) > static_cast<double>(mapWSub))
            return out;
        if (iter + 1 == maxWalkSteps)
            return out;
    }

    // Phase 2: walk forwards (k += 1) from open position until hitting solid again.
    std::int32_t openX = curX;
    std::int32_t openY = curY;
    std::int32_t openZ = curZ;
    for (std::int32_t iter = 0; iter < maxWalkSteps; ++iter) {
        if (isSubSolid(curX, curY, curZ))
            break;
        ++k;
        const double fk = static_cast<double>(k);
        if (std::abs(std::trunc(fk * stepX)) > static_cast<double>(mapWSub))
            return out;
        if (std::abs(std::trunc(fk * stepY)) > static_cast<double>(mapHSub))
            return out;
        const std::int64_t nextZ64 = static_cast<std::int64_t>(hitSub.z) +
                                     static_cast<std::int64_t>(std::floor(fk * stepZ + 0.5));
        if (nextZ64 < 0 || nextZ64 >= mapDSub)
            return out;
        openX = curX;
        openY = curY;
        openZ = curZ;
        curX = wrapSub(
            static_cast<std::int64_t>(hitSub.x) + static_cast<std::int64_t>(std::floor(fk * stepX + 0.5)),
            mapWSub);
        curY = wrapSub(
            static_cast<std::int64_t>(hitSub.y) + static_cast<std::int64_t>(std::floor(fk * stepY + 0.5)),
            mapHSub);
        curZ = static_cast<std::int32_t>(nextZ64);
        if (iter + 1 == maxWalkSteps)
            return out;
    }

    // Align impact voxel (solid) and previous open voxel (open) to 4-unit voxel grid.
    const std::int32_t solidX = wrapSub(curX & ~3, mapWSub);
    const std::int32_t solidY = wrapSub(curY & ~3, mapHSub);
    const std::int32_t solidZ = curZ & ~3;
    const std::int32_t oX = wrapSub(openX & ~3, mapWSub);
    const std::int32_t oY = wrapSub(openY & ~3, mapHSub);
    const std::int32_t oZ = openZ & ~3;

    // Phase 3: collect exposed solid surface neighbors in the 3x3x3 voxel neighborhood of open.
    std::array<std::int32_t, 26> tangX{};
    std::array<std::int32_t, 26> tangY{};
    std::array<std::int32_t, 26> tangZ{};
    std::int32_t count = 0;

    const std::int32_t zStart = std::max(minSubZ, oZ - 4);
    const std::int32_t zEnd = std::min(mapDSub - 4, oZ + 4);
    for (std::int32_t qz = zStart; qz <= zEnd; qz += 4) {
        for (std::int32_t dy = -4; dy <= 4; dy += 4) {
            const std::int32_t qy = wrapSub(oY + dy, mapHSub);
            for (std::int32_t dx = -4; dx <= 4; dx += 4) {
                const std::int32_t qx = wrapSub(oX + dx, mapWSub);
                if ((qx == oX && qy == oY && qz == oZ) ||
                    (qx == solidX && qy == solidY && qz == solidZ)) {
                    continue;
                }
                if (!isSubSolid(qx, qy, qz))
                    continue;

                // Exact 0x004f7030..0x004f7204 neighbor connectivity predicate.
                const bool condX =
                    isSubSolid(qx, oY, oZ) && (isSubSolid(qx, qy, oZ) || isSubSolid(qx, oY, qz));
                const bool condY =
                    isSubSolid(oX, qy, oZ) && (isSubSolid(qx, qy, oZ) || isSubSolid(oX, qy, qz));
                const bool condZ =
                    isSubSolid(oX, oY, qz) && (isSubSolid(qx, oY, qz) || isSubSolid(oX, qy, qz));
                if (!(condX || condY || condZ))
                    continue;

                if (count < 26) {
                    tangX[static_cast<std::size_t>(count)] = pe32TorusSignedDelta(qx, solidX, mapWSub);
                    tangY[static_cast<std::size_t>(count)] = pe32TorusSignedDelta(qy, solidY, mapHSub);
                    tangZ[static_cast<std::size_t>(count)] = qz - solidZ;
                    ++count;
                }
            }
        }
    }

    out.surfaceNeighborCount = count;
    out.reflected = true;

    // Phase 4: reflect velocity using 0, 1, or >=2 surface neighbor tangents.
    if (count == 0) {
        out.vx = -(restitution * vx);
        out.vy = -(restitution * vy);
        out.vz = -(restitution * vz);
        return out;
    }

    if (count == 1) {
        const std::int32_t tx = tangX[0];
        const std::int32_t ty = tangY[0];
        const std::int32_t tz = tangZ[0];
        const std::int32_t lenSq = tx * tx + ty * ty + tz * tz;
        if (lenSq == 0) {
            out.vx = -(restitution * vx);
            out.vy = -(restitution * vy);
            out.vz = -(restitution * vz);
            return out;
        }
        // Exact Chaos.exe 0x004f72a8..0x004f7343: x87 evaluates dot & division in
        // extended precision, spills factor32 via `fst DWORD PTR [esp+0x10]` while
        // keeping the unspilled factor on st(0) for vx, then multiplies & subtracts
        // in x87 before each `fstp DWORD PTR [...]`.
        const double dotD = static_cast<double>(tz) * static_cast<double>(vz) +
                            static_cast<double>(tx) * static_cast<double>(vx) +
                            static_cast<double>(static_cast<float>(ty)) * static_cast<double>(vy);
        const double factorD = ((static_cast<double>(restitution) + 1.0) * dotD) / static_cast<double>(lenSq);
        const float factor = static_cast<float>(factorD);
        out.vx = static_cast<float>(factorD * static_cast<double>(tx) - static_cast<double>(vx));
        out.vy = static_cast<float>(static_cast<double>(factor) * static_cast<double>(static_cast<float>(ty)) -
                                    static_cast<double>(vy));
        out.vz = static_cast<float>(static_cast<double>(factor) * static_cast<double>(tz) - static_cast<double>(vz));
        return out;
    }

    std::int32_t nx = 0;
    std::int32_t ny = 0;
    std::int32_t nz = 0;
    for (std::int32_t i = 0; i < count; ++i) {
        const auto ui = static_cast<std::size_t>(i);
        for (std::int32_t j = i + 1; j < count; ++j) {
            const auto uj = static_cast<std::size_t>(j);
            std::int32_t cx = tangY[ui] * tangZ[uj] - tangZ[ui] * tangY[uj];
            std::int32_t cy = tangZ[ui] * tangX[uj] - tangX[ui] * tangZ[uj];
            std::int32_t cz = tangX[ui] * tangY[uj] - tangY[ui] * tangX[uj];
            if (static_cast<float>(cx) * vx + static_cast<float>(cy) * vy + static_cast<float>(cz) * vz > 0.0f) {
                cx = -cx;
                cy = -cy;
                cz = -cz;
            }
            nx += cx;
            ny += cy;
            nz += cz;
        }
    }

    const std::int64_t nLenSq = static_cast<std::int64_t>(nx) * nx +
                                static_cast<std::int64_t>(ny) * ny +
                                static_cast<std::int64_t>(nz) * nz;
    if (nLenSq == 0) {
        out.zeroNormalDegenerate = true;
        out.vx = -(restitution * vx);
        out.vy = -(restitution * vy);
        out.vz = -(restitution * vz);
        return out;
    }
    // Exact Chaos.exe 0x004f7497..0x004f752a: x87 evaluates dot & division in
    // extended precision, spills factor to float32 at 0x004f750c (fstp DWORD),
    // then evaluates `n_i * factor + v_i` in x87 before spilling each component
    // to float32 (0x004f7516/0x004f7522/0x004f752a). Preserving x87 intermediate
    // width avoids SSE2 float32 rounding away sub-ULP excess (e.g. -704 * float(3/11)
    // -> -192.00000572 + 96.0 -> -96.0000076f -> trunc(1474 + vx) = 1377).
    const double dotD = static_cast<double>(nz) * static_cast<double>(vz) +
                        static_cast<double>(nx) * static_cast<double>(vx) +
                        static_cast<double>(static_cast<float>(ny)) * static_cast<double>(vy);
    const float factor = static_cast<float>(
        -((static_cast<double>(restitution) + 1.0) * dotD) / static_cast<double>(nLenSq));
    out.vx = static_cast<float>(static_cast<double>(nx) * static_cast<double>(factor) + static_cast<double>(vx));
    out.vy = static_cast<float>(static_cast<double>(static_cast<float>(ny)) * static_cast<double>(factor) +
                                static_cast<double>(vy));
    out.vz = static_cast<float>(static_cast<double>(nz) * static_cast<double>(factor) + static_cast<double>(vz));
    return out;
}

Pe32RicochetTrajectoryResult pe32ComputeRicochetTrajectory(Pe32IntVec3 prevOpenSub,
                                                           Pe32IntVec3 hitSub,
                                                           Pe32IntVec3 segmentOriginSub,
                                                           Pe32IntVec3 segmentTargetSub,
                                                           std::int32_t mapWidthTiles,
                                                           std::int32_t mapHeightTiles,
                                                           std::int32_t mapDepthTiles,
                                                           const Pe32SubVoxelSolidProbe& isSubSolid,
                                                           float restitution,
                                                           std::int32_t minSubZ,
                                                           bool strictPe32ZeroNormalNan) {
    Pe32RicochetTrajectoryResult out{};
    out.nextStartSub = prevOpenSub;
    out.nextTargetSub = prevOpenSub;
    if (mapWidthTiles <= 0 || mapHeightTiles <= 0 || mapDepthTiles <= 0)
        return out;

    const std::int32_t mapWSub = mapWidthTiles * 32;
    const std::int32_t mapHSub = mapHeightTiles * 32;
    const std::int32_t mapDSub = mapDepthTiles * 16;

    const float inVx = static_cast<float>(pe32TorusSignedDelta(segmentTargetSub.x, segmentOriginSub.x, mapWSub));
    const float inVy = static_cast<float>(pe32TorusSignedDelta(segmentTargetSub.y, segmentOriginSub.y, mapHSub));
    const float inVz = static_cast<float>(segmentTargetSub.z - segmentOriginSub.z);

    // Exact Chaos.exe 0x0048ee5d..0x0048f003: Effect::Bounce copies previousUnits
    // (+0x1ea/+0x1ee/+0x1f2) into units (+0x14/+0x18/+0x1c) BEFORE calling 0x004f6ae0,
    // so 0x004f6ae0 starts its backward/forward 4-subcell ray walk from prevOpenSub.
    (void)hitSub;
    const auto refl = pe32ReflectVelocityOnVoxels(
        prevOpenSub, restitution, inVx, inVy, inVz, mapWidthTiles, mapHeightTiles, mapDepthTiles, isSubSolid, minSubZ);
    // Exact Chaos.exe 0x0048f003..0x0048f008: Effect::Bounce ignores the return
    // value of 0x004f6ae0, so when the voxel walk exits early without reflecting,
    // (vx, vy, vz) remain the unmodified incoming vector and the bounce still
    // projects + re-initializes the ray instead of immediately destroying ET 3.
    if (!refl.reflected && !strictPe32ZeroNormalNan)
        return out;

    if (strictPe32ZeroNormalNan && refl.zeroNormalDegenerate) {
        // Exact Chaos.exe 0x004f7508 -> 0x0048f078..0x0048f0bf (RBF-19):
        // when count >= 2 and summed normal nLenSq == 0, 0x004f7508 divides 0.0 / 0.0
        // yielding NaN for (vx, vy, vz); MSVC6 _ftol(NaN) (0x0059bee0) stores
        // 0x8000000000000000 via fistp qword and returns low dword eax = 0,
        // setting the rebuilt bounce target (+0x38/+0x3c/+0x40) to {0, 0, 0}.
        out.reflected = true;
        out.nextStartSub = prevOpenSub;
        out.nextTargetSub = {0, 0, 0};
        out.reflectedVx = 0.0f;
        out.reflectedVy = 0.0f;
        out.reflectedVz = 0.0f;
        out.surfaceNeighborCount = refl.surfaceNeighborCount;
        return out;
    }

    // Exact 0x0048f008..0x0048f0bf Z-boundary clamp of reflection scale t.
    float t = 1.0f;
    const float startZf = static_cast<float>(prevOpenSub.z);
    if (startZf + refl.vz < 0.0f && refl.vz != 0.0f) {
        t = static_cast<float>(-prevOpenSub.z) / refl.vz;
    } else if (startZf + refl.vz >= static_cast<float>(mapDSub) && refl.vz != 0.0f) {
        t = static_cast<float>(mapDSub - 1 - prevOpenSub.z) / refl.vz;
    }

    auto wrapSub = [](std::int64_t v, std::int32_t span) -> std::int32_t {
        const std::int64_t s = span;
        std::int64_t m = v % s;
        return static_cast<std::int32_t>(m < 0 ? m + s : m);
    };

    // Exact Chaos.exe 0x0048f066..0x0048f0b9: add prevOpenSub in floating point
    // (fiadd [esi+0x2c] / [esi+0x30]) BEFORE _ftol truncation, matching x87 rounding
    // when t * refl.vx / vy is negative and fractional.
    const double nxD = static_cast<double>(prevOpenSub.x) + static_cast<double>(t) * static_cast<double>(refl.vx);
    const double nyD = static_cast<double>(prevOpenSub.y) + static_cast<double>(t) * static_cast<double>(refl.vy);
    const double nzD = static_cast<double>(startZf) + static_cast<double>(t) * static_cast<double>(refl.vz);
    const std::int32_t nextX = wrapSub(static_cast<std::int64_t>(safeTruncI32(nxD)), mapWSub);
    const std::int32_t nextY = wrapSub(static_cast<std::int64_t>(safeTruncI32(nyD)), mapHSub);
    const std::int32_t nextZ = std::clamp(safeTruncI32(nzD), 0, mapDSub - 1);

    out.reflected = true;
    out.nextStartSub = prevOpenSub;
    out.nextTargetSub = {nextX, nextY, nextZ};
    out.reflectedVx = refl.vx;
    out.reflectedVy = refl.vy;
    out.reflectedVz = refl.vz;
    out.surfaceNeighborCount = refl.surfaceNeighborCount;
    return out;
}

} // namespace mnm::game
