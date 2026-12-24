#include "pe32_iso_projection.hpp"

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

int positiveMod(int value, int modulus) {
    if (modulus <= 0)
        return value;
    int r = value % modulus;
    if (r < 0)
        r += modulus;
    return r;
}

} // namespace

int pe32TruncDiv2(int value) {
    return value / 2;
}

int Pe32IsoCamera::centerX() const {
    return viewLeft + pe32TruncDiv2(viewWidth);
}

int Pe32IsoCamera::centerY() const {
    return viewTop + pe32TruncDiv2(viewHeight);
}

int Pe32IsoCamera::camSubX() const {
    return tileX * (1 << kPe32IsoSubTileShiftXY) + offX + kPe32IsoTileHalfSubXY;
}

int Pe32IsoCamera::camSubY() const {
    return tileY * (1 << kPe32IsoSubTileShiftXY) + offY + kPe32IsoTileHalfSubXY;
}

int Pe32IsoCamera::camSubZ() const {
    return tileZ * (1 << kPe32IsoSubTileShiftZ) + offZ;
}

int pe32WrapToroidalSubDelta(int delta, int mapSubSize) {
    if (mapSubSize <= 0)
        return delta;
    const int half = mapSubSize >> 1;
    // Matches 0x004f8144..0x004f819c for standard in-bounds coordinates, and also
    // normalizes multi-period deltas deterministically into [-half, +half).
    while (delta >= half)
        delta -= mapSubSize;
    while (delta < -half)
        delta += mapSubSize;
    return delta;
}

Pe32ScreenPoint pe32ProjectSubTile(const Pe32IsoCamera& cam,
                                   int worldSubX,
                                   int worldSubY,
                                   int worldSubZ,
                                   int mapWidthTiles,
                                   int mapHeightTiles) {
    const int cx = cam.centerX();
    const int cy = cam.centerY();

    const int mapSubW = mapWidthTiles * (1 << kPe32IsoSubTileShiftXY);
    const int mapSubH = mapHeightTiles * (1 << kPe32IsoSubTileShiftXY);

    const int dx = pe32WrapToroidalSubDelta(cam.camSubX() - worldSubX, mapSubW);
    const int dy = pe32WrapToroidalSubDelta(cam.camSubY() - worldSubY, mapSubH);
    const int dz = cam.camSubZ() - worldSubZ;
    const int cyZ = cy + dz;

    switch (cam.rotation & 3u) {
    case 0u: // 0x004f81aa
        return {cx + dy - dx, cyZ - pe32TruncDiv2(dx + dy)};
    case 1u: // 0x004f81b4
        return {cx - dx - dy, cyZ + pe32TruncDiv2(dx - dy)};
    case 2u: // 0x004f81d3
        return {cx + dx - dy, cyZ + pe32TruncDiv2(dx + dy)};
    case 3u: // 0x004f81f3
    default:
        return {cx + dx + dy, cyZ - pe32TruncDiv2(dx - dy)};
    }
}

Pe32ScreenPoint pe32ProjectTileCenter(const Pe32IsoCamera& cam,
                                      int tileX,
                                      int tileY,
                                      int tileZ,
                                      int mapWidthTiles,
                                      int mapHeightTiles) {
    return pe32ProjectSubTile(cam,
                              tileX * (1 << kPe32IsoSubTileShiftXY) + kPe32IsoTileHalfSubXY,
                              tileY * (1 << kPe32IsoSubTileShiftXY) + kPe32IsoTileHalfSubXY,
                              tileZ * (1 << kPe32IsoSubTileShiftZ),
                              mapWidthTiles,
                              mapHeightTiles);
}

Pe32SubDeltaXY pe32UnprojectScreenToSubDelta(const Pe32IsoCamera& cam,
                                             int screenX,
                                             int screenY,
                                             int worldSubZ) {
    const int sx = screenX - cam.centerX();
    const int sy2 = 2 * (screenY - (cam.centerY() + (cam.camSubZ() - worldSubZ)));

    switch (cam.rotation & 3u) {
    case 0u:
        // sx = dy - dx, -sy2 = dx + dy
        return {pe32TruncDiv2(-sy2 - sx), pe32TruncDiv2(-sy2 + sx)};
    case 1u:
        // sx = -(dx + dy), sy2 = dx - dy
        return {pe32TruncDiv2(sy2 - sx), pe32TruncDiv2(-sx - sy2)};
    case 2u:
        // sx = dx - dy, sy2 = dx + dy
        return {pe32TruncDiv2(sy2 + sx), pe32TruncDiv2(sy2 - sx)};
    case 3u:
    default:
        // sx = dx + dy, -sy2 = dx - dy
        return {pe32TruncDiv2(sx - sy2), pe32TruncDiv2(sx + sy2)};
    }
}

Pe32IsoTileXY pe32PickTileAtZ(const Pe32IsoCamera& cam,
                              int screenX,
                              int screenY,
                              int tileZ,
                              int mapWidthTiles,
                              int mapHeightTiles) {
    const Pe32SubDeltaXY d = pe32UnprojectScreenToSubDelta(
        cam, screenX, screenY, tileZ * (1 << kPe32IsoSubTileShiftZ));
    const int worldSubX = cam.camSubX() - d.dx;
    const int worldSubY = cam.camSubY() - d.dy;

    const int mapSubW = mapWidthTiles * (1 << kPe32IsoSubTileShiftXY);
    const int mapSubH = mapHeightTiles * (1 << kPe32IsoSubTileShiftXY);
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
