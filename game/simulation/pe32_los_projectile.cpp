#include "pe32_los_projectile.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <queue>
#include <unordered_set>
#include <vector>

namespace mnm::game {

const std::array<Pe32IntVec3, 27> kPe32NeighborOffsets27 = {{
    {1, 1, 1},
    {0, -1, 0},
    {1, -1, 0},
    {1, 0, 0},
    {1, 1, 0},
    {0, 1, 0},
    {-1, 1, 0},
    {-1, 0, 0},
    {-1, -1, 0},
    {0, 0, 1},
    {0, -1, 1},
    {1, -1, 1},
    {1, 0, 1},
    {1, 1, 1},
    {0, 1, 1},
    {-1, 1, 1},
    {-1, 0, 1},
    {-1, -1, 1},
    {0, 0, -1},
    {0, -1, -1},
    {1, -1, -1},
    {1, 0, -1},
    {1, 1, -1},
    {0, 1, -1},
    {-1, 1, -1},
    {-1, 0, -1},
    {-1, -1, -1},
}};

namespace {

std::int32_t wrapPositive(std::int32_t v, std::int32_t span) {
    if (span <= 0)
        return v;
    std::int32_t r = v % span;
    if (r < 0)
        r += span;
    return r;
}

} // namespace

// ---------------------------------------------------------------------------
// 1. 3D Toroidal Bresenham / DDA Ray Stepper (0x004df260, 0x004df3a0, 0x004df500)
// ---------------------------------------------------------------------------

Pe32Ray3D Pe32Ray3D::init(std::int32_t x1,
                          std::int32_t y1,
                          std::int32_t z1,
                          std::int32_t x2,
                          std::int32_t y2,
                          std::int32_t z2,
                          std::int32_t mapWidthTiles,
                          std::int32_t mapHeightTiles,
                          std::int32_t scale,
                          std::int32_t* outDist) {
    const std::int32_t wrapW = mapWidthTiles * scale;
    const std::int32_t wrapH = mapHeightTiles * scale;
    if (wrapW > 0) {
        const std::int32_t directX = std::abs(x1 - x2);
        if (directX > std::abs(x1 + wrapW - x2))
            x2 -= wrapW;
        if (directX > std::abs(x1 - wrapW - x2))
            x2 += wrapW;
    }
    if (wrapH > 0) {
        const std::int32_t directY = std::abs(y1 - y2);
        if (directY > std::abs(y1 + wrapH - y2))
            y2 -= wrapH;
        if (directY > std::abs(y1 - wrapH - y2))
            y2 += wrapH;
    }

    Pe32Ray3D r;
    const std::int32_t sx = (x2 >= x1) ? 1 : -1;
    const std::int32_t dx = std::abs(x2 - x1);
    const std::int32_t sy = (y2 >= y1) ? 1 : -1;
    const std::int32_t dy = std::abs(y2 - y1);
    r.diagX = sx;
    r.diagY = sy;

    std::int32_t xyMajor = 0;
    std::int32_t xyMinor = 0;
    if (dx >= dy) {
        xyMajor = dx;
        xyMinor = dy;
        r.straightX = sx;
        r.straightY = 0;
    } else {
        xyMajor = dy;
        xyMinor = dx;
        r.straightX = 0;
        r.straightY = sy;
    }
    r.xyErr = xyMajor;
    r.xyAdd = 2 * xyMajor;
    r.xySub = 2 * xyMinor;

    const std::int32_t sz = (z2 >= z1) ? 1 : -1;
    const std::int32_t dz = std::abs(z2 - z1);
    r.zDiag = sz;

    std::int32_t zMajor = 0;
    std::int32_t zMinor = 0;
    if (dz >= xyMajor) {
        zMajor = dz;
        zMinor = xyMajor;
        r.zStraight = sz;
        r.xyOnStraight = false;
    } else {
        zMajor = xyMajor;
        zMinor = dz;
        r.zStraight = 0;
        r.xyOnStraight = true;
    }
    r.zErr = zMajor;
    r.zAdd = 2 * zMajor;
    r.zSub = 2 * zMinor;

    if (outDist != nullptr)
        *outDist = 0;
    return r;
}

void Pe32Ray3D::step(std::int32_t& x,
                     std::int32_t& y,
                     std::int32_t& z,
                     std::int32_t& dist) {
    zErr -= zSub;
    bool straightBranch = false;
    if (zErr > 0) {
        z += zStraight;
        straightBranch = true;
        if (zStraight != 0)
            ++dist;
    } else {
        zErr += zAdd;
        z += zDiag;
        straightBranch = false;
        if (zDiag != 0)
            ++dist;
    }

    if (!straightBranch || xyOnStraight) {
        xyErr -= xySub;
        if (xyErr > 0) {
            x += straightX;
            y += straightY;
            dist += 2;
        } else {
            xyErr += xyAdd;
            x += diagX;
            y += diagY;
            dist += 3;
        }
    }
}

// ---------------------------------------------------------------------------
// 2. 3D Toroidal Tile & Sub-Tile Range Checks (0x004e1380, 0x004e1400)
// ---------------------------------------------------------------------------

std::int32_t pe32TorusSignedDelta(std::int32_t a, std::int32_t b, std::int32_t span) {
    std::int32_t d = a - b;
    if (span <= 0)
        return d;
    const std::int32_t half = span / 2;
    if (d > half)
        d -= span;
    if (d < -half)
        d += span;
    return d;
}

Pe32TileRangeResult pe32CheckTileRange3D(Pe32IntVec3 a,
                                         Pe32IntVec3 b,
                                         std::int32_t rangeTiles,
                                         std::int32_t mapWidthTiles,
                                         std::int32_t mapHeightTiles) {
    const std::int64_t dxSub = static_cast<std::int64_t>(pe32TorusSignedDelta(a.x, b.x, mapWidthTiles)) * 32;
    const std::int64_t dySub = static_cast<std::int64_t>(pe32TorusSignedDelta(a.y, b.y, mapHeightTiles)) * 32;
    const std::int64_t dzSub = static_cast<std::int64_t>(a.z - b.z) * 16;
    const std::uint64_t distSqTiles =
        static_cast<std::uint64_t>(dxSub * dxSub + dySub * dySub + dzSub * dzSub) >> 10u;
    const std::int32_t distTiles = static_cast<std::int32_t>(
        std::sqrt(static_cast<double>(distSqTiles)));
    const std::int64_t rSq = static_cast<std::int64_t>(rangeTiles) * rangeTiles;
    return {rangeTiles >= 0 && static_cast<std::int64_t>(distSqTiles) <= rSq, distTiles};
}

bool pe32IsWithinSubTileRange3D(Pe32IntVec3 subA,
                                Pe32IntVec3 subB,
                                std::int32_t maxSubRange,
                                std::int32_t mapWidthTiles,
                                std::int32_t mapHeightTiles) {
    const std::int64_t dx = pe32TorusSignedDelta(subA.x, subB.x, mapWidthTiles * 32);
    const std::int64_t dy = pe32TorusSignedDelta(subA.y, subB.y, mapHeightTiles * 32);
    const std::int64_t dz = static_cast<std::int64_t>(subA.z) - subB.z;
    const std::int32_t dist = static_cast<std::int32_t>(
        std::sqrt(static_cast<double>(dx * dx + dy * dy + dz * dz)));
    return dist < maxSubRange;
}

// ---------------------------------------------------------------------------
// 3. 8x8x4 Terrain Voxel Mask (0x004e10e0) & 3D LOS Raymarcher (0x004e14a0)
// ---------------------------------------------------------------------------

bool pe32IsTerrainVoxelSolid(const Pe32VoxelMask32& mask,
                             std::int32_t vx,
                             std::int32_t vy,
                             std::int32_t vz) {
    const std::uint8_t bit = static_cast<std::uint8_t>(0x80u >> (static_cast<std::uint32_t>(vx) & 7u));
    const std::size_t idx =
        static_cast<std::size_t>(((static_cast<std::uint32_t>(vz) & 3u) << 3u) +
                                 (static_cast<std::uint32_t>(vy) & 7u));
    return (mask[idx] & bit) != 0u;
}

bool pe32TraceLineOfSightQuarterSub(Pe32IntVec3 subStart,
                                    Pe32IntVec3 subEnd,
                                    std::int32_t maxSubRange,
                                    std::int32_t mapWidthTiles,
                                    std::int32_t mapHeightTiles,
                                    const Pe32VoxelSolidProbe& isVoxelBlocked,
                                    const Pe32MistProbe& hasMist,
                                    bool ignoreMist,
                                    std::int32_t mistPenalty) {
    const std::int32_t wSub = mapWidthTiles << 5;
    const std::int32_t hSub = mapHeightTiles << 5;
    const std::int32_t sx1 = wrapPositive(subStart.x, wSub);
    const std::int32_t sy1 = wrapPositive(subStart.y, hSub);
    const std::int32_t sx2 = wrapPositive(subEnd.x, wSub);
    const std::int32_t sy2 = wrapPositive(subEnd.y, hSub);

    const std::int32_t x1 = sx1 >> 2;
    const std::int32_t y1 = sy1 >> 2;
    const std::int32_t z1 = subStart.z >> 2;
    const std::int32_t x2 = sx2 >> 2;
    const std::int32_t y2 = sy2 >> 2;
    const std::int32_t z2 = subEnd.z >> 2;

    if (x1 == x2 && y1 == y2 && z1 == z2)
        return true;

    const std::int32_t budget = maxSubRange >> 1;
    if (budget <= 0)
        return false;

    const std::int32_t wQ = wSub >> 2;
    const std::int32_t hQ = hSub >> 2;

    std::int32_t dist = 0;
    Pe32Ray3D ray = Pe32Ray3D::init(x1, y1, z1, x2, y2, z2, mapWidthTiles, mapHeightTiles, 8, &dist);
    std::int32_t x = x1;
    std::int32_t y = y1;
    std::int32_t z = z1;
    std::int32_t curTx = x >> 3;
    std::int32_t curTy = y >> 3;
    std::int32_t curTz = z >> 2;

    for (;;) {
        ray.step(x, y, z, dist);
        if (wQ > 0) {
            if (x < 0)
                x += wQ;
            else if (x >= wQ)
                x -= wQ;
        }
        if (hQ > 0) {
            if (y < 0)
                y += hQ;
            else if (y >= hQ)
                y -= hQ;
        }

        const std::int32_t tx = x >> 3;
        const std::int32_t ty = y >> 3;
        const std::int32_t tz = z >> 2;
        if (tx != curTx || ty != curTy || tz != curTz) {
            curTx = tx;
            curTy = ty;
            curTz = tz;
            if (!ignoreMist && hasMist && hasMist(tx, ty, tz))
                dist += mistPenalty;
        }

        if (x == x2 && y == y2 && z == z2)
            return true;
        if (isVoxelBlocked && isVoxelBlocked(tx, ty, tz, x & 7, y & 7, z & 3))
            return false;
        if (dist >= budget)
            return false;
    }
}

// ---------------------------------------------------------------------------
// 4. Creature 3D Hitbox (0x004e1200, 0x004e1260)
// ---------------------------------------------------------------------------

Pe32CreatureHitbox Pe32CreatureHitbox::init(std::int32_t heightTiles, bool isBig) {
    Pe32CreatureHitbox hb;
    hb.heightTiles = heightTiles;
    if (isBig) {
        hb.rows = {
            0x0000u, 0x0000u, 0x3FFCu, 0x3FFCu,
            0x3FFCu, 0x3FFCu, 0x3FFCu, 0x3FFCu,
            0x3FFCu, 0x3FFCu, 0x3FFCu, 0x3FFCu,
            0x3FFCu, 0x3FFCu, 0x0000u, 0x0000u,
        };
    } else {
        hb.rows = {
            0x1800u, 0x3C00u, 0x7E00u, 0xFF00u,
            0xFF00u, 0x7E00u, 0x3C00u, 0x1800u,
            0x0000u, 0x0000u, 0x0000u, 0x0000u,
            0x0000u, 0x0000u, 0x0000u, 0x0000u,
        };
    }
    return hb;
}

bool Pe32CreatureHitbox::contains(std::int32_t dx, std::int32_t dy, std::int32_t dz) const {
    if (dx < 0 || dx >= 64 || dy < 0 || dy >= 64 || dz < 0 || dz >= (heightTiles << 4))
        return false;
    const std::uint16_t bit = static_cast<std::uint16_t>(0x8000u >> static_cast<std::uint32_t>(dx >> 2));
    return (rows[static_cast<std::size_t>(dy >> 2)] & bit) != 0u;
}

// ---------------------------------------------------------------------------
// 5. Linear & Parabolic Ballistic Projectiles (0x004883f0..0x004891f4, 0x004e1db0)
// ---------------------------------------------------------------------------

namespace {

std::int32_t parabolaMidHeight4e35a0(std::int32_t z0,
                                     std::int32_t d,
                                     std::int32_t zObs,
                                     std::int32_t dTotal,
                                     std::int32_t z1) noexcept {
    if (d <= 0)
        return (zObs > z0) ? 0x7ffffffe : -0x7fffffff;
    if (d >= dTotal)
        return (zObs > z1) ? 0x7ffffffe : -0x7fffffff;
    const std::int64_t m = dTotal / 2;
    const std::int64_t dd = d;
    const std::int64_t dt = dTotal;
    const std::int64_t denom1 = (dd - dt) * dd;
    const std::int64_t denom2 = (dt - dd) * dt;
    const std::int64_t denom3 = dd * dt;
    if (denom1 == 0 || denom2 == 0 || denom3 == 0)
        return 0x7ffffffe;
    const std::int64_t t1 = ((m - dt) * m * zObs) / denom1;
    const std::int64_t t2 = ((m - dd) * m * z1) / denom2;
    const std::int64_t t3 = ((m - dd) * (m - dt) * z0) / denom3;
    const std::int64_t sum = t1 + t2 + t3;
    if (sum > 0x7ffffffeLL)
        return 0x7ffffffe;
    if (sum < -0x7fffffffLL)
        return -0x7fffffff;
    return static_cast<std::int32_t>(sum);
}

void markArcBlocked4e33a0(std::vector<std::uint8_t>& blocked,
                          std::int32_t maxZPx,
                          std::int32_t z,
                          std::int32_t h,
                          std::int32_t z0,
                          std::int32_t z1,
                          std::int32_t d0,
                          std::int32_t d1,
                          std::int32_t dTotal) noexcept {
    const std::int32_t zHi = z + h;
    const std::int32_t p0 = parabolaMidHeight4e35a0(z0, d0, z, dTotal, z1);
    const std::int32_t p1 = parabolaMidHeight4e35a0(z0, d1, z, dTotal, z1);
    const std::int32_t p2 = parabolaMidHeight4e35a0(z0, d0, zHi, dTotal, z1);
    const std::int32_t p3 = parabolaMidHeight4e35a0(z0, d1, zHi, dTotal, z1);
    std::int32_t lo = std::min(std::min(p0, p1), std::min(p2, p3));
    if (lo < 0)
        lo = 0;
    std::int32_t hi = std::max(std::max(p0, p1), std::max(p2, p3)) + 1;
    if (hi > maxZPx)
        hi = maxZPx;
    for (std::int32_t idx = lo; idx < hi; ++idx)
        blocked[static_cast<std::size_t>(idx)] = 1u;
}

} // namespace

bool pe32ApplyMovingCasterVelocityLead(float& vx,
                                       float& vy,
                                       float& vz,
                                       const Pe32MovingCasterLeadInput& lead) noexcept {
    // Exact 0x004e327f..0x004e3380: only applies when casterAction (+0x5fc) == 2.
    if (lead.casterAction != 2 || lead.motionSpeed <= 0)
        return false;
    // Exact 0x004e2d2a / 0x004e3318 -> 0x004eaca0(dx, dy, dz) -> 0x004eac10(2*dx, 2*dy, dz):
    // doubles XY deltas before octagonal 3D metric (2*max + mid + min).
    const std::int32_t dx = std::abs(pe32TorusSignedDelta(
        lead.nextWaypoint.x, lead.casterTile.x, lead.mapWidthTiles));
    const std::int32_t dy = std::abs(pe32TorusSignedDelta(
        lead.nextWaypoint.y, lead.casterTile.y, lead.mapHeightTiles));
    const std::int32_t dz = std::abs(lead.nextWaypoint.z - lead.casterTile.z);
    std::array<std::int32_t, 3> sorted{{dx * 2, dy * 2, dz}};
    std::sort(sorted.begin(), sorted.end());
    const std::int32_t dist = 2 * sorted[2] + sorted[1] + sorted[0];
    if (dist <= 0)
        return false;
    // Exact 0x004e32a8 / 0x004e331d..0x004e3338:
    // scale = float(motionSpeed << 2) / float((dist * 9) << 3) = (motionSpeed * 4) / (dist * 72).
    const float scale =
        static_cast<float>(lead.motionSpeed * 4) / static_cast<float>(dist * 72);
    vx += scale * static_cast<float>(lead.nextWaypoint.x - lead.casterTile.x);
    vy += scale * static_cast<float>(lead.nextWaypoint.y - lead.casterTile.y);
    vz += scale * static_cast<float>(lead.nextWaypoint.z - lead.casterTile.z);
    return true;
}

Pe32BallisticLaunchSolution pe32SolveBallisticThrowVelocity(
    Pe32IntVec3 startSub,
    Pe32IntVec3 targetSub,
    std::int32_t speed,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles,
    std::int32_t mapDepthTiles,
    const Pe32VoxelSolidProbe& isVoxelBlocked,
    bool fineCheck,
    float gravity,
    const Pe32MovingCasterLeadInput* movingLead,
    const Pe32BallisticCreatureProbe& isCreatureBlocking) {
    Pe32BallisticLaunchSolution out{};
    if (speed <= 0 || mapWidthTiles <= 0 || mapHeightTiles <= 0 || mapDepthTiles <= 0 ||
        gravity <= 0.0f) {
        return out;
    }

    const std::int32_t fineW = mapWidthTiles << 5;
    const std::int32_t fineH = mapHeightTiles << 5;
    const std::int32_t maxZPx = std::min<std::int32_t>(mapDepthTiles << 4, 1024);
    const std::int32_t sx = wrapPositive(startSub.x, fineW);
    const std::int32_t sy = wrapPositive(startSub.y, fineH);
    const std::int32_t sz = std::clamp<std::int32_t>(startSub.z, 0, maxZPx - 1);
    const std::int32_t tx = wrapPositive(targetSub.x, fineW);
    const std::int32_t ty = wrapPositive(targetSub.y, fineH);
    const std::int32_t tz = std::clamp<std::int32_t>(targetSub.z, 0, maxZPx - 1);

    const std::int32_t dx = pe32TorusSignedDelta(tx, sx, fineW);
    const std::int32_t dy = pe32TorusSignedDelta(ty, sy, fineH);
    const std::int32_t speedSq = speed * speed;

    // Exact 0x004e2e70 vertical-only throw when start and target share XY:
    // check both terrain 8x8x4 voxels and intervening creature hitboxes (G03/G04/G05).
    if (dx == 0 && dy == 0) {
        bool blocked = false;
        const std::int32_t zMin = std::min(sz, tz);
        const std::int32_t zMax = std::max(sz, tz);
        const std::int32_t cx = sx >> 5;
        const std::int32_t cy = sy >> 5;
        if (isCreatureBlocking) {
            const std::int32_t zCellMin = std::max<std::int32_t>(0, zMin >> 4);
            const std::int32_t zCellMax = std::min<std::int32_t>(mapDepthTiles - 1, zMax >> 4);
            for (std::int32_t cz = zCellMin; cz <= zCellMax && !blocked; ++cz) {
                isCreatureBlocking(
                    cx, cy, cz, sx, sy, fineCheck,
                    [&](std::int32_t lo, std::int32_t len) {
                        if (len > 0 && lo <= zMax && (lo + len) > zMin)
                            blocked = true;
                    });
            }
        }
        if (!blocked && isVoxelBlocked) {
            const std::int32_t vx = (sx >> 2) & 7;
            const std::int32_t vy = (sy >> 2) & 7;
            for (std::int32_t zi = (zMin & ~3); zi <= zMax; zi += 4) {
                const std::int32_t cz = zi >> 4;
                if (cz == (tz >> 4) && cx == (tx >> 5) && cy == (ty >> 5))
                    continue;
                if (cz >= 0 && cz < mapDepthTiles &&
                    isVoxelBlocked(cx, cy, cz, vx, vy, (zi >> 2) & 3)) {
                    blocked = true;
                    break;
                }
            }
        }
        const std::int32_t reqV2 = static_cast<std::int32_t>(
            static_cast<double>(tz - sz) * static_cast<double>(gravity) * 2.0);
        out.clear = !blocked && (reqV2 < speedSq);
        if (tz > sz) {
            const double req = std::max(0.0, static_cast<double>(tz - sz) * static_cast<double>(gravity) * 2.0);
            out.vz = static_cast<float>(std::min(static_cast<double>(speed), std::sqrt(req) + 0.5));
        } else {
            out.vz = -static_cast<float>(std::min<std::int32_t>(speed, 4));
        }
        out.apexHeight = std::max(sz, tz);
        if (movingLead && out.clear)
            (void)pe32ApplyMovingCasterVelocityLead(out.vx, out.vy, out.vz, *movingLead);
        return out;
    }

    const std::int32_t step = fineCheck ? 4 : 32;
    const std::int32_t signX = (dx < 0) ? -1 : 1;
    const std::int32_t signY = (dy < 0) ? -1 : 1;
    const std::int32_t stepX = signX * step;
    const std::int32_t stepY = signY * step;
    const double dXY = std::sqrt(static_cast<double>(dx) * dx + static_cast<double>(dy) * dy);
    const float distXYF = static_cast<float>(dXY);
    const std::int32_t dInt = std::max<std::int32_t>(1, static_cast<std::int32_t>(distXYF));

    std::vector<std::uint8_t> arcBlocked(static_cast<std::size_t>(maxZPx), 0u);

    if (isVoxelBlocked || isCreatureBlocking) {
        std::int32_t xCrossX = 0, xCrossY = 0;
        std::int32_t yCrossX = 0, yCrossY = 0;

        if (dx != 0) {
            const std::int32_t q = (dx > 0) ? (sx / step) : (sx / step + 1);
            xCrossX = wrapPositive(q * step, fineW);
            xCrossY = wrapPositive(
                static_cast<std::int32_t>(
                    (static_cast<std::int64_t>(pe32TorusSignedDelta(xCrossX, sx, fineW)) * dy) / dx) + sy,
                fineH);
        }
        if (dy != 0) {
            const std::int32_t q = (dy > 0) ? (sy / step) : (sy / step + 1);
            yCrossY = wrapPositive(q * step, fineH);
            yCrossX = wrapPositive(
                static_cast<std::int32_t>(
                    (static_cast<std::int64_t>(pe32TorusSignedDelta(yCrossY, sy, fineH)) * dx) / dy) + sx,
                fineW);
        }

        std::int32_t curPtX = 0, curPtY = 0;
        if (dy != 0) {
            if (dx != 0) {
                const std::int32_t mY =
                    pe32TorusSignedDelta(yCrossX, sx, fineW) * signX +
                    pe32TorusSignedDelta(yCrossY, sy, fineH) * signY;
                const std::int32_t mX =
                    pe32TorusSignedDelta(xCrossX, sx, fineW) * signX +
                    pe32TorusSignedDelta(xCrossY, sy, fineH) * signY;
                if (mX > mY) {
                    curPtX = xCrossX;
                    curPtY = xCrossY;
                } else {
                    curPtX = yCrossX;
                    curPtY = yCrossY;
                }
            } else {
                curPtX = yCrossX;
                curPtY = yCrossY;
            }
        } else {
            curPtX = xCrossX;
            curPtY = xCrossY;
        }

        if (dx != 0) {
            xCrossX = wrapPositive(xCrossX + stepX, fineW);
            xCrossY = wrapPositive(
                static_cast<std::int32_t>(
                    (static_cast<std::int64_t>(pe32TorusSignedDelta(xCrossX, sx, fineW)) * dy) / dx) + sy,
                fineH);
        }
        if (dy != 0) {
            yCrossY = wrapPositive(yCrossY + stepY, fineH);
            yCrossX = wrapPositive(
                static_cast<std::int32_t>(
                    (static_cast<std::int64_t>(pe32TorusSignedDelta(yCrossY, sy, fineH)) * dx) / dy) + sx,
                fineW);
        }

        std::int32_t nextGx = wrapPositive((sx / step) * step, fineW);
        std::int32_t nextGy = wrapPositive((sy / step) * step, fineH);
        const std::int32_t endGx = (tx / step) * step;
        const std::int32_t endGy = (ty / step) * step;
        const std::int32_t absDx = dx < 0 ? -dx : dx;
        const std::int32_t absDy = dy < 0 ? -dy : dy;
        const std::int32_t maxIters = (fineW + fineH) / step + 16;

        for (std::int32_t iter = 0; iter < maxIters; ++iter) {
            const std::int32_t prevPtX = curPtX;
            const std::int32_t prevPtY = curPtY;
            const std::int32_t cellGx = nextGx;
            const std::int32_t cellGy = nextGy;

            bool stepAlongX = false;
            if (dy == 0) {
                stepAlongX = true;
            } else if (dx == 0) {
                stepAlongX = false;
            } else if (cellGy == endGy) {
                stepAlongX = true;
            } else if (cellGx == endGx) {
                stepAlongX = false;
            } else {
                const std::int32_t mX =
                    pe32TorusSignedDelta(xCrossX, sx, fineW) * signX +
                    pe32TorusSignedDelta(xCrossY, sy, fineH) * signY;
                const std::int32_t mY =
                    pe32TorusSignedDelta(yCrossX, sx, fineW) * signX +
                    pe32TorusSignedDelta(yCrossY, sy, fineH) * signY;
                stepAlongX = (mX < mY);
            }

            if (stepAlongX) {
                curPtX = xCrossX;
                curPtY = xCrossY;
                xCrossX = wrapPositive(xCrossX + stepX, fineW);
                xCrossY = wrapPositive(
                    static_cast<std::int32_t>(
                        (static_cast<std::int64_t>(pe32TorusSignedDelta(xCrossX, sx, fineW)) * dy) / dx) + sy,
                    fineH);
                nextGx = wrapPositive(cellGx + stepX, fineW);
            } else {
                curPtX = yCrossX;
                curPtY = yCrossY;
                yCrossY = wrapPositive(yCrossY + stepY, fineH);
                yCrossX = wrapPositive(
                    static_cast<std::int32_t>(
                        (static_cast<std::int64_t>(pe32TorusSignedDelta(yCrossY, sy, fineH)) * dx) / dy) + sx,
                    fineW);
                nextGy = wrapPositive(cellGy + stepY, fineH);
            }

            std::int32_t d0 = 0, d1 = 0;
            if (absDx >= absDy) {
                const double fDx = static_cast<double>(dx);
                d0 = static_cast<std::int32_t>(
                    (static_cast<double>(pe32TorusSignedDelta(prevPtX, sx, fineW)) *
                     static_cast<double>(distXYF)) / fDx);
                d1 = static_cast<std::int32_t>(
                    (static_cast<double>(pe32TorusSignedDelta(curPtX, sx, fineW)) *
                     static_cast<double>(distXYF)) / fDx);
            } else {
                const double fDy = static_cast<double>(dy);
                d0 = static_cast<std::int32_t>(
                    (static_cast<double>(pe32TorusSignedDelta(prevPtY, sy, fineH)) *
                     static_cast<double>(distXYF)) / fDy);
                d1 = static_cast<std::int32_t>(
                    (static_cast<double>(pe32TorusSignedDelta(curPtY, sy, fineH)) *
                     static_cast<double>(distXYF)) / fDy);
            }

            const std::int32_t cx = cellGx >> 5;
            const std::int32_t cy = cellGy >> 5;
            const std::int32_t vx = (cellGx >> 2) & 7;
            const std::int32_t vy = (cellGy >> 2) & 7;
            const std::int32_t startCx = sx >> 5;
            const std::int32_t startCy = sy >> 5;
            const std::int32_t startCz = sz >> 4;
            const std::int32_t startVx = (sx >> 2) & 7;
            const std::int32_t startVy = (sy >> 2) & 7;
            const std::int32_t startVz = (sz >> 2) & 3;

            for (std::int32_t zPx = 0, zCell = 0; zPx < maxZPx; zPx += 16, ++zCell) {
                // Exact Chaos.exe 0x004e2642..0x004e289f: check creature occupancy BEFORE
                // the terrain sameTargetCell skip (a creature standing on a ground-targeted
                // tile still blocks throws aimed at the lower floor Z when its aim center
                // lies in a different Z slice).
                if (isCreatureBlocking) {
                    isCreatureBlocking(
                        cx, cy, zCell, cellGx, cellGy, fineCheck,
                        [&](std::int32_t zStartPx, std::int32_t zHeightPx) {
                            markArcBlocked4e33a0(
                                arcBlocked, maxZPx, zStartPx, zHeightPx, sz, tz, d0, d1, dInt);
                        });
                }
                const bool sameTargetCell =
                    ((cellGx ^ tx) & ~31) == 0 &&
                    ((cellGy ^ ty) & ~31) == 0 &&
                    ((zPx ^ tz) & ~15) == 0;
                if (sameTargetCell || !isVoxelBlocked)
                    continue;
                if (fineCheck) {
                    for (std::int32_t zi = zPx; zi < zPx + 16; zi += 4) {
                        const std::int32_t vz = (zi >> 2) & 3;
                        if (cx == startCx && cy == startCy && zCell == startCz &&
                            vx == startVx && vy == startVy && vz == startVz) {
                            continue;
                        }
                        if (isVoxelBlocked(cx, cy, zCell, vx, vy, vz)) {
                            markArcBlocked4e33a0(arcBlocked, maxZPx, zi, 4, sz, tz, d0, d1, dInt);
                        }
                    }
                } else {
                    if (isVoxelBlocked(cx, cy, zCell, vx, vy, 0)) {
                        markArcBlocked4e33a0(arcBlocked, maxZPx, zPx, 16, sz, tz, d0, d1, dInt);
                    }
                }
            }

            if (cellGx == endGx && cellGy == endGy)
                break;
        }
    }

    // Exact ballistic launch velocity sweep (0x004e29f4..0x004e2c45).
    const double fSz = static_cast<double>(sz);
    const double fTz = static_cast<double>(tz);
    const float fTzSp = static_cast<float>(fTz);
    const double fD = static_cast<double>(distXYF);
    const double fHD = fD * static_cast<double>(0.5f);
    const double fDiff = fD - fHD;
    const float sp9c = static_cast<float>(fHD * fDiff);
    const float sp98 = static_cast<float>(fD / static_cast<double>(sp9c));
    const float sp64Init = static_cast<float>(fD * fHD);
    const float sp54 = static_cast<float>(fD * fDiff);
    const float spA8 = static_cast<float>(
        -((fD + fHD) * fSz / static_cast<double>(sp64Init)) -
        (static_cast<double>(fTzSp) * fHD / static_cast<double>(sp54)));
    const double g = static_cast<double>(gravity);
    const float sp4c = static_cast<float>(
        g * static_cast<double>(sp98) * static_cast<double>(sp98) * 0.5);
    const float sp48 = static_cast<float>(
        static_cast<double>(spA8) * static_cast<double>(sp98) * g);
    const float sp44 = static_cast<float>(
        (static_cast<double>(spA8) * static_cast<double>(spA8) + 1.0) * g * 0.5);
    const float sp50 = static_cast<float>(1.0 / static_cast<double>(sp9c));
    const float sp64 = static_cast<float>(
        -(fSz / static_cast<double>(sp64Init)) -
        (static_cast<double>(fTzSp) / static_cast<double>(sp54)));

    std::int32_t bestH = -1;
    std::int32_t bestBlockedVsq = -1;
    bool foundClear = false;

    for (std::int32_t h = 0; h < maxZPx; ++h) {
        const double dh = static_cast<double>(h);
        const double curv = static_cast<double>(sp50) * dh + static_cast<double>(sp64);
        if (curv <= 0.0)
            continue;
        const double num =
            (static_cast<double>(sp4c) * dh + static_cast<double>(sp48)) * dh +
            static_cast<double>(sp44);
        const double vSqF = num / curv;
        if (speedSq <= 0 || !std::isfinite(vSqF) || vSqF <= -1.0 ||
            vSqF >= static_cast<double>(speedSq)) {
            continue;
        }
        const std::int32_t vSq = static_cast<std::int32_t>(vSqF);
        if (vSq >= 0 && vSq < speedSq) {
            if (arcBlocked[static_cast<std::size_t>(h)] == 0u) {
                bestH = h;
                foundClear = true;
                break;
            }
            if (vSq > bestBlockedVsq) {
                bestBlockedVsq = vSq;
                bestH = h;
            }
        }
    }

    if (bestH != -1) {
        const double dh = static_cast<double>(bestH);
        const double curv = static_cast<double>(sp50) * dh + static_cast<double>(sp64);
        const double vh = std::sqrt((0.5 * g) / curv);
        const double initSlope = static_cast<double>(sp98) * dh + static_cast<double>(spA8);
        const double vzSign = (initSlope <= 0.0) ? -1.0 : 1.0;
        const double vzSq =
            (((static_cast<double>(sp4c) * dh + static_cast<double>(sp48)) * dh +
              static_cast<double>(sp44)) - 0.5 * g) / curv;
        out.clear = foundClear;
        out.vx = static_cast<float>((static_cast<double>(dx) * vh) / fD);
        out.vy = static_cast<float>((static_cast<double>(dy) * vh) / fD);
        out.vz = static_cast<float>(vzSign * std::sqrt(std::max(0.0, vzSq)));
        out.apexHeight = bestH;
        if (movingLead)
            pe32ApplyMovingCasterVelocityLead(out.vx, out.vy, out.vz, *movingLead);
        return out;
    }

    // Exact 0x004e2e1c..0x004e2e60 fallback: 45-degree max-range launch.
    const double v45 = std::sqrt(static_cast<double>(speedSq / 2));
    out.clear = false;
    out.vx = static_cast<float>((static_cast<double>(dx) * v45) / fD);
    out.vy = static_cast<float>((static_cast<double>(dy) * v45) / fD);
    out.vz = static_cast<float>(v45);
    out.apexHeight = -1;
    if (movingLead)
        pe32ApplyMovingCasterVelocityLead(out.vx, out.vy, out.vz, *movingLead);
    return out;
}

Pe32BallisticArcStep pe32EvalBallisticArcStep(Pe32IntVec3 originSub,
                                              float vx,
                                              float vy,
                                              float vz,
                                              std::int32_t flightTick,
                                              std::int32_t mapDepthTiles,
                                              float gravity,
                                              float pitchScale) {
    const double t = static_cast<double>(flightTick);
    const std::int32_t nx = static_cast<std::int32_t>(static_cast<double>(originSub.x) + static_cast<double>(vx) * t);
    const std::int32_t ny = static_cast<std::int32_t>(static_cast<double>(originSub.y) + static_cast<double>(vy) * t);
    const std::int32_t nz = static_cast<std::int32_t>(
        static_cast<double>(originSub.z) + static_cast<double>(vz) * t -
        0.5 * static_cast<double>(gravity) * t * t);

    const bool outZ = (nz < 0) || (nz >= (mapDepthTiles << 4));
    const double vzT = static_cast<double>(vz) - static_cast<double>(gravity) * t;
    const double horiz = std::sqrt(static_cast<double>(vx) * vx + static_cast<double>(vy) * vy);
    const double pitch = std::atan2(vzT, horiz);
    const std::int32_t rawIdx = 2 - static_cast<std::int32_t>(std::floor(pitch * static_cast<double>(pitchScale) + 0.5));
    const std::int32_t pitchFrame = std::clamp<std::int32_t>(rawIdx, 0, 4);
    return {{nx, ny, nz}, pitchFrame, outZ};
}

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
    std::int32_t effectType,
    const Pe32Type35TerrainHitFn& onType35TerrainHit) {
    const std::int32_t wSub = mapWidthTiles << 5;
    const std::int32_t hSub = mapHeightTiles << 5;
    const std::int32_t dSub = mapDepthTiles << 4;

    std::int32_t x = wrapPositive(startSub.x, wSub);
    std::int32_t y = wrapPositive(startSub.y, hSub);
    std::int32_t z = startSub.z;
    const std::int32_t txEnd = wrapPositive(targetSub.x, wSub);
    const std::int32_t tyEnd = wrapPositive(targetSub.y, hSub);
    const std::int32_t tzEnd = targetSub.z;

    std::int32_t dist = initialDist;
    std::int32_t dummy = 0;
    Pe32Ray3D ray = Pe32Ray3D::init(x, y, z, txEnd, tyEnd, tzEnd, mapWidthTiles, mapHeightTiles, 32, &dummy);

    for (std::int32_t stepIdx = 0; stepIdx < maxSteps; ++stepIdx) {
        ray.step(x, y, z, dist);
        if (z < 0 || z >= dSub)
            return {Pe32ProjectileOutcome::OutOfZBounds, {x, y, z}, -1, dist};

        if (wSub > 0) {
            if (x < 0)
                x += wSub;
            else if (x >= wSub)
                x -= wSub;
        }
        if (hSub > 0) {
            if (y < 0)
                y += hSub;
            else if (y >= hSub)
                y -= hSub;
        }

        const std::int32_t tx = x >> 5;
        const std::int32_t ty = y >> 5;
        const std::int32_t tz = z >> 4;
        const std::int32_t vx = (x >> 2) & 7;
        const std::int32_t vy = (y >> 2) & 7;
        const std::int32_t vz = (z >> 2) & 3;

        if (isVoxelBlocked && isVoxelBlocked(tx, ty, tz, vx, vy, vz)) {
            // Exact 0x00488995: effectType == 0x23 (35) invokes 0x48ecf0 terrain-damage
            // callback and continues sweeping if the tile was cleared (WORD [tile] == 0).
            if (effectType == 0x23 && onType35TerrainHit && onType35TerrainHit(tx, ty, tz)) {
                // Tile destroyed to air -> continue flight.
            } else {
                return {Pe32ProjectileOutcome::HitTerrain, {x, y, z}, -1, dist};
            }
        }

        // Creature collision (0x004889fc..0x00488a50): skipped for SPELL_68 (0x44);
        // skips caster unless SPELL_34 (0x22); skips species 0x1b.
        if (spellId != 0x44 && targets != nullptr) {
            for (std::size_t i = 0; i < targetCount; ++i) {
                const Pe32ProjectileTarget& cand = targets[i];
                if (cand.speciesId == 0x1b)
                    continue;
                if (cand.creatureId == casterId && spellId != 0x22)
                    continue;
                if (cand.hitbox.contains(x - cand.subPos.x, y - cand.subPos.y, z - cand.subPos.z))
                    return {Pe32ProjectileOutcome::HitCreature, {x, y, z}, cand.creatureId, dist};
            }
        }

        if (x == txEnd && y == tyEnd && z == tzEnd)
            return {Pe32ProjectileOutcome::InFlight, {x, y, z}, -1, dist};

        // Exact 0x00488b2f..0x00488b53 range limit: (dist / 2) > spellRange + 32,
        // except SPELL_3 (0x03), SPELL_23 (0x17), SPELL_71 (0x47).
        if (spellId != 0x03 && spellId != 0x17 && spellId != 0x47) {
            if ((dist / 2) > (spellSubRange + 32))
                return {Pe32ProjectileOutcome::RangeExceeded, {x, y, z}, -1, dist};
        }
    }

    return {Pe32ProjectileOutcome::InFlight, {x, y, z}, -1, dist};
}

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
    std::size_t targetCount) {
    Pe32VerticalDropResult out{};
    out.returnCode = 2;
    out.finalSubPos = startSub;
    if (steps <= 0 || mapWidthTiles <= 0 || mapHeightTiles <= 0 || mapDepthTiles <= 0)
        return out;

    std::int32_t curX = wrapPositive(startSub.x, mapWidthTiles << 5);
    std::int32_t curY = wrapPositive(startSub.y, mapHeightTiles << 5);
    std::int32_t curZ = startSub.z;
    std::int32_t curCellZ = curZ >> 4;
    std::int32_t cachedQuarterZ = -1;

    auto gatherCandidates = [&](std::int32_t cx, std::int32_t cy, std::int32_t cz,
                                std::array<const Pe32ProjectileTarget*, 27>& cands) {
        cands.fill(nullptr);
        if (!probeCell || !targets || targetCount == 0u)
            return;
        for (std::size_t n = 0u; n < 27u; ++n) {
            // Exact 0x00488e6d..0x00488e77: slot n == 0 inspects current cell (0, 0, 0);
            // slots 1..26 index kPe32NeighborOffsets27[n] (0x005e1780).
            const Pe32IntVec3 off = (n == 0u) ? Pe32IntVec3{0, 0, 0} : kPe32NeighborOffsets27[n];
            const std::int32_t nz = cz + off.z;
            if (nz < 0 || nz >= mapDepthTiles)
                continue;
            const std::int32_t nx = wrapPositive(cx + off.x, mapWidthTiles);
            const std::int32_t ny = wrapPositive(cy + off.y, mapHeightTiles);
            const auto info = probeCell(nx, ny, nz);
            // G01 (0x00488cc5): skip unoccupied neighbor tile.
            if (info.occupant == 0xffffu)
                continue;
            const std::int32_t occ = static_cast<std::int32_t>(info.occupant);
            // G02 (0x00488cd1): skip caster self-hit.
            if (occ == casterId)
                continue;
            for (std::size_t ti = 0u; ti < targetCount; ++ti) {
                if (targets[ti].creatureId == occ) {
                    cands[n] = &targets[ti];
                    break;
                }
            }
        }
    };

    const std::int32_t cellX = curX >> 5;
    const std::int32_t cellY = curY >> 5;
    const std::int32_t vx = (curX >> 2) & 7;
    const std::int32_t vy = (curY >> 2) & 7;
    std::array<const Pe32ProjectileTarget*, 27> cands{};
    gatherCandidates(cellX, cellY, curCellZ, cands);

    for (std::int32_t st = 0; st < steps; ++st) {
        --curZ;
        out.finalSubPos = {curX, curY, curZ};
        if (curZ < 0) {
            out.hitCreatureId = -1;
            out.returnCode = 1;
            return out;
        }
        const std::int32_t newCellZ = curZ >> 4;
        if (newCellZ != curCellZ) {
            curCellZ = newCellZ;
            if (curCellZ < 0 || curCellZ >= mapDepthTiles) {
                out.hitCreatureId = -1;
                out.returnCode = 1;
                return out;
            }
            // G05 (0x00488ddd): relink destination cell unless tile[+0xb] & 0x40.
            if (probeCell) {
                const auto dest = probeCell(cellX, cellY, curCellZ);
                if ((dest.flags0b & 0x40u) != 0u)
                    out.skippedRelinkOnWall40 = true;
                else
                    out.relinkedCell = true;
            }
            gatherCandidates(cellX, cellY, curCellZ, cands);
        }

        // G06 (0x00488f96 / 0x00488fa6): quarter-Z terrain solidity + 0x40 wall flag.
        const std::int32_t qz = (curZ >> 2) & 3;
        if (qz != cachedQuarterZ) {
            if (probeCell) {
                const auto curCell = probeCell(cellX, cellY, curCellZ);
                if (curCell.tileId != 0u) {
                    const bool solid = isVoxelSolid
                        ? isVoxelSolid(cellX, cellY, curCellZ, vx, vy, qz)
                        : true;
                    if (solid || (curCell.flags0b & 0x40u) != 0u) {
                        out.hitCreatureId = -1;
                        out.returnCode = 1;
                        return out;
                    }
                }
            }
            cachedQuarterZ = qz;
        }

        // 27-slot creature hitbox sweep (0x00488fb8..0x00489012).
        for (std::size_t n = 0u; n < 27u; ++n) {
            const Pe32ProjectileTarget* cand = cands[n];
            if (!cand)
                continue;
            if (cand->hitbox.contains(curX - cand->subPos.x,
                                      curY - cand->subPos.y,
                                      curZ - cand->subPos.z)) {
                out.hitCreatureId = cand->creatureId;
                if (std::find(out.hitCreatures.begin(), out.hitCreatures.end(),
                              cand->creatureId) == out.hitCreatures.end()) {
                    out.hitCreatures.push_back(cand->creatureId);
                }
                // G08 (0x00489008): mode != 3 stops immediately (ret=0);
                // mode == 3 records retCode=0 and continues remaining sub-steps.
                if (mode != 3) {
                    out.returnCode = 0;
                    return out;
                }
                out.returnCode = 0;
                break;
            }
        }
    }

    return out;
}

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
    const std::int32_t kx = (dx < 0) ? -pushTiles : ((dx > 0) ? pushTiles : 0);
    const std::int32_t ky = (dy < 0) ? -pushTiles : ((dy > 0) ? pushTiles : 0);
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
    std::int32_t dx = std::abs(a.x - b.x);
    std::int32_t dy = std::abs(a.y - b.y);
    std::int32_t dz = std::abs(a.z - b.z);
    if (mapWidthTiles > 0 && dx > mapWidthTiles / 2)
        dx = mapWidthTiles - dx;
    if (mapHeightTiles > 0 && dy > mapHeightTiles / 2)
        dy = mapHeightTiles - dy;
    std::array<std::int32_t, 3> sorted{{dx, dy, dz}};
    std::sort(sorted.begin(), sorted.end());
    return 2 * sorted[2] + sorted[1] + sorted[0];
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
    const std::int32_t scaled = (candMinEnemyDist - curMinEnemyDist) * 10;
    const int axes = (offset.x != 0 ? 1 : 0) + (offset.y != 0 ? 1 : 0) + (offset.z != 0 ? 1 : 0);
    if (axes == 1)
        return scaled / 2;
    if (axes == 2)
        return scaled / 3;
    if (axes == 3)
        return scaled / 4;
    return scaled;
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
    auto wrapSubCoord = [](std::int32_t v, std::int32_t span) -> std::int32_t {
        if (span <= 0)
            return v;
        std::int32_t m = v % span;
        return m < 0 ? m + span : m;
    };

    const std::int32_t spanXSub = input.mapWidthTiles * 32;
    const std::int32_t spanYSub = input.mapHeightTiles * 32;
    const std::int32_t fireRangeSub = input.fireRangeTiles << 5;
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
            wrapSubCoord((cand.x << 5) + input.selfAimXY + muzzleOff.x, spanXSub),
            wrapSubCoord((cand.y << 5) + input.selfAimXY + muzzleOff.y, spanYSub),
            (cand.z << 4) + input.selfAimZ + muzzleOff.z};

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
    auto wrapTile = [](std::int32_t v, std::int32_t span) -> std::int32_t {
        if (span <= 0)
            return v;
        std::int32_t m = v % span;
        return m < 0 ? m + span : m;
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
    out.srcTile = {wrapTile(victimTile.x + srcOff.x, mapWidthTiles),
                   wrapTile(victimTile.y + srcOff.y, mapHeightTiles),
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
    if (mapWidthTiles <= 0 || mapHeightTiles <= 0 || mapDepthTiles <= 0 || !isSubSolid)
        return out;

    const std::int32_t mapWSub = mapWidthTiles * 32;
    const std::int32_t mapHSub = mapHeightTiles * 32;
    const std::int32_t mapDSub = mapDepthTiles * 16;

    const std::int32_t absVx = std::abs(static_cast<std::int32_t>(vx));
    const std::int32_t absVy = std::abs(static_cast<std::int32_t>(vy));
    const std::int32_t absVz = std::abs(static_cast<std::int32_t>(vz));
    const std::int32_t maxComp = std::max({absVx, absVy, absVz});
    if (maxComp == 0)
        return out;

    auto wrapSub = [](std::int32_t v, std::int32_t span) -> std::int32_t {
        std::int32_t m = v % span;
        return m < 0 ? m + span : m;
    };

    const float denom = static_cast<float>(maxComp);
    const float stepX = (vx * 4.0f) / denom; // _DAT_005c5bd4 = 4.0f
    const float stepY = (vy * 4.0f) / denom;
    const float stepZ = (vz * 4.0f) / denom;

    // Phase 1: walk backwards (k = 0, -1, -2, ...) until finding a non-solid voxel.
    std::int32_t k = 0;
    std::int32_t curX = 0;
    std::int32_t curY = 0;
    std::int32_t curZ = 0;
    while (true) {
        const float fk = static_cast<float>(k);
        if (std::abs(static_cast<std::int32_t>(fk * stepY)) > mapHSub)
            return out;
        curZ = hitSub.z + static_cast<std::int32_t>(std::floor(static_cast<double>(fk * stepZ) + 0.5));
        if (curZ < 0 || curZ >= mapDSub)
            return out;
        curX = wrapSub(
            hitSub.x + static_cast<std::int32_t>(std::floor(static_cast<double>(fk * stepX) + 0.5)),
            mapWSub);
        curY = wrapSub(
            hitSub.y + static_cast<std::int32_t>(std::floor(static_cast<double>(fk * stepY) + 0.5)),
            mapHSub);
        if (!isSubSolid(curX, curY, curZ))
            break;
        --k;
        if (std::abs(static_cast<std::int32_t>(static_cast<float>(k) * stepX)) > mapWSub)
            return out;
    }

    // Phase 2: walk forwards (k += 1) from open position until hitting solid again.
    std::int32_t openX = curX;
    std::int32_t openY = curY;
    std::int32_t openZ = curZ;
    while (true) {
        if (isSubSolid(curX, curY, curZ))
            break;
        ++k;
        const float fk = static_cast<float>(k);
        if (std::abs(static_cast<std::int32_t>(fk * stepX)) > mapWSub)
            return out;
        if (std::abs(static_cast<std::int32_t>(fk * stepY)) > mapHSub)
            return out;
        const std::int32_t nextZ =
            hitSub.z + static_cast<std::int32_t>(std::floor(static_cast<double>(fk * stepZ) + 0.5));
        if (nextZ < 0 || nextZ >= mapDSub)
            return out;
        openX = curX;
        openY = curY;
        openZ = curZ;
        curX = wrapSub(
            hitSub.x + static_cast<std::int32_t>(std::floor(static_cast<double>(fk * stepX) + 0.5)),
            mapWSub);
        curY = wrapSub(
            hitSub.y + static_cast<std::int32_t>(std::floor(static_cast<double>(fk * stepY) + 0.5)),
            mapHSub);
        curZ = nextZ;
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
        const float factor =
            ((restitution + 1.0f) *
             (static_cast<float>(tx) * vx + static_cast<float>(ty) * vy + static_cast<float>(tz) * vz)) /
            static_cast<float>(lenSq);
        out.vx = factor * static_cast<float>(tx) - vx;
        out.vy = factor * static_cast<float>(ty) - vy;
        out.vz = factor * static_cast<float>(tz) - vz;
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
        out.vx = -(restitution * vx);
        out.vy = -(restitution * vy);
        out.vz = -(restitution * vz);
        return out;
    }
    const float factor =
        -((restitution + 1.0f) *
          (static_cast<float>(nx) * vx + static_cast<float>(ny) * vy + static_cast<float>(nz) * vz)) /
        static_cast<float>(nLenSq);
    out.vx = vx + static_cast<float>(nx) * factor;
    out.vy = vy + static_cast<float>(ny) * factor;
    out.vz = vz + static_cast<float>(nz) * factor;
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
                                                           std::int32_t minSubZ) {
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

    const auto refl = pe32ReflectVelocityOnVoxels(
        hitSub, restitution, inVx, inVy, inVz, mapWidthTiles, mapHeightTiles, mapDepthTiles, isSubSolid, minSubZ);
    if (!refl.reflected)
        return out;

    // Exact 0x0048f008..0x0048f0bf Z-boundary clamp of reflection scale t.
    float t = 1.0f;
    const float startZf = static_cast<float>(prevOpenSub.z);
    if (startZf + refl.vz < 0.0f && refl.vz != 0.0f) {
        t = static_cast<float>(-prevOpenSub.z) / refl.vz;
    } else if (startZf + refl.vz >= static_cast<float>(mapDSub) && refl.vz != 0.0f) {
        t = static_cast<float>(mapDSub - 1 - prevOpenSub.z) / refl.vz;
    }

    auto wrapSub = [](std::int32_t v, std::int32_t span) -> std::int32_t {
        std::int32_t m = v % span;
        return m < 0 ? m + span : m;
    };

    const std::int32_t nextX =
        wrapSub(prevOpenSub.x + static_cast<std::int32_t>(t * refl.vx), mapWSub);
    const std::int32_t nextY =
        wrapSub(prevOpenSub.y + static_cast<std::int32_t>(t * refl.vy), mapHSub);
    const std::int32_t nextZ =
        std::clamp(static_cast<std::int32_t>(startZf + t * refl.vz), 0, mapDSub - 1);

    out.reflected = true;
    out.nextStartSub = prevOpenSub;
    out.nextTargetSub = {nextX, nextY, nextZ};
    out.reflectedVx = refl.vx;
    out.reflectedVy = refl.vy;
    out.reflectedVz = refl.vz;
    out.surfaceNeighborCount = refl.surfaceNeighborCount;
    return out;
}

// ===========================================================================
// 10. PE32 3D Terrain-Attenuated Blast/Spell Wave Propagation
//     (0x0049F6E0, 0x0049F7E0, 0x0049FF00, 0x0049FFA0, 0x004A08F0, 0x004A0BD0)
// ===========================================================================
namespace {

inline std::int32_t pe32BlastWrapCoord(std::int32_t v, std::int32_t span) noexcept {
    if (span <= 0)
        return 0;
    if (v < 0) {
        v += span;
        if (v < 0) {
            v %= span;
            if (v < 0)
                v += span;
        }
    } else if (v >= span) {
        v -= span;
        if (v >= span)
            v %= span;
    }
    return v;
}

inline Pe32BlastCellInfo pe32BlastQueryLocal(std::int32_t localX,
                                             std::int32_t localY,
                                             std::int32_t localZ,
                                             Pe32IntVec3 blastCenter,
                                             std::int32_t mapW,
                                             std::int32_t mapH,
                                             std::int32_t mapD,
                                             const Pe32BlastCellQuery& queryCell) {
    const std::int32_t wx = pe32BlastWrapCoord(blastCenter.x + localX - kPe32BlastGridCenter, mapW);
    const std::int32_t wy = pe32BlastWrapCoord(blastCenter.y + localY - kPe32BlastGridCenter, mapH);
    const std::int32_t wz = blastCenter.z + localZ - kPe32BlastGridCenter;
    if (wz < 0 || wz >= mapD || !queryCell)
        return Pe32BlastCellInfo{};
    return queryCell(wx, wy, wz);
}

struct Pe32BlastOrderEntry {
    std::int32_t dist = 0;
    std::int32_t gx = 0;
    std::int32_t gy = 0;
    std::int32_t gz = 0;
    std::int32_t px = 0;
    std::int32_t py = 0;
    std::int32_t pz = 0;
};

// Exact 0x004A0BD0..0x004A0CE8 sorted 19x19x19 DDA predecessor table (0x00605908).
const std::vector<Pe32BlastOrderEntry>& pe32BlastOrderTable() {
    static const std::vector<Pe32BlastOrderEntry> kTable = []() {
        std::vector<Pe32BlastOrderEntry> entries;
        entries.reserve(kPe32BlastGridCells);
        const Pe32IntVec3 origin{kPe32BlastGridCenter, kPe32BlastGridCenter, kPe32BlastGridCenter};
        for (std::int32_t gz = 0; gz < kPe32BlastGridDim; ++gz) {
            for (std::int32_t gy = 0; gy < kPe32BlastGridDim; ++gy) {
                for (std::int32_t gx = 0; gx < kPe32BlastGridDim; ++gx) {
                    Pe32BlastOrderEntry e;
                    e.gx = gx;
                    e.gy = gy;
                    e.gz = gz;
                    const Pe32IntVec3 dst{gx, gy, gz};
                    e.dist = pe32CreatureDistance3D(origin, dst, 256, 256);
                    Pe32IntVec3 cur = origin;
                    Pe32IntVec3 prev = origin;
                    if (cur.x != dst.x || cur.y != dst.y || cur.z != dst.z) {
                        std::int32_t ddaDist = 0;
                        auto ray = Pe32Ray3D::init(
                            cur.x, cur.y, cur.z, dst.x, dst.y, dst.z, 256, 256, 1, &ddaDist);
                        std::int32_t safety = 64;
                        while ((cur.x != dst.x || cur.y != dst.y || cur.z != dst.z) && safety-- > 0) {
                            prev = cur;
                            ray.step(cur.x, cur.y, cur.z, ddaDist);
                        }
                    }
                    e.px = prev.x;
                    e.py = prev.y;
                    e.pz = prev.z;
                    entries.push_back(e);
                }
            }
        }
        std::stable_sort(entries.begin(), entries.end(),
                         [](const Pe32BlastOrderEntry& a, const Pe32BlastOrderEntry& b) {
                             return a.dist < b.dist;
                         });
        return entries;
    }();
    return kTable;
}

} // namespace

const std::vector<Pe32IntVec3>& pe32BlastOrderMsvcOffsets() {
    static const std::vector<Pe32IntVec3> kOffsets = []() {
        struct Entry {
            std::int32_t dist;
            std::int32_t rx, ry, rz;
        };
        std::vector<Entry> a;
        a.reserve(kPe32BlastGridCells);
        const Pe32IntVec3 origin{kPe32BlastGridCenter, kPe32BlastGridCenter, kPe32BlastGridCenter};
        for (std::int32_t gz = 0; gz < kPe32BlastGridDim; ++gz) {
            for (std::int32_t gy = 0; gy < kPe32BlastGridDim; ++gy) {
                for (std::int32_t gx = 0; gx < kPe32BlastGridDim; ++gx) {
                    const std::int32_t dist =
                        pe32CreatureDistance3D(origin, {gx, gy, gz}, 256, 256);
                    a.push_back({dist, gx - kPe32BlastGridCenter,
                                 gy - kPe32BlastGridCenter, gz - kPe32BlastGridCenter});
                }
            }
        }
        // Exact Chaos.exe 0x0059c02f (MSVC6 CRT qsort with CUTOFF=8 and comparator 0x004a0ba0).
        std::vector<std::pair<std::size_t, std::size_t>> stack;
        std::size_t lo = 0u;
        std::size_t hi = a.size() - 1u;
        for (;;) {
            const std::size_t size = hi - lo + 1u;
            if (size <= 8u) {
                for (std::size_t h = hi; h > lo; --h) {
                    std::size_t mx = lo;
                    for (std::size_t p = lo + 1u; p <= h; ++p) {
                        if (a[p].dist > a[mx].dist)
                            mx = p;
                    }
                    std::swap(a[mx], a[h]);
                }
            } else {
                const std::size_t mid = lo + (size >> 1u);
                std::swap(a[mid], a[lo]);
                std::size_t loguy = lo;
                std::size_t higuy = hi + 1u;
                for (;;) {
                    do {
                        ++loguy;
                    } while (loguy <= hi && a[loguy].dist <= a[lo].dist);
                    do {
                        --higuy;
                    } while (higuy > lo && a[higuy].dist >= a[lo].dist);
                    if (higuy < loguy)
                        break;
                    std::swap(a[loguy], a[higuy]);
                }
                std::swap(a[lo], a[higuy]);
                const std::int64_t leftLen = static_cast<std::int64_t>(higuy) - 1 - static_cast<std::int64_t>(lo);
                const std::int64_t rightLen = static_cast<std::int64_t>(hi) - static_cast<std::int64_t>(loguy);
                if (leftLen >= rightLen) {
                    if (lo + 1u < higuy)
                        stack.emplace_back(lo, higuy - 1u);
                    if (loguy < hi) {
                        lo = loguy;
                        continue;
                    }
                } else {
                    if (loguy < hi)
                        stack.emplace_back(loguy, hi);
                    if (lo + 1u < higuy) {
                        hi = higuy - 1u;
                        continue;
                    }
                }
            }
            if (stack.empty())
                break;
            lo = stack.back().first;
            hi = stack.back().second;
            stack.pop_back();
        }
        std::vector<Pe32IntVec3> out;
        out.reserve(a.size());
        for (const auto& e : a)
            out.push_back({e.rx, e.ry, e.rz});
        return out;
    }();
    return kOffsets;
}

Pe32BlastTerrainAtten pe32ComputeBlastTerrainAtten(const std::byte* voxelMask32) noexcept {
    Pe32BlastTerrainAtten out;
    if (!voxelMask32)
        return out;
    Pe32VoxelMask32 mask{};
    for (std::size_t i = 0u; i < 32u; ++i)
        mask[i] = static_cast<std::uint8_t>(voxelMask32[i]);

    // Exact 0x004A090D..0x004A0966: [+0] attenY (for each (vz, vx), solid if any vy in [0..7]).
    std::int32_t countY = 0;
    for (std::int32_t vz = 0; vz < 4; ++vz) {
        for (std::int32_t vx = 0; vx < 8; ++vx) {
            for (std::int32_t vy = 0; vy < 8; ++vy) {
                if (pe32IsTerrainVoxelSolid(mask, vx, vy, vz)) {
                    ++countY;
                    break;
                }
            }
        }
    }
    out.attenY = (countY > 8) ? ((countY * 100) / 32) : 0;

    // Exact 0x004A0968..0x004A09C1: [+4] attenX (for each (vz, vy), solid if any vx in [0..7]).
    std::int32_t countX = 0;
    for (std::int32_t vz = 0; vz < 4; ++vz) {
        for (std::int32_t vy = 0; vy < 8; ++vy) {
            for (std::int32_t vx = 0; vx < 8; ++vx) {
                if (pe32IsTerrainVoxelSolid(mask, vx, vy, vz)) {
                    ++countX;
                    break;
                }
            }
        }
    }
    out.attenX = (countX > 8) ? ((countX * 100) / 32) : 0;

    // Exact 0x004A09C4..0x004A0A1D: [+8] attenZ (for each (vx, vy), solid if any vz in [0..3]).
    std::int32_t countZ = 0;
    for (std::int32_t vx = 0; vx < 8; ++vx) {
        for (std::int32_t vy = 0; vy < 8; ++vy) {
            for (std::int32_t vz = 0; vz < 4; ++vz) {
                if (pe32IsTerrainVoxelSolid(mask, vx, vy, vz)) {
                    ++countZ;
                    break;
                }
            }
        }
    }
    out.attenZ = (countZ > 16) ? ((countZ * 100) / 64) : 0;
    return out;
}

std::int32_t pe32BlastAttenuateAxis(std::int32_t axis,
                                    std::int32_t power,
                                    const Pe32BlastTerrainAtten& atten,
                                    std::uint32_t blastResistance,
                                    bool ignoreResistance) noexcept {
    std::int32_t pct = 0;
    if (axis == 0) {
        if (atten.attenY != 0)
            pct = atten.attenY + atten.attenX;
    } else if (axis == 1) {
        if (atten.attenX != 0)
            pct = atten.attenX + atten.attenY;
    } else if (axis == 2) {
        pct = atten.attenZ;
    }

    std::int32_t remaining = power;
    if (pct != 0) {
        if (pct >= 100)
            remaining = 0;
        else
            remaining = power - (power * pct) / 100;
    }

    if (!ignoreResistance && blastResistance != kPe32BlastIndestructibleResistance) {
        const std::uint32_t absorbed = static_cast<std::uint32_t>(power - remaining);
        if (absorbed > blastResistance)
            remaining = power - static_cast<std::int32_t>(blastResistance);
    }
    return remaining;
}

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
                                          const Pe32BlastCellQuery& queryCell) {
    // Exact 0x0049FFA0..0x004A02C5: split power/2 across (Y->X) and (X->Y) sub-paths.
    const std::int32_t half = power / 2;
    const auto fromCell = pe32BlastQueryLocal(
        fromLocalX, fromLocalY, localZ, blastCenter, mapWidthTiles, mapHeightTiles, mapDepthTiles, queryCell);

    // Branch A: Y through (fromX, fromY, z), then X through (fromX, toY, z).
    const std::int32_t pA1 = pe32BlastAttenuateAxis(
        0, half, fromCell.atten, fromCell.blastResistance, ignoreResistance);
    if (pA1 == 0)
        return 0;
    const auto cellFromXToY = pe32BlastQueryLocal(
        fromLocalX, toLocalY, localZ, blastCenter, mapWidthTiles, mapHeightTiles, mapDepthTiles, queryCell);
    const std::int32_t pA = pe32BlastAttenuateAxis(
        1, pA1, cellFromXToY.atten, cellFromXToY.blastResistance, ignoreResistance);

    // Branch B: X through (fromX, fromY, z), then Y through (toX, fromY, z).
    const std::int32_t pB1 = pe32BlastAttenuateAxis(
        1, half, fromCell.atten, fromCell.blastResistance, ignoreResistance);
    if (pB1 == 0)
        return 0;
    const auto cellToXFromY = pe32BlastQueryLocal(
        toLocalX, fromLocalY, localZ, blastCenter, mapWidthTiles, mapHeightTiles, mapDepthTiles, queryCell);
    const std::int32_t pB = pe32BlastAttenuateAxis(
        0, pB1, cellToXFromY.atten, cellToXFromY.blastResistance, ignoreResistance);

    return pA + pB;
}

std::int32_t pe32BlastWaveStep(Pe32IntVec3 fromLocal,
                               Pe32IntVec3 toLocal,
                               std::int32_t inPower,
                               Pe32IntVec3 blastCenter,
                               std::int32_t falloffPerTile,
                               bool ignoreResistance,
                               std::int32_t mapWidthTiles,
                               std::int32_t mapHeightTiles,
                               std::int32_t mapDepthTiles,
                               const Pe32BlastCellQuery& queryCell) {
    // Exact 0x0049F7EB..0x0049F844 step cost encoding (2..7).
    const bool dxChanged = (fromLocal.x != toLocal.x);
    const bool dyChanged = (fromLocal.y != toLocal.y);
    const bool dzChanged = (fromLocal.z != toLocal.z);

    std::int32_t stepCost = 0;
    if (dxChanged)
        stepCost = dyChanged ? 6 : 4;
    else if (dyChanged)
        stepCost = 4;
    if (dzChanged)
        stepCost = (stepCost == 0) ? 2 : (stepCost + 1);

    // Exact 0x0049F848..0x0049F86C distance falloff.
    std::int32_t drop = (falloffPerTile * stepCost) / 4;
    if (drop == 0 && falloffPerTile > 0)
        drop = 1;
    std::int32_t power = inPower - drop;
    if (power <= 0)
        return 0;

    // Exact 0x0049F872..0x0049F88B origin cell bypass.
    if (fromLocal.x == kPe32BlastGridCenter &&
        fromLocal.y == kPe32BlastGridCenter &&
        fromLocal.z == kPe32BlastGridCenter) {
        return power;
    }

    const auto fromCell = pe32BlastQueryLocal(
        fromLocal.x, fromLocal.y, fromLocal.z,
        blastCenter, mapWidthTiles, mapHeightTiles, mapDepthTiles, queryCell);
    if (fromCell.blockedFlag0x40)
        power = 0;

    // Exact 0x0049F94F..0x0049FEC0 switch on stepCost (2..7).
    switch (stepCost) {
    case 2: // Pure Z step
        power = pe32BlastAttenuateAxis(
            2, power, fromCell.atten, fromCell.blastResistance, ignoreResistance);
        break;
    case 4: // Pure X or Y step
        power = pe32BlastAttenuateAxis(
            dxChanged ? 1 : 0, power, fromCell.atten, fromCell.blastResistance, ignoreResistance);
        break;
    case 5: { // (X or Y) + Z step
        const std::int32_t half = power / 2;
        const std::int32_t horizAxis = dxChanged ? 1 : 0;
        // Path 1: horizontal through fromCell, then Z through (toX, toY, fromZ).
        const std::int32_t p1a = pe32BlastAttenuateAxis(
            horizAxis, half, fromCell.atten, fromCell.blastResistance, ignoreResistance);
        if (p1a == 0) {
            power = 0;
            break;
        }
        const auto cellToXYFromZ = pe32BlastQueryLocal(
            toLocal.x, toLocal.y, fromLocal.z,
            blastCenter, mapWidthTiles, mapHeightTiles, mapDepthTiles, queryCell);
        const std::int32_t p1 = pe32BlastAttenuateAxis(
            2, p1a, cellToXYFromZ.atten, cellToXYFromZ.blastResistance, ignoreResistance);

        // Path 2: Z through fromCell, then horizontal through (fromX, fromY, toZ).
        const std::int32_t p2a = pe32BlastAttenuateAxis(
            2, half, fromCell.atten, fromCell.blastResistance, ignoreResistance);
        if (p2a == 0) {
            power = 0;
            break;
        }
        const auto cellFromXYToZ = pe32BlastQueryLocal(
            fromLocal.x, fromLocal.y, toLocal.z,
            blastCenter, mapWidthTiles, mapHeightTiles, mapDepthTiles, queryCell);
        const std::int32_t p2 = pe32BlastAttenuateAxis(
            horizAxis, p2a, cellFromXYToZ.atten, cellFromXYToZ.blastResistance, ignoreResistance);
        power = p1 + p2;
        break;
    }
    case 6: // XY diagonal
        power = pe32BlastAttenuateDiagonalXY(
            fromLocal.x, fromLocal.y, toLocal.x, toLocal.y, fromLocal.z, power,
            blastCenter, mapWidthTiles, mapHeightTiles, mapDepthTiles, ignoreResistance, queryCell);
        break;
    case 7: { // XYZ 3D diagonal
        const std::int32_t half = power / 2;
        const std::int32_t d1 = pe32BlastAttenuateDiagonalXY(
            fromLocal.x, fromLocal.y, toLocal.x, toLocal.y, fromLocal.z, half,
            blastCenter, mapWidthTiles, mapHeightTiles, mapDepthTiles, ignoreResistance, queryCell);
        if (d1 == 0) {
            power = 0;
            break;
        }
        const auto cellToXYFromZ = pe32BlastQueryLocal(
            toLocal.x, toLocal.y, fromLocal.z,
            blastCenter, mapWidthTiles, mapHeightTiles, mapDepthTiles, queryCell);
        const std::int32_t p1 = pe32BlastAttenuateAxis(
            2, d1, cellToXYFromZ.atten, cellToXYFromZ.blastResistance, ignoreResistance);

        const std::int32_t z2 = pe32BlastAttenuateAxis(
            2, half, fromCell.atten, fromCell.blastResistance, ignoreResistance);
        if (z2 == 0) {
            power = 0;
            break;
        }
        const std::int32_t p2 = pe32BlastAttenuateDiagonalXY(
            fromLocal.x, fromLocal.y, toLocal.x, toLocal.y, toLocal.z, z2,
            blastCenter, mapWidthTiles, mapHeightTiles, mapDepthTiles, ignoreResistance, queryCell);
        power = p1 + p2;
        break;
    }
    default:
        break;
    }

    return power < 0 ? 0 : power;
}

Pe32BlastWaveGrid pe32PropagateBlastWave(Pe32IntVec3 blastCenter,
                                         std::int32_t initialPower,
                                         std::int32_t falloffPerTile,
                                         bool ignoreResistance,
                                         std::int32_t mapWidthTiles,
                                         std::int32_t mapHeightTiles,
                                         std::int32_t mapDepthTiles,
                                         const Pe32BlastCellQuery& queryCell) {
    Pe32BlastWaveGrid grid;
    grid.center = blastCenter;
    if (initialPower <= 0 || mapWidthTiles <= 0 || mapHeightTiles <= 0 || mapDepthTiles <= 0)
        return grid;

    // Exact 0x0049F706..0x0049F743 center seed + vertical map Z bounds.
    grid.power[Pe32BlastWaveGrid::index(kPe32BlastGridCenter,
                                        kPe32BlastGridCenter,
                                        kPe32BlastGridCenter)] = initialPower;
    const std::int32_t minLocalZ =
        (blastCenter.z - kPe32BlastGridCenter < 0) ? (kPe32BlastGridCenter - blastCenter.z) : 0;
    const std::int32_t maxLocalZ =
        (blastCenter.z + 10 > mapDepthTiles)
            ? (mapDepthTiles - blastCenter.z + kPe32BlastGridCenter)
            : kPe32BlastGridDim;

    // Exact 0x0049F743..0x0049F7CE sorted radial DDA propagation (entries [1..6858]).
    const auto& table = pe32BlastOrderTable();
    for (std::size_t i = 1u; i < table.size(); ++i) {
        const auto& e = table[i];
        if (e.gz < minLocalZ || e.gz >= maxLocalZ)
            continue;
        const std::int32_t prevPower =
            grid.power[Pe32BlastWaveGrid::index(e.px, e.py, e.pz)];
        if (prevPower == 0)
            continue;
        const std::int32_t nextPower = pe32BlastWaveStep(
            {e.px, e.py, e.pz}, {e.gx, e.gy, e.gz}, prevPower,
            blastCenter, falloffPerTile, ignoreResistance,
            mapWidthTiles, mapHeightTiles, mapDepthTiles, queryCell);
        if (nextPower > 0)
            grid.power[Pe32BlastWaveGrid::index(e.gx, e.gy, e.gz)] = nextPower;
    }
    return grid;
}

// ===========================================================================
// 10b. PE32 Destructible Terrain Blast Morphing & Chain Destruction
//      (0x004A02E0 -> 0x004EB040 / 0x004EB490 / 0x004EB710)
// ===========================================================================

Pe32BlastTerrainRecord pe32DecodeBlastTerrainRecord(const void* rawTtd356Bytes) noexcept {
    Pe32BlastTerrainRecord rec;
    if (!rawTtd356Bytes)
        return rec;
    const auto* bytes = static_cast<const std::uint8_t*>(rawTtd356Bytes);
    auto readU32 = [&](std::size_t off) -> std::uint32_t {
        std::uint32_t v = 0u;
        std::memcpy(&v, bytes + off, sizeof(v));
        return v;
    };
    auto readI32 = [&](std::size_t off) -> std::int32_t {
        std::int32_t v = 0;
        std::memcpy(&v, bytes + off, sizeof(v));
        return v;
    };
    rec.classification94 = readI32(0x94u);
    rec.blastResistance = readU32(0x9cu);
    rec.destroyedMorphKind = readU32(0xa4u);
    rec.chainGroup = readU32(0xacu);
    rec.flagsB0 = bytes[0xb0u];
    return rec;
}

bool pe32CanMorphTerrainCell(const Pe32BlastMorphCellState& cell,
                             std::uint32_t newKind,
                             const std::vector<Pe32BlastTerrainRecord>& terrain) noexcept {
    if (newKind >= terrain.size())
        return false;
    // Exact 0x004EB727..0x004EB782 occupied-cell guard:
    // If occupied and (flags & 0x80) == 0 and newKind != 0, require matching
    // classification_94 and TTD +0xB0 bit 0x08 on both old and new records.
    if (cell.occupant != 0xffffu && (cell.flags & 0x0080u) == 0u && newKind != 0u) {
        if (cell.kind >= terrain.size())
            return false;
        const auto& oldRec = terrain[cell.kind];
        const auto& newRec = terrain[newKind];
        if (oldRec.classification94 != newRec.classification94)
            return false;
        if ((oldRec.flagsB0 & 0x08u) == 0u || (newRec.flagsB0 & 0x08u) == 0u)
            return false;
    }
    return true;
}

bool pe32ApplyTerrainMorphFlags(Pe32BlastMorphCellState& cell,
                                std::uint32_t newKind,
                                const std::vector<Pe32BlastTerrainRecord>& terrain) noexcept {
    if (!pe32CanMorphTerrainCell(cell, newKind, terrain))
        return false;
    const bool unoccupied = (cell.occupant == 0xffffu);
    if (unoccupied && cell.kind < terrain.size() &&
        terrain[cell.kind].classification94 == 16) {
        cell.flags &= static_cast<std::uint16_t>(~0x0001u);
    }
    cell.kind = static_cast<std::uint16_t>(newKind);
    if (unoccupied) {
        if (terrain[newKind].classification94 == 16) {
            cell.flags |= 0x0001u;
        } else if (newKind == 0u) {
            cell.flags &= static_cast<std::uint16_t>(~0x0003u);
        }
    }
    return true;
}

std::vector<Pe32BlastTerrainEdit> pe32ApplyBlastDamageToCell(
    Pe32IntVec3 pos,
    std::int32_t blastPower,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles,
    std::int32_t mapDepthTiles,
    const std::vector<Pe32BlastTerrainRecord>& terrain,
    const Pe32BlastMorphCellGetter& getCell,
    const Pe32BlastMorphCellSetter& setCell,
    const Pe32BlastEffectCallbacks* effectCallbacks) {
    std::vector<Pe32BlastTerrainEdit> edits;
    if (blastPower <= 0 || mapWidthTiles <= 0 || mapHeightTiles <= 0 || mapDepthTiles <= 0 ||
        pos.z < 0 || pos.z >= mapDepthTiles || terrain.empty() || !getCell || !setCell) {
        return edits;
    }
    const std::int32_t wx = pe32BlastWrapCoord(pos.x, mapWidthTiles);
    const std::int32_t wy = pe32BlastWrapCoord(pos.y, mapHeightTiles);
    const std::int32_t wz = pos.z;

    auto cell = getCell(wx, wy, wz);
    if (cell.kind == 0u || cell.kind >= terrain.size())
        return edits;

    // G04 (0x004EB178..0x004EB2CD): Totem-pillar tile [0x14d..0x16e] scans upward
    // Z-column for active totem (0x21) and triggers 0x490260 collapse immediately.
    if (cell.kind >= 0x14du && cell.kind <= 0x16eu &&
        effectCallbacks && effectCallbacks->collapseTotemColumn &&
        effectCallbacks->collapseTotemColumn(wx, wy, wz)) {
        return edits;
    }

    const auto& rec = terrain[cell.kind];
    if (rec.blastResistance == kPe32BlastIndestructibleResistance ||
        static_cast<std::uint32_t>(blastPower) < rec.blastResistance) {
        return edits;
    }

    // Branch A (0x004EB098 -> 0x004EB490): Chain-destructible multi-tile structure.
    if (rec.chainGroup != kPe32BlastNoChainGroup) {
        // Exact 0x004EB4B2..0x004EB507 10-neighbor 3D offset table
        // (8 planar neighbors + Z+1 + Z-1).
        static constexpr std::array<Pe32IntVec3, 10> kChainNeighbors10 = {{
            {0, -1, 0}, {-1, -1, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0},
            {-1, 1, 0}, {-1, 0, 0}, {1, -1, 0}, {0, 0, 1}, {0, 0, -1},
        }};
        std::vector<Pe32IntVec3> stack;
        stack.push_back({wx, wy, wz});
        std::vector<std::uint64_t> visited;
        visited.reserve(32u);
        auto packCoord = [](std::int32_t x, std::int32_t y, std::int32_t z) -> std::uint64_t {
            return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(z)) << 32u) |
                   (static_cast<std::uint64_t>(static_cast<std::uint32_t>(y)) << 16u) |
                   static_cast<std::uint64_t>(static_cast<std::uint32_t>(x));
        };
        while (!stack.empty() && edits.size() < 256u) {
            const Pe32IntVec3 cur = stack.back();
            stack.pop_back();
            if (cur.z < 0 || cur.z >= mapDepthTiles)
                continue;
            const std::int32_t cx = pe32BlastWrapCoord(cur.x, mapWidthTiles);
            const std::int32_t cy = pe32BlastWrapCoord(cur.y, mapHeightTiles);
            const std::int32_t cz = cur.z;
            const std::uint64_t key = packCoord(cx, cy, cz);
            if (std::find(visited.begin(), visited.end(), key) != visited.end())
                continue;
            visited.push_back(key);

            auto cState = getCell(cx, cy, cz);
            if (cState.kind == 0u || cState.kind >= terrain.size())
                continue;
            const auto& cRec = terrain[cState.kind];
            if (cRec.chainGroup == kPe32BlastNoChainGroup ||
                cRec.blastResistance == kPe32BlastIndestructibleResistance ||
                static_cast<std::uint32_t>(blastPower) < cRec.blastResistance) {
                continue;
            }
            const std::uint16_t oldKind = cState.kind;
            const std::uint16_t oldFlags = cState.flags;
            // Exact 0x004EB5F6: clear bits 0x0180 (and 0xFE7F) before morph.
            cState.flags &= static_cast<std::uint16_t>(0xfe7fu);
            if (!pe32ApplyTerrainMorphFlags(cState, cRec.destroyedMorphKind, terrain))
                continue;
            setCell(cx, cy, cz, cState);
            edits.push_back({{cx, cy, cz}, oldKind, cState.kind, oldFlags, cState.flags, true});
            if (effectCallbacks && effectCallbacks->onTileDestroyed)
                effectCallbacks->onTileDestroyed(cx, cy, cz, cState.kind == 0u);

            for (const auto& off : kChainNeighbors10) {
                const std::int32_t nz = cz + off.z;
                if (nz < 0 || nz >= mapDepthTiles)
                    continue;
                stack.push_back({pe32BlastWrapCoord(cx + off.x, mapWidthTiles),
                                 pe32BlastWrapCoord(cy + off.y, mapHeightTiles),
                                 nz});
            }
        }
        return edits;
    }

    // Branch B (0x004EB0C4..0x004EB46B): Single-cell destructible morph with
    // cascading residual-power destruction (`remainingPower = blastPower - res`).
    std::int32_t curPower = blastPower;
    for (int depth = 0; depth < 8 && curPower > 0; ++depth) {
        auto cState = getCell(wx, wy, wz);
        if (cState.kind == 0u || cState.kind >= terrain.size())
            break;
        const auto& cRec = terrain[cState.kind];
        if (cRec.blastResistance == kPe32BlastIndestructibleResistance ||
            static_cast<std::uint32_t>(curPower) < cRec.blastResistance) {
            break;
        }
        if (cRec.chainGroup != kPe32BlastNoChainGroup) {
            auto chainEdits = pe32ApplyBlastDamageToCell(
                {wx, wy, wz}, curPower, mapWidthTiles, mapHeightTiles, mapDepthTiles,
                terrain, getCell, setCell, effectCallbacks);
            edits.insert(edits.end(), chainEdits.begin(), chainEdits.end());
            break;
        }
        const std::int32_t remainingPower =
            curPower - static_cast<std::int32_t>(cRec.blastResistance);
        const std::uint16_t oldKind = cState.kind;
        const std::uint16_t oldFlags = cState.flags;
        // Exact 0x004EB2E1: clear animated-tile flag bit 0x0008 if set.
        if ((cState.flags & 0x0008u) != 0u)
            cState.flags &= static_cast<std::uint16_t>(~0x0008u);
        if (!pe32ApplyTerrainMorphFlags(cState, cRec.destroyedMorphKind, terrain))
            break;
        setCell(wx, wy, wz, cState);
        edits.push_back({{wx, wy, wz}, oldKind, cState.kind, oldFlags, cState.flags, false});
        // G07 (0x004EB3F6): teardown attached totem (0x21) or Fire (0x0e when air).
        if (effectCallbacks && effectCallbacks->onTileDestroyed)
            effectCallbacks->onTileDestroyed(wx, wy, wz, cState.kind == 0u);
        if (cState.kind == 0u || cState.kind == oldKind || remainingPower <= 0 ||
            (cState.links & 0x4000u) != 0u) {
            break;
        }
        curPower = remainingPower;
    }
    return edits;
}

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
    const Pe32BlastEffectCallbacks* effectCallbacks,
    const Pe32BlastWaveDispatchCallbacks* dispatchCallbacks) {
    Pe32BlastWaveApplySummary summary;
    if (mapWidthTiles <= 0 || mapHeightTiles <= 0 || mapDepthTiles <= 0 || !getCell)
        return summary;

    // Exact 0x004A0346..0x004A0682 loop over all 6,859 sorted radial entries.
    const auto& table = pe32BlastOrderTable();
    for (const auto& e : table) {
        const std::int32_t wPower = wave.atLocal(e.gx, e.gy, e.gz);
        // G01 (0x004a037d): skip zero-power cells.
        if (wPower <= 0)
            continue;
        const std::int32_t wz = wave.center.z + e.gz - kPe32BlastGridCenter;
        if (wz < 0 || wz >= mapDepthTiles)
            continue;
        // G02 (0x004a03a3 / 0x004a03b6): toroidal XY wrap.
        const std::int32_t wx =
            pe32BlastWrapCoord(wave.center.x + e.gx - kPe32BlastGridCenter, mapWidthTiles);
        const std::int32_t wy =
            pe32BlastWrapCoord(wave.center.y + e.gy - kPe32BlastGridCenter, mapHeightTiles);

        // G03 (0x004a03d2): allocate delayed EffectType 0x2c with
        // delay = (dist3D(|gx-9|, |gy-9|, |gz-9| / 2) / 2) + 1; fall back to
        // immediate mode-0 / mode-1 application when pool is exhausted (false).
        if (dispatchCallbacks && dispatchCallbacks->spawnDelayedBlastCell) {
            const std::int32_t adx = std::abs(e.gx - kPe32BlastGridCenter);
            const std::int32_t ady = std::abs(e.gy - kPe32BlastGridCenter);
            const std::int32_t adzHalf = std::abs(e.gz - kPe32BlastGridCenter) / 2;
            const std::int32_t dist = pe32CreatureDistance3D(
                {0, 0, 0}, {adx, ady, adzHalf}, 0, 0);
            const std::int32_t delayTicks = (dist / 2) + 1;
            if (dispatchCallbacks->spawnDelayedBlastCell(wx, wy, wz, wPower, delayTicks, mode)) {
                ++summary.delayedCellsSpawned;
                continue;
            }
        }
        ++summary.immediateFallbackCells;

        const Pe32BlastMorphCellState cell = getCell(wx, wy, wz);
        // G04 (0x004a0495): dispatch mode 0 (explosive) vs mode 1 (fire wave).
        if (mode == Pe32BlastWaveMode::explosive) {
            // G06 (0x004a0598): non-air cell -> MapCell::ApplyBlastDamage (0x004eb040).
            if (cell.kind != 0u && !terrain.empty() && setCell) {
                auto cellEdits = pe32ApplyBlastDamageToCell(
                    {wx, wy, wz}, wPower, mapWidthTiles, mapHeightTiles, mapDepthTiles,
                    terrain, getCell, setCell, effectCallbacks);
                summary.terrainEdits.insert(
                    summary.terrainEdits.end(), cellEdits.begin(), cellEdits.end());
            }
            // G07 (0x004a05f0): creature mid-height voxel hit -> 0x00514860(power, -1, 0).
            if (cell.occupant != 0xffffu && dispatchCallbacks &&
                dispatchCallbacks->damageCreature) {
                const bool midMatch =
                    !dispatchCallbacks->probeCreatureMidHeightMatch ||
                    dispatchCallbacks->probeCreatureMidHeightMatch(wx, wy, wz);
                if (midMatch) {
                    dispatchCallbacks->damageCreature(wx, wy, wz, wPower, -1, 0);
                    ++summary.creaturesDamaged;
                }
            }
            // G08 (0x004a0604..0x004a0669): Gooey Blob 0x1a drain when
            // (flags & 0x30) != 0 && (flags & 0x10) == 0.
            if ((cell.flags & 0x30u) != 0u && (cell.flags & 0x10u) == 0u &&
                dispatchCallbacks && dispatchCallbacks->drainGooeyBlob) {
                if (dispatchCallbacks->drainGooeyBlob(wx, wy, wz, wPower))
                    ++summary.gooeyBlobsDrained;
            }
        } else if (mode == Pe32BlastWaveMode::fireWave) {
            // G05 (0x004a04a6): air tile -> ignite occupant creature via 0x0050d9f0(casterOwner);
            // non-air tile -> allocate and spawn EffectType 0x0e (Fire).
            if (cell.kind == 0u) {
                if (cell.occupant != 0xffffu && dispatchCallbacks &&
                    dispatchCallbacks->igniteCreature) {
                    const bool midMatch =
                        !dispatchCallbacks->probeCreatureMidHeightMatch ||
                        dispatchCallbacks->probeCreatureMidHeightMatch(wx, wy, wz);
                    if (midMatch) {
                        dispatchCallbacks->igniteCreature(wx, wy, wz, casterOwner);
                        ++summary.creaturesIgnited;
                    }
                }
            } else if (dispatchCallbacks && dispatchCallbacks->spawnFireEffect) {
                if (dispatchCallbacks->spawnFireEffect(wx, wy, wz, wPower))
                    ++summary.fireEffectsSpawned;
            }
        }
    }
    return summary;
}

std::vector<Pe32BlastTerrainEdit> pe32ApplyBlastWaveToTerrain(
    const Pe32BlastWaveGrid& wave,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles,
    std::int32_t mapDepthTiles,
    const std::vector<Pe32BlastTerrainRecord>& terrain,
    const Pe32BlastMorphCellGetter& getCell,
    const Pe32BlastMorphCellSetter& setCell,
    const Pe32BlastEffectCallbacks* effectCallbacks) {
    return pe32ApplyBlastWave(
               wave, Pe32BlastWaveMode::explosive, -1, mapWidthTiles,
               mapHeightTiles, mapDepthTiles, terrain, getCell, setCell,
               effectCallbacks, nullptr)
        .terrainEdits;
}

// ===========================================================================
// 10c. PE32 Terrain Cell Reset (0x004EB8A0)
// ===========================================================================

Pe32TerrainResetResult pe32ResetTerrainCellState(
    Pe32BlastMorphCellState& cell,
    const std::vector<Pe32BlastTerrainRecord>& terrain,
    bool cellEmptyOfEffectsAndArtifacts) noexcept {
    Pe32TerrainResetResult res{};
    res.oldKind = cell.kind;
    res.oldFlags = cell.flags;
    res.oldLinks = cell.links;

    // Exact 0x004EB94A..0x004EB969: if TTD[kind].classification94 == 0x10,
    // clear bottom 2 flag bits (flags &= 0xfffc).
    if (cell.kind < terrain.size() && terrain[cell.kind].classification94 == 0x10) {
        cell.flags &= static_cast<std::uint16_t>(0xfffcu);
    }

    // Exact 0x004EB96F..0x004EB9D3: animated cell branch (bit 0x0008).
    if ((cell.flags & 0x0008u) != 0u) {
        cell.flags &= static_cast<std::uint16_t>(0xfff7u);
        res.unlinkedAnimated = true;
        if (!pe32ApplyTerrainMorphFlags(cell, 0u, terrain)) {
            res.morphBlockedByOccupant = true;
        }
    } else {
        cell.kind = 0u;
    }

    // Exact 0x004EB9D4..0x004EB9DA: clear reset flag & link masks.
    cell.flags &= static_cast<std::uint16_t>(0xfe6fu);
    cell.links &= static_cast<std::uint16_t>(0x80fcu);

    // Exact 0x004EB9E0..0x004EBA21: recompute empty-cell links bit 0x0080.
    const bool cellEmpty =
        cell.kind == 0u &&
        cell.occupant == 0xffffu &&
        (cell.flags & 0x2000u) == 0u &&
        cellEmptyOfEffectsAndArtifacts;
    if (cellEmpty) {
        cell.links |= static_cast<std::uint16_t>(0x0080u);
    } else {
        cell.links &= static_cast<std::uint16_t>(0xff7fu);
    }

    res.newKind = cell.kind;
    res.newFlags = cell.flags;
    res.newLinks = cell.links;
    return res;
}

// ===========================================================================
// 11. PE32 Coordinate-Targeted Creature Ranged / Ballistic Fire Check
//     (0x00515350)
// ===========================================================================

bool pe32CanCreatureFireAtPoint(
    const Pe32CoordRangedFireInput& input,
    const Pe32VoxelSolidProbe& isVoxelSolid,
    const Pe32DirectRayCheckFn& directRayCheck) {
    if (input.mapWidthTiles <= 0 || input.mapHeightTiles <= 0 ||
        input.mapDepthTiles <= 0 || input.rangeFine <= 0) {
        return false;
    }
    const std::int32_t spanX = input.mapWidthTiles * 32;
    const std::int32_t spanY = input.mapHeightTiles * 32;
    const std::int32_t spanZ = input.mapDepthTiles * 16;
    const Pe32IntVec3 muzzle{
        pe32BlastWrapCoord(input.shooterFinePos.x + input.shooterAimXY + input.muzzleOffset.x, spanX),
        pe32BlastWrapCoord(input.shooterFinePos.y + input.shooterAimXY + input.muzzleOffset.y, spanY),
        input.shooterFinePos.z + input.shooterAimZ + input.muzzleOffset.z,
    };
    const Pe32IntVec3 target{
        pe32BlastWrapCoord(input.targetFinePos.x, spanX),
        pe32BlastWrapCoord(input.targetFinePos.y, spanY),
        input.targetFinePos.z,
    };
    if (muzzle.z < 0 || muzzle.z >= spanZ || target.z < 0 || target.z >= spanZ) {
        return false;
    }

    // Exact 0x00515372..0x005153ba: spells 0x5d..0x60 (93..96) take ballistic path.
    if (input.rangedSpellId >= 93u && input.rangedSpellId <= 96u) {
        // 0x0051542d: strict '<' sub-tile range check (0x004E1400).
        if (!pe32IsWithinSubTileRange3D(muzzle, target, input.rangeFine,
                                        input.mapWidthTiles, input.mapHeightTiles)) {
            return false;
        }
        // 0x00515505: parabolic ballistic throw-arc solver (0x004E1DB0).
        const auto sol = pe32SolveBallisticThrowVelocity(
            muzzle, target, input.projectileSpeed > 0 ? input.projectileSpeed : 28,
            input.mapWidthTiles, input.mapHeightTiles, input.mapDepthTiles,
            isVoxelSolid, true);
        return sol.clear;
    }

    // Exact 0x00515521..0x005155c4: direct-fire ray check (0x004E1740),
    // returning true iff ray code == 0 (clear) or 5 (reached target).
    if (directRayCheck) {
        const std::int32_t rc = directRayCheck(muzzle, target, input.rangeFine);
        return rc == 0 || rc == 5;
    }
    if (!pe32IsWithinSubTileRange3D(muzzle, target, input.rangeFine,
                                    input.mapWidthTiles, input.mapHeightTiles)) {
        return false;
    }
    return pe32TraceLineOfSightQuarterSub(
        muzzle, target, input.rangeFine,
        input.mapWidthTiles, input.mapHeightTiles, isVoxelSolid);
}

// ===========================================================================
// 12. PE32 17-Slot Spiral Group-Move Destination Spreader (0x00517A50)
// ===========================================================================

Pe32GroupSpreadResult pe32SpreadGroupDestination(
    Pe32IntVec3 anchor,
    std::int32_t cursor,
    bool resetSpiral,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles,
    std::int32_t mapDepthTiles,
    const Pe32GroupCellPredicate& isLegal,
    const Pe32GroupCellPredicate& hasGround,
    const Pe32GroupLinePredicate& hasLine) {
    Pe32GroupSpreadResult res{};
    res.destination = anchor;
    std::int32_t idx = resetSpiral ? 0 : cursor;
    if (mapWidthTiles <= 0 || mapHeightTiles <= 0 || mapDepthTiles <= 0) {
        res.nextCursor = idx;
        return res;
    }

    while (idx <= 16) {
        if (idx == 0) {
            res.destination = anchor;
            res.found = true;
            ++idx;
            break;
        }
        if (idx > 0) {
            const auto [dx, dy] = kPe32GroupSpreadSpiral16[static_cast<std::size_t>(idx - 1)];
            const std::int32_t cx = pe32BlastWrapCoord(anchor.x + dx, mapWidthTiles);
            const std::int32_t cy = pe32BlastWrapCoord(anchor.y + dy, mapHeightTiles);
            std::int32_t cz = anchor.z;
            const auto checkCandidate = [&](Pe32IntVec3 cand) -> bool {
                return (!isLegal || isLegal(cand)) &&
                       (!hasGround || hasGround(cand)) &&
                       (!hasLine || hasLine(anchor, cand));
            };
            if (!isLegal || isLegal({cx, cy, cz})) {
                // Exact 0x00517B92..0x00517C05: z is legal -> check ground & line.
                if ((!hasGround || hasGround({cx, cy, cz})) &&
                    (!hasLine || hasLine(anchor, {cx, cy, cz}))) {
                    res.destination = {cx, cy, cz};
                    res.found = true;
                } else if (hasGround && !hasGround({cx, cy, cz}) && cz > 1) {
                    // Exact 0x00517C0A..0x00517CB5: z legal but lacks ground -> try z-1 (only when z > 1).
                    const Pe32IntVec3 lower{cx, cy, cz - 1};
                    if (checkCandidate(lower)) {
                        res.destination = lower;
                        res.found = true;
                    }
                }
            } else if (cz + 1 < mapDepthTiles) {
                // Exact 0x00517CBA..0x00517D5E: z not legal -> try z+1 (< mapDepth).
                const Pe32IntVec3 upper{cx, cy, cz + 1};
                if (checkCandidate(upper)) {
                    res.destination = upper;
                    res.found = true;
                }
            }
        }
        // Exact 0x00517D73: cursor always increments after each slot test.
        ++idx;
        if (res.found)
            break;
    }

    if (!res.found) {
        res.destination = anchor;
    }
    res.nextCursor = idx;
    return res;
}

// ===========================================================================
// 13. PE32 Map Observation-Point (Place of Power) Proximity Intel Tracker
//     (0x0052B8A0, 0x004F3840, 0x004F38D0, 0x004F3900)
// ===========================================================================

Pe32IntVec3 pe32WrapMapObservationPoint(Pe32IntVec3 rawPoint,
                                        std::int32_t mapWidthTiles,
                                        std::int32_t mapHeightTiles) noexcept {
    if (mapWidthTiles <= 0 || mapHeightTiles <= 0)
        return rawPoint;
    return {
        pe32BlastWrapCoord(rawPoint.x, mapWidthTiles),
        pe32BlastWrapCoord(rawPoint.y, mapHeightTiles),
        rawPoint.z,
    };
}

void pe32RecordObservationPointIntel(Pe32MapObservationIntel& intel,
                                     std::size_t pointIndex,
                                     std::int32_t observerOwner,
                                     std::int32_t holderOwner) noexcept {
    if (pointIndex >= kPe32MaxMapObservationPoints ||
        observerOwner < 0 ||
        static_cast<std::size_t>(observerOwner) >= kPe32ObservationOwners) {
        return;
    }
    intel.lastSeenHolderOwner[pointIndex][static_cast<std::size_t>(observerOwner)] = holderOwner;
    intel.ticksSinceSeen[pointIndex][static_cast<std::size_t>(observerOwner)] = 0u;
}

void pe32AgeObservationPointIntel(Pe32MapObservationIntel& intel) noexcept {
    for (std::size_t p = 0; p < kPe32MaxMapObservationPoints; ++p) {
        for (std::size_t o = 0; o < kPe32ObservationOwners; ++o) {
            auto& age = intel.ticksSinceSeen[p][o];
            if (age < kPe32ObservationPointUnseenAge) {
                ++age;
            }
        }
    }
}

void pe32StepMapObservationPointVisibility(
    Pe32MapObservationIntel& intel,
    const Pe32IntVec3* points,
    std::size_t pointCount,
    const Pe32ObservationPointActor* actors,
    std::size_t actorCount,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles) noexcept {
    if (!points || pointCount == 0u || mapWidthTiles <= 0 || mapHeightTiles <= 0)
        return;
    const std::size_t clampedCount =
        std::min(pointCount, kPe32MaxMapObservationPoints);
    if (intel.scanCursor < 0 ||
        static_cast<std::size_t>(intel.scanCursor) >= clampedCount) {
        intel.scanCursor = 0;
    }
    const std::size_t ptIdx = static_cast<std::size_t>(intel.scanCursor);
    const Pe32IntVec3 pt = pe32WrapMapObservationPoint(
        points[ptIdx], mapWidthTiles, mapHeightTiles);

    // Pass 1 (0x0052B915..0x0052B9E3): find first active claiming creature
    // ([creature+0xfc] != 0) within 3D toroidal tile radius 3 (0x004E1380).
    std::int32_t holderOwner = -1;
    if (actors && actorCount > 0u) {
        for (std::size_t i = 0; i < actorCount; ++i) {
            const auto& a = actors[i];
            if (!a.active || !a.canClaimObservationPoint)
                continue;
            if (pe32CheckTileRange3D(a.tile, pt, 3, mapWidthTiles, mapHeightTiles).withinRange) {
                holderOwner = a.owner;
                break;
            }
        }

        // Pass 2 (0x0052B9FC..0x0052BADC): every active creature within 3D toroidal
        // tile radius 10 (0x004E1380) observes holderOwner for its own owner.
        for (std::size_t i = 0; i < actorCount; ++i) {
            const auto& a = actors[i];
            if (!a.active)
                continue;
            if (pe32CheckTileRange3D(a.tile, pt, 10, mapWidthTiles, mapHeightTiles).withinRange) {
                pe32RecordObservationPointIntel(intel, ptIdx, a.owner, holderOwner);
            }
        }
    }

    // Exact 0x0052BAE1: increment scan cursor.
    ++intel.scanCursor;
}

std::optional<std::int32_t> pe32ObservedPointHolder(
    const Pe32MapObservationIntel& intel,
    std::size_t pointIndex,
    std::int32_t observerOwner) noexcept {
    if (pointIndex >= kPe32MaxMapObservationPoints ||
        observerOwner < 0 ||
        static_cast<std::size_t>(observerOwner) >= kPe32ObservationOwners) {
        return std::nullopt;
    }
    const std::size_t o = static_cast<std::size_t>(observerOwner);
    if (intel.ticksSinceSeen[pointIndex][o] >= kPe32ObservationPointUnseenAge)
        return std::nullopt;
    return intel.lastSeenHolderOwner[pointIndex][o];
}

// ===========================================================================
// 14. PE32 Petrified / Frozen Fall-Shatter Check (0x00513AF0, 0x00513E40)
// ===========================================================================

Pe32FallShatterOutcome pe32EvaluateFallShatter(
    const Pe32FallShatterInput& input,
    const std::function<std::uint32_t()>& nextRandom,
    std::int32_t petrifyShatterThreshold,
    std::int32_t freezeShatterThreshold) {
    Pe32FallShatterOutcome out;
    // Exact 0x00513AF9..0x00513B2C: exclude wizard species {0, 24, 25, 26},
    // require mode == 1 (petrified) or mode == 2 (frozen).
    if (input.species == 0 || input.species == 24 || input.species == 25 ||
        input.species == 26) {
        return out;
    }
    if (input.mode != 1 && input.mode != 2)
        return out;

    out.eligible = true;

    // Exact 0x00513B32..0x00513BB2: chance = (startZ - landZ) * 10 when landZ > waterline,
    // halved via signed division toward zero when terrain+0xf0 == 1 (softGround).
    std::int32_t chance = 0;
    if (input.landZ > input.waterline) {
        chance = (input.startZ - input.landZ) * 10;
        if (input.softGround)
            chance /= 2;
    }
    out.chancePct = chance;

    // Exact 0x00513BB2..0x00513BD0: always consumes 1 PRNG draw once eligible:
    // roll = ((rand() & 0x7fffffff) % 99) + 1  (range 1..99).
    const std::uint32_t raw = nextRandom ? nextRandom() : 0u;
    out.rngConsumed = true;
    out.roll = static_cast<std::int32_t>((raw & 0x7fffffffu) % 99u) + 1;

    // Exact 0x00513BE9..0x00513C1B: shatter triggers iff roll < chance.
    if (out.roll < out.chancePct) {
        out.triggered = true;
        out.shatterDamageArg =
            (input.mode == 2) ? freezeShatterThreshold : petrifyShatterThreshold;
        // Exact 0x00513E44..0x00513E51: 0x00513E40 skips destroying species 27 (0x1b).
        out.shattered = (input.species != 27);
    }
    return out;
}

// ===========================================================================
// 15. PE32 6-Face Voxel Contact & Floating-Terrain Collapse
//     (0x004E3990, 0x00501810, 0x0046F2F0, 0x0046F800)
// ===========================================================================

std::int32_t pe32CountVoxelFaceContact(const Pe32VoxelMask32& shapeA,
                                       const Pe32VoxelMask32& shapeB,
                                       std::int32_t dx,
                                       std::int32_t dy,
                                       std::int32_t dz) noexcept {
    std::int32_t count = 0;
    // Exact branch order from 0x004E399C..0x004E3B80:
    // 1. dz == -1: A bottom face (z=0) vs B top face (z=3)
    if (dz == -1) {
        for (std::int32_t x = 0; x < 8; ++x) {
            for (std::int32_t y = 0; y < 8; ++y) {
                if (pe32IsTerrainVoxelSolid(shapeA, x, y, 0) &&
                    pe32IsTerrainVoxelSolid(shapeB, x, y, 3)) {
                    ++count;
                }
            }
        }
        return count;
    }
    // 2. dz == +1: A top face (z=3) vs B bottom face (z=0)
    if (dz == 1) {
        for (std::int32_t x = 0; x < 8; ++x) {
            for (std::int32_t y = 0; y < 8; ++y) {
                if (pe32IsTerrainVoxelSolid(shapeB, x, y, 0) &&
                    pe32IsTerrainVoxelSolid(shapeA, x, y, 3)) {
                    ++count;
                }
            }
        }
        return count;
    }
    // 3. dx == +1: A east face (x=7) vs B west face (x=0)
    if (dx == 1) {
        for (std::int32_t y = 0; y < 8; ++y) {
            for (std::int32_t z = 0; z < 4; ++z) {
                if (pe32IsTerrainVoxelSolid(shapeB, 0, y, z) &&
                    pe32IsTerrainVoxelSolid(shapeA, 7, y, z)) {
                    ++count;
                }
            }
        }
        return count;
    }
    // 4. dx == -1: A west face (x=0) vs B east face (x=7)
    if (dx == -1) {
        for (std::int32_t y = 0; y < 8; ++y) {
            for (std::int32_t z = 0; z < 4; ++z) {
                if (pe32IsTerrainVoxelSolid(shapeA, 0, y, z) &&
                    pe32IsTerrainVoxelSolid(shapeB, 7, y, z)) {
                    ++count;
                }
            }
        }
        return count;
    }
    // 5. dy == +1: A south face (y=7) vs B north face (y=0)
    if (dy == 1) {
        for (std::int32_t x = 0; x < 8; ++x) {
            for (std::int32_t z = 0; z < 4; ++z) {
                if (pe32IsTerrainVoxelSolid(shapeB, x, 0, z) &&
                    pe32IsTerrainVoxelSolid(shapeA, x, 7, z)) {
                    ++count;
                }
            }
        }
        return count;
    }
    // 6. dy == -1: A north face (y=0) vs B south face (y=7)
    if (dy == -1) {
        for (std::int32_t x = 0; x < 8; ++x) {
            for (std::int32_t z = 0; z < 4; ++z) {
                if (pe32IsTerrainVoxelSolid(shapeA, x, 0, z) &&
                    pe32IsTerrainVoxelSolid(shapeB, x, 7, z)) {
                    ++count;
                }
            }
        }
        return count;
    }
    return 0;
}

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
                                          const Pe32BlockVoxelProbe& blockMaskAt) {
    // Exact 0x0050181B..0x00501899 bounds checks.
    if (mapWidthTiles <= 0 || mapHeightTiles <= 0 || mapDepthTiles <= 0 ||
        !cellKindAt || !blockMaskAt) {
        return 0;
    }
    if (x1 < 0 || x1 >= mapWidthTiles || x2 < 0 || x2 >= mapWidthTiles ||
        y1 < 0 || y1 >= mapHeightTiles || y2 < 0 || y2 >= mapHeightTiles ||
        z1 < 0 || z1 >= mapDepthTiles || z2 < 0 || z2 >= mapDepthTiles) {
        return 0;
    }
    const std::uint16_t k1 = cellKindAt(x1, y1, z1);
    const std::uint16_t k2 = cellKindAt(x2, y2, z2);
    const Pe32VoxelMask32* m1 = blockMaskAt(k1);
    const Pe32VoxelMask32* m2 = blockMaskAt(k2);
    if (!m1 || !m2)
        return 0;
    return pe32CountVoxelFaceContact(*m1, *m2, x2 - x1, y2 - y1, z2 - z1);
}

std::vector<Pe32IntVec3> pe32FindFloatingTerrainCollapse(
    const std::vector<Pe32IntVec3>& removedCells,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles,
    std::int32_t mapDepthTiles,
    const Pe32CellKindProbe& cellKindAt,
    const Pe32BlockVoxelProbe& blockMaskAt,
    const Pe32CellAnchoredProbe& isAnchored,
    std::size_t maxVisitNodes) {
    std::vector<Pe32IntVec3> collapsed;
    if (removedCells.empty() || mapWidthTiles <= 0 || mapHeightTiles <= 0 ||
        mapDepthTiles <= 0 || !cellKindAt || !blockMaskAt || !isAnchored) {
        return collapsed;
    }
    const std::size_t plane =
        static_cast<std::size_t>(mapWidthTiles) * static_cast<std::size_t>(mapHeightTiles);
    auto pack = [&](Pe32IntVec3 p) -> std::size_t {
        return static_cast<std::size_t>(p.z) * plane +
               static_cast<std::size_t>(p.y) * static_cast<std::size_t>(mapWidthTiles) +
               static_cast<std::size_t>(p.x);
    };
    auto inBounds = [&](std::int32_t x, std::int32_t y, std::int32_t z) -> bool {
        return x >= 0 && x < mapWidthTiles && y >= 0 && y < mapHeightTiles &&
               z >= 0 && z < mapDepthTiles;
    };

    std::vector<Pe32IntVec3> seeds;
    std::unordered_set<std::size_t> seedSeen;
    for (const auto& rc : removedCells) {
        for (const auto& nb : kPe32FaceNeighbors6) {
            const std::int32_t nx = rc.x + nb.dx;
            const std::int32_t ny = rc.y + nb.dy;
            const std::int32_t nz = rc.z + nb.dz;
            if (!inBounds(nx, ny, nz))
                continue;
            const Pe32IntVec3 p{nx, ny, nz};
            const std::size_t key = pack(p);
            if (!seedSeen.insert(key).second)
                continue;
            if (cellKindAt(nx, ny, nz) == 0u || isAnchored(nx, ny, nz))
                continue;
            seeds.push_back(p);
        }
    }

    std::unordered_set<std::size_t> collapsedSet;
    std::unordered_set<std::size_t> supportedSet;

    for (const auto& seed : seeds) {
        const std::size_t seedKey = pack(seed);
        if (collapsedSet.count(seedKey) || supportedSet.count(seedKey))
            continue;

        // Exact 0x0046F800..0x0046F864 fast check: if all 6 faces have zero voxel contact,
        // collapse immediately without running the BFS flood-fill.
        bool hasAnyFaceContact = false;
        for (const auto& nb : kPe32FaceNeighbors6) {
            const std::int32_t nx = seed.x + nb.dx;
            const std::int32_t ny = seed.y + nb.dy;
            const std::int32_t nz = seed.z + nb.dz;
            if (!inBounds(nx, ny, nz))
                continue;
            if (cellKindAt(nx, ny, nz) == 0u)
                continue;
            if (pe32CountMapVoxelFaceContact(seed.x, seed.y, seed.z, nx, ny, nz,
                                             mapWidthTiles, mapHeightTiles, mapDepthTiles,
                                             cellKindAt, blockMaskAt) >= 1) {
                hasAnyFaceContact = true;
                break;
            }
        }
        if (!hasAnyFaceContact) {
            collapsedSet.insert(seedKey);
            collapsed.push_back(seed);
            continue;
        }

        // Exact 0x0046F880..0x0046F918 bounded flood-fill (budget maxVisitNodes = 512):
        // follow 6-face edges with voxel contact >= 1 looking for any anchored tile.
        std::queue<Pe32IntVec3> q;
        std::vector<Pe32IntVec3> component;
        std::unordered_set<std::size_t> visited;
        q.push(seed);
        visited.insert(seedKey);
        bool reachedAnchor = false;
        bool hitBudget = false;

        while (!q.empty()) {
            const Pe32IntVec3 cur = q.front();
            q.pop();
            component.push_back(cur);
            if (component.size() >= maxVisitNodes) {
                hitBudget = true;
                break;
            }
            for (const auto& nb : kPe32FaceNeighbors6) {
                const std::int32_t nx = cur.x + nb.dx;
                const std::int32_t ny = cur.y + nb.dy;
                const std::int32_t nz = cur.z + nb.dz;
                if (!inBounds(nx, ny, nz))
                    continue;
                if (cellKindAt(nx, ny, nz) == 0u)
                    continue;
                const Pe32IntVec3 next{nx, ny, nz};
                const std::size_t nextKey = pack(next);
                if (collapsedSet.count(nextKey) || visited.count(nextKey))
                    continue;
                if (pe32CountMapVoxelFaceContact(cur.x, cur.y, cur.z, nx, ny, nz,
                                                 mapWidthTiles, mapHeightTiles, mapDepthTiles,
                                                 cellKindAt, blockMaskAt) < 1) {
                    continue;
                }
                if (isAnchored(nx, ny, nz) || supportedSet.count(nextKey)) {
                    reachedAnchor = true;
                    break;
                }
                visited.insert(nextKey);
                q.push(next);
            }
            if (reachedAnchor)
                break;
        }

        if (reachedAnchor || hitBudget) {
            for (const auto& p : component)
                supportedSet.insert(pack(p));
        } else {
            for (const auto& p : component) {
                if (collapsedSet.insert(pack(p)).second)
                    collapsed.push_back(p);
            }
        }
    }

    return collapsed;
}

// ===========================================================================
// 16. PE32 Gooey Blob Action-18 HTH[22] Strike (0x0050EC80)
// ===========================================================================

Pe32GooeyBlobStrikeOutcome pe32EvaluateGooeyBlobStrike(
    std::uint16_t cellFlags,
    bool hasGooeyBlobObject,
    std::int32_t blobHp,
    std::int32_t hthAgainstGooeyBlob,
    const std::function<std::uint32_t()>& nextRandom) {
    Pe32GooeyBlobStrikeOutcome out;
    out.newHp = blobHp;
    // Exact 0x0050ECB9..0x0050ED05: requires (flags & 0x30) != 0, (flags & 0x10) == 0,
    // and valid EffectType 0x1a (26 = Gooey Blob).
    if ((cellFlags & 0x30u) == 0u || (cellFlags & 0x10u) != 0u || !hasGooeyBlobObject)
        return out;
    if (hthAgainstGooeyBlob <= 0)
        return out;

    // Exact 0x0050ED18..0x0050ED51: damage = ((rand() & 0x7fffffff) % hth22) + hth22.
    const std::uint32_t raw = nextRandom ? nextRandom() : 0u;
    const std::int32_t roll =
        static_cast<std::int32_t>((raw & 0x7fffffffu) %
                                  static_cast<std::uint32_t>(hthAgainstGooeyBlob));
    out.struck = true;
    out.damage = roll + hthAgainstGooeyBlob;
    const std::int32_t after = blobHp - out.damage;
    // Exact 0x0050ED57..0x0050ED75: if after < 11 (<= 10), subtract extra 10 and
    // latch actor+0x688 = 1 (destroyed); else invoke 0x0049A560 hit animation.
    if (after < 11) {
        out.newHp = after - 10;
        out.destroyed = true;
        out.playHitAnimation = false;
    } else {
        out.newHp = after;
        out.destroyed = false;
        out.playHitAnimation = true;
    }
    return out;
}

// ===========================================================================
// 17. PE32 Falling Corpse Cell Flag Update (0x00509630)
// ===========================================================================

Pe32CellFlagUpdate pe32RelocateDeadOldCellFlags(
    const Pe32CorpseRelocateOldCellInput& oldCell) noexcept {
    Pe32CellFlagUpdate out{oldCell.links, oldCell.flags};
    // Exact 0x005096B3..0x005096F9: only clear corpse bit when this corpse is the sole
    // actor at oldCell (count == 1).
    if (oldCell.actorsAtOldCell != 1u)
        return out;
    out.flags = static_cast<std::uint16_t>(out.flags & 0xdfffu);
    if (oldCell.kind == 0u &&
        oldCell.objSlot == 0xffffu &&
        oldCell.occupant == 0xffffu &&
        oldCell.auxSlot == 0xffffu &&
        (out.flags & 0x2000u) == 0u &&
        oldCell.mistAllowsOpenBit) {
        out.links = static_cast<std::uint16_t>(out.links | 0x0080u);
    }
    return out;
}

Pe32CellFlagUpdate pe32RelocateDeadNewCellFlags(
    std::uint16_t newLinks,
    std::uint16_t newFlags) noexcept {
    // Exact 0x0050973F..0x0050974B: set corpse bit 0x2000 on flags (+0xa),
    // clear empty/open bit 0x0080 on links (+0x8).
    return Pe32CellFlagUpdate{
        static_cast<std::uint16_t>(newLinks & 0xff7fu),
        static_cast<std::uint16_t>(newFlags | 0x2000u)};
}

// ===========================================================================
// 18. PE32 3D Toroidal Bresenham Path Check (0x004F61F0, 0x004DF6E0, 0x004DF500)
// ===========================================================================

bool pe32CheckBresenhamPath3D(Pe32IntVec3 from,
                              Pe32IntVec3 to,
                              std::int32_t mapWidthTiles,
                              std::int32_t mapHeightTiles,
                              const Pe32StepMovePredicate& testStep) {
    if (mapWidthTiles <= 0 || mapHeightTiles <= 0 || !testStep)
        return false;
    auto wrapCoord = [](std::int32_t v, std::int32_t span) -> std::int32_t {
        while (v < 0)
            v += span;
        while (v >= span)
            v -= span;
        return v;
    };

    Pe32IntVec3 cur{wrapCoord(from.x, mapWidthTiles),
                    wrapCoord(from.y, mapHeightTiles),
                    from.z};
    const Pe32IntVec3 goal{wrapCoord(to.x, mapWidthTiles),
                           wrapCoord(to.y, mapHeightTiles),
                           to.z};

    std::int32_t dist = 0;
    Pe32Ray3D ray = Pe32Ray3D::init(cur.x, cur.y, cur.z,
                                    goal.x, goal.y, goal.z,
                                    mapWidthTiles, mapHeightTiles,
                                    /*scale=*/1, &dist);
    dist = 0;

    // Exact 0x004F624E..0x004F6380 loop with safety cap against degenerate inputs.
    const std::int32_t maxSteps =
        4 * (mapWidthTiles + mapHeightTiles + std::abs(goal.z - cur.z) + 16);
    std::int32_t steps = 0;
    while (cur != goal) {
        if (++steps > maxSteps)
            return false;
        const Pe32IntVec3 prev = cur;
        ray.step(cur.x, cur.y, cur.z, dist);
        cur.x = wrapCoord(cur.x, mapWidthTiles);
        cur.y = wrapCoord(cur.y, mapHeightTiles);
        if (!testStep(prev, cur))
            return false;
    }
    return true;
}

// ===========================================================================
// 19. PE32 RNG Unused-PoP Allocation (0x004F0E70)
// ===========================================================================

Pe32PoPAllocationResult pe32AllocateRandomUnusedPoP(
    std::vector<Pe32PoPSpawnSlot>& slots,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles,
    bool popBlockClassIs16,
    const std::function<std::uint32_t()>& nextRandom) {
    Pe32PoPAllocationResult out;
    const std::size_t count = slots.size();
    std::size_t idx = 0u;
    // Exact 0x004F0E7E..0x004F0E93: initial draw before scanning for unused slots.
    if (count != 0u) {
        const std::uint32_t raw = nextRandom ? nextRandom() : 0u;
        ++out.rngDraws;
        idx = static_cast<std::size_t>((raw & 0x7fffffffu) %
                                       static_cast<std::uint32_t>(count));
    }

    // Exact 0x004F0EB0..0x004F0ED5: verify at least one unused slot exists.
    bool anyUnused = false;
    for (std::size_t i = 0; i < count; ++i) {
        if (!slots[i].used) {
            anyUnused = true;
            break;
        }
    }
    if (!anyUnused)
        return out;

    // Exact 0x004F0EE4..0x004F0F2B: re-roll while selected slot is already used.
    while (slots[idx].used) {
        const std::uint32_t raw = nextRandom ? nextRandom() : 0u;
        ++out.rngDraws;
        idx = static_cast<std::size_t>((raw & 0x7fffffffu) %
                                       static_cast<std::uint32_t>(count));
    }

    auto wrapCoord = [](std::int32_t v, std::int32_t span) -> std::int32_t {
        if (span <= 0)
            return v;
        while (v < 0)
            v += span;
        while (v >= span)
            v -= span;
        return v;
    };

    auto& chosen = slots[idx];
    chosen.used = true;
    out.allocated = true;
    out.slotIndex = idx;
    out.x = wrapCoord(chosen.x, mapWidthTiles);
    out.y = wrapCoord(chosen.y, mapHeightTiles);
    out.z = chosen.z + (popBlockClassIs16 ? 1 : 0);
    return out;
}

// ===========================================================================
// 20. PE32 Map::IsFootprintBlocked (0x004F13F0) &
//     Map::FindNearestValidPlacement (0x004F5230) (GAP-1K-12)
// ===========================================================================

bool pe32IsFootprintBlocked(Pe32IntVec3 pos,
                            std::int32_t footprintWidth,
                            std::int32_t footprintHeight,
                            std::int32_t ignoreSlot,
                            std::int32_t mapWidthTiles,
                            std::int32_t mapHeightTiles,
                            std::int32_t mapDepthTiles,
                            const Pe32FootprintCellProbe& probeCell) {
    if (!probeCell || mapWidthTiles <= 0 || mapHeightTiles <= 0 || mapDepthTiles <= 0 ||
        pos.z < 0 || pos.z >= mapDepthTiles) {
        return true;
    }
    const std::int32_t w = std::max<std::int32_t>(1, footprintWidth);
    const std::int32_t h = std::max<std::int32_t>(1, footprintHeight);

    for (std::int32_t dy = 0; dy < w; ++dy) {
        const std::int32_t ty = wrapPositive(pos.y + dy, mapHeightTiles);
        for (std::int32_t dx = 0; dx < w; ++dx) {
            const std::int32_t tx = wrapPositive(pos.x + dx, mapWidthTiles);
            // Base slice z = pos.z
            const auto base = probeCell(tx, ty, pos.z);
            // G03 (0x004f1465): flags_0a & 0x80 unlocked-door bypasses base occupancy check.
            if ((base.flags & 0x80u) == 0u) {
                if ((base.flags & 0x03u) != 0u && base.occupant != 0xffffu &&
                    static_cast<std::int32_t>(base.occupant) != ignoreSlot) {
                    return true;
                }
            }
            // Upper headroom slices z + k (k = 1 .. h - 1)
            for (std::int32_t k = 1; k < h; ++k) {
                const std::int32_t uz = pos.z + k;
                // G05 (0x004f14ae): headroom slice >= mapDepth returns blocked.
                if (uz >= mapDepthTiles)
                    return true;
                const auto up = probeCell(tx, ty, uz);
                // G06 (0x004f14ba): flags_0a & 0x80 bypasses both occupant & terrain.
                if ((up.flags & 0x80u) != 0u)
                    continue;
                if ((up.flags & 0x03u) != 0u && up.occupant != 0xffffu &&
                    static_cast<std::int32_t>(up.occupant) != ignoreSlot) {
                    return true;
                }
                // G07 (0x004f14f0): upper tileId != 0 with classification_94 > 0 is blocked;
                // classification_94 == 0 above base is passable.
                if (up.tileId != 0u && up.classification94 > 0)
                    return true;
            }
        }
    }
    return false;
}

Pe32NearestPlacementResult pe32FindNearestValidPlacement(
    const Pe32NearestPlacementInput& in,
    const std::function<std::uint32_t()>& rngNext,
    const std::function<bool(Pe32IntVec3)>& isLegalCell,
    const std::function<bool(Pe32IntVec3)>& isBlockedCell,
    const std::function<bool(Pe32IntVec3)>& isSupportedGround,
    const std::function<bool(Pe32IntVec3)>& isUnoccupiedCell,
    const std::function<bool(Pe32IntVec3, Pe32IntVec3)>& isReachable) {
    Pe32NearestPlacementResult out{};
    if (in.mapWidthTiles <= 0 || in.mapHeightTiles <= 0 || in.mapDepthTiles <= 0 ||
        !isLegalCell || !isBlockedCell || !isSupportedGround || !isUnoccupiedCell) {
        return out;
    }

    bool hasFallback = false;
    Pe32IntVec3 fallbackCell{};

    for (std::int32_t r = 0; r <= 5; ++r) {
        for (std::int32_t k = 0; k <= r; ++k) {
            std::int32_t count = (r == 0) ? 2 : 4;
            if (k != 0)
                count *= 2;
            if (r == k)
                count /= 2;
            std::array<std::int32_t, 8> bag{{0, 1, 2, 3, 4, 5, 6, 7}};
            std::int32_t rem = count;
            while (rem > 0) {
                const std::uint32_t raw = rngNext ? rngNext() : 0u;
                const std::int32_t pick = static_cast<std::int32_t>(
                    (raw & 0x7fffffffu) % static_cast<std::uint32_t>(rem));
                const std::int32_t oct = bag[static_cast<std::size_t>(pick)];
                bag[static_cast<std::size_t>(pick)] = bag[static_cast<std::size_t>(rem - 1)];
                --rem;

                std::int32_t ox = 0;
                std::int32_t oy = 0;
                // Exact Chaos.exe 0x004f5a14 jump table (0x004f537b..0x004f54ca):
                // Cases 0..3 are 90-degree rotations of (+r, +k) so k==0 / k==r (count==4)
                // cover all 4 distinct cardinals / diagonals without duplicates;
                // Cases 4..7 are the 4 mirrored reflections for 0 < k < r (count==8).
                switch (oct) {
                case 0: ox = r; oy = k; break;
                case 1: ox = -k; oy = r; break;
                case 2: ox = -r; oy = -k; break;
                case 3: ox = k; oy = -r; break;
                case 4: ox = k; oy = r; break;
                case 5: ox = -r; oy = k; break;
                case 6: ox = -k; oy = -r; break;
                case 7: ox = r; oy = -k; break;
                default: continue;
                }

                std::int32_t nx = in.anchor.x + ox;
                std::int32_t ny = in.anchor.y + oy;
                if (in.wrapToroidal) {
                    nx = wrapPositive(nx, in.mapWidthTiles);
                    ny = wrapPositive(ny, in.mapHeightTiles);
                } else if (nx < 0 || nx >= in.mapWidthTiles ||
                           ny < 0 || ny >= in.mapHeightTiles) {
                    continue;
                }

                // G03 (0x004f5503): vertical probe dz = 0..3 (z + dz < depth, then z - dz >= 0).
                bool foundZ = false;
                std::int32_t candZ = in.anchor.z;
                for (std::int32_t dz = 0; dz <= 3; ++dz) {
                    const std::int32_t upZ = in.anchor.z + dz;
                    if (upZ >= 0 && upZ < in.mapDepthTiles &&
                        isLegalCell({nx, ny, upZ}) && !isBlockedCell({nx, ny, upZ})) {
                        candZ = upZ;
                        foundZ = true;
                        break;
                    }
                    if (dz > 0) {
                        const std::int32_t dnZ = in.anchor.z - dz;
                        if (dnZ >= 0 && dnZ < in.mapDepthTiles &&
                            isLegalCell({nx, ny, dnZ}) && !isBlockedCell({nx, ny, dnZ})) {
                            candZ = dnZ;
                            foundZ = true;
                            break;
                        }
                    }
                }
                if (!foundZ)
                    continue;

                // G04 (0x004f561c / 0x004f5626): flying or aquatic (kind==2 && z < waterLevel)
                // bypasses gravity drop & ground support.
                const bool bypassGravity =
                    in.canFly || (in.movementKind == 2 && candZ < in.waterLevel);
                if (!bypassGravity) {
                    // G05 (0x004f5665): downward gravity drop while unsupported and z - 1 is clear.
                    while (candZ > 0 && !isSupportedGround({nx, ny, candZ})) {
                        const Pe32IntVec3 below{nx, ny, candZ - 1};
                        if (!isLegalCell(below) || isBlockedCell(below))
                            break;
                        --candZ;
                    }
                    if (!isSupportedGround({nx, ny, candZ}))
                        continue;
                }

                const Pe32IntVec3 cand{nx, ny, candZ};
                // G06 (0x004f57cd): unoccupied returns immediately if no fallback latched,
                // else validates reachability from latched fallback; occupied latches first
                // fallback unless species == 22 (0x16).
                if (isUnoccupiedCell(cand)) {
                    if (!hasFallback || !isReachable || isReachable(fallbackCell, cand)) {
                        out.found = true;
                        out.usedOccupiedFallback = false;
                        out.cell = cand;
                        return out;
                    }
                } else if (!hasFallback && in.speciesId != 0x16) {
                    hasFallback = true;
                    fallbackCell = cand;
                }
            }
        }
    }

    if (hasFallback) {
        out.found = true;
        out.usedOccupiedFallback = true;
        out.cell = fallbackCell;
    }
    return out;
}

// ===========================================================================
// 21. PE32 Effect::TraceSkyDropImpact (0x0048A270, GAP-512B-36)
// ===========================================================================

Pe32SkyDropResult pe32TraceSkyDropImpact(
    Pe32IntVec3 targetSub,
    std::int32_t casterSlot,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles,
    std::int32_t mapDepthTiles,
    const Pe32SkyDropCellProbe& getCell,
    const Pe32SkyDropVoxelProbe& isVoxelSolid,
    const Pe32SkyDropCreatureLookup& getCreature,
    std::optional<Pe32IntVec3> neighborAnchorCell) {
    Pe32SkyDropResult out{};
    if (mapWidthTiles <= 0 || mapHeightTiles <= 0 || mapDepthTiles <= 0 || !getCell) {
        out.valid = false;
        return out;
    }

    // Exact 0x0048A282..0x0048A2D0: initialize startZ = mapDepth * 16, state = 3,
    // prevZLayer = -1, column tile (colX, colY) and sub-voxel (vx, vy).
    std::int32_t state = 3;
    std::int32_t curFineZ = mapDepthTiles << 4;
    std::int32_t prevZLayer = -1;
    std::int32_t cachedVz = -1;
    const std::int32_t colX = static_cast<std::int32_t>(static_cast<std::uint32_t>(targetSub.x) >> 5);
    const std::int32_t colY = static_cast<std::int32_t>(static_cast<std::uint32_t>(targetSub.y) >> 5);
    const std::int32_t vx = static_cast<std::int32_t>((static_cast<std::uint32_t>(targetSub.x) >> 2) & 7u);
    const std::int32_t vy = static_cast<std::int32_t>((static_cast<std::uint32_t>(targetSub.y) >> 2) & 7u);
    // Reject negative sub-coordinates explicitly (unsigned shr in x86 produces huge positive >= mapW).
    if (targetSub.x < 0 || targetSub.y < 0) {
        out.valid = false;
        return out;
    }

    Pe32SkyDropCellInfo curCell{};
    out.impactFineZ = targetSub.z;
    out.hitCreatureSlot = -1;

    // Exact 0x0048A2D4..0x0048A4FC descent loop: decrements fineZ by 1 per step.
    for (;;) {
        --curFineZ;
        const std::int32_t cz =
            curFineZ >= 0
                ? static_cast<std::int32_t>(static_cast<std::uint32_t>(curFineZ) >> 4)
                : -1;

        // G01 (0x0048A2F6..0x0048A32A): OOB column or Z aborts Effect::Init (returns 0).
        if (colX < 0 || colX >= mapWidthTiles ||
            colY < 0 || colY >= mapHeightTiles ||
            cz < 0 || cz >= mapDepthTiles) {
            out.valid = false;
            return out;
        }

        const std::int32_t vz =
            static_cast<std::int32_t>((static_cast<std::uint32_t>(curFineZ) >> 2) & 3u);

        // G02 (0x0048A33E): refresh cell & tileDef only on Z-layer transitions.
        if (cz != prevZLayer) {
            prevZLayer = cz;
            curCell = getCell(colX, colY, cz);
            ++out.zLayerRefreshes;
        }

        // G03 (0x0048A398): target end-Z arrival latches [esi+0x40] = 0x20, target = -1, state = 1.
        if (curFineZ == targetSub.z) {
            out.impactFineZ = 0x20;
            out.hitCreatureSlot = -1;
            out.reachedTargetEndZ = true;
            state = 1;
        }

        // G04 (0x0048A3B6 / 0x0048A3D0): test 8x8x4 terrain voxel solidity on vz change.
        if (vz != cachedVz) {
            if (isVoxelSolid && isVoxelSolid(curCell.tileId, vx, vy, vz)) {
                out.impactFineZ = curFineZ;
                out.hitCreatureSlot = -1;
                out.hitTerrainVoxel = true;
                state = 1;
            }
            cachedVz = vz;
        }

        // 27-neighbor 3D creature hitbox scan (0x0048A3ED..0x0048A4EF).
        const Pe32IntVec3 anchor = neighborAnchorCell.value_or(Pe32IntVec3{colX, colY, cz});
        for (std::size_t i = 0u; i < kPe32NeighborOffsets27.size(); ++i) {
            Pe32SkyDropCellInfo nCell{};
            if (i == 0u) {
                nCell = curCell;
            } else {
                const auto& off = kPe32NeighborOffsets27[i];
                std::int32_t nx = anchor.x + off.x;
                while (nx < 0)
                    nx += mapWidthTiles;
                while (nx >= mapWidthTiles)
                    nx -= mapWidthTiles;
                std::int32_t ny = anchor.y + off.y;
                while (ny < 0)
                    ny += mapHeightTiles;
                while (ny >= mapHeightTiles)
                    ny -= mapHeightTiles;
                const std::int32_t nz = anchor.z + off.z;
                // G05 (0x0048A455 / 0x0048A461): skip out-of-range neighbor Z layers.
                if (nz < 0 || nz >= mapDepthTiles)
                    continue;
                nCell = getCell(nx, ny, nz);
            }

            if (nCell.occupant == 0xffffu)
                continue;
            const std::int32_t occSlot = static_cast<std::int32_t>(nCell.occupant);
            // G06 (0x0048A4A1): exclude caster self-slot from sky-drop hit.
            if (occSlot == casterSlot)
                continue;
            if (!getCreature)
                continue;
            const auto targetOpt = getCreature(occSlot);
            if (!targetOpt)
                continue;
            const auto& tgt = *targetOpt;
            const std::int32_t dx = targetSub.x - tgt.subPos.x;
            const std::int32_t dy = targetSub.y - tgt.subPos.y;
            const std::int32_t dz = curFineZ - tgt.subPos.z;
            // G07 (0x0048A4E9): 3D creature hitbox interception (0x004E1200).
            if (tgt.hitbox.contains(dx, dy, dz)) {
                out.valid = true;
                out.state = state;
                out.impactFineZ = curFineZ;
                out.hitCreatureSlot = tgt.creatureId >= 0 ? tgt.creatureId : occSlot;
                out.resetStartFineZ = (mapDepthTiles << 4) - 1;
                return out;
            }
        }

        // G08 (0x0048A4FA): continue descending while state == 3; otherwise finish & reset startZ.
        if (state != 3) {
            out.valid = true;
            out.state = state;
            out.resetStartFineZ = (mapDepthTiles << 4) - 1;
            return out;
        }
    }
}

// ===========================================================================
// 13. PE32 Ballistic Throw Apex Fallback & Moving-Caster Lead (0x004E1DB0)
// ===========================================================================

Pe32BallisticThrowSolution pe32SolveBallisticThrowVelocity(
    const std::vector<Pe32BallisticApexCandidate>& candidates,
    const Pe32MovingCasterMotion& caster) noexcept {
    Pe32BallisticThrowSolution out{};
    if (candidates.empty())
        return out;

    // Exact 0x004E2B56 (G07): choose first unobstructed apex; otherwise choose
    // blocked fallback with highest speedSquared (0x004E2B5A).
    bool foundUnobstructed = false;
    std::size_t bestIdx = 0u;
    float bestBlockedVsq = -1.0f;
    for (std::size_t i = 0u; i < candidates.size(); ++i) {
        const auto& cand = candidates[i];
        if (!cand.blocked) {
            bestIdx = i;
            foundUnobstructed = true;
            break;
        }
        if (cand.speedSquared > bestBlockedVsq) {
            bestBlockedVsq = cand.speedSquared;
            bestIdx = i;
        }
    }

    out.unobstructed = foundUnobstructed;
    out.usedBlockedFallback = !foundUnobstructed;
    out.selectedIndex = bestIdx;
    out.vx = candidates[bestIdx].vx;
    out.vy = candidates[bestIdx].vy;
    out.vz = candidates[bestIdx].vz;

    // Exact 0x004E2C53..0x004E2E10 (G08): moving-caster launch velocity lead
    // when 0 <= casterSlot < 125 (0x7d) and casterAction ([esi+0x5fc]) == 2.
    if (caster.casterSlot >= 0 && caster.casterSlot < 125 &&
        caster.casterAction == 2u && caster.moveSpeed > 0u) {
        auto wrapDelta = [](std::int32_t to, std::int32_t from, std::int32_t span) -> std::int32_t {
            std::int32_t d = to - from;
            if (span > 0) {
                const std::int32_t half = span / 2;
                if (d > half)
                    d -= span;
                else if (d < -half)
                    d += span;
            }
            return d;
        };
        const std::int32_t dx = wrapDelta(caster.waypointCell.x, caster.casterCell.x, caster.mapWidthTiles);
        const std::int32_t dy = wrapDelta(caster.waypointCell.y, caster.casterCell.y, caster.mapHeightTiles);
        const std::int32_t dz = caster.waypointCell.z - caster.casterCell.z;
        // Exact 0x004eaca0 octagonal/3D tile distance metric:
        const std::int32_t ax = std::abs(dx);
        const std::int32_t ay = std::abs(dy);
        const std::int32_t az = std::abs(dz);
        const std::int32_t xyDist = std::max(ax, ay) + std::min(ax, ay) / 2;
        const std::int32_t dist = std::max(xyDist, az) + std::min(xyDist, az) / 2;
        if (dist > 0) {
            // Exact 0x004e2cac..0x004e2d53: scale = (moveSpeed * 4.0) / (dist * 72.0).
            const float scale =
                static_cast<float>(static_cast<double>(caster.moveSpeed * 4u) /
                                   static_cast<double>(dist * 72));
            out.vx += static_cast<float>(dx) * scale;
            out.vy += static_cast<float>(dy) * scale;
            out.vz += static_cast<float>(dz) * scale;
            out.appliedCasterLead = true;
        }
    }
    return out;
}

} // namespace mnm::game
