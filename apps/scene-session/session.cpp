#include "session_internal.hpp"
#include <stdexcept>

namespace mnm::scene {
namespace {

std::unique_ptr<assets::AssetFile> open(const assets::AssetStore &store,
                                        const std::string &path) {
  auto input = store.open(path);
  if (auto *e = std::get_if<assets::Error>(&input))
    throw std::runtime_error(path + ": " + e->detail);
  return std::get<std::unique_ptr<assets::AssetFile>>(std::move(input));
}

template <class T, class E> T decoded(std::variant<T, E> result) {
  if (auto *e = std::get_if<E>(&result))
    throw std::runtime_error(e->detail);
  return std::get<T>(std::move(result));
}

} // namespace

SceneSession::State::State(const State &other, bool copyLighting)
    : lights(copyLighting ? other.lights : std::optional<game::World>{}),
      lightSlots(copyLighting ? other.lightSlots
                              : std::map<SceneIdentity, game::Handle>{}),
      receivers(other.receivers), visualTicks(other.visualTicks),
      visualHistory(other.visualHistory),
      lighting(copyLighting && other.lighting
                   ? std::make_shared<EntityLighting>(*other.lighting)
                   : other.lighting),
      epoch(other.epoch), revision(other.revision), serial(other.serial),
      camera(other.camera), minimap(other.minimap), creatures(other.creatures),
      effects(other.effects), completedSerial(other.completedSerial),
      appliedView(other.appliedView), refreshViews(other.refreshViews),
      tick(other.tick) {}

void SceneSession::checkThread() const {
  if (thread_ != std::this_thread::get_id())
    throw std::runtime_error("Scene session owner thread");
}

const assets::VisualResource &SceneSession::load(const assets::ResourceId &id) {
  const auto &resource = resources_.load(id);
  if (const auto *sprite = std::get_if<assets::Sprite>(&resource.image);
      sprite && sprite->storage == assets::SpriteStorage::indexed8 &&
      !manifest_.paletteModes.empty()) {
    auto previous = paletteRevisions_.find(id);
    if (previous == paletteRevisions_.end() ||
        previous->second != resource.revision) {
      palettes_.bind(id);
      auto shading = manifest_.shading;
      if (id.kind == assets::ResourceKind::creature && manifest_.creaturePaletteCount)
        shading.count = *manifest_.creaturePaletteCount;
      if (id.kind == assets::ResourceKind::effect && manifest_.effectPaletteCount)
        shading.count = *manifest_.effectPaletteCount;
      if (id.kind == assets::ResourceKind::ui && id.name == "trail-lines")
        shading.count = 2;
      for (auto mode : manifest_.paletteModes)
        palettes_.append(id, mode, shading, manifest_.effects);
      if (id.kind == assets::ResourceKind::creature && manifest_.creatureFullPaletteChain) {
        // Exact 0x505730..0x505778 creature palette chain order (ordinals 1..6).
        // Mode 5 (metal) mutates source RGB in place before mode 7 (redTint).
        auto blueShading = shading;
        if (manifest_.blueTerrainPalette) {
          blueShading.intensityLevel = manifest_.blueTerrainPalette->intensityLevel;
          blueShading.saturationLevel = manifest_.blueTerrainPalette->saturationLevel;
          blueShading.saturationPower = manifest_.blueTerrainPalette->saturationPower;
        }
        palettes_.append(id, unsigned(reconstruction::PaletteEffect::blueTint), blueShading,
                         manifest_.effects, reconstruction::PaletteEffectPrecision::binary64);
        palettes_.append(id, unsigned(reconstruction::PaletteEffect::redBoost), shading,
                         manifest_.effects, reconstruction::PaletteEffectPrecision::binary64);
        palettes_.append(id, unsigned(reconstruction::PaletteEffect::desaturated), shading,
                         manifest_.effects, reconstruction::PaletteEffectPrecision::binary64);
        palettes_.append(id, unsigned(reconstruction::PaletteEffect::stone), shading,
                         manifest_.effects, reconstruction::PaletteEffectPrecision::binary64);
        palettes_.append(id, unsigned(reconstruction::PaletteEffect::metal), shading,
                         manifest_.effects, reconstruction::PaletteEffectPrecision::binary64);
        palettes_.append(id, unsigned(reconstruction::PaletteEffect::redTint), shading,
                         manifest_.effects, reconstruction::PaletteEffectPrecision::binary64);
      } else {
        if (id.kind == assets::ResourceKind::creature && manifest_.creatureRedBoost)
          palettes_.append(id, unsigned(reconstruction::PaletteEffect::redBoost), shading, manifest_.effects,
                           reconstruction::PaletteEffectPrecision::binary64);
        if (id.kind == assets::ResourceKind::creature && manifest_.creatureBlueTint) {
          const auto &blue = manifest_.blueTerrainPalette.value();
          shading.intensityLevel = blue.intensityLevel;
          shading.saturationLevel = blue.saturationLevel;
          shading.saturationPower = blue.saturationPower;
          palettes_.append(id, unsigned(reconstruction::PaletteEffect::blueTint), shading, manifest_.effects,
                           reconstruction::PaletteEffectPrecision::binary64);
        }
      }
      if (id.kind == assets::ResourceKind::effect && manifest_.blueTerrainPalette) {
        // Exact 0x49cb71..0x49cb77 effect/artifact underwater blue palette (ordinal 1).
        auto blueShading = shading;
        blueShading.intensityLevel = manifest_.blueTerrainPalette->intensityLevel;
        blueShading.saturationLevel = manifest_.blueTerrainPalette->saturationLevel;
        blueShading.saturationPower = manifest_.blueTerrainPalette->saturationPower;
        palettes_.append(id, unsigned(reconstruction::PaletteEffect::blueTint), blueShading,
                         manifest_.effects, reconstruction::PaletteEffectPrecision::binary64);
      }
      boundBlueTint_.erase(id);
      paletteRevisions_[id] = resource.revision;
    }
  }
  return resource;
}

void SceneSession::prewarmResources(const std::vector<assets::ResourceId> &ids) {
  checkThread();
  for (const auto &id : ids) {
    if (id.name.empty())
      continue;
    (void)load(id);
  }
}

SceneSession::SceneSession(render::GlBlitter &gl, assets::AssetStore store,
                           SceneManifest manifest, SceneSessionLimits limits,
                           std::optional<assets::MapAsset> runtimeMap,
                           SceneMapInputKind mapInputKind,
                           std::optional<std::array<int, 2>> canvasExtent,
                           std::shared_ptr<const assets::TerrainCatalog> runtimeCatalog)
    : store_(std::move(store)), manifest_(std::move(manifest)), limits_(limits),
      resources_(store_, limits.resources),
      animations_(resources_, limits.animations), palettes_(resources_),
      state_(detail::capacity(limits.entities), manifest_.useLighting),
      thread_(std::this_thread::get_id()) {
  if (!limits.entities || limits.entities > 65535 || !limits.draws ||
      limits.draws > 65536 || manifest_.assets.empty() ||
      manifest_.assets.size() > limits.resources.bindings ||
      manifest_.viewport.left < 0 || manifest_.viewport.top < 0 ||
      manifest_.viewport.right <= manifest_.viewport.left ||
      manifest_.viewport.bottom <= manifest_.viewport.top ||
      manifest_.viewport.right > 4096 || manifest_.viewport.bottom > 4096 ||
      manifest_.lightPlayer < -1 || manifest_.lightPlayer > 7)
    throw std::invalid_argument("Scene session limits/viewport");
  std::map<assets::ResourceId, assets::ResourceRecipe> bindings;
  for (const auto &b : manifest_.assets) {
    const auto [it, fresh] = bindings.emplace(b.id, b.recipe);
    if (!fresh && !(it->second == b.recipe))
      throw std::invalid_argument("Conflicting scene resource recipes");
  }
  for (const auto &b : bindings)
    resources_.bind(b.first, b.second);
  const auto &terrain = load(manifest_.terrain);
  if (!terrain.frameCount() ||
      !std::holds_alternative<assets::Sprite>(terrain.image) ||
      !terrain.terrainCatalog)
    throw std::invalid_argument("Scene terrain requires paired SPR/TTD");
  assets::MapAsset source;
  if (runtimeMap) {
    for (const auto &c : runtimeMap->cells)
      if ((c.flags10 & 8) && mapInputKind == SceneMapInputKind::runtimeFrames)
        throw std::invalid_argument("Runtime linked map requires an identified "
                                    "sequence/controller provider");
    source = std::move(*runtimeMap);
  } else {
    if (!manifest_.map)
      throw std::invalid_argument(
          "Scene requires installed MAP or owned runtime geometry");
    auto input = open(store_, *manifest_.map);
    source = decoded(assets::loadMap(*input));
  }
  assets::MpsAsset placements;
  if (manifest_.mps) {
    auto input = open(store_, *manifest_.mps);
    placements = decoded(assets::loadMps(*input));
  }
  assets::Animation terrainAnimation;
  if (manifest_.terrainAnimation) {
    auto file = open(store_, *manifest_.terrainAnimation);
    terrainAnimation = decoded(assets::loadAnimation(*file));
  }
  const auto &catalog = runtimeCatalog ? *runtimeCatalog : *terrain.terrainCatalog;
  map_ = std::make_unique<EntityMap>(std::move(source), catalog,
                                     std::move(terrainAnimation),
                                     std::move(placements));
  initialMap_ = std::make_unique<const EntityMap>(*map_);
  auto camera = manifest_.camera;
  const auto requestedView = camera.view, requestedCut = camera.cutLevel;
  if (!camera.span) {
    reconstruction::bindTerrainCamera(camera, map_->map().width,
                                      map_->map().height, map_->map().layers);
  }
  camera.view = requestedView;
  camera.cutLevel = requestedCut ? requestedCut : map_->map().layers;
  reconstruction::setTerrainCameraViewport(camera, manifest_.viewport);
  manifest_.camera = camera;
  state_.lighting = std::make_shared<EntityLighting>(
      map_->map().width, map_->map().height, map_->map().layers,
      manifest_.effectLights, manifest_.objectLights, manifest_.lighting);
  const auto [width, height] = canvasExtent.value_or(
      std::array<int, 2>{manifest_.viewport.right, manifest_.viewport.bottom});
  if (width < manifest_.viewport.right || height < manifest_.viewport.bottom ||
      width > 4096 || height > 4096)
    throw std::invalid_argument("Scene canvas extent");
  canvasExtent_ = {width, height};
  render::Image background{width, height,
      std::vector<std::uint32_t>(std::size_t(width) * height, manifest_.backgroundPixel)};
  limits_.rendering.draws = limits_.draws;
  limits_.rendering.cache.preparedOnly = true;
  limits_.rendering.cache.residentOnly = true;
  renderer_ = std::make_unique<render::SceneRenderer>(
      gl, resources_, background, limits_.rendering);
  setCamera(camera);
}

void SceneSession::setCamera(reconstruction::TerrainCamera camera) {
  checkThread();
  const auto &map = map_->map();
  (void)reconstruction::traverseTerrain(
      map.width, map.height, map.layers, camera, manifest_.viewport,
      [](auto, auto, auto) { return std::array<std::uint16_t, 2>{0x80, 0}; });
  if (state_.serial == std::numeric_limits<std::uint64_t>::max())
    throw std::overflow_error("Scene serial exhausted");
  state_.camera.camera = camera;
  state_.camera.width = map.width;
  state_.camera.height = map.height;
  state_.camera.layers = map.layers;
  state_.camera.requestedView = camera.view;
  state_.camera.rendered = 0;
  state_.camera.redrawFrames = 3;
  // A plan prepared with another projection can no longer be submitted.
  if (source_)
    ++state_.serial;
}

void SceneSession::queueCameraTurn(reconstruction::CameraTurn turn) {
  checkThread();
  switch (turn) {
  case reconstruction::CameraTurn::clockwise:
    state_.camera.clockwise = true;
    break;
  case reconstruction::CameraTurn::counterclockwise:
    state_.camera.counterclockwise = true;
    break;
  default:
    throw std::invalid_argument("Scene camera turn");
  }
}

SceneCreatureBodyPlacement SceneSession::projectCreatureBody(
    const SceneCreatureBodyPose &pose, game::Point map) {
  pose.identity.token();
  const auto &cell = pose.cell;
  if (pose.identity.family != game::Family::creature ||
      cell.x < 0 || cell.x >= map.x || cell.x >= 128 ||
      cell.y < 0 || cell.y >= map.y || cell.y >= 128 ||
      cell.z < 0 || cell.z >= map.z || cell.z >= 32 ||
      pose.visualLayer < 0 || pose.visualLayer >= 32)
    throw std::invalid_argument("View-zero creature body cell or layer");
  const auto dx = std::int64_t(pose.fine.x) - 32 * std::int64_t(cell.x) + pose.residual.x;
  const auto dy = std::int64_t(pose.fine.y) - 32 * std::int64_t(cell.y) + pose.residual.y;
  if (dx < 0 || dx >= 32 || dy < 0 || dy >= 32)
    throw std::invalid_argument("View-zero creature body outside its cell");
  return {
      detail::narrow(std::int64_t(pose.cellAnchor.x) + dx - dy + pose.frameOffset.x),
      detail::narrow(std::int64_t(pose.cellAnchor.y) + (dx + dy) / 2 + 16 * pose.visualLayer
                     - pose.fine.z + pose.frameOffset.y),
      reconstruction::spriteDepthKey(
          {32 * cell.x + 16, 32 * cell.y + 16, 16 * cell.z, pose.priority}, 0)};
}

SceneFramePlan SceneSession::recompose() {
  checkThread();
  if (!source_)
    throw std::logic_error("Scene has no accepted source snapshot");
  if (state_.serial == std::numeric_limits<std::uint64_t>::max())
    throw std::overflow_error("Scene serial exhausted");
  State candidate(state_, manifest_.useLighting);
  ++candidate.serial;
  std::optional<StagedAnimation> stagedAnimation;
  auto plan = compose(*source_, candidate, stagedAnimation, *map_);
  if (stagedAnimation)
    animations_.publish(std::move(stagedAnimation->value));
  state_ = std::move(candidate);
  return plan;
}

void SceneSession::validatePlan(const SceneFramePlan &plan) const {
  checkThread();
  const auto planDraws = plan.flatDrawsOnly_ ? plan.draws.size() : plan.queue.size();
  if (plan.owner_.lock() != identity_ || plan.serial != state_.serial ||
      plan.epoch != state_.epoch || plan.mapRevision != map_->revision() ||
      planDraws > limits_.draws)
    throw std::invalid_argument("Stale or oversized scene frame plan");
  for (const auto &p : plan.resources)
    if (resources_.resident(p.first).revision != p.second)
      throw std::invalid_argument("Scene frame resource revision changed");
}

void SceneSession::retire() {
  checkThread();
  visibilityCache_.clear();
  pickMaskCache_.clear();
  visibilityGrid_.reset();
  decodedCatalogPtr_ = nullptr;
  decodedCatalogSize_ = 0;
  decodedTerrainDefs_.clear();
  std::vector<reconstruction::TerrainVisit>().swap(visitsScratch_);
  std::vector<reconstruction::SpriteQueueEntry>().swap(queueScratch_);
  std::vector<reconstruction::SpriteQueueEntry>().swap(mixedScratch_);
  std::vector<std::pair<std::uint32_t, reconstruction::SpriteQueueEntry>>().swap(mixedBucketsScratch_);
  std::vector<std::uint32_t>().swap(bucketCountsScratch_);
  std::vector<std::optional<std::size_t>>().swap(ownersScratch_);
  std::vector<reconstruction::CompactSpriteVisibilityEntry>().swap(visibilityScratch_);
  std::vector<std::size_t>().swap(touchedOwnerCellsScratch_);
  std::vector<std::uint32_t>().swap(touchedArtifactCellsScratch_);
  activeTokensScratch_.clear();
  activeSlotsScratch_.clear();
  std::vector<render::SceneDraw>().swap(renderDrawsScratch_);
  std::vector<SceneFrameEntry>().swap(unsortedEntriesScratch_);
  std::vector<SceneFrameEntry>().swap(reclaimedPlanQueue_);
  reclaimedPlanTerrainResource_ = {};
  std::vector<std::uint8_t>().swap(reclaimedPlanSlotIsTerrain_);
  std::vector<render::SceneDraw>().swap(reclaimedPlanDraws_);
  std::vector<reconstruction::VisibilityOwner>().swap(reclaimedPlanOwners_);
  auto map = std::make_unique<EntityMap>(*initialMap_);
  State fresh(detail::capacity(limits_.entities), manifest_.useLighting);
  fresh.serial = state_.serial;
  fresh.camera = state_.camera;
  fresh.camera.clockwise = fresh.camera.counterclockwise = false;
  fresh.camera.rendered = 0;
  fresh.camera.redrawFrames = 0;
  fresh.lighting = std::make_shared<EntityLighting>(
      map->map().width, map->map().height, map->map().layers,
      manifest_.effectLights, manifest_.objectLights, manifest_.lighting);
  animations_.clear();
  palettes_.clear();
  for (const auto &binding : manifest_.assets)
    renderer_->release(binding.id);
  resources_.unloadAll();
  paletteRevisions_.clear();
  map_ = std::move(map);
  state_ = std::move(fresh);
  source_.reset();
  displayedPickDraws_.clear();
  displayedPickDrawsFromPlan_ = false;
  cachedTerrainVisitsValid_ = false;
  cachedTerrainVisits_.clear();
  cachedTerrainComposeValid_ = false;
  cachedTerrainWaterWavePhase_ = 0;
  cachedTerrainLightWeak_.reset();
  cachedTerrainCatalogWeak_.reset();
  cachedTerrainOwners_.clear();
  cachedTerrainPickEntries_.clear();
  cachedTerrainEntries_.clear();
  cachedTerrainWaterRowOffsets_.clear();
  cachedTerrainWaterEntries_.clear();
  cachedTerrainQueue_.clear();
  cachedTerrainMixedBuckets_.clear();
  cachedTerrainBucketCounts_.clear();
  cachedTerrainVisMeta_.clear();
  cachedTerrainVisBankRevision_ = 0;
  cachedTerrainHasRasterizedDraw_ = false;
  renderDrawPtrsScratch_.clear();
}

} // namespace mnm::scene
