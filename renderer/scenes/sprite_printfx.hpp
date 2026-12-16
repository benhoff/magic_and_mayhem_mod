#pragma once

#include "../../assets/encrypted_cfg_catalog.hpp"
#include "spell_vfx.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace mnm::render {

// ---------------------------------------------------------------------------
// 1. Palette & Pixel Colour-LUT Processor (CFG/Encrypted/tables.cfg)
// ---------------------------------------------------------------------------
enum class ColorLutEffect : std::uint8_t {
    normal = 0,
    stone = 1,   // Petrify / Stone ([STONE_EFFECT])
    metal = 2,   // Iron Skin / Metal ([METAL_EFFECT])
    redTint = 3, // Blood Lust / Berserk ([REDTINT_EFFECT])
    pale = 4,    // Undead / Ghostly ([PALE_EFFECT])
    blue = 5,    // Teleport / Arcane ([PRINTFX_*] CFX_BLUE)
};

struct ColorLutConfig {
    assets::StoneEffectTable stone{0.50, 120, 5};
    assets::MetalEffectTable metal{0.10, 80, 5, 30, 0};
    assets::RedTintEffectTable redTint{0.25};
};

ColorLutConfig canonicalInstalledColorLutConfig();
ColorLutConfig colorLutConfigFromCatalog(const assets::ColorTableCatalog& catalog);

// Transforms a single RGB8 color using the requested Colour-LUT mode.
// Deterministic for any given (src, effect, cfg, speckleSeed).
Rgb8 transformColorLut(Rgb8 src,
                       ColorLutEffect effect,
                       const ColorLutConfig& cfg = canonicalInstalledColorLutConfig(),
                       std::uint32_t speckleSeed = 0);

// Builds a 256-entry RGB565 colour lookup table for indexed sprites.
std::array<std::uint16_t, 256> buildPaletteRgb565Lut(
    const std::array<Rgb8, 256>& basePalette,
    ColorLutEffect effect,
    const ColorLutConfig& cfg = canonicalInstalledColorLutConfig(),
    std::uint32_t seed = 0);

// Applies a Colour-LUT in place onto an RGB565 Image while leaving optional
// color-key transparent pixels untouched. Returns modified pixel count.
std::size_t applyColorLutToRgb565Image(
    Image& image,
    ColorLutEffect effect,
    std::optional<std::uint16_t> transparentKey = std::uint16_t{0u},
    const ColorLutConfig& cfg = canonicalInstalledColorLutConfig(),
    std::uint32_t seed = 0);

// ---------------------------------------------------------------------------
// 2. Multi-Step PrintFX State Machine (CFG/Encrypted/printfx.cfg)
// ---------------------------------------------------------------------------
enum class PrintFxId : std::uint32_t {
    normal = 0,
    fadeIn = 1,
    fadeOut = 2,
    trans50 = 3,
    outlineBlue = 4,
    summon = 5,
    flash = 6,
    illusionNormal = 7,
    unsummon = 8,
    disappearTeleport = 9,
    reappearTeleport = 10,
    subvert = 11,
    illusionWraith = 12,
    trans25 = 13,
    summonWraith = 14,
    outlinePink = 15,
    outlineGold = 16,
};

// Built-in 17-program catalog matching shipped CFG/Encrypted/printfx.cfg so
// renderer tests require zero installed media.
assets::PrintFxCatalog canonicalInstalledPrintFxCatalog();

struct PrintFxPlaybackState {
    std::uint32_t programId = 0;
    std::size_t stepIndex = 0;
    std::uint32_t stepTick = 0;
    std::uint32_t totalTicks = 0;
    bool finished = false;
    bool callbackTriggered = false;
};

PrintFxPlaybackState startPrintFx(std::uint32_t programId);
PrintFxPlaybackState startPrintFx(PrintFxId programId);

const assets::PrintFxStep* currentPrintFxStep(const PrintFxPlaybackState& state,
                                              const assets::PrintFxCatalog& catalog);

// Advances a PrintFX playback state by `ticks` frames.
// Returns true if the state changed (step transitioned, looped, finished, or callback fired).
bool advancePrintFx(PrintFxPlaybackState& state,
                    const assets::PrintFxCatalog& catalog,
                    std::uint32_t ticks = 1);

// ---------------------------------------------------------------------------
// 3. Multi-Pass RGB565 Sprite PrintFX Compositor & SceneDraw Emitter
// ---------------------------------------------------------------------------
struct SpritePrintFxParams {
    assets::PrintFxStep step{};
    ColorLutEffect statusColorLut = ColorLutEffect::normal;
    ColorLutConfig colorConfig = canonicalInstalledColorLutConfig();
    std::uint16_t transparentKey = 0u;
    std::uint32_t frameSeed = 0u;
    int shadowOffsetX = 4;
    int shadowOffsetY = 2;
};

// Composites an RGB565 sprite onto an RGB565 canvas using shadow + Pass1..3,
// ColourFX/status LUT, LightAdjuster brightening, outlines, shimmer, and water ripple.
// Returns number of destination pixels modified.
std::size_t compositeSpriteWithPrintFx(Image& canvas,
                                       const Image& sprite,
                                       int dstX,
                                       int dstY,
                                       const SpritePrintFxParams& params,
                                       const std::optional<Rect>& clip = std::nullopt);

// Rasterizes a PrintFX-processed sprite into <=64x64 ColourRectangle SceneDraw
// tiles compatible with SceneRenderer::validate().
std::vector<SceneDraw> emitPrintFxSpriteDraws(const Image& sprite,
                                              int dstX,
                                              int dstY,
                                              Rect viewport,
                                              const SpritePrintFxParams& params,
                                              CompositeMode mode = CompositeMode::copy);

// ---------------------------------------------------------------------------
// 4. Effect Lighting & Height-Clip Metadata (CFG/Encrypted/effects.cfg)
// ---------------------------------------------------------------------------
struct EffectRenderMetadata {
    std::uint32_t effectId = 0;
    std::int32_t lightRadiusPixels = 0;
    bool lightSourceAffected = true;
    bool clippedToHeight = false;
};

EffectRenderMetadata resolveEffectRenderMetadata(std::uint32_t effectId,
                                                 const assets::EffectTypeCatalog& catalog,
                                                 std::int32_t pixelsPerLightUnit = 16);

// Additive radial dynamic point light on an RGB565 canvas (for FXA light sources).
std::size_t applyDynamicPointLight(Image& canvas,
                                   int centerX,
                                   int centerY,
                                   std::int32_t radiusPixels,
                                   Rgb8 lightColor,
                                   std::uint8_t intensity,
                                   const std::optional<Rect>& clip = std::nullopt);

struct DynamicPointLight {
    int centerX = 0;
    int centerY = 0;
    std::int32_t radiusPixels = 0;
    Rgb8 color{};
    std::uint8_t intensity = 0;
};

// Rasterizes one or more radial FXA point lights into bounded <=64x64 additive
// RGB565 ColourRectangle SceneDraw tiles compatible with SceneRenderer::validate().
std::vector<SceneDraw> emitDynamicPointLightDraws(const std::vector<DynamicPointLight>& lights,
                                                  Rect viewport,
                                                  std::size_t maxDraws = 256);

} // namespace mnm::render
