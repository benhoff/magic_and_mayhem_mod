#pragma once

#include "../../renderer/scenes/spell_vfx.hpp"
#include "native_source.hpp"
#include "../native-encounter/campaign_mission.hpp"
#include "../../reconstruction/rendering/terrain_traversal.hpp"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace mnm::scene {

struct EncounterVfxFowStats {
  std::size_t groundRings = 0;
  std::size_t projectiles = 0;
  std::size_t beams = 0;
  std::size_t vfxDraws = 0;
  std::size_t fowDraws = 0;
};

// Projects active Stage S5/S6 spell effects, creature projectiles, wizard
// cast-windup auras, observation beacons, and open S7b mission portals into a
// pure-native SpellVfxFrame using the exact TerrainViewProjection camera.
render::SpellVfxFrame buildEncounterSpellVfxFrame(
    const command_session::Continuation &state,
    const reconstruction::TerrainCamera &camera,
    render::Rect viewport,
    const std::vector<encounter::MissionPortal> *missionPortals = nullptr);

// Builds the exact inverse screen-to-map-cell affine transform matching
// TerrainViewProjection across all 4 camera orientations (view 0..3).
render::IsometricFogTransform buildEncounterFogTransform(
    int mapWidth,
    int mapHeight,
    int mapLayers,
    const reconstruction::TerrainCamera &camera);

// Emits GPU-ready <=64x64 ColourRectangle SceneDraws for in-world spell VFX
// (additive RGB565 glow) followed by feathered isometric Fog-of-War shroud tiles
// (quarterSource / half / quarterDestination). Zero CPU readbacks.
std::vector<render::SceneDraw> buildEncounterPostDraws(
    const command_session::Continuation &state,
    const reconstruction::TerrainCamera &camera,
    render::Rect viewport,
    bool enableSpellVfx,
    bool enableFogOfWar,
    const std::vector<std::uint8_t> &visibilityStates,
    const std::vector<encounter::MissionPortal> *missionPortals,
    std::size_t maxAdditionalDraws,
    EncounterVfxFowStats *outStats = nullptr);

} // namespace mnm::scene
