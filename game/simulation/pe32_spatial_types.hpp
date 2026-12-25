#pragma once

#include <array>
#include <cstdint>
#include <functional>

namespace mnm::game {

// Core PE32 3D toroidal spatial primitives, Bresenham/DDA ray stepper,
// tile/sub-tile range checks, and 8x8x4 terrain voxel solidity probe
// recovered from No-CD Chaos.exe (40209ca7).

inline constexpr std::int32_t kPe32MagicMistLosPenalty = 100; // [SPELL_77] Data1 (0x006becc6)

struct Pe32IntVec3 {
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t z = 0;

    bool operator==(const Pe32IntVec3& o) const { return x == o.x && y == o.y && z == o.z; }
    bool operator!=(const Pe32IntVec3& o) const { return !(*this == o); }
};

// Exact 27-entry 3D neighbor search offset table at 0x005e1780 (used by 0x004883f0 & 0x00488bd0).
extern const std::array<Pe32IntVec3, 27> kPe32NeighborOffsets27;

// ---------------------------------------------------------------------------
// 3D Toroidal Bresenham / DDA Ray Stepper (0x004df260, 0x004df3a0, 0x004df500)
// ---------------------------------------------------------------------------

struct Pe32Ray3D {
    std::int32_t diagX = 0;
    std::int32_t diagY = 0;
    std::int32_t straightX = 0;
    std::int32_t straightY = 0;
    std::int32_t xyErr = 0;
    std::int32_t xyAdd = 0;
    std::int32_t xySub = 0;

    std::int32_t zStraight = 0;
    std::int32_t zDiag = 0;
    bool xyOnStraight = true;
    std::int32_t zErr = 0;
    std::int32_t zAdd = 0;
    std::int32_t zSub = 0;

    static Pe32Ray3D init(std::int32_t x1,
                          std::int32_t y1,
                          std::int32_t z1,
                          std::int32_t x2,
                          std::int32_t y2,
                          std::int32_t z2,
                          std::int32_t mapWidthTiles,
                          std::int32_t mapHeightTiles,
                          std::int32_t scale,
                          std::int32_t* outDist = nullptr);

    // Exact 0x004df500 step: updates (x, y, z) and adds +1 (Z), +2 (cardinal XY), +3 (diagonal XY).
    void step(std::int32_t& x,
              std::int32_t& y,
              std::int32_t& z,
              std::int32_t& dist);
};

// ---------------------------------------------------------------------------
// 3D Toroidal Tile & Sub-Tile Range Checks (0x004e1380, 0x004e1400)
// ---------------------------------------------------------------------------

std::int32_t pe32TorusSignedDelta(std::int32_t a, std::int32_t b, std::int32_t span);

struct Pe32TileRangeResult {
    bool withinRange = false;
    std::int32_t distTiles = 0;
};

// Exact 0x004e1380: distSqTiles = ((dx<<5)^2 + (dy<<5)^2 + (dz<<4)^2) >> 10 <= rangeTiles^2.
Pe32TileRangeResult pe32CheckTileRange3D(Pe32IntVec3 a,
                                         Pe32IntVec3 b,
                                         std::int32_t rangeTiles,
                                         std::int32_t mapWidthTiles,
                                         std::int32_t mapHeightTiles);

// Exact 0x004e1400: trunc(sqrt(dx^2 + dy^2 + dz^2)) < maxSubRange (strict <).
bool pe32IsWithinSubTileRange3D(Pe32IntVec3 subA,
                                Pe32IntVec3 subB,
                                std::int32_t maxSubRange,
                                std::int32_t mapWidthTiles,
                                std::int32_t mapHeightTiles);

// ---------------------------------------------------------------------------
// 8x8x4 Terrain Voxel Mask (0x004e10e0) & Probe Callbacks
// ---------------------------------------------------------------------------

using Pe32VoxelMask32 = std::array<std::uint8_t, 32>;

// Exact 0x004e10e0 TerrainBlock::IsVoxelSolid(vx, vy, vz).
bool pe32IsTerrainVoxelSolid(const Pe32VoxelMask32& mask,
                             std::int32_t vx,
                             std::int32_t vy,
                             std::int32_t vz);

using Pe32VoxelSolidProbe = std::function<bool(std::int32_t tx,
                                               std::int32_t ty,
                                               std::int32_t tz,
                                               std::int32_t vx,
                                               std::int32_t vy,
                                               std::int32_t vz)>;
using Pe32MistProbe = std::function<bool(std::int32_t tx, std::int32_t ty, std::int32_t tz)>;

} // namespace mnm::game
