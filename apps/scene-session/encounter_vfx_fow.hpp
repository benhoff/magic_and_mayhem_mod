#pragma once

#include "../../renderer/scenes/ambient_weather.hpp"
#include "../../renderer/scenes/pe32_light_fow_mist.hpp"
#include "../../renderer/scenes/pe32_vfx_particles.hpp"
#include "../../renderer/scenes/spell_vfx.hpp"
#include "../../renderer/scenes/sprite_printfx.hpp"
#include "native_source.hpp"
#include "../native-encounter/campaign_mission.hpp"
#include "../../reconstruction/rendering/terrain_traversal.hpp"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace mnm::scene {

struct EncounterVfxFowStats {
  std::size_t groundRings = 0;
  std::size_t projectiles = 0;
  std::size_t beams = 0;
  std::size_t vfxDraws = 0;
  std::size_t pe32Particles = 0;
  std::size_t pe32ParticleDraws = 0;
  std::size_t pe32LightningSegments = 0;
  std::size_t pe32LightningDraws = 0;
  std::size_t pe32MagicMistDraws = 0;
  std::size_t dynamicLights = 0;
  std::size_t dynamicLightDraws = 0;
  std::size_t waterTiles = 0;
  std::size_t waterDraws = 0;
  std::size_t weatherDraws = 0;
  std::size_t fowDraws = 0;
  std::size_t fowShadedTiles = 0;
};

struct EncounterEnvironmentConfig {
  bool enableWaterVfx = false;
  bool enableWeatherVfx = false;
  unsigned waterLevel = 0;
  render::WeatherConfig weather{};
  render::WaterSurfaceStyle waterStyle{};
  const std::vector<reconstruction::TerrainValidityRecord> *terrainCatalog = nullptr;
  std::size_t maxWaterTiles = 192u;
};

// Resolves a SceneRenderer-ready (additive, zero-dark-box) ambient weather
// configuration for a realm label ("Celtic/...", "Greek/...", "Medieval/...")
// and local region ID.
render::WeatherConfig resolveEncounterWeatherConfig(
    std::string_view realmLabel,
    std::int32_t regionId = 1);

// Projects visible open water tiles at `waterLevel` into animated WaterTileInstances
// with automatic shoreline foam masks, respecting viewport bounds and Fog-of-War.
std::vector<render::WaterTileInstance> buildEncounterWaterTiles(
    const command_session::Continuation &state,
    const reconstruction::TerrainCamera &camera,
    render::Rect viewport,
    unsigned waterLevel,
    const std::vector<reconstruction::TerrainValidityRecord> *terrainCatalog,
    const std::vector<std::uint8_t> &visibilityStates,
    std::size_t maxWaterTiles = 192u);

// Projects active Stage S5/S6 spell effects, creature projectiles, wizard
// cast-windup auras, observation beacons, and open S7b mission portals into a
// pure-native SpellVfxFrame using the exact TerrainViewProjection camera.
render::SpellVfxFrame buildEncounterSpellVfxFrame(
    const command_session::Continuation &state,
    const reconstruction::TerrainCamera &camera,
    render::Rect viewport,
    const std::vector<encounter::MissionPortal> *missionPortals = nullptr,
    double visualTickOffset = 0.0,
    const std::vector<encounter::RealmPowerSite> *powerSites = nullptr,
    const std::vector<std::uint8_t> &visibilityStates = {},
    bool enableFogOfWar = false,
    bool suppressFallbackLightningBeams = false);

// Builds the exact inverse screen-to-map-cell affine transform matching
// TerrainViewProjection across all 4 camera orientations (view 0..3).
render::IsometricFogTransform buildEncounterFogTransform(
    int mapWidth,
    int mapHeight,
    int mapLayers,
    const reconstruction::TerrainCamera &camera);

// Builds FXA dynamic point lights for active spells, projectiles, cast windups,
// observation beacons, and open mission portals using effects.cfg metadata.
std::vector<render::DynamicPointLight> buildEncounterDynamicLights(
    const command_session::Continuation &state,
    const reconstruction::TerrainCamera &camera,
    render::Rect viewport,
    const assets::EffectTypeCatalog *effectCatalog = nullptr,
    const std::vector<encounter::MissionPortal> *missionPortals = nullptr,
    const std::vector<encounter::RealmPowerSite> *powerSites = nullptr,
    const std::vector<std::uint8_t> &visibilityStates = {},
    bool enableFogOfWar = false);

// Projects active PE32 1,792-slot VFX particles (spell-cast sparks, blood droplets,
// textured gore chunks, and Pestilence flies) through TerrainViewProjection into
// bounded GPU-ready ColourRectangle SceneDraws (FOW-culled, zero CPU readbacks).
std::vector<render::SceneDraw> emitEncounterPe32ParticleDraws(
    const render::Pe32ParticleManager &manager,
    const command_session::Continuation &state,
    const reconstruction::TerrainCamera &camera,
    render::Rect viewport,
    const std::vector<std::uint8_t> &visibilityStates,
    bool enableFogOfWar,
    std::size_t maxDraws,
    double visualTickOffset = 0.0);

// Projects active PE32 3D midpoint-displacement lightning pool segments
// (0x004e08a0 / 0x004e0f00) through TerrainViewProjection into bounded GPU-ready
// additive ColourRectangle SceneDraws (FOW-culled, zero CPU readbacks).
std::vector<render::SceneDraw> emitEncounterPe32LightningDraws(
    const render::Pe32LightningPool &pool,
    const command_session::Continuation &state,
    const reconstruction::TerrainCamera &camera,
    render::Rect viewport,
    const std::vector<std::uint8_t> &visibilityStates,
    bool enableFogOfWar,
    std::size_t maxDraws = 128u);

// Projects active PE32 Magic Mist cells (0x00534380) through TerrainViewProjection
// into bounded GPU-ready ColourRectangle SceneDraws (FOW-culled, zero CPU readbacks).
std::vector<render::SceneDraw> emitEncounterMagicMistDraws(
    const render::Pe32MagicMistGrid &mist,
    const command_session::Continuation &state,
    const reconstruction::TerrainCamera &camera,
    render::Rect viewport,
    const std::vector<std::uint8_t> &visibilityStates,
    bool enableFogOfWar,
    std::size_t maxDraws = 128u);

// Emits GPU-ready <=64x64 ColourRectangle SceneDraws for animated water-tile
// shimmer/foam, in-world spell VFX (additive RGB565 glow), PE32 VFX particles,
// PE32 Magic Mist, FXA dynamic point lights, feathered isometric Fog-of-War shroud
// tiles, and atmospheric ambient weather. Zero CPU readbacks.
std::vector<render::SceneDraw> buildEncounterPostDraws(
    const command_session::Continuation &state,
    const reconstruction::TerrainCamera &camera,
    render::Rect viewport,
    bool enableSpellVfx,
    bool enableFogOfWar,
    const std::vector<std::uint8_t> &visibilityStates,
    const std::vector<encounter::MissionPortal> *missionPortals,
    std::size_t maxAdditionalDraws,
    EncounterVfxFowStats *outStats = nullptr,
    const assets::EffectTypeCatalog *effectCatalog = nullptr,
    const EncounterEnvironmentConfig *environment = nullptr,
    double visualTickOffset = 0.0,
    const std::vector<render::SceneDraw> *precomputedFowDraws = nullptr,
    const render::Pe32ParticleManager *pe32Particles = nullptr,
    const render::Pe32MagicMistGrid *pe32MagicMist = nullptr,
    const std::vector<encounter::RealmPowerSite> *powerSites = nullptr,
    const render::Pe32LightningPool *pe32Lightning = nullptr,
    const std::vector<render::SceneDraw> *precomputedWaterDraws = nullptr,
    std::size_t precomputedWaterTileCount = 0u);

} // namespace mnm::scene
