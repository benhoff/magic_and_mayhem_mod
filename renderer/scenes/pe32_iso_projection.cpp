#include "pe32_iso_projection.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <limits>
#include <string>

namespace mnm::render {
namespace {

std::string trimAscii(std::string_view sv) {
    std::size_t b = 0;
    while (b < sv.size() && std::isspace(static_cast<unsigned char>(sv[b])))
        ++b;
    std::size_t e = sv.size();
    while (e > b && std::isspace(static_cast<unsigned char>(sv[e - 1])))
        --e;
    return std::string(sv.substr(b, e - b));
}

std::string toUpperAscii(std::string s) {
    for (char& ch : s)
        ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    return s;
}

int parseAtoiLikePe32(const std::string& s) {
    if (s.empty())
        return 0;
    char* endPtr = nullptr;
    const long v = std::strtol(s.c_str(), &endPtr, 10);
    if (endPtr == s.c_str())
        return 0;
    if (v < std::numeric_limits<int>::min())
        return std::numeric_limits<int>::min();
    if (v > std::numeric_limits<int>::max())
        return std::numeric_limits<int>::max();
    return static_cast<int>(v);
}

int positiveMod(std::int64_t value, std::int64_t modulus) {
    if (modulus <= 0)
        return static_cast<int>(std::clamp<std::int64_t>(
            value, std::numeric_limits<int>::min(), std::numeric_limits<int>::max()));
    std::int64_t r = value % modulus;
    if (r < 0)
        r += modulus;
    return static_cast<int>(r);
}

int clampInt(std::int64_t v) {
    return static_cast<int>(std::clamp<std::int64_t>(
        v, std::numeric_limits<int>::min(), std::numeric_limits<int>::max()));
}

} // namespace

int pe32TruncDiv2(int value) {
    return value / 2;
}

int Pe32IsoCamera::centerX() const {
    return clampInt(static_cast<std::int64_t>(viewLeft) + pe32TruncDiv2(viewWidth));
}

int Pe32IsoCamera::centerY() const {
    return clampInt(static_cast<std::int64_t>(viewTop) + pe32TruncDiv2(viewHeight));
}

int Pe32IsoCamera::camSubX() const {
    return clampInt(static_cast<std::int64_t>(tileX) * (1LL << kPe32IsoSubTileShiftXY) +
                    static_cast<std::int64_t>(offX) + kPe32IsoTileHalfSubXY);
}

int Pe32IsoCamera::camSubY() const {
    return clampInt(static_cast<std::int64_t>(tileY) * (1LL << kPe32IsoSubTileShiftXY) +
                    static_cast<std::int64_t>(offY) + kPe32IsoTileHalfSubXY);
}

int Pe32IsoCamera::camSubZ() const {
    return clampInt(static_cast<std::int64_t>(tileZ) * (1LL << kPe32IsoSubTileShiftZ) +
                    static_cast<std::int64_t>(offZ));
}

int pe32WrapToroidalSubDelta(int delta, int mapSubSize) {
    if (mapSubSize <= 0)
        return delta;
    const std::int64_t span = static_cast<std::int64_t>(mapSubSize);
    const std::int64_t half = span >> 1;
    // Matches 0x004f8144..0x004f819c for standard in-bounds coordinates, and also
    // normalizes multi-period deltas deterministically into [-half, +half) in O(1).
    std::int64_t d = (static_cast<std::int64_t>(delta) + half) % span;
    if (d < 0)
        d += span;
    return static_cast<int>(d - half);
}

Pe32ScreenPoint pe32ProjectSubTile(const Pe32IsoCamera& cam,
                                   int worldSubX,
                                   int worldSubY,
                                   int worldSubZ,
                                   int mapWidthTiles,
                                   int mapHeightTiles) {
    const std::int64_t cx = static_cast<std::int64_t>(cam.viewLeft) + pe32TruncDiv2(cam.viewWidth);
    const std::int64_t cy = static_cast<std::int64_t>(cam.viewTop) + pe32TruncDiv2(cam.viewHeight);

    const std::int64_t mapSubW = static_cast<std::int64_t>(mapWidthTiles) * (1LL << kPe32IsoSubTileShiftXY);
    const std::int64_t mapSubH = static_cast<std::int64_t>(mapHeightTiles) * (1LL << kPe32IsoSubTileShiftXY);

    auto wrap64 = [](std::int64_t delta, std::int64_t span) -> std::int64_t {
        if (span <= 0)
            return delta;
        const std::int64_t half = span >> 1;
        std::int64_t d = (delta + half) % span;
        if (d < 0)
            d += span;
        return d - half;
    };
    const std::int64_t camX = static_cast<std::int64_t>(cam.tileX) * (1LL << kPe32IsoSubTileShiftXY) +
                              static_cast<std::int64_t>(cam.offX) + kPe32IsoTileHalfSubXY;
    const std::int64_t camY = static_cast<std::int64_t>(cam.tileY) * (1LL << kPe32IsoSubTileShiftXY) +
                              static_cast<std::int64_t>(cam.offY) + kPe32IsoTileHalfSubXY;
    const std::int64_t camZ = static_cast<std::int64_t>(cam.tileZ) * (1LL << kPe32IsoSubTileShiftZ) +
                              static_cast<std::int64_t>(cam.offZ);

    const std::int64_t dx = wrap64(camX - static_cast<std::int64_t>(worldSubX), mapSubW);
    const std::int64_t dy = wrap64(camY - static_cast<std::int64_t>(worldSubY), mapSubH);
    const std::int64_t dz = camZ - static_cast<std::int64_t>(worldSubZ);
    const std::int64_t cyZ = cy + dz;

    switch (cam.rotation & 3u) {
    case 0u: // 0x004f81aa
        return {clampInt(cx + dy - dx), clampInt(cyZ - ((dx + dy) / 2))};
    case 1u: // 0x004f81b4
        return {clampInt(cx - dx - dy), clampInt(cyZ + ((dx - dy) / 2))};
    case 2u: // 0x004f81d3
        return {clampInt(cx + dx - dy), clampInt(cyZ + ((dx + dy) / 2))};
    case 3u: // 0x004f81f3
    default:
        return {clampInt(cx + dx + dy), clampInt(cyZ - ((dx - dy) / 2))};
    }
}

Pe32ScreenPoint pe32ProjectTileCenter(const Pe32IsoCamera& cam,
                                      int tileX,
                                      int tileY,
                                      int tileZ,
                                      int mapWidthTiles,
                                      int mapHeightTiles) {
    return pe32ProjectSubTile(
        cam,
        clampInt(static_cast<std::int64_t>(tileX) * (1LL << kPe32IsoSubTileShiftXY) + kPe32IsoTileHalfSubXY),
        clampInt(static_cast<std::int64_t>(tileY) * (1LL << kPe32IsoSubTileShiftXY) + kPe32IsoTileHalfSubXY),
        clampInt(static_cast<std::int64_t>(tileZ) * (1LL << kPe32IsoSubTileShiftZ)),
        mapWidthTiles,
        mapHeightTiles);
}

Pe32SubDeltaXY pe32UnprojectScreenToSubDelta(const Pe32IsoCamera& cam,
                                             int screenX,
                                             int screenY,
                                             int worldSubZ) {
    const std::int64_t cx = static_cast<std::int64_t>(cam.viewLeft) + pe32TruncDiv2(cam.viewWidth);
    const std::int64_t cy = static_cast<std::int64_t>(cam.viewTop) + pe32TruncDiv2(cam.viewHeight);
    const std::int64_t camZ = static_cast<std::int64_t>(cam.tileZ) * (1LL << kPe32IsoSubTileShiftZ) +
                              static_cast<std::int64_t>(cam.offZ);
    const std::int64_t sx = static_cast<std::int64_t>(screenX) - cx;
    const std::int64_t sy2 = 2LL * (static_cast<std::int64_t>(screenY) - (cy + (camZ - static_cast<std::int64_t>(worldSubZ))));

    switch (cam.rotation & 3u) {
    case 0u:
        // sx = dy - dx, -sy2 = dx + dy
        return {clampInt((-sy2 - sx) / 2), clampInt((-sy2 + sx) / 2)};
    case 1u:
        // sx = -(dx + dy), sy2 = dx - dy
        return {clampInt((sy2 - sx) / 2), clampInt((-sx - sy2) / 2)};
    case 2u:
        // sx = dx - dy, sy2 = dx + dy
        return {clampInt((sy2 + sx) / 2), clampInt((sy2 - sx) / 2)};
    case 3u:
    default:
        // sx = dx + dy, -sy2 = dx - dy
        return {clampInt((sx - sy2) / 2), clampInt((sx + sy2) / 2)};
    }
}

Pe32IsoTileXY pe32PickTileAtZ(const Pe32IsoCamera& cam,
                              int screenX,
                              int screenY,
                              int tileZ,
                              int mapWidthTiles,
                              int mapHeightTiles) {
    const Pe32SubDeltaXY d = pe32UnprojectScreenToSubDelta(
        cam, screenX, screenY, clampInt(static_cast<std::int64_t>(tileZ) * (1LL << kPe32IsoSubTileShiftZ)));
    const std::int64_t camX = static_cast<std::int64_t>(cam.tileX) * (1LL << kPe32IsoSubTileShiftXY) +
                              static_cast<std::int64_t>(cam.offX) + kPe32IsoTileHalfSubXY;
    const std::int64_t camY = static_cast<std::int64_t>(cam.tileY) * (1LL << kPe32IsoSubTileShiftXY) +
                              static_cast<std::int64_t>(cam.offY) + kPe32IsoTileHalfSubXY;
    const std::int64_t worldSubX = camX - static_cast<std::int64_t>(d.dx);
    const std::int64_t worldSubY = camY - static_cast<std::int64_t>(d.dy);

    const std::int64_t mapSubW = static_cast<std::int64_t>(mapWidthTiles) * (1LL << kPe32IsoSubTileShiftXY);
    const std::int64_t mapSubH = static_cast<std::int64_t>(mapHeightTiles) * (1LL << kPe32IsoSubTileShiftXY);
    const int wrappedSubX = positiveMod(worldSubX, mapSubW);
    const int wrappedSubY = positiveMod(worldSubY, mapSubH);
    return {wrappedSubX >> kPe32IsoSubTileShiftXY, wrappedSubY >> kPe32IsoSubTileShiftXY};
}

bool pe32IsWithinSelectTolerance(Pe32ScreenPoint cursor,
                                 Pe32ScreenPoint target,
                                 int selectTolerance) {
    if (selectTolerance < 0)
        return false;
    const std::int64_t dx = static_cast<std::int64_t>(cursor.x) - target.x;
    const std::int64_t dy = static_cast<std::int64_t>(cursor.y) - target.y;
    const std::int64_t tol = static_cast<std::int64_t>(selectTolerance);
    return (dx * dx + dy * dy) <= (tol * tol);
}

int pe32ParseSelectToleranceFromChaosCfg(std::string_view iniText, int defaultValue) {
    std::string currentSection;
    std::size_t pos = 0;
    while (pos < iniText.size()) {
        const std::size_t nl = iniText.find('\n', pos);
        const std::size_t end = (nl == std::string_view::npos) ? iniText.size() : nl;
        std::string_view line = iniText.substr(pos, end - pos);
        pos = (nl == std::string_view::npos) ? iniText.size() : nl + 1;

        if (const std::size_t semi = line.find(';'); semi != std::string_view::npos)
            line = line.substr(0, semi);
        const std::string trimmed = trimAscii(line);
        if (trimmed.empty())
            continue;
        if (trimmed.front() == '[' && trimmed.back() == ']') {
            currentSection = toUpperAscii(
                trimAscii(std::string_view(trimmed).substr(1, trimmed.size() - 2)));
            continue;
        }
        if (currentSection != "GLOBAL_OPTIONS")
            continue;
        if (const std::size_t eq = trimmed.find('='); eq != std::string::npos) {
            const std::string key = toUpperAscii(
                trimAscii(std::string_view(trimmed).substr(0, eq)));
            if (key == "SELECTTOLERENCE") {
                const std::string val = trimAscii(std::string_view(trimmed).substr(eq + 1));
                return parseAtoiLikePe32(val);
            }
        }
    }
    return defaultValue;
}

} // namespace mnm::render
