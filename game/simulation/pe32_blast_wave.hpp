#pragma once

#include "pe32_spatial_types.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace mnm::game {

// ===========================================================================
// PE32 3D Terrain-Attenuated Blast/Spell Wave Propagation
// (0x0049F6E0, 0x0049F7E0, 0x0049FF00, 0x0049FFA0, 0x004A08F0, 0x004A0BD0)
// ===========================================================================
inline constexpr std::int32_t kPe32BlastGridDim = 19;                       // [-9..+9]
inline constexpr std::int32_t kPe32BlastGridCenter = 9;
inline constexpr std::size_t kPe32BlastGridCells = 19u * 19u * 19u;         // 6859 (0x1ACB)
inline constexpr std::uint32_t kPe32BlastIndestructibleResistance = 0xffu;

// Exact 0x00634750 3-axis voxel block opacity percentages [0..100] computed by
// 0x004A08F0..0x004A0B8F from TerrainValidityRecord::unknown_00 (32-byte 8x8x4 mask).
struct Pe32BlastTerrainAtten {
    std::int32_t attenY = 0; // [+0]: Y-axis travel opacity
    std::int32_t attenX = 0; // [+4]: X-axis travel opacity
    std::int32_t attenZ = 0; // [+8]: Z-axis travel opacity
};

Pe32BlastTerrainAtten pe32ComputeBlastTerrainAtten(const std::byte* voxelMask32) noexcept;

struct Pe32BlastCellInfo {
    bool blockedFlag0x40 = false; // map cell flags & 0x4000 (byte [+0xb] & 0x40)
    Pe32BlastTerrainAtten atten{};
    std::uint32_t blastResistance = kPe32BlastIndestructibleResistance; // TTD +0x9C (0xFF = indestructible)
    std::uint32_t destroyedTileId = 0u;                                 // TTD +0xA4 (optional breach target)
};

// Query world tile (wx in [0, mapW), wy in [0, mapH), wz in [0, mapD)).
using Pe32BlastCellQuery =
    std::function<Pe32BlastCellInfo(std::int32_t wx, std::int32_t wy, std::int32_t wz)>;

// Exact 0x0049FF00 single-axis attenuation (axis: 0=Y, 1=X, 2=Z).
std::int32_t pe32BlastAttenuateAxis(std::int32_t axis,
                                    std::int32_t power,
                                    const Pe32BlastTerrainAtten& atten,
                                    std::uint32_t blastResistance,
                                    bool ignoreResistance) noexcept;

// Exact 0x0049FFA0 2D XY diagonal split-path attenuation at local Z.
std::int32_t pe32BlastAttenuateDiagonalXY(std::int32_t fromLocalX,
                                          std::int32_t fromLocalY,
                                          std::int32_t toLocalX,
                                          std::int32_t toLocalY,
                                          std::int32_t localZ,
                                          std::int32_t power,
                                          Pe32IntVec3 blastCenter,
                                          std::int32_t mapWidthTiles,
                                          std::int32_t mapHeightTiles,
                                          std::int32_t mapDepthTiles,
                                          bool ignoreResistance,
                                          const Pe32BlastCellQuery& queryCell);

// Exact 0x0049F7E0 single-step 3D blast wave attenuation from local cell `fromLocal`
// to `toLocal` (in [0..18]^3 centered at (9,9,9)).
std::int32_t pe32BlastWaveStep(Pe32IntVec3 fromLocal,
                               Pe32IntVec3 toLocal,
                               std::int32_t inPower,
                               Pe32IntVec3 blastCenter,
                               std::int32_t falloffPerTile,
                               bool ignoreResistance,
                               std::int32_t mapWidthTiles,
                               std::int32_t mapHeightTiles,
                               std::int32_t mapDepthTiles,
                               const Pe32BlastCellQuery& queryCell);

struct Pe32BlastWaveGrid {
    Pe32IntVec3 center{};
    std::array<std::int32_t, kPe32BlastGridCells> power{};

    static constexpr std::size_t index(std::int32_t gx, std::int32_t gy, std::int32_t gz) noexcept {
        return static_cast<std::size_t>((gx * kPe32BlastGridDim + gy) * kPe32BlastGridDim + gz);
    }

    std::int32_t atLocal(std::int32_t gx, std::int32_t gy, std::int32_t gz) const noexcept {
        if (gx < 0 || gx >= kPe32BlastGridDim || gy < 0 || gy >= kPe32BlastGridDim ||
            gz < 0 || gz >= kPe32BlastGridDim)
            return 0;
        return power[index(gx, gy, gz)];
    }

    std::int32_t atOffset(std::int32_t dx, std::int32_t dy, std::int32_t dz) const noexcept {
        return atLocal(kPe32BlastGridCenter + dx,
                       kPe32BlastGridCenter + dy,
                       kPe32BlastGridCenter + dz);
    }
};

// Exact 0x004A0BD0..0x004A0CE8 + 0x0059C02F (MSVC6 qsort) sorted 19x19x19
// blast offsets (rx, ry, rz in [-9..9]) matching Chaos.exe 0x00605908 entry-for-entry.
const std::vector<Pe32IntVec3>& pe32BlastOrderMsvcOffsets();

// Exact 0x0049F6E0 full 19x19x19 3D terrain-attenuated blast wave propagation.
Pe32BlastWaveGrid pe32PropagateBlastWave(Pe32IntVec3 blastCenter,
                                         std::int32_t initialPower,
                                         std::int32_t falloffPerTile,
                                         bool ignoreResistance,
                                         std::int32_t mapWidthTiles,
                                         std::int32_t mapHeightTiles,
                                         std::int32_t mapDepthTiles,
                                         const Pe32BlastCellQuery& queryCell);

struct Pe32BlastTerrainRecord;

struct Pe32BlastDirectGridView {
    const void* cellsData = nullptr;
    std::size_t cellCount = 0u;
    std::size_t cellStride = 0u;
    std::size_t kindOffset = 0u;
    std::size_t flagsOffset = 0u;
    const Pe32BlastTerrainAtten* atten = nullptr;
    const Pe32BlastTerrainRecord* rec = nullptr;
    std::size_t terrainCount = 0u;
};

// Direct flat-cell overload of pe32PropagateBlastWave (bit-identical, zero std::function overhead).
Pe32BlastWaveGrid pe32PropagateBlastWaveDirect(Pe32IntVec3 blastCenter,
                                               std::int32_t initialPower,
                                               std::int32_t falloffPerTile,
                                               bool ignoreResistance,
                                               std::int32_t mapWidthTiles,
                                               std::int32_t mapHeightTiles,
                                               std::int32_t mapDepthTiles,
                                               const Pe32BlastDirectGridView& view);

// ===========================================================================
// PE32 Destructible Terrain Blast Morphing & Chain Destruction
// (0x004A02E0 -> 0x004EB040 / 0x004EB490 / 0x004EB710)
// ===========================================================================
inline constexpr std::uint32_t kPe32BlastNoChainGroup = 0xffu;

// Relevant fields extracted from a 356-byte (0x164) Chaos.exe TTD terrain record.
struct Pe32BlastTerrainRecord {
    std::int32_t classification94 = 0;                                   // TTD +0x94 (16 = full solid)
    std::uint32_t blastResistance = kPe32BlastIndestructibleResistance;  // TTD +0x9C (0xFF = indestructible)
    std::uint32_t destroyedMorphKind = 0u;                               // TTD +0xA4 (new kind; 0 = air)
    std::uint32_t chainGroup = kPe32BlastNoChainGroup;                   // TTD +0xAC (0xFF = single-cell)
    std::uint8_t flagsB0 = 0u;                                           // TTD +0xB0 (bit 0x08 = occupied-morph ok)
};

// Decodes a 356-byte raw TTD record (e.g. TerrainValidityRecord) into Pe32BlastTerrainRecord.
Pe32BlastTerrainRecord pe32DecodeBlastTerrainRecord(const void* rawTtd356Bytes) noexcept;

struct Pe32BlastMorphCellState {
    std::uint16_t kind = 0u;
    std::uint16_t occupant = 0xffffu;
    std::uint16_t links = 0u;
    std::uint16_t flags = 0u;
};

struct Pe32BlastTerrainEdit {
    Pe32IntVec3 cell{};
    std::uint16_t oldKind = 0u;
    std::uint16_t newKind = 0u;
    std::uint16_t oldFlags = 0u;
    std::uint16_t newFlags = 0u;
    bool chainDestroyed = false;
};

using Pe32BlastMorphCellGetter =
    std::function<Pe32BlastMorphCellState(std::int32_t wx, std::int32_t wy, std::int32_t wz)>;
using Pe32BlastMorphCellSetter =
    std::function<void(std::int32_t wx, std::int32_t wy, std::int32_t wz, const Pe32BlastMorphCellState&)>;

// Exact 0x004EB710 occupied-cell morph admissibility check (0x004EB71F..0x004EB782).
bool pe32CanMorphTerrainCell(const Pe32BlastMorphCellState& cell,
                             std::uint32_t newKind,
                             const std::vector<Pe32BlastTerrainRecord>& terrain) noexcept;

// Exact 0x004EB784..0x004EB7E3 morph kind + flags update.
bool pe32ApplyTerrainMorphFlags(Pe32BlastMorphCellState& cell,
                                std::uint32_t newKind,
                                const std::vector<Pe32BlastTerrainRecord>& terrain) noexcept;

// Optional 0x004EB040 effect teardown hooks (GAP-1K-09).
struct Pe32BlastEffectCallbacks {
    std::function<bool(std::int32_t wx, std::int32_t wy, std::int32_t wz)> collapseTotemColumn;
    std::function<void(std::int32_t wx, std::int32_t wy, std::int32_t wz, bool becameAir)> onTileDestroyed;
};

// Exact 0x004EB040 (MapCell::ApplyBlastDamage) + 0x004EB490 (10-neighbor chain destruction).
std::vector<Pe32BlastTerrainEdit> pe32ApplyBlastDamageToCell(
    Pe32IntVec3 pos,
    std::int32_t blastPower,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles,
    std::int32_t mapDepthTiles,
    const std::vector<Pe32BlastTerrainRecord>& terrain,
    const Pe32BlastMorphCellGetter& getCell,
    const Pe32BlastMorphCellSetter& setCell,
    const Pe32BlastEffectCallbacks* effectCallbacks = nullptr);

// Exact 0x004A02E0 outer blast-wave mode (mode 0 = explosive, mode 1 = fire wave).
enum class Pe32BlastWaveMode : std::uint32_t {
    explosive = 0u,
    fireWave = 1u,
};

// Optional callbacks for full 0x004A02E0 (BlastWave::ApplyBlastWave) dispatch.
struct Pe32BlastWaveDispatchCallbacks {
    std::function<bool(std::int32_t wx, std::int32_t wy, std::int32_t wz,
                       std::int32_t power, std::int32_t delayTicks,
                       Pe32BlastWaveMode mode)> spawnDelayedBlastCell;
    std::function<bool(std::int32_t wx, std::int32_t wy, std::int32_t wz)>
        probeCreatureMidHeightMatch;
    std::function<void(std::int32_t wx, std::int32_t wy, std::int32_t wz,
                       std::int32_t power, std::int32_t ownerId,
                       std::int32_t sourceId)> damageCreature;
    std::function<bool(std::int32_t wx, std::int32_t wy, std::int32_t wz,
                       std::int32_t power)> drainGooeyBlob;
    std::function<bool(std::int32_t wx, std::int32_t wy, std::int32_t wz,
                       std::int32_t power)> spawnFireEffect;
    std::function<void(std::int32_t wx, std::int32_t wy, std::int32_t wz,
                       std::int32_t casterOwner)> igniteCreature;
};

struct Pe32BlastWaveApplySummary {
    std::vector<Pe32BlastTerrainEdit> terrainEdits;
    std::uint32_t delayedCellsSpawned = 0u;
    std::uint32_t immediateFallbackCells = 0u;
    std::uint32_t creaturesDamaged = 0u;
    std::uint32_t gooeyBlobsDrained = 0u;
    std::uint32_t fireEffectsSpawned = 0u;
    std::uint32_t creaturesIgnited = 0u;
};

// Exact 0x004A02E0 (BlastWave::ApplyBlastWave) full dispatcher.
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
    const Pe32BlastEffectCallbacks* effectCallbacks = nullptr,
    const Pe32BlastWaveDispatchCallbacks* dispatchCallbacks = nullptr);

// Exact 0x004A02E0 outer blast-wave terrain application loop.
std::vector<Pe32BlastTerrainEdit> pe32ApplyBlastWaveToTerrain(
    const Pe32BlastWaveGrid& wave,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles,
    std::int32_t mapDepthTiles,
    const std::vector<Pe32BlastTerrainRecord>& terrain,
    const Pe32BlastMorphCellGetter& getCell,
    const Pe32BlastMorphCellSetter& setCell,
    const Pe32BlastEffectCallbacks* effectCallbacks = nullptr);

// ===========================================================================
// PE32 Terrain Cell Reset (0x004EB8A0)
// ===========================================================================
struct Pe32TerrainResetResult {
    std::uint16_t oldKind = 0u;
    std::uint16_t newKind = 0u;
    std::uint16_t oldFlags = 0u;
    std::uint16_t newFlags = 0u;
    std::uint16_t oldLinks = 0u;
    std::uint16_t newLinks = 0u;
    bool unlinkedAnimated = false;
    bool morphBlockedByOccupant = false;
};

Pe32TerrainResetResult pe32ResetTerrainCellState(
    Pe32BlastMorphCellState& cell,
    const std::vector<Pe32BlastTerrainRecord>& terrain,
    bool cellEmptyOfEffectsAndArtifacts) noexcept;

} // namespace mnm::game
