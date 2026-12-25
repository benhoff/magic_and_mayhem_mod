#include "pe32_spell_ai_spatial.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <queue>
#include <unordered_map>

namespace mnm::game {

// ===========================================================================
// 7. PE32 Brain1 Bounded Dijkstra Stand-Search (0x0042ED60)
// ===========================================================================
namespace {

std::int32_t wrapStandCoord(std::int32_t v, std::int32_t extent) noexcept {
    if (extent <= 0)
        return v;
    std::int32_t r = v % extent;
    return r < 0 ? r + extent : r;
}

std::int32_t wrappedStandDelta(std::int32_t a, std::int32_t b,
                               std::int32_t extent, bool wrap) noexcept {
    std::int32_t d = a - b;
    if (wrap && extent > 0) {
        if (d > extent / 2)
            d -= extent;
        else if (d < -(extent / 2))
            d += extent;
    }
    return d;
}

std::uint64_t packStandCellKey(Pe32AiGridCell c) noexcept {
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(c.x) & 0xFFFFFu) << 40u) |
           (static_cast<std::uint64_t>(static_cast<std::uint32_t>(c.y) & 0xFFFFFu) << 20u) |
           static_cast<std::uint64_t>(static_cast<std::uint32_t>(c.z) & 0xFFFFFu);
}

} // namespace

static std::vector<Pe32AiGridCell> reconstructStandPath(
    const Pe32AiStandSearchState& state) {
    std::vector<Pe32AiGridCell> path;
    if (!state.hasBest)
        return path;
    std::uint64_t cur = state.bestKey;
    for (std::size_t guard = 0; guard < 4096u; ++guard) {
        const auto it = state.records.find(cur);
        if (it == state.records.end())
            break;
        path.push_back(it->second.cell);
        if (cur == state.startKey || !it->second.hasPredecessor)
            break;
        cur = it->second.predecessor;
    }
    std::reverse(path.begin(), path.end());
    return path;
}

static void populateCompletedStandResult(
    const Pe32AiStandSearchState& state,
    std::int32_t sliceExpanded,
    Pe32AiStandSearchResult& res) {
    res.expanded = sliceExpanded;
    if (!state.hasBest)
        return;
    const std::int32_t speed = std::max<std::int32_t>(1, state.motionSpeed);
    res.found = true;
    res.stand = state.bestCell;
    res.travelCost = state.bestCost;
    res.travelTicks = state.bestCost > 0
        ? std::max<std::int32_t>(
              1, static_cast<std::int32_t>(
                     (static_cast<std::int64_t>(state.bestCost) * 461) / speed))
        : 0;
    res.path = reconstructStandPath(state);
}

Pe32AiStandSearchResult pe32AiAdvanceSpellCastStand(
    Pe32AiStandSearchState& state,
    const Pe32AiStandSearchInput& in,
    std::int32_t& budget,
    const Pe32AiStandCanCastFn& canCastFrom,
    const Pe32AiStandNeighborsFn& expandNeighbors,
    const Pe32AiStandRandomFn& nextRandom) {
    Pe32AiStandSearchResult res{};
    if (!canCastFrom)
        return res;

    // Exact 0x0042ED70 (G01): initialize fresh state when !state.initialized;
    // otherwise resume existing open set, records, and bestCost across ticks.
    if (!state.initialized) {
        state.reset();
        if (in.mapWidth <= 0 || in.mapHeight <= 0 || in.mapDepth <= 0)
            return res;
        Pe32AiGridCell start = in.start;
        if (in.wrapXY) {
            start.x = wrapStandCoord(start.x, in.mapWidth);
            start.y = wrapStandCoord(start.y, in.mapHeight);
        } else if (start.x < 0 || start.x >= in.mapWidth ||
                   start.y < 0 || start.y >= in.mapHeight) {
            return res;
        }
        if (start.z < 0 || start.z >= in.mapDepth)
            return res;

        state.start = start;
        state.startKey = packStandCellKey(start);
        state.mapWidth = in.mapWidth;
        state.mapHeight = in.mapHeight;
        state.mapDepth = in.mapDepth;
        state.maxRadiusTiles = in.maxRadiusTiles;
        state.motionSpeed = std::max<std::int32_t>(1, in.motionSpeed);
        state.wrapXY = in.wrapXY;
        state.records.reserve(static_cast<std::size_t>(
            std::min<std::int32_t>(std::max<std::int32_t>(in.maxExpansions, 16) * 4, 512)));

        Pe32AiStandNodeRecord startRec{};
        startRec.cost = 0;
        startRec.cell = start;
        startRec.predecessor = state.startKey;
        startRec.hasPredecessor = false;
        state.records[state.startKey] = startRec;
        state.open.push({0, state.nextSeq++, state.startKey, start});

        // Exact 0x0042EE59 (G02): start-cell castability fast path (bestCost = 0).
        if (canCastFrom(start)) {
            state.bestCost = 0;
            state.bestKey = state.startKey;
            state.bestCell = start;
            state.hasBest = true;
        }
        state.initialized = true;
    }

    if (!expandNeighbors || state.maxRadiusTiles <= 0) {
        populateCompletedStandResult(state, state.totalExpanded == 0 ? 1 : 0, res);
        state.initialized = false;
        return res;
    }

    std::vector<Pe32AiStandNeighbor> neighbors;
    neighbors.reserve(24u);
    std::int32_t sliceExpanded = 0;

    // Exact 0x0042EE8C (G03): loop while !open.empty() && open.top().cost < bestCost.
    while (!state.open.empty()) {
        // Discard stale heap entries whose cost was superseded by a stricter relaxation.
        const auto& peek = state.open.top();
        const auto recIt = state.records.find(peek.key);
        if (recIt == state.records.end() || peek.cost > recIt->second.cost) {
            state.open.pop();
            continue;
        }
        if (peek.cost >= state.bestCost)
            break;

        // Exact 0x0042EF50 (G04): if budget <= 0 before or right after expansion,
        // pause WITHOUT popping the current open-top node (0x0042F1B4).
        if (budget <= 0) {
            res.paused = true;
            res.expanded = sliceExpanded;
            return res;
        }

        const Pe32AiStandOpenNode cur = state.open.top();
        neighbors.clear();
        expandNeighbors(cur.cell, neighbors);
        --budget;
        ++sliceExpanded;
        ++state.totalExpanded;
        if (budget <= 0) {
            res.paused = true;
            res.expanded = sliceExpanded;
            return res;
        }
        state.open.pop();

        auto relaxNeighbor = [&](const Pe32AiStandNeighbor& nb) {
            Pe32AiGridCell next = nb.cell;
            if (state.wrapXY) {
                next.x = wrapStandCoord(next.x, state.mapWidth);
                next.y = wrapStandCoord(next.y, state.mapHeight);
            } else if (next.x < 0 || next.x >= state.mapWidth ||
                       next.y < 0 || next.y >= state.mapHeight) {
                return;
            }
            if (next.z < 0 || next.z >= state.mapDepth)
                return;
            const std::int32_t dx = std::abs(
                wrappedStandDelta(next.x, state.start.x, state.mapWidth, state.wrapXY));
            const std::int32_t dy = std::abs(
                wrappedStandDelta(next.y, state.start.y, state.mapHeight, state.wrapXY));
            const std::int32_t dz = std::abs(next.z - state.start.z);
            if (std::max(dx, dy) > state.maxRadiusTiles || dz > state.maxRadiusTiles)
                return;

            const std::int32_t edge = nb.stepCost > 0 ? nb.stepCost : 10;
            const std::int32_t nextCost = cur.cost + edge;
            const std::uint64_t nextKey = packStandCellKey(next);
            auto& rec = state.records[nextKey];
            // Exact 0x0042F01B (G06): strict < Dijkstra relaxation with predecessor.
            if (nextCost < rec.cost) {
                rec.cost = nextCost;
                rec.cell = next;
                rec.predecessor = cur.key;
                rec.hasPredecessor = true;
                state.open.push({nextCost, state.nextSeq++, nextKey, next});
                // Exact 0x0042F077 (G07): evaluate castability at relaxation time.
                if (nextCost < state.bestCost && canCastFrom(next)) {
                    state.bestCost = nextCost;
                    state.bestKey = nextKey;
                    state.bestCell = next;
                    state.hasBest = true;
                }
            }
        };

        // Exact 0x0042EF77 (G05): R250 swap-pop neighbor shuffle when RNG is supplied.
        if (nextRandom) {
            while (!neighbors.empty()) {
                const std::size_t n = neighbors.size();
                const std::size_t pick =
                    static_cast<std::size_t>((nextRandom() & 0x7fffffffu) % n);
                const Pe32AiStandNeighbor nb = neighbors[pick];
                if (pick + 1u != n)
                    neighbors[pick] = neighbors.back();
                neighbors.pop_back();
                relaxNeighbor(nb);
            }
        } else {
            for (const auto& nb : neighbors)
                relaxNeighbor(nb);
        }
    }

    // Completed (open exhausted or open.top().cost >= bestCost): reconstruct path & reset init flag.
    populateCompletedStandResult(state, sliceExpanded > 0 ? sliceExpanded : (state.totalExpanded == 0 ? 1 : 0), res);
    state.initialized = false;
    return res;
}

Pe32AiStandSearchResult pe32AiFindSpellCastStand(
    const Pe32AiStandSearchInput& in,
    const Pe32AiStandCanCastFn& canCastFrom,
    const Pe32AiStandNeighborsFn& expandNeighbors,
    const Pe32AiStandRandomFn& nextRandom) {
    if (in.maxExpansions <= 0)
        return {};
    Pe32AiStandSearchState state;
    // Strictly cap single-shot expansions at in.maxExpansions.
    std::int32_t budget = in.maxExpansions;
    auto res = pe32AiAdvanceSpellCastStand(
        state, in, budget, canCastFrom, expandNeighbors, nextRandom);
    if (res.paused && state.hasBest) {
        // Single-shot callers still receive the best castable stand found within budget.
        res.paused = false;
        populateCompletedStandResult(state, res.expanded, res);
    }
    return res;
}

double pe32AiScoreManaReserve(const Pe32AiManaReserveInput& in) noexcept {
    if (in.maximumMana <= 0)
        return -1.0;
    const std::int64_t totalMana =
        static_cast<std::int64_t>(std::max<std::int32_t>(0, in.manaFp8) >> 8) +
        static_cast<std::int64_t>(std::max<std::int32_t>(0, in.manaSpritesReserve));
    const std::int64_t reservePct =
        (totalMana * 100) / static_cast<std::int64_t>(std::max<std::int32_t>(1, in.maximumMana));
    const std::int64_t capped = std::min<std::int64_t>(reservePct, 100);
    const std::int64_t deficit = 100 - capped;
    const double production =
        static_cast<double>(std::max<std::int32_t>(0, in.activeProducers)) *
        static_cast<double>(std::max<std::int32_t>(0, in.producerRate)) * 5.0;
    double value =
        (static_cast<double>(deficit) + production * 3.0) * 0.005 - 0.1;
    if (in.pressured) {
        value -= 0.7;
    } else if (in.summonLimit > 0) {
        const std::int64_t threshold =
            (static_cast<std::int64_t>(std::max<std::int32_t>(0, in.summonCount)) * 40) /
                static_cast<std::int64_t>(in.summonLimit) + 10;
        if (reservePct > threshold)
            value -= 0.2;
    }
    const double ratio =
        static_cast<double>(std::max<std::int32_t>(0, in.dangerTotal)) /
        (static_cast<double>(std::max<std::int32_t>(0, in.deductionTotal)) + 1.0);
    for (const double th : {0.5, 1.0, 2.0}) {
        if (ratio > th)
            value -= 0.1;
    }
    if (ratio > 4.0)
        value -= 0.2;
    return std::clamp(value, -1.0, 1.0);
}

namespace {

// Exact 27-entry 3D neighbor offset table at 0x005E1780 (used by 0x00412FC0).
constexpr std::array<Pe32AiGridCell, 27> kPe32TotemNeighborOffsets27{{
    {0, 0, 0},    {0, -1, 0},   {1, -1, 0},   {1, 0, 0},    {1, 1, 0},
    {0, 1, 0},    {-1, 1, 0},   {-1, 0, 0},   {-1, -1, 0},  {0, 0, -1},
    {0, -1, -1},  {1, -1, -1},  {1, 0, -1},   {1, 1, -1},   {0, 1, -1},
    {-1, 1, -1},  {-1, 0, -1},  {-1, -1, -1}, {0, 0, 1},    {0, -1, 1},
    {1, -1, 1},   {1, 0, 1},    {1, 1, 1},    {0, 1, 1},    {-1, 1, 1},
    {-1, 0, 1},   {-1, -1, 1},
}};

std::int32_t wrapCoordAi(std::int64_t v, std::int32_t span) noexcept {
    if (span <= 0)
        return 0;
    const std::int64_t s = span;
    std::int64_t r = v % s;
    return static_cast<std::int32_t>(r < 0 ? r + s : r);
}

std::int64_t torusSignedDeltaAi(std::int32_t from, std::int32_t to,
                                std::int32_t span, bool wrapToroidal) noexcept {
    std::int64_t d = static_cast<std::int64_t>(to) - static_cast<std::int64_t>(from);
    if (wrapToroidal && span > 0) {
        const std::int64_t s = span;
        if (d > s / 2)
            d -= s;
        else if (d < -(s / 2))
            d += s;
    }
    return d;
}

} // namespace

std::int32_t pe32AiTotemHazardHeadroom(std::uint32_t spellId) noexcept {
    switch (spellId) {
    case 65u: // Pestilence (0x41)
    case 70u: // Guardian (0x46)
    case 92u: // Lorelei (0x5c)
        return 7;
    case 69u: // Totem of Life (0x45)
    case 91u: // Totem of Fear (0x5b)
        return 6;
    default:
        return 0;
    }
}

Pe32AiTotemCellResult pe32AiFindTotemHazardCell(
    Pe32AiGridCell casterCell,
    Pe32AiGridCell targetCell,
    std::uint32_t spellId,
    Pe32AiGridCell mapDims,
    bool wrapToroidal,
    const Pe32AiTotemCellProbe& probeCell) {
    Pe32AiTotemCellResult out;
    if (!probeCell || mapDims.x <= 0 || mapDims.y <= 0 || mapDims.z <= 1)
        return out;

    // Step 1 (0x00412fc0..0x00413067): step target 1 tile toward caster with toroidal sign.
    const std::int64_t dx = torusSignedDeltaAi(targetCell.x, casterCell.x, mapDims.x, wrapToroidal);
    const std::int64_t dy = torusSignedDeltaAi(targetCell.y, casterCell.y, mapDims.y, wrapToroidal);
    auto stepCoord = [&](std::int32_t base, std::int64_t delta, std::int32_t span) -> std::int32_t {
        const std::int64_t stepped = static_cast<std::int64_t>(base) + (delta > 0 ? 1 : (delta < 0 ? -1 : 0));
        return wrapToroidal ? wrapCoordAi(stepped, span)
                            : static_cast<std::int32_t>(std::clamp<std::int64_t>(stepped, 0, static_cast<std::int64_t>(span) - 1));
    };
    const Pe32AiGridCell anchor{
        stepCoord(targetCell.x, dx, mapDims.x),
        stepCoord(targetCell.y, dy, mapDims.y),
        targetCell.z,
    };

    // Step 2 (0x00413067..0x00413094): required vertical headroom H (6 or 7).
    const std::int32_t headroom = pe32AiTotemHazardHeadroom(spellId);

    // Step 3 (0x00413094..0x004132a2): probe i=0..26 using 0x005E1780 offsets.
    for (std::size_t idx = 0; idx < kPe32TotemNeighborOffsets27.size(); ++idx) {
        std::int64_t cx64 = anchor.x;
        std::int64_t cy64 = anchor.y;
        std::int64_t cz64 = anchor.z;
        if (idx > 0u) {
            const auto off = kPe32TotemNeighborOffsets27[idx];
            cx64 += off.x;
            cy64 += off.y;
            cz64 += off.z;
            if (wrapToroidal) {
                cx64 = wrapCoordAi(cx64, mapDims.x);
                cy64 = wrapCoordAi(cy64, mapDims.y);
            } else if (cx64 < 0 || cx64 >= mapDims.x || cy64 < 0 || cy64 >= mapDims.y) {
                continue;
            }
        }
        if (cz64 <= 0 || cz64 >= mapDims.z)
            continue;
        const std::int32_t cx = static_cast<std::int32_t>(cx64);
        const std::int32_t cy = static_cast<std::int32_t>(cy64);
        std::int32_t placeZ = static_cast<std::int32_t>(cz64);
        auto cell = probeCell(cx, cy, placeZ);
        if ((cell.flagsB0 & kPe32AiTotemPlaceableFlag) == 0u)
            continue;

        // 0x00413160..0x004131d6: if standing on a non-air full solid block (cls94 == 0x10),
        // step up 1 layer and reject if the cell above is also a non-air full solid block.
        if (cell.tileId != 0u && cell.classification94 == 0x10) {
            if (placeZ + 1 >= mapDims.z)
                continue;
            ++placeZ;
            cell = probeCell(cx, cy, placeZ);
            if (cell.tileId != 0u && cell.classification94 == 0x10)
                continue;
        }

        // 0x004131d8..0x00413201: air cell cannot float over air.
        if (cell.tileId == 0u && placeZ - 1 >= 0) {
            const auto below = probeCell(cx, cy, placeZ - 1);
            if (below.tileId == 0u)
                continue;
        }

        // 0x00413203..0x00413212: empty creature and artifact/item slots.
        if (cell.creatureOccupant != 0xffffu || cell.itemOccupant != 0xffffu)
            continue;

        // 0x00413214..0x00413251: H clear air layers strictly above placeZ.
        bool headroomOk = true;
        for (std::int32_t h = 1; h <= headroom; ++h) {
            const std::int32_t hz = placeZ + h;
            if (hz >= mapDims.z) {
                headroomOk = false;
                break;
            }
            const auto above = probeCell(cx, cy, hz);
            if (above.tileId != 0u || above.creatureOccupant != 0xffffu ||
                above.itemOccupant != 0xffffu) {
                headroomOk = false;
                break;
            }
        }
        if (!headroomOk)
            continue;

        out.found = true;
        out.baseCell = {cx, cy, placeZ};
        out.topZ = placeZ + std::max<std::int32_t>(0, headroom - 1);
        out.offsetIndex = static_cast<std::uint32_t>(idx);
        return out;
    }

    return out;
}

bool pe32AiWithinTileDistance3D(Pe32AiGridCell a,
                                Pe32AiGridCell b,
                                std::int32_t rangeTiles,
                                std::int32_t mapWidth,
                                std::int32_t mapHeight,
                                bool wrapToroidal) noexcept {
    if (rangeTiles < 0)
        return false;
    const double dx = static_cast<double>(torusSignedDeltaAi(a.x, b.x, mapWidth, wrapToroidal)) * 32.0;
    const double dy = static_cast<double>(torusSignedDeltaAi(a.y, b.y, mapHeight, wrapToroidal)) * 32.0;
    const double dz = static_cast<double>(static_cast<std::int64_t>(b.z) - static_cast<std::int64_t>(a.z)) * 16.0;
    const double distSqTiles = std::floor((dx * dx + dy * dy + dz * dz) / 1024.0);
    const double maxSq = static_cast<double>(rangeTiles) * static_cast<double>(rangeTiles);
    return distSqTiles <= maxSq;
}

Pe32AiObsGroupFilter pe32AiObsFilterForLure(bool wantAllies) noexcept {
    Pe32AiObsGroupFilter f;
    f.wantAllies = wantAllies;
    // Exact Chaos.exe 0x00411e70: ally collector checks visible[owner] != 0 AND cand.owner == owner.
    f.strictOwnedOnly = wantAllies;
    f.requireVisibleWhenStrictOwned = wantAllies;
    f.excludeWizards = true;
    f.excludeTargetSelf = true;
    f.excludeBehavior6 = true;
    f.excludeFlag784 = true;
    f.excludeFlag798 = true;
    f.requireLos = true;
    f.useCandidateViewRangeLos = true;
    f.distanceZMode = Pe32AiObsZMode::baseZ;
    return f;
}

Pe32AiObsGroupFilter pe32AiObsFilterForMagicMist(bool wantAllies) noexcept {
    Pe32AiObsGroupFilter f;
    f.wantAllies = wantAllies;
    // Exact Chaos.exe 0x004121c0: ally collector checks visible[owner] != 0 AND cand.owner == owner.
    f.strictOwnedOnly = wantAllies;
    f.requireVisibleWhenStrictOwned = wantAllies;
    f.excludeWizards = true;
    f.requireLos = true;
    f.elevateAimLosZ = true;
    f.distanceZMode = Pe32AiObsZMode::baseZ;
    return f;
}

Pe32AiObsGroupFilter pe32AiObsFilterForTerror() noexcept {
    Pe32AiObsGroupFilter f;
    f.wantAllies = false;
    f.excludeWizards = true;
    f.excludeFlag798 = true;
    f.excludeFlagDE3 = true;
    f.requireLos = false;
    f.distanceZMode = Pe32AiObsZMode::halfHeightZ;
    return f;
}

Pe32AiObsGroupFilter pe32AiObsFilterForTotem(bool wantAllies) noexcept {
    Pe32AiObsGroupFilter f;
    f.wantAllies = wantAllies;
    // Exact Chaos.exe 0x00412cc0: ally collector checks visible[owner] != 0 AND cand.owner == owner.
    f.strictOwnedOnly = wantAllies;
    f.requireVisibleWhenStrictOwned = wantAllies;
    f.excludeWizards = false;
    f.requireLos = true;
    f.distanceZMode = Pe32AiObsZMode::topHeadZ;
    return f;
}

Pe32AiObsGroupFilter pe32AiObsFilterForHostilesExcludingHermes() noexcept {
    Pe32AiObsGroupFilter f;
    f.wantAllies = false;
    f.ignoreDistance = true;
    f.excludeHermes = true;
    return f;
}

Pe32AiObsGroupFilter pe32AiObsFilterForHostilesIn3DRange() noexcept {
    Pe32AiObsGroupFilter f;
    f.wantAllies = false;
    return f;
}

Pe32AiObsGroupFilter pe32AiObsFilterForOpenSky(bool strictOwned) noexcept {
    Pe32AiObsGroupFilter f;
    f.wantAllies = strictOwned;
    f.strictOwnedOnly = strictOwned;
    f.requireOpenSky = true;
    return f;
}

Pe32AiObsGroupFilter pe32AiObsFilterForNonLevitatingHostiles() noexcept {
    Pe32AiObsGroupFilter f;
    f.wantAllies = false;
    f.excludeFlag798 = true;
    return f;
}

Pe32AiObsGroupFilter pe32AiObsFilterForPestilence(bool strictOwned) noexcept {
    Pe32AiObsGroupFilter f;
    f.wantAllies = strictOwned;
    f.strictOwnedOnly = strictOwned;
    f.excludeUndead = true;
    return f;
}

Pe32AiObsGroupFilter pe32AiObsFilterForBury(bool strictOwned) noexcept {
    Pe32AiObsGroupFilter f;
    f.wantAllies = strictOwned;
    f.strictOwnedOnly = strictOwned;
    f.requireUndead = true;
    return f;
}

Pe32AiObsGroupFilter pe32AiObsFilterForStrictOwnedIn3DRange() noexcept {
    Pe32AiObsGroupFilter f;
    f.wantAllies = true;
    f.strictOwnedOnly = true;
    return f;
}

bool pe32AiHasOpenSky(
    Pe32AiGridCell position,
    std::int32_t creatureHeight,
    std::int32_t mapDepth,
    const Pe32AiTotemCellProbe& probeCell) {
    if (!probeCell || mapDepth <= 0)
        return true;
    const std::int32_t startZ = position.z + std::max<std::int32_t>(0, creatureHeight);
    if (startZ >= mapDepth)
        return true;
    for (std::int32_t z = std::max<std::int32_t>(0, startZ); z < mapDepth; ++z) {
        const auto info = probeCell(position.x, position.y, z);
        if (info.tileId != 0u || info.creatureOccupant != 0xffffu)
            return false;
    }
    return true;
}

bool pe32AiMatchesObsGroupFilter(
    const Pe32AiObsGroupFilter& filter,
    const Pe32AiObsCandidateState& cand,
    Pe32AiGridCell aimCell,
    std::int32_t rangeTiles,
    Pe32AiGridCell mapDims,
    bool wrapToroidal,
    const std::function<bool(Pe32AiGridCell fromCell, Pe32AiGridCell toCell)>& hasClearLos) {
    if (!cand.alive)
        return false;
    if (filter.strictOwnedOnly) {
        if (filter.requireVisibleWhenStrictOwned && !cand.visibleToOwner)
            return false;
        if (!cand.isStrictOwnedByOwner)
            return false;
    } else {
        if (!cand.visibleToOwner)
            return false;
        if (filter.wantAllies != cand.isAlliedToOwner)
            return false;
    }
    if (filter.excludeTargetSelf && cand.isSameAsTarget)
        return false;
    if (filter.excludeWizards && cand.isWizard)
        return false;
    if (filter.excludeHermes && cand.isHermes)
        return false;
    if (filter.excludeBehavior6 && cand.hasBehavior6)
        return false;
    if (filter.excludeFlag784 && cand.hasFlag784)
        return false;
    if (filter.excludeFlag798 && cand.hasFlag798)
        return false;
    if (filter.excludeFlagDE3 && cand.hasFlagDE3)
        return false;
    if (filter.requireUndead && !cand.isUndead)
        return false;
    if (filter.excludeUndead && cand.isUndead)
        return false;
    if (filter.requireOpenSky && !cand.hasOpenSky)
        return false;

    const std::int32_t h = std::max<std::int32_t>(1, cand.creatureHeight);
    if (!filter.ignoreDistance) {
        Pe32AiGridCell distPos = cand.position;
        if (filter.distanceZMode == Pe32AiObsZMode::halfHeightZ)
            distPos.z += (h / 2);
        else if (filter.distanceZMode == Pe32AiObsZMode::topHeadZ)
            distPos.z += (h - 1);

        if (!pe32AiWithinTileDistance3D(distPos, aimCell, rangeTiles, mapDims.x, mapDims.y,
                                        wrapToroidal)) {
            return false;
        }
    }

    if (filter.requireLos && hasClearLos) {
        Pe32AiGridCell fromCell = aimCell;
        if (filter.aimLosZOffset > 0) {
            fromCell.z = mapDims.z > 0
                             ? std::min<std::int32_t>(fromCell.z + filter.aimLosZOffset,
                                                      mapDims.z - 1)
                             : (fromCell.z + filter.aimLosZOffset);
        }
        if (filter.elevateAimLosZ && mapDims.z > 0 && fromCell.z + 1 < mapDims.z)
            ++fromCell.z;
        const Pe32AiGridCell toCell{cand.position.x, cand.position.y, cand.position.z + (h - 1)};
        if (!hasClearLos(fromCell, toCell))
            return false;
    }

    return true;
}


} // namespace mnm::game
