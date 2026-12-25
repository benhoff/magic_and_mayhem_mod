#pragma once

#include "pe32_observation_intel.hpp"
#include "pe32_spatial_types.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

namespace mnm::game {

// ===========================================================================
// PE32 17-Slot Spiral Group-Move Destination Spreader (0x00517A50)
// ===========================================================================
inline constexpr std::array<std::pair<std::int32_t, std::int32_t>, 16>
    kPe32GroupSpreadSpiral16 = {{
        {1, -1},  {1, 1},   {-1, 1},  {-1, -1},
        {0, -2},  {2, 0},   {0, 2},   {-2, 0},
        {2, -2},  {2, 2},   {-2, 2},  {-2, -2},
        {0, -4},  {4, 0},   {0, 4},   {-4, 0},
    }};

struct Pe32GroupSpreadResult {
    Pe32IntVec3 destination{};
    std::int32_t nextCursor = 0; // Updated 0x006E985C spiral index
    bool found = false;          // True if a spiral slot succeeded (false => fell back to anchor)
};

using Pe32GroupCellPredicate = std::function<bool(Pe32IntVec3 cell)>;
using Pe32GroupLinePredicate = std::function<bool(Pe32IntVec3 anchor, Pe32IntVec3 candidate)>;

Pe32GroupSpreadResult pe32SpreadGroupDestination(
    Pe32IntVec3 anchor,
    std::int32_t cursor,
    bool resetSpiral,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles,
    std::int32_t mapDepthTiles,
    const Pe32GroupCellPredicate& isLegal,
    const Pe32GroupCellPredicate& hasGround,
    const Pe32GroupLinePredicate& hasLine);

// ===========================================================================
// PE32 Petrified / Frozen Fall-Shatter Check (0x00513AF0, 0x00513E40)
// ===========================================================================

inline constexpr std::int32_t kPe32PetrifyShatterThreshold = 80; // SpellDef[46].Damage (0x006B9577)
inline constexpr std::int32_t kPe32FreezeShatterThreshold = 20;  // SpellDef[101].Damage (0x006C305E)

struct Pe32FallShatterInput {
    std::int32_t species = 0;       // CreatureDef+0x00 (rejects 0, 24, 25, 26; 0x513e40 rejects 27)
    std::int32_t mode = 0;          // Creature+0xa0 (1=petrified, 2=frozen)
    std::int32_t startZ = 0;        // Creature+0xa4 (landingKind / fall start Z)
    std::int32_t landZ = 0;         // Creature+0x10 (current landing Z)
    std::int32_t waterline = 0;     // DAT_006c5c80
    bool softGround = false;        // TerrainDef[kind]+0xf0 == 1 (halves chance via signed / 2)
};

struct Pe32FallShatterOutcome {
    bool eligible = false;          // Passed species != {0,24,25,26} && mode == {1,2}
    bool rngConsumed = false;       // Exact 0x00513bb7 RNG draw happened
    std::int32_t chancePct = 0;     // (startZ - landZ) * 10 (halved if softGround; 0 if landZ <= waterline)
    std::int32_t roll = 0;          // 1..99 when rngConsumed
    bool triggered = false;         // 0x00513af0 return value (roll < chancePct)
    bool shattered = false;         // 0x00513e40 destroys actor (triggered && species != 27)
    std::int32_t shatterDamageArg = 0; // Argument passed to 0x00513e40
};

Pe32FallShatterOutcome pe32EvaluateFallShatter(
    const Pe32FallShatterInput& input,
    const std::function<std::uint32_t()>& nextRandom,
    std::int32_t petrifyShatterThreshold = kPe32PetrifyShatterThreshold,
    std::int32_t freezeShatterThreshold = kPe32FreezeShatterThreshold);

// ===========================================================================
// PE32 6-Face Voxel Contact & Floating-Terrain Collapse
// (0x004E3990, 0x00501810, 0x0046F2F0, 0x0046F800)
// ===========================================================================

struct Pe32FaceNeighbor6 {
    std::int32_t dx = 0;
    std::int32_t dy = 0;
    std::int32_t dz = 0;
    std::uint16_t linkMask = 0;
};

// Exact 6-face neighbor deltas and link bitmasks at 0x005C5D58..0x005C5DB8.
inline constexpr std::array<Pe32FaceNeighbor6, 6> kPe32FaceNeighbors6 = {{
    {-1,  0,  0, 0x2000u},
    { 1,  0,  0, 0x0800u},
    { 0, -1,  0, 0x0400u},
    { 0,  1,  0, 0x1000u},
    { 0,  0, -1, 0x0200u},
    { 0,  0,  1, 0x0100u},
}};

std::int32_t pe32CountVoxelFaceContact(const Pe32VoxelMask32& shapeA,
                                       const Pe32VoxelMask32& shapeB,
                                       std::int32_t dx,
                                       std::int32_t dy,
                                       std::int32_t dz) noexcept;

using Pe32CellKindProbe =
    std::function<std::uint16_t(std::int32_t x, std::int32_t y, std::int32_t z)>;
using Pe32BlockVoxelProbe =
    std::function<const Pe32VoxelMask32*(std::uint16_t kind)>;
using Pe32CellAnchoredProbe =
    std::function<bool(std::int32_t x, std::int32_t y, std::int32_t z)>;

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
                                          const Pe32BlockVoxelProbe& blockMaskAt);

std::vector<Pe32IntVec3> pe32FindFloatingTerrainCollapse(
    const std::vector<Pe32IntVec3>& removedCells,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles,
    std::int32_t mapDepthTiles,
    const Pe32CellKindProbe& cellKindAt,
    const Pe32BlockVoxelProbe& blockMaskAt,
    const Pe32CellAnchoredProbe& isAnchored,
    std::size_t maxVisitNodes = 512u);

// ===========================================================================
// PE32 Gooey Blob Action-18 HTH[22] Strike (0x0050EC80)
// ===========================================================================

inline constexpr std::size_t kPe32GooeyBlobHthColumn = 22u; // CreatureDef+0x1F8 = 0x1A0 + 22*4

struct Pe32GooeyBlobStrikeOutcome {
    bool struck = false;
    std::int32_t damage = 0;       // (rng & 0x7fffffff) % hth22 + hth22
    std::int32_t newHp = 0;        // blobHp - damage (and extra -10 when < 11)
    bool destroyed = false;        // blobHp - damage < 11 -> sets actor+0x688 = 1 (routePhase)
    bool playHitAnimation = false; // blobHp - damage >= 11 -> calls 0x0049A560
};

Pe32GooeyBlobStrikeOutcome pe32EvaluateGooeyBlobStrike(
    std::uint16_t cellFlags,
    bool hasGooeyBlobObject,
    std::int32_t blobHp,
    std::int32_t hthAgainstGooeyBlob,
    const std::function<std::uint32_t()>& nextRandom);

// ===========================================================================
// PE32 Falling Corpse Cell Flag Update (0x00509630)
// ===========================================================================

struct Pe32CellFlagUpdate {
    std::uint16_t links = 0; // cell+0x8 (bit 0x0080 = empty/open cell flag)
    std::uint16_t flags = 0; // cell+0xa (bit 0x2000 = corpse-present flag)
};

struct Pe32CorpseRelocateOldCellInput {
    std::uint16_t kind = 0;
    std::uint16_t objSlot = 0xffffu;
    std::uint16_t occupant = 0xffffu;
    std::uint16_t auxSlot = 0xffffu;
    std::uint16_t links = 0;
    std::uint16_t flags = 0;
    std::uint32_t actorsAtOldCell = 1u;
    bool mistAllowsOpenBit = true; // 0x00534520(0x6a49c0, cell) != 0
};

Pe32CellFlagUpdate pe32RelocateDeadOldCellFlags(
    const Pe32CorpseRelocateOldCellInput& oldCell) noexcept;

Pe32CellFlagUpdate pe32RelocateDeadNewCellFlags(
    std::uint16_t newLinks,
    std::uint16_t newFlags) noexcept;

// ===========================================================================
// PE32 3D Toroidal Bresenham Path Check (0x004F61F0, 0x004DF6E0, 0x004DF500)
// ===========================================================================

using Pe32StepMovePredicate =
    std::function<bool(Pe32IntVec3 prevCell, Pe32IntVec3 nextCell)>;

bool pe32CheckBresenhamPath3D(Pe32IntVec3 from,
                              Pe32IntVec3 to,
                              std::int32_t mapWidthTiles,
                              std::int32_t mapHeightTiles,
                              const Pe32StepMovePredicate& testStep);

// ===========================================================================
// PE32 RNG Unused-PoP Allocation (0x004F0E70)
// ===========================================================================

struct Pe32PoPSpawnSlot {
    std::int32_t x = 0; // map+0x84 + i*0x14
    std::int32_t y = 0; // map+0x88 + i*0x14
    std::int32_t z = 0; // map+0x8c + i*0x14
    bool used = false;  // map+0x90 + i*0x14
};

struct Pe32PoPAllocationResult {
    bool allocated = false;
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t z = 0;
    std::size_t slotIndex = 0;
    std::uint32_t rngDraws = 0;
};

Pe32PoPAllocationResult pe32AllocateRandomUnusedPoP(
    std::vector<Pe32PoPSpawnSlot>& slots,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles,
    bool popBlockClassIs16,
    const std::function<std::uint32_t()>& nextRandom);

// ===========================================================================
// PE32 Map::IsFootprintBlocked (0x004F13F0) &
// Map::FindNearestValidPlacement (0x004F5230) (GAP-1K-12)
// ===========================================================================

struct Pe32FootprintCellState {
    std::uint16_t tileId = 0u;
    std::uint16_t occupant = 0xffffu;
    std::uint16_t flags = 0u; // bit 0x0003 occupied, bit 0x0080 unlocked door
    std::int32_t classification94 = 0;
};

using Pe32FootprintCellProbe =
    std::function<Pe32FootprintCellState(std::int32_t tx, std::int32_t ty, std::int32_t tz)>;

bool pe32IsFootprintBlocked(Pe32IntVec3 pos,
                            std::int32_t footprintWidth,
                            std::int32_t footprintHeight,
                            std::int32_t ignoreSlot,
                            std::int32_t mapWidthTiles,
                            std::int32_t mapHeightTiles,
                            std::int32_t mapDepthTiles,
                            const Pe32FootprintCellProbe& probeCell);

struct Pe32NearestPlacementInput {
    Pe32IntVec3 anchor{};
    std::int32_t speciesId = 0;       // species 0x16 (22) never latches occupied fallback
    bool canFly = false;              // [edi+8] != 0 bypasses gravity/support
    std::int32_t movementKind = 0;    // 2 == aquatic (bypasses support when z < waterLevel)
    std::int32_t waterLevel = 0;
    std::int32_t mapWidthTiles = 0;
    std::int32_t mapHeightTiles = 0;
    std::int32_t mapDepthTiles = 0;
    bool wrapToroidal = true;
};

struct Pe32NearestPlacementResult {
    bool found = false;
    bool usedOccupiedFallback = false;
    Pe32IntVec3 cell{};
};

Pe32NearestPlacementResult pe32FindNearestValidPlacement(
    const Pe32NearestPlacementInput& in,
    const std::function<std::uint32_t()>& rngNext,
    const std::function<bool(Pe32IntVec3)>& isLegalCell,
    const std::function<bool(Pe32IntVec3)>& isBlockedCell,
    const std::function<bool(Pe32IntVec3)>& isSupportedGround,
    const std::function<bool(Pe32IntVec3)>& isUnoccupiedCell,
    const std::function<bool(Pe32IntVec3, Pe32IntVec3)>& isReachable = {});

} // namespace mnm::game
