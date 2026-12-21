#include "pe32_los_projectile.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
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
    const std::int64_t dxSub = static_cast<std::int64_t>(pe32TorusSignedDelta(a.x, b.x, mapWidthTiles)) << 5;
    const std::int64_t dySub = static_cast<std::int64_t>(pe32TorusSignedDelta(a.y, b.y, mapHeightTiles)) << 5;
    const std::int64_t dzSub = static_cast<std::int64_t>(a.z - b.z) << 4;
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
    const std::int64_t dx = pe32TorusSignedDelta(subA.x, subB.x, mapWidthTiles << 5);
    const std::int64_t dy = pe32TorusSignedDelta(subA.y, subB.y, mapHeightTiles << 5);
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

Pe32BallisticLaunchSolution pe32SolveBallisticThrowVelocity(
    Pe32IntVec3 startSub,
    Pe32IntVec3 targetSub,
    std::int32_t speed,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles,
    std::int32_t mapDepthTiles,
    const Pe32VoxelSolidProbe& isVoxelBlocked,
    bool fineCheck,
    float gravity) {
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

    // Exact 0x004e2e70 vertical-only throw when start and target share XY.
    if (dx == 0 && dy == 0) {
        bool blocked = false;
        if (isVoxelBlocked) {
            const std::int32_t zMin = std::min(sz, tz);
            const std::int32_t zMax = std::max(sz, tz);
            const std::int32_t cx = sx >> 5;
            const std::int32_t cy = sy >> 5;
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

    if (isVoxelBlocked) {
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
                const bool sameTargetCell =
                    ((cellGx ^ tx) & ~31) == 0 &&
                    ((cellGy ^ ty) & ~31) == 0 &&
                    ((zPx ^ tz) & ~15) == 0;
                if (sameTargetCell)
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
        const std::int32_t vSq = static_cast<std::int32_t>(num / curv);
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
        return out;
    }

    // Exact 0x004e2e1c..0x004e2e60 fallback: 45-degree max-range launch.
    const double v45 = std::sqrt(static_cast<double>(speedSq / 2));
    out.clear = false;
    out.vx = static_cast<float>((static_cast<double>(dx) * v45) / fD);
    out.vy = static_cast<float>((static_cast<double>(dy) * v45) / fD);
    out.vz = static_cast<float>(v45);
    out.apexHeight = -1;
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
    std::size_t targetCount) {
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

        if (isVoxelBlocked && isVoxelBlocked(tx, ty, tz, vx, vy, vz))
            return {Pe32ProjectileOutcome::HitTerrain, {x, y, z}, -1, dist};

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

} // namespace mnm::game
