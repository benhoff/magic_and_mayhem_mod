#include "pe32_terrain_placement_intel.hpp"
#include "pe32_los_projectile_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <queue>
#include <unordered_set>
#include <vector>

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

inline std::int32_t wrapI64(std::int64_t v, std::int32_t span) noexcept {
    if (span <= 0)
        return 0;
    const std::int64_t s = span;
    std::int64_t r = v % s;
    if (r < 0)
        r += s;
    return static_cast<std::int32_t>(r);
}

} // namespace

using los_detail::pe32BlastWrapCoord;
using los_detail::wrapPositive;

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
    if (mapWidthTiles <= 0 || mapHeightTiles <= 0 || mapDepthTiles <= 0 || idx < 0) {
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
            const std::int32_t cx = wrapI64(static_cast<std::int64_t>(anchor.x) + dx, mapWidthTiles);
            const std::int32_t cy = wrapI64(static_cast<std::int64_t>(anchor.y) + dy, mapHeightTiles);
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
            } else if (static_cast<std::int64_t>(cz) + 1 < static_cast<std::int64_t>(mapDepthTiles)) {
                // Exact 0x00517CBA..0x00517D5E: z not legal -> try z+1 (< mapDepth).
                const Pe32IntVec3 upper{cx, cy, static_cast<std::int32_t>(static_cast<std::int64_t>(cz) + 1)};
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
        std::int64_t chance64 =
            (static_cast<std::int64_t>(input.startZ) - static_cast<std::int64_t>(input.landZ)) * 10;
        if (input.softGround)
            chance64 /= 2;
        chance = clampI32(chance64);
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
    const std::int64_t dmg64 = static_cast<std::int64_t>(roll) + static_cast<std::int64_t>(hthAgainstGooeyBlob);
    out.damage = clampI32(dmg64);
    const std::int64_t after64 = static_cast<std::int64_t>(blobHp) - static_cast<std::int64_t>(out.damage);
    // Exact 0x0050ED57..0x0050ED75: if after < 11 (<= 10), subtract extra 10 and
    // latch actor+0x688 = 1 (destroyed); else invoke 0x0049A560 hit animation.
    if (after64 < 11) {
        out.newHp = clampI32(after64 - 10);
        out.destroyed = true;
        out.playHitAnimation = false;
    } else {
        out.newHp = clampI32(after64);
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
        return wrapPositive(v, span);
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
        return wrapPositive(v, span);
    };

    auto& chosen = slots[idx];
    chosen.used = true;
    out.allocated = true;
    out.slotIndex = idx;
    out.x = wrapCoord(chosen.x, mapWidthTiles);
    out.y = wrapCoord(chosen.y, mapHeightTiles);
    out.z = clampI32(static_cast<std::int64_t>(chosen.z) + (popBlockClassIs16 ? 1 : 0));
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

                const std::int64_t nx64 = static_cast<std::int64_t>(in.anchor.x) + ox;
                const std::int64_t ny64 = static_cast<std::int64_t>(in.anchor.y) + oy;
                std::int32_t nx = 0;
                std::int32_t ny = 0;
                if (in.wrapToroidal) {
                    nx = wrapI64(nx64, in.mapWidthTiles);
                    ny = wrapI64(ny64, in.mapHeightTiles);
                } else if (nx64 < 0 || nx64 >= in.mapWidthTiles ||
                           ny64 < 0 || ny64 >= in.mapHeightTiles) {
                    continue;
                } else {
                    nx = static_cast<std::int32_t>(nx64);
                    ny = static_cast<std::int32_t>(ny64);
                }

                // G03 (0x004f5503): vertical probe dz = 0..3 (z + dz < depth, then z - dz >= 0).
                bool foundZ = false;
                std::int32_t candZ = in.anchor.z;
                for (std::int32_t dz = 0; dz <= 3; ++dz) {
                    const std::int64_t upZ64 = static_cast<std::int64_t>(in.anchor.z) + dz;
                    if (upZ64 >= 0 && upZ64 < in.mapDepthTiles &&
                        isLegalCell({nx, ny, static_cast<std::int32_t>(upZ64)}) &&
                        !isBlockedCell({nx, ny, static_cast<std::int32_t>(upZ64)})) {
                        candZ = static_cast<std::int32_t>(upZ64);
                        foundZ = true;
                        break;
                    }
                    if (dz > 0) {
                        const std::int64_t dnZ64 = static_cast<std::int64_t>(in.anchor.z) - dz;
                        if (dnZ64 >= 0 && dnZ64 < in.mapDepthTiles &&
                            isLegalCell({nx, ny, static_cast<std::int32_t>(dnZ64)}) &&
                            !isBlockedCell({nx, ny, static_cast<std::int32_t>(dnZ64)})) {
                            candZ = static_cast<std::int32_t>(dnZ64);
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

} // namespace mnm::game
