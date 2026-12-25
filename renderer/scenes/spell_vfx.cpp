#include "spell_vfx.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace mnm::render {
namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;
constexpr int kMaxColourTileSize = 64;

bool validCanvas(const Image& canvas) {
    if (canvas.width <= 0 || canvas.height <= 0)
        return false;
    const auto expected = static_cast<std::size_t>(canvas.width) * static_cast<std::size_t>(canvas.height);
    return canvas.pixels.size() == expected;
}

Rect resolveClip(const Image& canvas, const std::optional<Rect>& clip) {
    Rect bounds{0, 0, canvas.width, canvas.height};
    if (!clip)
        return bounds;
    bounds.left = std::max(bounds.left, clip->left);
    bounds.top = std::max(bounds.top, clip->top);
    bounds.right = std::min(bounds.right, clip->right);
    bounds.bottom = std::min(bounds.bottom, clip->bottom);
    return bounds;
}

bool emptyRect(const Rect& r) {
    return r.left >= r.right || r.top >= r.bottom;
}

int clampFloorToInt(double value, int lo, int hi) {
    if (!std::isfinite(value))
        return lo;
    const double floored = std::floor(value);
    if (floored <= static_cast<double>(lo))
        return lo;
    if (floored >= static_cast<double>(hi))
        return hi;
    return static_cast<int>(floored);
}

int clampCeilToInt(double value, int lo, int hi) {
    if (!std::isfinite(value))
        return hi;
    const double ceiled = std::ceil(value);
    if (ceiled <= static_cast<double>(lo))
        return lo;
    if (ceiled >= static_cast<double>(hi))
        return hi;
    return static_cast<int>(ceiled);
}

std::uint8_t safeRoundToU8(float value) {
    if (!std::isfinite(value) || value <= 0.0f)
        return 0u;
    if (value >= 255.0f)
        return 255u;
    return static_cast<std::uint8_t>(std::lround(value));
}

std::uint32_t nextXorshift(std::uint32_t& state) {
    std::uint32_t x = state ? state : 0x9e3779b9u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    state = x ? x : 1u;
    return state;
}

float randSigned(std::uint32_t& state) {
    const std::uint32_t bits = nextXorshift(state) & 0x00ffffffu;
    return (static_cast<float>(bits) / static_cast<float>(0x00800000u)) - 1.0f;
}

Rgb8 lerpRgb(Rgb8 a, Rgb8 b, float t) {
    const float u = std::isfinite(t) ? std::clamp(t, 0.0f, 1.0f) : 0.0f;
    return Rgb8{
        safeRoundToU8(static_cast<float>(a.r) + (static_cast<float>(b.r) - static_cast<float>(a.r)) * u),
        safeRoundToU8(static_cast<float>(a.g) + (static_cast<float>(b.g) - static_cast<float>(a.g)) * u),
        safeRoundToU8(static_cast<float>(a.b) + (static_cast<float>(b.b) - static_cast<float>(a.b)) * u),
    };
}

float pointToSegmentDistance(float px, float py, float ax, float ay, float bx, float by, float& outT) {
    const double abx = static_cast<double>(bx) - static_cast<double>(ax);
    const double aby = static_cast<double>(by) - static_cast<double>(ay);
    const double lenSq = abx * abx + aby * aby;
    if (!std::isfinite(lenSq) || lenSq <= 1e-6) {
        outT = 0.0f;
        return static_cast<float>(std::hypot(static_cast<double>(px) - static_cast<double>(ax),
                                             static_cast<double>(py) - static_cast<double>(ay)));
    }
    const double dot = (static_cast<double>(px) - static_cast<double>(ax)) * abx +
                       (static_cast<double>(py) - static_cast<double>(ay)) * aby;
    const double t = std::isfinite(dot) ? std::clamp(dot / lenSq, 0.0, 1.0) : 0.0;
    outT = static_cast<float>(t);
    const double cx = static_cast<double>(ax) + abx * t;
    const double cy = static_cast<double>(ay) + aby * t;
    return static_cast<float>(std::hypot(static_cast<double>(px) - cx,
                                         static_cast<double>(py) - cy));
}

void writePixel(Image& canvas, int x, int y, Rgb8 src, std::uint8_t weight, bool additive, std::size_t& touched) {
    if (weight == 0)
        return;
    auto& dst = canvas.pixels[static_cast<std::size_t>(y) * static_cast<std::size_t>(canvas.width) + static_cast<std::size_t>(x)];
    const std::uint32_t next = additive ? blendRgb565Additive(dst, src, weight)
                                        : blendRgb565Alpha(dst, src, weight);
    if (next != (dst & 0xffffu)) {
        dst = next;
        ++touched;
    }
}

void drawSoftDisc(Image& canvas,
                  const Rect& bounds,
                  float cx,
                  float cy,
                  float radius,
                  Rgb8 color,
                  std::uint8_t intensity,
                  bool additive,
                  std::size_t& touched) {
    if (!std::isfinite(cx) || !std::isfinite(cy) || !std::isfinite(radius) || radius <= 0.0f || intensity == 0)
        return;
    const double dcx = static_cast<double>(cx);
    const double dcy = static_cast<double>(cy);
    const double dr = static_cast<double>(radius);
    const int minX = clampFloorToInt(dcx - dr - 1.0, bounds.left, bounds.right);
    const int maxX = clampCeilToInt(dcx + dr + 1.0, bounds.left - 1, bounds.right - 1);
    const int minY = clampFloorToInt(dcy - dr - 1.0, bounds.top, bounds.bottom);
    const int maxY = clampCeilToInt(dcy + dr + 1.0, bounds.top - 1, bounds.bottom - 1);
    for (int y = minY; y <= maxY; ++y) {
        const float dy = (static_cast<float>(y) + 0.5f) - cy;
        for (int x = minX; x <= maxX; ++x) {
            const float dx = (static_cast<float>(x) + 0.5f) - cx;
            const float d = std::hypot(dx, dy);
            if (!std::isfinite(d) || d >= radius)
                continue;
            const float falloff = 1.0f - (d / radius);
            const auto weight = safeRoundToU8(falloff * falloff * static_cast<float>(intensity));
            writePixel(canvas, x, y, color, weight, additive, touched);
        }
    }
}

} // namespace

std::uint16_t packRgb565(Rgb8 color) {
    const auto r = static_cast<std::uint16_t>((color.r >> 3) & 0x1fu);
    const auto g = static_cast<std::uint16_t>((color.g >> 2) & 0x3fu);
    const auto b = static_cast<std::uint16_t>((color.b >> 3) & 0x1fu);
    return static_cast<std::uint16_t>((r << 11) | (g << 5) | b);
}

Rgb8 unpackRgb565(std::uint32_t pixel) {
    const auto r5 = static_cast<std::uint8_t>((pixel >> 11) & 0x1fu);
    const auto g6 = static_cast<std::uint8_t>((pixel >> 5) & 0x3fu);
    const auto b5 = static_cast<std::uint8_t>(pixel & 0x1fu);
    return Rgb8{
        static_cast<std::uint8_t>((r5 << 3) | (r5 >> 2)),
        static_cast<std::uint8_t>((g6 << 2) | (g6 >> 4)),
        static_cast<std::uint8_t>((b5 << 3) | (b5 >> 2)),
    };
}

std::uint16_t blendRgb565Alpha(std::uint32_t dstPixel, Rgb8 src, std::uint8_t alpha) {
    if (alpha == 0)
        return static_cast<std::uint16_t>(dstPixel & 0xffffu);
    if (alpha == 255)
        return packRgb565(src);
    const Rgb8 dst = unpackRgb565(dstPixel);
    const unsigned a = alpha;
    const unsigned inv = 255u - a;
    return packRgb565(Rgb8{
        static_cast<std::uint8_t>((unsigned(src.r) * a + unsigned(dst.r) * inv + 127u) / 255u),
        static_cast<std::uint8_t>((unsigned(src.g) * a + unsigned(dst.g) * inv + 127u) / 255u),
        static_cast<std::uint8_t>((unsigned(src.b) * a + unsigned(dst.b) * inv + 127u) / 255u),
    });
}

std::uint16_t blendRgb565Additive(std::uint32_t dstPixel, Rgb8 src, std::uint8_t intensity) {
    if (intensity == 0)
        return static_cast<std::uint16_t>(dstPixel & 0xffffu);
    const Rgb8 dst = unpackRgb565(dstPixel);
    const unsigned addR = (unsigned(src.r) * unsigned(intensity) + 127u) / 255u;
    const unsigned addG = (unsigned(src.g) * unsigned(intensity) + 127u) / 255u;
    const unsigned addB = (unsigned(src.b) * unsigned(intensity) + 127u) / 255u;
    return packRgb565(Rgb8{
        static_cast<std::uint8_t>(std::min(255u, unsigned(dst.r) + addR)),
        static_cast<std::uint8_t>(std::min(255u, unsigned(dst.g) + addG)),
        static_cast<std::uint8_t>(std::min(255u, unsigned(dst.b) + addB)),
    });
}

VfxGroundRing makeHazardRing(float cx, float cy, float rx, float ry, Rgb8 rim, Rgb8 fill, float phase) {
    VfxGroundRing r;
    r.centerX = cx;
    r.centerY = cy;
    r.radiusX = rx;
    r.radiusY = ry;
    r.thickness = 2.5f;
    r.rimColor = rim;
    r.fillColor = fill;
    r.rimAlpha = 215;
    r.fillAlpha = 96;
    r.additive = true;
    r.style = VfxRingStyle::hazardFill;
    r.phase = phase;
    return r;
}

VfxGroundRing makeTotemRing(float cx, float cy, float rx, float ry, Rgb8 rim, float phase) {
    VfxGroundRing r;
    r.centerX = cx;
    r.centerY = cy;
    r.radiusX = rx;
    r.radiusY = ry;
    r.thickness = 2.0f;
    r.rimColor = rim;
    r.fillColor = rim;
    r.rimAlpha = 210;
    r.fillAlpha = 44;
    r.additive = true;
    r.style = VfxRingStyle::dashed;
    r.phase = phase;
    return r;
}

VfxGroundRing makeCastWindupRing(float cx, float cy, float rx, float ry, float progress, Rgb8 auraColor) {
    const float p = std::isfinite(progress) ? std::clamp(progress, 0.0f, 1.0f) : 0.0f;
    VfxGroundRing r;
    r.centerX = cx;
    r.centerY = cy;
    r.radiusX = rx * (0.65f + 0.35f * p);
    r.radiusY = ry * (0.65f + 0.35f * p);
    r.thickness = 2.0f + 1.5f * p;
    r.rimColor = auraColor;
    r.fillColor = auraColor;
    r.rimAlpha = safeRoundToU8(140.0f + 115.0f * p);
    r.fillAlpha = safeRoundToU8(24.0f + 56.0f * p);
    r.additive = true;
    r.style = VfxRingStyle::pulsingAura;
    r.phase = p;
    return r;
}

std::size_t drawGroundRing(Image& canvas,
                           const VfxGroundRing& ring,
                           const std::optional<Rect>& clip) {
    if (!validCanvas(canvas))
        return 0;
    if (!std::isfinite(ring.centerX) || !std::isfinite(ring.centerY) ||
        !std::isfinite(ring.radiusX) || !std::isfinite(ring.radiusY) ||
        !std::isfinite(ring.thickness) || !std::isfinite(ring.phase) ||
        ring.radiusX <= 0.5f || ring.radiusY <= 0.5f || ring.thickness <= 0.0f) {
        return 0;
    }

    const Rect bounds = resolveClip(canvas, clip);
    if (emptyRect(bounds))
        return 0;

    const double pad = static_cast<double>(ring.thickness) + 2.0;
    const int minX = clampFloorToInt(static_cast<double>(ring.centerX) - static_cast<double>(ring.radiusX) - pad,
                                     bounds.left, bounds.right);
    const int maxX = clampCeilToInt(static_cast<double>(ring.centerX) + static_cast<double>(ring.radiusX) + pad,
                                    bounds.left - 1, bounds.right - 1);
    const int minY = clampFloorToInt(static_cast<double>(ring.centerY) - static_cast<double>(ring.radiusY) - pad,
                                     bounds.top, bounds.bottom);
    const int maxY = clampCeilToInt(static_cast<double>(ring.centerY) + static_cast<double>(ring.radiusY) + pad,
                                    bounds.top - 1, bounds.bottom - 1);

    const float phaseFrac = static_cast<float>(std::fmod(static_cast<double>(ring.phase), 1.0));
    const float minRadius = std::min(ring.radiusX, ring.radiusY);
    const float normHalfThick = std::clamp((ring.thickness * 0.5f) / minRadius, 0.01f, 0.5f);
    const float pulse = (ring.style == VfxRingStyle::pulsingAura || ring.style == VfxRingStyle::hazardFill)
                            ? (0.82f + 0.18f * std::sin(phaseFrac * kTwoPi))
                            : 1.0f;

    std::size_t touched = 0;
    for (int y = minY; y <= maxY; ++y) {
        const float ny = ((static_cast<float>(y) + 0.5f) - ring.centerY) / ring.radiusY;
        const float ny2 = ny * ny;
        for (int x = minX; x <= maxX; ++x) {
            const float nx = ((static_cast<float>(x) + 0.5f) - ring.centerX) / ring.radiusX;
            const float rNorm = std::sqrt(nx * nx + ny2);
            if (!std::isfinite(rNorm) || rNorm > 1.0f + normHalfThick * 1.5f)
                continue;

            // Soft interior fill.
            if (ring.fillAlpha > 0 && rNorm < 1.0f) {
                float fillScale = 1.0f;
                if (ring.style == VfxRingStyle::hazardFill) {
                    const float ripple = 0.72f + 0.28f * std::sin((rNorm * 3.0f - phaseFrac * 2.0f) * kTwoPi);
                    fillScale = (1.0f - 0.35f * rNorm) * ripple;
                } else if (ring.style == VfxRingStyle::pulsingAura) {
                    fillScale = (1.0f - rNorm) * pulse;
                } else {
                    fillScale = 1.0f - 0.5f * rNorm;
                }
                const auto fAlpha = safeRoundToU8(static_cast<float>(ring.fillAlpha) * fillScale);
                writePixel(canvas, x, y, ring.fillColor, fAlpha, ring.additive, touched);
            }

            // Anti-aliased rim band.
            if (ring.rimAlpha > 0) {
                const float distToRim = std::abs(rNorm - 1.0f);
                const float outerBand = normHalfThick * 1.5f;
                if (distToRim <= outerBand) {
                    float rimCoverage = 1.0f;
                    if (distToRim > normHalfThick) {
                        rimCoverage = 1.0f - ((distToRim - normHalfThick) / (outerBand - normHalfThick));
                    }
                    if (ring.style == VfxRingStyle::dashed) {
                        float angle = std::atan2(ny, nx);
                        if (angle < 0.0f)
                            angle += kTwoPi;
                        const float cycles = (angle / kTwoPi + phaseFrac) * 12.0f;
                        const float frac = cycles - std::floor(cycles);
                        if (frac > 0.58f)
                            rimCoverage = 0.0f;
                    }
                    const auto rAlpha = safeRoundToU8(static_cast<float>(ring.rimAlpha) * rimCoverage * pulse);
                    writePixel(canvas, x, y, ring.rimColor, rAlpha, ring.additive, touched);
                }
            }
        }
    }
    return touched;
}

std::size_t drawLightningArc(Image& canvas,
                             const VfxBeam& beam,
                             const std::optional<Rect>& clip) {
    if (!validCanvas(canvas))
        return 0;
    if (!std::isfinite(beam.x0) || !std::isfinite(beam.y0) ||
        !std::isfinite(beam.x1) || !std::isfinite(beam.y1) ||
        !std::isfinite(beam.coreRadius) || !std::isfinite(beam.glowRadius) ||
        !std::isfinite(beam.jaggedness) || beam.intensity == 0) {
        return 0;
    }

    const Rect bounds = resolveClip(canvas, clip);
    if (emptyRect(bounds))
        return 0;

    const float dx = beam.x1 - beam.x0;
    const float dy = beam.y1 - beam.y0;
    const float length = std::hypot(dx, dy);
    if (!std::isfinite(length) || length < 1e-3f)
        return 0;

    const std::uint32_t segCount = std::clamp<std::uint32_t>(beam.segments, 1u, 64u);
    const float perpX = -dy / length;
    const float perpY = dx / length;

    std::vector<std::pair<float, float>> pts;
    pts.reserve(segCount + 1);
    pts.emplace_back(beam.x0, beam.y0);
    std::uint32_t rng = beam.seed ? beam.seed : 17u;
    for (std::uint32_t i = 1; i < segCount; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(segCount);
        const float envelope = std::sin(t * kPi); // Zero at endpoints so anchor pins exactly.
        const float jitter = randSigned(rng) * beam.jaggedness * envelope;
        pts.emplace_back(beam.x0 + dx * t + perpX * jitter,
                         beam.y0 + dy * t + perpY * jitter);
    }
    pts.emplace_back(beam.x1, beam.y1);

    const float coreR = std::max(0.5f, beam.coreRadius);
    const float glowR = std::max(coreR + 0.5f, beam.glowRadius);
    const float intensityScale = static_cast<float>(beam.intensity) / 255.0f;

    std::size_t touched = 0;
    for (std::size_t s = 0; s + 1 < pts.size(); ++s) {
        const auto [ax, ay] = pts[s];
        const auto [bx, by] = pts[s + 1];
        if (!std::isfinite(ax) || !std::isfinite(ay) || !std::isfinite(bx) || !std::isfinite(by))
            continue;
        const double dGlow = static_cast<double>(glowR);
        const int minX = clampFloorToInt(std::min(static_cast<double>(ax), static_cast<double>(bx)) - dGlow - 1.0,
                                         bounds.left, bounds.right);
        const int maxX = clampCeilToInt(std::max(static_cast<double>(ax), static_cast<double>(bx)) + dGlow + 1.0,
                                        bounds.left - 1, bounds.right - 1);
        const int minY = clampFloorToInt(std::min(static_cast<double>(ay), static_cast<double>(by)) - dGlow - 1.0,
                                         bounds.top, bounds.bottom);
        const int maxY = clampCeilToInt(std::max(static_cast<double>(ay), static_cast<double>(by)) + dGlow + 1.0,
                                        bounds.top - 1, bounds.bottom - 1);

        for (int y = minY; y <= maxY; ++y) {
            const float py = static_cast<float>(y) + 0.5f;
            for (int x = minX; x <= maxX; ++x) {
                const float px = static_cast<float>(x) + 0.5f;
                float segT = 0.0f;
                const float d = pointToSegmentDistance(px, py, ax, ay, bx, by, segT);
                if (!std::isfinite(d) || d >= glowR)
                    continue;
                if (d <= coreR) {
                    const float cFall = 1.0f - (d / (coreR + 0.5f));
                    const auto w = safeRoundToU8(255.0f * cFall * intensityScale);
                    writePixel(canvas, x, y, beam.coreColor, w, true, touched);
                } else {
                    const float gFall = 1.0f - ((d - coreR) / std::max(1e-6f, glowR - coreR));
                    const auto w = safeRoundToU8(190.0f * gFall * gFall * intensityScale);
                    writePixel(canvas, x, y, beam.glowColor, w, true, touched);
                }
            }
        }
    }

    // Endpoint discharge flashes.
    drawSoftDisc(canvas, bounds, beam.x0, beam.y0, glowR * 1.15f, beam.glowColor,
                 static_cast<std::uint8_t>(std::lround(180.0f * intensityScale)), true, touched);
    drawSoftDisc(canvas, bounds, beam.x1, beam.y1, glowR * 1.25f, beam.coreColor,
                 static_cast<std::uint8_t>(std::lround(220.0f * intensityScale)), true, touched);
    return touched;
}

std::size_t drawLightningSegment(Image& canvas,
                                 const VfxLightningSegment& seg,
                                 const std::optional<Rect>& clip) {
    if (!validCanvas(canvas))
        return 0;
    if (!std::isfinite(seg.x0) || !std::isfinite(seg.y0) ||
        !std::isfinite(seg.x1) || !std::isfinite(seg.y1) ||
        !std::isfinite(seg.coreRadius) || !std::isfinite(seg.glowRadius) ||
        seg.intensity == 0) {
        return 0;
    }

    const Rect bounds = resolveClip(canvas, clip);
    if (emptyRect(bounds))
        return 0;

    const float coreR = std::max(0.5f, seg.coreRadius);
    const float glowR = std::max(coreR + 0.5f, seg.glowRadius);
    const float intensityScale = static_cast<float>(seg.intensity) / 255.0f;

    const double dGlow = static_cast<double>(glowR);
    const int minX = clampFloorToInt(std::min(static_cast<double>(seg.x0), static_cast<double>(seg.x1)) - dGlow - 1.0,
                                     bounds.left, bounds.right);
    const int maxX = clampCeilToInt(std::max(static_cast<double>(seg.x0), static_cast<double>(seg.x1)) + dGlow + 1.0,
                                    bounds.left - 1, bounds.right - 1);
    const int minY = clampFloorToInt(std::min(static_cast<double>(seg.y0), static_cast<double>(seg.y1)) - dGlow - 1.0,
                                     bounds.top, bounds.bottom);
    const int maxY = clampCeilToInt(std::max(static_cast<double>(seg.y0), static_cast<double>(seg.y1)) + dGlow + 1.0,
                                    bounds.top - 1, bounds.bottom - 1);

    std::size_t touched = 0;
    for (int y = minY; y <= maxY; ++y) {
        const float py = static_cast<float>(y) + 0.5f;
        for (int x = minX; x <= maxX; ++x) {
            const float px = static_cast<float>(x) + 0.5f;
            float segT = 0.0f;
            const float d = pointToSegmentDistance(px, py, seg.x0, seg.y0, seg.x1, seg.y1, segT);
            if (!std::isfinite(d) || d >= glowR)
                continue;
            if (d <= coreR) {
                const float cFall = 1.0f - (d / (coreR + 0.5f));
                const auto w = safeRoundToU8(255.0f * cFall * intensityScale);
                writePixel(canvas, x, y, seg.coreColor, w, true, touched);
            } else {
                const float gFall = 1.0f - ((d - coreR) / std::max(1e-6f, glowR - coreR));
                const auto w = safeRoundToU8(190.0f * gFall * gFall * intensityScale);
                writePixel(canvas, x, y, seg.glowColor, w, true, touched);
            }
        }
    }
    if (seg.endpointFlashes) {
        drawSoftDisc(canvas, bounds, seg.x0, seg.y0, glowR * 1.1f, seg.glowColor,
                     static_cast<std::uint8_t>(std::lround(160.0f * intensityScale)), true, touched);
        drawSoftDisc(canvas, bounds, seg.x1, seg.y1, glowR * 1.2f, seg.coreColor,
                     static_cast<std::uint8_t>(std::lround(205.0f * intensityScale)), true, touched);
    }
    return touched;
}

std::vector<VfxLightningSegment> projectPe32LightningSegments(
    const Pe32LightningPool& pool,
    const std::function<std::pair<float, float>(int subX, int subY, int subZ)>& projectFn,
    const std::optional<Rect>& viewport,
    float margin) {
    std::vector<VfxLightningSegment> out;
    if (!projectFn || pool.segments().empty())
        return out;
    out.reserve(pool.segments().size());
    const float safeMargin = std::isfinite(margin) ? std::max(0.0f, margin) : 64.0f;
    for (const auto& entry : pool.segments()) {
        if (entry.remainingTicks <= 0)
            continue;
        const auto [x0, y0] = projectFn(entry.seg.x0, entry.seg.y0, entry.seg.z0);
        const auto [x1, y1] = projectFn(entry.seg.x1, entry.seg.y1, entry.seg.z1);
        if (!std::isfinite(x0) || !std::isfinite(y0) ||
            !std::isfinite(x1) || !std::isfinite(y1)) {
            continue;
        }
        // Guard against wrap-seam-spanning chords at the camera antipode.
        if (std::hypot(x1 - x0, y1 - y0) > 640.0f)
            continue;
        if (viewport) {
            const float minX = std::min(x0, x1);
            const float maxX = std::max(x0, x1);
            const float minY = std::min(y0, y1);
            const float maxY = std::max(y0, y1);
            if (maxX < static_cast<float>(viewport->left) - safeMargin ||
                minX > static_cast<float>(viewport->right) + safeMargin ||
                maxY < static_cast<float>(viewport->top) - safeMargin ||
                minY > static_cast<float>(viewport->bottom) + safeMargin) {
                continue;
            }
        }
        VfxLightningSegment seg;
        seg.x0 = x0;
        seg.y0 = y0;
        seg.x1 = x1;
        seg.y1 = y1;
        if (entry.style == 1) {
            // Secondary forked branch (0x00491810 branchStyle = 1).
            seg.coreColor = Rgb8{214, 240, 255};
            seg.glowColor = Rgb8{70, 152, 245};
            seg.coreRadius = 1.1f;
            seg.glowRadius = 3.2f;
        } else if (entry.style == 2) {
            // Exact Chaos.exe 0x00498a9c (ET 0x2e Guardian Totem bolt: style=2):
            // electric golden-amber energy arc from totem muzzle to target.
            seg.coreColor = Rgb8{255, 246, 200};
            seg.glowColor = Rgb8{255, 168, 48};
            seg.coreRadius = 1.4f;
            seg.glowRadius = 4.2f;
            seg.endpointFlashes = true;
        } else if (entry.style == 3) {
            // Exact Chaos.exe 0x00498b03 (ET 0x2a Totem of Life heal bolt: style=3):
            // radiant emerald-white healing beam from totem muzzle to wounded ally.
            seg.coreColor = Rgb8{232, 255, 236};
            seg.glowColor = Rgb8{76, 236, 132};
            seg.coreRadius = 1.4f;
            seg.glowRadius = 4.2f;
            seg.endpointFlashes = true;
        } else if (entry.style >= 4) {
            // Custom entity-to-entity arc (0x004918B0).
            seg.coreColor = Rgb8{236, 248, 255};
            seg.glowColor = Rgb8{112, 184, 255};
            seg.coreRadius = 1.4f;
            seg.glowRadius = 4.0f;
        } else {
            // Primary sky-strike / main lightning trunk (style 0).
            seg.coreColor = Rgb8{244, 252, 255};
            seg.glowColor = Rgb8{84, 194, 255};
            seg.coreRadius = 1.6f;
            seg.glowRadius = 4.6f;
        }
        if (entry.remainingTicks <= 1)
            seg.intensity = 155u;
        else if (entry.remainingTicks == 2)
            seg.intensity = 210u;
        else
            seg.intensity = 255u;
        out.push_back(seg);
    }
    return out;
}

std::vector<VfxLightningSegment> projectPe32LightningSegments(
    const Pe32LightningPool& pool,
    const Pe32IsoCamera& camera,
    int mapWidthTiles,
    int mapHeightTiles,
    const std::optional<Rect>& viewport,
    float margin) {
    if (mapWidthTiles <= 0 || mapHeightTiles <= 0)
        return {};
    auto projectFn = [&](int subX, int subY, int subZ) -> std::pair<float, float> {
        const auto pt = pe32ProjectSubTile(camera, subX, subY, subZ, mapWidthTiles, mapHeightTiles);
        return {static_cast<float>(pt.x), static_cast<float>(pt.y)};
    };
    return projectPe32LightningSegments(pool, projectFn, viewport, margin);
}

std::size_t drawProjectileTrail(Image& canvas,
                                const VfxProjectileTrail& trail,
                                const std::optional<Rect>& clip) {
    if (!validCanvas(canvas))
        return 0;
    if (!std::isfinite(trail.tailX) || !std::isfinite(trail.tailY) ||
        !std::isfinite(trail.headX) || !std::isfinite(trail.headY) ||
        !std::isfinite(trail.headRadius) || !std::isfinite(trail.tailRadius) ||
        trail.headRadius <= 0.0f || trail.intensity == 0) {
        return 0;
    }

    const Rect bounds = resolveClip(canvas, clip);
    if (emptyRect(bounds))
        return 0;

    const double maxR = std::max(static_cast<double>(trail.headRadius),
                                 std::max(0.5, static_cast<double>(trail.tailRadius))) * 1.5;
    const int minX = clampFloorToInt(
        std::min(static_cast<double>(trail.tailX), static_cast<double>(trail.headX)) - maxR - 1.0,
        bounds.left, bounds.right);
    const int maxX = clampCeilToInt(
        std::max(static_cast<double>(trail.tailX), static_cast<double>(trail.headX)) + maxR + 1.0,
        bounds.left - 1, bounds.right - 1);
    const int minY = clampFloorToInt(
        std::min(static_cast<double>(trail.tailY), static_cast<double>(trail.headY)) - maxR - 1.0,
        bounds.top, bounds.bottom);
    const int maxY = clampCeilToInt(
        std::max(static_cast<double>(trail.tailY), static_cast<double>(trail.headY)) + maxR + 1.0,
        bounds.top - 1, bounds.bottom - 1);

    const float intensityScale = static_cast<float>(trail.intensity) / 255.0f;
    std::size_t touched = 0;

    for (int y = minY; y <= maxY; ++y) {
        const float py = static_cast<float>(y) + 0.5f;
        for (int x = minX; x <= maxX; ++x) {
            const float px = static_cast<float>(x) + 0.5f;
            float t = 0.0f;
            const float d = pointToSegmentDistance(px, py, trail.tailX, trail.tailY,
                                                   trail.headX, trail.headY, t);
            const double localRadius = static_cast<double>(trail.tailRadius) +
                                       (static_cast<double>(trail.headRadius) - static_cast<double>(trail.tailRadius)) *
                                           static_cast<double>(t);
            if (!std::isfinite(d) || !std::isfinite(localRadius) || localRadius <= 0.1 || static_cast<double>(d) >= localRadius)
                continue;
            const float radial = static_cast<float>(1.0 - (static_cast<double>(d) / localRadius));
            const float longitudinal = 0.25f + 0.75f * t;
            const Rgb8 col = lerpRgb(trail.tailColor, trail.headColor, t * t);
            const auto weight = safeRoundToU8(radial * radial * longitudinal * 240.0f * intensityScale);
            writePixel(canvas, x, y, col, weight, true, touched);
        }
    }

    // Bright projectile head core.
    drawSoftDisc(canvas, bounds, trail.headX, trail.headY, trail.headRadius * 1.25f,
                 trail.headColor, trail.intensity, true, touched);

    // Deterministic trailing spark flecks.
    if (trail.sparks) {
        const float dx = trail.headX - trail.tailX;
        const float dy = trail.headY - trail.tailY;
        const float len = std::hypot(dx, dy);
        if (std::isfinite(len) && len >= 4.0f) {
            const float perpX = -dy / len;
            const float perpY = dx / len;
            std::uint32_t rng = trail.seed ? trail.seed : 31u;
            for (int i = 0; i < 6; ++i) {
                const float t = 0.12f + 0.72f * (static_cast<float>(i) / 6.0f);
                const float offset = randSigned(rng) * (trail.headRadius * 1.15f);
                const float sx = trail.tailX + dx * t + perpX * offset;
                const float sy = trail.tailY + dy * t + perpY * offset;
                drawSoftDisc(canvas, bounds, sx, sy, 1.8f, trail.tailColor,
                             static_cast<std::uint8_t>(std::lround(170.0f * t * intensityScale)), true, touched);
            }
        }
    }
    return touched;
}

std::size_t renderSpellVfx(Image& canvas,
                           const SpellVfxFrame& frame,
                           const std::optional<Rect>& clip) {
    if (!validCanvas(canvas))
        return 0;
    std::size_t total = 0;
    for (const auto& ring : frame.groundRings)
        total += drawGroundRing(canvas, ring, clip);
    for (const auto& proj : frame.projectiles)
        total += drawProjectileTrail(canvas, proj, clip);
    for (const auto& beam : frame.beams)
        total += drawLightningArc(canvas, beam, clip);
    for (const auto& seg : frame.lightningSegments)
        total += drawLightningSegment(canvas, seg, clip);
    return total;
}

std::vector<SceneDraw> emitSpellVfxDraws(const SpellVfxFrame& frame,
                                         Rect viewport,
                                         CompositeMode mode) {
    std::vector<SceneDraw> draws;
    if (viewport.left < 0 || viewport.top < 0 || viewport.right <= viewport.left || viewport.bottom <= viewport.top)
        return draws;
    if (mode != CompositeMode::copy && mode != CompositeMode::half &&
        mode != CompositeMode::quarterSource && mode != CompositeMode::quarterDestination &&
        mode != CompositeMode::additive) {
        mode = CompositeMode::half;
    }

    const int width = viewport.right - viewport.left;
    const int height = viewport.bottom - viewport.top;
    if (width <= 0 || height <= 0 ||
        static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) > maxRendererSurfacePixels) {
        return draws;
    }

    // Compute tight bounding box of active VFX primitives clipped to viewport so
    // we allocate and scan only touched regions instead of the whole viewport.
    if (frame.groundRings.empty() && frame.projectiles.empty() &&
        frame.beams.empty() && frame.lightningSegments.empty())
        return draws;

    int minX = viewport.right;
    int minY = viewport.bottom;
    int maxX = viewport.left;
    int maxY = viewport.top;
    auto expand = [&](double x0, double y0, double x1, double y1) {
        if (!std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(x1) || !std::isfinite(y1))
            return;
        minX = std::min(minX, clampFloorToInt(x0, viewport.left, viewport.right));
        minY = std::min(minY, clampFloorToInt(y0, viewport.top, viewport.bottom));
        maxX = std::max(maxX, clampCeilToInt(x1, viewport.left, viewport.right));
        maxY = std::max(maxY, clampCeilToInt(y1, viewport.top, viewport.bottom));
    };
    for (const auto& r : frame.groundRings) {
        const double rx = std::max(0.0, static_cast<double>(r.radiusX)) + 6.0;
        const double ry = std::max(0.0, static_cast<double>(r.radiusY)) + 6.0;
        expand(static_cast<double>(r.centerX) - rx, static_cast<double>(r.centerY) - ry,
               static_cast<double>(r.centerX) + rx, static_cast<double>(r.centerY) + ry);
    }
    for (const auto& p : frame.projectiles) {
        const double pad = std::max(0.0, static_cast<double>(p.headRadius)) + 12.0;
        expand(std::min(static_cast<double>(p.tailX), static_cast<double>(p.headX)) - pad,
               std::min(static_cast<double>(p.tailY), static_cast<double>(p.headY)) - pad,
               std::max(static_cast<double>(p.tailX), static_cast<double>(p.headX)) + pad,
               std::max(static_cast<double>(p.tailY), static_cast<double>(p.headY)) + pad);
    }
    for (const auto& b : frame.beams) {
        const double pad = std::max(0.0, static_cast<double>(b.jaggedness)) +
                           std::max(0.0, static_cast<double>(b.glowRadius)) + 8.0;
        expand(std::min(static_cast<double>(b.x0), static_cast<double>(b.x1)) - pad,
               std::min(static_cast<double>(b.y0), static_cast<double>(b.y1)) - pad,
               std::max(static_cast<double>(b.x0), static_cast<double>(b.x1)) + pad,
               std::max(static_cast<double>(b.y0), static_cast<double>(b.y1)) + pad);
    }
    for (const auto& seg : frame.lightningSegments) {
        const double pad = std::max(0.0, static_cast<double>(seg.glowRadius)) + 6.0;
        expand(std::min(static_cast<double>(seg.x0), static_cast<double>(seg.x1)) - pad,
               std::min(static_cast<double>(seg.y0), static_cast<double>(seg.y1)) - pad,
               std::max(static_cast<double>(seg.x0), static_cast<double>(seg.x1)) + pad,
               std::max(static_cast<double>(seg.y0), static_cast<double>(seg.y1)) + pad);
    }
    const Rect bbox{
        std::clamp(minX, viewport.left, viewport.right),
        std::clamp(minY, viewport.top, viewport.bottom),
        std::clamp(maxX, viewport.left, viewport.right),
        std::clamp(maxY, viewport.top, viewport.bottom),
    };
    const int bw = bbox.right - bbox.left;
    const int bh = bbox.bottom - bbox.top;
    if (bw <= 0 || bh <= 0)
        return draws;

    // Shift VFX into local bbox-relative coordinates on a clean black RGB565 scratch surface.
    SpellVfxFrame local = frame;
    const float ox = static_cast<float>(bbox.left);
    const float oy = static_cast<float>(bbox.top);
    for (auto& r : local.groundRings) {
        r.centerX -= ox;
        r.centerY -= oy;
    }
    for (auto& p : local.projectiles) {
        p.tailX -= ox;
        p.tailY -= oy;
        p.headX -= ox;
        p.headY -= oy;
    }
    for (auto& b : local.beams) {
        b.x0 -= ox;
        b.y0 -= oy;
        b.x1 -= ox;
        b.y1 -= oy;
    }
    for (auto& seg : local.lightningSegments) {
        seg.x0 -= ox;
        seg.y0 -= oy;
        seg.x1 -= ox;
        seg.y1 -= oy;
    }

    Image scratch;
    scratch.width = bw;
    scratch.height = bh;
    scratch.pixels.assign(static_cast<std::size_t>(bw) * static_cast<std::size_t>(bh), 0u);
    if (renderSpellVfx(scratch, local) == 0)
        return draws;

    // Partition non-empty pixels into <=64x64 ColourRectangle tiles validated by SceneRenderer.
    for (int ty = 0; ty < bh; ty += kMaxColourTileSize) {
        const int th = std::min(kMaxColourTileSize, bh - ty);
        for (int tx = 0; tx < bw; tx += kMaxColourTileSize) {
            const int tw = std::min(kMaxColourTileSize, bw - tx);
            int tileMinX = tw, tileMaxX = -1, tileMinY = th, tileMaxY = -1;
            for (int y = 0; y < th; ++y) {
                const auto rowBase = static_cast<std::size_t>(ty + y) * static_cast<std::size_t>(bw) + static_cast<std::size_t>(tx);
                for (int x = 0; x < tw; ++x) {
                    if (scratch.pixels[rowBase + static_cast<std::size_t>(x)] != 0u) {
                        tileMinX = std::min(tileMinX, x);
                        tileMaxX = std::max(tileMaxX, x);
                        tileMinY = std::min(tileMinY, y);
                        tileMaxY = std::max(tileMaxY, y);
                    }
                }
            }
            if (tileMaxX < tileMinX || tileMaxY < tileMinY)
                continue;

            const int cw = tileMaxX - tileMinX + 1;
            const int ch = tileMaxY - tileMinY + 1;
            Image tile;
            tile.width = cw;
            tile.height = ch;
            tile.pixels.resize(static_cast<std::size_t>(cw) * static_cast<std::size_t>(ch), 0u);
            for (int y = 0; y < ch; ++y) {
                const auto srcRow = static_cast<std::size_t>(ty + tileMinY + y) * static_cast<std::size_t>(bw) +
                                    static_cast<std::size_t>(tx + tileMinX);
                const auto dstRow = static_cast<std::size_t>(y) * static_cast<std::size_t>(cw);
                std::copy_n(scratch.pixels.begin() + static_cast<std::ptrdiff_t>(srcRow), cw,
                            tile.pixels.begin() + static_cast<std::ptrdiff_t>(dstRow));
            }

            SceneDraw draw;
            draw.anchorX = bbox.left + tx + tileMinX;
            draw.anchorY = bbox.top + ty + tileMinY;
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

FogOfWarGrid FogOfWarGrid::fromStates(int w,
                                      int h,
                                      const std::vector<FogCellState>& states,
                                      float cellW,
                                      float cellH,
                                      float originX,
                                      float originY) {
    FogOfWarGrid grid;
    grid.width = w;
    grid.height = h;
    grid.cellWidth = cellW;
    grid.cellHeight = cellH;
    grid.originX = originX;
    grid.originY = originY;
    if (w <= 0 || h <= 0)
        return grid;
    const auto expected = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    if (states.size() != expected)
        return grid;
    grid.visibility.resize(expected);
    for (std::size_t i = 0; i < expected; ++i) {
        switch (states[i]) {
        case FogCellState::unexplored: grid.visibility[i] = 0u; break;
        case FogCellState::explored: grid.visibility[i] = 128u; break;
        case FogCellState::visible: grid.visibility[i] = 255u; break;
        }
    }
    return grid;
}

std::size_t applyFeatheredFogOfWar(Image& canvas,
                                   const FogOfWarGrid& grid,
                                   const FogOfWarStyle& style,
                                   const std::optional<Rect>& clip) {
    if (!validCanvas(canvas))
        return 0;
    if (grid.width <= 0 || grid.height <= 0 ||
        !std::isfinite(grid.cellWidth) || !std::isfinite(grid.cellHeight) ||
        !std::isfinite(grid.originX) || !std::isfinite(grid.originY) ||
        grid.cellWidth <= 0.0f || grid.cellHeight <= 0.0f) {
        return 0;
    }
    const auto expectedCells = static_cast<std::size_t>(grid.width) * static_cast<std::size_t>(grid.height);
    if (grid.visibility.size() != expectedCells)
        return 0;

    const Rect bounds = resolveClip(canvas, clip);
    if (emptyRect(bounds))
        return 0;

    auto sampleCell = [&grid](int cx, int cy) -> float {
        const int x = std::clamp(cx, 0, grid.width - 1);
        const int y = std::clamp(cy, 0, grid.height - 1);
        return static_cast<float>(grid.visibility[static_cast<std::size_t>(y) * static_cast<std::size_t>(grid.width) + static_cast<std::size_t>(x)]);
    };

    const double invCellW = 1.0 / static_cast<double>(grid.cellWidth);
    const double invCellH = 1.0 / static_cast<double>(grid.cellHeight);
    if (!std::isfinite(invCellW) || !std::isfinite(invCellH))
        return 0;
    std::size_t darkened = 0;

    for (int y = bounds.top; y < bounds.bottom; ++y) {
        const double rawGy = ((static_cast<double>(y) + 0.5) - static_cast<double>(grid.originY)) * invCellH;
        const double gy = rawGy - 0.5;
        const int y0 = clampFloorToInt(gy, -1, grid.height);
        const float fy = std::isfinite(gy) ? static_cast<float>(std::clamp(gy - static_cast<double>(y0), 0.0, 1.0)) : 0.0f;
        const int nearestY = clampFloorToInt(rawGy, 0, grid.height - 1);
        const auto rowOffset = static_cast<std::size_t>(y) * static_cast<std::size_t>(canvas.width);

        for (int x = bounds.left; x < bounds.right; ++x) {
            float vis = 0.0f;
            const double rawGx = ((static_cast<double>(x) + 0.5) - static_cast<double>(grid.originX)) * invCellW;
            if (style.bilinearFeather) {
                const double gx = rawGx - 0.5;
                const int x0 = clampFloorToInt(gx, -1, grid.width);
                const float fx = std::isfinite(gx) ? static_cast<float>(std::clamp(gx - static_cast<double>(x0), 0.0, 1.0)) : 0.0f;
                const float v00 = sampleCell(x0, y0);
                const float v10 = sampleCell(x0 + 1, y0);
                const float v01 = sampleCell(x0, y0 + 1);
                const float v11 = sampleCell(x0 + 1, y0 + 1);
                const float top = v00 + (v10 - v00) * fx;
                const float bot = v01 + (v11 - v01) * fx;
                vis = top + (bot - top) * fy;
            } else {
                const int nearestX = clampFloorToInt(rawGx, 0, grid.width - 1);
                vis = sampleCell(nearestX, nearestY);
            }

            const auto visByte = safeRoundToU8(vis);
            if (visByte == 255u) {
                // Zero-loss fast path: fully visible pixels remain bit-for-bit untouched.
                continue;
            }

            float brightness = 255.0f;
            Rgb8 tint = style.unexploredTint;
            float tintMix = 0.0f;

            if (visByte >= 128u) {
                // Smooth transition between explored shroud (128) and visible (255).
                const float t = static_cast<float>(visByte - 128u) / 127.0f;
                brightness = static_cast<float>(style.shroudBrightness) +
                             (255.0f - static_cast<float>(style.shroudBrightness)) * t;
                tint = style.shroudTint;
                tintMix = 0.25f * (1.0f - t);
            } else {
                // Smooth transition between unexplored (0) and explored shroud (128).
                const float t = static_cast<float>(visByte) / 128.0f;
                brightness = static_cast<float>(style.unexploredBrightness) +
                             (static_cast<float>(style.shroudBrightness) - static_cast<float>(style.unexploredBrightness)) * t;
                tint = lerpRgb(style.unexploredTint, style.shroudTint, t);
                tintMix = 0.65f - 0.40f * t;
            }

            auto& dstRef = canvas.pixels[rowOffset + static_cast<std::size_t>(x)];
            const Rgb8 dst = unpackRgb565(dstRef);
            const float scale = brightness / 255.0f;
            const Rgb8 scaled{
                static_cast<std::uint8_t>(std::clamp<long>(std::lround(static_cast<float>(dst.r) * scale), 0L, 255L)),
                static_cast<std::uint8_t>(std::clamp<long>(std::lround(static_cast<float>(dst.g) * scale), 0L, 255L)),
                static_cast<std::uint8_t>(std::clamp<long>(std::lround(static_cast<float>(dst.b) * scale), 0L, 255L)),
            };
            const Rgb8 finalColor = lerpRgb(scaled, tint, tintMix);
            dstRef = packRgb565(finalColor);
            ++darkened;
        }
    }
    return darkened;
}

std::vector<SceneDraw> emitIsometricFogOfWarDraws(
    int mapWidth,
    int mapHeight,
    const std::vector<std::uint8_t>& visibilityStates,
    const IsometricFogTransform& transform,
    Rect viewport,
    const IsometricFogStyle& style) {
    std::vector<SceneDraw> draws;
    if (mapWidth <= 0 || mapHeight <= 0)
        return draws;
    if (viewport.left < 0 || viewport.top < 0 ||
        viewport.right <= viewport.left || viewport.bottom <= viewport.top) {
        return draws;
    }
    const auto expectedCells = static_cast<std::size_t>(mapWidth) * static_cast<std::size_t>(mapHeight);
    if (visibilityStates.size() != expectedCells)
        return draws;
    if (!std::isfinite(transform.centerX) || !std::isfinite(transform.centerY) ||
        !std::isfinite(transform.originCellX) || !std::isfinite(transform.originCellY) ||
        !std::isfinite(transform.dCellX_dx) || !std::isfinite(transform.dCellX_dy) ||
        !std::isfinite(transform.dCellY_dx) || !std::isfinite(transform.dCellY_dy)) {
        return draws;
    }

    const int width = viewport.right - viewport.left;
    const int height = viewport.bottom - viewport.top;
    if (width <= 0 || height <= 0 ||
        static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) > maxRendererSurfacePixels) {
        return draws;
    }

    const bool continuous = std::any_of(visibilityStates.begin(), visibilityStates.end(),
                                        [](std::uint8_t v) { return v > 2u; });
    auto wrapCoord = [](std::int64_t v, int span) {
        const std::int64_t s = span;
        std::int64_t r = v % s;
        if (r < 0)
            r += s;
        return static_cast<int>(r);
    };
    auto cellVis = [&](std::int64_t cx, std::int64_t cy) -> float {
        const int x = wrapCoord(cx, mapWidth);
        const int y = wrapCoord(cy, mapHeight);
        const std::uint8_t raw = visibilityStates[static_cast<std::size_t>(y) * static_cast<std::size_t>(mapWidth) +
                                                  static_cast<std::size_t>(x)];
        if (continuous)
            return static_cast<float>(raw);
        return raw >= 2u ? 255.0f : (raw == 1u ? 128.0f : 0.0f);
    };
    auto wrapFloat = [](double v, int span) -> double {
        if (!std::isfinite(v) || span <= 0)
            return 0.0;
        const double s = static_cast<double>(span);
        double r = std::fmod(v, s);
        if (r < 0.0)
            r += s;
        if (r >= s)
            r = 0.0;
        return r;
    };

    auto sampleScreenVis = [&](float sx, float sy) -> float {
        const double relX = static_cast<double>(sx) - static_cast<double>(transform.centerX);
        const double relY = static_cast<double>(sy) - static_cast<double>(transform.centerY);
        const double cellX = static_cast<double>(transform.originCellX) +
                             relX * static_cast<double>(transform.dCellX_dx) +
                             relY * static_cast<double>(transform.dCellX_dy);
        const double cellY = static_cast<double>(transform.originCellY) +
                             relX * static_cast<double>(transform.dCellY_dx) +
                             relY * static_cast<double>(transform.dCellY_dy);
        if (style.bilinearFeather) {
            const double gx = wrapFloat(cellX - 0.5, mapWidth);
            const double gy = wrapFloat(cellY - 0.5, mapHeight);
            const std::int64_t x0 = static_cast<std::int64_t>(std::floor(gx));
            const std::int64_t y0 = static_cast<std::int64_t>(std::floor(gy));
            const float fx = static_cast<float>(gx - static_cast<double>(x0));
            const float fy = static_cast<float>(gy - static_cast<double>(y0));
            const float v00 = cellVis(x0, y0);
            const float v10 = cellVis(x0 + 1, y0);
            const float v01 = cellVis(x0, y0 + 1);
            const float v11 = cellVis(x0 + 1, y0 + 1);
            const float top = v00 + (v10 - v00) * fx;
            const float bot = v01 + (v11 - v01) * fx;
            return top + (bot - top) * fy;
        }
        return cellVis(static_cast<std::int64_t>(std::floor(wrapFloat(cellX, mapWidth))),
                       static_cast<std::int64_t>(std::floor(wrapFloat(cellY, mapHeight))));
    };

    // Band 0 = visible (no draw), 1 = soft feather edge (quarterSource),
    // Band 2 = explored shroud (half), 3 = unexplored fog (quarterDestination).
    auto bandForVis = [](float vis) -> std::uint8_t {
        if (vis >= 224.0f)
            return 0u;
        if (vis >= 160.0f)
            return 1u;
        if (vis >= 64.0f)
            return 2u;
        return 3u;
    };

    const std::uint32_t bandPixels[4] = {
        0u,
        packRgb565(style.featherTint),
        packRgb565(style.shroudTint),
        packRgb565(style.unexploredTint),
    };
    const CompositeMode bandModes[4] = {
        CompositeMode::copy,
        CompositeMode::quarterSource,
        CompositeMode::half,
        CompositeMode::quarterDestination,
    };

    const int minTile = std::clamp(style.minTileSize, 4, kMaxColourTileSize);

    auto emitTile = [&](int rx, int ry, int rw, int rh, std::uint8_t band) {
        if (band == 0u || rw <= 0 || rh <= 0)
            return;
        Image tile;
        tile.width = rw;
        tile.height = rh;
        tile.pixels.assign(static_cast<std::size_t>(rw) * static_cast<std::size_t>(rh),
                           bandPixels[band]);
        SceneDraw draw;
        draw.anchorX = viewport.left + rx;
        draw.anchorY = viewport.top + ry;
        draw.visible = true;
        draw.clip = true;
        draw.viewport = viewport;
        draw.composite.mode = bandModes[band];
        draw.colourRectangle = ColourRectangle{std::move(tile)};
        draws.push_back(std::move(draw));
    };

    // Recursive quadtree over <=64x64 viewport tiles.
    auto subdivide = [&](auto&& self, int rx, int ry, int rw, int rh) -> void {
        if (rw <= 0 || rh <= 0)
            return;
        const float x0 = static_cast<float>(viewport.left + rx) + 0.5f;
        const float y0 = static_cast<float>(viewport.top + ry) + 0.5f;
        const float x1 = static_cast<float>(viewport.left + rx + rw - 1) + 0.5f;
        const float y1 = static_cast<float>(viewport.top + ry + rh - 1) + 0.5f;
        const float xm = 0.5f * (x0 + x1);
        const float ym = 0.5f * (y0 + y1);

        const std::uint8_t bCenter = bandForVis(sampleScreenVis(xm, ym));
        if (rw <= minTile && rh <= minTile) {
            emitTile(rx, ry, rw, rh, bCenter);
            return;
        }

        bool uniform = true;
        if (rw >= 24 || rh >= 24) {
            // Sample a 5x5 grid across large tiles so diagonal isometric band edges
            // cannot pass undetected between edge samples and produce vertical cliffs.
            for (int gy = 0; gy < 5 && uniform; ++gy) {
                const float sy = y0 + (y1 - y0) * (static_cast<float>(gy) * 0.25f);
                for (int gx = 0; gx < 5; ++gx) {
                    const float sx = x0 + (x1 - x0) * (static_cast<float>(gx) * 0.25f);
                    if (bandForVis(sampleScreenVis(sx, sy)) != bCenter) {
                        uniform = false;
                        break;
                    }
                }
            }
        } else {
            const float samplePts[8][2] = {
                {x0, y0}, {x1, y0}, {x0, y1}, {x1, y1},
                {xm, y0}, {xm, y1}, {x0, ym}, {x1, ym},
            };
            for (int i = 0; i < 8; ++i) {
                if (bandForVis(sampleScreenVis(samplePts[i][0], samplePts[i][1])) != bCenter) {
                    uniform = false;
                    break;
                }
            }
        }
        if (uniform) {
            emitTile(rx, ry, rw, rh, bCenter);
            return;
        }

        const bool splitX = rw > minTile;
        const bool splitY = rh > minTile;
        if (splitX && splitY) {
            const int lw = rw / 2;
            const int rw2 = rw - lw;
            const int th = rh / 2;
            const int bh = rh - th;
            self(self, rx, ry, lw, th);
            self(self, rx + lw, ry, rw2, th);
            self(self, rx, ry + th, lw, bh);
            self(self, rx + lw, ry + th, rw2, bh);
        } else if (splitX) {
            const int lw = rw / 2;
            self(self, rx, ry, lw, rh);
            self(self, rx + lw, ry, rw - lw, rh);
        } else {
            const int th = rh / 2;
            self(self, rx, ry, rw, th);
            self(self, rx, ry + th, rw, rh - th);
        }
    };

    for (int ty = 0; ty < height; ty += kMaxColourTileSize) {
        const int th = std::min(kMaxColourTileSize, height - ty);
        for (int tx = 0; tx < width; tx += kMaxColourTileSize) {
            const int tw = std::min(kMaxColourTileSize, width - tx);
            subdivide(subdivide, tx, ty, tw, th);
        }
    }
    return draws;
}

} // namespace mnm::render
