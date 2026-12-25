#pragma once

#include "pe32_spell_types.hpp"
#include <array>
#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

namespace mnm::game {

// Group A Effect State-Machine Sub-Handlers & Circle Span Table:
// Fire spread (0x0048a540), Gooey Blob wrap/spread (0x0048ad20, 0x0048aa50),
// Graveyard column sink (0x00492090), 5x5 spiral ground snap (0x00493530),
// Judgement area zap (0x00493a20), and midpoint circle span table (0x00484150).

// Fire tile flammability spread (0x0048a540, TickEffect case 14 / 0x0e):
inline constexpr std::array<std::pair<std::int32_t, std::int32_t>, 4>
    kPe32FireSpreadCardinalOffsets{{
        {0, -1},
        {1, 0},
        {0, 1},
        {-1, 0},
    }};
inline constexpr std::uint16_t kPe32FireBlockedCellFlag = 0x10u;

struct Pe32FireSpreadCellInfo {
    std::uint16_t tileId = 0;
    std::uint16_t flags = 0;        // cell+0xa flags (bit 0x10 = water/blocked/already burning)
    std::uint32_t flammability = 0; // TileDef+0xa0 (0..100)
};

struct Pe32FireSpreadOutcome {
    bool spread = false;
    bool searchedNeighbor = false;
    Pe32TileCoord3 targetCell{};
    std::uint32_t roll1To99 = 0;
    std::uint32_t tileFlammability = 0;
};

using Pe32FireCellProbe =
    std::function<Pe32FireSpreadCellInfo(std::int32_t x, std::int32_t y, std::int32_t z)>;

Pe32FireSpreadOutcome pe32EvaluateFireSpread(Pe32TileCoord3 origin,
                                             Pe32TileCoord3 mapDims,
                                             std::uint32_t dirPrng,
                                             std::uint32_t rollPrng,
                                             const Pe32FireCellProbe& probeCell);

Pe32FireSpreadOutcome pe32EvaluateFireSpreadLazy(Pe32TileCoord3 origin,
                                                 Pe32TileCoord3 mapDims,
                                                 const std::function<std::uint32_t()>& nextPrng,
                                                 const Pe32FireCellProbe& probeCell);

// Gooey Blob 2x2 creature footprint wrap (0x0048ad20, InitEffect case 25 / 0x19):
inline constexpr std::uint32_t kPe32GooeyBlob2x2SiblingCount = 3u;
inline constexpr std::array<std::pair<std::int32_t, std::int32_t>, 3>
    kPe32GooeyBlob2x2SiblingOffsets{{
        {1, 0},
        {0, 1},
        {1, 1},
    }};

struct Pe32GooeyBlobWrapOutcome {
    bool expanded = false;
    bool relocatedParent = false; // Exact 0x0048adbf (G02): true when creature mid-move (+0x618 != 0)
    std::array<Pe32TileCoord3, 4> coveredCells{}; // [0]=root, [1..3]=(+1,0),(0,+1),(+1,+1)
    std::int32_t childStrength = 0;
};

Pe32GooeyBlobWrapOutcome pe32EvaluateGooeyBlob2x2Wrap(Pe32TileCoord3 creatureRoot,
                                                      std::uint32_t footprintWidth,
                                                      std::uint32_t existingChildCount,
                                                      std::int32_t currentStrength,
                                                      std::int32_t spellStrength,
                                                      Pe32TileCoord3 mapDims,
                                                      bool wrapToroidal = true,
                                                      bool creatureMoving = false,
                                                      Pe32TileCoord3 activeRouteStep = {});

// Gooey Blob neighbor-tile spread (0x0048aa50, TickEffect 0x0048d99d, SPELL_33):
inline constexpr std::array<std::pair<std::int32_t, std::int32_t>, 8>
    kPe32GooeyBlobSpreadOffsets{{
        {0, -1},
        {1, -1},
        {1, 0},
        {1, 1},
        {0, 1},
        {-1, 1},
        {-1, 0},
        {-1, -1},
    }};
inline constexpr std::uint8_t kPe32GooeyBlobWalkableFlag = 0x08u;      // TileDef+0xb0 bit 3
inline constexpr std::int32_t kPe32GooeyBlobFullBlockHeight = 0x10;    // TileDef+0x94 == 16

struct Pe32GooeyBlobSpreadCellInfo {
    std::uint16_t tileId = 0;
    std::uint8_t flagsB0 = 0;         // TileDef+0xb0 (bit 0x08 = walkable/placeable)
    std::int32_t classification94 = 0; // TileDef+0x94 (0x10 = full-height solid block)
};

struct Pe32GooeyBlobSpreadOutcome {
    bool spread = false;
    std::uint32_t candidateCount = 0;
    std::uint32_t chosenIndex = 0;
    Pe32TileCoord3 targetCell{};
    std::int32_t childDuration = 0; // parentInitialDuration (+0x50) - SpellStrength
};

using Pe32GooeyBlobCellProbe =
    std::function<Pe32GooeyBlobSpreadCellInfo(std::int32_t x, std::int32_t y, std::int32_t z)>;

Pe32GooeyBlobSpreadOutcome pe32EvaluateGooeyBlobSpread(Pe32TileCoord3 origin,
                                                       Pe32TileCoord3 mapDims,
                                                       std::uint32_t remainingTicks,
                                                       std::int32_t parentInitialDuration,
                                                       std::uint32_t spellStrength,
                                                       std::uint32_t prngWord,
                                                       const Pe32GooeyBlobCellProbe& probeCell,
                                                       bool wrapToroidal = true);

Pe32GooeyBlobSpreadOutcome pe32EvaluateGooeyBlobSpreadLazy(
    Pe32TileCoord3 origin,
    Pe32TileCoord3 mapDims,
    std::uint32_t remainingTicks,
    std::int32_t parentInitialDuration,
    std::uint32_t spellStrength,
    const std::function<std::uint32_t()>& nextPrng,
    const Pe32GooeyBlobCellProbe& probeCell,
    bool wrapToroidal = true);

// Raise Dead graveyard column collapse & depletion (0x00492090, case 24 / 0x18):
inline constexpr std::uint32_t kPe32GraveyardSinkStepInterval = 3u; // 0x498efc
inline constexpr std::uint32_t kPe32GraveyardSinkTotalSteps = 3u;   // 0x4961a1
inline constexpr std::uint32_t kPe32GraveyardReplacementTileIndex = 466u; // 0x288ac / 0x164
inline constexpr std::uint8_t kPe32GraveyardTileFlag = 0x04u;       // TileDef+0xb0 bit 2

struct Pe32GraveyardColumnEdit {
    std::int32_t z = 0;
    std::uint16_t newTileId = 0;
};

struct Pe32GraveyardSinkOutcome {
    bool collapsed = false;
    std::int32_t baseZ = 0;
    std::int32_t graveDepth = 0;
    std::uint16_t finalBaseTileId = 0;
    std::array<Pe32GraveyardColumnEdit, 3> finalEdits{};
    std::uint32_t editCount = 0;
};

using Pe32GraveyardLayerFlagProbe = std::function<bool(std::int32_t z)>;

Pe32GraveyardSinkOutcome pe32ComputeGraveyardColumnSink(
    std::int32_t startZ,
    std::int32_t mapZ,
    std::uint16_t tile466ReplacementKind,
    const Pe32GraveyardLayerFlagProbe& hasGraveyardFlag);

struct Pe32GraveyardCollapseStepState {
    bool firstStep = true;
    std::uint32_t stepCounter = kPe32GraveyardSinkTotalSteps; // 3 -> 2 -> 1 -> 0
    std::int32_t baseZ = 0;
};

struct Pe32GraveyardCollapseStepOutcome {
    bool ranFirstStep = false;
    bool shouldLinkBaseCell = false;
    bool shouldBlastBaseCell0xFF = false;
    bool finished = false;
    std::int32_t graveDepth = 0;
    std::array<Pe32GraveyardColumnEdit, 2> edits{};
    std::uint32_t editCount = 0;
};

using Pe32GraveyardTileReadFn = std::function<std::uint16_t(std::int32_t z)>;

Pe32GraveyardCollapseStepOutcome pe32StepGraveyardColumnCollapse(
    Pe32GraveyardCollapseStepState& state,
    std::int32_t startZ,
    std::int32_t mapZ,
    std::uint16_t tile466ReplacementKind,
    const Pe32GraveyardLayerFlagProbe& hasGraveyardFlag,
    const Pe32GraveyardTileReadFn& readTileId);

// 25-cell clockwise 5x5 spiral ground-cell snapping (0x00493530, table 0x005dffbc):
inline constexpr std::array<std::pair<std::int32_t, std::int32_t>, 25>
    kPe32Spiral5x5Offsets{{
        {0, 0},   {0, -1},  {1, -1},  {1, 0},   {1, 1},
        {0, 1},   {-1, 1},  {-1, 0},  {-1, -1}, {0, -2},
        {1, -2},  {2, -2},  {2, -1},  {2, 0},   {2, 1},
        {2, 2},   {1, 2},   {0, 2},   {-1, 2},  {-2, 2},
        {-2, 1},  {-2, 0},  {-2, -1}, {-2, -2}, {-1, -2},
    }};
inline constexpr std::uint8_t kPe32GroundSnapPlaceableFlag = 0x08u; // TileDef+0xb0 bit 3

struct Pe32GroundSnapCellInfo {
    std::uint16_t tileId = 0;
    std::uint16_t creatureOccupant = 0xffffu; // cell+0x4
    std::uint16_t itemOccupant = 0xffffu;     // cell+0x6
    std::uint8_t flagsB0 = 0;                 // TileDef+0xb0
    std::int32_t classification94 = 0;        // TileDef+0x94
};

struct Pe32GroundSnapOutcome {
    bool found = false;
    Pe32TileCoord3 snappedCell{};
    std::uint32_t spiralIndex = 0;
};

using Pe32GroundSnapProbe =
    std::function<Pe32GroundSnapCellInfo(std::int32_t x, std::int32_t y, std::int32_t z)>;

Pe32GroundSnapOutcome pe32SnapToNearestValidGroundCell25(Pe32TileCoord3 origin,
                                                         Pe32TileCoord3 mapDims,
                                                         const Pe32GroundSnapProbe& probeCell,
                                                         bool wrapToroidal = true);

// Judgement persistent area-zap tick (0x00493a20, TickEffect case 69 / 0x45):
inline constexpr std::uint32_t kPe32JudgementZapCooldownTicks = 3u;   // 0x493b6b
inline constexpr std::uint32_t kPe32EffectTypeJudgementBolt = 0x22u;  // 0x493bc9
inline constexpr std::uint32_t kPe32JudgementOwnerFallbackFlag = 4u;  // 0x493a44

std::int32_t pe32ResolveJudgementOwnerArmy(std::int32_t ownerArmy,
                                           std::uint32_t flag54,
                                           std::int32_t wanderingArmyId);

Pe32WorldSubcellPoint pe32JudgementBoltOriginSubcell(std::int32_t tileX,
                                                     std::int32_t tileY,
                                                     std::int32_t tileZ,
                                                     std::int32_t mapZ);

bool pe32IsJudgementAreaTargetEligible(bool alive,
                                       bool allied,
                                       std::int32_t speciesId,
                                       bool withinRange3D);

// EffectRadius Midpoint-Circle Span Table (0x00484150, 0x004840c0):
struct Pe32CircleRowSpan {
    std::int32_t minX = 0x7fffffff;
    std::int32_t maxX = -0x7fffffff - 1;

    bool empty() const { return minX > maxX; }
};

struct Pe32EffectCircleSpanTable {
    std::int32_t radius = 0;
    std::int32_t minY = 0;          // Exact 0x00484168: -radius - 1
    std::int32_t totalSpanSum = 0;  // Exact 0x00484150 field +0x4: sum(maxX - minX)
    std::int32_t totalCells = 0;    // sum(maxX - minX + 1) across non-empty rows
    std::vector<Pe32CircleRowSpan> rows;
};

Pe32EffectCircleSpanTable pe32BuildEffectCircleSpanTable(std::int32_t radius);

std::pair<std::int32_t, std::int32_t>
pe32EffectCircleGetNthCell(const Pe32EffectCircleSpanTable& table, std::int32_t n);

std::pair<std::int32_t, std::int32_t>
pe32SampleEffectCircleOffset(std::int32_t radius, std::uint32_t rawPrng);

} // namespace mnm::game
