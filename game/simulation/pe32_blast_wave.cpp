#include "pe32_blast_wave.hpp"
#include "pe32_kinematics_pushback.hpp"
#include "pe32_los_projectile_internal.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <vector>

namespace mnm::game {

using los_detail::pe32BlastWrapCoord;

// ===========================================================================
// 10. PE32 3D Terrain-Attenuated Blast/Spell Wave Propagation
//     (0x0049F6E0, 0x0049F7E0, 0x0049FF00, 0x0049FFA0, 0x004A08F0, 0x004A0BD0)
// ===========================================================================
namespace {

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
    constexpr std::int64_t kMin = std::numeric_limits<std::int32_t>::min();
    constexpr std::int64_t kMax = std::numeric_limits<std::int32_t>::max();
    auto clampI32 = [](std::int64_t v) noexcept -> std::int32_t {
        if (v < kMin)
            return static_cast<std::int32_t>(kMin);
        if (v > kMax)
            return static_cast<std::int32_t>(kMax);
        return static_cast<std::int32_t>(v);
    };

    std::int64_t pct = 0;
    if (axis == 0) {
        if (atten.attenY != 0)
            pct = static_cast<std::int64_t>(atten.attenY) + static_cast<std::int64_t>(atten.attenX);
    } else if (axis == 1) {
        if (atten.attenX != 0)
            pct = static_cast<std::int64_t>(atten.attenX) + static_cast<std::int64_t>(atten.attenY);
    } else if (axis == 2) {
        pct = atten.attenZ;
    }

    const std::int64_t p64 = power;
    std::int64_t remaining = p64;
    if (pct != 0) {
        if (pct >= 100) {
            remaining = 0;
        } else if (pct < -100) {
            remaining = p64 - (p64 * -100) / 100;
        } else {
            remaining = p64 - (p64 * pct) / 100;
        }
    }

    if (!ignoreResistance && blastResistance != kPe32BlastIndestructibleResistance) {
        const std::int64_t absorbed = p64 - remaining;
        if (absorbed < 0 || static_cast<std::uint64_t>(absorbed) > static_cast<std::uint64_t>(blastResistance))
            remaining = p64 - static_cast<std::int64_t>(blastResistance);
    }
    return clampI32(remaining);
}

template <class LocalQueryFn>
std::int32_t pe32BlastAttenuateDiagonalXYImpl(std::int32_t fromLocalX,
                                              std::int32_t fromLocalY,
                                              std::int32_t toLocalX,
                                              std::int32_t toLocalY,
                                              std::int32_t localZ,
                                              std::int32_t power,
                                              bool ignoreResistance,
                                              LocalQueryFn& queryLocal) {
    // Exact 0x0049FFA0..0x004A02C5: split power/2 across (Y->X) and (X->Y) sub-paths.
    const std::int32_t half = power / 2;
    const auto& fromCell = queryLocal(fromLocalX, fromLocalY, localZ);

    // Branch A: Y through (fromX, fromY, z), then X through (fromX, toY, z).
    const std::int32_t pA1 = pe32BlastAttenuateAxis(
        0, half, fromCell.atten, fromCell.blastResistance, ignoreResistance);
    if (pA1 == 0)
        return 0;
    const auto& cellFromXToY = queryLocal(fromLocalX, toLocalY, localZ);
    const std::int32_t pA = pe32BlastAttenuateAxis(
        1, pA1, cellFromXToY.atten, cellFromXToY.blastResistance, ignoreResistance);

    // Branch B: X through (fromX, fromY, z), then Y through (toX, fromY, z).
    const std::int32_t pB1 = pe32BlastAttenuateAxis(
        1, half, fromCell.atten, fromCell.blastResistance, ignoreResistance);
    if (pB1 == 0)
        return 0;
    const auto& cellToXFromY = queryLocal(toLocalX, fromLocalY, localZ);
    const std::int32_t pB = pe32BlastAttenuateAxis(
        0, pB1, cellToXFromY.atten, cellToXFromY.blastResistance, ignoreResistance);

    return pA + pB;
}

template <class LocalQueryFn>
std::int32_t pe32BlastWaveStepImpl(Pe32IntVec3 fromLocal,
                                   Pe32IntVec3 toLocal,
                                   std::int32_t inPower,
                                   std::int32_t falloffPerTile,
                                   bool ignoreResistance,
                                   LocalQueryFn& queryLocal) {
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
    std::int64_t drop = (static_cast<std::int64_t>(falloffPerTile) * static_cast<std::int64_t>(stepCost)) / 4;
    if (drop == 0 && falloffPerTile > 0)
        drop = 1;
    const std::int64_t power64 = static_cast<std::int64_t>(inPower) - drop;
    if (power64 <= 0)
        return 0;
    std::int32_t power =
        power64 > std::numeric_limits<std::int32_t>::max()
            ? std::numeric_limits<std::int32_t>::max()
            : static_cast<std::int32_t>(power64);

    // Exact 0x0049F872..0x0049F88B origin cell bypass.
    if (fromLocal.x == kPe32BlastGridCenter &&
        fromLocal.y == kPe32BlastGridCenter &&
        fromLocal.z == kPe32BlastGridCenter) {
        return power;
    }

    const auto& fromCell = queryLocal(fromLocal.x, fromLocal.y, fromLocal.z);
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
        const auto& cellToXYFromZ = queryLocal(toLocal.x, toLocal.y, fromLocal.z);
        const std::int32_t p1 = pe32BlastAttenuateAxis(
            2, p1a, cellToXYFromZ.atten, cellToXYFromZ.blastResistance, ignoreResistance);

        // Path 2: Z through fromCell, then horizontal through (fromX, fromY, toZ).
        const std::int32_t p2a = pe32BlastAttenuateAxis(
            2, half, fromCell.atten, fromCell.blastResistance, ignoreResistance);
        if (p2a == 0) {
            power = 0;
            break;
        }
        const auto& cellFromXYToZ = queryLocal(fromLocal.x, fromLocal.y, toLocal.z);
        const std::int32_t p2 = pe32BlastAttenuateAxis(
            horizAxis, p2a, cellFromXYToZ.atten, cellFromXYToZ.blastResistance, ignoreResistance);
        power = p1 + p2;
        break;
    }
    case 6: // XY diagonal
        power = pe32BlastAttenuateDiagonalXYImpl(
            fromLocal.x, fromLocal.y, toLocal.x, toLocal.y, fromLocal.z, power,
            ignoreResistance, queryLocal);
        break;
    case 7: { // XYZ 3D diagonal
        const std::int32_t half = power / 2;
        const std::int32_t d1 = pe32BlastAttenuateDiagonalXYImpl(
            fromLocal.x, fromLocal.y, toLocal.x, toLocal.y, fromLocal.z, half,
            ignoreResistance, queryLocal);
        if (d1 == 0) {
            power = 0;
            break;
        }
        const auto& cellToXYFromZ = queryLocal(toLocal.x, toLocal.y, fromLocal.z);
        const std::int32_t p1 = pe32BlastAttenuateAxis(
            2, d1, cellToXYFromZ.atten, cellToXYFromZ.blastResistance, ignoreResistance);

        const std::int32_t z2 = pe32BlastAttenuateAxis(
            2, half, fromCell.atten, fromCell.blastResistance, ignoreResistance);
        if (z2 == 0) {
            power = 0;
            break;
        }
        const std::int32_t p2 = pe32BlastAttenuateDiagonalXYImpl(
            fromLocal.x, fromLocal.y, toLocal.x, toLocal.y, toLocal.z, z2,
            ignoreResistance, queryLocal);
        power = p1 + p2;
        break;
    }
    default:
        break;
    }

    return power < 0 ? 0 : power;
}

template <class RawQueryFn>
Pe32BlastWaveGrid pe32PropagateBlastWaveCore(Pe32IntVec3 blastCenter,
                                             std::int32_t initialPower,
                                             std::int32_t falloffPerTile,
                                             bool ignoreResistance,
                                             std::int32_t mapWidthTiles,
                                             std::int32_t mapHeightTiles,
                                             std::int32_t mapDepthTiles,
                                             RawQueryFn&& rawQuery) {
    Pe32BlastWaveGrid grid;
    grid.center = blastCenter;
    if (initialPower <= 0 || mapWidthTiles <= 0 || mapHeightTiles <= 0 || mapDepthTiles <= 0)
        return grid;

    // Exact 0x0049F706..0x0049F743 center seed + vertical map Z bounds.
    grid.power[Pe32BlastWaveGrid::index(kPe32BlastGridCenter,
                                        kPe32BlastGridCenter,
                                        kPe32BlastGridCenter)] = initialPower;
    const std::int64_t rawMinZ =
        (static_cast<std::int64_t>(blastCenter.z) - kPe32BlastGridCenter < 0)
            ? (static_cast<std::int64_t>(kPe32BlastGridCenter) - static_cast<std::int64_t>(blastCenter.z))
            : 0;
    const std::int64_t rawMaxZ =
        (static_cast<std::int64_t>(blastCenter.z) + 10 > static_cast<std::int64_t>(mapDepthTiles))
            ? (static_cast<std::int64_t>(mapDepthTiles) - static_cast<std::int64_t>(blastCenter.z) + kPe32BlastGridCenter)
            : kPe32BlastGridDim;
    const std::int32_t minLocalZ = static_cast<std::int32_t>(std::clamp<std::int64_t>(rawMinZ, 0, kPe32BlastGridDim));
    const std::int32_t maxLocalZ = static_cast<std::int32_t>(std::clamp<std::int64_t>(rawMaxZ, 0, kPe32BlastGridDim));

    std::array<std::int32_t, kPe32BlastGridDim> wrappedX{};
    std::array<std::int32_t, kPe32BlastGridDim> wrappedY{};
    for (std::int32_t i = 0; i < kPe32BlastGridDim; ++i) {
        wrappedX[static_cast<std::size_t>(i)] =
            pe32BlastWrapCoord(blastCenter.x + i - kPe32BlastGridCenter, mapWidthTiles);
        wrappedY[static_cast<std::size_t>(i)] =
            pe32BlastWrapCoord(blastCenter.y + i - kPe32BlastGridCenter, mapHeightTiles);
    }

    // Stack-allocated lazy 19x19x19 local cell cache: each reachable cell is
    // queried at most once instead of 4-6x across diagonal/3D neighbor steps.
    std::array<Pe32BlastCellInfo, kPe32BlastGridCells> cellCache{};
    std::array<std::uint8_t, kPe32BlastGridCells> cellValid{};
    const auto queryLocal = [&](std::int32_t lx, std::int32_t ly, std::int32_t lz) -> const Pe32BlastCellInfo& {
        const std::size_t cidx = Pe32BlastWaveGrid::index(lx, ly, lz);
        if (!cellValid[cidx]) {
            cellValid[cidx] = 1u;
            const std::int32_t wz = blastCenter.z + lz - kPe32BlastGridCenter;
            if (wz >= 0 && wz < mapDepthTiles) {
                cellCache[cidx] = rawQuery(
                    wrappedX[static_cast<std::size_t>(lx)],
                    wrappedY[static_cast<std::size_t>(ly)],
                    wz);
            } else {
                cellCache[cidx] = Pe32BlastCellInfo{};
            }
        }
        return cellCache[cidx];
    };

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
        const std::int32_t nextPower = pe32BlastWaveStepImpl(
            {e.px, e.py, e.pz}, {e.gx, e.gy, e.gz}, prevPower,
            falloffPerTile, ignoreResistance, queryLocal);
        if (nextPower > 0)
            grid.power[Pe32BlastWaveGrid::index(e.gx, e.gy, e.gz)] = nextPower;
    }
    return grid;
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
    auto queryLocal = [&](std::int32_t lx, std::int32_t ly, std::int32_t lz) -> Pe32BlastCellInfo {
        return pe32BlastQueryLocal(lx, ly, lz, blastCenter, mapWidthTiles, mapHeightTiles, mapDepthTiles, queryCell);
    };
    return pe32BlastWaveStepImpl(fromLocal, toLocal, inPower, falloffPerTile, ignoreResistance, queryLocal);
}

Pe32BlastWaveGrid pe32PropagateBlastWave(Pe32IntVec3 blastCenter,
                                         std::int32_t initialPower,
                                         std::int32_t falloffPerTile,
                                         bool ignoreResistance,
                                         std::int32_t mapWidthTiles,
                                         std::int32_t mapHeightTiles,
                                         std::int32_t mapDepthTiles,
                                         const Pe32BlastCellQuery& queryCell) {
    return pe32PropagateBlastWaveCore(
        blastCenter, initialPower, falloffPerTile, ignoreResistance,
        mapWidthTiles, mapHeightTiles, mapDepthTiles,
        [&](std::int32_t wx, std::int32_t wy, std::int32_t wz) -> Pe32BlastCellInfo {
            if (!queryCell)
                return Pe32BlastCellInfo{};
            return queryCell(wx, wy, wz);
        });
}

Pe32BlastWaveGrid pe32PropagateBlastWaveDirect(Pe32IntVec3 blastCenter,
                                               std::int32_t initialPower,
                                               std::int32_t falloffPerTile,
                                               bool ignoreResistance,
                                               std::int32_t mapWidthTiles,
                                               std::int32_t mapHeightTiles,
                                               std::int32_t mapDepthTiles,
                                               const Pe32BlastDirectGridView& view) {
    const auto* base = static_cast<const std::uint8_t*>(view.cellsData);
    const std::size_t mapW = static_cast<std::size_t>(std::max<std::int32_t>(0, mapWidthTiles));
    const std::size_t mapH = static_cast<std::size_t>(std::max<std::int32_t>(0, mapHeightTiles));
    return pe32PropagateBlastWaveCore(
        blastCenter, initialPower, falloffPerTile, ignoreResistance,
        mapWidthTiles, mapHeightTiles, mapDepthTiles,
        [&](std::int32_t wx, std::int32_t wy, std::int32_t wz) -> Pe32BlastCellInfo {
            Pe32BlastCellInfo info;
            if (!base || wx < 0 || wx >= mapWidthTiles || wy < 0 || wy >= mapHeightTiles ||
                wz < 0 || wz >= mapDepthTiles)
                return info;
            const std::size_t idx =
                (static_cast<std::size_t>(wz) * mapH + static_cast<std::size_t>(wy)) * mapW +
                static_cast<std::size_t>(wx);
            if (idx >= view.cellCount)
                return info;
            const std::uint8_t* cellPtr = base + idx * view.cellStride;
            std::uint16_t kind = 0u;
            std::uint16_t flags = 0u;
            std::memcpy(&kind, cellPtr + view.kindOffset, sizeof(kind));
            std::memcpy(&flags, cellPtr + view.flagsOffset, sizeof(flags));
            info.blockedFlag0x40 = (flags & 0x4000u) != 0u;
            if (kind < view.terrainCount) {
                info.atten = view.atten[kind];
                info.blastResistance = view.rec[kind].blastResistance;
                info.destroyedTileId = view.rec[kind].destroyedMorphKind;
            }
            return info;
        });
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

    // Branch B (0x004EB0C4..0x004EB46B): Totem-pillar collapse (0x004EB0CD..0x004EB203,
    // AFTER blastResistance 0x004EB070 and chainGroup 0x004EB098 checks), then
    // single-cell destructible morph with cascading residual-power destruction.
    if (cell.kind >= 0x14du && cell.kind <= 0x16eu &&
        effectCallbacks && effectCallbacks->collapseTotemColumn &&
        effectCallbacks->collapseTotemColumn(wx, wy, wz)) {
        return edits;
    }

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

} // namespace mnm::game
