#include "session.hpp"
#include "creature_cell_draw.hpp"
#include "../../reconstruction/rendering/startup_canvas.hpp"
#include "../../reconstruction/rendering/vertical_bar.h"
#include "particle_cell_draw.hpp"
#include "../../reconstruction/rendering/kind8_random.hpp"
#include "../../reconstruction/animation/attachment.hpp"
#include "../../reconstruction/rendering/terrain_traversal.hpp"
#include <algorithm>
#include <cstring>
#include <limits>
#include <set>
#include <stdexcept>
#include <unordered_set>
namespace mnm::scene {
namespace {
std::uint32_t capacity(std::size_t n) {
  if (!n || n > 65535)
    throw std::invalid_argument("Scene entity capacity");
  return std::uint32_t(n);
}
int narrow(std::int64_t n) {
  if (n < std::numeric_limits<int>::min() ||
      n > std::numeric_limits<int>::max())
    throw std::out_of_range("Scene projection arithmetic");
  return int(n);
}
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
const assets::AnimationRecord &record(const assets::VisualResource &resource,
                                      const SceneAnimationSnapshot &pose) {
  const auto &a = *resource.animation;
  if (std::uint64_t(pose.sequence) + 1 >= a.starts.size() ||
      !pose.state.forward.displayedRecord)
    throw std::invalid_argument("Scene ANI display record");
  auto at = std::uint64_t(a.starts[pose.sequence]) +
            *pose.state.forward.displayedRecord;
  if (at >= a.starts[pose.sequence + 1] || at >= a.records.size() ||
      a.records[at].opcode != 0)
    throw std::out_of_range("Scene displayed ANI bounds");
  return a.records[at];
}
bool sameId(const assets::ResourceId &a, const assets::ResourceId &b) {
  return a == b;
}
bool usesBlueTerrainPalette(const SceneManifest &manifest) {
  const auto count = manifest.shading.count;
  return manifest.blueTerrainPalette && count >= 2 && count <= 256 &&
         (count & (count - 1)) == 0;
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
      for (auto mode : manifest_.paletteModes)
        palettes_.append(id, mode, shading, manifest_.effects);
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
      if (id == manifest_.terrain)
        boundTerrainTint_.reset();
      paletteRevisions_[id] = resource.revision;
    }
  }
  return resource;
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
      state_(capacity(limits.entities), manifest_.useLighting),
      thread_(std::this_thread::get_id()) {
  if (!limits.entities || limits.entities > 65535 || !limits.draws ||
      limits.draws > 65536 || manifest_.assets.empty() ||
      manifest_.assets.size() > limits.resources.bindings ||
      manifest_.viewport.left < 0 || manifest_.viewport.top < 0 ||
      manifest_.viewport.right <= manifest_.viewport.left ||
      manifest_.viewport.bottom <= manifest_.viewport.top ||
      manifest_.viewport.right > 2048 || manifest_.viewport.bottom > 2048 ||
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
      width > 2048 || height > 2048)
    throw std::invalid_argument("Scene canvas extent");
  render::Image background{width,height,
      std::vector<std::uint32_t>(std::size_t(width)*height,0x2124)};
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
SceneFramePlan SceneSession::prepare(SceneSourceSnapshot source,
                                     SceneFrameOptions options) {
  checkThread();
  const auto &base = map_->map();
  if (!source.epoch || !source.revision ||
      (source.terrain && source.committedTerrain) ||
      source.entities.size() > limits_.entities || source.sourceView > 3 ||
      source.specialCatalog.size() > 4096 ||
      source.dimensions !=
          game::Point{int(base.width), int(base.height), int(base.layers)} ||
      (state_.epoch == source.epoch && source.revision <= state_.revision))
    throw std::invalid_argument("Scene source dimensions/epoch/revision (reuse "
                                "recompose for frozen input)");
  if (state_.serial == std::numeric_limits<std::uint64_t>::max())
    throw std::overflow_error("Scene serial exhausted");
  const bool needLights = manifest_.useLighting;
  auto candidate = state_.epoch == source.epoch
                       ? State(state_, needLights)
                       : State(std::uint32_t(limits_.entities), needLights);
  candidate.serial = state_.serial + 1;
  candidate.epoch = source.epoch;
  candidate.revision = source.revision;
  candidate.appliedView =
      state_.epoch == source.epoch ? state_.appliedView : source.sourceView;
  auto animation = animations_.stage();
  if (state_.epoch != source.epoch)
    animation.clear();
  if (!candidate.lighting)
    candidate.lighting = needLights
                             ? std::make_shared<EntityLighting>(
                                   base.width, base.height, base.layers,
                                   manifest_.effectLights, manifest_.objectLights,
                                   manifest_.lighting)
                             : state_.lighting;
  const auto delta = state_.epoch == source.epoch
                         ? std::uint32_t(source.tick - state_.tick)
                         : 0;
  if (delta > 1)
    throw std::invalid_argument(
        "Scene source clock gap requires a restored presentation state");
  candidate.tick = source.tick;
  if (state_.epoch != source.epoch) {
    candidate.camera = state_.camera;
    candidate.camera.clockwise = candidate.camera.counterclockwise = false;
    candidate.camera.rendered = 0;
    candidate.camera.redrawFrames = 3;
    candidate.minimap = {source.sourceView, true};
  }
  // Catalog actions bind actual resident resources, including entries that
  // are not the source layer's initial binding.
  for (const auto &id : source.specialCatalog)
    load(id);
  std::unordered_set<std::uint64_t> active;
  std::unordered_set<std::uint64_t> slots;
  active.reserve(source.entities.size());
  slots.reserve(source.entities.size());
  std::map<AnimationReceiverId, Receiver> receivers;
  std::vector<SceneAnimationCommand> commands;
  std::vector<
      std::pair<AnimationReceiverId, reconstruction::AnimationControllerState>>
      restores;
  for (const auto &entity : source.entities) {
    const auto tok = entity.identity.token();
    const auto slotKey =
        (std::uint64_t(static_cast<std::uint32_t>(entity.identity.family)) << 32) |
        entity.identity.slot;
    if (!active.insert(tok).second ||
        !slots.insert(slotKey).second ||
        !entity.width ||
        entity.width > 128 || entity.cell.x < 0 || entity.cell.y < 0 ||
        entity.cell.z < 0 || unsigned(entity.cell.x) >= base.width ||
        unsigned(entity.cell.y) >= base.height ||
        unsigned(entity.cell.z) >= base.layers ||
        (entity.layers.empty() && !entity.creatureDraw && !entity.effectDraw) ||
        entity.layers.size() > 16)
      throw std::invalid_argument("Scene entity identity/cell/layer bounds");
    std::uint32_t channelMask = 0;
    for (const auto &layer : entity.layers) {
      if (layer.channel > 15 || (channelMask & (1u << layer.channel)))
        throw std::invalid_argument("Scene layer channel identity");
      channelMask |= (1u << layer.channel);
      const auto &visual = load(layer.animation.resource);
      if (layer.animation.fixedFrameOffset &&
          (!layer.animation.fixedFrame || layer.attachment ||
           !std::holds_alternative<assets::Sprite>(visual.image)))
        throw std::invalid_argument(
            "Scene fixed frame offset requires a direct SPR frame");
      const AnimationReceiverId id{entity.identity.token(), layer.channel};
      if (layer.animation.fixedFrame || !visual.animation) {
        if (layer.animation.continuation || layer.animation.pose)
          throw std::invalid_argument(
              "Static image cannot accept ANI continuation");
        if (layer.animation.fixedFrame.value_or(0) >= visual.frameCount())
          throw std::out_of_range("Static scene frame");
        continue;
      }
      const bool fallback =
          layer.animation.fallbackWhenEmpty &&
          (!layer.animation.continuation ||
           !layer.animation.continuation->forward.displayedRecord) &&
          !layer.animation.pose;
      const auto sequence = fallback ? layer.animation.fallbackSequence
                                     : layer.animation.sequence;
      const bool owned =
          fallback || (!layer.animation.continuation && !layer.animation.pose);
      auto old = candidate.receivers.find(id);
      const bool bind =
          old == candidate.receivers.end() ||
          !sameId(old->second.resource, layer.animation.resource) ||
          old->second.revision != visual.revision ||
          !sameId(animation.snapshot(id).resource, layer.animation.resource);
      if (bind)
        commands.push_back({id, SceneAnimationCommand::Operation::bind, 0,
                            layer.animation.resource});
      if (bind || !owned || old->second.sourceSequence != sequence)
        commands.push_back(
            {id, SceneAnimationCommand::Operation::startForward, sequence, {}});
      receivers.emplace(id, Receiver{layer.animation.resource, visual.revision,
                                     owned, sequence, fallback});
      if (!fallback) {
        if (layer.animation.continuation)
          restores.emplace_back(id, *layer.animation.continuation);
        else if (layer.animation.pose) {
          if (layer.animation.pose->sequence != layer.animation.sequence)
            throw std::invalid_argument("Static pose sequence mismatch");
          reconstruction::AnimationControllerState state;
          state.forward.active = true;
          state.forward.pc = layer.animation.pose->displayed;
          state.forward.displayedRecord = layer.animation.pose->displayed;
          restores.emplace_back(id, state);
        }
      }
    }
  }
  for (const auto &old : candidate.receivers)
    if (!receivers.count(old.first)) {
      animation.retireReceiver(old.first);
      candidate.visualTicks.erase(old.first);
    }
  animation.apply(commands);
  animation.restore(restores);
  candidate.receivers = std::move(receivers);
  std::set<SceneIdentity> selected;
  std::vector<AnimationReceiverId> tickIds;
  for (auto actor : options.visualTicks) {
    if (!active.count(actor.token()) || !selected.insert(actor).second || !delta)
      throw std::invalid_argument(
          "Scene visual tick ownership/duplicate/source clock");
    bool found = false;
    for (const auto &entry : candidate.receivers)
      if (entry.first.owner == actor.token() && entry.second.owned) {
        auto prior = candidate.visualTicks.find(entry.first);
        if (prior != candidate.visualTicks.end() &&
            prior->second == source.tick)
          throw std::invalid_argument(
              "Scene visual receiver already advanced at source tick");
        tickIds.push_back(entry.first);
        candidate.visualTicks[entry.first] = source.tick;
        found = true;
      }
    if (!found)
      throw std::invalid_argument(
          "Authoritative source animations cannot receive another clock");
  }
  for (unsigned i = 0; i < delta && !tickIds.empty(); ++i)
    animation.advance(tickIds);
  auto &candidateCamera = candidate.camera.camera;
  if (manifest_.autoFocus && state_.epoch != source.epoch &&
      !source.entities.empty())
    reconstruction::followTerrainCamera(
        candidateCamera, base.width, base.height, base.layers,
        reconstruction::TerrainCameraFocus{source.entities.front().fine.x,
                                           source.entities.front().fine.y,
                                           source.entities.front().fine.z});
  if (needLights) {
    for (auto it = candidate.lightSlots.begin();
         it != candidate.lightSlots.end();)
      if (!active.count(it->first.token())) {
        candidate.lights->release(it->second);
        it = candidate.lightSlots.erase(it);
      } else
        ++it;
    std::vector<std::pair<game::Handle, std::uint32_t>> health;
    EntityLightControls light;
    light.player = manifest_.lightPlayer;
    light.creatures = manifest_.creatureLights;
    light.objects = manifest_.objectLightsEnabled;
    light.relations = source.relations;
    light.camera = candidateCamera;
    for (const auto &entity : source.entities) {
      auto it = candidate.lightSlots.find(entity.identity);
      game::Handle handle;
      if (it == candidate.lightSlots.end()) {
        game::Entity descriptor;
        descriptor.family = entity.identity.family;
        descriptor.type = entity.type;
        descriptor.owner = std::uint32_t(entity.owner);
        descriptor.x = entity.cell.x;
        descriptor.y = entity.cell.y;
        descriptor.z = entity.cell.z;
        handle = candidate.lights->spawn(std::move(descriptor));
        candidate.lightSlots.emplace(entity.identity, handle);
      } else
        handle = it->second;
      if (entity.identity.family == game::Family::creature)
        health.emplace_back(handle, entity.health);
      if (entity.lightAdmission)
        light.admission.emplace_back(handle, *entity.lightAdmission);
      if (entity.requiresLightAdmission && !entity.lightAdmission &&
          manifest_.objectLightsEnabled && entity.type < 89) {
        reconstruction::EffectLightingTable table;
        table.reload(manifest_.effectLights.values);
        if (table.lightIndex(entity.type))
          throw std::invalid_argument("Native emitting effect admission awaits "
                                      "identified movement publication");
      }
    }
    auto lightState = candidate.lights->state();
    for (const auto &entity : source.entities) {
      const auto handle = candidate.lightSlots.at(entity.identity);
      auto &descriptor = *lightState.slots[handle.slot].entity;
      descriptor.type = entity.type;
      descriptor.owner = std::uint32_t(entity.owner);
      descriptor.x = entity.cell.x;
      descriptor.y = entity.cell.y;
      descriptor.z = entity.cell.z;
    }
    candidate.lights->restore(std::move(lightState));
    if (!source.publishedLight && (state_.epoch != source.epoch || delta)) {
      light.changed = state_.epoch != source.epoch || delta > 1 ? 1 : 0;
      candidate.lighting->stepSources(candidate.lights->state(), health, light);
    }
  }
  std::unique_ptr<EntityMap> nextMap;
  if (state_.epoch != source.epoch && state_.epoch)
    nextMap = std::make_unique<EntityMap>(*initialMap_);
  if (!source.terrain && !source.committedTerrain && state_.epoch == source.epoch && delta &&
      !map_->linked().empty()) {
    nextMap = std::make_unique<EntityMap>(*map_);
    for (unsigned i = 0; i < delta; ++i) {
      std::vector<std::size_t> cells;
      for (const auto &p : nextMap->linked())
        cells.push_back(p.first);
      nextMap->advanceLinked(cells);
    }
  }
  candidate.creatures.clear();
  candidate.effects.clear();
  for (const auto &entity : source.entities) {
    if (entity.creatureView) {
      if (entity.identity.family != game::Family::creature ||
          entity.creatureView->identity != entity.identity.token() ||
          !entity.creatureView->active)
        throw std::invalid_argument("Scene creature camera identity");
      candidate.creatures.resize(std::max(candidate.creatures.size(),
                                         std::size_t(entity.identity.slot) + 1));
      auto &view = candidate.creatures[entity.identity.slot];
      view = *entity.creatureView;
      const auto receiver = [&](unsigned channel) {
        return candidate.receivers.count({entity.identity.token(), channel}) != 0;
      };
      if (!receiver(0) || (view.state.animationKind == 3 && !receiver(1)) ||
          (view.state.secondary && !receiver(2)))
        throw std::invalid_argument("Camera consumer requires an owned source layer");
      // Position is a live semantic value from this accepted source, rather
      // than a second copy supplied by camera metadata.
      view.position.column = entity.cell.x;
      view.position.row = entity.cell.y;
      const AnimationReceiverId main{entity.identity.token(), 0};
      auto binding = candidate.receivers.find(main);
      if (binding != candidate.receivers.end() && binding->second.fallback)
        view.state.mainSequenceBase =
            binding->second.sourceSequence - view.state.viewDirection;
    }
    if (entity.effectView) {
      if (entity.identity.family != game::Family::missileEffect ||
          entity.effectView->identity != entity.identity.token() ||
          !entity.effectView->active)
        throw std::invalid_argument("Scene effect camera identity");
      candidate.effects.resize(std::max(candidate.effects.size(),
                                       std::size_t(entity.identity.slot) + 1));
      auto &view = candidate.effects[entity.identity.slot];
      view = *entity.effectView;
      view.state.column = entity.cell.x;
      view.state.row = entity.cell.y;
    }
  }
  candidate.refreshViews = source.sourceView != candidateCamera.view;
  auto plan = compose(source, candidate, animation, nextMap ? *nextMap : *map_);
  auto retained =
      std::make_shared<const SceneSourceSnapshot>(std::move(source));
  animations_.publish(std::move(animation));
  state_ = std::move(candidate);
  if (nextMap)
    map_ = std::move(nextMap);
  source_ = std::move(retained);
  return plan;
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
      narrow(std::int64_t(pose.cellAnchor.x) + dx - dy + pose.frameOffset.x),
      narrow(std::int64_t(pose.cellAnchor.y) + (dx + dy) / 2 + 16 * pose.visualLayer
             - pose.fine.z + pose.frameOffset.y),
      reconstruction::spriteDepthKey(
          {32 * cell.x + 16, 32 * cell.y + 16, 16 * cell.z, pose.priority}, 0)};
}

SceneFramePlan SceneSession::compose(const SceneSourceSnapshot &source,
                                     State &state,
                                     SceneAnimationBindings &animation,
                                     const EntityMap &owner) {
  const auto &map = source.committedTerrain ? *source.committedTerrain :
      source.terrain ? *source.terrain : owner.map();
  if (map.width != owner.map().width || map.height != owner.map().height ||
      map.layers != owner.map().layers ||
      map.cells.size() != owner.map().cells.size())
    throw std::invalid_argument("Scene runtime geometry dimensions");
  const auto &catalog = source.terrainCatalog ? *source.terrainCatalog : owner.catalog();
  const auto *published = source.publishedLight ? &*source.publishedLight : nullptr;
  if (published &&
      (published->samples.size()!=std::size_t(map.width)*map.height*((map.layers+1)/2) ||
       published->quantum<=0 || published->layerRamp<-0x10000 || published->layerRamp>0x10000))
    throw std::invalid_argument("Scene published light extent or controls");
  const auto lightAt = [&](unsigned x,unsigned y,unsigned z) -> int {
    if (published)
      return published->samples[(std::size_t(z/2)*map.height+y)*map.width+x];
    return manifest_.useLighting ? state.lighting->cycle().field().at(x,y,z) : 0;
  };
  for (const auto &c : map.cells)
    if (c.definition >= catalog.records.size())
      throw std::out_of_range("Scene runtime TTD frame");
  auto &creatures = state.creatures;
  auto &effects = state.effects;
  const auto &camera = state.camera.camera;
  const bool changedView = state.appliedView != camera.view;
  if (changedView || state.refreshViews) {
    std::map<AnimationReceiverId, SceneAnimationSnapshot> before;
    for (const auto &entry : state.receivers)
      before.emplace(entry.first, animation.snapshot(entry.first));
    std::vector<reconstruction::CameraRefresh> requests;
    for (std::size_t i = 0; i < creatures.size(); ++i)
      if (creatures[i].active)
        requests.push_back({reconstruction::CameraRefresh::Kind::creature, i,
                            camera.view});
    for (std::size_t i = 0; i < effects.size(); ++i)
      if (effects[i].active)
        requests.push_back({reconstruction::CameraRefresh::Kind::effect, i,
                            camera.view});
    requests.push_back({reconstruction::CameraRefresh::Kind::minimap, 0,
                        camera.view});
    auto inputs = source.effectViews;
    inputs.width = map.width;
    inputs.height = map.height;
    applyCameraViews(animation, requests, creatures, effects, state.minimap, inputs,
                     source.specialCatalog);
    if (!changedView) {
      std::vector<std::pair<AnimationReceiverId,
                            reconstruction::AnimationControllerState>>
          restore;
      for (const auto &p : before) {
        auto it = state.receivers.find(p.first);
        if (it == state.receivers.end())
          continue;
        const auto after = animation.snapshot(p.first);
        if (!it->second.owned || (sameId(after.resource, p.second.resource) &&
                                  after.sequence == p.second.sequence))
          restore.emplace_back(p.first, p.second.state);
      }
      animation.restore(restore);
    }
    state.appliedView = camera.view;
    state.refreshViews = false;
  }
  SceneFramePlan plan;
  plan.owner_ = identity_;
  plan.camera_ = camera;
  plan.serial = state.serial;
  plan.epoch = state.epoch;
  plan.mapRevision = owner.revision();
  std::vector<reconstruction::SpriteQueueEntry> queue;
  std::vector<std::pair<std::uint32_t, reconstruction::SpriteQueueEntry>> mixedBuckets;
  std::vector<std::uint32_t> bucketCounts;
  std::optional<std::uint32_t> activeBucket;
  std::vector<std::optional<std::size_t>> owners;
  std::size_t drawCount = 0;
  std::optional<assets::ResourceId> lastResourceId;
  std::uint64_t lastResourceRevision = 0;
  const auto add = [&](SceneFrameEntry entry,
                       std::optional<std::size_t> ownerIndex) {
    if (entry.continuations.size() >= limits_.draws - drawCount)
      throw std::length_error("Scene draw budget");
    drawCount += 1 + entry.continuations.size();
    if (entry.rasterize && !entry.draw.colourRectangle && !entry.draw.additive) {
      if (!lastResourceId || !(*lastResourceId == entry.draw.resource)) {
        lastResourceId = entry.draw.resource;
        lastResourceRevision = resources_.resident(entry.draw.resource).revision;
        plan.resources[entry.draw.resource] = lastResourceRevision;
      }
    }
    const reconstruction::SpriteQueueEntry qEntry{
        entry.key, std::uint32_t(plan.queue.size())};
    if (activeBucket) {
      ++bucketCounts[*activeBucket];
      mixedBuckets.emplace_back(*activeBucket, qEntry);
    } else {
      queue.push_back(qEntry);
    }
    plan.queue.push_back(std::move(entry));
    owners.push_back(ownerIndex);
  };
  const auto &terrain = load(manifest_.terrain);
  const auto &terrainSprite = std::get<assets::Sprite>(terrain.image);
  if (published && usesBlueTerrainPalette(manifest_) && !manifest_.paletteModes.empty() &&
      terrainSprite.storage == assets::SpriteStorage::indexed8) {
    // A World can change the tint independently of the sprite or map.
    // Older packets and recompositions must also restore their own tint.
    auto blue = *manifest_.blueTerrainPalette;
    if (source.terrainTint) blue.tint = *source.terrainTint;
    if (boundTerrainTint_ != blue.tint) {
      palettes_.appendBlueTerrain(manifest_.terrain, manifest_.shading, blue);
      boundTerrainTint_ = blue.tint;
    }
  }
  const auto visits = reconstruction::traverseTerrain(
      map.width, map.height, map.layers, camera,
      source.traversalViewport.value_or(manifest_.viewport),
      [&](unsigned x, unsigned y, unsigned z) {
        const auto &c =
            map.cells[(std::size_t(z) * map.height + y) * map.width + x];
        return std::array<std::uint16_t, 2>{c.flags8, c.flags10};
      });
  enum CellPhase { terrainPhase, effectPhase, artifactPhase, creaturePhase, phaseCount };
  std::map<std::uint32_t, std::vector<const SceneArtifact*>> artifactsByCell;
  if (!source.artifacts.empty()) {
    if (!source.mixedCellOrder || !published || camera.view>3)
      throw std::invalid_argument("Artifacts require a mixed World with published light");
    for (const auto& item : source.artifacts) {
      if (item.cell>=map.cells.size() || item.lift>=16)
        throw std::invalid_argument("Artifact cell or fine height");
      artifactsByCell[item.cell].push_back(&item);
    }
  }
  using QueueEntries = std::vector<reconstruction::SpriteQueueEntry>;
  if (source.mixedCellOrder) {
    bucketCounts.assign(visits.size() * phaseCount, 0u);
    mixedBuckets.reserve(visits.size() * 2u);
  }
  plan.queue.reserve(visits.size() * 2u);
  owners.reserve(visits.size() * 2u);
  if (cellOwnerIndex_.size() < map.cells.size())
    cellOwnerIndex_.assign(map.cells.size(), ~0u);
  std::vector<std::size_t> touchedOwnerCells;
  touchedOwnerCells.reserve(visits.size());
  struct OwnerIndexReset {
    std::vector<std::uint32_t> &index;
    std::vector<std::size_t> &touched;
    ~OwnerIndexReset() {
      for (const auto cell : touched) index[cell] = ~0u;
    }
  } ownerIndexReset{cellOwnerIndex_, touchedOwnerCells};
  const render::Rect viewport{manifest_.viewport.left, manifest_.viewport.top,
                              manifest_.viewport.right,
                              manifest_.viewport.bottom};
  for (std::size_t i = 0; i < visits.size(); ++i) {
    const auto &visit = visits[i];
    if (source.mixedCellOrder) activeBucket = std::uint32_t(i * phaseCount + terrainPhase);
    const auto &cell = map.cells[visit.cell];
    auto definition = reconstruction::decodeTerrainDefinition(
        catalog.records[cell.definition]);
    auto admission = manifest_.admission;
    admission.view = camera.view;
    admission.player = source.terrainPlayer.value_or(admission.player);
    admission.cutLevel = camera.cutLevel;
    admission.mode = camera.mode;
    if (published) {
      admission.forceVisible = published->forceVisible;
      // The recovered multiply keeps the low 32 bits before the signed clamp.
      const auto bits = (camera.specialLayer-visit.layer)*std::uint32_t(published->layerRamp);
      std::int32_t bias;
      std::memcpy(&bias,&bits,sizeof bias);
      admission.lightBias = std::max(0,bias);
    }
    const int shade = lightAt(visit.column % map.width, visit.row % map.height, visit.layer);
    reconstruction::TerrainTile tile{
        int(visit.row), int(visit.column), int(visit.layer),
        visit.anchorX,  visit.anchorY,     visit.priority,
        cell.flags8,    cell.flags10,      std::int8_t(shade)};
    const std::uint32_t existingOwner = cellOwnerIndex_[visit.cell];
    std::size_t index;
    if (existingOwner == ~0u) {
      index = plan.owners.size();
      cellOwnerIndex_[visit.cell] = std::uint32_t(index);
      touchedOwnerCells.push_back(visit.cell);
      const auto identity = [&](unsigned frame) {
        return terrainSprite.frames
            .at(frame < terrainSprite.frames.size() ? frame : 0)
            .sourceOffset;
      };
      plan.owners.push_back({identity(definition.body[admission.view]),
                             identity(definition.first[admission.view]),
                             identity(definition.second[admission.view]),
                             tile.flags8, tile.flags10});
    } else {
      index = existingOwner;
      tile.flags8 = plan.owners[index].flags8;
      tile.flags10 = plan.owners[index].flags10;
    }
    // Terrain can return above the fog test. In that case the cell stays
    // admitted for artifacts even when the terrain body is concealed.
    const auto items=artifactsByCell.find(visit.cell);
    if (items!=artifactsByCell.end() && shade>source.artifactLightThreshold &&
        (admission.mode!=1 || (tile.flags8&3u)<=admission.player ||
         reconstruction::terrainBelowConcealmentCut(tile,admission))) {
      activeBucket = std::uint32_t(i * phaseCount + artifactPhase);
      for (const auto* item : items->second) {
        if (item->kind!=31 && item->kind!=33)
          throw std::invalid_argument("Unsupported artifact printer "+std::to_string(item->kind));
        const auto& resource=load(item->resource);
        const auto& sprite=std::get<assets::Sprite>(resource.image);
        const auto& frame=sprite.frames.at(item->frame);
        render::SceneDraw draw{item->resource,item->frame,
            narrow(std::int64_t(visit.anchorX)+item->offset.x),
            narrow(std::int64_t(visit.anchorY)+item->offset.y-item->lift)};
        draw.viewport=viewport;
        int light=shade+(item->pointerHit?32:0);
        if (light!=-127) light=light/published->quantum*published->quantum;
        if (sprite.storage==assets::SpriteStorage::indexed8 && !frame.empty()) {
          if (manifest_.paletteModes.empty() || (source.shadowClipLayer &&
              visit.layer<*source.shadowClipLayer && light!=-127))
            throw std::invalid_argument("Unbound artifact palette");
          palettes_.apply(draw,manifest_.paletteOrdinal.value_or(manifest_.paletteModes.size()-1),light);
        }
        // The original submits even offscreen anchors. Dropping one here
        // changes the order of equal-depth rows in the full queue.
        const auto plane=map.width*map.height;
        const auto key=reconstruction::spriteDepthKey(
            {int(item->cell%map.width)*32+16, int(item->cell%plane/map.width)*32+16,
             int(item->cell/plane)*16,narrow(std::int64_t(visit.priority)+2)},camera.view);
        add({draw,key,int(item->kind),light,{},{}},{});
      }
      activeBucket = std::uint32_t(i * phaseCount + terrainPhase);
    }
    for (auto draw : reconstruction::submitTerrain(
             definition, tile, admission,
             std::uint32_t(terrain.frameCount() - 1))) {
      if (published && draw.kind==33 && draw.shade!=-127)
        draw.shade = draw.shade/published->quantum*published->quantum;
      render::SceneDraw command{manifest_.terrain, draw.frame, draw.anchorX,
                                draw.anchorY};
      command.viewport = viewport;
      if (terrainSprite.storage == assets::SpriteStorage::indexed8 &&
          !manifest_.paletteModes.empty() &&
          !terrainSprite.frames.at(draw.frame).empty()) {
        // Kind 33 uses the black fast copy at -127. A horizontal retry
        // passes the layer palette selector to clippedCopy, even at -127.
        const auto &frame = terrainSprite.frames.at(draw.frame);
        const auto left = std::int64_t(draw.anchorX) - frame.originX;
        const bool clipped = left < viewport.left || left + frame.width >= viewport.right;
        if (usesBlueTerrainPalette(manifest_) && published && visit.layer < camera.specialLayer &&
            draw.kind == 33 && draw.shade <= 0 && (draw.shade != -127 || clipped))
          palettes_.applyBlueTerrain(command, draw.shade);
        else
          palettes_.apply(command,
                          manifest_.paletteOrdinal.value_or(manifest_.paletteModes.size() - 1),
                          draw.shade);
      }
      add({command, draw.key, draw.kind, draw.shade, {}, visit.cell,
           !draw.role && draw.kind == 33}, index);
    }
    plan.owners[index].flags8 = tile.flags8;
    plan.owners[index].flags10 = tile.flags10;
  }
  std::vector<SceneVerticalBarDraw> verticalBars;
  for (const auto& row:planCreatureCellDraws(source,map,catalog,visits,camera,&state.visualHistory,&verticalBars)) {
    if (source.mixedCellOrder) activeBucket = std::uint32_t(row.visit * phaseCount + creaturePhase);
    const auto& entity=source.entities[row.entity];
    const auto& layer=entity.layers.front();
    const auto& resourceId=row.ownerIconFrame?source.creatureCells->ownerIcons->resource.value()
        :layer.animation.resource;
    const auto frame=row.ownerIconFrame.value_or(row.bodyFrameOverride.value_or(*layer.animation.fixedFrame));
    const auto& resource=resources_.resident(resourceId);
    if (frame>=resource.frameCount())
      throw std::out_of_range("Scene creature cell draw frame");
    render::SceneDraw draw{resourceId,frame,row.x,row.y};
    draw.viewport=viewport;
    switch (row.kind) {
      case 1: draw.composite.mode=render::CompositeMode::projectedShadow; break;
      case 3: draw.composite.mode=render::CompositeMode::quarterSource; break;
      case 4: draw.composite.mode=render::CompositeMode::half; break;
      case 5: draw.composite.mode=render::CompositeMode::quarterDestination; break;
      default: break;
    }
    if (row.rasterClipOffset) {
      const auto& art = std::get<assets::Sprite>(resource.image).frames.at(frame);
      const auto bottom = std::int64_t(row.y) + art.height - art.originY + *row.rasterClipOffset;
      // Shadows have no auxiliary dispatch. Ordinary bodies use this single
      // clip only when the auxiliary half cannot intersect the sprite.
      if (bottom > viewport.top && bottom < viewport.bottom)
        draw.viewport->bottom = int(bottom);
    }
    if (row.kind>=15 && row.kind<=22) {
      const auto& art=std::get<assets::Sprite>(resource.image).frames.at(frame);
      const auto left=std::int64_t(row.x)-art.originX;
      auto& composite=draw.composite;
      composite.mode=render::CompositeMode::displace;
      composite.retainOutsideDisplacement=true;
      draw.wholeOpaqueRunClipping=true;
      if (left<viewport.left || left+art.width>viewport.right) {
        // The horizontal clipping branch uses a fixed triangular wave.
        composite.rowPeriod=16;
        for (unsigned i=0;i<16;++i)
          composite.rowOffsets[i]=std::abs(8-int((source.tick+i)&15u));
      } else {
        // Forest's captured sine peaks round to one at binary64 precision.
        static const auto table=reconstruction::startupWaveTableForPrecision<double>();
        const auto amplitude=unsigned(row.kind-14);
        composite.rowPeriod=2*amplitude;
        composite.rowOffsets=reconstruction::startupWaveOffsets(table,amplitude,source.tick);
      }
    } else if (row.kind!=1) {
      if (const auto* sprite=std::get_if<assets::Sprite>(&resource.image);
          sprite && sprite->storage==assets::SpriteStorage::indexed8 &&
          !sprite->frames.at(draw.frame).empty()) {
        const bool red=!row.ownerIconFrame && !row.isAfterimage && entity.creatureDraw->pointerHit &&
                       entity.owner!=source.creatureCells->player;
        const bool blue=!red && !row.ownerIconFrame && entity.creatureDraw->bluePalette && row.shade!=-127;
        if (red && !manifest_.creatureRedBoost)
          throw std::invalid_argument("World creature red palette is unbound");
        if (blue && !manifest_.creatureBlueTint)
          throw std::invalid_argument("World creature blue palette is unbound");
        if (!manifest_.paletteModes.empty()) {
          const auto ordinal=red?manifest_.paletteModes.size():
              blue?manifest_.paletteModes.size()+unsigned(manifest_.creatureRedBoost):
              manifest_.paletteOrdinal.value_or(manifest_.paletteModes.size()-1);
          palettes_.apply(draw,ordinal,row.shade);
        }
      }
    }
    add({draw,row.depth,row.kind,row.shade,entity.identity,{}},{});
  }
  const reconstruction::TerrainViewProjection projection(map.width, map.height,
                                                         camera);
  const auto drawEntity = [&](const SceneEntitySource& entity,
                              const reconstruction::TerrainVisit* visit) {
    if (manifest_.lightPlayer >= 0 &&
        !entity.visible.at(unsigned(manifest_.lightPlayer)))
      return;
    std::optional<assets::AnimationRecord> body;
    const auto centre = entity.identity.family == game::Family::creature ? 16 : 0;
    const auto x = narrow(std::int64_t(entity.fine.x) + centre);
    const auto y = narrow(std::int64_t(entity.fine.y) + centre);
    auto [anchorX, anchorY] = projection.project(x, y, entity.fine.z);
    const auto &bodyPlacement = entity.viewZeroBody;
    if (bodyPlacement) {
      if (camera.view != 0 || entity.identity.family != game::Family::creature)
        throw std::invalid_argument("View-zero body placement requires a creature");
      const auto cell = projection.project(entity.cell.x * 32, entity.cell.y * 32,
                                           entity.fine.z);
      anchorX = narrow(std::int64_t(cell[0]) + bodyPlacement->fromCell.x);
      anchorY = narrow(std::int64_t(cell[1]) + bodyPlacement->fromCell.y);
    }
    auto depth = bodyPlacement ? bodyPlacement->depthFine : game::Point{x, y, entity.fine.z};
    int visitPriority = 0;
    if (entity.projectEffectFromCell) {
      if (camera.view > 3 || entity.identity.family != game::Family::missileEffect)
        throw std::invalid_argument("Cell-projected effect requires a valid camera view");
      if (!visit)
        return;
      const auto dx = std::int64_t(entity.fine.x) - 32 * entity.cell.x - 16;
      const auto dy = std::int64_t(entity.fine.y) - 32 * entity.cell.y - 16;
      std::int64_t sx = 0, sy = 0;
      switch (camera.view) {
        case 0: sx = dx - dy; sy = (dx + dy) / 2; break;
        case 1: sx = dx + dy; sy = (dy - dx) / 2; break;
        case 2: sx = dy - dx; sy = -((dx + dy) / 2); break;
        default: sx = -(dx + dy); sy = (dx - dy) / 2; break;
      }
      // The cell traversal has already accounted for the current layer.
      anchorX = narrow(visit->anchorX + sx);
      anchorY = narrow(visit->anchorY + sy - (entity.fine.z & 15));
      visitPriority = visit->priority;
      if (entity.type == 8) {
        // Type 8 sorts at the cell centre; an exact grid boundary advances the
        // camera-facing depth coordinate only while the raster keeps fine pose.
        std::int64_t ex = entity.cell.x, ey = entity.cell.y;
        if (!(entity.fine.x & 31) && (camera.view == 0 || camera.view == 3)) ++ex;
        if (!(entity.fine.y & 31) && camera.view < 2) ++ey;
        depth = {narrow(ex * 32 + 16), narrow(ey * 32 + 16),
                 narrow(std::int64_t(entity.cell.z) * 16)};
      }
    }
    for (const auto &layer : entity.layers) {
      if (layer.livingOnly &&
          !reconstruction::modeOneVisible(entity.health ? 1 : 0, 1))
        continue;
      auto resourceId = layer.animation.resource;
      std::size_t frame = layer.animation.fixedFrame.value_or(0);
      std::optional<assets::AnimationRecord> displayed;
      if (state.receivers.count({entity.identity.token(), layer.channel})) {
        const auto pose =
            animation.snapshot({entity.identity.token(), layer.channel});
        if (!pose.frame)
          continue;
        resourceId = pose.resource;
        frame = *pose.frame;
        displayed = record(resources_.resident(resourceId), pose);
      }
      const auto &resource = load(resourceId);
      if (frame >= resource.frameCount())
        throw std::out_of_range("Scene entity frame");
      if (!layer.attachment && displayed)
        body = displayed;
      auto offset = layer.animation.fixedFrameOffset.value_or(
          reconstruction::AnimationOffset{});
      if (layer.attachment) {
        if (!body)
          continue;
        offset = reconstruction::attachmentOffset(
            *body, *layer.attachment, entity.width, camera.view);
      } else if (displayed)
        offset = reconstruction::spriteOffset(*displayed, entity.width,
                                              camera.view);
      render::SceneDraw draw{resourceId, frame,
                             narrow(std::int64_t(anchorX) + offset.x),
                             narrow(std::int64_t(anchorY) + offset.y)};
      draw.viewport = viewport;
      draw.composite = layer.composite;
      const auto shade = layer.lit ? lightAt(unsigned(entity.cell.x),
                                           unsigned(entity.cell.y),
                                           unsigned(entity.cell.z)) : 0;
      if (const auto *sprite = std::get_if<assets::Sprite>(&resource.image);
          sprite && sprite->storage == assets::SpriteStorage::indexed8 &&
          !sprite->frames[frame].empty() && !manifest_.paletteModes.empty())
        palettes_.apply(draw,
                        manifest_.paletteOrdinal.value_or(
                            manifest_.paletteModes.size() - 1),
                        shade);
      const auto key = reconstruction::spriteDepthKey(
          {depth.x, depth.y, depth.z,
           narrow(std::int64_t(layer.priority) + visitPriority)}, camera.view);
      SceneFrameEntry entry{draw, key, layer.kind, shade, entity.identity, {}};
      if (entity.projectEffectFromCell && layer.kind == 2) {
        // 0x57e8e0 uses four blended passes when 0x6de6e1 != 0, or two opaque
        // copy passes when 0x6de6e1 == 0. It walks by encoded size with separate origins.
        const auto &sprite = std::get<assets::Sprite>(resource.image);
        const std::size_t passes = source.effectBlendEnabled ? 4u : 2u;
        if (sprite.storage != assets::SpriteStorage::indexed8 || sprite.frames.size() - frame < passes)
          throw std::invalid_argument("Incomplete indexed Forest effect group");
        entry.continuations.reserve(passes - 1);
        static constexpr std::array<render::CompositeMode, 3> blended{
            render::CompositeMode::quarterDestination,
            render::CompositeMode::half, render::CompositeMode::quarterSource};
        static constexpr std::array<render::CompositeMode, 1> unblended{
            render::CompositeMode::copy};
        const auto *modes = source.effectBlendEnabled ? blended.data() : unblended.data();
        for (std::size_t pass = 0; pass + 1 < passes; ++pass) {
          const auto &prior = sprite.frames[frame];
          const auto &part = sprite.frames[++frame];
          if (std::uint64_t(prior.sourceOffset) + prior.encodedSize != part.sourceOffset)
            throw std::invalid_argument("Noncontiguous Forest effect group");
          auto next = draw;
          next.frame = frame;
          next.composite.mode = modes[pass];
          next.colours.reset();
          if (!part.empty() && !manifest_.paletteModes.empty())
            palettes_.apply(next, manifest_.paletteOrdinal.value_or(manifest_.paletteModes.size() - 1), shade);
          entry.continuations.push_back(std::move(next));
        }
      }
      add(std::move(entry), {});
    }
  };
  activeBucket.reset();
  std::map<std::size_t, std::vector<const SceneEntitySource*>> effectsByCell;
  for (const auto& entity : source.entities) {
    if (source.creatureCells && entity.identity.family == game::Family::creature)
      continue;
    if (!entity.projectEffectFromCell) {
      drawEntity(entity, nullptr);
      continue;
    }
    if (source.mixedCellOrder) {
      if (!entity.effectCellOrder) continue;
      const auto& c = entity.cell;
      const auto cell = (std::size_t(c.z)*map.height+c.y)*map.width+c.x;
      effectsByCell[cell].push_back(&entity);
      continue;
    }
    const auto visit = std::find_if(visits.begin(), visits.end(), [&](const auto& candidate) {
      return candidate.column == unsigned(entity.cell.x) &&
             candidate.row == unsigned(entity.cell.y) &&
             candidate.layer == unsigned(entity.cell.z);
    });
    if (visit != visits.end()) drawEntity(entity, &*visit);
  }
  for (auto& [cell, effects] : effectsByCell)
    std::sort(effects.begin(), effects.end(), [](const auto* a, const auto* b) {
      return a->effectCellOrder < b->effectCellOrder;
    });
  if (source.mixedCellOrder) {
    for (std::size_t i = 0; i < visits.size(); ++i) {
      const auto found = effectsByCell.find(visits[i].cell);
      if (found == effectsByCell.end()) continue;
      activeBucket = std::uint32_t(i * phaseCount + effectPhase);
      const int cellLight = lightAt(visits[i].column % map.width,
                                    visits[i].row % map.height,
                                    visits[i].layer);
      const int shadeFloor = source.creatureCells ? source.creatureCells->ownShadeFloor : -127;
      const bool spectator = source.creatureCells && source.creatureCells->player < 0;
      bool first = true;
      for (const auto* entity : found->second) {
        if (entity->effectDraw) {
          const auto& ed = *entity->effectDraw;
          if (ed.heightClipped) break;
          const bool visible = ed.visible && (shadeFloor < cellLight + 15 || ed.alwaysVisible);
          const bool admitted = visible || (first && spectator);
          first = false;
          if (!admitted) continue;
        } else {
          first = false;
        }
        drawEntity(*entity, &visits[i]);
      }
    }
    QueueEntries mixed(mixedBuckets.size() + queue.size());
    std::uint32_t offset = 0;
    for (auto &count : bucketCounts) {
      const auto n = count;
      count = offset;
      offset += n;
    }
    for (const auto &[bucket, item] : mixedBuckets)
      mixed[bucketCounts[bucket]++] = item;
    std::copy(queue.begin(), queue.end(), mixed.begin() + mixedBuckets.size());
    queue.swap(mixed);
    activeBucket.reset();
  }
  std::optional<reconstruction::Kind8Random> particleRandom;
  if (source.particles) {
    const auto& particles=*source.particles;
    const auto& flies=particles.flies;
    if (!source.terrainPlayer || flies.randomFirst>=flies.randomWords.size() ||
        flies.randomSecond>=flies.randomWords.size())
      throw std::invalid_argument("Incomplete World particle projection source");
    particleRandom.emplace(0);
    particleRandom->first=flies.randomFirst;
    particleRandom->second=flies.randomSecond;
    particleRandom->words=flies.randomWords;
    const auto rows=planParticleCellDraws(particles,map,camera,*source.terrainPlayer);
    const auto& region=particles.clip;
    for (const auto& row:rows) {
      const auto& particle=particles.objects[row.slot];
      if (particle.raster==SceneParticleRaster::unsupported)
        throw std::invalid_argument("Admitted World particle has unsupported raster state");
      const bool fly=particle.raster==SceneParticleRaster::fly && particle.ownerVisible;
      std::optional<render::CompositeMode> colour;
      switch (particle.raster) {
        case SceneParticleRaster::colourCopy: colour=render::CompositeMode::copy; break;
        case SceneParticleRaster::quarterDestination: colour=render::CompositeMode::quarterDestination; break;
        case SceneParticleRaster::half: colour=render::CompositeMode::half; break;
        case SceneParticleRaster::quarterSource: colour=render::CompositeMode::quarterSource; break;
        default: break;
      }
      const bool additive=particle.raster==SceneParticleRaster::additive;
      if ((colour || additive) &&
          (particle.width<1 || particle.width>2 || particle.height<1 || particle.height>2))
        throw std::invalid_argument("World particle rectangle extent");
      render::SceneDraw draw{};
      if (fly) {
        if (!flies.resource || !flies.frames)
          throw std::invalid_argument("Visible World fly lacks a bound sprite bank");
        draw.resource=*flies.resource;
      }
      if (colour) {
        draw.composite.mode=*colour;
        const auto begin=particle.rasterWords.begin();
        draw.colourRectangle=render::ColourRectangle{{particle.width,particle.height,
            {begin,begin+particle.width*particle.height}}};
      }
      if (additive)
        draw.additive=render::AdditiveRectangle{particle.width,particle.height,
            {particle.rasterWords[0],particle.rasterWords[1],particle.rasterWords[2]}};
      draw.anchorX=row.x;
      draw.anchorY=row.y;
      draw.viewport=render::Rect{region.left,region.top,region.right,region.bottom};
      add({draw,row.depth,8,0,{},{},false,fly || colour || additive,row.slot},{});
    }
  }
  if (source.mixedCellOrder && source.capturePresortRows) {
    plan.presortRows.reserve(queue.size());
    for (const auto& item : queue)
      plan.presortRows.push_back(plan.queue[item.payload].queueRow());
  }
  reconstruction::sortSpriteQueue(queue);
  std::vector<SceneFrameEntry> ordered;
  std::vector<reconstruction::SpriteVisibilityEntry> visibility;
  ordered.reserve(queue.size());
  for (const auto &item : queue) {
    auto entry = std::move(plan.queue[item.payload]);
    std::optional<reconstruction::SpriteVisibilityShape> shape;
    std::uint32_t identity = 0;
    if (entry.rasterize && !entry.draw.colourRectangle && !entry.draw.additive) {
      const auto &resource = resources_.resident(entry.draw.resource);
      if (entry.particleSlot) {
        // The original chooses a fly frame in the draw method, not while
        // appending the row. Advance the copied RNG in candidate sort order.
        const auto frames=source.particles->flies.frames;
        if (frames!=resource.frameCount())
          throw std::invalid_argument("Bound World fly frame count changed");
        entry.draw.frame=(particleRandom->next()&0x7fffffffu)%frames;
        if (const auto* sprite=std::get_if<assets::Sprite>(&resource.image);
            sprite && sprite->storage==assets::SpriteStorage::indexed8 &&
            !sprite->frames.at(entry.draw.frame).empty() && !manifest_.paletteModes.empty())
          palettes_.apply(entry.draw,manifest_.paletteOrdinal.value_or(manifest_.paletteModes.size()-1),0);
      } else if (const auto *sprite = std::get_if<assets::Sprite>(&resource.image)) {
        const auto &frame = sprite->frames.at(entry.draw.frame);
        shape = reconstruction::decodeSpriteVisibility(
            frame.auxiliaryData[0], frame.auxiliaryData[1], frame.originX,
            frame.originY);
        identity = frame.sourceOffset;
      }
    }
    visibility.push_back({shape, entry.draw.anchorX, entry.draw.anchorY,
                          entry.kind, identity, owners[item.payload]});
    ordered.push_back(std::move(entry));
  }
  if (manifest_.visibility) {
    const auto &view = manifest_.viewport;
    auto grid = view.right > 800 || view.bottom > 600
                    ? reconstruction::SpriteVisibilityGrid(view)
                    : reconstruction::SpriteVisibilityGrid(view.right > 640 ||
                                                           view.bottom > 512);
    reconstruction::applySpriteVisibility(visibility, grid, plan.owners);
  }
  for (std::size_t i = 0; i < ordered.size(); ++i) {
    ordered[i].kind = visibility[i].kind;
    ordered[i].draw.visible = visibility[i].kind != -2;
  }
  plan.queue = std::move(ordered);
  // SM09 post-queue vertical health bars (No-CD 0x4fd570..0x4fd59c + 0x58f890).
  for (const auto& entry : verticalBars) {
    if (plan.queue.size() >= limits_.draws)
      throw std::length_error("Scene draw budget");
    render::Image barImg{int(entry.bar.width), int(entry.bar.height),
                         std::vector<std::uint32_t>(std::size_t(entry.bar.width) * entry.bar.height)};
    for (unsigned by = 0; by < entry.bar.height; ++by)
      for (unsigned bx = 0; bx < entry.bar.width; ++bx)
        barImg.pixels[std::size_t(by) * entry.bar.width + bx] =
            mnm_vertical_bar_pixel(entry.bar.width, entry.bar.height, entry.bar.fill, 0, bx, by);
    render::SceneDraw draw{};
    draw.anchorX = entry.x;
    draw.anchorY = entry.y;
    draw.viewport = viewport;
    draw.colourRectangle = render::ColourRectangle{std::move(barImg)};
    draw.composite.mode = render::CompositeMode::copy;
    draw.visible = true;
    draw.clip = true;
    plan.queue.push_back({std::move(draw), 0, 31, 0, source.entities[entry.entity].identity, {}, false, true});
  }
  return plan;
}
SceneFramePlan SceneSession::recompose() {
  checkThread();
  if (!source_)
    throw std::logic_error("Scene has no accepted source snapshot");
  if (state_.serial == std::numeric_limits<std::uint64_t>::max())
    throw std::overflow_error("Scene serial exhausted");
  State candidate(state_, manifest_.useLighting);
  ++candidate.serial;
  auto animation = animations_.stage();
  auto plan = compose(*source_, candidate, animation, *map_);
  animations_.publish(std::move(animation));
  state_ = std::move(candidate);
  return plan;
}
void SceneSession::validatePlan(const SceneFramePlan &plan) const {
  checkThread();
  if (plan.owner_.lock() != identity_ || plan.serial != state_.serial ||
      plan.epoch != state_.epoch || plan.mapRevision != map_->revision() ||
      plan.queue.size() > limits_.draws)
    throw std::invalid_argument("Stale or oversized scene frame plan");
  for (const auto &p : plan.resources)
    if (resources_.resident(p.first).revision != p.second)
      throw std::invalid_argument("Scene frame resource revision changed");
}

reconstruction::GroundPickingResult SceneSession::pickGround(
    const SceneFramePlan &plan, int x, int y) const {
  validatePlan(plan);
  const auto &input = *source_;
  const auto &map = input.committedTerrain ? *input.committedTerrain :
      input.terrain ? *input.terrain : map_->map();
  const auto &catalog = input.terrainCatalog ? *input.terrainCatalog : map_->catalog();
  const auto &sprite = std::get<assets::Sprite>(resources_.resident(manifest_.terrain).image);
  std::vector<reconstruction::GroundTile> cells;
  cells.reserve(map.cells.size());
  for (const auto &cell : map.cells)
    cells.push_back({cell.definition, cell.flags8, cell.flags10});
  std::vector<reconstruction::TerrainDefinition> definitions;
  definitions.reserve(catalog.records.size());
  for (const auto &record : catalog.records)
    definitions.push_back(reconstruction::decodeTerrainDefinition(record));
  std::vector<reconstruction::PickingMask> masks;
  masks.reserve(sprite.frames.size());
  for (const auto &frame : sprite.frames)
    masks.emplace_back(frame.width, frame.height, frame.originX, frame.originY, frame.opaqueMask);
  const auto forceVisible = input.publishedLight
      ? input.publishedLight->forceVisible : manifest_.admission.forceVisible;
  return reconstruction::pickWorldGround(map.width, map.height, map.layers, plan.camera_,
      input.traversalViewport.value_or(manifest_.viewport),
      input.terrainPlayer.value_or(manifest_.admission.player), forceVisible,
      cells, definitions, masks, x, y);
}

std::optional<SceneIdentity>
SceneSession::pickActor(const SceneFramePlan &plan, int x, int y) const {
  validatePlan(plan);
  if (plan.serial != state_.completedSerial)
    throw std::invalid_argument("Actor picking requires a rendered frame");
  const auto &viewport = manifest_.viewport;
  if (x < viewport.left || x >= viewport.right || y < viewport.top ||
      y >= viewport.bottom)
    return {};
  for (auto it = displayedPickDraws_.rbegin();
       it != displayedPickDraws_.rend(); ++it) {
    if (it->clip &&
        (x < it->clip->left || x >= it->clip->right || y < it->clip->top ||
         y >= it->clip->bottom))
      continue;
    const auto &sprite = std::get<assets::Sprite>(
        resources_.resident(it->resource).image);
    const auto &mask = sprite.frames.at(it->frame);
    const auto column = std::int64_t(x) - it->x + mask.originX;
    const auto row = std::int64_t(y) - it->y + mask.originY;
    if (column >= 0 && column < mask.width && row >= 0 && row < mask.height &&
        mask.opaqueMask.at(std::size_t(row) * mask.width + column)) {
      if (it->actor && it->actor->family == game::Family::creature)
        return it->actor;
      return {};
    }
  }
  return {};
}

void SceneSession::render(const SceneFramePlan &plan,
                          render::SceneBatchBudget budget,
                          bool capturePickDraws) {
  validatePlan(plan);
  if (!budget.draws || budget.draws > limits_.draws ||
      budget.uploadBytes < 8192 || budget.time.count() <= 0)
    throw std::invalid_argument("Scene frame batch budget");
  std::vector<render::SceneDraw> draws;
  draws.reserve(plan.queue.size());
  for (const auto &p : plan.queue)
    p.forEachRaster([&](const auto &draw) { draws.push_back(draw); });
  std::vector<PickDraw> pickDraws;
  if (capturePickDraws &&
      std::any_of(plan.queue.begin(), plan.queue.end(), [](const auto &entry) {
        return entry.actor && entry.actor->family == game::Family::creature;
      })) {
    for (const auto &entry : plan.queue) {
      const auto &draw = entry.draw;
      if (entry.rasterize && draw.visible && draw.composite.mode == render::CompositeMode::copy &&
          !draw.rowEffect && !draw.wholeOpaqueRunClipping &&
          !draw.additive && !draw.colourRectangle &&
          std::holds_alternative<assets::Sprite>(
              resources_.resident(draw.resource).image))
        pickDraws.push_back({draw.resource, draw.frame, draw.anchorX,
                             draw.anchorY, draw.viewport, entry.actor});
    }
  }
  auto camera = state_.camera;
  // Most frames only finish/decrement scheduling state. Copy controllers and
  // generation-bound view pools only when a queued turn has actual consumers.
  struct Turn {
    SceneAnimationBindings animation;
    SceneMinimapView minimap;
    std::vector<SceneCreatureView> creatures;
    std::vector<SceneEffectView> effects;
    Turn(SceneAnimationBindings &bindings, const State &state)
        : animation(bindings.stage()), minimap(state.minimap),
          creatures(state.creatures), effects(state.effects) {}
  };
  std::optional<Turn> turn;
  const bool complete = state_.completedSerial != plan.serial;
  if (complete) {
    reconstruction::beginTerrainCameraFrame(camera);
    if (camera.clockwise || camera.counterclockwise) {
      turn.emplace(animations_, state_);
      auto inputs = source_->effectViews;
      inputs.width = map_->map().width;
      inputs.height = map_->map().height;
      finishSceneCameraFrame(camera, turn->animation, turn->creatures,
                             turn->effects, turn->minimap, inputs,
                             source_->specialCatalog);
    } else {
      reconstruction::finishTerrainCameraFrame(camera, {}, {});
    }
  }
  renderer_->beginFrame(std::move(draws));
  for (std::size_t i = 0; i < 100000; ++i) {
    if (renderer_->drawNext(budget)) {
      if (complete) {
        if (turn) {
          animations_.publish(std::move(turn->animation));
          state_.minimap = turn->minimap;
          state_.creatures = std::move(turn->creatures);
          state_.effects = std::move(turn->effects);
        }
        state_.camera = camera;
        state_.appliedView = camera.camera.view;
        state_.completedSerial = plan.serial;
      }
      displayedPickDraws_ = std::move(pickDraws);
      return;
    }
    if (auto need = renderer_->uploadNeed())
      renderer_->supplyUpload(
          *need, render::prepareResourceUpload(
                     resources_.resident(need->request.id), need->request));
  }
  throw std::length_error("Scene frame exceeded bounded submission iterations");
}
render::Image SceneSession::read() {
  checkThread();
  return renderer_->read();
}
QImage SceneSession::present() {
  checkThread();
  return renderer_->present();
}
render::GpuFrame SceneSession::presentGpu() {
  checkThread();
  return renderer_->presentGpu();
}
void SceneSession::retire() {
  checkThread();
  auto map = std::make_unique<EntityMap>(*initialMap_);
  State fresh(capacity(limits_.entities), manifest_.useLighting);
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
}
} // namespace mnm::scene
