#include "session_internal.hpp"
#include <algorithm>
#include <set>
#include <stdexcept>

namespace mnm::scene {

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
  const assets::ResourceId *lastVisualId = nullptr;
  const assets::VisualResource *lastVisualPtr = nullptr;
  for (const auto &entity : source.entities) {
    const auto tok = entity.identity.token();
    const auto slotKey =
        (std::uint64_t(static_cast<std::uint32_t>(entity.identity.family)) << 32) |
        entity.identity.slot;
    const bool dupTok = !active.insert(tok).second;
    const bool dupSlot = !slots.insert(slotKey).second;
    if (dupTok || dupSlot || !entity.width ||
        entity.width > 128 || entity.cell.x < 0 || entity.cell.y < 0 ||
        entity.cell.z < 0 || unsigned(entity.cell.x) >= base.width ||
        unsigned(entity.cell.y) >= base.height ||
        unsigned(entity.cell.z) >= base.layers ||
        (entity.layers.empty() && !entity.creatureDraw && !entity.effectDraw) ||
        entity.layers.size() > 16)
      throw std::invalid_argument(
          "Scene entity identity/cell/layer bounds (fam=" +
          std::to_string(static_cast<std::uint32_t>(entity.identity.family)) +
          " slot=" + std::to_string(entity.identity.slot) +
          " dupTok=" + std::to_string(dupTok ? 1 : 0) +
          " dupSlot=" + std::to_string(dupSlot ? 1 : 0) +
          " cell=" + std::to_string(entity.cell.x) + "," +
          std::to_string(entity.cell.y) + "," + std::to_string(entity.cell.z) +
          " layers=" + std::to_string(entity.layers.size()) + ")");
    std::uint32_t channelMask = 0;
    for (const auto &layer : entity.layers) {
      if (layer.channel > 15 || (channelMask & (1u << layer.channel)))
        throw std::invalid_argument("Scene layer channel identity");
      channelMask |= (1u << layer.channel);
      if (!lastVisualId || !(*lastVisualId == layer.animation.resource)) {
        lastVisualPtr = &load(layer.animation.resource);
        lastVisualId = &layer.animation.resource;
      }
      const auto &visual = *lastVisualPtr;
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
      const auto seqLen =
          (visual.animation && sequence + 1u < visual.animation->starts.size())
              ? (visual.animation->starts[sequence + 1u] -
                 visual.animation->starts[sequence])
              : 0u;
      const bool continuationFits =
          layer.animation.continuation.has_value() &&
          (!layer.animation.continuation->forward.active ||
           layer.animation.continuation->forward.pc < seqLen) &&
          (!layer.animation.continuation->forward.displayedRecord ||
           *layer.animation.continuation->forward.displayedRecord < seqLen) &&
          (!layer.animation.continuation->reverse ||
           layer.animation.continuation->reverseLength <= seqLen);
      const bool owned =
          fallback || (!continuationFits && !layer.animation.pose);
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
          !detail::sameId(old->second.resource, layer.animation.resource) ||
          old->second.revision != visual.revision ||
          !detail::sameId(animation.snapshot(id).resource, layer.animation.resource);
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
        if (continuationFits)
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
          // Walk sequences (0..7) loop in place rather than flashing an idle fallback frame;
          // one-shot sequences (e.g. cast release) return cleanly to their directional idle.
          const bool keepLoopingWalk = it->second.sourceSequence < 8u;
          const auto restartSeq =
              keepLoopingWalk ? it->second.sourceSequence : it->second.fallbackSequence;
          restarts.push_back(
              {id, SceneAnimationCommand::Operation::startForward, restartSeq, {}});
          it->second.sourceSequence = restartSeq;
          it->second.fallback = !keepLoopingWalk;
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

} // namespace mnm::scene
