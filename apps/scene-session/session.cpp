#include "session.hpp"
#include "creature_cell_draw.hpp"
#include "../../reconstruction/rendering/particle_publication.hpp"
#include "../../reconstruction/rendering/startup_canvas.hpp"
#include "../../reconstruction/rendering/vertical_bar.h"
#include "../../reconstruction/rendering/world_trail.hpp"
#include "../../renderer/sprites/tint_colour.hpp"
#include "particle_cell_draw.hpp"
#include "../../reconstruction/rendering/kind8_random.hpp"
#include "../../reconstruction/animation/attachment.hpp"
#include "../../reconstruction/rendering/terrain_traversal.hpp"
#include <algorithm>
#include <cmath>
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
const std::array<int, 16> &waterWaveTable() {
  static const auto table = [] {
    std::array<int, 16> t{};
    for (int i = 0; i < 16; ++i)
      t[std::size_t(i)] = 8 - int(-8.0 * std::sin(i * 0x1.921fb52713c02p-2));
    return t;
  }();
  return table;
}
const std::array<int, 6> &shimmerWaveTable() {
  static const auto table = [] {
    std::array<int, 6> t{};
    for (int i = 0; i < 6; ++i)
      t[std::size_t(i)] = 3 + int(3.0 * std::sin(i * 0x1.921fb52713c02p-2));
    return t;
  }();
  return table;
}
bool clipTrail3D(std::int32_t &x0, std::int32_t &y0, std::int32_t &z0,
                 std::int32_t &x1, std::int32_t &y1, std::int32_t &z1,
                 std::int32_t xmin, std::int32_t xmax, std::int32_t ymin,
                 std::int32_t ymax, std::int32_t zmin, std::int32_t zmax) {
  const auto code = [&](std::int32_t x, std::int32_t y, std::int32_t z) -> unsigned {
    unsigned c = 0;
    if (z < zmin) c |= 32u;
    if (z > zmax) c |= 16u;
    if (x < xmin) c |= 8u;
    if (x > xmax) c |= 4u;
    if (y < ymin) c |= 2u;
    if (y > ymax) c |= 1u;
    return c;
  };
  // Exact 0x4dfd00 Cohen-Sutherland: z -> x -> y outcode order, float deltas,
  // multiply-before-divide with truncate-after-add relative to the clipped endpoint.
  for (int iter = 0; iter < 32; ++iter) {
    const unsigned c0 = code(x0, y0, z0), c1 = code(x1, y1, z1);
    if ((c0 | c1) == 0) return true;
    if ((c0 & c1) != 0) return false;
    const float dx = float(x1 - x0), dy = float(y1 - y0), dz = float(z1 - z0);
    const auto clipPoint = [&](unsigned out, std::int32_t &px, std::int32_t &py, std::int32_t &pz) {
      if (out & 32u) {
        py = int(double(zmin - pz) * double(dy) / double(dz) + double(py));
        px = int(double(zmin - pz) * double(dx) / double(dz) + double(px));
        pz = zmin;
      } else if (out & 16u) {
        py = int(double(zmax - pz) * double(dy) / double(dz) + double(py));
        px = int(double(zmax - pz) * double(dx) / double(dz) + double(px));
        pz = zmax;
      } else if (out & 8u) {
        py = int(double(xmin - px) * double(dy) / double(dx) + double(py));
        pz = int(double(xmin - px) * double(dz) / double(dx) + double(pz));
        px = xmin;
      } else if (out & 4u) {
        py = int(double(xmax - px) * double(dy) / double(dx) + double(py));
        pz = int(double(xmax - px) * double(dz) / double(dx) + double(pz));
        px = xmax;
      } else if (out & 2u) {
        px = int(double(ymin - py) * double(dx) / double(dy) + double(px));
        pz = int(double(ymin - py) * double(dz) / double(dy) + double(pz));
        py = ymin;
      } else {
        px = int(double(ymax - py) * double(dx) / double(dy) + double(px));
        pz = int(double(ymax - py) * double(dz) / double(dy) + double(pz));
        py = ymax;
      }
    };
    if (c0) clipPoint(c0, x0, y0, z0);
    else clipPoint(c1, x1, y1, z1);
  }
  return false;
}
bool clipTrail2D(std::int32_t &x0, std::int32_t &y0,
                 std::int32_t &x1, std::int32_t &y1,
                 std::int32_t left, std::int32_t top,
                 std::int32_t right, std::int32_t bottom) {
  const auto code = [&](std::int32_t x, std::int32_t y) -> unsigned {
    unsigned c = 0;
    if (x < left) c |= 8u;
    if (x > right) c |= 4u;
    if (y < top) c |= 2u;
    if (y > bottom) c |= 1u;
    return c;
  };
  for (int iter = 0; iter < 16; ++iter) {
    const unsigned c0 = code(x0, y0), c1 = code(x1, y1);
    if ((c0 | c1) == 0) return true;
    if ((c0 & c1) != 0) return false;
    const float dx = float(x1 - x0), dy = float(y1 - y0);
    const auto clipPoint = [&](unsigned out, std::int32_t &px, std::int32_t &py) {
      if (out & 8u) {
        py = int(double(left - px) * double(dy) / double(dx) + double(py));
        px = left;
      } else if (out & 4u) {
        py = int(double(right - px) * double(dy) / double(dx) + double(py));
        px = right;
      } else if (out & 2u) {
        px = int(double(top - py) * double(dx) / double(dy) + double(px));
        py = top;
      } else {
        px = int(double(bottom - py) * double(dx) / double(dy) + double(px));
        py = bottom;
      }
    };
    if (c0) clipPoint(c0, x0, y0);
    else clipPoint(c1, x1, y1);
  }
  return false;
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
      state_(capacity(limits.entities), manifest_.useLighting),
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
  std::optional<StagedAnimation> stagedAnimation;
  const auto ensureAnimation = [&]() -> SceneAnimationBindings & {
    if (!stagedAnimation)
      stagedAnimation.emplace(animations_);
    return stagedAnimation->value;
  };
  if (state_.epoch != source.epoch)
    ensureAnimation().clear();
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
    if (source.effectivePublishedLight())
      candidate.visualHistory = state_.visualHistory;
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
  auto &active = activeTokensScratch_;
  auto &slots = activeSlotsScratch_;
  active.clear();
  slots.clear();
  if (active.bucket_count() < source.entities.size())
    active.reserve(source.entities.size());
  if (slots.bucket_count() < source.entities.size())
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
      auto sequence = fallback ? layer.animation.fallbackSequence
                               : layer.animation.sequence;
      bool remapped = fallback;
      const bool owned =
          fallback || (!layer.animation.continuation && !layer.animation.pose);
      if (owned && visual.animation &&
          sequence + 1u < visual.animation->starts.size() &&
          visual.animation->starts[sequence + 1u] -
                  visual.animation->starts[sequence] <= 1u) {
        const unsigned castAlt = 0x018u + (sequence & 7u);
        if ((sequence & ~7u) == 0x100u &&
            castAlt + 1u < visual.animation->starts.size() &&
            visual.animation->starts[castAlt + 1u] -
                    visual.animation->starts[castAlt] > 1u) {
          sequence = castAlt;
          remapped = true;
        } else if (layer.animation.fallbackSequence + 1u <
                       visual.animation->starts.size() &&
                   visual.animation->starts[layer.animation.fallbackSequence + 1u] -
                           visual.animation->starts[layer.animation.fallbackSequence] > 1u) {
          sequence = layer.animation.fallbackSequence;
          remapped = true;
        }
      }
      auto &animation = ensureAnimation();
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
                                     owned, sequence, remapped,
                                     layer.animation.fallbackSequence});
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
  if (!candidate.receivers.empty()) {
    auto &animation = ensureAnimation();
    for (const auto &old : candidate.receivers)
      if (!receivers.count(old.first)) {
        animation.retireReceiver(old.first);
        candidate.visualTicks.erase(old.first);
      }
  }
  if (!commands.empty())
    ensureAnimation().apply(commands);
  if (!restores.empty())
    ensureAnimation().restore(restores);
  if (!receivers.empty() || !candidate.receivers.empty())
    candidate.receivers = std::move(receivers);
  if (!options.visualTicks.empty()) {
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
    if (delta && !tickIds.empty()) {
      auto &animation = ensureAnimation();
      for (unsigned i = 0; i < delta; ++i)
        animation.advance(tickIds);
      // If an owned one-shot animation (e.g. rival wizard cast release) hit its
      // terminal stop opcode during visualTicks, return it cleanly to its
      // directional fallback/idle sequence so subsequent camera rotations preserve
      // active phase instead of switching on a stopped track.
      std::vector<SceneAnimationCommand> restarts;
      for (const auto &id : tickIds) {
        auto it = candidate.receivers.find(id);
        if (it == candidate.receivers.end() || !it->second.owned)
          continue;
        const auto snap = animation.snapshot(id);
        if (!snap.state.forward.active || !snap.state.forward.displayedRecord) {
          const auto restartSeq = it->second.fallbackSequence;
          restarts.push_back(
              {id, SceneAnimationCommand::Operation::startForward, restartSeq, {}});
          it->second.sourceSequence = restartSeq;
          it->second.fallback = true;
        }
      }
      if (!restarts.empty())
        animation.apply(restarts);
    }
  }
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
    if (!source.effectivePublishedLight() && (state_.epoch != source.epoch || delta)) {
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
        view.state.mainSequenceBase = binding->second.sourceSequence & ~7u;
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
  auto plan = compose(source, candidate, stagedAnimation, nextMap ? *nextMap : *map_,
                      options.flatDrawsOnly);
  auto retained =
      std::make_shared<const SceneSourceSnapshot>(std::move(source));
  if (stagedAnimation)
    animations_.publish(std::move(stagedAnimation->value));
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

SceneFramePlan SceneSession::compose(
    const SceneSourceSnapshot &source, State &state,
    std::optional<StagedAnimation> &stagedAnimation,
    const EntityMap &owner, bool flatDrawsOnly) {
  const auto ensureAnimation = [&]() -> SceneAnimationBindings & {
    if (!stagedAnimation)
      stagedAnimation.emplace(animations_);
    return stagedAnimation->value;
  };
  const auto &map = source.committedTerrain ? *source.committedTerrain :
      source.terrain ? *source.terrain : owner.map();
  if (map.width != owner.map().width || map.height != owner.map().height ||
      map.layers != owner.map().layers ||
      map.cells.size() != owner.map().cells.size())
    throw std::invalid_argument("Scene runtime geometry dimensions");
  const auto &catalog = source.terrainCatalog ? *source.terrainCatalog : owner.catalog();
  const auto *published = source.effectivePublishedLight();
  if (published &&
      (published->samples.size()!=std::size_t(map.width)*map.height*((map.layers+1)/2) ||
       published->quantum<=0 || published->layerRamp<-0x10000 || published->layerRamp>0x10000))
    throw std::invalid_argument("Scene published light extent or controls");
  const auto lightAt = [&](unsigned x,unsigned y,unsigned z) -> int {
    if (published)
      return published->samples[(std::size_t(z/2)*map.height+y)*map.width+x];
    return manifest_.useLighting ? state.lighting->cycle().field().at(x,y,z) : 0;
  };
  auto &creatures = state.creatures;
  auto &effects = state.effects;
  const auto &camera = state.camera.camera;
  const bool changedView = state.appliedView != camera.view;
  if (changedView || state.refreshViews) {
    auto &animation = ensureAnimation();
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
    try {
      applyCameraViews(animation, requests, creatures, effects, state.minimap, inputs,
                       source.specialCatalog);
    } catch (const std::runtime_error &) {
      // Mid-combat camera rotation can encounter a finished one-shot animation or
      // an installed .ani whose rotated directional sequence has a different record
      // layout than the prior facing. Restart only those receivers cleanly on the
      // new directional sequence rather than aborting camera rotation.
      auto nextCreatures = creatures;
      auto nextEffects = effects;
      auto nextMinimap = state.minimap;
      auto fallbackInputs = inputs;
      fallbackInputs.creatures.assign(nextCreatures.size(), {});
      for (std::size_t i = 0; i < nextCreatures.size(); ++i) {
        if (nextCreatures[i].active) {
          auto pos = nextCreatures[i].position;
          pos.viewDirection = nextCreatures[i].state.viewDirection;
          fallbackInputs.creatures[i] = pos;
        }
      }
      auto channelOf = [](reconstruction::AnimationViewAction::Target t) -> unsigned {
        using T = reconstruction::AnimationViewAction::Target;
        switch (t) {
        case T::main: return 0u;
        case T::special: return 1u;
        case T::secondary: return 2u;
        case T::effect: return 3u;
        default: throw std::invalid_argument("Unresolved linked animation target");
        }
      };
      auto applyActionSafe = [&](std::uint64_t owner,
                                 const reconstruction::AnimationViewAction &act) {
        using Op = reconstruction::AnimationViewAction::Operation;
        const AnimationReceiverId receiver{owner, channelOf(act.target)};
        if (act.operation == Op::bindCatalog) {
          animation.apply({{receiver, SceneAnimationCommand::Operation::bind, 0u,
                            source.specialCatalog.at(act.value)}});
        } else if (act.operation == Op::startForward) {
          animation.apply({{receiver, SceneAnimationCommand::Operation::startForward,
                            act.value, {}}});
        } else if (act.operation == Op::switchSequence) {
          try {
            animation.apply({{receiver, SceneAnimationCommand::Operation::switchSequence,
                              act.value, {}}});
          } catch (const std::runtime_error &) {
            animation.apply({{receiver, SceneAnimationCommand::Operation::startForward,
                              act.value, {}}});
          }
        }
      };
      for (const auto &req : requests) {
        if (req.kind == reconstruction::CameraRefresh::Kind::creature) {
          auto &cr = nextCreatures.at(req.ordinal);
          if (!cr.active)
            continue;
          cr.state.linkedEffect = bool(cr.linkedEffect);
          const auto actions =
              reconstruction::refreshCreatureView(cr.state, req.view, cr.special);
          fallbackInputs.creatures[req.ordinal]->viewDirection = cr.state.viewDirection;
          for (const auto &act : actions) {
            if (act.operation ==
                reconstruction::AnimationViewAction::Operation::refreshLinkedEffect) {
              if (cr.linkedEffect && cr.linkedEffect->ordinal < nextEffects.size() &&
                  nextEffects[cr.linkedEffect->ordinal].active &&
                  nextEffects[cr.linkedEffect->ordinal].identity ==
                      cr.linkedEffect->identity) {
                auto &ef = nextEffects[cr.linkedEffect->ordinal];
                const auto linked =
                    reconstruction::refreshCreatureLinkedEffect(ef.state, fallbackInputs);
                for (const auto &item : linked)
                  applyActionSafe(ef.identity, item);
              }
            } else {
              applyActionSafe(cr.identity, act);
            }
          }
        } else if (req.kind == reconstruction::CameraRefresh::Kind::effect) {
          auto &ef = nextEffects.at(req.ordinal);
          if (!ef.active)
            continue;
          const auto actions =
              reconstruction::refreshEffectView(ef.state, req.view, fallbackInputs);
          for (const auto &act : actions)
            applyActionSafe(ef.identity, act);
        } else if (req.kind == reconstruction::CameraRefresh::Kind::minimap) {
          nextMinimap.view = req.view;
          nextMinimap.dirty = true;
        }
      }
      creatures.swap(nextCreatures);
      effects.swap(nextEffects);
      state.minimap = nextMinimap;
    }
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
  plan.owners.swap(reclaimedPlanOwners_);
  plan.owners.clear();
  auto &entries = unsortedEntriesScratch_;
  entries.clear();
  struct EntriesReset {
    std::vector<SceneFrameEntry> &v;
    ~EntriesReset() { v.clear(); }
  } entriesReset{entries};
  auto &queue = queueScratch_;
  auto &mixedBuckets = mixedBucketsScratch_;
  auto &bucketCounts = bucketCountsScratch_;
  auto &owners = ownersScratch_;
  queue.clear();
  mixedBuckets.clear();
  bucketCounts.clear();
  owners.clear();
  std::optional<std::uint32_t> activeBucket;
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
        entry.key, std::uint32_t(entries.size())};
    if (activeBucket) {
      ++bucketCounts[*activeBucket];
      mixedBuckets.emplace_back(*activeBucket, qEntry);
    } else {
      queue.push_back(qEntry);
    }
    entries.push_back(std::move(entry));
    owners.push_back(ownerIndex);
  };
  const auto &terrain = load(manifest_.terrain);
  const auto &terrainSprite = std::get<assets::Sprite>(terrain.image);
  const auto ensureRefreshedBlue = [&](const assets::ResourceId &id) -> bool {
    if (!published || !usesBlueTerrainPalette(manifest_) || manifest_.paletteModes.empty())
      return false;
    auto blue = *manifest_.blueTerrainPalette;
    if (source.terrainTint) blue.tint = *source.terrainTint;
    const auto it = boundBlueTint_.find(id);
    if (it == boundBlueTint_.end() || it->second != blue.tint) {
      auto shading = manifest_.shading;
      if (id.kind == assets::ResourceKind::creature && manifest_.creaturePaletteCount)
        shading.count = *manifest_.creaturePaletteCount;
      else if (id.kind == assets::ResourceKind::effect && manifest_.effectPaletteCount)
        shading.count = *manifest_.effectPaletteCount;
      palettes_.appendBlueTerrain(id, shading, blue, id == manifest_.terrain);
      boundBlueTint_[id] = blue.tint;
    }
    return true;
  };
  if (terrainSprite.storage == assets::SpriteStorage::indexed8)
    ensureRefreshedBlue(manifest_.terrain);
  auto &visits = visitsScratch_;
  reconstruction::traverseTerrainInto(
      map.width, map.height, map.layers, camera,
      source.traversalViewport.value_or(manifest_.viewport),
      [&](unsigned x, unsigned y, unsigned z) {
        const auto &c =
            map.cells[(std::size_t(z) * map.height + y) * map.width + x];
        return std::array<std::uint16_t, 2>{c.flags8, c.flags10};
      },
      visits);
  enum CellPhase { terrainPhase, effectPhase, artifactPhase, creaturePhase, phaseCount };
  std::vector<std::vector<const SceneArtifact*>> artifactBuckets;
  auto &touchedArtifactCells = touchedArtifactCellsScratch_;
  touchedArtifactCells.clear();
  if (!source.artifacts.empty()) {
    if (!source.mixedCellOrder || !published || camera.view>3)
      throw std::invalid_argument("Artifacts require a mixed World with published light");
    if (cellArtifactIndex_.size() < map.cells.size())
      cellArtifactIndex_.assign(map.cells.size(), ~0u);
    artifactBuckets.reserve(source.artifacts.size());
    touchedArtifactCells.reserve(source.artifacts.size());
    for (const auto& item : source.artifacts) {
      if (item.cell>=map.cells.size() || item.lift>=16)
        throw std::invalid_argument("Artifact cell or fine height");
      auto &slot = cellArtifactIndex_[item.cell];
      if (slot == ~0u) {
        slot = std::uint32_t(artifactBuckets.size());
        artifactBuckets.emplace_back();
        touchedArtifactCells.push_back(item.cell);
      }
      artifactBuckets[slot].push_back(&item);
    }
  }
  struct ArtifactIndexReset {
    std::vector<std::uint32_t> &index;
    std::vector<std::uint32_t> &touched;
    ~ArtifactIndexReset() {
      for (const auto cell : touched) index[cell] = ~0u;
    }
  } artifactIndexReset{cellArtifactIndex_, touchedArtifactCells};
  if (source.mixedCellOrder) {
    bucketCounts.assign(visits.size() * phaseCount, 0u);
    mixedBuckets.reserve(visits.size() * 2u);
  }
  entries.reserve(visits.size() * 2u);
  plan.owners.reserve(visits.size());
  owners.reserve(visits.size() * 2u);
  if (cellOwnerIndex_.size() < map.cells.size())
    cellOwnerIndex_.assign(map.cells.size(), ~0u);
  auto &touchedOwnerCells = touchedOwnerCellsScratch_;
  touchedOwnerCells.clear();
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
  const auto clampClip = [&](render::Rect r) -> std::optional<render::Rect> {
    r.left = std::max(0, r.left);
    r.top = std::max(0, r.top);
    r.right = std::min(canvasExtent_[0], r.right);
    r.bottom = std::min(canvasExtent_[1], r.bottom);
    if (r.left >= r.right || r.top >= r.bottom) return std::nullopt;
    return r;
  };
  const auto defaultPaletteOrdinal = [&]() -> std::size_t {
    return manifest_.paletteOrdinal.value_or(manifest_.paletteModes.size() - 1);
  };
  const auto resolvePaletteOrdinal = [&](const assets::ResourceId &id,
                                         unsigned paletteIndex, int shade) -> std::size_t {
    if (id.kind == assets::ResourceKind::creature) {
      if (manifest_.creatureFullPaletteChain) {
        if (paletteIndex > 6)
          throw std::invalid_argument("Unsupported creature palette index");
        return paletteIndex;
      }
      if (paletteIndex == 0) return defaultPaletteOrdinal();
      if (paletteIndex == 2) {
        if (!manifest_.creatureRedBoost)
          throw std::invalid_argument("World creature red palette is unbound");
        return manifest_.paletteModes.size();
      }
      if (paletteIndex == 1) {
        if (shade == -127 && !manifest_.creatureBlueTint) return defaultPaletteOrdinal();
        if (!manifest_.creatureBlueTint)
          throw std::invalid_argument("World creature blue palette is unbound");
        return manifest_.paletteModes.size() + unsigned(manifest_.creatureRedBoost);
      }
      throw std::invalid_argument("World creature extended palette is unbound");
    }
    return defaultPaletteOrdinal();
  };
  // Shared 0x5002a0 sprite printer builder supporting all recovered kinds 0..34.
  const auto appendPrinterPasses = [&](std::vector<render::SceneDraw> &out,
                                       const assets::ResourceId &resourceId,
                                       std::size_t frame, int x, int y,
                                       int kind, int shade, unsigned paletteIndex,
                                       render::Rect clip, bool isCreature,
                                       bool useBlueTerrain) {
    const auto &resource = resources_.resident(resourceId);
    const auto *sprite = std::get_if<assets::Sprite>(&resource.image);
    const bool indexed = sprite && sprite->storage == assets::SpriteStorage::indexed8;
    const auto applyPal = [&](render::SceneDraw &d, std::size_t fIdx,
                              unsigned palIdx, int sh) {
      if (!indexed || sprite->frames.at(fIdx).empty() || manifest_.paletteModes.empty())
        return;
      if (useBlueTerrain && resourceId == manifest_.terrain) {
        palettes_.applyBlueTerrain(d, sh);
        return;
      }
      if (palIdx == 1u &&
          resourceId.kind == assets::ResourceKind::effect &&
          manifest_.blueTerrainPalette) {
        const auto &f = sprite->frames.at(fIdx);
        const auto left = std::int64_t(d.anchorX) - f.originX;
        const bool hClipped = left < clip.left || left + f.width >= clip.right;
        if (sh != -127 || hClipped) {
          // 0x49cb71..0x49cb77 builds effect palette 1 via 0x57d690(mode=1),
          // never via Terrain.spr's 0x57daa0 terrain-tint refresh.
          palettes_.apply(d, manifest_.paletteModes.size(), sh);
          return;
        }
      }
      const auto ordinal = isCreature
          ? resolvePaletteOrdinal(resourceId, palIdx, sh)
          : defaultPaletteOrdinal();
      palettes_.apply(d, ordinal, sh);
    };
    render::SceneDraw base{resourceId, frame, x, y};
    base.viewport = clip;
    switch (kind) {
      case 0:
      case 31:
      case 33:
        applyPal(base, frame, paletteIndex, shade);
        out.push_back(std::move(base));
        return;
      case 32:
      case 34:
        // Direct 16-bit RGB565 copy (no palette override).
        out.push_back(std::move(base));
        return;
      case 1:
        base.composite.mode = render::CompositeMode::projectedShadow;
        out.push_back(std::move(base));
        return;
      case 2: {
        // 0x57e8e0: 4 blended passes when 0x6de6e1 != 0, or 2 opaque copy passes when 0.
        if (!indexed) {
          out.push_back(std::move(base));
          return;
        }
        const std::size_t passes = source.effectBlendEnabled ? 4u : 2u;
        if (sprite->frames.size() - frame < passes)
          throw std::invalid_argument("Incomplete indexed Forest effect group");
        applyPal(base, frame, paletteIndex, shade);
        out.push_back(base);
        static constexpr std::array<render::CompositeMode, 3> blended{
            render::CompositeMode::quarterDestination,
            render::CompositeMode::half, render::CompositeMode::quarterSource};
        static constexpr std::array<render::CompositeMode, 1> unblended{
            render::CompositeMode::copy};
        const auto *modes = source.effectBlendEnabled ? blended.data() : unblended.data();
        std::size_t cur = frame;
        for (std::size_t pass = 0; pass + 1 < passes; ++pass) {
          const auto &prior = sprite->frames[cur];
          const auto &part = sprite->frames[++cur];
          if (std::uint64_t(prior.sourceOffset) + prior.encodedSize != part.sourceOffset)
            throw std::invalid_argument("Noncontiguous Forest effect group");
          auto next = base;
          next.frame = cur;
          next.composite.mode = modes[pass];
          next.colours.reset();
          applyPal(next, cur, paletteIndex, shade);
          out.push_back(std::move(next));
        }
        return;
      }
      case 3:
        base.composite.mode = render::CompositeMode::quarterSource;
        applyPal(base, frame, paletteIndex, shade);
        out.push_back(std::move(base));
        return;
      case 4:
        base.composite.mode = render::CompositeMode::half;
        applyPal(base, frame, paletteIndex, shade);
        out.push_back(std::move(base));
        return;
      case 5:
        base.composite.mode = render::CompositeMode::quarterDestination;
        applyPal(base, frame, paletteIndex, shade);
        out.push_back(std::move(base));
        return;
      case 6: {
        // PRT_WATER (0x596500): horizontal displacement using 0x656640[16]; skipped if H-clipped.
        if (!sprite) return;
        const auto &art = sprite->frames.at(frame);
        const auto left = std::int64_t(x) - art.originX;
        const auto top = std::int64_t(y) - art.originY;
        if (left < clip.left || left + art.width >= clip.right) return;
        const auto skip = top < clip.top ? std::uint32_t(clip.top - top) : 0u;
        const auto &wt = waterWaveTable();
        base.composite.mode = render::CompositeMode::displace;
        base.composite.retainOutsideDisplacement = true;
        base.composite.rowPeriod = 16;
        for (unsigned j = 0; j < 16; ++j)
          base.composite.rowOffsets[j] = wt[(j + source.tick + 1u - skip) & 15u];
        out.push_back(std::move(base));
        return;
      }
      case 7: {
        // PRT_OUTLINE (0x581630): runOutline when unclipped horizontally, half when clipped.
        if (!sprite) return;
        const auto &art = sprite->frames.at(frame);
        const auto left = std::int64_t(x) - art.originX;
        base.composite.mode = (left < clip.left || left + art.width > clip.right)
            ? render::CompositeMode::half : render::CompositeMode::runOutline;
        applyPal(base, frame, paletteIndex, shade);
        out.push_back(std::move(base));
        return;
      }
      case 10:
        // PRT_INC (0x580a90): additive sprite.
        base.composite.mode = render::CompositeMode::additive;
        applyPal(base, frame, paletteIndex, shade);
        out.push_back(std::move(base));
        return;
      case 11: {
        // PRT_SHIMMER (0x580260): source-row shift (amplitude 3, period 6).
        if (!sprite) return;
        const auto &art = sprite->frames.at(frame);
        if (art.empty()) {
          out.push_back(std::move(base));
          return;
        }
        const auto left = std::int64_t(x) - art.originX;
        const auto top = std::int64_t(y) - art.originY;
        const bool clipped = left < clip.left || left + art.width > clip.right;
        const auto &st = shimmerWaveTable();
        render::SpriteRowEffect effect;
        effect.kind = render::RowEffectKind::placeSource;
        effect.wholeRunClip = false;
        effect.offsets.resize(art.height);
        for (unsigned r = 0; r < art.height; ++r) {
          const auto sum = std::uint32_t(source.tick + std::uint32_t(top) + r);
          effect.offsets[r] = clipped
              ? std::abs(3 - int(sum % 6u))
              : st[sum % 6u];
        }
        applyPal(base, frame, paletteIndex, shade);
        base.rowEffect = std::move(effect);
        out.push_back(std::move(base));
        return;
      }
      case 12:
      case 13:
      case 14: {
        // PRT_OUTLINE_GOLD/BLUE/PINK (0x581200): tintOutline when H-unclipped, half (pal 0) when clipped.
        if (!sprite) return;
        const auto &art = sprite->frames.at(frame);
        const auto left = std::int64_t(x) - art.originX;
        if (left < clip.left || left + art.width > clip.right || !indexed) {
          base.composite.mode = render::CompositeMode::half;
          applyPal(base, frame, 0u, shade);
          out.push_back(std::move(base));
          return;
        }
        static constexpr std::array<std::array<std::uint32_t, 3>, 3> rgb{{
            {244u, 198u, 13u}, {10u, 10u, 255u}, {214u, 95u, 172u}}};
        const auto &c = rgb[std::size_t(kind - 12)];
        const auto word = render::tintColour565(c[0], c[1], c[2], std::clamp(shade, -127, 127));
        base.composite.mode = render::CompositeMode::tintOutline;
        base.colours.emplace().fill(word);
        out.push_back(std::move(base));
        return;
      }
      default:
        break;
    }
    if (kind >= 15 && kind <= 22) {
      if (!sprite) return;
      const auto &art = sprite->frames.at(frame);
      const auto left = std::int64_t(x) - art.originX;
      auto &composite = base.composite;
      composite.mode = render::CompositeMode::displace;
      composite.retainOutsideDisplacement = true;
      base.wholeOpaqueRunClipping = true;
      if (left < clip.left || left + art.width > clip.right) {
        composite.rowPeriod = 16;
        for (unsigned j = 0; j < 16; ++j)
          composite.rowOffsets[j] = std::abs(8 - int((source.tick + j) & 15u));
      } else {
        static const auto table = reconstruction::startupWaveTableForPrecision<double>();
        const auto amplitude = unsigned(kind - 14);
        composite.rowPeriod = 2 * amplitude;
        composite.rowOffsets = reconstruction::startupWaveOffsets(table, amplitude, source.tick);
      }
      out.push_back(std::move(base));
      return;
    }
    if (kind >= 23 && kind <= 30) {
      if (!sprite) return;
      const auto &art = sprite->frames.at(frame);
      if (art.empty()) {
        out.push_back(std::move(base));
        return;
      }
      const auto left = std::int64_t(x) - art.originX;
      const auto top = std::int64_t(y) - art.originY;
      const bool clipped = left < clip.left || left + art.width > clip.right;
      static const auto table = reconstruction::startupWaveTableForPrecision<double>();
      const auto amplitude = unsigned(kind - 14);
      render::SpriteRowEffect effect;
      effect.kind = render::RowEffectKind::sampleDestination;
      effect.wholeRunClip = true;
      effect.offsets.resize(art.height);
      for (unsigned r = 0; r < art.height; ++r) {
        const auto sum = std::uint32_t(source.tick + std::uint32_t(top) + r);
        if (clipped) {
          effect.offsets[r] = std::abs(8 - int(sum & 15u));
        } else {
          const auto idx = amplitude * 16u + (sum % (amplitude * 2u));
          effect.offsets[r] = idx < table.size() ? table[idx] : 0;
        }
      }
      base.rowEffect = std::move(effect);
      out.push_back(std::move(base));
      return;
    }
    throw std::invalid_argument("Unsupported sprite printer " + std::to_string(kind));
  };
  // Pre-decode terrain catalog definitions once per catalog identity instead of
  // unpacking 170+ bytes per visited cell on every frame.
  if (decodedCatalogPtr_ != catalog.records.data() ||
      decodedCatalogSize_ != catalog.records.size()) {
    decodedTerrainDefs_.clear();
    decodedTerrainDefs_.reserve(catalog.records.size());
    for (const auto &rec : catalog.records)
      decodedTerrainDefs_.push_back(reconstruction::decodeTerrainDefinition(rec));
    decodedCatalogPtr_ = catalog.records.data();
    decodedCatalogSize_ = catalog.records.size();
  }
  const bool terrainIndexed =
      terrainSprite.storage == assets::SpriteStorage::indexed8 &&
      !manifest_.paletteModes.empty();
  const auto terrainPaletteResolved =
      terrainIndexed ? palettes_.resolve(manifest_.terrain)
                     : ScenePaletteBindings::Resolved{};
  const auto terrainDefaultOrdinal =
      terrainIndexed ? manifest_.paletteOrdinal.value_or(manifest_.paletteModes.size() - 1)
                     : std::size_t(0);
  const bool terrainUsesBlue = usesBlueTerrainPalette(manifest_);
  const bool hasArtifacts = !artifactBuckets.empty();
  auto pickSnapshot = std::make_shared<ScenePickSnapshot>();
  pickSnapshot->epoch = state.epoch;
  pickSnapshot->serial = state.serial;
  pickSnapshot->mapWidth = map.width;
  pickSnapshot->mapHeight = map.height;
  pickSnapshot->mapLayers = map.layers;
  pickSnapshot->depthFloor = -std::int32_t(map.width << 6);
  pickSnapshot->viewport = manifest_.viewport;
  pickSnapshot->surface = canvasExtent_;
  pickSnapshot->maskBanks.reserve(16);
  auto &pickBankIndices = pickBankIndicesScratch_;
  pickBankIndices.clear();
  const auto resolvePickBank = [&](const assets::ResourceId &id) -> std::uint16_t {
    for (const auto &entry : pickBankIndices)
      if (entry.first == id)
        return entry.second;
    const auto &res = resources_.resident(id);
    auto &cached = pickMaskCache_[id];
    if (!cached || cached->revision != res.revision) {
      auto bank = std::make_shared<ScenePickSnapshot::MaskBank>();
      bank->revision = res.revision;
      if (const auto *spr = std::get_if<assets::Sprite>(&res.image)) {
        bank->frames.reserve(spr->frames.size());
        for (const auto &f : spr->frames)
          bank->frames.push_back({f.width, f.height, f.originX, f.originY, f.opaqueMask});
      }
      cached = std::move(bank);
    }
    const auto idx = std::uint16_t(pickSnapshot->maskBanks.size());
    pickSnapshot->maskBanks.push_back(cached);
    pickBankIndices.emplace_back(id, idx);
    return idx;
  };
  const std::uint16_t terrainPickBank = resolvePickBank(manifest_.terrain);
  auto &cellPickEntries = pickSnapshot->entries;
  cellPickEntries.reserve(visits.size() + source.entities.size());
  auto &creaturePickEntries = creaturePickEntriesScratch_;
  creaturePickEntries.clear();
  const bool fogEnabled = source.creatureCells ? source.creatureCells->fog
                                               : (source.artifactLightThreshold > -129);
  std::uint32_t waterFrameCached = 0;
  if (published && camera.specialLayer > 0 && catalog.records.size() > 1) {
    const auto &waterDef = catalog.records[1];
    waterFrameCached =
        std::uint32_t(waterDef[0x84]) | (std::uint32_t(waterDef[0x85]) << 8) |
        (std::uint32_t(waterDef[0x86]) << 16) | (std::uint32_t(waterDef[0x87]) << 24);
    if (waterFrameCached >= terrainSprite.frames.size()) waterFrameCached = 0;
  }
  const auto &waterArtFrame = terrainSprite.frames.at(waterFrameCached);
  const auto &waterWave = waterWaveTable();
  const auto highestTerrainFrame = std::uint32_t(terrain.frameCount() - 1);
  const auto terrainFrameCount = terrainSprite.frames.size();
  const auto *terrainFrames = terrainSprite.frames.data();
  auto baseAdmission = manifest_.admission;
  baseAdmission.view = camera.view;
  baseAdmission.player = source.terrainPlayer.value_or(baseAdmission.player);
  baseAdmission.cutLevel = camera.cutLevel;
  baseAdmission.mode = camera.mode;
  if (published)
    baseAdmission.forceVisible = published->forceVisible;
  std::array<reconstruction::TerrainDraw, 3> terrainDrawBuf{};
  for (std::size_t i = 0; i < visits.size(); ++i) {
    const auto &visit = visits[i];
    if (source.mixedCellOrder) activeBucket = std::uint32_t(i * phaseCount + terrainPhase);
    const auto &cell = map.cells[visit.cell];
    if (cell.definition >= decodedTerrainDefs_.size())
      throw std::out_of_range("Scene runtime TTD frame");
    const auto &definition = decodedTerrainDefs_[cell.definition];
    auto admission = baseAdmission;
    if (published) {
      // The recovered multiply keeps the low 32 bits before the signed clamp.
      const auto bits = (camera.specialLayer-visit.layer)*std::uint32_t(published->layerRamp);
      std::int32_t bias;
      std::memcpy(&bias,&bits,sizeof bias);
      admission.lightBias = std::max(0,bias);
    }
    const unsigned lightCol = visit.column < map.width ? visit.column : visit.column % map.width;
    const unsigned lightRow = visit.row < map.height ? visit.row : visit.row % map.height;
    const int shade = lightAt(lightCol, lightRow, visit.layer);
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
        return terrainFrames[frame < terrainFrameCount ? frame : 0].sourceOffset;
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
    if (hasArtifacts) {
      const auto artSlot = cellArtifactIndex_[visit.cell];
      if (artSlot != ~0u && shade>source.artifactLightThreshold &&
          (admission.mode!=1 || (tile.flags8&3u)<=admission.player ||
           reconstruction::terrainBelowConcealmentCut(tile,admission))) {
      activeBucket = std::uint32_t(i * phaseCount + artifactPhase);
      for (const auto* item : artifactBuckets[artSlot]) {
        const auto& resource=load(item->resource);
        const auto& sprite=std::get<assets::Sprite>(resource.image);
        const auto& frame=sprite.frames.at(item->frame);
        const int ax=narrow(std::int64_t(visit.anchorX)+item->offset.x);
        const int ay=narrow(std::int64_t(visit.anchorY)+item->offset.y-item->lift);
        int light=shade+(item->pointerHit?32:0);
        if (light!=-127) light=light/published->quantum*published->quantum;
        const bool belowWater = source.shadowClipLayer && visit.layer < *source.shadowClipLayer;
        const auto left = std::int64_t(ax) - frame.originX;
        const bool hClipped = !frame.empty() && (left < viewport.left || left + frame.width >= viewport.right);
        const bool isCreatureArt = item->resource.kind == assets::ResourceKind::creature;
        const bool isEffectArt = item->resource.kind == assets::ResourceKind::effect;
        const bool useBlueTerrain = belowWater && item->resource == manifest_.terrain &&
            usesBlueTerrainPalette(manifest_) && published && light <= 0 &&
            (light != -127 || hClipped);
        if (sprite.storage==assets::SpriteStorage::indexed8 && !frame.empty()) {
          const bool hasBluePalette =
              useBlueTerrain ||
              (isCreatureArt && (manifest_.creatureFullPaletteChain || manifest_.creatureBlueTint)) ||
              (isEffectArt && manifest_.blueTerrainPalette.has_value());
          if (manifest_.paletteModes.empty() ||
              (belowWater && (light != -127 || hClipped) && !hasBluePalette))
            throw std::invalid_argument("Unbound artifact palette");
        }
        std::vector<render::SceneDraw> passes;
        appendPrinterPasses(passes, item->resource, item->frame, ax, ay,
                            int(item->kind), light, belowWater ? 1u : 0u, viewport,
                            isCreatureArt, useBlueTerrain);
        // The original submits even offscreen anchors. Dropping one here
        // changes the order of equal-depth rows in the full queue.
        const auto plane=map.width*map.height;
        const auto key=reconstruction::spriteDepthKey(
            {int(item->cell%map.width)*32+16, int(item->cell%plane/map.width)*32+16,
             int(item->cell/plane)*16,narrow(std::int64_t(visit.priority)+2)},camera.view);
        SceneFrameEntry entry{passes.empty()?render::SceneDraw{item->resource,item->frame,ax,ay}:std::move(passes[0]),
                              key,int(item->kind),light,{},{},false,!passes.empty()};
        if (passes.size()>1) {
          entry.continuations.reserve(passes.size()-1);
          for (std::size_t p=1;p<passes.size();++p)
            entry.continuations.push_back(std::move(passes[p]));
        }
        add(std::move(entry),{});
      }
      activeBucket = std::uint32_t(i * phaseCount + terrainPhase);
      }
    }
    const auto terrainDrawCount = reconstruction::submitTerrainInto(
        definition, tile, admission, highestTerrainFrame, terrainDrawBuf);
    if (terrainDrawCount > 0) {
      const auto clampFrame = [&](std::uint32_t f) -> std::uint32_t {
        return f < terrainFrameCount ? f : 0u;
      };
      const std::uint32_t f0 = clampFrame(definition.body[admission.view]);
      const std::uint32_t f1 = definition.first[admission.view] ? clampFrame(definition.first[admission.view]) : ~0u;
      const std::uint32_t f2 = definition.second[admission.view] ? clampFrame(definition.second[admission.view]) : ~0u;
      cellPickEntries.push_back({
          ScenePickSnapshot::EntryKind::terrain, false, terrainPickBank,
          std::uint32_t(i), f0, f1, f2,
          visit.anchorX, visit.anchorY, terrainDrawBuf[0].key,
          visit.column, visit.row, visit.layer});
    }
    if (hasArtifacts) {
      const auto artSlot = cellArtifactIndex_[visit.cell];
      if (artSlot != ~0u && shade > source.artifactLightThreshold &&
          (admission.mode != 1 || (tile.flags8 & 3u) <= admission.player ||
           reconstruction::terrainBelowConcealmentCut(tile, admission))) {
        const auto plane = map.width * map.height;
        bool isFirst = true;
        for (const auto *item : artifactBuckets[artSlot]) {
          const int pax = narrow(std::int64_t(visit.anchorX) + item->offset.x);
          const int pay = narrow(std::int64_t(visit.anchorY) + item->offset.y);
          const auto akey = reconstruction::spriteDepthKey(
              {int(item->cell % map.width) * 32 + 16,
               int(item->cell % plane / map.width) * 32 + 16,
               int(item->cell / plane) * 16, narrow(std::int64_t(visit.priority) + 2)},
              camera.view);
          cellPickEntries.push_back({
              ScenePickSnapshot::EntryKind::artifact, isFirst, resolvePickBank(item->resource),
              std::uint32_t(i), item->frame, ~0u, ~0u,
              pax, pay, akey,
              item->slot, 0u, 0u});
          isFirst = false;
        }
      }
    }
    for (std::size_t td = 0; td < terrainDrawCount; ++td) {
      auto draw = terrainDrawBuf[td];
      if (published && (draw.kind==33 || draw.kind==31) && draw.shade!=-127)
        draw.shade = draw.shade/published->quantum*published->quantum;
      render::SceneDraw command{manifest_.terrain, draw.frame, draw.anchorX,
                                draw.anchorY};
      command.viewport = viewport;
      if (terrainIndexed && !terrainFrames[draw.frame].empty()) {
        // Kinds 31 and 33 use the black fast copy at -127. A horizontal retry
        // passes the layer palette selector to clippedCopy, even at -127.
        const auto &frame = terrainFrames[draw.frame];
        const auto left = std::int64_t(draw.anchorX) - frame.originX;
        const bool clipped = left < viewport.left || left + frame.width >= viewport.right;
        if (terrainUsesBlue && published && visit.layer < camera.specialLayer &&
            (draw.kind == 33 || draw.kind == 31) && draw.shade <= 0 &&
            (draw.shade != -127 || clipped))
          palettes_.applyBlueTerrainResolved(command, terrainPaletteResolved, draw.shade);
        else
          palettes_.applyResolved(command, terrainPaletteResolved,
                                  terrainDefaultOrdinal, draw.shade);
      }
      add({std::move(command), draw.key, draw.kind, draw.shade, {}, visit.cell,
           !draw.role && draw.kind == 33}, index);
    }
    // Ambient water nonWaterCount (SM10 -> 0x4ff1d0): counts every visited
    // cell on the water layer whose terrain definition lacks the water-block
    // bit (def+0xa8 & 0x20), independent of fog or concealment.
    if (camera.specialLayer > 0 && visit.layer == camera.specialLayer &&
        cell.definition < catalog.records.size() &&
        (catalog.records[cell.definition][0xa8] & 0x20u) == 0u) {
      ++pickSnapshot->nonWaterCount;
    }
    // Water-surface ripple submission (0x4f8e94..0x4f8f88): at level == waterLevel (> 0),
    // submit kind-6 PRT_WATER using Terrain.ttd record 1 body[0] (offset 0x1e8) for open water.
    if (published && camera.specialLayer > 0 && visit.layer == camera.specialLayer &&
        catalog.records.size() > 1 &&
        !reconstruction::terrainBelowConcealmentCut(tile, admission) &&
        (shade > -70 || !fogEnabled)) {
      const bool blocksWater = (catalog.records[cell.definition][0xa8] & 0x20u) != 0;
      if (!cell.definition || !blocksWater) {
        const auto left = std::int64_t(visit.anchorX) - waterArtFrame.originX;
        const auto top = std::int64_t(visit.anchorY) - waterArtFrame.originY;
        const bool rasterizeWater =
            !(left < viewport.left || left + waterArtFrame.width >= viewport.right);
        render::SceneDraw waterDraw{manifest_.terrain, waterFrameCached,
                                    visit.anchorX, visit.anchorY};
        if (rasterizeWater) {
          waterDraw.viewport = viewport;
          const auto skip = top < viewport.top ? std::uint32_t(viewport.top - top) : 0u;
          waterDraw.composite.mode = render::CompositeMode::displace;
          waterDraw.composite.retainOutsideDisplacement = true;
          waterDraw.composite.rowPeriod = 16;
          for (unsigned j = 0; j < 16; ++j)
            waterDraw.composite.rowOffsets[j] = waterWave[(j + source.tick + 1u - skip) & 15u];
        }
        // Submit even horizontally-clipped water tiles with rasterize=false so
        // sortSpriteQueue preserves exact equal-depth tie-breaking order.
        const auto key = reconstruction::spriteDepthKey(
            {int(visit.column) * 32 + 16, int(visit.row) * 32 + 16,
             int(visit.layer) * 16, narrow(std::int64_t(visit.priority) - 1)},
            camera.view);
        const int qShade = shade != -127 ? shade / published->quantum * published->quantum : shade;
        add(SceneFrameEntry{std::move(waterDraw), key, 6, qShade, {}, {}, false,
                            rasterizeWater},
            {});
      }
    }
    plan.owners[index].flags8 = tile.flags8;
    plan.owners[index].flags10 = tile.flags10;
  }
  // Initialize shared R250 particle RNG before creature traversal so Levitate
  // jitter advances it in traversal order prior to sorted kind-8 particles.
  std::optional<reconstruction::Kind8Random> particleRandom;
  if (source.particles) {
    const auto& flies=source.particles->flies;
    if (!source.terrainPlayer || flies.randomFirst>=flies.randomWords.size() ||
        flies.randomSecond>=flies.randomWords.size())
      throw std::invalid_argument("Incomplete World particle projection source");
    particleRandom.emplace(0);
    particleRandom->first=flies.randomFirst;
    particleRandom->second=flies.randomSecond;
    particleRandom->words=flies.randomWords;
  }
  const auto spriteBounds=[&](const assets::ResourceId& id,std::uint32_t frameIdx)
      -> std::optional<SceneSpriteBounds> {
    const auto& res=resources_.resident(id);
    const auto* spr=std::get_if<assets::Sprite>(&res.image);
    if (!spr || frameIdx>=spr->frames.size()) return std::nullopt;
    const auto& f=spr->frames[frameIdx];
    return SceneSpriteBounds{int(f.width),int(f.height),int(f.originX),int(f.originY)};
  };
  std::vector<SceneVerticalBarDraw> verticalBars;
  for (const auto& row:planCreatureCellDraws(source,map,catalog,visits,camera,&state.visualHistory,&verticalBars,
                                             particleRandom?&*particleRandom:nullptr,spriteBounds)) {
    if (source.mixedCellOrder) activeBucket = std::uint32_t(row.visit * phaseCount + creaturePhase);
    const auto& entity=source.entities[row.entity];
    const auto& layer=entity.layers.front();
    const auto& resourceId=row.overlayResource?*row.overlayResource
        :(row.ownerIconFrame?source.creatureCells->ownerIcons->resource.value()
        :layer.animation.resource);
    const auto frame=row.ownerIconFrame.value_or(row.bodyFrameOverride.value_or(*layer.animation.fixedFrame));
    const auto& resource=load(resourceId);
    if (frame>=resource.frameCount())
      throw std::out_of_range("Scene creature cell draw frame");
    const auto& art = std::get<assets::Sprite>(resource.image).frames.at(frame);
    const int padX = int(source.clipPadX);
    const auto baseY = std::int64_t(row.y) + art.height - art.originY;
    int drawY = row.y;
    render::Rect pass1Clip = viewport;
    std::optional<int> splitY;
    if (row.rasterClipOffset) {
      splitY = int(baseY + *row.rasterClipOffset);
      if (*splitY > viewport.top && *splitY < viewport.bottom)
        pass1Clip = {viewport.left + padX, viewport.top,
                     viewport.right + 2 * padX, std::max(0, *splitY)};
    }
    if (row.waterSinkDelta != -30000) {
      drawY = narrow(std::int64_t(row.y) - row.waterSinkDelta + art.height);
      if (baseY > viewport.top && baseY < viewport.bottom)
        pass1Clip = {viewport.left + padX, viewport.top,
                     viewport.right + 2 * padX, int(baseY)};
    }
    const bool isCreatureArt = !row.ownerIconFrame && !row.overlayResource;
    std::vector<render::SceneDraw> passes;
    if (const auto clipped1 = clampClip(pass1Clip)) {
      appendPrinterPasses(passes, resourceId, frame, row.x, drawY,
                          row.kind, row.shade, row.paletteIndex, *clipped1,
                          isCreatureArt, false);
    }
    const bool hasPass2 = row.allowTwoPass && splitY &&
        *splitY < viewport.bottom &&
        row.kind != 1 && row.kind != 6 && row.kind != 7 &&
        row.kind != 8 && row.kind != 9;
    if (hasPass2) {
      const render::Rect pass2Raw{viewport.left, std::max(0, *splitY),
                                  viewport.right + 2 * padX, viewport.bottom};
      if (const auto clipped2 = clampClip(pass2Raw)) {
        const bool underwaterBlue = (row.kind == 0 || row.kind == 2 ||
            (row.kind >= 3 && row.kind <= 5) || row.kind == 31) && row.shade != -127;
        const unsigned pass2Pal = underwaterBlue ? 1u : row.paletteIndex;
        appendPrinterPasses(passes, resourceId, frame, row.x, drawY,
                            row.kind, row.shade, pass2Pal, *clipped2,
                            isCreatureArt, false);
      }
    }
    render::SceneDraw primary = passes.empty()
        ? render::SceneDraw{resourceId, frame, row.x, drawY}
        : std::move(passes[0]);
    if (passes.empty()) primary.viewport = viewport;
    SceneFrameEntry entry{std::move(primary), row.depth, row.kind, row.shade,
                          entity.identity, {}, false, !passes.empty()};
    if (row.isBody) {
      creaturePickEntries.push_back({
          ScenePickSnapshot::EntryKind::creature,
          entity.creatureDraw ? entity.creatureDraw->aliveOrRaiseDead : (entity.health > 0),
          resolvePickBank(resourceId), std::uint32_t(row.visit),
          std::uint32_t(frame), ~0u, ~0u,
          row.x, row.preJitterY, row.depth,
          entity.identity.slot, entity.identity.generation, std::uint32_t(entity.owner)});
    }
    if (passes.size() > 1) {
      entry.continuations.reserve(passes.size() - 1);
      for (std::size_t p = 1; p < passes.size(); ++p)
        entry.continuations.push_back(std::move(passes[p]));
    }
    add(std::move(entry), {});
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
    auto depth = bodyPlacement ? bodyPlacement->depthFine : game::Point{x, y, entity.fine.z};
    if (bodyPlacement) {
      if (camera.view != 0 || entity.identity.family != game::Family::creature)
        throw std::invalid_argument("View-zero body placement requires a creature");
      const auto cell = projection.project(entity.cell.x * 32, entity.cell.y * 32,
                                           entity.fine.z);
      anchorX = narrow(std::int64_t(cell[0]) + bodyPlacement->fromCell.x);
      anchorY = narrow(std::int64_t(cell[1]) + bodyPlacement->fromCell.y);
    } else if (entity.creatureDepth) {
      if (entity.identity.family != game::Family::creature)
        throw std::invalid_argument("Creature depth placement requires a creature");
      // TerrainViewProjection::project(fine.x + 16, fine.y + 16, fine.z) equals
      // (visit.anchorX + projDelta.x, visit.anchorY + 16*cell.z - fine.z + projDelta.y + 16)
      // across all 4 camera views. Subtract 16px vertically to match PE32 0x004f8960
      // (creature_cell_draw.cpp) so creature feet stand squarely in their own tile diamond.
      anchorY = narrow(std::int64_t(anchorY) - 16);
      auto nearestCell = [](int cell, int next, int extent) -> int {
        if (extent > 0) {
          if (next - cell > extent / 2)
            return next - extent;
          if (cell - next > extent / 2)
            return next + extent;
        }
        return next;
      };
      game::Point depthCell = entity.cell;
      if (entity.creatureDepth->routeCell) {
        const auto &route = *entity.creatureDepth->routeCell;
        const int hx = nearestCell(depthCell.x, route.x, int(map.width));
        const int hy = nearestCell(depthCell.y, route.y, int(map.height));
        depthCell = {
            (camera.view == 1u || camera.view == 2u) ? std::min(depthCell.x, hx)
                                                     : std::max(depthCell.x, hx),
            camera.view < 2u ? std::max(depthCell.y, hy) : std::min(depthCell.y, hy),
            std::max(depthCell.z, route.z)};
      }
      if (entity.width == 2u) {
        if (camera.view == 0u || camera.view == 3u)
          ++depthCell.x;
        if (camera.view < 2u)
          ++depthCell.y;
      }
      int depthX = narrow(std::int64_t(depthCell.x) * 32 + 16);
      int depthY = narrow(std::int64_t(depthCell.y) * 32 + 16);
      const int depthZ = std::max(narrow(std::int64_t(depthCell.z) * 16),
                                  entity.creatureDepth->minFineZ);
      if (entity.type == 17u && entity.creatureDepth->facing < 8u) {
        const unsigned relFacing = (entity.creatureDepth->facing - camera.view * 2u) & 7u;
        if (relFacing == 0u || relFacing == 6u) {
          if (camera.view == 0u || camera.view == 3u)
            depthX += 30;
          else if (camera.view == 1u)
            depthY += 30;
          else
            depthX -= 30;
        } else if (relFacing == 7u) {
          switch (camera.view) {
          case 0u: depthX += 32; depthY += 30; break;
          case 1u: depthY += 32; depthX -= 30; break;
          case 2u: depthY -= 32; depthX -= 30; break;
          case 3u: depthX += 32; depthY -= 30; break;
          }
        }
      }
      depth = {depthX, depthY, depthZ};
    }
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
            (stagedAnimation ? stagedAnimation->value : animations_)
                .snapshot({entity.identity.token(), layer.channel});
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
      const auto shade = layer.lit ? lightAt(unsigned(entity.cell.x),
                                           unsigned(entity.cell.y),
                                           unsigned(entity.cell.z)) : 0;
      const auto key = reconstruction::spriteDepthKey(
          {depth.x, depth.y, depth.z,
           narrow(std::int64_t(layer.priority) + visitPriority)}, camera.view);
      const int drawX = narrow(std::int64_t(anchorX) + offset.x);
      const int drawY = narrow(std::int64_t(anchorY) + offset.y);
      if (entity.effectDraw) {
        const auto *effSprite = std::get_if<assets::Sprite>(&resource.image);
        const bool effClipped = effSprite && !effSprite->frames.at(frame).empty() &&
            (std::int64_t(drawX) - effSprite->frames.at(frame).originX < viewport.left ||
             std::int64_t(drawX) - effSprite->frames.at(frame).originX +
                 effSprite->frames.at(frame).width >= viewport.right);
        const bool belowWater = source.shadowClipLayer &&
            unsigned(entity.cell.z) < *source.shadowClipLayer;
        const bool useBlueTerrain = resourceId == manifest_.terrain &&
            usesBlueTerrainPalette(manifest_) && published &&
            unsigned(entity.cell.z) < camera.specialLayer && shade <= 0 &&
            (shade != -127 || effClipped);
        const bool isCreatureArt = resourceId.kind == assets::ResourceKind::creature;
        std::vector<render::SceneDraw> passes;
        appendPrinterPasses(passes, resourceId, frame, drawX, drawY,
                            layer.kind, shade, belowWater ? 1u : 0u, viewport,
                            isCreatureArt, useBlueTerrain);
        SceneFrameEntry entry{passes.empty() ? render::SceneDraw{resourceId, frame, drawX, drawY}
                                             : std::move(passes[0]),
                              key, layer.kind, shade, entity.identity, {}, false, !passes.empty()};
        if (passes.size() > 1) {
          entry.continuations.reserve(passes.size() - 1);
          for (std::size_t p = 1; p < passes.size(); ++p)
            entry.continuations.push_back(std::move(passes[p]));
        }
        add(std::move(entry), {});
      } else {
        const auto *sprite = std::get_if<assets::Sprite>(&resource.image);
        const bool indexed = sprite && sprite->storage == assets::SpriteStorage::indexed8 &&
                             frame < sprite->frames.size() && !sprite->frames[frame].empty();
        const bool hasCustomFx = layer.colorLut != render::ColorLutEffect::normal ||
                                 layer.printFxStep.has_value();

        auto resolveStatusPalette = [&](render::ColorLutEffect lut, bool blueFx,
                                        std::int32_t lightAdjuster) -> render::SharedColourTable {
          const std::uint32_t palIdx =
              sprite->frames[frame].paletteIndex.value_or(0u);
          const StatusLutKey cacheKey{resourceId, resource.revision, palIdx,
                                      static_cast<std::uint8_t>(lut), blueFx, lightAdjuster};
          if (const auto it = statusLutCache_.find(cacheKey); it != statusLutCache_.end())
            return it->second;
          if (statusLutCache_.size() >= 256u)
            statusLutCache_.clear();

          std::array<std::uint16_t, 256> lut565{};
          if (palIdx < sprite->palettes.size()) {
            const auto &srcPal = sprite->palettes[palIdx];
            for (std::size_t idx = 0; idx < 256u; ++idx) {
              render::Rgb8 c{srcPal[idx].red, srcPal[idx].green, srcPal[idx].blue};
              const std::uint32_t seed = static_cast<std::uint32_t>(idx * 2654435761u);
              if (lut != render::ColorLutEffect::normal)
                c = render::transformColorLut(c, lut, source.colorLutConfig, seed);
              if (blueFx)
                c = render::transformColorLut(c, render::ColorLutEffect::blue,
                                              source.colorLutConfig, seed);
              if (lightAdjuster != 0) {
                const int boost = lightAdjuster * 2;
                c.r = static_cast<std::uint8_t>(std::clamp(int(c.r) + boost, 0, 255));
                c.g = static_cast<std::uint8_t>(std::clamp(int(c.g) + boost, 0, 255));
                c.b = static_cast<std::uint8_t>(std::clamp(int(c.b) + boost, 0, 255));
              }
              lut565[idx] = render::packRgb565(c);
            }
          }
          auto shared = render::SharedColourTable::immutable(lut565);
          statusLutCache_.emplace(cacheKey, shared);
          return shared;
        };

        auto applyLayerPalette = [&](render::SceneDraw &d, render::ColorLutEffect lut,
                                     bool blueFx, std::int32_t lightAdjuster) {
          if (!indexed)
            return;
          if (lut != render::ColorLutEffect::normal || blueFx || lightAdjuster != 0) {
            d.colours = resolveStatusPalette(lut, blueFx, lightAdjuster);
          } else if (!manifest_.paletteModes.empty()) {
            palettes_.apply(d, defaultPaletteOrdinal(), shade);
          }
        };

        render::SceneDraw draw{resourceId, frame, drawX, drawY};
        draw.viewport = viewport;
        draw.composite = layer.composite;

        std::vector<render::SceneDraw> fxPasses;
        if (hasCustomFx && layer.printFxStep.has_value()) {
          const auto &step = *layer.printFxStep;
          const bool blueFx = step.colorFx == assets::PrintFxColorMode::blue;
          const std::array<assets::SpritePrintType, 3> passTypes{
              step.pass1, step.pass2, step.pass3};
          for (const auto pt : passTypes) {
            if (pt == assets::SpritePrintType::none || pt == assets::SpritePrintType::shadow)
              continue;
            render::SceneDraw pass{resourceId, frame, drawX, drawY};
            pass.viewport = viewport;
            pass.clip = true;
            switch (pt) {
            case assets::SpritePrintType::normal:
              pass.composite.mode = render::CompositeMode::copy;
              applyLayerPalette(pass, layer.colorLut, blueFx, step.lightAdjuster);
              fxPasses.push_back(std::move(pass));
              break;
            case assets::SpritePrintType::trans25:
              pass.composite.mode = render::CompositeMode::quarterSource;
              applyLayerPalette(pass, layer.colorLut, blueFx, step.lightAdjuster);
              fxPasses.push_back(std::move(pass));
              break;
            case assets::SpritePrintType::trans50:
              pass.composite.mode = render::CompositeMode::half;
              applyLayerPalette(pass, layer.colorLut, blueFx, step.lightAdjuster);
              fxPasses.push_back(std::move(pass));
              break;
            case assets::SpritePrintType::trans75:
              pass.composite.mode = render::CompositeMode::quarterDestination;
              applyLayerPalette(pass, layer.colorLut, blueFx, step.lightAdjuster);
              fxPasses.push_back(std::move(pass));
              break;
            case assets::SpritePrintType::inc:
              pass.composite.mode = render::CompositeMode::additive;
              applyLayerPalette(pass, layer.colorLut, blueFx, step.lightAdjuster);
              fxPasses.push_back(std::move(pass));
              break;
            case assets::SpritePrintType::outlineGold:
            case assets::SpritePrintType::outlineBlue:
            case assets::SpritePrintType::outlinePink: {
              if (!indexed)
                break;
              const auto &art = sprite->frames[frame];
              const auto left = std::int64_t(drawX) - art.originX;
              if (art.opaqueRuns.empty() || left < viewport.left ||
                  left + art.width > viewport.right) {
                break;
              }
              std::array<std::uint32_t, 3> rgb{244u, 198u, 13u};
              if (pt == assets::SpritePrintType::outlineBlue)
                rgb = {10u, 10u, 255u};
              else if (pt == assets::SpritePrintType::outlinePink)
                rgb = {214u, 95u, 172u};
              const auto word =
                  render::tintColour565(rgb[0], rgb[1], rgb[2], std::clamp(shade, -127, 127));
              pass.composite.mode = render::CompositeMode::tintOutline;
              pass.colours.emplace().fill(word);
              fxPasses.push_back(std::move(pass));
              break;
            }
            case assets::SpritePrintType::shimmer2:
            case assets::SpritePrintType::shimmer3:
            case assets::SpritePrintType::shimmer6:
            case assets::SpritePrintType::shimmer8: {
              // Authentic PE32 PRT_SHIMMER_1..8 (kind 15..22, 0x58072d..0x58076a):
              // displace already-drawn destination pixels in-place inside the
              // sprite silhouette rather than re-blitting a second opaque copy
              // of the creature via placeSource.
              if (!sprite || frame >= sprite->frames.size() || sprite->frames[frame].empty())
                break;
              const auto &art = sprite->frames[frame];
              const auto left = std::int64_t(drawX) - art.originX;
              const unsigned amplitude =
                  pt == assets::SpritePrintType::shimmer2   ? 2u
                  : pt == assets::SpritePrintType::shimmer3 ? 3u
                  : pt == assets::SpritePrintType::shimmer6 ? 6u
                                                            : 8u;
              auto &composite = pass.composite;
              composite.mode = render::CompositeMode::displace;
              composite.retainOutsideDisplacement = true;
              pass.wholeOpaqueRunClipping = true;
              if (left < viewport.left || left + art.width > viewport.right) {
                composite.rowPeriod = 16;
                for (unsigned j = 0; j < 16; ++j)
                  composite.rowOffsets[j] = std::abs(8 - int((source.tick + j) & 15u));
              } else {
                static const auto table = reconstruction::startupWaveTableForPrecision<double>();
                composite.rowPeriod = 2 * amplitude;
                composite.rowOffsets =
                    reconstruction::startupWaveOffsets(table, amplitude, source.tick);
              }
              fxPasses.push_back(std::move(pass));
              break;
            }
            case assets::SpritePrintType::water: {
              if (!sprite || frame >= sprite->frames.size() || sprite->frames[frame].empty())
                break;
              const auto &art = sprite->frames[frame];
              const auto left = std::int64_t(drawX) - art.originX;
              const auto top = std::int64_t(drawY) - art.originY;
              if (left < viewport.left || left + art.width >= viewport.right)
                break;
              const auto skip = top < viewport.top ? std::uint32_t(viewport.top - top) : 0u;
              const auto &wt = waterWaveTable();
              pass.composite.mode = render::CompositeMode::displace;
              pass.composite.retainOutsideDisplacement = true;
              pass.composite.rowPeriod = 16;
              for (unsigned j = 0; j < 16; ++j)
                pass.composite.rowOffsets[j] = wt[(j + source.tick + 1u - skip) & 15u];
              fxPasses.push_back(std::move(pass));
              break;
            }
            case assets::SpritePrintType::none:
            case assets::SpritePrintType::shadow:
              break;
            }
          }
        }

        if (!fxPasses.empty()) {
          SceneFrameEntry entry{std::move(fxPasses[0]), key, layer.kind, shade, entity.identity, {}};
          for (std::size_t p = 1; p < fxPasses.size(); ++p)
            entry.continuations.push_back(std::move(fxPasses[p]));
          add(std::move(entry), {});
        } else {
          applyLayerPalette(draw, layer.colorLut, false, 0);
          SceneFrameEntry entry{draw, key, layer.kind, shade, entity.identity, {}};
          if (entity.projectEffectFromCell && layer.kind == 2) {
            std::vector<render::SceneDraw> passes;
            appendPrinterPasses(passes, resourceId, frame, drawX, drawY,
                                2, shade, 0u, viewport, false, false);
            if (!passes.empty()) {
              entry.draw = std::move(passes[0]);
              for (std::size_t p = 1; p < passes.size(); ++p)
                entry.continuations.push_back(std::move(passes[p]));
            }
          }
          add(std::move(entry), {});
        }
        if (layer.emitGroundShadow && entity.health > 0) {
          if (const auto *sprite = std::get_if<assets::Sprite>(&resource.image);
              sprite && frame < sprite->frames.size() && !sprite->frames[frame].empty()) {
            const auto &f = sprite->frames[frame];
            const int shadowX = drawX;
            const int shadowY = narrow(std::int64_t(drawY) + layer.shadowOffsetY);
            const std::int64_t sLeft = std::int64_t(shadowX) - f.originX;
            const std::int64_t sTop =
                std::int64_t(shadowY) - f.originY + std::int64_t(f.height) / 2;
            const std::int64_t sShift = std::int64_t(f.height) / 2;
            const std::int64_t sRows = (std::int64_t(f.height) + 1) / 2;
            if (sLeft >= viewport.left && sLeft + f.width + sShift <= viewport.right &&
                sTop >= viewport.top && sTop + sRows <= viewport.bottom &&
                sLeft >= 0 && sTop >= 0 &&
                sLeft + f.width + sShift <= canvasExtent_[0] &&
                sTop + sRows <= canvasExtent_[1]) {
              render::SceneDraw shadowDraw{resourceId, frame, shadowX, shadowY};
              shadowDraw.viewport = viewport;
              shadowDraw.clip = true;
              shadowDraw.composite.mode = render::CompositeMode::projectedShadow;
              const int groundDepthZ = std::max(0, depth.z - layer.shadowOffsetY);
              const auto shadowKey = reconstruction::spriteDepthKey(
                  {depth.x, depth.y, groundDepthZ,
                   narrow(std::int64_t(3) + visitPriority)},
                  camera.view);
              add(SceneFrameEntry{std::move(shadowDraw), shadowKey, 1, shade,
                                  std::nullopt, {}},
                  {});
            }
          }
        }
        if (entity.identity.family == game::Family::creature && !layer.attachment) {
          creaturePickEntries.push_back({
              ScenePickSnapshot::EntryKind::creature, entity.health > 0,
              resolvePickBank(resourceId), ~0u,
              std::uint32_t(frame), ~0u, ~0u,
              drawX, drawY, key,
              entity.identity.slot, entity.identity.generation, std::uint32_t(entity.owner)});
        }
      }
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
    if (!effectsByCell.empty()) {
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
    }
    auto &mixed = mixedScratch_;
    mixed.resize(mixedBuckets.size() + queue.size());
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
  if (source.particles) {
    const auto& particles=*source.particles;
    const auto& flies=particles.flies;
    const auto rows=planParticleCellDraws(particles,map,camera,*source.terrainPlayer);
    const auto& region=particles.clip;
    const render::Rect particleClip{region.left,region.top,region.right,region.bottom};
    for (const auto& row:rows) {
      const auto& particle=particles.objects[row.slot];
      if (particle.raster==SceneParticleRaster::unsupported)
        throw std::invalid_argument("Admitted World particle has unsupported raster state");
      const bool fly=particle.raster==SceneParticleRaster::fly && particle.ownerVisible;
      const bool cure=particle.raster==SceneParticleRaster::cure && particle.ownerVisible;
      const bool subvert=particle.raster==SceneParticleRaster::subvert && particle.ownerVisible;
      const bool fadingGib=particle.raster==SceneParticleRaster::fadingGib;
      std::optional<render::CompositeMode> colour;
      switch (particle.raster) {
        case SceneParticleRaster::colourCopy: colour=render::CompositeMode::copy; break;
        case SceneParticleRaster::quarterDestination: colour=render::CompositeMode::quarterDestination; break;
        case SceneParticleRaster::half: colour=render::CompositeMode::half; break;
        case SceneParticleRaster::quarterSource: colour=render::CompositeMode::quarterSource; break;
        case SceneParticleRaster::extendedColour:
          switch (particle.extendedMode) {
            case 0: colour=render::CompositeMode::copy; break;
            case 1: colour=render::CompositeMode::quarterDestination; break;
            case 2: colour=render::CompositeMode::half; break;
            case 3: colour=render::CompositeMode::quarterSource; break;
            default: throw std::invalid_argument("Unsupported extended colour particle mode");
          }
          break;
        default: break;
      }
      const bool additive=particle.raster==SceneParticleRaster::additive ||
          particle.raster==SceneParticleRaster::extendedAdditive;
      const bool extRect=particle.raster==SceneParticleRaster::extendedColour ||
          particle.raster==SceneParticleRaster::extendedAdditive;
      const int maxExtent=extRect?64:2;
      if ((colour || additive) &&
          (particle.width<1 || particle.width>maxExtent || particle.height<1 || particle.height>maxExtent))
        throw std::invalid_argument("World particle rectangle extent");
      render::SceneDraw draw{};
      SceneParticleRngKind rngKind=SceneParticleRngKind::none;
      if (fly) {
        if (!flies.resource || !flies.frames)
          throw std::invalid_argument("Visible World fly lacks a bound sprite bank");
        draw.resource=*flies.resource;
        rngKind=SceneParticleRngKind::fly;
      } else if (cure) {
        if (!particles.cure.resource || !particles.cure.frames)
          throw std::invalid_argument("Visible World cure particle lacks a bound sprite bank");
        draw.resource=*particles.cure.resource;
        rngKind=SceneParticleRngKind::cure;
      } else if (subvert) {
        if (!particles.subvert.resource || !particles.subvert.frames)
          throw std::invalid_argument("Visible World subvert particle lacks a bound sprite bank");
        draw.resource=*particles.subvert.resource;
        rngKind=SceneParticleRngKind::subvert;
      } else if (fadingGib) {
        if (!particle.gib || !particle.gib->resource)
          throw std::invalid_argument("Visible World fading gib lacks a bound sprite bank");
        const auto& gib=*particle.gib;
        const auto& gibRes=load(*gib.resource);
        if (gib.frame>=gibRes.frameCount())
          throw std::out_of_range("World fading gib frame");
        draw.resource=*gib.resource;
        draw.frame=gib.frame;
        draw.composite.mode=gib.phase>75u?render::CompositeMode::copy:
            gib.phase>50u?render::CompositeMode::quarterDestination:
            gib.phase>25u?render::CompositeMode::half:render::CompositeMode::quarterSource;
        if (const auto* sprite=std::get_if<assets::Sprite>(&gibRes.image);
            sprite && sprite->storage==assets::SpriteStorage::indexed8 &&
            !sprite->frames.at(gib.frame).empty() && !manifest_.paletteModes.empty())
          palettes_.apply(draw,defaultPaletteOrdinal(),gib.shade);
      }
      if (colour) {
        draw.composite.mode=*colour;
        if (particle.raster==SceneParticleRaster::extendedColour) {
          const auto count=std::size_t(particle.width)*particle.height;
          if (particle.extendedPixels.size()<count)
            throw std::invalid_argument("Extended colour particle pixel count");
          std::vector<std::uint32_t> pixels(count);
          for (std::size_t k=0;k<count;++k) pixels[k]=particle.extendedPixels[k];
          draw.colourRectangle=render::ColourRectangle{{particle.width,particle.height,std::move(pixels)}};
        } else {
          const auto begin=particle.rasterWords.begin();
          draw.colourRectangle=render::ColourRectangle{{particle.width,particle.height,
              {begin,begin+particle.width*particle.height}}};
        }
      }
      if (additive)
        draw.additive=render::AdditiveRectangle{particle.width,particle.height,
            {particle.rasterWords[0],particle.rasterWords[1],particle.rasterWords[2]}};
      draw.anchorX=row.x;
      draw.anchorY=row.y;
      draw.viewport=particleClip;
      const bool rasterize=fly || cure || subvert || fadingGib || colour || additive;
      SceneFrameEntry entry{draw,row.depth,8,0,{},{},false,rasterize,row.slot,rngKind};
      add(std::move(entry),{});
    }
  }
  if (source.trails && !source.trails->segments.empty()) {
    const auto& trails=*source.trails;
    if (!trails.resource || !trails.frames)
      throw std::invalid_argument("World trails lack a bound Lines.spr resource");
    const auto& trailRes=load(*trails.resource);
    const auto* trailSprite=std::get_if<assets::Sprite>(&trailRes.image);
    if (!trailSprite || trailSprite->frames.size()!=trails.frames)
      throw std::invalid_argument("World trail sprite bank mismatch");
    const reconstruction::ParticleCamera pose{
        camera.view,int(map.width),int(map.height),camera.column,camera.row,camera.f41,
        camera.f45,camera.f49,camera.f4d,camera.f11,camera.f15,camera.f51,camera.f55,
        int(camera.diagonal)};
    const std::int32_t worldW=int(map.width)*32, worldH=int(map.height)*32;
    const auto trailClip=source.particles
        ? render::Rect{source.particles->clip.left,source.particles->clip.top,
                       source.particles->clip.right,source.particles->clip.bottom}
        : viewport;
    std::size_t queuedSubsegments=0;
    const auto floorShift=[](std::int32_t v,unsigned bits) -> std::int32_t {
      const std::int32_t d=1<<bits;
      return v>=0 ? (v>>bits) : -(((-v)+d-1)>>bits);
    };
    for (const auto& seg:trails.segments) {
      if (queuedSubsegments>=1024u) break;
      if (seg.frame>=trailSprite->frames.size())
        throw std::out_of_range("World trail frame out of range");
      std::int32_t x0=seg.start.x, y0=seg.start.y, z0=seg.start.z;
      std::int32_t x1=seg.end.x, y1=seg.end.y, z1=seg.end.z;
      const std::int32_t dx=x0-x1, dy=y0-y1;
      if (std::abs(dx)>std::abs(dx+worldW)) x1-=worldW;
      if (std::abs(dx)>std::abs(dx-worldW)) x1+=worldW;
      if (std::abs(dy)>std::abs(dy+worldH)) y1-=worldH;
      if (std::abs(dy)>std::abs(dy-worldH)) y1+=worldH;
      std::int32_t cx0=x0, cy0=y0, cz0=z0;
      std::int32_t cx1=x1, cy1=y1, cz1=z1;
      for (int step=0;step<256 && queuedSubsegments<1024u;++step) {
        const std::int32_t cellX=floorShift(cx0,5);
        const std::int32_t cellY=floorShift(cy0,5);
        const std::int32_t cellZ=floorShift(cz0,4);
        const std::int32_t bx=cellX*32, by=cellY*32, bz=cellZ*16;
        if (!clipTrail3D(cx0,cy0,cz0,cx1,cy1,cz1,
                         bx-1,bx+32,by-1,by+32,bz-1,bz+16))
          break;
        auto wrapCoord=[](std::int32_t v,std::int32_t period) {
          if (v<0) return v+period;
          if (v>=period) return v-period;
          return v;
        };
        reconstruction::ParticleObject p0{}, p1{};
        p0.put(4,wrapCoord(cx0,worldW));
        p0.put(8,wrapCoord(cy0,worldH));
        p0.put(12,cz0);
        p1.put(4,wrapCoord(cx1,worldW));
        p1.put(8,wrapCoord(cy1,worldH));
        p1.put(12,cz1);
        auto s0=reconstruction::projectOriginalParticle(pose,p0);
        auto s1=reconstruction::projectOriginalParticle(pose,p1);
        if (std::abs(s1[0]-s0[0])<=64 && std::abs(s1[1]-s0[1])<=48) {
          std::int32_t sx0=s0[0], sy0=s0[1], sx1=s1[0], sy1=s1[1];
          if (clipTrail2D(sx0,sy0,sx1,sy1,
                          trailClip.left,trailClip.top,trailClip.right,trailClip.bottom)) {
            ++queuedSubsegments;
            const auto wrappedCellX=((cellX%int(map.width))+int(map.width))%int(map.width);
            const auto wrappedCellY=((cellY%int(map.height))+int(map.height))%int(map.height);
            const auto priority=reconstruction::particlePublicationPriority(pose,wrappedCellX,wrappedCellY);
            const auto depth=reconstruction::spriteDepthKey({bx+16,by+16,bz+1,priority},camera.view);
            render::SceneDraw placeholder{*trails.resource,seg.frame,0,0};
            placeholder.viewport=trailClip;
            SceneFrameEntry entry{placeholder,depth,9,seg.shade,{},{},false,true,{},
                                  SceneParticleRngKind::none,
                                  SceneTrailEntry{sx0,sy0,sx1,sy1,seg.frame,seg.shade,seg.palette,*trails.resource}};
            add(std::move(entry),{});
          }
        }
        if (cx1==x1 && cy1==y1 && cz1==z1) break;
        cx0=cx1; cy0=cy1; cz0=cz1;
        cx1=x1; cy1=y1; cz1=z1;
      }
    }
  }
  if (source.mixedCellOrder && source.capturePresortRows) {
    plan.presortRows.reserve(queue.size());
    for (const auto& item : queue)
      plan.presortRows.push_back(entries[item.payload].queueRow());
  }
  reconstruction::sortSpriteQueue(queue);
  auto &visibility = visibilityScratch_;
  visibility.clear();
  visibility.reserve(queue.size());
  // Cache decoded visibility shapes per (ResourceId, revision) and keep a
  // single-slot hot pointer for consecutive draws of the same resource.
  const assets::ResourceId* lastVisId = nullptr;
  const assets::VisualResource* lastVisRes = nullptr;
  const VisibilityBank* lastVisBank = nullptr;
  const auto resolveVisBank = [&](const assets::ResourceId &id) -> std::pair<const assets::VisualResource*, const VisibilityBank*> {
    if (lastVisId && *lastVisId == id) return {lastVisRes, lastVisBank};
    const auto &resource = resources_.resident(id);
    auto [it, inserted] = visibilityCache_.try_emplace(id);
    auto &bank = it->second;
    if (inserted || bank.revision != resource.revision) {
      bank.revision = resource.revision;
      bank.shapes.clear();
      bank.identities.clear();
      if (const auto *sprite = std::get_if<assets::Sprite>(&resource.image)) {
        bank.shapes.reserve(sprite->frames.size());
        bank.identities.reserve(sprite->frames.size());
        for (const auto &frame : sprite->frames) {
          bank.shapes.push_back(reconstruction::decodeSpriteVisibility(
              frame.auxiliaryData[0], frame.auxiliaryData[1], frame.originX,
              frame.originY));
          bank.identities.push_back(frame.sourceOffset);
        }
      }
    }
    lastVisId = &it->first;
    lastVisRes = &resource;
    lastVisBank = &bank;
    return {lastVisRes, lastVisBank};
  };
  for (const auto &item : queue) {
    auto &entry = entries[item.payload];
    const reconstruction::SpriteVisibilityShape *shapePtr = nullptr;
    std::uint32_t identity = 0;
    if (entry.rasterize && !entry.trail && !entry.draw.colourRectangle && !entry.draw.additive) {
      if (entry.particleRng != SceneParticleRngKind::none) {
        const auto &resource = resources_.resident(entry.draw.resource);
        // The original chooses fly/cure/subvert frames in the draw method, not
        // while appending the row. Advance the copied RNG in candidate sort order.
        const auto frames = entry.particleRng == SceneParticleRngKind::fly
            ? source.particles->flies.frames
            : entry.particleRng == SceneParticleRngKind::cure
                ? source.particles->cure.frames
                : source.particles->subvert.frames;
        if (frames != resource.frameCount())
          throw std::invalid_argument("Bound World particle sprite frame count changed");
        bool skip = false;
        if (entry.particleRng == SceneParticleRngKind::cure ||
            entry.particleRng == SceneParticleRngKind::subvert) {
          skip = ((particleRandom->next() & 0x7fffffffu) % 100u) <= 50u;
        }
        if (skip) {
          entry.rasterize = false;
        } else {
          entry.draw.frame = (particleRandom->next() & 0x7fffffffu) % frames;
          if (const auto* sprite = std::get_if<assets::Sprite>(&resource.image);
              sprite && sprite->storage == assets::SpriteStorage::indexed8 &&
              !sprite->frames.at(entry.draw.frame).empty() && !manifest_.paletteModes.empty())
            palettes_.apply(entry.draw, defaultPaletteOrdinal(), 0);
        }
      } else if (!entry.particleSlot) {
        const auto [resPtr, bankPtr] = resolveVisBank(entry.draw.resource);
        if (!bankPtr->shapes.empty()) {
          const auto &optShape = bankPtr->shapes.at(entry.draw.frame);
          shapePtr = optShape ? &*optShape : nullptr;
          identity = bankPtr->identities[entry.draw.frame];
        }
      }
    }
    visibility.push_back({{}, entry.draw.anchorX, entry.draw.anchorY,
                          entry.kind, identity, owners[item.payload], shapePtr});
  }
  if (source.runVisibility.value_or(manifest_.visibility)) {
    const auto &view = manifest_.viewport;
    if (view.right > 800 || view.bottom > 600) {
      if (!visibilityGrid_ || !visibilityGrid_->matchesLayout(view))
        visibilityGrid_.emplace(view);
      else
        visibilityGrid_->clear();
    } else {
      const bool expanded = view.right > 640 || view.bottom > 512;
      if (!visibilityGrid_ || !visibilityGrid_->matchesLayout(expanded))
        visibilityGrid_.emplace(expanded);
      else
        visibilityGrid_->clear();
    }
    reconstruction::applySpriteVisibility(visibility, *visibilityGrid_, plan.owners);
  }
  const auto expandTrail = [&](SceneFrameEntry &entry) {
    if (!entry.trail || !entry.draw.visible || !entry.rasterize)
      return;
    const auto &tr = *entry.trail;
    const auto &trailRes = resources_.resident(tr.resource);
    const auto *trailSprite = std::get_if<assets::Sprite>(&trailRes.image);
    const bool indexed = trailSprite && trailSprite->storage == assets::SpriteStorage::indexed8;
    render::SharedColourTable colours;
    if (indexed && !trailSprite->frames.at(tr.frame).empty() && !manifest_.paletteModes.empty()) {
      // 0x46a611 loads Lines.spr with paletteCount=2 (shift=7, neutral=0,
      // single unshaded table), so 0x580a90 always indexes table[0] regardless
      // of tr.shade in [-127, 127].
      render::SceneDraw tmp{tr.resource, tr.frame, 0, 0};
      palettes_.apply(tmp, defaultPaletteOrdinal(), 0);
      colours = tmp.colours;
    }
    const auto clip = entry.draw.viewport.value_or(viewport);
    std::vector<render::SceneDraw> stamps;
    reconstruction::drawWorldTrail(
        {tr.x1, tr.y1, tr.x2, tr.y2, tr.frame, tr.shade, tr.palette},
        1024u, [&](const reconstruction::WorldTrailStamp &stamp) -> std::uint32_t {
          render::SceneDraw d{tr.resource, stamp.source, stamp.x, stamp.y};
          d.viewport = clip;
          d.composite.mode = render::CompositeMode::additive;
          d.colours = colours;
          d.visible = true;
          stamps.push_back(std::move(d));
          return 0u;
        });
    if (stamps.empty()) {
      entry.rasterize = false;
    } else {
      if (stamps.size() - 1 > limits_.draws - drawCount)
        throw std::length_error("Scene draw budget");
      drawCount += stamps.size() - 1;
      entry.draw = std::move(stamps[0]);
      entry.continuations.clear();
      entry.continuations.reserve(stamps.size() - 1);
      for (std::size_t s = 1; s < stamps.size(); ++s)
        entry.continuations.push_back(std::move(stamps[s]));
    }
  };
  if (!creaturePickEntries.empty()) {
    if (creaturePickEntries.size() > 1) {
      std::stable_sort(creaturePickEntries.begin(), creaturePickEntries.end(),
                       [](const auto &a, const auto &b) { return a.visit < b.visit; });
    }
    const std::size_t cCount = cellPickEntries.size();
    const std::size_t rCount = creaturePickEntries.size();
    cellPickEntries.resize(cCount + rCount);
    std::size_t dst = cCount + rCount;
    std::size_t ci = cCount, ri = rCount;
    while (ci > 0 && ri > 0) {
      if (cellPickEntries[ci - 1].visit > creaturePickEntries[ri - 1].visit)
        cellPickEntries[--dst] = cellPickEntries[--ci];
      else
        cellPickEntries[--dst] = creaturePickEntries[--ri];
    }
    while (ri > 0)
      cellPickEntries[--dst] = creaturePickEntries[--ri];
  }
  plan.pickSnapshot = std::move(pickSnapshot);
  const auto makeVerticalBarDraw = [&](const SceneVerticalBarDraw &entry) -> render::SceneDraw {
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
    return draw;
  };
  if (flatDrawsOnly) {
    plan.flatDrawsOnly_ = true;
    plan.draws.swap(reclaimedPlanDraws_);
    plan.draws.clear();
    plan.draws.reserve(queue.size());
    for (std::size_t i = 0; i < queue.size(); ++i) {
      auto &entry = entries[queue[i].payload];
      entry.kind = visibility[i].kind;
      entry.draw.visible = visibility[i].kind != -2;
      expandTrail(entry);
      if (!entry.rasterize || !entry.draw.visible)
        continue;
      plan.draws.push_back(std::move(entry.draw));
      for (auto &next : entry.continuations)
        plan.draws.push_back(std::move(next));
    }
    // SM09 post-queue vertical health bars (No-CD 0x4fd570..0x4fd59c + 0x58f890).
    for (const auto &entry : verticalBars) {
      if (plan.draws.size() >= limits_.draws)
        throw std::length_error("Scene draw budget");
      plan.draws.push_back(makeVerticalBarDraw(entry));
    }
  } else {
    plan.queue.swap(reclaimedPlanQueue_);
    plan.queue.clear();
    plan.queue.reserve(queue.size() + verticalBars.size());
    for (std::size_t i = 0; i < queue.size(); ++i) {
      auto &entry = entries[queue[i].payload];
      entry.kind = visibility[i].kind;
      entry.draw.visible = visibility[i].kind != -2;
      expandTrail(entry);
      plan.queue.push_back(std::move(entry));
    }
    // SM09 post-queue vertical health bars (No-CD 0x4fd570..0x4fd59c + 0x58f890).
    for (const auto &entry : verticalBars) {
      if (plan.queue.size() >= limits_.draws)
        throw std::length_error("Scene draw budget");
      plan.queue.push_back({makeVerticalBarDraw(entry), 0, 31, 0,
                            source.entities[entry.entity].identity, {}, false, true});
    }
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

bool ScenePickSnapshot::MaskFrame::hit(std::int32_t anchorX, std::int32_t anchorY,
                                       std::int32_t pointX, std::int32_t pointY) const noexcept {
  if (!width || !height || opaque.size() != std::size_t(width) * height) return false;
  const auto left = std::uint32_t(anchorX) - std::uint32_t(originX);
  const auto top = std::uint32_t(anchorY) - std::uint32_t(originY);
  std::int32_t sLeft = 0, sRight = 0, sTop = 0, sBottom = 0;
  const auto right = left + width, bottom = top + height;
  std::memcpy(&sLeft, &left, 4);
  std::memcpy(&sRight, &right, 4);
  std::memcpy(&sTop, &top, 4);
  std::memcpy(&sBottom, &bottom, 4);
  if (pointX < sLeft || pointX >= sRight || pointY < sTop || pointY >= sBottom)
    return false;
  const auto lx = std::uint32_t(pointX) - left;
  const auto ly = std::uint32_t(pointY) - top;
  return opaque[std::size_t(ly) * width + lx] != 0;
}

bool ScenePickSnapshot::MaskFrame::overlapsRect(std::int32_t anchorX, std::int32_t anchorY,
                                                std::int32_t rectLeft, std::int32_t rectTop,
                                                std::int32_t rectRight, std::int32_t rectBottom) const noexcept {
  if (!width || !height) return false;
  const std::int64_t x0 = std::int64_t(anchorX) - originX;
  const std::int64_t y0 = std::int64_t(anchorY) - originY;
  const std::int64_t x1 = x0 + width;
  const std::int64_t y1 = y0 + height;
  return x0 < rectRight && x1 >= rectLeft && y0 < rectBottom && y1 >= rectTop;
}

ScenePickResult ScenePickSnapshot::pick(int x, int y,
                                        std::optional<reconstruction::TerrainViewport> boxRect,
                                        int proxRadius) const {
  ScenePickResult result;
  result.groundDepth = depthFloor;
  result.actorDepth = depthFloor;
  result.artifactDepth = depthFloor;
  bool proxActive = true;
  int proxDx = proxRadius;
  int proxDy = proxRadius;
  const auto distSq = [](int dx, int dy) -> std::uint64_t {
    const auto ax = std::uint64_t(dx < 0 ? -std::int64_t(dx) : std::int64_t(dx));
    const auto ay = std::uint64_t(dy < 0 ? -std::int64_t(dy) : std::int64_t(dy));
    return ax * ax + ay * ay;
  };
  std::array<bool, 256> boxSeen{};
  for (const auto &e : entries) {
    if (e.bankIndex >= maskBanks.size() || !maskBanks[e.bankIndex]) continue;
    const auto &frames = maskBanks[e.bankIndex]->frames;
    if (e.kind == EntryKind::terrain) {
      const int mdx = x - e.x, mdy = y - e.y;
      if (mdx < -128 || mdx > 128 || mdy < -128 || mdy > 128) continue;
      bool hit = e.frame0 < frames.size() && frames[e.frame0].hit(e.x, e.y, x, y);
      if (!hit && e.frame1 != ~0u && e.frame1 < frames.size())
        hit = frames[e.frame1].hit(e.x, e.y, x, y);
      if (!hit && e.frame2 != ~0u && e.frame2 < frames.size())
        hit = frames[e.frame2].hit(e.x, e.y, x, y);
      if (hit) {
        result.ground = reconstruction::PickedGround{e.a, e.b, e.c};
        if (e.depth > result.groundDepth) result.groundDepth = e.depth;
      }
    } else if (e.kind == EntryKind::artifact) {
      if (e.frame0 >= frames.size()) continue;
      const auto &frame = frames[e.frame0];
      bool hit = false;
      if (e.flag) {
        const int cx = e.x + int(frame.width >> 1) - frame.originX;
        const int cy = e.y + int(frame.height >> 2) - frame.originY;
        hit = distSq(x - cx, y - cy) < 900ull;
      } else {
        hit = frame.hit(e.x, e.y, x, y);
      }
      if (hit) {
        result.artifactSlot = e.a;
        if (e.depth > result.groundDepth) result.artifactDepth = e.depth;
      }
    } else if (e.kind == EntryKind::creature) {
      if (!e.flag || e.frame0 >= frames.size()) continue;
      const auto &frame = frames[e.frame0];
      if (boxRect) {
        if (frame.overlapsRect(e.x, e.y, boxRect->left, boxRect->top,
                               boxRect->right, boxRect->bottom)) {
          if (e.a < boxSeen.size() && !boxSeen[e.a]) {
            boxSeen[e.a] = true;
            result.boxSelectedActorSlots.push_back(e.a);
          } else if (e.a >= boxSeen.size()) {
            result.boxSelectedActorSlots.push_back(e.a);
          }
          continue;
        }
      }
      bool picked = false;
      if (frame.hit(e.x, e.y, x, y)) {
        picked = true;
        proxActive = false;
      } else if (proxActive) {
        const int cx = e.x + int(frame.width >> 1) - frame.originX;
        const int cy = e.y + int(frame.height >> 2) - frame.originY;
        const int dx = std::abs(x - cx);
        const int dy = std::abs(y - cy);
        if (distSq(dx, dy) < distSq(proxDx, proxDy)) {
          proxDx = dx;
          proxDy = dy;
          picked = true;
        }
      }
      if (picked && !boxRect) {
        result.actor = SceneIdentity{game::Family::creature, e.a, e.b};
        result.actorDepth = e.depth;
      }
    }
  }
  result.hoverKind = reconstruction::classifyWorldHit({
      result.actorDepth, result.artifactDepth, result.groundDepth,
      result.actor.has_value(), result.artifactSlot.has_value(), result.ground.has_value()});
  return result;
}

ScenePickResult SceneSession::pickScene(
    const SceneFramePlan &plan, int x, int y,
    std::optional<reconstruction::TerrainViewport> boxRect,
    int proxRadius) const {
  validatePlan(plan);
  if (!plan.pickSnapshot)
    throw std::invalid_argument("Scene frame plan lacks picking snapshot");
  return plan.pickSnapshot->pick(x, y, boxRect, proxRadius);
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
  const auto *pubLight = input.effectivePublishedLight();
  const auto forceVisible = pubLight
      ? pubLight->forceVisible : manifest_.admission.forceVisible;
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

void SceneSession::adoptGpuCanvas(const render::GpuFrame &frame) {
  checkThread();
  renderer_->adoptGpuCanvas(frame);
}

void SceneSession::renderDraws(const SceneFramePlan &plan,
                               std::vector<render::SceneDraw> &&draws,
                               std::vector<PickDraw> pickDraws,
                               render::SceneBatchBudget budget,
                               render::SceneStart start,
                               std::vector<render::SceneDraw> &reclaimTarget) {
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
  renderer_->beginFrame(std::move(draws), start);
  for (std::size_t i = 0; i < 100000; ++i) {
    if (renderer_->drawNext(budget)) {
      renderer_->reclaimPendingBuffer(reclaimTarget);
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

void SceneSession::render(const SceneFramePlan &plan,
                          render::SceneBatchBudget budget,
                          bool capturePickDraws,
                          render::SceneStart start) {
  validatePlan(plan);
  if (plan.flatDrawsOnly_ && capturePickDraws)
    throw std::invalid_argument("Flat draw scene plan cannot capture pick draws");
  if (!budget.draws || budget.draws > limits_.draws ||
      budget.uploadBytes < 8192 || budget.time.count() <= 0)
    throw std::invalid_argument("Scene frame batch budget");
  auto &draws = renderDrawsScratch_;
  draws.clear();
  if (plan.flatDrawsOnly_) {
    draws = plan.draws;
  } else {
    draws.reserve(plan.queue.size() + plan.postDraws.size());
    for (const auto &p : plan.queue)
      p.forEachRaster([&](const auto &draw) { draws.push_back(draw); });
  }
  if (!plan.postDraws.empty()) {
    draws.reserve(draws.size() + plan.postDraws.size());
    draws.insert(draws.end(), plan.postDraws.begin(), plan.postDraws.end());
  }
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
  renderDraws(plan, std::move(draws), std::move(pickDraws), budget, start,
              renderDrawsScratch_);
}

void SceneSession::render(SceneFramePlan &&plan,
                          render::SceneBatchBudget budget,
                          bool capturePickDraws,
                          render::SceneStart start) {
  validatePlan(plan);
  if (plan.flatDrawsOnly_ && capturePickDraws)
    throw std::invalid_argument("Flat draw scene plan cannot capture pick draws");
  if (!budget.draws || budget.draws > limits_.draws ||
      budget.uploadBytes < 8192 || budget.time.count() <= 0)
    throw std::invalid_argument("Scene frame batch budget");
  if (plan.flatDrawsOnly_) {
    if (!plan.postDraws.empty()) {
      plan.draws.reserve(plan.draws.size() + plan.postDraws.size());
      for (auto &post : plan.postDraws)
        plan.draws.push_back(std::move(post));
      plan.postDraws.clear();
    }
    renderDraws(plan, std::move(plan.draws), {}, budget, start,
                reclaimedPlanDraws_);
  } else {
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
    auto &draws = renderDrawsScratch_;
    draws.clear();
    draws.reserve(plan.queue.size() + plan.postDraws.size());
    for (auto &p : plan.queue)
      p.forEachRasterMove([&](render::SceneDraw &&draw) {
        draws.push_back(std::move(draw));
      });
    for (auto &post : plan.postDraws)
      draws.push_back(std::move(post));
    plan.postDraws.clear();
    renderDraws(plan, std::move(draws), std::move(pickDraws), budget, start,
                renderDrawsScratch_);
    plan.queue.clear();
    if (plan.queue.capacity() > reclaimedPlanQueue_.capacity())
      reclaimedPlanQueue_.swap(plan.queue);
  }
  plan.owners.clear();
  if (plan.owners.capacity() > reclaimedPlanOwners_.capacity())
    reclaimedPlanOwners_.swap(plan.owners);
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
  std::vector<reconstruction::SpriteVisibilityEntry>().swap(visibilityScratch_);
  std::vector<std::size_t>().swap(touchedOwnerCellsScratch_);
  std::vector<std::uint32_t>().swap(touchedArtifactCellsScratch_);
  activeTokensScratch_.clear();
  activeSlotsScratch_.clear();
  std::vector<render::SceneDraw>().swap(renderDrawsScratch_);
  std::vector<SceneFrameEntry>().swap(unsortedEntriesScratch_);
  std::vector<SceneFrameEntry>().swap(reclaimedPlanQueue_);
  std::vector<render::SceneDraw>().swap(reclaimedPlanDraws_);
  std::vector<reconstruction::VisibilityOwner>().swap(reclaimedPlanOwners_);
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
