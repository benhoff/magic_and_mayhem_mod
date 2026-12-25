#include "ambient_weather.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace mnm::render {
namespace {

constexpr int kMaxColourTileSize = 64;
constexpr float kTwoPi = 6.28318530717958647692f;

bool validCanvas(const Image& img) {
    return img.width > 0 && img.height > 0 &&
           img.pixels.size() == static_cast<std::size_t>(img.width) * static_cast<std::size_t>(img.height);
}

Rect resolveClip(const Image& canvas, const std::optional<Rect>& clip) {
    Rect r{0, 0, canvas.width, canvas.height};
    if (clip) {
        r.left = std::max(r.left, clip->left);
        r.top = std::max(r.top, clip->top);
        r.right = std::min(r.right, clip->right);
        r.bottom = std::min(r.bottom, clip->bottom);
    }
    return r;
}

bool validCompositeModeForColourRect(CompositeMode mode) {
    return mode == CompositeMode::copy || mode == CompositeMode::half ||
           mode == CompositeMode::quarterSource || mode == CompositeMode::quarterDestination ||
           mode == CompositeMode::additive;
}

std::uint32_t hash32(std::uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

float hashUnitFloat(std::uint32_t seed, std::uint32_t idx, std::uint32_t salt) {
    const std::uint32_t h = hash32(seed ^ (idx * 0x9e3779b9u) ^ (salt * 0x85ebca6bu));
    return static_cast<float>(h & 0x00ffffffu) / static_cast<float>(0x01000000u);
}

float wrapPositive(float value, float span) {
    if (!std::isfinite(value) || !std::isfinite(span) || span <= 0.0f)
        return 0.0f;
    float m = std::fmod(value, span);
    if (!std::isfinite(m))
        return 0.0f;
    if (m < 0.0f)
        m += span;
    if (m >= span)
        m = 0.0f;
    return m;
}

int safeRoundToInt(double value, int lo, int hi) {
    if (!std::isfinite(value))
        return lo;
    const double rounded = std::round(value);
    if (rounded <= static_cast<double>(lo))
        return lo;
    if (rounded >= static_cast<double>(hi))
        return hi;
    return static_cast<int>(rounded);
}

Rgb8 scaleRgb(Rgb8 c, float factor) {
    const float f = std::isfinite(factor) ? std::clamp(factor, 0.0f, 1.0f) : 0.0f;
    return {
        static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(c.r * f)), 0, 255)),
        static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(c.g * f)), 0, 255)),
        static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(c.b * f)), 0, 255)),
    };
}

Rgb8 lerpRgb(Rgb8 a, Rgb8 b, float t) {
    const float u = std::isfinite(t) ? std::clamp(t, 0.0f, 1.0f) : 0.0f;
    return {
        static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(a.r + (b.r - a.r) * u)), 0, 255)),
        static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(a.g + (b.g - a.g) * u)), 0, 255)),
        static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(a.b + (b.b - a.b) * u)), 0, 255)),
    };
}

std::size_t plotPixel(Image& canvas,
                      const Rect& clip,
                      int x,
                      int y,
                      Rgb8 color,
                      std::uint8_t alpha,
                      bool additive) {
    if (x < clip.left || x >= clip.right || y < clip.top || y >= clip.bottom || alpha == 0u)
        return 0u;
    const std::size_t idx =
        static_cast<std::size_t>(y) * static_cast<std::size_t>(canvas.width) + static_cast<std::size_t>(x);
    const std::uint32_t before = canvas.pixels[idx];
    const std::uint16_t after =
        additive ? blendRgb565Additive(before, color, alpha) : blendRgb565Alpha(before, color, alpha);
    canvas.pixels[idx] = after;
    return (after != before) ? 1u : 0u;
}

std::size_t plotNonZeroScratchPixel(Image& scratch,
                                    const Rect& clip,
                                    int x,
                                    int y,
                                    Rgb8 color,
                                    std::uint8_t weight,
                                    bool additive) {
    if (x < clip.left || x >= clip.right || y < clip.top || y >= clip.bottom || weight == 0u)
        return 0u;
    const std::size_t idx =
        static_cast<std::size_t>(y) * static_cast<std::size_t>(scratch.width) + static_cast<std::size_t>(x);
    const std::uint32_t before = scratch.pixels[idx];
    const std::uint16_t after =
        additive ? blendRgb565Additive(before, color, weight)
                 : (before == 0u ? packRgb565(scaleRgb(color, static_cast<float>(weight) / 255.0f))
                                 : blendRgb565Alpha(before, color, weight));
    // Preserve non-zero key when alpha/color produced a dark visible stroke.
    const std::uint16_t finalPx = (after == 0u && (color.r | color.g | color.b) != 0u) ? 1u : after;
    scratch.pixels[idx] = finalPx;
    return (finalPx != before) ? 1u : 0u;
}

// Partition non-zero scratch pixels into tightly-cropped <=64x64 ColourRectangle SceneDraws.
std::vector<SceneDraw> packScratchToSceneDraws(const Image& scratch,
                                               Rect viewport,
                                               CompositeMode mode) {
    std::vector<SceneDraw> draws;
    if (!validCanvas(scratch) || !validCompositeModeForColourRect(mode))
        return draws;

    for (int ty = 0; ty < scratch.height; ty += kMaxColourTileSize) {
        const int th = std::min(kMaxColourTileSize, scratch.height - ty);
        for (int tx = 0; tx < scratch.width; tx += kMaxColourTileSize) {
            const int tw = std::min(kMaxColourTileSize, scratch.width - tx);
            int minX = tw;
            int maxX = -1;
            int minY = th;
            int maxY = -1;
            for (int y = 0; y < th; ++y) {
                const std::size_t row =
                    static_cast<std::size_t>(ty + y) * static_cast<std::size_t>(scratch.width) +
                    static_cast<std::size_t>(tx);
                for (int x = 0; x < tw; ++x) {
                    if (scratch.pixels[row + static_cast<std::size_t>(x)] != 0u) {
                        minX = std::min(minX, x);
                        maxX = std::max(maxX, x);
                        minY = std::min(minY, y);
                        maxY = std::max(maxY, y);
                    }
                }
            }
            if (maxX < minX || maxY < minY)
                continue;

            const int cw = maxX - minX + 1;
            const int ch = maxY - minY + 1;
            Image tile;
            tile.width = cw;
            tile.height = ch;
            tile.pixels.resize(static_cast<std::size_t>(cw) * static_cast<std::size_t>(ch), 0u);
            for (int y = 0; y < ch; ++y) {
                const std::size_t srcRow =
                    static_cast<std::size_t>(ty + minY + y) * static_cast<std::size_t>(scratch.width) +
                    static_cast<std::size_t>(tx + minX);
                const std::size_t dstRow = static_cast<std::size_t>(y) * static_cast<std::size_t>(cw);
                std::copy_n(scratch.pixels.begin() + static_cast<std::ptrdiff_t>(srcRow), cw,
                            tile.pixels.begin() + static_cast<std::ptrdiff_t>(dstRow));
            }

            SceneDraw draw;
            draw.anchorX = viewport.left + tx + minX;
            draw.anchorY = viewport.top + ty + minY;
            draw.visible = true;
            draw.clip = true;
            draw.viewport = viewport;
            draw.composite.mode = mode;
            draw.colourRectangle = ColourRectangle{std::move(tile)};
            draws.push_back(std::move(draw));
        }
    }
    return draws;
}

std::size_t rasterizeWeatherInternal(Image& target,
                                     const WeatherConfig& config,
                                     float timeSeconds,
                                     float cameraX,
                                     float cameraY,
                                     const Rect& clip,
                                     bool scratchKeyedMode) {
    if (config.kind == WeatherKind::none || !std::isfinite(config.intensity) ||
        !std::isfinite(config.windX) || !std::isfinite(config.speedScale) ||
        !std::isfinite(timeSeconds) || !std::isfinite(cameraX) || !std::isfinite(cameraY)) {
        return 0u;
    }
    const float intensity = std::clamp(config.intensity, 0.0f, 1.0f);
    if (intensity <= 0.0f || config.speedScale <= 0.0f || config.maxParticles == 0u)
        return 0u;

    const int spanW = clip.right - clip.left;
    const int spanH = clip.bottom - clip.top;
    if (spanW <= 0 || spanH <= 0)
        return 0u;

    const std::uint32_t clampedCap = std::min<std::uint32_t>(config.maxParticles, 512u);
    const std::uint32_t count = std::max<std::uint32_t>(
        1u, static_cast<std::uint32_t>(std::lround(static_cast<float>(clampedCap) * intensity)));
    const float t = timeSeconds * config.speedScale;
    if (!std::isfinite(t))
        return 0u;
    const float fSpanW = static_cast<float>(spanW);
    const float fSpanH = static_cast<float>(spanH);
    const bool additive = (config.compositeMode == CompositeMode::additive ||
                           config.kind == WeatherKind::embers ||
                           config.kind == WeatherKind::fireflies);

    auto drawPx = [&](int x, int y, Rgb8 color, std::uint8_t weight) -> std::size_t {
        if (scratchKeyedMode)
            return plotNonZeroScratchPixel(target, clip, x, y, color, weight, additive);
        return plotPixel(target, clip, x, y, color, weight, additive);
    };

    std::size_t modified = 0u;
    for (std::uint32_t i = 0; i < count; ++i) {
        const float u0 = hashUnitFloat(config.seed, i, 1u);
        const float u1 = hashUnitFloat(config.seed, i, 2u);
        const float u2 = hashUnitFloat(config.seed, i, 3u);
        const float u3 = hashUnitFloat(config.seed, i, 4u);
        const float depth = 0.55f + 0.45f * u2; // Parallax depth factor [0.55, 1.0]

        switch (config.kind) {
        case WeatherKind::rain:
        case WeatherKind::heavyStorm: {
            const bool storm = (config.kind == WeatherKind::heavyStorm);
            const float fallSpeed = (storm ? 340.0f : 235.0f) * depth;
            const float driftSpeed = (storm ? 145.0f : 85.0f) * config.windX * depth;
            const float x = wrapPositive(u0 * fSpanW + driftSpeed * t - cameraX * depth, fSpanW);
            const float y = wrapPositive(u1 * fSpanH + fallSpeed * t - cameraY * depth, fSpanH);

            const int streakLen = storm ? (8 + static_cast<int>(u3 * 6.0f)) : (5 + static_cast<int>(u3 * 4.0f));
            const float rawSlopeX = (driftSpeed / std::max(1.0f, fallSpeed));
            const float slopeX = std::isfinite(rawSlopeX) ? std::clamp(rawSlopeX, -16.0f, 16.0f) : 0.0f;
            const Rgb8 col = lerpRgb(config.primaryColor, config.secondaryColor, u2);
            const std::uint8_t baseAlpha = storm ? 205u : 165u;

            for (int s = 0; s < streakLen; ++s) {
                const float frac = static_cast<float>(s) / static_cast<float>(std::max(1, streakLen - 1));
                const int px = safeRoundToInt(
                    static_cast<double>(clip.left) + static_cast<double>(x) - static_cast<double>(slopeX) * static_cast<double>(s),
                    clip.left - 1, clip.right);
                const int py = safeRoundToInt(
                    static_cast<double>(clip.top) + static_cast<double>(y) - static_cast<double>(s),
                    clip.top - 1, clip.bottom);
                const auto a = static_cast<std::uint8_t>(std::clamp(
                    static_cast<int>(std::lround(static_cast<float>(baseAlpha) * (1.0f - 0.55f * frac))), 32, 255));
                modified += drawPx(px, py, col, a);
            }
            // Occasional ground splash micro-ring when particle nears lower quarter of cycle.
            if (u3 > 0.72f && y > fSpanH * 0.78f) {
                const int cx = clip.left + static_cast<int>(std::lround(x));
                const int cy = clip.top + static_cast<int>(std::lround(y));
                modified += drawPx(cx - 2, cy, config.secondaryColor, 110u);
                modified += drawPx(cx + 2, cy, config.secondaryColor, 110u);
                modified += drawPx(cx, cy - 1, config.secondaryColor, 96u);
            }
            break;
        }
        case WeatherKind::snow: {
            const float fallSpeed = 36.0f * depth;
            const float flutter = std::sin(t * (1.5f + u3 * 1.4f) + u0 * kTwoPi) * 14.0f;
            const float x = wrapPositive(u0 * fSpanW + config.windX * 26.0f * t + flutter - cameraX * depth, fSpanW);
            const float y = wrapPositive(u1 * fSpanH + fallSpeed * t - cameraY * depth, fSpanH);
            const int cx = clip.left + static_cast<int>(std::lround(x));
            const int cy = clip.top + static_cast<int>(std::lround(y));
            const Rgb8 core = lerpRgb(config.primaryColor, config.secondaryColor, u2);
            modified += drawPx(cx, cy, core, 225u);
            modified += drawPx(cx + 1, cy, core, 175u);
            if (u2 > 0.45f) {
                modified += drawPx(cx, cy + 1, core, 165u);
                modified += drawPx(cx - 1, cy, config.primaryColor, 110u);
            }
            break;
        }
        case WeatherKind::mist: {
            // Fewer, wider soft horizontal fog wisps drifting slowly across marshes & valleys.
            if (i >= std::max<std::uint32_t>(4u, count / 4u))
                continue;
            const float driftX = (14.0f + 10.0f * u2) * (config.windX >= 0.0f ? 1.0f : -1.0f);
            const float bobY = std::sin(t * 0.45f + u3 * kTwoPi) * 4.0f;
            const float x = wrapPositive(u0 * fSpanW + driftX * t - cameraX * 0.6f, fSpanW);
            const float y = wrapPositive(u1 * fSpanH + bobY - cameraY * 0.6f, fSpanH);
            const int cx = clip.left + static_cast<int>(std::lround(x));
            const int cy = clip.top + static_cast<int>(std::lround(y));
            const int rx = 10 + static_cast<int>(u2 * 12.0f);
            const int ry = 3 + static_cast<int>(u3 * 4.0f);
            const Rgb8 tint = lerpRgb(config.primaryColor, config.secondaryColor, u3);
            for (int dy = -ry; dy <= ry; ++dy) {
                for (int dx = -rx; dx <= rx; ++dx) {
                    const float nx = static_cast<float>(dx) / static_cast<float>(rx);
                    const float ny = static_cast<float>(dy) / static_cast<float>(ry);
                    const float d2 = nx * nx + ny * ny;
                    if (d2 > 1.0f)
                        continue;
                    const float falloff = 1.0f - d2;
                    const auto a = static_cast<std::uint8_t>(std::clamp(
                        static_cast<int>(std::lround(falloff * 110.0f * intensity)), 12, 160));
                    modified += drawPx(cx + dx, cy + dy, tint, a);
                }
            }
            break;
        }
        case WeatherKind::embers: {
            const float riseSpeed = (28.0f + 34.0f * u2);
            const float curl = std::sin(t * (2.2f + u3 * 1.8f) + u0 * kTwoPi) * 10.0f;
            const float x = wrapPositive(u0 * fSpanW + config.windX * 22.0f * t + curl - cameraX * depth, fSpanW);
            const float y = wrapPositive(u1 * fSpanH - riseSpeed * t - cameraY * depth, fSpanH);
            const float rawPulse = 0.55f + 0.45f * std::sin(t * 5.0f + u3 * kTwoPi);
            const float pulse = std::isfinite(rawPulse) ? std::clamp(rawPulse, 0.0f, 1.0f) : 0.55f;
            const int cx = clip.left + static_cast<int>(std::lround(x));
            const int cy = clip.top + static_cast<int>(std::lround(y));
            const Rgb8 hot = lerpRgb(config.primaryColor, config.secondaryColor, pulse);
            const auto coreA = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(235.0f * pulse)), 64, 255));
            const auto haloA = static_cast<std::uint8_t>(coreA / 2u);
            modified += drawPx(cx, cy, hot, coreA);
            modified += drawPx(cx - 1, cy, config.primaryColor, haloA);
            modified += drawPx(cx + 1, cy, config.primaryColor, haloA);
            modified += drawPx(cx, cy + 1, config.primaryColor, haloA);
            break;
        }
        case WeatherKind::fireflies: {
            if (i >= std::max<std::uint32_t>(6u, count / 2u))
                continue;
            const float orbitX = std::sin(t * (0.9f + u2 * 0.8f) + u0 * kTwoPi) * 18.0f;
            const float orbitY = std::cos(t * (1.1f + u3 * 0.7f) + u1 * kTwoPi) * 10.0f;
            const float x = wrapPositive(u0 * fSpanW + orbitX - cameraX * depth, fSpanW);
            const float y = wrapPositive(u1 * fSpanH + orbitY - cameraY * depth, fSpanH);
            const float rawGlow = 0.5f + 0.5f * std::sin(t * (2.6f + u2 * 2.0f) + u3 * kTwoPi);
            const float glow = std::isfinite(rawGlow) ? std::clamp(rawGlow, 0.0f, 1.0f) : 0.0f;
            if (glow < 0.22f)
                continue;
            const int cx = clip.left + static_cast<int>(std::lround(x));
            const int cy = clip.top + static_cast<int>(std::lround(y));
            const auto coreA = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(240.0f * glow)), 40, 255));
            const auto haloA = static_cast<std::uint8_t>(coreA / 3u);
            modified += drawPx(cx, cy, config.secondaryColor, coreA);
            modified += drawPx(cx - 1, cy, config.primaryColor, haloA);
            modified += drawPx(cx + 1, cy, config.primaryColor, haloA);
            modified += drawPx(cx, cy - 1, config.primaryColor, haloA);
            modified += drawPx(cx, cy + 1, config.primaryColor, haloA);
            break;
        }
        case WeatherKind::none:
            break;
        }
    }
    return modified;
}

std::size_t rasterizeWaterLayerInternal(Image& target,
                                        const std::vector<WaterTileInstance>& waterTiles,
                                        float timeSeconds,
                                        const WaterSurfaceStyle& style,
                                        const Rect& clip,
                                        bool renderShimmer,
                                        bool renderFoam,
                                        bool scratchKeyedMode) {
    if (waterTiles.empty() || !std::isfinite(timeSeconds) ||
        !std::isfinite(style.waveSpeed) || !std::isfinite(style.shimmerDensity)) {
        return 0u;
    }
    const float density = std::clamp(style.shimmerDensity, 0.0f, 1.0f);
    const float phaseT = timeSeconds * style.waveSpeed;
    if (!std::isfinite(phaseT))
        return 0u;

    auto drawPx = [&](int x, int y, Rgb8 color, std::uint8_t weight, bool additive) -> std::size_t {
        if (scratchKeyedMode)
            return plotNonZeroScratchPixel(target, clip, x, y, color, weight, additive);
        return plotPixel(target, clip, x, y, color, weight, additive);
    };

    std::size_t modified = 0u;
    for (const auto& tile : waterTiles) {
        const int hw = std::clamp(tile.halfWidth, 4, 64);
        const int hh = std::clamp(tile.halfHeight, 2, 32);
        const std::int64_t rawMinX = static_cast<std::int64_t>(tile.screenX) - static_cast<std::int64_t>(hw);
        const std::int64_t rawMaxX = static_cast<std::int64_t>(tile.screenX) + static_cast<std::int64_t>(hw);
        const std::int64_t rawMinY = static_cast<std::int64_t>(tile.screenY) - static_cast<std::int64_t>(hh);
        const std::int64_t rawMaxY = static_cast<std::int64_t>(tile.screenY) + static_cast<std::int64_t>(hh);
        const std::int64_t clampedMinX = std::max<std::int64_t>(clip.left, rawMinX);
        const std::int64_t clampedMaxX = std::min<std::int64_t>(static_cast<std::int64_t>(clip.right) - 1, rawMaxX);
        const std::int64_t clampedMinY = std::max<std::int64_t>(clip.top, rawMinY);
        const std::int64_t clampedMaxY = std::min<std::int64_t>(static_cast<std::int64_t>(clip.bottom) - 1, rawMaxY);
        if (clampedMinX > clampedMaxX || clampedMinY > clampedMaxY)
            continue;
        const int minX = static_cast<int>(clampedMinX);
        const int maxX = static_cast<int>(clampedMaxX);
        const int minY = static_cast<int>(clampedMinY);
        const int maxY = static_cast<int>(clampedMaxY);

        const float invHw = 1.0f / static_cast<float>(hw);
        const float invHh = 1.0f / static_cast<float>(hh);
        const float worldPhaseX = static_cast<float>(tile.gridX) * 1.15f;
        const float worldPhaseY = static_cast<float>(tile.gridY) * 0.85f;
        const float rawShorePulse = 0.72f + 0.28f * std::sin(phaseT * 1.35f + worldPhaseX + worldPhaseY);
        const float shorePulse = std::isfinite(rawShorePulse) ? std::clamp(rawShorePulse, 0.0f, 1.0f) : 0.72f;

        for (int y = minY; y <= maxY; ++y) {
            const float ny = static_cast<float>(static_cast<std::int64_t>(y) - static_cast<std::int64_t>(tile.screenY)) * invHh; // [-1, 1]
            const float absNy = std::abs(ny);
            for (int x = minX; x <= maxX; ++x) {
                const float nx = static_cast<float>(static_cast<std::int64_t>(x) - static_cast<std::int64_t>(tile.screenX)) * invHw; // [-1, 1]
                const float diamond = std::abs(nx) + absNy;
                if (diamond > 1.0f)
                    continue;

                // 1. Animated shoreline foam hugging the cardinal isometric edges bordering dry land:
                //    North edge: upper-right (nx >= 0, ny <= 0)
                //    East edge:  lower-right (nx >= 0, ny >= 0)
                //    South edge: lower-left  (nx <= 0, ny >= 0)
                //    West edge:  upper-left  (nx <= 0, ny <= 0)
                if (renderFoam && style.enableShoreFoam && tile.shoreMask != WaterShoreMask::none) {
                    bool onShoreEdge = false;
                    if ((tile.shoreMask & WaterShoreMask::north) && nx >= 0.0f && ny <= 0.0f)
                        onShoreEdge = true;
                    if ((tile.shoreMask & WaterShoreMask::east) && nx >= 0.0f && ny >= 0.0f)
                        onShoreEdge = true;
                    if ((tile.shoreMask & WaterShoreMask::south) && nx <= 0.0f && ny >= 0.0f)
                        onShoreEdge = true;
                    if ((tile.shoreMask & WaterShoreMask::west) && nx <= 0.0f && ny <= 0.0f)
                        onShoreEdge = true;

                    const float foamBand = 0.76f + 0.06f * std::sin(phaseT * 2.1f + (nx - ny) * 5.0f);
                    if (onShoreEdge && diamond >= foamBand) {
                        const float edgeStrength =
                            std::clamp((diamond - foamBand) / std::max(0.05f, 1.0f - foamBand), 0.0f, 1.0f);
                        const auto a = static_cast<std::uint8_t>(
                            std::clamp(static_cast<int>(std::lround(215.0f * shorePulse * (0.45f + 0.55f * edgeStrength))), 40, 235));
                        modified += drawPx(x, y, style.foamColor, a, style.foamMode == CompositeMode::additive);
                        continue;
                    }
                }

                // 2. Spatially coherent traveling shimmer ripples & sparkling specular crests.
                if (renderShimmer && density > 0.0f) {
                    const float w1 = std::sin((nx * 3.2f + worldPhaseX) * 2.0f +
                                              (ny * 2.6f + worldPhaseY) * 1.5f + phaseT * 2.4f);
                    const float w2 = std::cos((nx * 2.1f - ny * 4.0f + worldPhaseY) * 2.2f - phaseT * 1.7f);
                    const float wave = 0.5f * (w1 + w2); // [-1, 1]
                    const float crestThreshold = 0.88f - 0.38f * density;
                    if (wave > crestThreshold) {
                        const float strength =
                            std::clamp((wave - crestThreshold) / std::max(0.05f, 1.0f - crestThreshold), 0.0f, 1.0f);
                        const float edgeFade = std::clamp((1.0f - diamond) * 3.5f, 0.25f, 1.0f);
                        const float depthAtten = tile.deepWater ? 0.78f : 1.0f;
                        const Rgb8 col = lerpRgb(style.causticTint, style.shimmerHighlight, strength);
                        const auto a = static_cast<std::uint8_t>(std::clamp(
                            static_cast<int>(std::lround(190.0f * strength * edgeFade * depthAtten)), 24, 220));
                        modified += drawPx(x, y, col, a, style.shimmerMode == CompositeMode::additive);
                    }
                }
            }
        }
    }
    return modified;
}

} // namespace

const char* weatherKindName(WeatherKind kind) {
    switch (kind) {
    case WeatherKind::none:       return "None";
    case WeatherKind::rain:       return "Rain";
    case WeatherKind::heavyStorm: return "Heavy Storm";
    case WeatherKind::snow:       return "Snow";
    case WeatherKind::mist:       return "Mist";
    case WeatherKind::embers:     return "Embers";
    case WeatherKind::fireflies:  return "Fireflies";
    }
    return "None";
}

WeatherConfig weatherPresetForRealm(std::uint32_t realmIndex, std::uint32_t localRegionId) {
    WeatherConfig cfg;
    cfg.seed = 104729u + realmIndex * 7919u + localRegionId * 353u;

    if (realmIndex == 0u) {
        // Celtic realm: Misty Marshes (6), Black Valley (5) & Joyous Garde (8) rain, woodland fireflies.
        if (localRegionId == 6u) {
            cfg.kind = WeatherKind::mist;
            cfg.intensity = 0.80f;
            cfg.windX = 0.25f;
            cfg.primaryColor = {170, 198, 192};
            cfg.secondaryColor = {214, 232, 224};
            cfg.compositeMode = CompositeMode::quarterSource;
        } else if (localRegionId == 5u || localRegionId == 8u) {
            cfg.kind = WeatherKind::rain;
            cfg.intensity = 0.70f;
            cfg.windX = -0.35f;
            cfg.primaryColor = {152, 188, 228};
            cfg.secondaryColor = {212, 234, 255};
            cfg.compositeMode = CompositeMode::half;
        } else {
            cfg.kind = WeatherKind::fireflies;
            cfg.intensity = 0.55f;
            cfg.primaryColor = {185, 225, 110};
            cfg.secondaryColor = {245, 255, 185};
            cfg.compositeMode = CompositeMode::additive;
        }
    } else if (realmIndex == 1u) {
        // Greek realm: Styx (6) & Hades (11) embers, Aegean Isles (2) clear, Olympus/Colchis fireflies/mist.
        if (localRegionId == 6u || localRegionId == 11u) {
            cfg.kind = WeatherKind::embers;
            cfg.intensity = 0.75f;
            cfg.windX = 0.20f;
            cfg.primaryColor = {245, 112, 28};
            cfg.secondaryColor = {255, 232, 132};
            cfg.compositeMode = CompositeMode::additive;
        } else if (localRegionId == 2u) {
            cfg.kind = WeatherKind::none;
            cfg.intensity = 0.0f;
        } else if (localRegionId == 8u || localRegionId == 9u) {
            cfg.kind = WeatherKind::mist;
            cfg.intensity = 0.50f;
            cfg.windX = 0.18f;
            cfg.primaryColor = {196, 212, 228};
            cfg.secondaryColor = {232, 240, 248};
            cfg.compositeMode = CompositeMode::quarterSource;
        } else {
            cfg.kind = WeatherKind::fireflies;
            cfg.intensity = 0.45f;
            cfg.primaryColor = {245, 212, 104};
            cfg.secondaryColor = {255, 246, 192};
            cfg.compositeMode = CompositeMode::additive;
        }
    } else {
        // Medieval realm: Dark Forest (2) & Mire (4) heavy storm, northern peaks (15) snow, Dinas Emrys (16) embers.
        if (localRegionId == 2u || localRegionId == 4u || localRegionId == 7u) {
            cfg.kind = WeatherKind::heavyStorm;
            cfg.intensity = 0.85f;
            cfg.windX = -0.55f;
            cfg.primaryColor = {148, 178, 220};
            cfg.secondaryColor = {216, 232, 252};
            cfg.compositeMode = CompositeMode::half;
        } else if (localRegionId == 15u || localRegionId == 11u) {
            cfg.kind = WeatherKind::snow;
            cfg.intensity = 0.72f;
            cfg.windX = -0.22f;
            cfg.primaryColor = {210, 226, 246};
            cfg.secondaryColor = {248, 252, 255};
            cfg.compositeMode = CompositeMode::half;
        } else if (localRegionId == 16u) {
            cfg.kind = WeatherKind::embers;
            cfg.intensity = 0.80f;
            cfg.windX = -0.15f;
            cfg.primaryColor = {255, 108, 32};
            cfg.secondaryColor = {255, 240, 156};
            cfg.compositeMode = CompositeMode::additive;
        } else {
            cfg.kind = WeatherKind::rain;
            cfg.intensity = 0.50f;
            cfg.windX = -0.30f;
            cfg.primaryColor = {160, 194, 232};
            cfg.secondaryColor = {218, 236, 252};
            cfg.compositeMode = CompositeMode::half;
        }
    }
    return cfg;
}

std::size_t renderAmbientWeather(Image& canvas,
                                 const WeatherConfig& config,
                                 float timeSeconds,
                                 float cameraX,
                                 float cameraY,
                                 const std::optional<Rect>& clip) {
    if (!validCanvas(canvas))
        return 0u;
    const Rect effectiveClip = resolveClip(canvas, clip);
    if (effectiveClip.right <= effectiveClip.left || effectiveClip.bottom <= effectiveClip.top)
        return 0u;
    return rasterizeWeatherInternal(canvas, config, timeSeconds, cameraX, cameraY, effectiveClip, false);
}

std::vector<SceneDraw> emitAmbientWeatherDraws(const WeatherConfig& config,
                                               Rect viewport,
                                               float timeSeconds,
                                               float cameraX,
                                               float cameraY) {
    if (viewport.left < 0 || viewport.top < 0 ||
        viewport.right <= viewport.left || viewport.bottom <= viewport.top ||
        config.kind == WeatherKind::none) {
        return {};
    }
    const int width = viewport.right - viewport.left;
    const int height = viewport.bottom - viewport.top;
    if (static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) > maxRendererSurfacePixels)
        return {};

    CompositeMode mode = config.compositeMode;
    if (!validCompositeModeForColourRect(mode))
        mode = CompositeMode::half;

    // Sparse glowing motes (fireflies, embers) must never repeat in a tiled
    // 192x192 screen grid: emit individual non-repeating micro-sprites directly
    // across the full viewport.
    if (config.kind == WeatherKind::fireflies || config.kind == WeatherKind::embers) {
        if (!std::isfinite(config.intensity) || !std::isfinite(config.windX) ||
            !std::isfinite(cameraX) || !std::isfinite(cameraY) ||
            config.intensity <= 0.0f || config.maxParticles == 0u) {
            return {};
        }
        const float intensity = std::clamp(config.intensity, 0.0f, 1.0f);
        const std::uint32_t clampedCap = std::min<std::uint32_t>(config.maxParticles, 512u);
        const std::uint32_t rawCount =
            static_cast<std::uint32_t>(std::lround(static_cast<float>(clampedCap) * intensity));
        const std::uint32_t count = std::min<std::uint32_t>(rawCount, 256u);
        const std::uint32_t limit =
            config.kind == WeatherKind::fireflies ? std::max<std::uint32_t>(6u, count / 2u) : count;
        const float fSpanW = static_cast<float>(width);
        const float fSpanH = static_cast<float>(height);
        const float t = std::isfinite(timeSeconds) ? timeSeconds : 0.0f;
        std::vector<SceneDraw> draws;
        draws.reserve(limit);
        for (std::uint32_t i = 0; i < limit; ++i) {
            const float u0 = hashUnitFloat(config.seed, i, 1u);
            const float u1 = hashUnitFloat(config.seed, i, 2u);
            const float u2 = hashUnitFloat(config.seed, i, 3u);
            const float u3 = hashUnitFloat(config.seed, i, 4u);
            const float depth = 0.55f + 0.45f * u2;
            int cx = 0;
            int cy = 0;
            Rgb8 coreCol = config.secondaryColor;
            Rgb8 haloCol = config.primaryColor;
            std::uint8_t coreA = 0u;
            std::uint8_t haloA = 0u;
            if (config.kind == WeatherKind::fireflies) {
                const float orbitX = std::sin(t * (0.9f + u2 * 0.8f) + u0 * kTwoPi) * 18.0f;
                const float orbitY = std::cos(t * (1.1f + u3 * 0.7f) + u1 * kTwoPi) * 10.0f;
                const float x = wrapPositive(u0 * fSpanW + orbitX - cameraX * depth, fSpanW);
                const float y = wrapPositive(u1 * fSpanH + orbitY - cameraY * depth, fSpanH);
                const float rawGlow = 0.5f + 0.5f * std::sin(t * (2.6f + u2 * 2.0f) + u3 * kTwoPi);
                const float glow = std::isfinite(rawGlow) ? std::clamp(rawGlow, 0.0f, 1.0f) : 0.0f;
                if (glow < 0.22f)
                    continue;
                cx = viewport.left + static_cast<int>(std::lround(x));
                cy = viewport.top + static_cast<int>(std::lround(y));
                coreA = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(240.0f * glow)), 40, 255));
                haloA = static_cast<std::uint8_t>(coreA / 3u);
            } else {
                const float riseSpeed = (28.0f + 34.0f * u2);
                const float curl = std::sin(t * (2.2f + u3 * 1.8f) + u0 * kTwoPi) * 10.0f;
                const float x = wrapPositive(u0 * fSpanW + config.windX * 22.0f * t + curl - cameraX * depth, fSpanW);
                const float y = wrapPositive(u1 * fSpanH - riseSpeed * t - cameraY * depth, fSpanH);
                const float rawPulse = 0.55f + 0.45f * std::sin(t * 5.0f + u3 * kTwoPi);
                const float pulse = std::isfinite(rawPulse) ? std::clamp(rawPulse, 0.0f, 1.0f) : 0.55f;
                cx = viewport.left + static_cast<int>(std::lround(x));
                cy = viewport.top + static_cast<int>(std::lround(y));
                coreCol = lerpRgb(config.primaryColor, config.secondaryColor, pulse);
                coreA = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(235.0f * pulse)), 64, 255));
                haloA = static_cast<std::uint8_t>(coreA / 2u);
            }
            const int x0 = std::max(viewport.left, cx - 1);
            const int y0 = std::max(viewport.top, cy - 1);
            const int x1 = std::min(viewport.right, cx + 2);
            const int y1 = std::min(viewport.bottom, cy + 2);
            const int pw = x1 - x0;
            const int ph = y1 - y0;
            if (pw <= 0 || ph <= 0)
                continue;
            Image patch;
            patch.width = pw;
            patch.height = ph;
            patch.pixels.assign(static_cast<std::size_t>(pw) * static_cast<std::size_t>(ph), 0u);
            auto setPt = [&](int px, int py, Rgb8 c, std::uint8_t w) {
                if (px < x0 || px >= x1 || py < y0 || py >= y1 || w == 0u)
                    return;
                const float f = static_cast<float>(w) / 255.0f;
                const Rgb8 sc = scaleRgb(c, f);
                const std::uint16_t p = packRgb565(sc);
                patch.pixels[static_cast<std::size_t>(py - y0) * static_cast<std::size_t>(pw) +
                             static_cast<std::size_t>(px - x0)] = p;
            };
            setPt(cx, cy, coreCol, coreA);
            setPt(cx - 1, cy, haloCol, haloA);
            setPt(cx + 1, cy, haloCol, haloA);
            setPt(cx, cy + 1, haloCol, haloA);
            if (config.kind == WeatherKind::fireflies)
                setPt(cx, cy - 1, haloCol, haloA);
            SceneDraw d;
            d.anchorX = x0;
            d.anchorY = y0;
            d.viewport = viewport;
            d.clip = true;
            d.visible = true;
            d.composite.mode = mode;
            d.colourRectangle = ColourRectangle{std::move(patch)};
            draws.push_back(std::move(d));
        }
        return draws;
    }

    // Rasterize weather onto a compact <=192x192 seamless wrapping tile and
    // stagger repeated rows horizontally by a coprime stride so large viewports
    // never show a rigid repeating dot grid while staying atlas-friendly.
    constexpr int kWeatherPatternSize = 192;
    const int patternW = std::min(width, kWeatherPatternSize);
    const int patternH = std::min(height, kWeatherPatternSize);

    WeatherConfig patternCfg = config;
    if (patternW < width || patternH < height) {
        const double areaRatio =
            (static_cast<double>(patternW) * static_cast<double>(patternH)) /
            (static_cast<double>(width) * static_cast<double>(height));
        const auto scaled = static_cast<std::uint32_t>(
            std::lround(static_cast<double>(config.maxParticles) * areaRatio * 1.35));
        patternCfg.maxParticles = std::clamp<std::uint32_t>(scaled, 16u, config.maxParticles);
    }

    Image scratch;
    scratch.width = patternW;
    scratch.height = patternH;
    scratch.pixels.assign(static_cast<std::size_t>(patternW) * static_cast<std::size_t>(patternH), 0u);

    const Rect localClip{0, 0, patternW, patternH};
    if (rasterizeWeatherInternal(scratch, patternCfg, timeSeconds, cameraX, cameraY, localClip, true) == 0u)
        return {};

    auto protoDraws = packScratchToSceneDraws(scratch, {0, 0, patternW, patternH}, mode);
    if (protoDraws.empty())
        return {};

    if (patternW == width && patternH == height) {
        for (auto& d : protoDraws) {
            d.anchorX += viewport.left;
            d.anchorY += viewport.top;
            d.viewport = viewport;
        }
        return protoDraws;
    }

    std::vector<SceneDraw> draws;
    const int tilesX = (width + patternW - 1) / patternW + 1;
    const int tilesY = (height + patternH - 1) / patternH;
    draws.reserve(static_cast<std::size_t>(tilesX * tilesY) * protoDraws.size());

    int rowIndex = 0;
    for (int oy = 0; oy < height; oy += patternH, ++rowIndex) {
        const int rowShift = (patternW > 0) ? ((rowIndex * 73) % patternW) : 0;
        for (int ox = -rowShift; ox < width; ox += patternW) {
            for (const auto& proto : protoDraws) {
                const int rawAx = viewport.left + ox + proto.anchorX;
                const int rawAy = viewport.top + oy + proto.anchorY;
                const auto& src = proto.colourRectangle->pixels;
                const int clipL = std::max(viewport.left, rawAx);
                const int clipT = std::max(viewport.top, rawAy);
                const int clipR = std::min(viewport.right, rawAx + src.width);
                const int clipB = std::min(viewport.bottom, rawAy + src.height);
                const int maxW = clipR - clipL;
                const int maxH = clipB - clipT;
                if (maxW <= 0 || maxH <= 0)
                    continue;
                const int srcOffX = clipL - rawAx;
                const int srcOffY = clipT - rawAy;

                if (srcOffX == 0 && srcOffY == 0 && maxW == src.width && maxH == src.height) {
                    SceneDraw d = proto;
                    d.anchorX = clipL;
                    d.anchorY = clipT;
                    d.viewport = viewport;
                    draws.push_back(std::move(d));
                } else {
                    bool anyNonZero = false;
                    Image cropped;
                    cropped.width = maxW;
                    cropped.height = maxH;
                    cropped.pixels.resize(static_cast<std::size_t>(maxW) * static_cast<std::size_t>(maxH), 0u);
                    for (int y = 0; y < maxH; ++y) {
                        const std::size_t sRow =
                            static_cast<std::size_t>(srcOffY + y) * static_cast<std::size_t>(src.width) +
                            static_cast<std::size_t>(srcOffX);
                        const std::size_t dRow = static_cast<std::size_t>(y) * static_cast<std::size_t>(maxW);
                        for (int x = 0; x < maxW; ++x) {
                            const std::uint32_t px = src.pixels[sRow + static_cast<std::size_t>(x)];
                            cropped.pixels[dRow + static_cast<std::size_t>(x)] = px;
                            if (px != 0u)
                                anyNonZero = true;
                        }
                    }
                    if (!anyNonZero)
                        continue;
                    SceneDraw d;
                    d.anchorX = clipL;
                    d.anchorY = clipT;
                    d.visible = true;
                    d.clip = true;
                    d.viewport = viewport;
                    d.composite.mode = mode;
                    d.colourRectangle = ColourRectangle{std::move(cropped)};
                    draws.push_back(std::move(d));
                }
            }
        }
    }
    return draws;
}

std::uint8_t computeWaterShoreMask(int mapWidth,
                                   int mapHeight,
                                   const std::vector<std::uint8_t>& isWaterGrid,
                                   int x,
                                   int y) {
    if (mapWidth <= 0 || mapHeight <= 0 ||
        isWaterGrid.size() != static_cast<std::size_t>(mapWidth) * static_cast<std::size_t>(mapHeight)) {
        return WaterShoreMask::none;
    }
    if (x < 0 || x >= mapWidth || y < 0 || y >= mapHeight)
        return WaterShoreMask::none;

    auto isDry = [&](int nx, int ny) -> bool {
        if (nx < 0 || nx >= mapWidth || ny < 0 || ny >= mapHeight)
            return false; // Map border treated as open water
        return isWaterGrid[static_cast<std::size_t>(ny) * static_cast<std::size_t>(mapWidth) +
                           static_cast<std::size_t>(nx)] == 0u;
    };

    if (isDry(x, y))
        return WaterShoreMask::none;

    std::uint8_t mask = WaterShoreMask::none;
    if (isDry(x, y - 1))
        mask |= WaterShoreMask::north;
    if (isDry(x + 1, y))
        mask |= WaterShoreMask::east;
    if (isDry(x, y + 1))
        mask |= WaterShoreMask::south;
    if (isDry(x - 1, y))
        mask |= WaterShoreMask::west;
    return mask;
}

std::size_t renderWaterEffects(Image& canvas,
                               const std::vector<WaterTileInstance>& waterTiles,
                               float timeSeconds,
                               const WaterSurfaceStyle& style,
                               const std::optional<Rect>& clip) {
    if (!validCanvas(canvas))
        return 0u;
    const Rect effectiveClip = resolveClip(canvas, clip);
    if (effectiveClip.right <= effectiveClip.left || effectiveClip.bottom <= effectiveClip.top)
        return 0u;
    return rasterizeWaterLayerInternal(
        canvas, waterTiles, timeSeconds, style, effectiveClip, true, true, false);
}

std::vector<SceneDraw> emitWaterSurfaceDraws(const std::vector<WaterTileInstance>& waterTiles,
                                             Rect viewport,
                                             float timeSeconds,
                                             const WaterSurfaceStyle& style) {
    if (viewport.left < 0 || viewport.top < 0 ||
        viewport.right <= viewport.left || viewport.bottom <= viewport.top || waterTiles.empty())
        return {};
    const int width = viewport.right - viewport.left;
    const int height = viewport.bottom - viewport.top;
    if (static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) > maxRendererSurfacePixels)
        return {};

    // Compute tight bounding box of water tiles clipped to viewport to avoid
    // allocating and scanning full-viewport scratch surfaces.
    std::int64_t minX = viewport.right;
    std::int64_t minY = viewport.bottom;
    std::int64_t maxX = viewport.left;
    std::int64_t maxY = viewport.top;
    for (const auto& tile : waterTiles) {
        if (tile.halfWidth <= 0 || tile.halfHeight <= 0)
            continue;
        const std::int64_t hw = std::clamp(tile.halfWidth, 4, 64);
        const std::int64_t hh = std::clamp(tile.halfHeight, 2, 32);
        minX = std::min(minX, static_cast<std::int64_t>(tile.screenX) - hw - 2);
        minY = std::min(minY, static_cast<std::int64_t>(tile.screenY) - hh - 2);
        maxX = std::max(maxX, static_cast<std::int64_t>(tile.screenX) + hw + 2);
        maxY = std::max(maxY, static_cast<std::int64_t>(tile.screenY) + hh + 2);
    }
    const Rect bbox{
        static_cast<int>(std::clamp<std::int64_t>(minX, viewport.left, viewport.right)),
        static_cast<int>(std::clamp<std::int64_t>(minY, viewport.top, viewport.bottom)),
        static_cast<int>(std::clamp<std::int64_t>(maxX, viewport.left, viewport.right)),
        static_cast<int>(std::clamp<std::int64_t>(maxY, viewport.top, viewport.bottom)),
    };
    const int bw = bbox.right - bbox.left;
    const int bh = bbox.bottom - bbox.top;
    if (bw <= 0 || bh <= 0)
        return {};

    std::vector<WaterTileInstance> localTiles;
    localTiles.reserve(waterTiles.size());
    for (const auto& tile : waterTiles) {
        if (tile.halfWidth <= 0 || tile.halfHeight <= 0)
            continue;
        const std::int64_t hw = std::clamp(tile.halfWidth, 4, 64);
        const std::int64_t hh = std::clamp(tile.halfHeight, 2, 32);
        const std::int64_t lx = static_cast<std::int64_t>(tile.screenX) - static_cast<std::int64_t>(bbox.left);
        const std::int64_t ly = static_cast<std::int64_t>(tile.screenY) - static_cast<std::int64_t>(bbox.top);
        if (lx + hw < 0 || lx - hw >= bw || ly + hh < 0 || ly - hh >= bh)
            continue;
        WaterTileInstance local = tile;
        local.screenX = static_cast<int>(lx);
        local.screenY = static_cast<int>(ly);
        localTiles.push_back(local);
    }
    if (localTiles.empty())
        return {};

    const Rect localClip{0, 0, bw, bh};
    const CompositeMode shimmerMode =
        validCompositeModeForColourRect(style.shimmerMode) ? style.shimmerMode : CompositeMode::additive;
    const CompositeMode foamMode =
        validCompositeModeForColourRect(style.foamMode) ? style.foamMode : CompositeMode::half;

    auto packWithViewport = [&](const Image& scratch, CompositeMode mode) {
        auto packed = packScratchToSceneDraws(scratch, bbox, mode);
        for (auto& d : packed)
            d.viewport = viewport;
        return packed;
    };

    // Single-pass merge when shimmer & shore foam share the same composite mode.
    if (style.enableShoreFoam && shimmerMode == foamMode) {
        Image scratch;
        scratch.width = bw;
        scratch.height = bh;
        scratch.pixels.assign(static_cast<std::size_t>(bw) * static_cast<std::size_t>(bh), 0u);
        if (rasterizeWaterLayerInternal(
                scratch, localTiles, timeSeconds, style, localClip, true, true, true) > 0u) {
            return packWithViewport(scratch, shimmerMode);
        }
        return {};
    }

    std::vector<SceneDraw> draws;
    // Pass 1: Animated water shimmer highlights (additive by default).
    {
        Image scratch;
        scratch.width = bw;
        scratch.height = bh;
        scratch.pixels.assign(static_cast<std::size_t>(bw) * static_cast<std::size_t>(bh), 0u);
        if (rasterizeWaterLayerInternal(
                scratch, localTiles, timeSeconds, style, localClip, true, false, true) > 0u) {
            auto shimmerDraws = packWithViewport(scratch, shimmerMode);
            draws.insert(draws.end(), std::make_move_iterator(shimmerDraws.begin()),
                         std::make_move_iterator(shimmerDraws.end()));
        }
    }

    // Pass 2: Animated shoreline foam bands (half-alpha by default).
    if (style.enableShoreFoam) {
        Image scratch;
        scratch.width = bw;
        scratch.height = bh;
        scratch.pixels.assign(static_cast<std::size_t>(bw) * static_cast<std::size_t>(bh), 0u);
        if (rasterizeWaterLayerInternal(
                scratch, localTiles, timeSeconds, style, localClip, false, true, true) > 0u) {
            auto foamDraws = packWithViewport(scratch, foamMode);
            draws.insert(draws.end(), std::make_move_iterator(foamDraws.begin()),
                         std::make_move_iterator(foamDraws.end()));
        }
    }

    return draws;
}

std::vector<SceneDraw> emitAmbientEnvironmentDraws(const WeatherConfig& weather,
                                                   const std::vector<WaterTileInstance>& waterTiles,
                                                   Rect viewport,
                                                   float timeSeconds,
                                                   float cameraX,
                                                   float cameraY,
                                                   const WaterSurfaceStyle& waterStyle) {
    auto draws = emitWaterSurfaceDraws(waterTiles, viewport, timeSeconds, waterStyle);
    auto weatherDraws = emitAmbientWeatherDraws(weather, viewport, timeSeconds, cameraX, cameraY);
    draws.insert(draws.end(), std::make_move_iterator(weatherDraws.begin()),
                 std::make_move_iterator(weatherDraws.end()));
    return draws;
}

} // namespace mnm::render
