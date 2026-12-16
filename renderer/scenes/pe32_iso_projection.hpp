#pragma once

#include <cstdint>
#include <string_view>

namespace mnm::render {

// Static PE32 recovery constants from Chaos.exe (40209ca7):
// see research/runtime/pe32-iso-projection-drowning.md.
// Scope: pure-native C++17 static binary-anchored projection & pick math only
// (zero Qt, Wine, or PE32 hook dependencies; not a live_equivalence claim).

inline constexpr int kPe32IsoSubTileShiftXY = 5;   // 32 sub-units/tile (0x004f8113)
inline constexpr int kPe32IsoSubTileShiftZ = 4;    // 16 sub-units/tile (0x004f8139)
inline constexpr int kPe32IsoTileHalfSubXY = 16;   // +16 tile center bias (0x004f8116)
inline constexpr int kPe32RetailSelectTolerance = 45; // [GLOBAL_OPTIONS] SelectTolerence (0x006899f1)

struct Pe32ScreenPoint {
    int x = 0;
    int y = 0;

    bool operator==(const Pe32ScreenPoint& o) const { return x == o.x && y == o.y; }
    bool operator!=(const Pe32ScreenPoint& o) const { return !(*this == o); }
};

struct Pe32SubDeltaXY {
    int dx = 0;
    int dy = 0;

    bool operator==(const Pe32SubDeltaXY& o) const { return dx == o.dx && dy == o.dy; }
    bool operator!=(const Pe32SubDeltaXY& o) const { return !(*this == o); }
};

struct Pe32IsoTileXY {
    int x = 0;
    int y = 0;

    bool operator==(const Pe32IsoTileXY& o) const { return x == o.x && y == o.y; }
    bool operator!=(const Pe32IsoTileXY& o) const { return !(*this == o); }
};

struct Pe32IsoCamera {
    int viewLeft = 0;       // [cam+0x11]
    int viewTop = 0;        // [cam+0x15]
    int viewWidth = 640;    // [cam+0x51]
    int viewHeight = 480;   // [cam+0x55]
    std::uint8_t rotation = 0; // [cam+0x31] in {0, 1, 2, 3}
    int tileX = 0;          // [cam+0x39]
    int tileY = 0;          // [cam+0x3d]
    int tileZ = 0;          // [cam+0x41]
    int offX = 0;           // [cam+0x45]
    int offY = 0;           // [cam+0x49]
    int offZ = 0;           // [cam+0x4d]
    int selectTolerance = kPe32RetailSelectTolerance; // g_camera+0xc1 (0x006899f1)

    int centerX() const;
    int centerY() const;
    int camSubX() const;
    int camSubY() const;
    int camSubZ() const;
};

// Exact x86 `cdq; sub eax, edx; sar eax, 1` signed truncation-toward-zero / 2.
int pe32TruncDiv2(int value);

// Exact 0x004f8144..0x004f819c toroidal signed sub-tile delta wrap into
// [-(mapSubSize >> 1), +(mapSubSize >> 1)).
int pe32WrapToroidalSubDelta(int delta, int mapSubSize);

// Exact 0x004f80f0 Camera::ProjectSubTile (jump table 0x004f8214) across rotations 0..3.
Pe32ScreenPoint pe32ProjectSubTile(const Pe32IsoCamera& cam,
                                   int worldSubX,
                                   int worldSubY,
                                   int worldSubZ,
                                   int mapWidthTiles,
                                   int mapHeightTiles);

// Projects the center of a map tile ((tileX<<5)+16, (tileY<<5)+16, tileZ<<4).
Pe32ScreenPoint pe32ProjectTileCenter(const Pe32IsoCamera& cam,
                                      int tileX,
                                      int tileY,
                                      int tileZ,
                                      int mapWidthTiles,
                                      int mapHeightTiles);

// Analytical inverse of 0x004f80f0 on a constant-Z horizontal plane (worldSubZ).
// Returns signed sub-tile delta (camSubX - worldSubX, camSubY - worldSubY).
Pe32SubDeltaXY pe32UnprojectScreenToSubDelta(const Pe32IsoCamera& cam,
                                             int screenX,
                                             int screenY,
                                             int worldSubZ);

// Picks the wrapped map tile (x in [0, mapWidthTiles), y in [0, mapHeightTiles))
// corresponding to screen coordinate (screenX, screenY) on plane tileZ.
Pe32IsoTileXY pe32PickTileAtZ(const Pe32IsoCamera& cam,
                              int screenX,
                              int screenY,
                              int tileZ,
                              int mapWidthTiles,
                              int mapHeightTiles);

// Returns true iff target is within selectTolerance pixels of cursor (squared radius check).
bool pe32IsWithinSelectTolerance(Pe32ScreenPoint cursor,
                                 Pe32ScreenPoint target,
                                 int selectTolerance = kPe32RetailSelectTolerance);

// Exact 0x004e599a..0x004e59b6 loader for [GLOBAL_OPTIONS] SelectTolerence
// (spelled SelectTolerence in Chaos.exe at 0x005e39e0; atoi without clamping).
int pe32ParseSelectToleranceFromChaosCfg(std::string_view iniText,
                                         int defaultValue = kPe32RetailSelectTolerance);

} // namespace mnm::render
