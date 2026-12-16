#include "sprite_printfx.hpp"
#include <algorithm>
#include <cmath>

namespace mnm::render {
namespace {

std::uint32_t hashMix(std::uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

std::uint8_t clampByte(int v) {
    return static_cast<std::uint8_t>(std::clamp(v, 0, 255));
}

bool validRgb565Image(const Image& img) {
    if (img.width <= 0 || img.height <= 0)
        return false;
    const auto expected =
        static_cast<std::size_t>(img.width) * static_cast<std::size_t>(img.height);
    return img.pixels.size() == expected;
}

std::uint16_t readPixel(const Image& img, int x, int y) {
    const std::size_t off =
        static_cast<std::size_t>(y) * static_cast<std::size_t>(img.width) +
        static_cast<std::size_t>(x);
    return static_cast<std::uint16_t>(img.pixels[off] & 0xffffu);
}

void writePixel(Image& img, int x, int y, std::uint16_t px) {
    const std::size_t off =
        static_cast<std::size_t>(y) * static_cast<std::size_t>(img.width) +
        static_cast<std::size_t>(x);
    img.pixels[off] = px;
}

Rect effectiveClip(const Image& canvas, const std::optional<Rect>& clip) {
    Rect bounds{0, 0, canvas.width, canvas.height};
    if (!clip)
        return bounds;
    bounds.left = std::max(bounds.left, clip->left);
    bounds.top = std::max(bounds.top, clip->top);
    bounds.right = std::min(bounds.right, clip->right);
    bounds.bottom = std::min(bounds.bottom, clip->bottom);
    return bounds;
}

bool isEmptyRect(const Rect& r) {
    return r.left >= r.right || r.top >= r.bottom;
}

Rgb8 applyLightAdjuster(Rgb8 c, std::int32_t lightAdjuster) {
    if (lightAdjuster == 0)
        return c;
    // Shipped printfx.cfg uses 0..127 brighten adjustments (e.g., Teleport / Subvert).
    const int delta = std::clamp(lightAdjuster * 2, -255, 255);
    return {
        clampByte(int(c.r) + delta),
        clampByte(int(c.g) + delta),
        clampByte(int(c.b) + delta),
    };
}

std::uint16_t darkenShadowRgb565(std::uint16_t dstPx) {
    const Rgb8 d = unpackRgb565(dstPx);
    return packRgb565({
        static_cast<std::uint8_t>(d.r >> 1),
        static_cast<std::uint8_t>(d.g >> 1),
        static_cast<std::uint8_t>(d.b >> 1),
    });
}

const assets::PrintFxProgram* findProgram(const assets::PrintFxCatalog& catalog,
                                          std::uint32_t programId) {
    const auto it = std::lower_bound(
        catalog.programs.begin(), catalog.programs.end(), programId,
        [](const assets::PrintFxProgram& p, std::uint32_t id) { return p.id < id; });
    return (it != catalog.programs.end() && it->id == programId) ? &*it : nullptr;
}

bool isEdgeOpaque(const Image& sprite, int sx, int sy, std::uint16_t transparentKey) {
    if (readPixel(sprite, sx, sy) == transparentKey)
        return false;
    static constexpr int kDx[4] = {-1, 1, 0, 0};
    static constexpr int kDy[4] = {0, 0, -1, 1};
    for (int d = 0; d < 4; ++d) {
        const int nx = sx + kDx[d];
        const int ny = sy + kDy[d];
        if (nx < 0 || ny < 0 || nx >= sprite.width || ny >= sprite.height)
            return true;
        if (readPixel(sprite, nx, ny) == transparentKey)
            return true;
    }
    return false;
}

int shimmerDensity(assets::SpritePrintType type) {
    switch (type) {
    case assets::SpritePrintType::shimmer2: return 2;
    case assets::SpritePrintType::shimmer3: return 3;
    case assets::SpritePrintType::shimmer6: return 6;
    case assets::SpritePrintType::shimmer8: return 8;
    default: return 0;
    }
}

bool isOutlineType(assets::SpritePrintType type, Rgb8& outColor) {
    switch (type) {
    case assets::SpritePrintType::outlineBlue:
        outColor = {64, 152, 255};
        return true;
    case assets::SpritePrintType::outlineGold:
        outColor = {255, 212, 72};
        return true;
    case assets::SpritePrintType::outlinePink:
        outColor = {255, 108, 212};
        return true;
    default:
        return false;
    }
}

std::size_t compositeSinglePass(Image& canvas,
                                const Image& sprite,
                                int dstX,
                                int dstY,
                                assets::SpritePrintType passType,
                                const SpritePrintFxParams& params,
                                const Rect& clip) {
    if (passType == assets::SpritePrintType::none)
        return 0;

    std::size_t modified = 0;
    Rgb8 outlineColor{};
    const bool outline = isOutlineType(passType, outlineColor);
    const int shimmer = shimmerDensity(passType);

    for (int sy = 0; sy < sprite.height; ++sy) {
        const int cy = dstY + sy;
        if (cy < clip.top || cy >= clip.bottom)
            continue;

        int waterShift = 0;
        if (passType == assets::SpritePrintType::water) {
            const double phase = double(sy) * 0.45 + double(params.frameSeed) * 0.55;
            waterShift = static_cast<int>(std::lround(std::sin(phase) * 2.0));
        }

        for (int sx = 0; sx < sprite.width; ++sx) {
            const int srcX = (passType == assets::SpritePrintType::water)
                                 ? std::clamp(sx + waterShift, 0, sprite.width - 1)
                                 : sx;
            const std::uint16_t rawPx = readPixel(sprite, srcX, sy);
            if (rawPx == params.transparentKey)
                continue;

            const int cx = dstX + sx;
            if (cx < clip.left || cx >= clip.right)
                continue;

            const std::uint32_t pixSeed =
                hashMix(params.frameSeed ^ (static_cast<std::uint32_t>(sy) * 73856093u) ^
                        (static_cast<std::uint32_t>(sx) * 19349663u));

            if (outline) {
                if (!isEdgeOpaque(sprite, sx, sy, params.transparentKey))
                    continue;
                writePixel(canvas, cx, cy, packRgb565(outlineColor));
                ++modified;
                continue;
            }

            if (shimmer > 0) {
                // Higher shimmer level (2 -> 8) increases sparkle coverage across sprite pixels.
                const std::uint32_t bucket = pixSeed & 15u;
                if (bucket >= static_cast<std::uint32_t>(shimmer))
                    continue;
                const std::uint8_t intensity =
                    static_cast<std::uint8_t>(std::min(255, 110 + shimmer * 18));
                const Rgb8 sparkle = (params.step.colorFx == assets::PrintFxColorMode::blue)
                                         ? Rgb8{150, 215, 255}
                                         : Rgb8{225, 240, 255};
                const std::uint16_t dstPx = readPixel(canvas, cx, cy);
                writePixel(canvas, cx, cy, blendRgb565Additive(dstPx, sparkle, intensity));
                ++modified;
                continue;
            }

            if (passType == assets::SpritePrintType::shadow) {
                const std::uint16_t dstPx = readPixel(canvas, cx, cy);
                writePixel(canvas, cx, cy, darkenShadowRgb565(dstPx));
                ++modified;
                continue;
            }

            Rgb8 color = unpackRgb565(rawPx);
            if (params.statusColorLut != ColorLutEffect::normal)
                color = transformColorLut(color, params.statusColorLut, params.colorConfig, pixSeed);
            if (params.step.colorFx == assets::PrintFxColorMode::blue)
                color = transformColorLut(color, ColorLutEffect::blue, params.colorConfig, pixSeed);
            color = applyLightAdjuster(color, params.step.lightAdjuster);

            const std::uint16_t dstPx = readPixel(canvas, cx, cy);
            std::uint16_t outPx = dstPx;
            switch (passType) {
            case assets::SpritePrintType::normal:
                outPx = packRgb565(color);
                break;
            case assets::SpritePrintType::trans25:
                outPx = blendRgb565Alpha(dstPx, color, 64u);
                break;
            case assets::SpritePrintType::trans50:
                outPx = blendRgb565Alpha(dstPx, color, 128u);
                break;
            case assets::SpritePrintType::trans75:
                outPx = blendRgb565Alpha(dstPx, color, 192u);
                break;
            case assets::SpritePrintType::water: {
                const Rgb8 tinted{
                    clampByte((int(color.r) * 3) / 4),
                    clampByte(int(color.g) + 18),
                    clampByte(int(color.b) + 46),
                };
                outPx = blendRgb565Alpha(dstPx, tinted, 128u);
                break;
            }
            case assets::SpritePrintType::inc:
                outPx = blendRgb565Additive(dstPx, color, 255u);
                break;
            default:
                continue;
            }

            writePixel(canvas, cx, cy, outPx);
            ++modified;
        }
    }
    return modified;
}

} // namespace

ColorLutConfig canonicalInstalledColorLutConfig() {
    ColorLutConfig cfg;
    cfg.stone = {0.50, 120, 5};
    cfg.metal = {0.10, 80, 5, 30, 0};
    cfg.redTint = {0.25};
    return cfg;
}

ColorLutConfig colorLutConfigFromCatalog(const assets::ColorTableCatalog& catalog) {
    ColorLutConfig cfg;
    cfg.stone = catalog.stone;
    cfg.metal = catalog.metal;
    cfg.redTint = catalog.redTint;
    return cfg;
}

Rgb8 transformColorLut(Rgb8 src,
                       ColorLutEffect effect,
                       const ColorLutConfig& cfg,
                       std::uint32_t speckleSeed) {
    switch (effect) {
    case ColorLutEffect::normal:
        return src;
    case ColorLutEffect::stone: {
        const double luma = 0.299 * src.r + 0.587 * src.g + 0.114 * src.b;
        const double reduced = luma * std::clamp(1.0 - cfg.stone.reducer, 0.0, 1.0);
        int speckle = 0;
        if (cfg.stone.speckleValue > 1) {
            const std::uint32_t h = hashMix(speckleSeed ^ 0x510e527fu);
            speckle = static_cast<int>(h % static_cast<std::uint32_t>(cfg.stone.speckleValue)) -
                      (cfg.stone.speckleValue / 2);
        }
        const int g = std::max(cfg.stone.darkest, static_cast<int>(std::lround(reduced)) + speckle);
        const std::uint8_t byte = clampByte(g);
        return {byte, byte, byte};
    }
    case ColorLutEffect::metal: {
        const double scale = std::clamp(1.0 - cfg.metal.reducer, 0.0, 1.0);
        int speckle = 0;
        if (cfg.metal.speckleValue > 1) {
            const std::uint32_t h = hashMix(speckleSeed ^ 0x9b05688cu);
            speckle = static_cast<int>(h % static_cast<std::uint32_t>(cfg.metal.speckleValue)) -
                      (cfg.metal.speckleValue / 2);
        }
        const auto adjust = [&](int ch, int extra) -> std::uint8_t {
            int v = static_cast<int>(std::lround(double(ch) * scale)) + speckle + extra;
            if (cfg.metal.contrast != 0)
                v = 128 + ((v - 128) * (100 + cfg.metal.contrast)) / 100;
            return clampByte(std::max(cfg.metal.darkest, v));
        };
        return {
            adjust(src.r, 0),
            adjust(src.g, 0),
            adjust(src.b, cfg.metal.blueTint),
        };
    }
    case ColorLutEffect::redTint: {
        const double rScale = std::clamp(cfg.redTint.reducer, 0.0, 1.0);
        const int r = static_cast<int>(std::lround(src.r + (255.0 - src.r) * rScale));
        const int g = static_cast<int>(std::lround(src.g * (1.0 - rScale)));
        const int b = static_cast<int>(std::lround(src.b * (1.0 - rScale)));
        return {clampByte(r), clampByte(g), clampByte(b)};
    }
    case ColorLutEffect::pale: {
        const double luma = 0.299 * src.r + 0.587 * src.g + 0.114 * src.b;
        const int r = static_cast<int>(std::lround(src.r * 0.35 + luma * 0.65 + 24.0));
        const int g = static_cast<int>(std::lround(src.g * 0.35 + luma * 0.65 + 28.0));
        const int b = static_cast<int>(std::lround(src.b * 0.35 + luma * 0.65 + 36.0));
        return {clampByte(r), clampByte(g), clampByte(b)};
    }
    case ColorLutEffect::blue: {
        const int r = static_cast<int>(std::lround(src.r * 0.45));
        const int g = static_cast<int>(std::lround(src.g * 0.72 + 24.0));
        const int b = static_cast<int>(std::lround(src.b * 0.65 + 90.0));
        return {clampByte(r), clampByte(g), clampByte(b)};
    }
    }
    return src;
}

std::array<std::uint16_t, 256> buildPaletteRgb565Lut(const std::array<Rgb8, 256>& basePalette,
                                                     ColorLutEffect effect,
                                                     const ColorLutConfig& cfg,
                                                     std::uint32_t seed) {
    std::array<std::uint16_t, 256> lut{};
    for (std::size_t i = 0; i < 256u; ++i) {
        lut[i] = packRgb565(
            transformColorLut(basePalette[i], effect, cfg, seed ^ static_cast<std::uint32_t>(i)));
    }
    return lut;
}

std::size_t applyColorLutToRgb565Image(Image& image,
                                       ColorLutEffect effect,
                                       std::optional<std::uint16_t> transparentKey,
                                       const ColorLutConfig& cfg,
                                       std::uint32_t seed) {
    if (!validRgb565Image(image) || effect == ColorLutEffect::normal)
        return 0;
    std::size_t modified = 0;
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            const std::uint16_t px = readPixel(image, x, y);
            if (transparentKey.has_value() && px == *transparentKey)
                continue;
            const std::uint32_t pixSeed =
                seed ^ (static_cast<std::uint32_t>(y) * 73856093u) ^
                (static_cast<std::uint32_t>(x) * 19349663u);
            const std::uint16_t out =
                packRgb565(transformColorLut(unpackRgb565(px), effect, cfg, pixSeed));
            writePixel(image, x, y, out);
            ++modified;
        }
    }
    return modified;
}

assets::PrintFxCatalog canonicalInstalledPrintFxCatalog() {
    using PT = assets::SpritePrintType;
    using EC = assets::PrintFxEndCondition;
    using CM = assets::PrintFxColorMode;

    assets::PrintFxCatalog cat;
    cat.declaredCount = 17u;

    auto addProg = [&](std::uint32_t id, EC end, std::vector<assets::PrintFxStep> steps) {
        assets::PrintFxProgram p;
        p.id = id;
        p.endCondition = end;
        p.steps = std::move(steps);
        cat.programs.push_back(std::move(p));
    };

    // PRINTFX_0: Normal
    addProg(0, EC::loop, {{PT::normal, PT::none, PT::none, PT::shadow, 0, 0, CM::normal}});
    // PRINTFX_1: Fade in
    addProg(1, EC::end, {
        {PT::trans25, PT::none, PT::none, PT::none, 2, 0, CM::normal},
        {PT::trans50, PT::none, PT::none, PT::none, 2, 0, CM::normal},
        {PT::trans75, PT::none, PT::none, PT::none, 2, 0, CM::normal},
    });
    // PRINTFX_2: Fade out
    addProg(2, EC::end, {
        {PT::trans75, PT::none, PT::none, PT::none, 2, 0, CM::normal},
        {PT::trans50, PT::none, PT::none, PT::none, 2, 0, CM::normal},
        {PT::trans25, PT::none, PT::none, PT::none, 2, 0, CM::normal},
    });
    // PRINTFX_3: Trans50
    addProg(3, EC::loop, {{PT::trans50, PT::none, PT::none, PT::none, 0, 0, CM::normal}});
    // PRINTFX_4: Blue outline
    addProg(4, EC::loop, {{PT::normal, PT::outlineBlue, PT::none, PT::none, 0, 0, CM::normal}});
    // PRINTFX_5: Summon
    addProg(5, EC::callback, {
        {PT::trans25, PT::shimmer8, PT::none, PT::none, 5, 0, CM::normal},
        {PT::trans50, PT::shimmer6, PT::none, PT::none, 3, 0, CM::normal},
        {PT::trans75, PT::shimmer3, PT::none, PT::none, 4, 0, CM::normal},
        {PT::normal,  PT::shimmer2, PT::none, PT::none, 5, 0, CM::normal},
    });
    // PRINTFX_6: Flash
    addProg(6, EC::loop, {
        {PT::normal,  PT::none, PT::none, PT::shadow, 2, 0, CM::normal},
        {PT::trans50, PT::none, PT::none, PT::shadow, 3, 0, CM::normal},
    });
    // PRINTFX_7: Illusion - normal
    addProg(7, EC::loop, {
        {PT::normal, PT::none,     PT::none, PT::shadow, 8, 0, CM::normal},
        {PT::normal, PT::shimmer2, PT::none, PT::shadow, 2, 0, CM::normal},
    });
    // PRINTFX_8: Unsummon
    addProg(8, EC::callback, {
        {PT::trans75, PT::water, PT::none, PT::none, 2, 0, CM::normal},
        {PT::trans50, PT::water, PT::none, PT::none, 3, 0, CM::normal},
        {PT::trans25, PT::water, PT::none, PT::none, 4, 0, CM::normal},
    });
    // PRINTFX_9: Disappear (teleport)
    addProg(9, EC::callback, {
        {PT::normal,  PT::water, PT::none, PT::none, 3,   0, CM::blue},
        {PT::trans75, PT::water, PT::none, PT::none, 3,  30, CM::blue},
        {PT::trans50, PT::water, PT::none, PT::none, 2,  70, CM::blue},
        {PT::trans25, PT::water, PT::none, PT::none, 2, 127, CM::blue},
    });
    // PRINTFX_10: Reappear (teleport)
    addProg(10, EC::end, {
        {PT::trans25, PT::water, PT::none, PT::none, 3, 127, CM::blue},
        {PT::trans50, PT::water, PT::none, PT::none, 3,  70, CM::blue},
        {PT::trans75, PT::water, PT::none, PT::none, 2,  30, CM::blue},
        {PT::normal,  PT::water, PT::none, PT::none, 2,   0, CM::blue},
    });
    // PRINTFX_11: Subvert
    addProg(11, EC::end, {
        {PT::trans75, PT::none, PT::none, PT::none, 3,  50, CM::normal},
        {PT::trans50, PT::none, PT::none, PT::none, 3, 100, CM::normal},
        {PT::trans75, PT::none, PT::none, PT::none, 2, 127, CM::normal},
        {PT::normal,  PT::none, PT::none, PT::none, 2,  50, CM::normal},
    });
    // PRINTFX_12: Illusion - wraith
    addProg(12, EC::loop, {
        {PT::trans50, PT::none,     PT::none, PT::shadow, 8, 0, CM::normal},
        {PT::trans50, PT::shimmer2, PT::none, PT::shadow, 2, 0, CM::normal},
    });
    // PRINTFX_13: Trans25
    addProg(13, EC::loop, {{PT::trans25, PT::none, PT::none, PT::shadow, 0, 0, CM::normal}});
    // PRINTFX_14: Summon Wraith
    addProg(14, EC::callback, {
        {PT::trans25, PT::shimmer8, PT::none, PT::none, 2, 0, CM::normal},
        {PT::trans25, PT::shimmer6, PT::none, PT::none, 3, 0, CM::normal},
        {PT::trans25, PT::shimmer3, PT::none, PT::none, 4, 0, CM::normal},
        {PT::trans50, PT::shimmer2, PT::none, PT::none, 5, 0, CM::normal},
    });
    // PRINTFX_15: Pink outline
    addProg(15, EC::loop, {{PT::normal, PT::outlinePink, PT::none, PT::none, 0, 0, CM::normal}});
    // PRINTFX_16: Gold outline
    addProg(16, EC::loop, {{PT::normal, PT::outlineGold, PT::none, PT::none, 0, 0, CM::normal}});

    return cat;
}

PrintFxPlaybackState startPrintFx(std::uint32_t programId) {
    PrintFxPlaybackState st;
    st.programId = programId;
    return st;
}

PrintFxPlaybackState startPrintFx(PrintFxId programId) {
    return startPrintFx(static_cast<std::uint32_t>(programId));
}

const assets::PrintFxStep* currentPrintFxStep(const PrintFxPlaybackState& state,
                                              const assets::PrintFxCatalog& catalog) {
    const auto* prog = findProgram(catalog, state.programId);
    if (!prog || prog->steps.empty())
        return nullptr;
    const std::size_t idx = std::min(state.stepIndex, prog->steps.size() - 1u);
    return &prog->steps[idx];
}

bool advancePrintFx(PrintFxPlaybackState& state,
                    const assets::PrintFxCatalog& catalog,
                    std::uint32_t ticks) {
    if (ticks == 0u || state.finished)
        return false;
    const auto* prog = findProgram(catalog, state.programId);
    if (!prog || prog->steps.empty())
        return false;

    bool changed = false;
    for (std::uint32_t t = 0; t < ticks && !state.finished; ++t) {
        ++state.totalTicks;
        const auto& step = prog->steps[std::min(state.stepIndex, prog->steps.size() - 1u)];
        // FrameSteps == 0 means hold indefinitely on this step (steady-state looping FX).
        if (step.frameSteps <= 0)
            continue;
        ++state.stepTick;
        if (state.stepTick >= static_cast<std::uint32_t>(step.frameSteps)) {
            state.stepTick = 0u;
            changed = true;
            if (state.stepIndex + 1u < prog->steps.size()) {
                ++state.stepIndex;
            } else {
                switch (prog->endCondition) {
                case assets::PrintFxEndCondition::loop:
                    state.stepIndex = 0u;
                    break;
                case assets::PrintFxEndCondition::end:
                    state.finished = true;
                    break;
                case assets::PrintFxEndCondition::callback:
                    state.finished = true;
                    state.callbackTriggered = true;
                    break;
                }
            }
        }
    }
    return changed;
}

std::size_t compositeSpriteWithPrintFx(Image& canvas,
                                       const Image& sprite,
                                       int dstX,
                                       int dstY,
                                       const SpritePrintFxParams& params,
                                       const std::optional<Rect>& clip) {
    if (!validRgb565Image(canvas) || !validRgb565Image(sprite))
        return 0;
    const Rect bounds = effectiveClip(canvas, clip);
    if (isEmptyRect(bounds))
        return 0;

    std::size_t total = 0;
    if (params.step.shadow == assets::SpritePrintType::shadow) {
        total += compositeSinglePass(canvas, sprite, dstX + params.shadowOffsetX,
                                     dstY + params.shadowOffsetY, assets::SpritePrintType::shadow,
                                     params, bounds);
    }
    total += compositeSinglePass(canvas, sprite, dstX, dstY, params.step.pass1, params, bounds);
    total += compositeSinglePass(canvas, sprite, dstX, dstY, params.step.pass2, params, bounds);
    total += compositeSinglePass(canvas, sprite, dstX, dstY, params.step.pass3, params, bounds);
    return total;
}

std::vector<SceneDraw> emitPrintFxSpriteDraws(const Image& sprite,
                                              int dstX,
                                              int dstY,
                                              Rect viewport,
                                              const SpritePrintFxParams& params,
                                              CompositeMode mode) {
    std::vector<SceneDraw> draws;
    if (!validRgb565Image(sprite) || viewport.left < 0 || viewport.top < 0 ||
        viewport.right <= viewport.left || viewport.bottom <= viewport.top) {
        return draws;
    }

    const int padLeft = std::max(0, -params.shadowOffsetX);
    const int padTop = std::max(0, -params.shadowOffsetY);
    const int padRight = std::max(0, params.shadowOffsetX);
    const int padBottom = std::max(0, params.shadowOffsetY);

    const int boxX0 = std::max(viewport.left, dstX - padLeft);
    const int boxY0 = std::max(viewport.top, dstY - padTop);
    const int boxX1 = std::min(viewport.right, dstX + sprite.width + padRight);
    const int boxY1 = std::min(viewport.bottom, dstY + sprite.height + padBottom);
    if (boxX1 <= boxX0 || boxY1 <= boxY0)
        return draws;

    Image scratch;
    scratch.width = boxX1 - boxX0;
    scratch.height = boxY1 - boxY0;
    scratch.pixels.assign(static_cast<std::size_t>(scratch.width) *
                              static_cast<std::size_t>(scratch.height),
                          0u);

    if (compositeSpriteWithPrintFx(scratch, sprite, dstX - boxX0, dstY - boxY0, params) == 0u)
        return draws;

    constexpr int kTile = 64;
    for (int ty = 0; ty < scratch.height; ty += kTile) {
        const int th = std::min(kTile, scratch.height - ty);
        for (int tx = 0; tx < scratch.width; tx += kTile) {
            const int tw = std::min(kTile, scratch.width - tx);

            int minX = tw, maxX = -1, minY = th, maxY = -1;
            for (int row = 0; row < th; ++row) {
                for (int col = 0; col < tw; ++col) {
                    if (readPixel(scratch, tx + col, ty + row) != 0u) {
                        minX = std::min(minX, col);
                        maxX = std::max(maxX, col);
                        minY = std::min(minY, row);
                        maxY = std::max(maxY, row);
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
            for (int row = 0; row < ch; ++row) {
                for (int col = 0; col < cw; ++col) {
                    tile.pixels[static_cast<std::size_t>(row) * static_cast<std::size_t>(cw) +
                                static_cast<std::size_t>(col)] =
                        readPixel(scratch, tx + minX + col, ty + minY + row);
                }
            }

            SceneDraw draw;
            draw.anchorX = boxX0 + tx + minX;
            draw.anchorY = boxY0 + ty + minY;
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

EffectRenderMetadata resolveEffectRenderMetadata(std::uint32_t effectId,
                                                 const assets::EffectTypeCatalog& catalog,
                                                 std::int32_t pixelsPerLightUnit) {
    EffectRenderMetadata meta;
    meta.effectId = effectId;
    const auto it = std::lower_bound(
        catalog.effects.begin(), catalog.effects.end(), effectId,
        [](const assets::EffectTypeSpec& a, std::uint32_t id) { return a.id < id; });
    if (it == catalog.effects.end() || it->id != effectId)
        return meta;
    const std::int32_t unit = std::max<std::int32_t>(1, pixelsPerLightUnit);
    meta.lightRadiusPixels = std::max<std::int32_t>(0, (it->lightSourceDiameter * unit) / 2);
    meta.lightSourceAffected = it->lightSourceAffected;
    meta.clippedToHeight = it->clippedToHeight;
    return meta;
}

std::size_t applyDynamicPointLight(Image& canvas,
                                   int centerX,
                                   int centerY,
                                   std::int32_t radiusPixels,
                                   Rgb8 lightColor,
                                   std::uint8_t intensity,
                                   const std::optional<Rect>& clip) {
    if (!validRgb565Image(canvas) || radiusPixels <= 0 || intensity == 0u)
        return 0;
    const Rect bounds = effectiveClip(canvas, clip);
    if (isEmptyRect(bounds))
        return 0;

    const int x0 = std::max(bounds.left, centerX - radiusPixels);
    const int y0 = std::max(bounds.top, centerY - radiusPixels);
    const int x1 = std::min(bounds.right, centerX + radiusPixels + 1);
    const int y1 = std::min(bounds.bottom, centerY + radiusPixels + 1);
    if (x1 <= x0 || y1 <= y0)
        return 0;

    const double invR2 = 1.0 / (double(radiusPixels) * double(radiusPixels));
    std::size_t modified = 0;
    for (int y = y0; y < y1; ++y) {
        const double dy = double(y - centerY);
        for (int x = x0; x < x1; ++x) {
            const double dx = double(x - centerX);
            const double dist2 = dx * dx + dy * dy;
            if (dist2 >= double(radiusPixels) * double(radiusPixels))
                continue;
            const double t = 1.0 - dist2 * invR2;
            const double falloff = t * t;
            const std::uint8_t localIntensity =
                clampByte(static_cast<int>(std::lround(double(intensity) * falloff)));
            if (localIntensity == 0u)
                continue;
            const std::uint16_t dstPx = readPixel(canvas, x, y);
            writePixel(canvas, x, y, blendRgb565Additive(dstPx, lightColor, localIntensity));
            ++modified;
        }
    }
    return modified;
}

std::vector<SceneDraw> emitDynamicPointLightDraws(const std::vector<DynamicPointLight>& lights,
                                                  Rect viewport,
                                                  std::size_t maxDraws) {
    std::vector<SceneDraw> draws;
    if (lights.empty() || maxDraws == 0u || viewport.right <= viewport.left ||
        viewport.bottom <= viewport.top) {
        return draws;
    }

    int unionX0 = viewport.right;
    int unionY0 = viewport.bottom;
    int unionX1 = viewport.left;
    int unionY1 = viewport.top;
    std::vector<DynamicPointLight> visibleLights;
    visibleLights.reserve(lights.size());
    for (const auto& light : lights) {
        if (light.radiusPixels <= 0 || light.intensity == 0u)
            continue;
        const int r = std::min<int>(light.radiusPixels, 256);
        const int lx0 = std::max(viewport.left, light.centerX - r);
        const int ly0 = std::max(viewport.top, light.centerY - r);
        const int lx1 = std::min(viewport.right, light.centerX + r + 1);
        const int ly1 = std::min(viewport.bottom, light.centerY + r + 1);
        if (lx1 <= lx0 || ly1 <= ly0)
            continue;
        DynamicPointLight clamped = light;
        clamped.radiusPixels = r;
        visibleLights.push_back(clamped);
        unionX0 = std::min(unionX0, lx0);
        unionY0 = std::min(unionY0, ly0);
        unionX1 = std::max(unionX1, lx1);
        unionY1 = std::max(unionY1, ly1);
    }
    if (visibleLights.empty() || unionX1 <= unionX0 || unionY1 <= unionY0)
        return draws;

    constexpr int kTile = 64;
    Image scratch;
    scratch.pixels.reserve(static_cast<std::size_t>(kTile) * static_cast<std::size_t>(kTile));

    for (int ty = unionY0; ty < unionY1 && draws.size() < maxDraws; ty += kTile) {
        const int th = std::min(kTile, unionY1 - ty);
        for (int tx = unionX0; tx < unionX1 && draws.size() < maxDraws; tx += kTile) {
            const int tw = std::min(kTile, unionX1 - tx);

            bool anyOverlap = false;
            for (const auto& l : visibleLights) {
                if (l.centerX + l.radiusPixels + 1 > tx && l.centerX - l.radiusPixels < tx + tw &&
                    l.centerY + l.radiusPixels + 1 > ty && l.centerY - l.radiusPixels < ty + th) {
                    anyOverlap = true;
                    break;
                }
            }
            if (!anyOverlap)
                continue;

            scratch.width = tw;
            scratch.height = th;
            scratch.pixels.assign(static_cast<std::size_t>(tw) * static_cast<std::size_t>(th), 0u);
            std::size_t modified = 0;
            for (const auto& l : visibleLights) {
                if (l.centerX + l.radiusPixels + 1 <= tx || l.centerX - l.radiusPixels >= tx + tw ||
                    l.centerY + l.radiusPixels + 1 <= ty || l.centerY - l.radiusPixels >= ty + th) {
                    continue;
                }
                modified += applyDynamicPointLight(
                    scratch, l.centerX - tx, l.centerY - ty, l.radiusPixels, l.color, l.intensity);
            }
            if (modified == 0u)
                continue;

            int minX = tw, maxX = -1, minY = th, maxY = -1;
            for (int row = 0; row < th; ++row) {
                for (int col = 0; col < tw; ++col) {
                    if (readPixel(scratch, col, row) != 0u) {
                        minX = std::min(minX, col);
                        maxX = std::max(maxX, col);
                        minY = std::min(minY, row);
                        maxY = std::max(maxY, row);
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
            for (int row = 0; row < ch; ++row) {
                for (int col = 0; col < cw; ++col) {
                    tile.pixels[static_cast<std::size_t>(row) * static_cast<std::size_t>(cw) +
                                static_cast<std::size_t>(col)] =
                        readPixel(scratch, minX + col, minY + row);
                }
            }

            SceneDraw draw;
            draw.anchorX = tx + minX;
            draw.anchorY = ty + minY;
            draw.visible = true;
            draw.clip = true;
            draw.viewport = viewport;
            draw.composite.mode = CompositeMode::additive;
            draw.colourRectangle = ColourRectangle{std::move(tile)};
            draws.push_back(std::move(draw));
        }
    }
    return draws;
}

} // namespace mnm::render
