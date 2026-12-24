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

// ---------------------------------------------------------------------------
// 5. Static PE32 Palette Colour-LUT, Twilight Desaturation & Underwater Shading
//    (Chaos.exe 40209ca7: 0x00582210..0x00582710, 0x005844e5..0x00584760;
//     see research/runtime/pe32-palette-lut-underwater.md — static wiring only)
// ---------------------------------------------------------------------------
inline constexpr double kPe32LumaWeightR = 0.30; // 0x005c7870
inline constexpr double kPe32LumaWeightG = 0.59; // 0x005c7878
inline constexpr double kPe32LumaWeightB = 0.11; // 0x005c7868

struct Pe32ShadeLutConfig {
    int lightCurve = 50;          // 0x005f18d0, clamp [0, 1000] (.data default 1)
    double lightPower = 2.2;      // 0x005f18d8, clamp [0.0, 1000.0] (.data default 2.0)
    int colourFactor = 50;        // 0x005f18d4, clamp [0, 1000] (.data default 1)
    double colourPower = 2.2;     // 0x005f18e0, clamp [0.0, 1000.0] (.data default 2.0)
    int uwLightCurve = 40;        // 0x005f18f8, clamp [0, 1000] (.data default 1)
    double uwLightPower = 2.2;    // 0x005f1900, clamp [0.0, 1000.0] (.data default 2.0)
    int uwColourFactor = 60;      // 0x005f18fc, clamp [0, 1000] (.data default 1)
    double uwColourPower = 2.2;   // 0x005f1908, clamp [0.0, 1000.0] (.data default 2.0)
    int uwLightGradient = 9;      // 0x00657fe4, clamp [0, 20] (.bss default 0)
    double redFactor = -0.3;      // 0x005e15d8 (.data default -0.3)
    double greenFactor = -0.1;    // 0x005e15e0 (.data default +0.1)
    double blueFactor = 0.6;      // 0x005e15e8 (.data default +0.7)
    bool isRgb555 = false;        // 0x006e1f88 (false = RGB565, true = RGB555)

    Pe32ShadeLutConfig clamped() const;

    static Pe32ShadeLutConfig retailDefaults() { return {}; }
    static Pe32ShadeLutConfig binaryDataDefaults() {
        Pe32ShadeLutConfig c;
        c.lightCurve = 1;
        c.lightPower = 2.0;
        c.colourFactor = 1;
        c.colourPower = 2.0;
        c.uwLightCurve = 1;
        c.uwLightPower = 2.0;
        c.uwColourFactor = 1;
        c.uwColourPower = 2.0;
        c.uwLightGradient = 0;
        c.redFactor = -0.3;
        c.greenFactor = 0.1;
        c.blueFactor = 0.7;
        return c;
    }
};

// Exact 0x005822d0 mapping {2,4,8,16,32,64,128,256} -> {7,6,5,4,3,2,1,0} (else 0).
int pe32ShadeLevelShift(int numLevels);

// Exact 0x0058252c..0x0058255c row darkness for 1-based row s in 1..N.
int pe32ShadeRowDarkness(int rowIndex1Based, int numLevels);

// Exact 0x005826d1..0x00582710 RGB555 vs RGB565 pixel packing.
std::uint16_t pe32PackRgb16(Rgb8 color, bool isRgb555 = false);

// Exact 0x005824dc..0x005826ad Hill-function twilight desaturation & darkness attenuation.
Rgb8 pe32ShadeRgbHill(Rgb8 src,
                      int darkness,
                      int lightCurve = 50,
                      double lightPower = 2.2,
                      int colourFactor = 50,
                      double colourPower = 2.2,
                      bool forceRow1Black = false);

// INTENTIONAL NATIVE FIX (RBF-06, see docs/retail-bug-fixes.md):
// Underwater RGB factor tint (0x00584672..0x00584737).
// When strictPe32Quirks=false (native default), pure-blue (0, 0, B) pixels apply blueFactor;
// set strictPe32Quirks=true to reproduce the 0x005846cf pure-blue skip bug.
Rgb8 pe32ApplyUnderwaterRgbTint(Rgb8 src,
                                double redFactor = -0.3,
                                double greenFactor = -0.1,
                                double blueFactor = 0.6,
                                bool strictPe32Quirks = false);

struct Pe32PaletteShadeTable {
    int numLevels = 0;
    int levelShift = 0;
    bool isRgb555 = false;
    std::vector<std::uint16_t> entries; // numLevels * 256 packed 16-bit entries

    std::uint16_t lookup(int rowZeroBased, std::uint8_t paletteIndex) const;
    // Converts Chaos.exe signed light [-127, 0] via (light + 127) >> levelShift.
    std::uint16_t lookupByLightValue(std::int8_t pe32Light, std::uint8_t paletteIndex) const;
};

// Exact 0x005824c0 palette shade LUT builder (row 0 = s=1 black .. row N-1 = brightest).
Pe32PaletteShadeTable buildPe32PaletteShadeTable(
    const std::array<Rgb8, 256>& basePalette,
    int numLevels,
    const Pe32ShadeLutConfig& cfg = Pe32ShadeLutConfig::retailDefaults());

// INTENTIONAL NATIVE FIX (RBF-06, see docs/retail-bug-fixes.md):
// Underwater palette shade LUT builder (0x005844e5..0x00584760).
// When strictPe32Quirks=false (native default), uses cfg.uwLightPower and applies blueFactor
// to pure-blue pixels; set strictPe32Quirks=true to reproduce 0x005844eb & 0x005846cf bugs.
Pe32PaletteShadeTable buildPe32UnderwaterPaletteShadeTable(
    const std::array<Rgb8, 256>& basePalette,
    int numLevels,
    const Pe32ShadeLutConfig& cfg = Pe32ShadeLutConfig::retailDefaults(),
    bool strictPe32Quirks = false);

// Applies PE32 Hill-curve darkness (and optional underwater tint) in place onto an RGB565 Image.
std::size_t applyPe32HillShadeToRgb565Image(
    Image& image,
    int darkness,
    const Pe32ShadeLutConfig& cfg = Pe32ShadeLutConfig::retailDefaults(),
    bool underwater = false,
    std::optional<std::uint16_t> transparentKey = std::uint16_t{0u},
    bool strictPe32Quirks = false);

} // namespace mnm::render
