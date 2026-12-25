#include "pe32_ai_tactical.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <utility>

namespace mnm::game {

// ===========================================================================
// 5. PE32 Task Kind 7 Cautious Attack Execution (0x00433CD0..0x0043435F)
// ===========================================================================
namespace {

std::int32_t pe32DistSq3(std::int32_t ax, std::int32_t ay, std::int32_t az,
                         std::int32_t bx, std::int32_t by, std::int32_t bz) noexcept {
    const std::int64_t dx = static_cast<std::int64_t>(ax) - bx;
    const std::int64_t dy = static_cast<std::int64_t>(ay) - by;
    const std::int64_t dz = static_cast<std::int64_t>(az) - bz;
    const std::int64_t d2 = dx * dx + dy * dy + dz * dz;
    if (d2 > std::numeric_limits<std::int32_t>::max())
        return std::numeric_limits<std::int32_t>::max();
    return static_cast<std::int32_t>(d2);
}

std::int32_t pe32FloorSqrt(std::int32_t v) noexcept {
    if (v <= 0)
        return 0;
    return static_cast<std::int32_t>(std::sqrt(static_cast<double>(v)));
}

// Exact 0x005D85D0 (back-step) and 0x005D8610 (forward) 8-way compass tables.
constexpr std::array<std::pair<std::int32_t, std::int32_t>, 8> kPe32DirBack5D85D0{{
    {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}, {0, -1}, {1, -1}, {1, 0}, {1, 1},
}};
constexpr std::array<std::pair<std::int32_t, std::int32_t>, 8> kPe32DirFwd5D8610{{
    {0, -1}, {1, -1}, {1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}, {-1, -1},
}};

} // namespace

Pe32AiKind7Result pe32AiExecuteKind7CautiousAttack(const Pe32AiKind7Input& input) {
    Pe32AiKind7Result out{};
    if (input.members.empty())
        return out;

    // 0x00433D17..0x00433D9F: abort and stop every member if any member exceeds danger threshold.
    bool anyDanger = false;
    for (const auto& m : input.members) {
        if (m.exceedsDanger) {
            anyDanger = true;
            break;
        }
    }
    if (anyDanger) {
        out.abortedByDanger = true;
        out.continued = false;
        out.actions.reserve(input.members.size());
        for (const auto& m : input.members)
            out.actions.push_back({m.slot, Pe32AiKind7ActionKind::stop, 0u});
        return out;
    }

    // 0x00433D9F..0x00433DCC: abort if owner's wizard is in danger.
    if (input.wizardInDanger) {
        out.abortedByWizardDanger = true;
        out.continued = false;
        return out;
    }

    // 0x00433E01..0x00433F2D: compute 3 distance envelopes across friendly members.
    const std::int32_t memberCountPlus1 = static_cast<std::int32_t>(input.members.size()) + 1;
    std::int32_t minAllSq = std::numeric_limits<std::int32_t>::max();
    std::int32_t maxNonWizSq = 0;
    std::int32_t minMeleeSq = std::numeric_limits<std::int32_t>::max();
    std::int32_t maxMeleeSq = 0;
    for (const auto& m : input.members) {
        const std::int32_t dSq = pe32DistSq3(
            m.x, m.y, m.z, input.targetCenterX, input.targetCenterY, input.targetCenterZ);
        if (dSq < minAllSq)
            minAllSq = dSq;
        if (!m.isWizard && dSq > maxNonWizSq)
            maxNonWizSq = dSq;
        if (m.isMeleeUnit) {
            if (dSq < minMeleeSq)
                minMeleeSq = dSq;
            if (dSq > maxMeleeSq)
                maxMeleeSq = dSq;
        }
    }

    // 0x00433F2D..0x00433FBC: exact integer-sqrt formation cohesion & standoff bands.
    const std::int32_t minAll = pe32FloorSqrt(minAllSq);
    const std::int32_t maxNonWiz = pe32FloorSqrt(maxNonWizSq);
    if (maxNonWiz - minAll > memberCountPlus1) {
        const std::int32_t sum = maxNonWiz + minAll;
        out.cohesionMidSq = (sum * sum) / 4;
    } else {
        out.cohesionMidSq = 0;
    }
    if (maxNonWizSq > 0) {
        const std::int32_t wStand = maxNonWiz + 3;
        out.wizardStandOffSq = wStand * wStand;
    } else {
        out.wizardStandOffSq = 0;
    }
    if (minMeleeSq < std::numeric_limits<std::int32_t>::max()) {
        const std::int32_t minMelee = pe32FloorSqrt(minMeleeSq);
        const std::int32_t maxMelee = pe32FloorSqrt(maxMeleeSq);
        if (maxMelee - minMelee > memberCountPlus1) {
            const std::int32_t sum = maxMelee + minMelee;
            out.meleeHoldSq = (sum * sum) / 4;
        } else {
            out.meleeHoldSq = 0;
        }
    }

    // 0x00433FC4..0x00433FE3: arrived within 3 tiles and no enemies remain -> complete.
    if (minAllSq <= 9 && input.enemies.empty()) {
        out.abortedByArrival = true;
        out.continued = false;
        return out;
    }

    // 0x00433FE8..0x0043434B: coordinated target allocation & formation hold execution.
    std::vector<std::int64_t> assignedThreat(input.enemies.size(), 0);
    out.actions.reserve(input.members.size());
    for (const auto& m : input.members) {
        if (m.dirty)
            continue;
        if (!m.isWizard && m.isBusy)
            continue;

        std::int64_t bestPriority = std::numeric_limits<std::int64_t>::min();
        std::size_t bestEnemyIdx = input.enemies.size();
        for (std::size_t ei = 0; ei < input.enemies.size(); ++ei) {
            const auto& e = input.enemies[ei];
            const std::int64_t hp = std::max<std::int64_t>(1, e.health);
            const std::int64_t hpSq = hp * hp;
            const std::int64_t num =
                static_cast<std::int64_t>(e.combatValue) * 1000 - assignedThreat[ei] * 1000;
            std::int64_t prio = num / hpSq;

            // 0x004340D1..0x004340EC: living attacker vs undead enemy halves priority.
            if (!m.isUndead && e.isUndead)
                prio /= 2;
            // 0x004340EE..0x00434128: enemy wizard x4 (x2 more if attacker has ranged attack).
            if (e.isWizard) {
                prio *= 4;
                if (!m.isBusy && m.hasRangedAttack)
                    prio *= 2;
            }
            // 0x00434128..0x00434184: enemy targeting our units (x4 if our wizard, x2 if ranged).
            if (e.targetOwnedByUs) {
                if (e.targetIsWizard)
                    prio *= 4;
                if (e.targetIsRanged)
                    prio *= 2;
            }

            if (prio > bestPriority) {
                bestPriority = prio;
                bestEnemyIdx = ei;
            }
        }

        const std::int32_t dSq = pe32DistSq3(
            m.x, m.y, m.z, input.targetCenterX, input.targetCenterY, input.targetCenterZ);
        if (bestEnemyIdx < input.enemies.size()) {
            // 0x0043422F..0x0043429F: attack unless melee cohesion or wizard standoff requires hold.
            if (m.isMeleeUnit && dSq < out.meleeHoldSq) {
                out.actions.push_back({m.slot, Pe32AiKind7ActionKind::stop, 0u});
            } else if (m.isWizard && dSq < out.wizardStandOffSq) {
                out.actions.push_back({m.slot, Pe32AiKind7ActionKind::stop, 0u});
            } else {
                assignedThreat[bestEnemyIdx] += std::max<std::int32_t>(0, m.combatValue);
                out.actions.push_back(
                    {m.slot, Pe32AiKind7ActionKind::attack, input.enemies[bestEnemyIdx].slot});
            }
        } else {
            // 0x004342A4..0x0043432F: advance cautiously unless cohesion/wizard standoff holds.
            if (dSq < out.cohesionMidSq) {
                out.actions.push_back({m.slot, Pe32AiKind7ActionKind::stop, 0u});
            } else if (m.isWizard && dSq < out.wizardStandOffSq && dSq > 25) {
                out.actions.push_back({m.slot, Pe32AiKind7ActionKind::stop, 0u});
            } else {
                out.actions.push_back({m.slot, Pe32AiKind7ActionKind::advance, 0u});
            }
        }
    }
    out.continued = true;
    return out;
}

// ===========================================================================
// 6. PE32 Brain1 Tactical Spell-Aiming Helpers (0x00414180, 0x00413940, 0x00412630)
// ===========================================================================
Pe32AiChokepointResult pe32AiFindChokepointAlongPath(
    const std::vector<Pe32AiGridCell>& path,
    Pe32AiGridCell anchor,
    std::int32_t minDistFromAnchor,
    std::int32_t maxSearchWidth,
    const Pe32AiStepPassableFn& stepPassable,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles) {
    Pe32AiChokepointResult out{};
    if (path.size() < 2u || !stepPassable)
        return out;

    const std::int64_t minDistSq =
        static_cast<std::int64_t>(std::max<std::int32_t>(0, minDistFromAnchor)) *
        static_cast<std::int64_t>(std::max<std::int32_t>(0, minDistFromAnchor));
    std::int32_t bestWidth = std::max<std::int32_t>(2, maxSearchWidth);

    auto sgn = [](std::int32_t v) noexcept -> std::int32_t {
        return (v > 0) ? 1 : ((v < 0) ? -1 : 0);
    };
    auto wrapCoord = [](std::int32_t v, std::int32_t span) noexcept -> std::int32_t {
        if (span <= 0)
            return v;
        std::int32_t m = v % span;
        return m < 0 ? (m + span) : m;
    };

    for (std::size_t i = 0; i + 1u < path.size(); ++i) {
        const auto cur = path[i];
        const auto nxt = path[i + 1u];
        const std::int64_t dSq = pe32DistSq3(cur.x, cur.y, cur.z, anchor.x, anchor.y, anchor.z);
        if (dSq < minDistSq)
            break;

        const std::int32_t dx = sgn(nxt.x - cur.x);
        const std::int32_t dy = sgn(nxt.y - cur.y);
        if (dx == 0 && dy == 0)
            continue;

        // Exact 0x00414180 perpendicular corridor cross-section scan:
        // Ray 1 = (-dy, +dx), Ray 2 = (+dy, -dx), probing dz in {+1, 0, -1}
        // with toroidal XY wrap across map seams (0x004145e5 G06).
        std::int32_t width = 1;
        auto walkRay = [&](std::int32_t rx, std::int32_t ry) {
            std::int32_t cx = cur.x;
            std::int32_t cy = cur.y;
            std::int32_t cz = cur.z;
            while (width < bestWidth) {
                const std::int32_t tx = wrapCoord(cx + rx, mapWidthTiles);
                const std::int32_t ty = wrapCoord(cy + ry, mapHeightTiles);
                bool stepped = false;
                for (std::int32_t dz : {1, 0, -1}) {
                    if (stepPassable(cx, cy, cz, tx, ty, cz + dz)) {
                        cx = tx;
                        cy = ty;
                        cz += dz;
                        ++width;
                        stepped = true;
                        break;
                    }
                }
                if (!stepped)
                    break;
            }
        };
        walkRay(-dy, dx);
        walkRay(dy, -dx);

        if (width < bestWidth) {
            out.found = true;
            out.cell = cur;
            out.corridorWidth = width;
            bestWidth = width;
        }
    }
    return out;
}

std::vector<Pe32AiUnitCluster> pe32AiClusterOwnerUnits(
    const std::vector<Pe32AiClusterUnit>& units,
    const Pe32AiPairReachableFn& pairReachable,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles,
    const Pe32AiRegionMidpointFn& regionMidpoint) {
    std::vector<Pe32AiUnitCluster> clusters;
    clusters.reserve(units.size());
    for (const auto& u : units) {
        Pe32AiUnitCluster c;
        c.centroid = {u.x, u.y, u.z};
        c.spread = 0;
        c.canFly = u.canFly;
        c.totalWeight = u.weight;
        c.region = u.region;
        c.members.push_back(u.slot);
        clusters.push_back(std::move(c));
    }

    auto clusterDistSq = [&](const Pe32AiGridCell& a, const Pe32AiGridCell& b) -> std::int32_t {
        if (mapWidthTiles > 0 || mapHeightTiles > 0) {
            // Exact Chaos.exe 0x0040a6b0: toroidal XY + (dz^2 / 4).
            std::int32_t dx = std::abs(a.x - b.x);
            std::int32_t dy = std::abs(a.y - b.y);
            if (mapWidthTiles > 0 && dx > mapWidthTiles / 2)
                dx = mapWidthTiles - dx;
            if (mapHeightTiles > 0 && dy > mapHeightTiles / 2)
                dy = mapHeightTiles - dy;
            const std::int32_t dz = a.z - b.z;
            return dx * dx + dy * dy + (dz * dz) / 4;
        }
        return pe32DistSq3(a.x, a.y, a.z, b.x, b.y, b.z);
    };

    // Exact 0x00413940..0x00413E56 greedy agglomerative merging while min metric <= 100.
    while (clusters.size() > 1u) {
        std::int32_t bestMetric = std::numeric_limits<std::int32_t>::max();
        std::size_t bestI = clusters.size();
        std::size_t bestJ = clusters.size();
        std::int32_t bestMidRegion = -1;
        for (std::size_t i = 0; i < clusters.size(); ++i) {
            for (std::size_t j = i + 1u; j < clusters.size(); ++j) {
                if (clusters[i].canFly != clusters[j].canFly)
                    continue;
                const std::int32_t dSq =
                    clusterDistSq(clusters[i].centroid, clusters[j].centroid);
                const std::int32_t metric =
                    dSq + (clusters[i].spread + clusters[j].spread) / 2;
                if (metric >= bestMetric)
                    continue;
                std::int32_t midReg = -1;
                // G05 (0x00413c6e): regional midpoint (0x542810) when both regions valid;
                // line reachability (0x4f4ba0) when either region == -1.
                if (clusters[i].region != -1 && clusters[j].region != -1 && regionMidpoint) {
                    midReg = regionMidpoint(clusters[i].region, clusters[j].region);
                    if (midReg < 0)
                        continue;
                } else if (pairReachable &&
                           !pairReachable(clusters[i].centroid, clusters[j].centroid,
                                          clusters[i].canFly)) {
                    continue;
                }
                bestMetric = metric;
                bestI = i;
                bestJ = j;
                bestMidRegion = midReg;
            }
        }
        if (bestI >= clusters.size() || bestMetric > kPe32AiClusterMaxMetric)
            break;

        auto& a = clusters[bestI];
        const auto& b = clusters[bestJ];
        a.centroid.x = (a.centroid.x + b.centroid.x) / 2;
        a.centroid.y = (a.centroid.y + b.centroid.y) / 2;
        a.centroid.z = (a.centroid.z + b.centroid.z) / 2;
        a.spread = bestMetric;
        a.totalWeight += b.totalWeight;
        a.region = bestMidRegion;
        a.members.insert(a.members.end(), b.members.begin(), b.members.end());
        clusters.erase(clusters.begin() + static_cast<std::ptrdiff_t>(bestJ));
    }
    return clusters;
}

std::int32_t pe32AiCompassDirection8(std::int32_t dx, std::int32_t dy) noexcept {
    // Exact 0x004EACC0: atan2(dx, -dy) mapped into [0, 7] matching 0x005D8610.
    if (dx == 0 && dy == 0)
        return 0;
    constexpr double kTwoPi = 6.28318530717958647692;
    constexpr double kFourOverPi = 8.0 / kTwoPi;
    double angle = std::atan2(static_cast<double>(dx), static_cast<double>(-dy));
    if (angle < 0.0)
        angle += kTwoPi;
    const std::int32_t dir =
        static_cast<std::int32_t>(std::floor(angle * kFourOverPi + 0.5)) & 7;
    return dir;
}

std::vector<std::uint32_t> pe32AiCollectSlothConeTargets(
    Pe32AiGridCell casterPos,
    Pe32AiGridCell aimPos,
    std::int32_t radiusTiles,
    const std::vector<Pe32AiSlothCandidate>& candidates,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles) {
    std::vector<std::uint32_t> hits;
    if (candidates.empty() || radiusTiles <= 0)
        return hits;

    const auto torusDelta = [](std::int32_t to, std::int32_t from,
                               std::int32_t span) noexcept -> std::int32_t {
        std::int32_t d = to - from;
        if (span > 0) {
            d %= span;
            if (d > span / 2)
                d -= span;
            else if (d < -(span / 2))
                d += span;
        }
        return d;
    };
    const auto wrapCoord = [](std::int32_t v, std::int32_t span) noexcept -> std::int32_t {
        if (span <= 0)
            return v;
        std::int32_t r = v % span;
        return r < 0 ? r + span : r;
    };

    // 0x0041263F..0x004126E6: toroidal direction from caster to aim; shift cone apex
    // 1 tile back along 0x005D85D0[dir] so creatures at aimPos sit squarely inside.
    const std::int32_t dx = torusDelta(aimPos.x, casterPos.x, mapWidthTiles);
    const std::int32_t dy = torusDelta(aimPos.y, casterPos.y, mapHeightTiles);
    const std::int32_t dir = pe32AiCompassDirection8(dx, dy);
    std::int32_t apexX = wrapCoord(aimPos.x, mapWidthTiles);
    std::int32_t apexY = wrapCoord(aimPos.y, mapHeightTiles);
    const std::int32_t apexZ = aimPos.z;
    if (dx != 0 || dy != 0) {
        apexX = wrapCoord(apexX + kPe32DirBack5D85D0[static_cast<std::size_t>(dir)].first,
                          mapWidthTiles);
        apexY = wrapCoord(apexY + kPe32DirBack5D85D0[static_cast<std::size_t>(dir)].second,
                          mapHeightTiles);
    }

    const std::int64_t radiusSq =
        static_cast<std::int64_t>(radiusTiles) * static_cast<std::int64_t>(radiusTiles);
    const std::int64_t fwdX =
        static_cast<std::int64_t>(kPe32DirFwd5D8610[static_cast<std::size_t>(dir)].first) * 32;
    const std::int64_t fwdY =
        static_cast<std::int64_t>(kPe32DirFwd5D8610[static_cast<std::size_t>(dir)].second) * 32;
    const std::int64_t fwdLenSq = fwdX * fwdX + fwdY * fwdY;

    // 0x0041272F..0x004128B8: radius check, !alreadySlowed, !atApex, and +-60 deg 3D cone test
    // using toroidal 0x0040f7a0/0x0040fb00 XY deltas when map dimensions are supplied.
    for (const auto& c : candidates) {
        if (c.alreadySlowed)
            continue;
        const std::int32_t cdx = torusDelta(c.x, apexX, mapWidthTiles);
        const std::int32_t cdy = torusDelta(c.y, apexY, mapHeightTiles);
        const std::int32_t cdz = c.z - apexZ;
        if (cdx == 0 && cdy == 0 && cdz == 0)
            continue;
        const std::int64_t dSqTiles =
            static_cast<std::int64_t>(cdx) * cdx +
            static_cast<std::int64_t>(cdy) * cdy +
            static_cast<std::int64_t>(cdz) * cdz;
        if (dSqTiles > radiusSq)
            continue;

        const std::int64_t fx = static_cast<std::int64_t>(cdx) * 32;
        const std::int64_t fy = static_cast<std::int64_t>(cdy) * 32;
        const std::int64_t fz = static_cast<std::int64_t>(cdz) * 16;
        const std::int64_t dot = fx * fwdX + fy * fwdY;
        if (dot < 0)
            continue;
        const std::int64_t vecLenSq = fx * fx + fy * fy + fz * fz;
        // Exact 0x004128AD: (dot^2 << 2) >= vecLenSq * fwdLenSq  <=>  cos(theta) >= 0.5 (+-60 deg)
        if (4 * dot * dot >= vecLenSq * fwdLenSq)
            hits.push_back(c.slot);
    }
    return hits;
}

} // namespace mnm::game
