#include "pe32_los_projectile.hpp"
#include "pe32_los_projectile_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <vector>

namespace mnm::game {

using los_detail::wrapPositive;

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
// 5a. Linear & Vertical-Drop Projectiles (0x004883f0..0x00489050)
// ---------------------------------------------------------------------------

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

} // namespace mnm::game
