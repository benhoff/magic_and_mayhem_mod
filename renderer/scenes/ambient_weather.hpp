#pragma once

#include "scene_renderer.hpp"
#include "spell_vfx.hpp"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace mnm::render {

// ---------------------------------------------------------------------------
// 1. Pure-native Biome & Atmospheric Weather Effects (<=64x64 SceneDraw tiles)
// ---------------------------------------------------------------------------
enum class WeatherKind : std::uint8_t {
    none = 0,
    rain = 1,
    heavyStorm = 2,
    snow = 3,
    mist = 4,
    embers = 5,
    fireflies = 6,
};

const char* weatherKindName(WeatherKind kind);

struct WeatherConfig {
    WeatherKind kind = WeatherKind::none;
    float intensity = 0.65f; // [0.0, 1.0]; 0 emits no particles
    float windX = -0.35f;    // Horizontal drift factor
    float speedScale = 1.0f; // Time multiplier (>0)
    Rgb8 primaryColor{170, 205, 240};
    Rgb8 secondaryColor{225, 240, 255};
    std::uint32_t seed = 104729u;
    std::uint32_t maxParticles = 192u; // Hard upper bound per viewport
    CompositeMode compositeMode = CompositeMode::half;
};

// Canonical Magic & Mayhem biome presets for Celtic (0), Greek (1), and Medieval (2) realms.
WeatherConfig weatherPresetForRealm(std::uint32_t realmIndex, std::uint32_t localRegionId = 1);

// Direct RGB565 Image rasterizer for atmospheric weather (bounds-checked, deterministic,
// camera-parallax coherent, fail-closed on invalid/non-finite inputs).
// Returns the number of pixels written/modified.
std::size_t renderAmbientWeather(Image& canvas,
                                 const WeatherConfig& config,
                                 float timeSeconds,
                                 float cameraX = 0.0f,
                                 float cameraY = 0.0f,
                                 const std::optional<Rect>& clip = std::nullopt);

// Emits tightly-cropped <=64x64 ColourRectangle SceneDraw tiles validated by SceneRenderer.
std::vector<SceneDraw> emitAmbientWeatherDraws(const WeatherConfig& config,
                                               Rect viewport,
                                               float timeSeconds,
                                               float cameraX = 0.0f,
                                               float cameraY = 0.0f);

// ---------------------------------------------------------------------------
// 2. Animated Isometric Water-Tile Shimmer & Shoreline Foam
// ---------------------------------------------------------------------------
namespace WaterShoreMask {
constexpr std::uint8_t none = 0u;
constexpr std::uint8_t north = 1u << 0; // (gridX, gridY - 1) is dry land
constexpr std::uint8_t east = 1u << 1;  // (gridX + 1, gridY) is dry land
constexpr std::uint8_t south = 1u << 2; // (gridX, gridY + 1) is dry land
constexpr std::uint8_t west = 1u << 3;  // (gridX - 1, gridY) is dry land
} // namespace WaterShoreMask

struct WaterTileInstance {
    int screenX = 0;            // Isometric diamond center X in screen/viewport coordinates
    int screenY = 0;            // Isometric diamond center Y in screen/viewport coordinates
    int halfWidth = 32;         // Diamond half-width in pixels (clamped [4, 64])
    int halfHeight = 16;        // Diamond half-height in pixels (clamped [2, 32])
    std::int32_t gridX = 0;     // World grid X for spatially continuous wave phase
    std::int32_t gridY = 0;     // World grid Y for spatially continuous wave phase
    std::uint8_t shoreMask = 0; // WaterShoreMask bits for animated shoreline foam edges
    bool deepWater = false;     // Deeper tiles carry subtle darker caustic contrast
};

struct WaterSurfaceStyle {
    Rgb8 shimmerHighlight{210, 242, 255};
    Rgb8 causticTint{88, 172, 224};
    Rgb8 foamColor{236, 248, 255};
    float waveSpeed = 1.6f;
    float shimmerDensity = 0.65f; // [0.0, 1.0]
    bool enableShoreFoam = true;
    CompositeMode shimmerMode = CompositeMode::additive;
    CompositeMode foamMode = CompositeMode::half;
};

// Computes WaterShoreMask for tile (x, y) from a row-major map grid where non-zero means water.
// Out-of-bounds neighbors do not count as dry land (open sea/river edge).
std::uint8_t computeWaterShoreMask(int mapWidth,
                                   int mapHeight,
                                   const std::vector<std::uint8_t>& isWaterGrid,
                                   int x,
                                   int y);

// Direct RGB565 Image rasterizer for animated water shimmer & shoreline foam.
// Returns the number of pixels modified.
std::size_t renderWaterEffects(Image& canvas,
                               const std::vector<WaterTileInstance>& waterTiles,
                               float timeSeconds,
                               const WaterSurfaceStyle& style = {},
                               const std::optional<Rect>& clip = std::nullopt);

// Emits tightly-cropped <=64x64 ColourRectangle SceneDraw tiles for water shimmer (additive)
// and shoreline foam (half-alpha) validated by SceneRenderer.
std::vector<SceneDraw> emitWaterSurfaceDraws(const std::vector<WaterTileInstance>& waterTiles,
                                             Rect viewport,
                                             float timeSeconds,
                                             const WaterSurfaceStyle& style = {});

// Convenience helper emitting water layer first followed by atmospheric weather layer.
std::vector<SceneDraw> emitAmbientEnvironmentDraws(const WeatherConfig& weather,
                                                   const std::vector<WaterTileInstance>& waterTiles,
                                                   Rect viewport,
                                                   float timeSeconds,
                                                   float cameraX = 0.0f,
                                                   float cameraY = 0.0f,
                                                   const WaterSurfaceStyle& waterStyle = {});

} // namespace mnm::render
