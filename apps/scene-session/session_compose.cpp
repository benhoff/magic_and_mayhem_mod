#include "session_internal.hpp"
#include "../../reconstruction/rendering/startup_canvas.hpp"
#include "../../reconstruction/rendering/vertical_bar.h"
#include "../../reconstruction/rendering/world_trail.hpp"
#include "../../renderer/sprites/tint_colour.hpp"
#include <algorithm>
#include <stdexcept>

namespace mnm::scene {

SceneSession::ComposeContext::ComposeContext(
    SceneSession &sessionIn,
    const SceneSourceSnapshot &sourceIn,
    SceneSession::State &stateIn,
    std::optional<SceneSession::StagedAnimation> &stagedAnimationIn,
    const EntityMap &ownerIn,
    const assets::MapAsset &mapIn,
    const assets::TerrainCatalog &catalogIn,
    const ScenePublishedLight *publishedIn)
    : session(sessionIn),
      source(sourceIn),
      state(stateIn),
      stagedAnimation(stagedAnimationIn),
      owner(ownerIn),
      map(mapIn),
      catalog(catalogIn),
      published(publishedIn),
      camera(stateIn.camera.camera),
      viewport{sessionIn.manifest_.viewport.left,
               sessionIn.manifest_.viewport.top,
               sessionIn.manifest_.viewport.right,
               sessionIn.manifest_.viewport.bottom},
      entries(sessionIn.unsortedEntriesScratch_),
      queue(sessionIn.queueScratch_),
      mixedBuckets(sessionIn.mixedBucketsScratch_),
      bucketCounts(sessionIn.bucketCountsScratch_),
      owners(sessionIn.ownersScratch_),
      visitsPtr(&sessionIn.visitsScratch_),
      pickBankIndices(sessionIn.pickBankIndicesScratch_),
      creaturePickEntries(sessionIn.creaturePickEntriesScratch_) {}

SceneSession::ComposeContext::~ComposeContext() {
  entries.clear();
}

SceneAnimationBindings &SceneSession::ComposeContext::ensureAnimation() {
  if (!stagedAnimation)
    stagedAnimation.emplace(session.animations_);
  return stagedAnimation->value;
}

void SceneSession::ComposeContext::initPlan() {
  plan.owner_ = session.identity_;
  plan.camera_ = camera;
  plan.serial = state.serial;
  plan.epoch = state.epoch;
  plan.mapRevision = owner.revision();
  plan.owners.swap(session.reclaimedPlanOwners_);
  plan.owners.clear();
  entries.clear();
  queue.clear();
  mixedBuckets.clear();
  bucketCounts.clear();
  owners.clear();
  cachedTerrainEntriesPtr = nullptr;
  cachedTerrainWaterRowOffsetsPtr = nullptr;
  cachedTerrainVisMetaPtr = nullptr;
  cachedTerrainCount = 0;
  activeBucket.reset();
  drawCount = 0;
  lastResourceId.reset();
  lastResourceRevision = 0;
  lastLoadedResId.reset();
  lastLoadedResPtr = nullptr;
  lastPalResId.reset();
  lastPalResolved = {};

  pickSnapshot = std::make_shared<ScenePickSnapshot>();
  pickSnapshot->epoch = state.epoch;
  pickSnapshot->serial = state.serial;
  pickSnapshot->mapWidth = map.width;
  pickSnapshot->mapHeight = map.height;
  pickSnapshot->mapLayers = map.layers;
  pickSnapshot->depthFloor = -std::int32_t(map.width << 6);
  pickSnapshot->viewport = session.manifest_.viewport;
  pickSnapshot->surface = session.canvasExtent_;
  pickSnapshot->maskBanks.reserve(16);
  pickBankIndices.clear();
  creaturePickEntries.clear();
}

int SceneSession::ComposeContext::lightAt(unsigned x, unsigned y, unsigned z) const {
  if (published)
    return published->samples[(std::size_t(z / 2) * map.height + y) * map.width + x];
  return session.manifest_.useLighting ? state.lighting->cycle().field().at(x, y, z) : 0;
}

std::optional<render::Rect> SceneSession::ComposeContext::clampClip(render::Rect r) const {
  r.left = std::max(0, r.left);
  r.top = std::max(0, r.top);
  r.right = std::min(session.canvasExtent_[0], r.right);
  r.bottom = std::min(session.canvasExtent_[1], r.bottom);
  if (r.left >= r.right || r.top >= r.bottom)
    return std::nullopt;
  return r;
}

std::size_t SceneSession::ComposeContext::defaultPaletteOrdinal() const {
  return session.manifest_.paletteOrdinal.value_or(session.manifest_.paletteModes.size() - 1);
}

std::size_t SceneSession::ComposeContext::resolvePaletteOrdinal(
    const assets::ResourceId &id, unsigned paletteIndex, int shade) const {
  if (id.kind == assets::ResourceKind::creature) {
    if (session.manifest_.creatureFullPaletteChain) {
      if (paletteIndex > 6)
        throw std::invalid_argument("Unsupported creature palette index");
      return paletteIndex;
    }
    if (paletteIndex == 0)
      return defaultPaletteOrdinal();
    if (paletteIndex == 2) {
      if (!session.manifest_.creatureRedBoost)
        throw std::invalid_argument("World creature red palette is unbound");
      return session.manifest_.paletteModes.size();
    }
    if (paletteIndex == 1) {
      if (shade == -127 && !session.manifest_.creatureBlueTint)
        return defaultPaletteOrdinal();
      if (!session.manifest_.creatureBlueTint)
        throw std::invalid_argument("World creature blue palette is unbound");
      return session.manifest_.paletteModes.size() + unsigned(session.manifest_.creatureRedBoost);
    }
    throw std::invalid_argument("World creature extended palette is unbound");
  }
  return defaultPaletteOrdinal();
}

void SceneSession::ComposeContext::add(SceneFrameEntry entry,
                                       std::optional<std::size_t> ownerIndex) {
  if (entry.continuations.size() >= session.limits_.draws - drawCount)
    throw std::length_error("Scene draw budget");
  drawCount += 1 + entry.continuations.size();
  if (entry.rasterize && !entry.draw.colourRectangle && !entry.draw.additive) {
    if (!lastResourceId || !(*lastResourceId == entry.draw.resource)) {
      lastResourceId = entry.draw.resource;
      lastResourceRevision = session.resources_.resident(entry.draw.resource).revision;
      plan.resources[entry.draw.resource] = lastResourceRevision;
    }
  }
  const reconstruction::SpriteQueueEntry qEntry{
      entry.key, std::uint32_t(cachedTerrainCount + entries.size())};
  if (activeBucket) {
    ++bucketCounts[*activeBucket];
    mixedBuckets.emplace_back(*activeBucket, qEntry);
  } else {
    queue.push_back(qEntry);
  }
  entries.push_back(std::move(entry));
  owners.push_back(ownerIndex);
}

const SceneSession::VisibilityBank &
SceneSession::ComposeContext::resolveVisibilityBank(const assets::ResourceId &id) {
  const auto &resource = session.resources_.resident(id);
  auto [it, inserted] = session.visibilityCache_.try_emplace(id);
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
  return bank;
}

std::uint16_t SceneSession::ComposeContext::resolvePickBank(const assets::ResourceId &id) {
  for (const auto &entry : pickBankIndices)
    if (entry.first == id)
      return entry.second;
  const auto &res = session.resources_.resident(id);
  auto &cached = session.pickMaskCache_[id];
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
}

bool SceneSession::ComposeContext::ensureRefreshedBlue(const assets::ResourceId &id) {
  if (!published || !detail::usesBlueTerrainPalette(session.manifest_) ||
      session.manifest_.paletteModes.empty())
    return false;
  auto blue = *session.manifest_.blueTerrainPalette;
  if (source.terrainTint)
    blue.tint = *source.terrainTint;
  const auto it = session.boundBlueTint_.find(id);
  if (it == session.boundBlueTint_.end() || it->second != blue.tint) {
    auto shading = session.manifest_.shading;
    if (id.kind == assets::ResourceKind::creature && session.manifest_.creaturePaletteCount)
      shading.count = *session.manifest_.creaturePaletteCount;
    else if (id.kind == assets::ResourceKind::effect && session.manifest_.effectPaletteCount)
      shading.count = *session.manifest_.effectPaletteCount;
    session.palettes_.appendBlueTerrain(id, shading, blue, id == session.manifest_.terrain);
    session.boundBlueTint_[id] = blue.tint;
    if (lastPalResId && *lastPalResId == id) {
      lastPalResId.reset();
      lastPalResolved = {};
    }
  }
  return true;
}

void SceneSession::ComposeContext::refreshCameraViews() {
  auto &creatures = state.creatures;
  auto &effects = state.effects;
  const bool changedView = state.appliedView != camera.view;
  if (!changedView && !state.refreshViews)
    return;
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
    auto applyActionSafe = [&](std::uint64_t ownerId,
                               const reconstruction::AnimationViewAction &act) {
      using Op = reconstruction::AnimationViewAction::Operation;
      const AnimationReceiverId receiver{ownerId, channelOf(act.target)};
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
      if (!it->second.owned || (detail::sameId(after.resource, p.second.resource) &&
                                after.sequence == p.second.sequence))
        restore.emplace_back(p.first, p.second.state);
    }
    animation.restore(restore);
  }
  state.appliedView = camera.view;
  state.refreshViews = false;
}

const assets::VisualResource &
SceneSession::ComposeContext::loadCached(const assets::ResourceId &id) {
  if (lastLoadedResPtr && lastLoadedResId && *lastLoadedResId == id)
    return *lastLoadedResPtr;
  lastLoadedResPtr = &session.load(id);
  lastLoadedResId = id;
  return *lastLoadedResPtr;
}

ScenePaletteBindings::Resolved
SceneSession::ComposeContext::resolvePaletteCached(const assets::ResourceId &id) {
  if (lastPalResolved.binding && lastPalResId && *lastPalResId == id)
    return lastPalResolved;
  lastPalResolved = session.palettes_.resolve(id);
  lastPalResId = id;
  return lastPalResolved;
}

// Shared 0x5002a0 sprite printer builder supporting all recovered kinds 0..34.
void SceneSession::ComposeContext::appendPrinterPasses(
    std::vector<render::SceneDraw> &out,
    const assets::ResourceId &resourceId,
    std::size_t frame, int x, int y,
    int kind, int shade, unsigned paletteIndex,
    render::Rect clip, bool isCreature,
    bool useBlueTerrain) {
  const auto &resource = loadCached(resourceId);
  const auto *sprite = std::get_if<assets::Sprite>(&resource.image);
  const bool indexed = sprite && sprite->storage == assets::SpriteStorage::indexed8;
  const ScenePaletteBindings::Resolved resolvedPal =
      (indexed && !session.manifest_.paletteModes.empty())
          ? resolvePaletteCached(resourceId)
          : ScenePaletteBindings::Resolved{};
  const auto applyPal = [&](render::SceneDraw &d, std::size_t fIdx,
                            unsigned palIdx, int sh) {
    if (!indexed || sprite->frames.at(fIdx).empty() || session.manifest_.paletteModes.empty())
      return;
    if (useBlueTerrain && resourceId == session.manifest_.terrain) {
      session.palettes_.applyBlueTerrainResolved(d, resolvedPal, sh);
      return;
    }
    if (palIdx == 1u &&
        resourceId.kind == assets::ResourceKind::effect &&
        session.manifest_.blueTerrainPalette) {
      const auto &f = sprite->frames.at(fIdx);
      const auto left = std::int64_t(d.anchorX) - f.originX;
      const bool hClipped = left < clip.left || left + f.width >= clip.right;
      if (sh != -127 || hClipped) {
        // 0x49cb71..0x49cb77 builds effect palette 1 via 0x57d690(mode=1),
        // never via Terrain.spr's 0x57daa0 terrain-tint refresh.
        session.palettes_.applyResolved(d, resolvedPal, session.manifest_.paletteModes.size(), sh);
        return;
      }
    }
    const auto ordinal = isCreature
        ? resolvePaletteOrdinal(resourceId, palIdx, sh)
        : defaultPaletteOrdinal();
    session.palettes_.applyResolved(d, resolvedPal, ordinal, sh);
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
      const std::size_t passes = source.effectBlendEnabled ? 4u : 2u;
      if (!indexed) {
        if (!sprite || sprite->frames.size() - frame < passes) {
          out.push_back(std::move(base));
          return;
        }
        bool contiguous = true;
        for (std::size_t pass = 0; pass + 1 < passes; ++pass) {
          const auto &prior = sprite->frames[frame + pass];
          const auto &part = sprite->frames[frame + pass + 1u];
          if (std::uint64_t(prior.sourceOffset) + prior.encodedSize != part.sourceOffset) {
            contiguous = false;
            break;
          }
        }
        if (!contiguous) {
          out.push_back(std::move(base));
          return;
        }
      } else if (sprite->frames.size() - frame < passes) {
        throw std::invalid_argument("Incomplete indexed Forest effect group");
      }
      if (indexed)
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
        if (indexed)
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
      const auto &wt = detail::waterWaveTable();
      base.composite.mode = render::CompositeMode::displace;
      base.composite.retainOutsideDisplacement = true;
      base.composite.rowPeriod = 16;
      const std::uint32_t waveTick = source.tick + source.waveTickOffset;
      for (unsigned j = 0; j < 16; ++j)
        base.composite.rowOffsets[j] = wt[(j + waveTick + 1u - skip) & 15u];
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
      const auto &st = detail::shimmerWaveTable();
      render::SpriteRowEffect effect;
      effect.kind = render::RowEffectKind::placeSource;
      effect.wholeRunClip = false;
      effect.offsets.resize(art.height);
      const std::uint32_t waveTick = source.tick + source.waveTickOffset;
      for (unsigned r = 0; r < art.height; ++r) {
        const auto sum = std::uint32_t(waveTick + std::uint32_t(top) + r);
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
    const std::uint32_t waveTick = source.tick + source.waveTickOffset;
    if (left < clip.left || left + art.width > clip.right) {
      composite.rowPeriod = 16;
      for (unsigned j = 0; j < 16; ++j)
        composite.rowOffsets[j] = std::abs(8 - int((waveTick + j) & 15u));
    } else {
      static const auto table = reconstruction::startupWaveTableForPrecision<double>();
      const auto amplitude = unsigned(kind - 14);
      composite.rowPeriod = 2 * amplitude;
      composite.rowOffsets = reconstruction::startupWaveOffsets(table, amplitude, waveTick);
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
}

void SceneSession::ComposeContext::finalizeVisibilityAndPlan(bool flatDrawsOnly) {
  const auto assignCompactTerrainDraw =
      [](render::SceneDraw &dd,
         const assets::ResourceId &terrainRes,
         const render::Rect &vp,
         const std::array<int, 16> *waterRowOffsets,
         const SceneSession::CachedTerrainEntry &src,
         bool visBool,
         bool alreadyTerrainSlot) {
        if (!alreadyTerrainSlot) {
          dd.resource.kind = terrainRes.kind;
          if (dd.resource.name != terrainRes.name)
            dd.resource.name = terrainRes.name;
          dd.clip = true;
          if (dd.additive)
            dd.additive.reset();
          if (dd.colourRectangle)
            dd.colourRectangle.reset();
          dd.wholeOpaqueRunClipping = false;
          if (dd.rowEffect)
            dd.rowEffect.reset();
        }
        dd.frame = src.frame;
        dd.anchorX = src.anchorX;
        dd.anchorY = src.anchorY;
        dd.visible = visBool;
        if (dd.colours.get() != src.colours.get() || dd.colours.stamp() != src.colours.stamp())
          dd.colours = src.colours;
        if (src.flags & SceneSession::CachedTerrainEntry::kHasViewport)
          dd.viewport = vp;
        else if (dd.viewport)
          dd.viewport.reset();
        if (src.waterIndex >= 0) {
          dd.composite.mode = render::CompositeMode::displace;
          dd.composite.retainOutsideDisplacement = true;
          dd.composite.rowPeriod = 16;
          dd.composite.rowOffsets = waterRowOffsets[src.waterIndex];
        } else {
          if (dd.composite.mode != render::CompositeMode::copy) {
            if (dd.composite.mode == render::CompositeMode::displace)
              dd.composite.rowOffsets = {};
            dd.composite.mode = render::CompositeMode::copy;
            dd.composite.retainOutsideDisplacement = false;
            dd.composite.rowPeriod = 0;
          }
        }
      };
  const auto assignCompactTerrainEntry =
      [&](SceneFrameEntry &dst,
          const assets::ResourceId &terrainRes,
          const render::Rect &vp,
          const std::array<int, 16> *waterRowOffsets,
          const SceneSession::CachedTerrainEntry &src,
          std::int32_t visKind,
          bool visBool,
          bool alreadyTerrainSlot) {
        assignCompactTerrainDraw(dst.draw, terrainRes, vp, waterRowOffsets, src, visBool,
                                 alreadyTerrainSlot);
        dst.key = src.key;
        dst.kind = visKind;
        dst.shade = src.shade;
        if (src.flags & SceneSession::CachedTerrainEntry::kHasCell)
          dst.cell = src.cell;
        else if (dst.cell)
          dst.cell.reset();
        dst.ordinaryTerrainBody =
            (src.flags & SceneSession::CachedTerrainEntry::kOrdinaryBody) != 0;
        dst.rasterize = (src.flags & SceneSession::CachedTerrainEntry::kRasterize) != 0;
        if (!alreadyTerrainSlot) {
          if (dst.actor)
            dst.actor.reset();
          if (dst.particleSlot)
            dst.particleSlot.reset();
          dst.particleRng = SceneParticleRngKind::none;
          if (dst.trail)
            dst.trail.reset();
          if (!dst.continuations.empty())
            dst.continuations.clear();
        }
      };
  const std::size_t cachedCount = cachedTerrainCount;
  const CachedTerrainEntry *const cachedEntries =
      cachedTerrainEntriesPtr ? cachedTerrainEntriesPtr->data() : nullptr;
  const std::array<int, 16> *const waterRowOffsets =
      cachedTerrainWaterRowOffsetsPtr ? cachedTerrainWaterRowOffsetsPtr->data() : nullptr;
  if (source.mixedCellOrder && source.capturePresortRows) {
    plan.presortRows.reserve(queue.size());
    for (const auto &item : queue) {
      if (item.payload < cachedCount) {
        const auto &c = cachedEntries[item.payload];
        plan.presortRows.push_back(
            {c.key, c.kind == 9 ? 0 : c.anchorX, c.kind == 9 ? 0 : c.anchorY, c.kind});
      } else {
        plan.presortRows.push_back(entries[item.payload - cachedCount].queueRow());
      }
    }
  }
  reconstruction::sortSpriteQueue(queue);
  auto &visibility = session.visibilityScratch_;
  const std::size_t qSize = queue.size();
  visibility.resize(qSize);
  const auto *const qData = queue.data();
  auto *const visData = visibility.data();
  const auto *const cachedMeta =
      cachedTerrainVisMetaPtr ? cachedTerrainVisMetaPtr->data() : nullptr;
  // Cache decoded visibility shapes per (ResourceId, revision) and keep a
  // single-slot hot pointer for consecutive draws of the same resource.
  const assets::ResourceId *lastVisId = nullptr;
  const VisibilityBank *lastVisBank = nullptr;
  const auto resolveVisBank = [&](const assets::ResourceId &id) -> const VisibilityBank * {
    if (lastVisId && *lastVisId == id)
      return lastVisBank;
    const auto &resource = session.resources_.resident(id);
    auto [it, inserted] = session.visibilityCache_.try_emplace(id);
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
    lastVisBank = &bank;
    return lastVisBank;
  };
  for (std::size_t i = 0; i < qSize; ++i) {
    const std::uint32_t payload = qData[i].payload;
    if (payload < cachedCount) {
      visData[i] = cachedMeta[payload];
      continue;
    }
    const std::size_t dynIdx = payload - cachedCount;
    auto &entry = entries[dynIdx];
    const reconstruction::SpriteVisibilityShape *shapePtr = nullptr;
    std::uint32_t identity = 0;
    if (entry.rasterize && !entry.trail && !entry.draw.colourRectangle && !entry.draw.additive) {
      if (entry.particleRng != SceneParticleRngKind::none) {
        const auto &resource = session.resources_.resident(entry.draw.resource);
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
          if (const auto *sprite = std::get_if<assets::Sprite>(&resource.image);
              sprite && sprite->storage == assets::SpriteStorage::indexed8 &&
              !sprite->frames.at(entry.draw.frame).empty() &&
              !session.manifest_.paletteModes.empty())
            session.palettes_.apply(entry.draw, defaultPaletteOrdinal(), 0);
        }
      } else if (!entry.particleSlot) {
        const auto *bankPtr = resolveVisBank(entry.draw.resource);
        if (!bankPtr->shapes.empty()) {
          const auto &optShape = bankPtr->shapes.at(entry.draw.frame);
          shapePtr = optShape ? &*optShape : nullptr;
          identity = bankPtr->identities[entry.draw.frame];
        }
      }
    }
    const auto &ownOpt = owners[dynIdx];
    visData[i] = {shapePtr, entry.draw.anchorX, entry.draw.anchorY,
                  entry.kind, identity,
                  ownOpt ? std::int32_t(*ownOpt) : -1};
  }
  if (source.runVisibility.value_or(session.manifest_.visibility)) {
    const auto &view = session.manifest_.viewport;
    if (view.right > 800 || view.bottom > 600) {
      if (!session.visibilityGrid_ || !session.visibilityGrid_->matchesLayout(view))
        session.visibilityGrid_.emplace(view);
      else
        session.visibilityGrid_->clear();
    } else {
      const bool expanded = view.right > 640 || view.bottom > 512;
      if (!session.visibilityGrid_ || !session.visibilityGrid_->matchesLayout(expanded))
        session.visibilityGrid_.emplace(expanded);
      else
        session.visibilityGrid_->clear();
    }
    reconstruction::applySpriteVisibilityCompact(visibility, *session.visibilityGrid_, plan.owners);
  }
  std::vector<render::SceneDraw> trailStamps;
  const auto expandTrail = [&](SceneFrameEntry &entry) {
    if (!entry.trail || !entry.draw.visible || !entry.rasterize)
      return;
    const auto &tr = *entry.trail;
    const auto &trailRes = session.resources_.resident(tr.resource);
    const auto *trailSprite = std::get_if<assets::Sprite>(&trailRes.image);
    const bool indexed = trailSprite && trailSprite->storage == assets::SpriteStorage::indexed8;
    render::SharedColourTable colours;
    if (indexed && !trailSprite->frames.at(tr.frame).empty() &&
        !session.manifest_.paletteModes.empty()) {
      // 0x46a611 loads Lines.spr with paletteCount=2 (shift=7, neutral=0,
      // single unshaded table), so 0x580a90 always indexes table[0] regardless
      // of tr.shade in [-127, 127].
      render::SceneDraw tmp{tr.resource, tr.frame, 0, 0};
      session.palettes_.apply(tmp, defaultPaletteOrdinal(), 0);
      colours = tmp.colours;
    }
    const auto clip = entry.draw.viewport.value_or(viewport);
    trailStamps.clear();
    reconstruction::drawWorldTrail(
        {tr.x1, tr.y1, tr.x2, tr.y2, tr.frame, tr.shade, tr.palette},
        1024u, [&](const reconstruction::WorldTrailStamp &stamp) -> std::uint32_t {
          render::SceneDraw d{tr.resource, stamp.source, stamp.x, stamp.y};
          d.viewport = clip;
          d.composite.mode = render::CompositeMode::additive;
          d.colours = colours;
          d.visible = true;
          trailStamps.push_back(std::move(d));
          return 0u;
        });
    if (trailStamps.empty()) {
      entry.rasterize = false;
    } else {
      if (trailStamps.size() - 1 > session.limits_.draws - drawCount)
        throw std::length_error("Scene draw budget");
      drawCount += trailStamps.size() - 1;
      entry.draw = std::move(trailStamps[0]);
      entry.continuations.clear();
      entry.continuations.reserve(trailStamps.size() - 1);
      for (std::size_t s = 1; s < trailStamps.size(); ++s)
        entry.continuations.push_back(std::move(trailStamps[s]));
    }
  };
  auto &cellPickEntries = pickSnapshot->entries;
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
    plan.draws.swap(session.reclaimedPlanDraws_);
    const std::size_t existing = plan.draws.size();
    if (plan.draws.capacity() < qSize + verticalBars.size())
      plan.draws.reserve(qSize + verticalBars.size());
    std::size_t outIdx = 0;
    const auto &terrainRes = session.manifest_.terrain;
    for (std::size_t i = 0; i < qSize; ++i) {
      const std::uint32_t payload = qData[i].payload;
      const std::int32_t visKind = visData[i].kind;
      const bool visBool = visKind != -2;
      if (payload < cachedCount) {
        const auto &src = cachedEntries[payload];
        if ((src.flags & CachedTerrainEntry::kRasterize) == 0 || !visBool)
          continue;
        if (outIdx < existing) {
          assignCompactTerrainDraw(plan.draws[outIdx], terrainRes, viewport, waterRowOffsets, src,
                                   true, false);
        } else {
          plan.draws.emplace_back();
          assignCompactTerrainDraw(plan.draws.back(), terrainRes, viewport, waterRowOffsets, src,
                                   true, false);
        }
        ++outIdx;
        continue;
      }
      auto &entry = entries[payload - cachedCount];
      entry.kind = visKind;
      entry.draw.visible = visBool;
      expandTrail(entry);
      if (!entry.rasterize || !entry.draw.visible)
        continue;
      if (outIdx < existing)
        plan.draws[outIdx] = std::move(entry.draw);
      else
        plan.draws.push_back(std::move(entry.draw));
      ++outIdx;
      for (auto &next : entry.continuations) {
        if (outIdx < existing)
          plan.draws[outIdx] = std::move(next);
        else
          plan.draws.push_back(std::move(next));
        ++outIdx;
      }
    }
    // SM09 post-queue vertical health bars (No-CD 0x4fd570..0x4fd59c + 0x58f890).
    for (const auto &entry : verticalBars) {
      if (outIdx >= session.limits_.draws)
        throw std::length_error("Scene draw budget");
      auto barDraw = makeVerticalBarDraw(entry);
      if (outIdx < existing)
        plan.draws[outIdx] = std::move(barDraw);
      else
        plan.draws.push_back(std::move(barDraw));
      ++outIdx;
    }
    if (outIdx < existing)
      plan.draws.resize(outIdx);
    plan.rasterizedDrawCount_ = outIdx;
  } else {
    plan.queue.swap(session.reclaimedPlanQueue_);
    plan.queueSlotIsTerrain_.swap(session.reclaimedPlanSlotIsTerrain_);
    const auto &terrainRes = session.manifest_.terrain;
    const std::size_t targetSize = qSize + verticalBars.size();
    const std::size_t existing = plan.queue.size();
    const bool reclaimedTerrainTagValid =
        session.reclaimedPlanTerrainResource_ == terrainRes &&
        plan.queueSlotIsTerrain_.size() == existing;
    plan.queueTerrainResource_ = terrainRes;
    if (plan.queue.capacity() < targetSize)
      plan.queue.reserve(targetSize);
    if (plan.queueSlotIsTerrain_.size() < targetSize)
      plan.queueSlotIsTerrain_.resize(targetSize, 0u);
    auto *const slotFlags = plan.queueSlotIsTerrain_.data();
    std::size_t rasterCount = 0;
    for (std::size_t i = 0; i < qSize; ++i) {
      const std::uint32_t payload = qData[i].payload;
      const std::int32_t visKind = visData[i].kind;
      const bool visBool = visKind != -2;
      if (payload < cachedCount) {
        const auto &src = cachedEntries[payload];
        if (src.flags & CachedTerrainEntry::kRasterize)
          ++rasterCount;
        if (i < existing) {
          const bool wasTerrain = reclaimedTerrainTagValid && slotFlags[i] != 0u;
          assignCompactTerrainEntry(plan.queue[i], terrainRes, viewport, waterRowOffsets, src,
                                    visKind, visBool, wasTerrain);
        } else {
          plan.queue.emplace_back();
          assignCompactTerrainEntry(plan.queue.back(), terrainRes, viewport, waterRowOffsets, src,
                                    visKind, visBool, false);
        }
        slotFlags[i] = 1u;
        continue;
      }
      auto &entry = entries[payload - cachedCount];
      entry.kind = visKind;
      entry.draw.visible = visBool;
      expandTrail(entry);
      if (entry.rasterize) {
        ++rasterCount;
        if (entry.draw.visible)
          rasterCount += entry.continuations.size();
      }
      if (i < existing)
        plan.queue[i] = std::move(entry);
      else
        plan.queue.push_back(std::move(entry));
      slotFlags[i] = 0u;
    }
    // SM09 post-queue vertical health bars (No-CD 0x4fd570..0x4fd59c + 0x58f890).
    std::size_t outIdx = qSize;
    for (const auto &entry : verticalBars) {
      if (outIdx >= session.limits_.draws)
        throw std::length_error("Scene draw budget");
      SceneFrameEntry barEntry{makeVerticalBarDraw(entry), 0, 31, 0,
                               source.entities[entry.entity].identity, {}, false, true};
      ++rasterCount;
      if (outIdx < existing)
        plan.queue[outIdx] = std::move(barEntry);
      else
        plan.queue.push_back(std::move(barEntry));
      slotFlags[outIdx] = 0u;
      ++outIdx;
    }
    if (outIdx < existing)
      plan.queue.resize(outIdx);
    plan.queueSlotIsTerrain_.resize(outIdx);
    plan.rasterizedDrawCount_ = rasterCount;
  }
}

SceneFramePlan SceneSession::compose(
    const SceneSourceSnapshot &source, State &state,
    std::optional<StagedAnimation> &stagedAnimation,
    const EntityMap &owner, bool flatDrawsOnly) {
  const auto &map = source.committedTerrain ? *source.committedTerrain :
      source.terrain ? *source.terrain : owner.map();
  if (map.width != owner.map().width || map.height != owner.map().height ||
      map.layers != owner.map().layers ||
      map.cells.size() != owner.map().cells.size())
    throw std::invalid_argument("Scene runtime geometry dimensions");
  const auto &catalog = source.terrainCatalog ? *source.terrainCatalog : owner.catalog();
  const auto *published = source.effectivePublishedLight();
  if (published &&
      (published->samples.size() != std::size_t(map.width) * map.height * ((map.layers + 1) / 2) ||
       published->quantum <= 0 || published->layerRamp < -0x10000 || published->layerRamp > 0x10000))
    throw std::invalid_argument("Scene published light extent or controls");

  ComposeContext ctx(*this, source, state, stagedAnimation, owner, map, catalog, published);
  ctx.refreshCameraViews();
  ctx.initPlan();
  ctx.composeTerrainAndArtifacts();
  ctx.composeCreatureCells();
  ctx.composeEntitiesAndEffects();
  ctx.composeParticlesAndTrails();
  ctx.finalizeVisibilityAndPlan(flatDrawsOnly);
  return std::move(ctx.plan);
}

} // namespace mnm::scene
