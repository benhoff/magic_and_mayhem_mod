#include "pe32_ballistic_solver.hpp"
#include "pe32_los_raycast.hpp"
#include "pe32_los_projectile_internal.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <vector>

namespace mnm::game {

using los_detail::pe32BlastWrapCoord;
using los_detail::wrapPositive;

// ---------------------------------------------------------------------------
// 5. Linear & Parabolic Ballistic Projectiles (0x004883f0..0x004891f4, 0x004e1db0)
// ---------------------------------------------------------------------------

namespace {

inline std::int64_t absI64(std::int64_t v) noexcept {
    return v < 0 ? -v : v;
}

inline std::int32_t ftolSafeI32(double v) noexcept {
    if (!std::isfinite(v))
        return 0;
    constexpr double kMin = static_cast<double>(std::numeric_limits<std::int32_t>::min());
    constexpr double kMax = static_cast<double>(std::numeric_limits<std::int32_t>::max());
    if (v < kMin || v > kMax)
        return 0;
    return static_cast<std::int32_t>(v);
}

inline std::int32_t wrapI64Positive(std::int64_t v, std::int32_t span) noexcept {
    if (span <= 0)
        return 0;
    const std::int64_t s = span;
    std::int64_t r = v % s;
    if (r < 0)
        r += s;
    return static_cast<std::int32_t>(r);
}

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
    const std::int64_t dx = absI64(pe32TorusSignedDelta(
        lead.nextWaypoint.x, lead.casterTile.x, lead.mapWidthTiles));
    const std::int64_t dy = absI64(pe32TorusSignedDelta(
        lead.nextWaypoint.y, lead.casterTile.y, lead.mapHeightTiles));
    const std::int64_t dz = absI64(static_cast<std::int64_t>(lead.nextWaypoint.z) -
                                   static_cast<std::int64_t>(lead.casterTile.z));
    std::array<std::int64_t, 3> sorted{{dx * 2, dy * 2, dz}};
    std::sort(sorted.begin(), sorted.end());
    const std::int64_t dist = 2 * sorted[2] + sorted[1] + sorted[0];
    if (dist <= 0)
        return false;
    // Exact 0x004e32a8 / 0x004e331d..0x004e3338:
    // scale = float(motionSpeed << 2) / float((dist * 9) << 3) = (motionSpeed * 4) / (dist * 72).
    const float scale = static_cast<float>(
        (static_cast<double>(lead.motionSpeed) * 4.0) / (static_cast<double>(dist) * 72.0));
    vx += scale * static_cast<float>(static_cast<std::int64_t>(lead.nextWaypoint.x) -
                                     static_cast<std::int64_t>(lead.casterTile.x));
    vy += scale * static_cast<float>(static_cast<std::int64_t>(lead.nextWaypoint.y) -
                                     static_cast<std::int64_t>(lead.casterTile.y));
    vz += scale * static_cast<float>(static_cast<std::int64_t>(lead.nextWaypoint.z) -
                                     static_cast<std::int64_t>(lead.casterTile.z));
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
    const Pe32BallisticCreatureProbe& isCreatureBlocking,
    const Pe32CoarseTerrainHeightProbe& coarseTerrainHeight) {
    Pe32BallisticLaunchSolution out{};
    if (speed <= 0 || mapWidthTiles <= 0 || mapHeightTiles <= 0 || mapDepthTiles <= 0 ||
        !std::isfinite(gravity) || gravity <= 0.0f) {
        return out;
    }
    if (static_cast<std::int64_t>(mapWidthTiles) * 32 > std::numeric_limits<std::int32_t>::max() ||
        static_cast<std::int64_t>(mapHeightTiles) * 32 > std::numeric_limits<std::int32_t>::max() ||
        static_cast<std::int64_t>(mapDepthTiles) * 16 > std::numeric_limits<std::int32_t>::max()) {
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
    const std::int64_t speedSq = static_cast<std::int64_t>(speed) * static_cast<std::int64_t>(speed);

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
            // Exact Chaos.exe 0x004e2ee0..0x004e31c9: iterate full Z cells from
            // (zMin >> 4) through (zMax >> 4) checking all 4 voxel slices (0..3)
            // without exempting the target Z cell.
            const std::int32_t zCellLo = std::max<std::int32_t>(0, zMin >> 4);
            const std::int32_t zCellHi = std::min<std::int32_t>(mapDepthTiles - 1, zMax >> 4);
            for (std::int32_t cz = zCellLo; cz <= zCellHi && !blocked; ++cz) {
                for (std::int32_t vz = 0; vz < 4; ++vz) {
                    if (isVoxelBlocked(cx, cy, cz, vx, vy, vz)) {
                        blocked = true;
                        break;
                    }
                }
            }
        }
        const double reqV2D =
            static_cast<double>(tz - sz) * static_cast<double>(gravity) * 2.0;
        out.clear = !blocked && std::isfinite(reqV2D) && (std::trunc(reqV2D) < static_cast<double>(speedSq));
        // Exact Chaos.exe 0x004e321f..0x004e3235: vertical throw (dx==0 && dy==0)
        // always launches upward with vx = 0, vy = 0, vz = float(speed).
        out.vz = static_cast<float>(speed);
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

    if (isVoxelBlocked || isCreatureBlocking || coarseTerrainHeight) {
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
                if (sameTargetCell || (!isVoxelBlocked && !coarseTerrainHeight))
                    continue;
                if (fineCheck) {
                    if (!isVoxelBlocked)
                        continue;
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
                } else if (coarseTerrainHeight) {
                    // Exact Chaos.exe 0x004e289f..0x004e2996:
                    // coarse check pushes TerrainDef[kind].classification_94 directly
                    // as the height argument to 0x004e33a0 (not hardcoded 16).
                    const std::int32_t hPx = coarseTerrainHeight(cx, cy, zCell);
                    if (hPx >= 0) {
                        markArcBlocked4e33a0(arcBlocked, maxZPx, zPx, hPx, sz, tz, d0, d1, dInt);
                    }
                } else if (isVoxelBlocked && isVoxelBlocked(cx, cy, zCell, vx, vy, 0)) {
                    markArcBlocked4e33a0(arcBlocked, maxZPx, zPx, 16, sz, tz, d0, d1, dInt);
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
    std::int64_t bestBlockedVsq = -1;
    bool foundClear = false;

    for (std::int32_t h = 0; h < maxZPx; ++h) {
        const double dh = static_cast<double>(h);
        const double curv = static_cast<double>(sp50) * dh + static_cast<double>(sp64);
        if (!std::isfinite(curv) || curv <= 0.0)
            continue;
        const double num =
            (static_cast<double>(sp4c) * dh + static_cast<double>(sp48)) * dh +
            static_cast<double>(sp44);
        const double vSqF = num / curv;
        if (speedSq <= 0 || !std::isfinite(vSqF) || vSqF <= -1.0 ||
            vSqF >= static_cast<double>(speedSq) ||
            vSqF >= static_cast<double>(std::numeric_limits<std::int64_t>::max())) {
            continue;
        }
        const std::int64_t vSq = static_cast<std::int64_t>(vSqF);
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
        // Exact Chaos.exe 0x004e2c3c (fsqrt without >= 0 clamp):
        // When initial slope is ~0 (e.g. sz=128, tz=120, h=126), float32 rounding of
        // sp4c/sp48/sp44 leaves vzSq slightly negative (~-6e-4), so x87 fsqrt yields NaN.
        // In 0x00489080 -> 0x0059bee0 (MSVC6 _ftol), fistp qword(NaN) returns low-32-bit 0,
        // driving the ballistic orb straight down to z=0 on flightTick=1.
        out.vz = (vzSq < 0.0)
                     ? std::numeric_limits<float>::quiet_NaN()
                     : static_cast<float>(vzSign * std::sqrt(vzSq));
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
    const double nxD = static_cast<double>(originSub.x) + static_cast<double>(vx) * t;
    const double nyD = static_cast<double>(originSub.y) + static_cast<double>(vy) * t;
    const double nzD = static_cast<double>(originSub.z) + static_cast<double>(vz) * t -
                       0.5 * static_cast<double>(gravity) * t * t;
    // Exact Chaos.exe 0x004890db -> 0x0059bee0 (MSVC6 _ftol: fistp qword -> eax = low 32 bits):
    // _ftol(NaN) returns 0 (low 32 bits of 0x8000000000000000) without UB.
    const std::int32_t nx = ftolSafeI32(nxD);
    const std::int32_t ny = ftolSafeI32(nyD);
    const std::int32_t nz = ftolSafeI32(nzD);

    const std::int64_t maxZSub = mapDepthTiles > 0 ? static_cast<std::int64_t>(mapDepthTiles) * 16 : 0;
    const bool outZ = (nz < 0) || (static_cast<std::int64_t>(nz) >= maxZSub);
    const double vzT = static_cast<double>(vz) - static_cast<double>(gravity) * t;
    const double horiz = std::sqrt(static_cast<double>(vx) * vx + static_cast<double>(vy) * vy);
    const double pitch = std::atan2(vzT, horiz);
    const double scaledPitch = pitch * static_cast<double>(pitchScale) + 0.5;
    std::int32_t pitchFrame = 2;
    if (std::isfinite(scaledPitch)) {
        const double idxD = 2.0 - std::floor(scaledPitch);
        pitchFrame = static_cast<std::int32_t>(std::clamp(idxD, 0.0, 4.0));
    }
    return {{nx, ny, nz}, pitchFrame, outZ};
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
    if (static_cast<std::int64_t>(input.mapWidthTiles) * 32 > std::numeric_limits<std::int32_t>::max() ||
        static_cast<std::int64_t>(input.mapHeightTiles) * 32 > std::numeric_limits<std::int32_t>::max() ||
        static_cast<std::int64_t>(input.mapDepthTiles) * 16 > std::numeric_limits<std::int32_t>::max()) {
        return false;
    }
    const std::int32_t spanX = input.mapWidthTiles * 32;
    const std::int32_t spanY = input.mapHeightTiles * 32;
    const std::int32_t spanZ = input.mapDepthTiles * 16;
    const std::int64_t muzzleZ64 = static_cast<std::int64_t>(input.shooterFinePos.z) +
                                   static_cast<std::int64_t>(input.shooterAimZ) +
                                   static_cast<std::int64_t>(input.muzzleOffset.z);
    if (muzzleZ64 < 0 || muzzleZ64 >= spanZ || input.targetFinePos.z < 0 || input.targetFinePos.z >= spanZ) {
        return false;
    }
    const Pe32IntVec3 muzzle{
        wrapI64Positive(static_cast<std::int64_t>(input.shooterFinePos.x) +
                            static_cast<std::int64_t>(input.shooterAimXY) +
                            static_cast<std::int64_t>(input.muzzleOffset.x),
                        spanX),
        wrapI64Positive(static_cast<std::int64_t>(input.shooterFinePos.y) +
                            static_cast<std::int64_t>(input.shooterAimXY) +
                            static_cast<std::int64_t>(input.muzzleOffset.y),
                        spanY),
        static_cast<std::int32_t>(muzzleZ64),
    };
    const Pe32IntVec3 target{
        pe32BlastWrapCoord(input.targetFinePos.x, spanX),
        pe32BlastWrapCoord(input.targetFinePos.y, spanY),
        input.targetFinePos.z,
    };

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
        auto wrapDelta = [](std::int32_t to, std::int32_t from, std::int32_t span) -> std::int64_t {
            std::int64_t d = static_cast<std::int64_t>(to) - static_cast<std::int64_t>(from);
            if (span > 0) {
                const std::int64_t s = span;
                const std::int64_t half = s / 2;
                if (d > half)
                    d -= s;
                else if (d < -half)
                    d += s;
            }
            return d;
        };
        const std::int64_t dx = wrapDelta(caster.waypointCell.x, caster.casterCell.x, caster.mapWidthTiles);
        const std::int64_t dy = wrapDelta(caster.waypointCell.y, caster.casterCell.y, caster.mapHeightTiles);
        const std::int64_t dz = static_cast<std::int64_t>(caster.waypointCell.z) -
                                static_cast<std::int64_t>(caster.casterCell.z);
        // Exact 0x004eaca0 octagonal/3D tile distance metric:
        const std::int64_t ax = absI64(dx);
        const std::int64_t ay = absI64(dy);
        const std::int64_t az = absI64(dz);
        const std::int64_t xyDist = std::max(ax, ay) + std::min(ax, ay) / 2;
        const std::int64_t dist = std::max(xyDist, az) + std::min(xyDist, az) / 2;
        if (dist > 0) {
            // Exact 0x004e2cac..0x004e2d53: scale = (moveSpeed * 4.0) / (dist * 72.0).
            const float scale =
                static_cast<float>((static_cast<double>(caster.moveSpeed) * 4.0) /
                                   (static_cast<double>(dist) * 72.0));
            out.vx += static_cast<float>(dx) * scale;
            out.vy += static_cast<float>(dy) * scale;
            out.vz += static_cast<float>(dz) * scale;
            out.appliedCasterLead = true;
        }
    }
    return out;
}

} // namespace mnm::game
