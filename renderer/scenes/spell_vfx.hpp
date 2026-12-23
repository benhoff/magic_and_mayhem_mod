#pragma once

#include "pe32_iso_projection.hpp"
#include "pe32_vfx_particles.hpp"
#include "scene_renderer.hpp"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

namespace mnm::render {

struct Rgb8 {
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
};

std::uint16_t packRgb565(Rgb8 color);
Rgb8 unpackRgb565(std::uint32_t pixel);
std::uint16_t blendRgb565Alpha(std::uint32_t dstPixel, Rgb8 src, std::uint8_t alpha);
std::uint16_t blendRgb565Additive(std::uint32_t dstPixel, Rgb8 src, std::uint8_t intensity);

enum class VfxRingStyle : std::uint8_t {
    solid = 0,
    dashed = 1,
    pulsingAura = 2,
    hazardFill = 3,
};

// Isometric-friendly ground ellipse for persistent hazards, totems, portals,
// and cast-windup auras.
struct VfxGroundRing {
    float centerX = 0.0f;
    float centerY = 0.0f;
    float radiusX = 32.0f;
    float radiusY = 16.0f;
    float thickness = 2.0f;
    Rgb8 rimColor{255, 192, 80};
    Rgb8 fillColor{220, 96, 24};
    std::uint8_t rimAlpha = 220;
    std::uint8_t fillAlpha = 64;
    bool additive = true;
    VfxRingStyle style = VfxRingStyle::solid;
    float phase = 0.0f; // Normalized animation phase [0, 1).
};

// Deterministic midpoint-jittered lightning bolt or magic beam with additive bloom.
struct VfxBeam {
    float x0 = 0.0f;
    float y0 = 0.0f;
    float x1 = 0.0f;
    float y1 = 0.0f;
    Rgb8 coreColor{235, 248, 255};
    Rgb8 glowColor{80, 175, 255};
    float coreRadius = 1.4f;
    float glowRadius = 4.2f;
    float jaggedness = 9.0f;
    std::uint32_t segments = 8;
    std::uint32_t seed = 17;
    std::uint8_t intensity = 255;
};

// Tapered glowing projectile (Fireball, Magic Sphere, Ice/Poison bolt) with spark tail.
struct VfxProjectileTrail {
    float tailX = 0.0f;
    float tailY = 0.0f;
    float headX = 0.0f;
    float headY = 0.0f;
    Rgb8 headColor{255, 244, 196};
    Rgb8 tailColor{255, 92, 20};
    float headRadius = 5.0f;
    float tailRadius = 1.2f;
    std::uint8_t intensity = 255;
    std::uint32_t seed = 31;
    bool sparks = true;
};

// Pre-subdivided 2D projected segment from the PE32 3D midpoint-displacement
// fractal lightning pool (0x004e08a0 / 0x004e0f00) rendered with additive glow.
struct VfxLightningSegment {
    float x0 = 0.0f;
    float y0 = 0.0f;
    float x1 = 0.0f;
    float y1 = 0.0f;
    Rgb8 coreColor{244, 252, 255};
    Rgb8 glowColor{84, 194, 255};
    float coreRadius = 1.6f;
    float glowRadius = 4.6f;
    std::uint8_t intensity = 255;
    bool endpointFlashes = false;
};

struct SpellVfxFrame {
    std::vector<VfxGroundRing> groundRings;
    std::vector<VfxProjectileTrail> projectiles;
    std::vector<VfxBeam> beams;
    std::vector<VfxLightningSegment> lightningSegments;
};

// Convenience style presets for Magic & Mayhem Stage S6 spells.
VfxGroundRing makeHazardRing(float cx, float cy, float rx, float ry, Rgb8 rim, Rgb8 fill,
                             float phase = 0.0f);
VfxGroundRing makeTotemRing(float cx, float cy, float rx, float ry, Rgb8 rim, float phase = 0.0f);
VfxGroundRing makeCastWindupRing(float cx, float cy, float rx, float ry, float progress,
                                 Rgb8 auraColor = {120, 210, 255});

// Direct RGB565 Image rasterizers (bounds-checked, no-op on invalid/non-finite inputs).
// Return number of pixels modified.
std::size_t drawGroundRing(Image& canvas,
                           const VfxGroundRing& ring,
                           const std::optional<Rect>& clip = std::nullopt);
std::size_t drawLightningArc(Image& canvas,
                             const VfxBeam& beam,
                             const std::optional<Rect>& clip = std::nullopt);
std::size_t drawLightningSegment(Image& canvas,
                                 const VfxLightningSegment& seg,
                                 const std::optional<Rect>& clip = std::nullopt);
std::size_t drawProjectileTrail(Image& canvas,
                                const VfxProjectileTrail& trail,
                                const std::optional<Rect>& clip = std::nullopt);
std::size_t renderSpellVfx(Image& canvas,
                           const SpellVfxFrame& frame,
                           const std::optional<Rect>& clip = std::nullopt);

// Projects active 3D PE32 midpoint-displacement lightning segments (0x004e08a0)
// through a 3D sub-tile -> 2D screen projection callback into VfxLightningSegments.
std::vector<VfxLightningSegment> projectPe32LightningSegments(
    const Pe32LightningPool& pool,
    const std::function<std::pair<float, float>(int subX, int subY, int subZ)>& projectFn,
    const std::optional<Rect>& viewport = std::nullopt,
    float margin = 64.0f);

// Convenience projection using Chaos.exe 0x004f80f0 Pe32IsoCamera.
std::vector<VfxLightningSegment> projectPe32LightningSegments(
    const Pe32LightningPool& pool,
    const Pe32IsoCamera& camera,
    int mapWidthTiles,
    int mapHeightTiles,
    const std::optional<Rect>& viewport = std::nullopt,
    float margin = 64.0f);

// Rasterizes SpellVfxFrame into tightly clipped <=64x64 ColourRectangle SceneDraw tiles
// compatible with SceneRenderer::validate() and GlBlitter compositing.
std::vector<SceneDraw> emitSpellVfxDraws(const SpellVfxFrame& frame,
                                         Rect viewport,
                                         CompositeMode mode = CompositeMode::half);

enum class FogCellState : std::uint8_t {
    unexplored = 0,
    explored = 1,
    visible = 2,
};

struct FogOfWarGrid {
    int width = 0;
    int height = 0;
    // Continuous per-cell visibility in [0, 255]: 0=unexplored, 128=explored shroud, 255=visible.
    std::vector<std::uint8_t> visibility;
    float originX = 0.0f;
    float originY = 0.0f;
    float cellWidth = 32.0f;
    float cellHeight = 32.0f;

    static FogOfWarGrid fromStates(int w,
                                   int h,
                                   const std::vector<FogCellState>& states,
                                   float cellW = 32.0f,
                                   float cellH = 32.0f,
                                   float originX = 0.0f,
                                   float originY = 0.0f);
};

struct FogOfWarStyle {
    Rgb8 unexploredTint{8, 10, 18};
    Rgb8 shroudTint{28, 36, 56};
    std::uint8_t unexploredBrightness = 24; // 0..255 multiplier on original pixel
    std::uint8_t shroudBrightness = 116;    // 0..255 multiplier on explored shroud
    bool bilinearFeather = true;
};

// Applies smooth bilinear-feathered (or stepped) fog-of-war darkening onto an RGB565 canvas.
// Fully visible pixels (sampled visibility == 255) are preserved bit-for-bit untouched.
// Returns number of pixels darkened.
std::size_t applyFeatheredFogOfWar(Image& canvas,
                                   const FogOfWarGrid& grid,
                                   const FogOfWarStyle& style = {},
                                   const std::optional<Rect>& clip = std::nullopt);

// Affine screen-to-map-cell mapping for isometric fog-of-war emission:
//   cellX(sx, sy) = originCellX + (sx - centerX) * dCellX_dx + (sy - centerY) * dCellX_dy
//   cellY(sx, sy) = originCellY + (sx - centerX) * dCellY_dx + (sy - centerY) * dCellY_dy
struct IsometricFogTransform {
    float centerX = 0.0f;
    float centerY = 0.0f;
    float originCellX = 0.0f;
    float originCellY = 0.0f;
    float dCellX_dx = 0.0f;
    float dCellX_dy = 0.0f;
    float dCellY_dx = 0.0f;
    float dCellY_dy = 0.0f;
};

struct IsometricFogStyle {
    Rgb8 unexploredTint{8, 12, 22}; // Blended at 75% src (quarterDestination)
    Rgb8 shroudTint{18, 24, 42};    // Blended at 50% src (half)
    Rgb8 featherTint{24, 30, 48};   // Blended at 25% src (quarterSource)
    int minTileSize = 8;            // Subdivision floor along transition bands (4..64)
    bool bilinearFeather = true;    // Smooth bilinear sampling across cell boundaries
};

// Emits quadtree-subdivided <=64x64 ColourRectangle SceneDraw tiles covering
// darkened (unexplored, explored shroud, and feathered edge) viewport regions
// using GPU compositing modes (zero CPU readbacks). Fully visible regions emit
// zero draws so underlying terrain and units remain bit-for-bit untouched.
// Accepts visibilityStates encoded either as {0=unexplored, 1=explored, 2=visible}
// or continuous [0..255] values (when any entry > 2).
std::vector<SceneDraw> emitIsometricFogOfWarDraws(
    int mapWidth,
    int mapHeight,
    const std::vector<std::uint8_t>& visibilityStates,
    const IsometricFogTransform& transform,
    Rect viewport,
    const IsometricFogStyle& style = {});

} // namespace mnm::render
