#pragma once
#include "../../assets/map.hpp"
#include "../../game/simulation/combat.hpp"
#include "../../game/simulation/creature_encounter.hpp"
#include "../../reconstruction/animation/placement.hpp"
#include "../../reconstruction/rendering/terrain_lighting_cycle.hpp"
#include "../../renderer/scenes/sprite_printfx.hpp"
#include "../../renderer/sprites/sprite.hpp"
#include "camera_binding.hpp"
namespace mnm::scene {
// Semantic values, never an original pool pointer or a wire C++ layout.
struct SceneIdentity {
  game::Family family = game::Family::creature;
  std::uint32_t slot = 0, generation = 0;
  std::uint64_t token() const;
  bool operator<(const SceneIdentity &other) const;
  bool operator==(const SceneIdentity &other) const;
};
// Inputs of a width-one body before the raster consumer applies clipping.
struct SceneCreatureBodyPose {
  SceneIdentity identity;
  game::Point cell, fine;
  reconstruction::AnimationOffset residual, cellAnchor, frameOffset;
  int visualLayer, priority;
};
struct SceneCreatureBodyPlacement {
  int x, y, depth;
};
struct SceneOwnerIconState {
  reconstruction::AnimationOffset attachment;
  std::optional<std::uint32_t> markerSelector;
  bool selected, actionThree;
};
struct SceneOwnerIconRules {
  std::uint32_t art, frames;
  int shadeFloor;
  bool force;
  std::optional<assets::ResourceId> resource{};
};
struct SceneVerticalBar {
  std::uint32_t width = 0, height = 0, fill = 0;
};
struct SceneCreatureVisualState {
  bool haste = false;
  bool flag8c = false;
  bool targeted = false;
  bool allied = false;
  bool selected = false;
  int task = -1;
  std::optional<reconstruction::AnimationOffset> secondaryAttachment;
  std::array<reconstruction::AnimationOffset, 4> corners{};
  std::optional<SceneVerticalBar> healthBar;
};
struct SceneCreatureOverlay {
  assets::ResourceId resource;
  std::uint32_t frame = 0;
  std::int32_t offsetX = 0, offsetY = 0;
  std::int32_t priorityDelta = 0;
  int kind = 31;
  bool noWrap = false;
  bool afterOwner = false;
  bool emitShadow = false;
};
struct SceneCreatureDrawState {
  reconstruction::AnimationOffset residual;
  std::optional<game::Point> route;
  std::optional<int> combatLayer; // -1 means no target within the original pool
  unsigned facing = 0;
  int airborne = 0, kind = 31, shadowKind = -1;
  int shadeBias = 0, shadeDamage = 0;
  bool visible = true, markOccupied = false, shadowBelow = false;
  bool unsupportedPose = false, bluePalette = false;
  unsigned paletteIndex = 0;
  int waterSinkDelta = -30000;
  bool levitateJitter = false;
  bool resetSecondaryShade = false;
  bool aliveOrRaiseDead = false;
  std::optional<std::uint32_t> historyFrameOverride;
  std::optional<SceneOwnerIconState> ownerIcon;
  bool pointerHit = false;
  std::array<int,2> secondaryKinds{{-1,-1}};
  std::optional<SceneCreatureVisualState> visual;
  std::vector<SceneCreatureOverlay> overlays;
};
struct SceneCreatureCells {
  int player = -1;
  unsigned artView = 0;
  int ownShadeFloor = -127;
  bool fog = false;
  std::vector<std::uint32_t> secondary;
  std::optional<SceneOwnerIconRules> ownerIcons{};
  bool suppressAfterimages = false;
};
struct SceneAnimationSource {
  assets::ResourceId resource;
  std::uint32_t sequence = 0;
  std::optional<reconstruction::AnimationControllerState> continuation;
  std::optional<game::DisplayPose> pose;
  std::optional<std::uint32_t> fixedFrame;
  bool fallbackWhenEmpty = false;
  std::uint32_t fallbackSequence = 0;
  std::optional<reconstruction::AnimationOffset> fixedFrameOffset;
};
struct SceneLayerSource {
  unsigned channel = 0;
  SceneAnimationSource animation;
  std::optional<reconstruction::AttachmentPoint> attachment;
  int kind = 1, priority = 6;
  bool lit = true, livingOnly = false;
  int shadeBoost = 0;
  bool addChildOffset = false;
  bool addHalfSpriteHeight = false;
  std::optional<int> minVisibleShade;
  render::SpriteComposite composite;
  bool emitGroundShadow = false;
  int shadowOffsetY = 0;
  render::ColorLutEffect colorLut = render::ColorLutEffect::normal;
  std::optional<assets::PrintFxStep> printFxStep;
};
// View-zero placement from the producer's committed footprint and fine pose.
struct SceneViewZeroBody {
  reconstruction::AnimationOffset fromCell;
  game::Point depthFine;
};
// Authentic PE32 (0x004f8960) creature placement and isometric cell-depth state,
// keeping screen-anchor root-motion residual separate from depth sorting.
struct SceneCreatureDepthState {
  std::optional<game::Point> routeCell;
  int minFineZ = 0;
  unsigned facing = 0;
};
struct SceneEffectDrawState {
  std::uint32_t kind = 0;
  bool lit = true;
  bool visible = true;
  bool alwaysVisible = false;
  bool heightClipped = false;
};
struct SceneEntitySource {
  SceneIdentity identity;
  std::uint32_t type = 0;
  int owner = 0;
  std::uint32_t health = 0;
  game::Point cell, fine;
  unsigned width = 1;
  std::vector<SceneLayerSource> layers;
  std::optional<SceneCreatureView> creatureView;
  std::optional<SceneEffectView> effectView;
  std::optional<game::Point> lightAdmission;
  bool requiresLightAdmission = false;
  std::array<std::uint32_t, 8> visible{{1, 1, 1, 1, 1, 1, 1, 1}};
  bool projectEffectFromCell = false;
  std::optional<std::uint32_t> effectCellOrder{};
  std::optional<SceneEffectDrawState> effectDraw;
  std::optional<SceneViewZeroBody> viewZeroBody;
  std::optional<SceneCreatureDepthState> creatureDepth;
  std::optional<SceneCreatureDrawState> creatureDraw;
};
enum class SceneParticleRaster {
  fly, silent, unsupported, colourCopy, additive, quarterDestination, half, quarterSource,
  cure, subvert, fadingGib, extendedColour, extendedAdditive
};
// Displayed artifacts retain the order of the original links within a cell.
struct SceneArtifact {
  std::uint32_t slot, cell, frame, kind, lift;
  reconstruction::AnimationOffset offset;
  bool pointerHit = false;
  assets::ResourceId resource{};
};
struct SceneParticleGib {
  std::uint32_t art = 0, frames = 0, frame = 0, bytes = 0, hash = 0;
  int shade = 0, palette = 0;
  std::uint32_t phase = 0;
  std::optional<assets::ResourceId> resource;
};
struct SceneParticleSource {
  game::Point fine;
  int width, height;
  SceneParticleRaster raster;
  bool ownerVisible = false;
  std::array<std::uint16_t,4> rasterWords{};
  std::uint32_t extendedMode = 0;
  std::vector<std::uint16_t> extendedPixels{};
  std::optional<SceneParticleGib> gib{};
};
struct SceneParticleSpriteBank {
  std::uint32_t art = 0, frames = 0;
  std::optional<assets::ResourceId> resource;
};
struct SceneParticleFlyBank {
  std::uint32_t art = 0, frames = 0, randomFirst = 0, randomSecond = 0;
  std::array<std::uint32_t,250> randomWords{};
  std::optional<assets::ResourceId> resource;
};
struct SceneParticles {
  reconstruction::TerrainViewport clip;
  std::vector<SceneParticleSource> objects;
  SceneParticleFlyBank flies;
  SceneParticleSpriteBank cure;
  SceneParticleSpriteBank subvert;
};
struct SceneTrailSegment {
  game::Point start, end;
  std::uint32_t frame = 0;
  int shade = 0, palette = 0;
};
struct SceneTrails {
  std::uint32_t art = 0, frames = 0;
  std::optional<assets::ResourceId> resource;
  std::vector<SceneTrailSegment> segments;
};
// An immutable published light plane from an external simulation owner.
struct ScenePublishedLight {
  std::vector<std::int8_t> samples;
  int layerRamp = 0, quantum = 1;
  bool forceVisible = false;
};
struct SceneSourceSnapshot {
  std::uint64_t epoch = 1, revision = 1;
  std::uint32_t tick = 0;
  // Optional world-tick base offset (e.g., Chaos.exe 0x6c4830 counter restored from
  // a mid-battle .sav) so PRT_WATER / PRT_SHIMMER phases match retail without shifting
  // session tick deltas.
  std::uint32_t waveTickOffset = 0;
  game::Point dimensions;
  unsigned sourceView = 0;
  std::vector<SceneEntitySource> entities;
  reconstruction::TerrainLightRelations relations;
  reconstruction::EffectViewInputs effectViews;
  std::vector<assets::ResourceId> specialCatalog;
  std::optional<assets::MapAsset> terrain;
  std::shared_ptr<const assets::MapAsset> committedTerrain;
  // Optional monotonic revision tags for committedTerrain (0 = unversioned / do not cache).
  // committedTerrainRevision changes whenever any cell definition or flag changes;
  // committedTerrainGeometryRevision changes only when cell traversal flags/dimensions change.
  std::uint64_t committedTerrainRevision = 0;
  std::uint64_t committedTerrainGeometryRevision = 0;
  std::shared_ptr<const assets::TerrainCatalog> terrainCatalog;
  std::optional<unsigned> terrainPlayer;
  std::optional<int> entityVisibilityPlayer;
  std::optional<ScenePublishedLight> publishedLight;
  std::shared_ptr<const ScenePublishedLight> sharedPublishedLight;
  const ScenePublishedLight *effectivePublishedLight() const {
    return sharedPublishedLight ? sharedPublishedLight.get()
                                : (publishedLight ? &*publishedLight : nullptr);
  }
  std::optional<reconstruction::TerrainViewport> traversalViewport;
  std::optional<SceneCreatureCells> creatureCells;
  std::optional<SceneParticles> particles;
  std::optional<SceneTrails> trails;
  std::vector<SceneArtifact> artifacts;
  int artifactLightThreshold = -129;
  bool mixedCellOrder = false;
  std::optional<unsigned> shadowClipLayer;
  std::optional<std::array<double,3>> terrainTint;
  bool effectBlendEnabled = true;
  bool capturePresortRows = true;
  std::optional<bool> runVisibility;
  unsigned clipPadX = 0, clipPadY = 0;
  bool highRes = true;
  std::optional<reconstruction::TerrainViewport> boxSelectRect;
  render::ColorLutConfig colorLutConfig = render::canonicalInstalledColorLutConfig();
};
struct SceneTypeProfile {
  game::Family family = game::Family::creature;
  std::uint32_t type = 0;
  std::optional<std::uint32_t> owner;
  unsigned width = 1;
  bool directional = false;
  std::vector<SceneLayerSource> layers;
};
using SceneFinePosition = std::function<game::Point(const game::Entity &)>;
// Current native cursor/pose and living-health values are copied, never ticked.
SceneSourceSnapshot
worldSceneSnapshot(const game::State &, const game::CombatState &,
                   const std::vector<SceneTypeProfile> &, std::uint64_t epoch,
                   std::uint64_t revision, const SceneFinePosition & = {});
SceneSourceSnapshot
worldSceneSnapshot(const game::State &, const game::CreatureEncounter &,
                   const std::vector<SceneTypeProfile> &, std::uint64_t epoch,
                   std::uint64_t revision, const SceneFinePosition & = {});
SceneSourceSnapshot movementSceneSnapshot(const game::MovementSession &,
                                          const game::CombatState &,
                                          const std::vector<SceneTypeProfile> &,
                                          std::uint64_t epoch,
                                          std::uint64_t revision);
} // namespace mnm::scene
