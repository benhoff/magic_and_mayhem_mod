#pragma once

#include "pe32_ai_tactical.hpp"
#include <cstdint>
#include <functional>
#include <limits>
#include <queue>
#include <unordered_map>
#include <vector>

namespace mnm::game {

// PE32 Brain1 bounded Dijkstra stand-search (0x0042ED60), Kind 59 Mana Reserve,
// 27-offset 3D totem/hazard cell finder (0x00412FC0), and observation-group
// collectors (0x00410500..0x00412CC0).

// ---------------------------------------------------------------------------
// 7. PE32 Brain1 Bounded Dijkstra Stand-Search (0x0042ED60, 0x0040B130, 0x0040B280)
// ---------------------------------------------------------------------------
// Finds the lowest-travel-cost walkable stand cell from which a wizard can cast
// a spell (range + LOS/clear-shot check), matching Chaos.exe 0x0042ED60's
// expansion-budgeted Dijkstra search with deterministic tie-breaking.
struct Pe32AiStandNeighbor {
    Pe32AiGridCell cell{};
    std::int32_t stepCost = 10; // 10 orthogonal, 14 diagonal (matching 0x0042ED60)
};

struct Pe32AiStandSearchInput {
    Pe32AiGridCell start{};
    std::int32_t mapWidth = 0;
    std::int32_t mapHeight = 0;
    std::int32_t mapDepth = 0;
    std::int32_t maxExpansions = 50;  // PE32 standGrant: 25 (Sphere), 50 (default), 100 (Fireball/Lure)
    std::int32_t maxRadiusTiles = 6;  // Bounded local search envelope around start
    std::int32_t motionSpeed = 720;   // Creature movement speed for travel-tick conversion
    bool wrapXY = true;
};

struct Pe32AiStandOpenNode {
    std::int32_t cost = 0;
    std::uint64_t seq = 0u;
    std::uint64_t key = 0u;
    Pe32AiGridCell cell{};
    bool operator>(const Pe32AiStandOpenNode& o) const noexcept {
        if (cost != o.cost)
            return cost > o.cost;
        return seq > o.seq;
    }
};

struct Pe32AiStandNodeRecord {
    std::int32_t cost = std::numeric_limits<std::int32_t>::max();
    Pe32AiGridCell cell{};
    std::uint64_t predecessor = 0u;
    bool hasPredecessor = false;
};

// Exact Chaos.exe 0x0042ED60 multi-tick resumable stand-search context.
struct Pe32AiStandSearchState {
    bool initialized = false;
    Pe32AiGridCell start{};
    std::uint64_t startKey = 0u;
    std::int32_t mapWidth = 0;
    std::int32_t mapHeight = 0;
    std::int32_t mapDepth = 0;
    std::int32_t maxRadiusTiles = 6;
    std::int32_t motionSpeed = 720;
    bool wrapXY = true;
    std::priority_queue<Pe32AiStandOpenNode, std::vector<Pe32AiStandOpenNode>,
                        std::greater<Pe32AiStandOpenNode>>
        open;
    std::unordered_map<std::uint64_t, Pe32AiStandNodeRecord> records;
    std::uint64_t nextSeq = 0u;
    bool hasBest = false;
    std::int32_t bestCost = std::numeric_limits<std::int32_t>::max();
    std::uint64_t bestKey = 0u;
    Pe32AiGridCell bestCell{};
    std::int32_t totalExpanded = 0;

    void reset() noexcept {
        initialized = false;
        start = {};
        startKey = 0u;
        while (!open.empty())
            open.pop();
        records.clear();
        nextSeq = 0u;
        hasBest = false;
        bestCost = std::numeric_limits<std::int32_t>::max();
        bestKey = 0u;
        bestCell = {};
        totalExpanded = 0;
    }
};

struct Pe32AiStandSearchResult {
    bool found = false;
    bool paused = false; // Exact 0x0042EF50 -> 0x0042F1B4 budget pause without popping top
    Pe32AiGridCell stand{};
    std::int32_t travelCost = 0;
    std::int32_t travelTicks = 0;
    std::int32_t expanded = 0;
    std::vector<Pe32AiGridCell> path; // Reconstructed path start -> stand (0x0042F127..0x0042F1B2)
};

using Pe32AiStandCanCastFn = std::function<bool(Pe32AiGridCell stand)>;
using Pe32AiStandNeighborsFn =
    std::function<void(Pe32AiGridCell from, std::vector<Pe32AiStandNeighbor>& out)>;
using Pe32AiStandRandomFn = std::function<std::uint32_t()>;

// Exact Chaos.exe 0x0042ED60 (SpellStandSearch::Advance):
//   - G01 (0x0042ED70): init vs resume via state.initialized
//   - G02 (0x0042EE59): start-cell fast castable check (bestCost = 0)
//   - G03 (0x0042EE8C): open.top().cost < bestCost optimality bound
//   - G04 (0x0042EF50): budget <= 0 after expand pauses WITHOUT popping open.top()
//   - G05 (0x0042EF77): R250 (rng() & 0x7fffffff) % n swap-pop neighbor shuffle
//   - G06 (0x0042F01B): strict < Dijkstra relaxation with predecessor tracking
//   - G07 (0x0042F077): relaxation-time canCastFrom + predecessor path reconstruction
Pe32AiStandSearchResult pe32AiAdvanceSpellCastStand(
    Pe32AiStandSearchState& state,
    const Pe32AiStandSearchInput& in,
    std::int32_t& budget,
    const Pe32AiStandCanCastFn& canCastFrom,
    const Pe32AiStandNeighborsFn& expandNeighbors,
    const Pe32AiStandRandomFn& nextRandom = {});

Pe32AiStandSearchResult pe32AiFindSpellCastStand(
    const Pe32AiStandSearchInput& in,
    const Pe32AiStandCanCastFn& canCastFrom,
    const Pe32AiStandNeighborsFn& expandNeighbors,
    const Pe32AiStandRandomFn& nextRandom = {});

// ---------------------------------------------------------------------------
// 8. PE32 Brain1 Kind 59 Mana Reserve (vtable 0x005C550C, factory[52]:
//    Prepare=0x0044A0A0, Next=0x0044A160, Save=0x0044A3B0,
//    Lifetime=0x0044A3C0 [40], Execute=0x0044A3D0 [return 1])
// ---------------------------------------------------------------------------
// Competes as a "conserve mana" baseline score against brain1 spell candidates.
struct Pe32AiManaReserveInput {
    std::int32_t manaFp8 = 0;            // Current fixed-point (<< 8) wizard mana
    std::int32_t manaSpritesReserve = 0; // Sum of available inventory kind-0x13 magnitudes
    std::int32_t maximumMana = 0;        // Wizard maximum mana (whole units)
    std::int32_t activeProducers = 0;    // Active PoP/mana producers for caster's owner
    std::int32_t producerRate = 1;       // Regeneration rate per producer
    bool pressured = false;              // True when wizard is under direct threat
    std::int32_t summonCount = 0;        // Current owned combat creatures
    std::int32_t summonLimit = 0;        // Wizard ControlLimit
    std::int32_t dangerTotal = 0;        // Regional danger numerator (penaltyNumerator)
    std::int32_t deductionTotal = 0;     // Regional danger denominator (penaltySamples)
};

double pe32AiScoreManaReserve(const Pe32AiManaReserveInput& in) noexcept;

// ---------------------------------------------------------------------------
// 9. PE32 Brain1 27-Offset 3D Totem/Hazard Cell Finder (0x00412FC0)
// ---------------------------------------------------------------------------
// Called by Tasks 32 (Pestilence), 34 (Totem of Life), 35 (Guardian),
// 55 (Totem of Fear), and 56 (Lorelei). Steps 1 tile toward caster with
// toroidal wrap, chooses spell headroom (6 or 7), and probes up to 27 (0x1b)
// 3D offsets from 0x005E1780 for an unoccupied, placeable cell with clear headroom.
inline constexpr std::uint8_t kPe32AiTotemPlaceableFlag = 0x08u; // TTD+0xb0 bit 3

// Exact 0x00413067..0x00413094 switch (0x004132B0/0x004132BC):
//   65 (Pestilence), 70 (Guardian), 92 (Lorelei) -> 7
//   69 (Totem of Life), 91 (Totem of Fear)       -> 6
std::int32_t pe32AiTotemHazardHeadroom(std::uint32_t spellId) noexcept;

struct Pe32AiTotemCellInfo {
    std::uint16_t tileId = 0;
    std::uint16_t creatureOccupant = 0xffffu; // cell+0x4
    std::uint16_t itemOccupant = 0xffffu;     // cell+0x6
    std::uint8_t flagsB0 = 0;                 // TTD+0xb0
    std::int32_t classification94 = 0;        // TTD+0x94
};

struct Pe32AiTotemCellResult {
    bool found = false;
    Pe32AiGridCell baseCell{};
    std::int32_t topZ = 0;           // Exact 0x0041328d: baseZ + headroom - 1
    std::uint32_t offsetIndex = 0;   // 0..26 (0 = stepped target, 1..26 = 0x005E1780[i])
};

using Pe32AiTotemCellProbe =
    std::function<Pe32AiTotemCellInfo(std::int32_t x, std::int32_t y, std::int32_t z)>;

Pe32AiTotemCellResult pe32AiFindTotemHazardCell(
    Pe32AiGridCell casterCell,
    Pe32AiGridCell targetCell,
    std::uint32_t spellId,
    Pe32AiGridCell mapDims,
    bool wrapToroidal,
    const Pe32AiTotemCellProbe& probeCell);

// ---------------------------------------------------------------------------
// 10. PE32 Brain1 Tactical AI Observation-Group Collectors
//     (0x00419920 + 0x00410500, 0x00411E70, 0x00410860, 0x004121C0,
//      0x00410BC0, 0x00411790, 0x00412CC0)
// ---------------------------------------------------------------------------
// Exact 0x00419920 -> 0x0040A6B0 toroidal 3D squared distance check:
//   (((dx<<5)^2 + (dy<<5)^2 + (dz<<4)^2) >> 10) <= rangeTiles^2.
bool pe32AiWithinTileDistance3D(Pe32AiGridCell a,
                                Pe32AiGridCell b,
                                std::int32_t rangeTiles,
                                std::int32_t mapWidth,
                                std::int32_t mapHeight,
                                bool wrapToroidal = true) noexcept;

enum class Pe32AiObsZMode : std::uint8_t {
    baseZ = 0,       // z (0x00410500 Lure, 0x00410860 Magic Mist)
    halfHeightZ = 1, // z + height/2 (0x00410BC0 Terror)
    topHeadZ = 2,    // z + height - 1 (0x00411790 Guardian / Totem of Life)
};

struct Pe32AiObsGroupFilter {
    bool wantAllies = false;
    bool strictOwnedOnly = false;   // 0x411ab0/411be0/411d20/412500/411e70/4121c0/412cc0: +0x174 == queryOwner
    bool requireVisibleWhenStrictOwned = false; // 0x411e70/4121c0/412cc0 check visible[owner] != 0 AND owner == queryOwner
    bool ignoreDistance = false;    // 0x40f9e0: global scan without 3D distance cutoff
    bool excludeWizards = false;
    bool excludeHermes = false;     // 0x40f9e0: +0xa8 != 0x1b (27)
    bool excludeTargetSelf = false;
    bool excludeBehavior6 = false;  // +0x5ec == 6 (Lure)
    bool excludeFlag784 = false;    // +0x784 != 0 (Lure)
    bool excludeFlag798 = false;    // +0x798 != 0 (Lure, Terror, 0x410220 non-levitating)
    bool excludeFlagDE3 = false;    // +0xde3 != 0 (Terror)
    bool requireOpenSky = false;    // 0x4100b0/411be0 -> 0x00522610 (Lightning/Meteor/Hail)
    bool requireUndead = false;     // 0x410ea0/412500: +0xf8 != 0 (Bury)
    bool excludeUndead = false;     // 0x410390/411d20: +0xf8 == 0 (Pestilence)
    bool requireLos = false;        // 0x004E3660 == 0 (Lure, Magic Mist, Guardian/TotemOfLife)
    bool elevateAimLosZ = false;    // Magic Mist: min(aim.z + 1, mapZ - 1)
    std::int32_t aimLosZOffset = 0; // Lure (0x410500/0x411e70): target head offset (target.height - 1)
    bool useCandidateViewRangeLos = false; // Lure: CreatureDef[cand.species].VIEW_RANGE << 5
    Pe32AiObsZMode distanceZMode = Pe32AiObsZMode::baseZ;
};

// Exact preset filters matching the 7 Section-B + 10 Group-4 PE32 observation-group collectors:
Pe32AiObsGroupFilter pe32AiObsFilterForLure(bool wantAllies) noexcept;       // 0x410500 / 0x411e70
Pe32AiObsGroupFilter pe32AiObsFilterForMagicMist(bool wantAllies) noexcept;  // 0x410860 / 0x4121c0
Pe32AiObsGroupFilter pe32AiObsFilterForTerror() noexcept;                    // 0x410bc0
Pe32AiObsGroupFilter pe32AiObsFilterForTotem(bool wantAllies) noexcept;      // 0x411790 / 0x412cc0
Pe32AiObsGroupFilter pe32AiObsFilterForHostilesExcludingHermes() noexcept;   // 0x40f9e0
Pe32AiObsGroupFilter pe32AiObsFilterForHostilesIn3DRange() noexcept;         // 0x40ff50
Pe32AiObsGroupFilter pe32AiObsFilterForOpenSky(bool strictOwned) noexcept;   // 0x4100b0 / 0x411be0
Pe32AiObsGroupFilter pe32AiObsFilterForNonLevitatingHostiles() noexcept;     // 0x410220
Pe32AiObsGroupFilter pe32AiObsFilterForPestilence(bool strictOwned) noexcept;// 0x410390 / 0x411d20
Pe32AiObsGroupFilter pe32AiObsFilterForBury(bool strictOwned) noexcept;      // 0x410ea0 / 0x412500
Pe32AiObsGroupFilter pe32AiObsFilterForStrictOwnedIn3DRange() noexcept;      // 0x411ab0

struct Pe32AiObsCandidateState {
    bool alive = false;
    bool visibleToOwner = false;
    bool isAlliedToOwner = false;
    bool isStrictOwnedByOwner = false;
    bool isSameAsTarget = false;
    bool isWizard = false;
    bool isHermes = false;
    bool isUndead = false;
    bool hasOpenSky = true;
    bool hasBehavior6 = false;
    bool hasFlag784 = false;
    bool hasFlag798 = false;
    bool hasFlagDE3 = false;
    std::int32_t creatureHeight = 1;
    Pe32AiGridCell position{};
};

// Exact 0x00522610 open-sky predicate used by 0x004100b0 / 0x00411be0:
// verifies every cell above head [pos.z + height .. mapDepth - 1] has
// tileId == 0 && creatureOccupant == 0xFFFF.
bool pe32AiHasOpenSky(
    Pe32AiGridCell position,
    std::int32_t creatureHeight,
    std::int32_t mapDepth,
    const Pe32AiTotemCellProbe& probeCell);

// Returns true iff candidate passes all filters of the matching PE32 collector,
// invoking hasClearLos(originLosCell, candHeadCell) only when requireLos is true.
bool pe32AiMatchesObsGroupFilter(
    const Pe32AiObsGroupFilter& filter,
    const Pe32AiObsCandidateState& cand,
    Pe32AiGridCell aimCell,
    std::int32_t rangeTiles,
    Pe32AiGridCell mapDims,
    bool wrapToroidal,
    const std::function<bool(Pe32AiGridCell fromCell, Pe32AiGridCell toCell)>& hasClearLos = {});

} // namespace mnm::game
