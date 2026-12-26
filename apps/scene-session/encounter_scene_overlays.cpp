#include "encounter_scene.hpp"
#include "../native-encounter/encounter_combat_api.hpp"
#include <algorithm>
#include <cmath>

namespace mnm::scene {
void EncounterScene::applyHermesVisual(
    SceneSourceSnapshot &source, const command_session::Continuation &state) const {
  if (!hermesAnimData_ || hermesVisual_.phase == HermesVisualState::Phase::inactive)
    return;
  const auto dims = state.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return;
  const int maxFineX = std::max(0, dims.x * 32 - 1);
  const int maxFineY = std::max(0, dims.y * 32 - 1);
  const int maxFineZ = std::max(0, dims.z * 16 - 1);
  const double alpha = std::clamp(lastInterpolationAlpha_, 0.0, 1.0);
  const int renderFineX = std::clamp(
      int(std::lround(double(hermesVisual_.prevFineX) +
                      (double(hermesVisual_.fineX) - double(hermesVisual_.prevFineX)) * alpha)),
      0, maxFineX);
  const int renderFineY = std::clamp(
      int(std::lround(double(hermesVisual_.prevFineY) +
                      (double(hermesVisual_.fineY) - double(hermesVisual_.prevFineY)) * alpha)),
      0, maxFineY);
  const int renderFineZ = std::clamp(
      int(std::lround(double(hermesVisual_.prevFineZ) +
                      (double(hermesVisual_.fineZ) - double(hermesVisual_.prevFineZ)) * alpha)),
      0, maxFineZ);
  const unsigned camView = scene_ ? (scene_->camera().view & 3u) : 0u;
  const unsigned dir = (hermesVisual_.worldFacing - 2u * camView) & 7u;
  const auto &dirAnim = hermesAnimData_->dirs[dir];
  const bool perched = hermesVisual_.phase == HermesVisualState::Phase::perched;
  if (dirAnim.flyFrames.empty())
    return;
  // When perched on the ground during dialogue, hold completely still on the single
  // Block 36 rest frame (matching Chaos.exe's paused dialogue frame — no continual flapping).
  // During active flight (swooping in or flying off after OK), play the 6-frame wingbeat.
  const std::uint32_t frameId =
      (perched && dirAnim.hasPerchedFrame)
          ? dirAnim.perchedFrame
          : dirAnim.flyFrames[hermesVisual_.animTicks % dirAnim.flyFrames.size()];

  const int cx = std::clamp(renderFineX / 32, 0, dims.x - 1);
  const int cy = std::clamp(renderFineY / 32, 0, dims.y - 1);
  const int cz = std::clamp(renderFineZ / 16, 0, dims.z - 1);

  SceneEntitySource entity;
  entity.identity = {game::Family::missileEffect, effect_slots::kHermesSlot, 1u};
  entity.type = 27u; // CREATURE_27 (Hermes)
  entity.owner = 0;
  entity.health = 1000;
  entity.visible.fill(true);
  entity.requiresLightAdmission = false;
  entity.projectEffectFromCell = false;
  entity.cell = {cx, cy, cz};
  entity.fine = {renderFineX, renderFineY, renderFineZ};
  SceneLayerSource layer;
  layer.channel = 0;
  layer.kind = 0;
  layer.priority = 7;
  layer.lit = true;
  layer.emitGroundShadow = true;
  layer.shadowOffsetY = std::max(0, renderFineZ - hermesVisual_.groundFineZ);
  layer.animation.resource = hermesAnimData_->resource;
  layer.animation.fixedFrame = frameId;
  layer.animation.fixedFrameOffset =
      reconstruction::AnimationOffset{dirAnim.dx, dirAnim.dy - 16};
  entity.layers.push_back(std::move(layer));
  source.entities.push_back(std::move(entity));
}

void EncounterScene::spawnBodyPartGibs(
    const command_session::model::AutonomousCreature &creature,
    const command_session::model::Extent &dims, bool explosive) {
  if (bodyPartResources_.empty() || dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return;
  const unsigned type = creature.ai.type;
  auto speciesIt = bodyPartResources_.find(type);
  const auto offalIt = bodyPartResources_.find(creature.width >= 2u ? 24u : 25u);
  const auto blobIt = bodyPartResources_.find(26u);
  if (speciesIt == bodyPartResources_.end())
    speciesIt = (offalIt != bodyPartResources_.end()) ? offalIt : blobIt;
  if (speciesIt == bodyPartResources_.end())
    return;

  std::uint32_t rng =
      (creature.ai.slot * 2654435761u) ^ (committed().native.tick * 40503u) ^ 0x61b5u;
  auto nextU = [&]() -> std::uint32_t {
    rng = rng * 1664525u + 1013904223u;
    return rng;
  };
  auto randRange = [&](float lo, float hi) -> float {
    const float u = float((nextU() >> 8) & 0xffffu) / 65535.0f;
    return lo + (hi - lo) * u;
  };

  const unsigned speciesCount = explosive ? std::min(5u, speciesIt->second.partCount)
                                          : std::min(2u, speciesIt->second.partCount);
  const unsigned extraOffal = explosive ? 2u : 1u;
  const float baseX = float(creature.finePosition.x + 16);
  const float baseY = float(creature.finePosition.y + 16);
  const float groundZ = float(std::max(0, creature.finePosition.z));
  const float speedScale = explosive ? 1.0f : 0.55f;

  auto emitGib = [&](const BodyPartResource &res, unsigned partIdx) {
    if (res.partCount == 0u)
      return;
    if (bodyPartGibs_.size() >= 64u)
      bodyPartGibs_.erase(bodyPartGibs_.begin());
    const float angle = randRange(0.0f, 6.2831853f);
    const float horiz = randRange(2.5f, 7.5f) * speedScale;
    ActiveBodyPartGib gib;
    gib.slotId = nextBodyPartGibSlot_++;
    gib.resource = res.resource;
    gib.partIndex = partIdx % res.partCount;
    gib.x = baseX + randRange(-6.0f, 6.0f);
    gib.y = baseY + randRange(-6.0f, 6.0f);
    gib.z = groundZ + randRange(8.0f, 18.0f);
    gib.vx = std::cos(angle) * horiz;
    gib.vy = std::sin(angle) * horiz;
    gib.vz = randRange(5.5f, 11.5f) * speedScale;
    gib.groundZ = groundZ;
    bodyPartGibs_.push_back(std::move(gib));
  };

  const unsigned startPart = nextU() % std::max(1u, speciesIt->second.partCount);
  for (unsigned k = 0; k < speciesCount; ++k)
    emitGib(speciesIt->second, startPart + k);
  const auto extraIt = (type == 16u || type == 22u) && blobIt != bodyPartResources_.end()
                           ? blobIt
                           : offalIt;
  if (extraIt != bodyPartResources_.end()) {
    const unsigned oStart = nextU() % std::max(1u, extraIt->second.partCount);
    for (unsigned k = 0; k < extraOffal; ++k)
      emitGib(extraIt->second, oStart + k);
  }
}

void EncounterScene::advanceBodyPartGibs(const command_session::model::Extent &dims,
                                         std::uint32_t dt) {
  if (bodyPartGibs_.empty() || dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return;
  const float spanFx = float(dims.x * 32);
  const float spanFy = float(dims.y * 32);
  const float maxFz = float(std::max(1, dims.z * 16 - 2));
  auto wrapFloat = [](float v, float span) {
    float r = std::fmod(v, span);
    return r < 0.0f ? r + span : r;
  };
  const std::uint32_t steps = std::min<std::uint32_t>(dt, 8u);
  for (auto &gib : bodyPartGibs_) {
    for (std::uint32_t s = 0; s < steps; ++s) {
      ++gib.ageTicks;
      if (gib.settled)
        continue;
      gib.x = wrapFloat(gib.x + gib.vx, spanFx);
      gib.y = wrapFloat(gib.y + gib.vy, spanFy);
      gib.z += gib.vz;
      gib.vz -= 2.1f;
      if (gib.z <= gib.groundZ) {
        gib.z = gib.groundZ;
        if (gib.bounces < 1u && std::abs(gib.vz) > 3.5f) {
          gib.vz = -gib.vz * 0.36f;
          gib.vx *= 0.52f;
          gib.vy *= 0.52f;
          ++gib.bounces;
        } else {
          gib.vx = gib.vy = gib.vz = 0.0f;
          gib.settled = true;
        }
      } else if (gib.z > maxFz) {
        gib.z = maxFz;
        gib.vz = -std::abs(gib.vz) * 0.3f;
      }
    }
  }
}

void EncounterScene::triggerGroundOrderBeacon(game::Point cell) {
  ++totalGroundOrderBeaconsSpawned_;
  lastGroundOrderBeaconCell_ = cell;
  if (!selcurResource_)
    return;
  groundOrderBeacon_.active = true;
  groundOrderBeacon_.cell = cell;
  groundOrderBeacon_.ageTicks = 0u;
  groundOrderBeacon_.maxTicks = 18u;
}

void EncounterScene::setHoveredGroundTarget(std::optional<game::Point> cell) {
  if (hoveredGroundTarget_.has_value() == cell.has_value() &&
      (!cell || (hoveredGroundTarget_->x == cell->x && hoveredGroundTarget_->y == cell->y &&
                 hoveredGroundTarget_->z == cell->z))) {
    return;
  }
  hoveredGroundTarget_ = cell;
}

void EncounterScene::applyBattlefieldSprites(
    SceneSourceSnapshot &source, const command_session::Continuation &state) const {
  if (!inWorldSpellVfx_ && !encounterProfile_ && !state.native.wizards)
    return;
  const auto dims = state.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return;
  const bool hasVis =
      inWorldFogOfWar_ && currentVisibility_.size() == std::size_t(dims.x) * std::size_t(dims.y);
  auto cellVis = [&](int x, int y) -> std::uint8_t {
    if (!hasVis)
      return 2u;
    if (x < 0 || x >= dims.x || y < 0 || y >= dims.y)
      return 0u;
    return currentVisibility_[std::size_t(y) * std::size_t(dims.x) + std::size_t(x)];
  };
  const int spanFx = dims.x * 32;
  const int spanFy = dims.y * 32;
  const int maxFz = std::max(0, dims.z * 16 - 1);
  auto wrapInt = [](int v, int span) {
    int r = v % span;
    return r < 0 ? r + span : r;
  };
  const std::uint32_t tick = state.native.tick;

  // 1. Authentic Sprites/LordKing.spr spinning veterancy crowns over Lord/King creatures.
  if (lordKingVisual_) {
    const auto &lk = *lordKingVisual_;
    std::uint32_t crownCursor = 0u;
    for (unsigned slot = 0; slot < state.world.creatures.size(); ++slot) {
      if (crownCursor >= effect_slots::kCrownCap)
        break;
      const auto &cr = state.world.creatures[slot];
      if (!cr.ai.active || cr.ai.health == 0 || slot >= state.generations.size() ||
          state.generations[slot] == 0u) {
        continue;
      }
      if (!actorVisibleToLocal(state, slot))
        continue;
      const auto prog = encounter::veterancy(state, {slot, state.generations[slot]});
      if (!prog || prog->rank == 0u)
        continue;
      const bool isKing = prog->rank >= 2u;
      const auto &frames = isKing ? lk.kingFrames : lk.lordFrames;
      const std::size_t loopStart = isKing ? lk.kingLoopStart : lk.lordLoopStart;
      if (frames.empty())
        continue;
      const std::size_t loopLen = std::max<std::size_t>(1u, frames.size() - loopStart);
      const std::uint32_t frame = frames[loopStart + ((tick / 2u + slot) % loopLen)];
      const int fx = wrapInt(cr.finePosition.x + 16, spanFx);
      const int fy = wrapInt(cr.finePosition.y + 16, spanFy);
      const int fz = std::clamp(cr.finePosition.z + int(cr.height) * 16 + 14, 0, maxFz);
      SceneEntitySource entity;
      entity.identity = {game::Family::missileEffect, effect_slots::kCrownBase + crownCursor++, 1u};
      entity.type = 0x30u;
      entity.owner = -1;
      entity.visible.fill(true);
      entity.requiresLightAdmission = false;
      entity.projectEffectFromCell = false;
      entity.cell = {std::clamp(cr.ai.position.x, 0, dims.x - 1),
                     std::clamp(cr.ai.position.y, 0, dims.y - 1),
                     std::clamp(cr.ai.position.z, 0, dims.z - 1)};
      entity.fine = {fx, fy, fz};
      SceneLayerSource layer;
      layer.channel = 0;
      layer.kind = 0;
      layer.priority = 7;
      layer.lit = false;
      layer.animation.resource = lk.resource;
      layer.animation.fixedFrame = frame;
      layer.animation.fixedFrameOffset = reconstruction::AnimationOffset{0, -16};
      entity.layers.push_back(std::move(layer));
      source.entities.push_back(std::move(entity));
    }
  }

  // 2. Authentic Sprites/flys.spr buzzing flies swarming over dead physical corpses.
  if (flysResource_) {
    const double t = double(tick);
    std::uint32_t flyCursor = 0u;
    for (unsigned slot = 0; slot < state.world.creatures.size(); ++slot) {
      if (flyCursor + 3u > effect_slots::kCorpseFliesCap)
        break;
      const auto &cr = state.world.creatures[slot];
      const bool inCorpseDecay = (cr.ai.corpseA != 0u || cr.ai.corpseB != 0u);
      const bool isPhysical =
          !profile_ || cr.ai.type >= profile_->types.size() ||
          profile_->types[cr.ai.type].isPhysical;
      if (!cr.ai.active || cr.ai.health != 0 || !inCorpseDecay || !isPhysical ||
          cr.ai.type == 0u || cr.ai.type == 22u || cr.ai.type >= 24u) {
        continue;
      }
      if (!actorVisibleToLocal(state, slot))
        continue;
      const int cx = std::clamp(cr.ai.position.x, 0, dims.x - 1);
      const int cy = std::clamp(cr.ai.position.y, 0, dims.y - 1);
      const int cz = std::clamp(cr.ai.position.z, 0, dims.z - 1);
      for (unsigned k = 0; k < 3u; ++k) {
        const double phase = t * (0.31 + 0.07 * double(k)) + double(slot) * 1.9 + double(k) * 2.1;
        const int fx = wrapInt(
            cr.finePosition.x + 16 + int(std::lround(std::cos(phase) * 11.0)), spanFx);
        const int fy = wrapInt(
            cr.finePosition.y + 16 + int(std::lround(std::sin(phase * 1.37) * 9.0)), spanFy);
        const int fz = std::clamp(
            cr.finePosition.z + 18 + int(std::lround(std::sin(phase * 1.9) * 4.0)), 0, maxFz);
        SceneEntitySource entity;
        entity.identity = {game::Family::missileEffect,
                           effect_slots::kCorpseFliesBase + flyCursor++, 1u};
        entity.type = 0x31u;
        entity.owner = -1;
        entity.visible.fill(true);
        entity.requiresLightAdmission = false;
        entity.projectEffectFromCell = false;
        entity.cell = {cx, cy, cz};
        entity.fine = {fx, fy, fz};
        SceneLayerSource layer;
        layer.channel = 0;
        layer.kind = 0;
        layer.priority = 7;
        layer.lit = true;
        layer.animation.resource = *flysResource_;
        layer.animation.fixedFrame = (tick + k + slot) % 3u;
        layer.animation.fixedFrameOffset = reconstruction::AnimationOffset{0, -16};
        entity.layers.push_back(std::move(layer));
        source.entities.push_back(std::move(entity));
      }
    }
  }

  // 3. Authentic Creatures/BodyParts/*.spr tumbling and settled gibs.
  std::uint32_t gibCursor = 0u;
  for (std::size_t idx = 0; idx < bodyPartGibs_.size(); ++idx) {
    if (gibCursor >= effect_slots::kBodyPartGibCap)
      break;
    const auto &gib = bodyPartGibs_[idx];
    const int fx = wrapInt(int(std::lround(gib.x)), spanFx);
    const int fy = wrapInt(int(std::lround(gib.y)), spanFy);
    const int fz = std::clamp(int(std::lround(gib.z)), 0, maxFz);
    const int cx = std::clamp(fx / 32, 0, dims.x - 1);
    const int cy = std::clamp(fy / 32, 0, dims.y - 1);
    const int cz = std::clamp(int(std::lround(gib.groundZ)) / 16, 0, dims.z - 1);
    if (cellVis(cx, cy) == 0u)
      continue;
    const std::uint32_t frame =
        gib.settled ? (gib.partIndex * 9u + 8u)
                    : (gib.partIndex * 9u + ((gib.ageTicks + gib.partIndex) % 8u));
    SceneEntitySource entity;
    entity.identity = {game::Family::missileEffect,
                       effect_slots::kBodyPartGibBase + gibCursor++, 1u};
    entity.type = 0x32u;
    entity.owner = -1;
    entity.health = 100;
    entity.visible.fill(true);
    entity.requiresLightAdmission = false;
    entity.projectEffectFromCell = false;
    entity.cell = {cx, cy, cz};
    entity.fine = {fx, fy, fz};
    SceneLayerSource layer;
    layer.channel = 0;
    layer.kind = 0;
    layer.priority = gib.settled ? 2 : 7;
    layer.lit = true;
    if (!gib.settled) {
      layer.emitGroundShadow = true;
      layer.shadowOffsetY = std::max(0, fz - int(std::lround(gib.groundZ)));
    }
    layer.animation.resource = gib.resource;
    layer.animation.fixedFrame = frame;
    layer.animation.fixedFrameOffset = reconstruction::AnimationOffset{0, -16};
    entity.layers.push_back(std::move(layer));
    source.entities.push_back(std::move(entity));
  }

  // 4. Authentic Sprites/selcur.spr animated ground order beacon & ground-spell aim preview.
  if (selcurResource_) {
    auto emitSelcur = [&](std::uint32_t slotId, game::Point cell, std::uint32_t frame) {
      const int cx = std::clamp(cell.x, 0, dims.x - 1);
      const int cy = std::clamp(cell.y, 0, dims.y - 1);
      const int cz = std::clamp(cell.z, 0, dims.z - 1);
      if (cellVis(cx, cy) == 0u)
        return;
      SceneEntitySource entity;
      entity.identity = {game::Family::missileEffect, slotId, 1u};
      entity.type = 0x33u;
      entity.owner = -1;
      entity.visible.fill(true);
      entity.requiresLightAdmission = false;
      entity.projectEffectFromCell = false;
      entity.cell = {cx, cy, cz};
      entity.fine = {cx * 32 + 16, cy * 32 + 16, std::clamp(cz * 16 + 4, 0, maxFz)};
      SceneLayerSource layer;
      layer.channel = 0;
      layer.kind = 0;
      layer.priority = 7;
      layer.lit = false;
      layer.animation.resource = *selcurResource_;
      layer.animation.fixedFrame = frame;
      layer.animation.fixedFrameOffset = reconstruction::AnimationOffset{0, -16};
      entity.layers.push_back(std::move(layer));
      source.entities.push_back(std::move(entity));
    };
    if (groundOrderBeacon_.active) {
      emitSelcur(effect_slots::kSelcurBase + 0u, groundOrderBeacon_.cell,
                 groundOrderBeacon_.ageTicks % 14u);
    }
    if (hoveredGroundTarget_) {
      emitSelcur(effect_slots::kSelcurBase + 1u, *hoveredGroundTarget_, (tick / 2u) % 14u);
    }
  }
}

void EncounterScene::stepHermesVisual(const command_session::model::Extent &dims) {
  if (hermesVisual_.phase == HermesVisualState::Phase::inactive)
    return;
  hermesVisual_.prevFineX = hermesVisual_.fineX;
  hermesVisual_.prevFineY = hermesVisual_.fineY;
  hermesVisual_.prevFineZ = hermesVisual_.fineZ;
  ++hermesVisual_.animTicks;
  const int maxFineX = std::max(0, dims.x * 32 - 1);
  const int maxFineY = std::max(0, dims.y * 32 - 1);
  const int maxFineZ = std::max(0, dims.z * 16 - 16);
  const int departTopZ = std::min(maxFineZ, hermesVisual_.groundFineZ + 176);
  switch (hermesVisual_.phase) {
  case HermesVisualState::Phase::descending: {
    // Swoop diagonally from the upper sky directly down onto the ground tile.
    auto approach = [](int cur, int tgt, int step) {
      if (cur < tgt)
        return std::min(tgt, cur + step);
      if (cur > tgt)
        return std::max(tgt, cur - step);
      return tgt;
    };
    hermesVisual_.fineX = approach(hermesVisual_.fineX, hermesVisual_.targetFineX, 8);
    hermesVisual_.fineY = approach(hermesVisual_.fineY, hermesVisual_.targetFineY, 6);
    hermesVisual_.fineZ = approach(hermesVisual_.fineZ, hermesVisual_.groundFineZ, 9);
    if (hermesVisual_.fineX == hermesVisual_.targetFineX &&
        hermesVisual_.fineY == hermesVisual_.targetFineY &&
        hermesVisual_.fineZ <= hermesVisual_.groundFineZ) {
      hermesVisual_.fineZ = hermesVisual_.groundFineZ;
      hermesVisual_.worldFacing = 5u; // Perched facing camera/player (Chaos.exe 0x56781b)
      hermesVisual_.phase = HermesVisualState::Phase::perched;
    }
    break;
  }
  case HermesVisualState::Phase::perched:
    // Landed squarely on the ground/pedestal (zero mid-air hovering or bobbing).
    hermesVisual_.fineX = hermesVisual_.targetFineX;
    hermesVisual_.fineY = hermesVisual_.targetFineY;
    hermesVisual_.fineZ = hermesVisual_.groundFineZ;
    break;
  case HermesVisualState::Phase::departing:
    // Authentic Chaos.exe 0x5683ac..0x56858d post-dialogue takeoff:
    // beat wings and fly diagonally up and away into the sky until off-screen.
    ++hermesVisual_.departTicks;
    hermesVisual_.worldFacing = 1u; // Flying away toward NE sky
    hermesVisual_.fineX = std::clamp(hermesVisual_.fineX + 10, 0, maxFineX);
    hermesVisual_.fineY = std::clamp(hermesVisual_.fineY - 8, 0, maxFineY);
    hermesVisual_.fineZ = std::min(maxFineZ, hermesVisual_.fineZ + 7);
    if (hermesVisual_.fineZ >= departTopZ || hermesVisual_.departTicks >= 30u)
      hermesVisual_.phase = HermesVisualState::Phase::inactive;
    break;
  case HermesVisualState::Phase::inactive:
    break;
  }
}

void EncounterScene::stepDialogueVisualsOnly() {
  if (!hasActiveHermesVisual())
    return;
  const auto &c = committed();
  stepHermesVisual(c.world.dimensions);
  publishState(c, 1.0);
}

void EncounterScene::applyDialogueFocus(const encounter::MissionDialogueRecord &dlg) {
  if (dialogueFocus_.active && dialogueFocus_.eventId == dlg.eventId)
    return;
  const auto &c = committed();
  const auto dims = c.world.dimensions;
  const int localOwner =
      (c.world.localOwner >= 0 && c.world.localOwner < 8) ? c.world.localOwner : 0;
  std::optional<game::Point> targetCell;
  // Exact Chaos.exe 0x00567cfb..0x00567dc8: when TutorialCommand == CREATURE_SELECTED
  // and TutorialSelected is set (e.g. Level 1 EVENT_31 "Select Zombie"), override the
  // speech focus to the player's actual living creature of that species rather than a
  // hardcoded map tile so the speech tail points directly at the summoned creature.
  if (dlg.action.tutorialSelected && !dlg.action.tutorialCommand.empty()) {
    std::string cmdUpper = dlg.action.tutorialCommand;
    for (char &ch : cmdUpper)
      ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    if (cmdUpper == "CREATURE_SELECTED" && *dlg.action.tutorialSelected >= 0) {
      const auto wantedSpecies = static_cast<std::uint32_t>(*dlg.action.tutorialSelected);
      for (const auto &actor : c.world.creatures) {
        if (actor.ai.active && actor.ai.health > 0 && actor.ai.owner == localOwner &&
            actor.ai.type == wantedSpecies) {
          const auto p = actor.ai.position;
          targetCell = game::Point{p.x, p.y, p.z};
          break;
        }
      }
    }
  }
  if (!targetCell && dlg.action.resolvedLocation && mission_) {
    const auto arena =
        mission_->config().coordTransform.toArena(*dlg.action.resolvedLocation, dims.z);
    targetCell = game::Point{arena.x, arena.y, arena.z};
  } else if (!targetCell && !dlg.action.speakingCharacter.empty() && mission_) {
    if (const auto *act = mission_->findActor(dlg.action.speakingCharacter)) {
      if (act->slot < c.world.creatures.size() && c.world.creatures[act->slot].ai.active) {
        const auto p = c.world.creatures[act->slot].ai.position;
        targetCell = game::Point{p.x, p.y, p.z};
      }
    }
  }
  if (!dialogueFocus_.active && scene_) {
    dialogueFocus_.savedCamera = scene_->camera();
    dialogueFocus_.hasSavedCamera = true;
  }
  dialogueFocus_.active = true;
  dialogueFocus_.eventId = dlg.eventId;
  dialogueFocus_.illuminate = dlg.action.illuminate;
  dialogueFocus_.dontScrollBack = dlg.action.dontScrollBack;
  dialogueFocus_.speakerName =
      dlg.action.speakerName.empty() ? dlg.action.speakingCharacter : dlg.action.speakerName;
  const std::string lowerSpeaker = [&] {
    std::string s = dialogueFocus_.speakerName;
    for (char &ch : s)
      ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
  }();
  const bool speakerIsHermes =
      (lowerSpeaker.find("hermes") != std::string::npos) || dlg.action.hermesAtCharacter;
  dialogueFocus_.isHermes = speakerIsHermes && !dlg.action.disembodied;
  dialogueFocus_.hermesWait = dlg.action.hermesWait;
  if (targetCell && dims.x > 0 && dims.y > 0) {
    dialogueFocus_.speakerCell = {
        std::clamp(targetCell->x, 0, dims.x - 1),
        std::clamp(targetCell->y, 0, dims.y - 1),
        std::clamp(targetCell->z, 0, std::max(0, dims.z - 1))};
    centerCameraOnCell(dialogueFocus_.speakerCell);
  } else if (!c.world.creatures.empty()) {
    unsigned focusSlot = 0u;
    if (c.native.wizards && unsigned(localOwner) < c.native.wizards->controllers.size() &&
        c.native.wizards->controllers[unsigned(localOwner)].actor < c.world.creatures.size()) {
      focusSlot = c.native.wizards->controllers[unsigned(localOwner)].actor;
    }
    const auto p = c.world.creatures[focusSlot].ai.position;
    dialogueFocus_.speakerCell = {p.x, p.y, p.z};
  }
  if (dialogueFocus_.isHermes && hermesAnimData_) {
    const int maxFineX = std::max(0, dims.x * 32 - 1);
    const int maxFineY = std::max(0, dims.y * 32 - 1);
    const int maxFineZ = std::max(0, dims.z * 16 - 16);
    const int tgtX = std::clamp(dialogueFocus_.speakerCell.x * 32 + 16, 0, maxFineX);
    const int tgtY = std::clamp(dialogueFocus_.speakerCell.y * 32 + 16, 0, maxFineY);
    const int groundZ = std::clamp(dialogueFocus_.speakerCell.z * 16, 0, maxFineZ);
    const int skyZ = std::clamp(groundZ + 108, groundZ, maxFineZ);
    const bool alreadyNearTarget =
        hermesVisual_.phase != HermesVisualState::Phase::inactive &&
        std::max(std::abs(hermesVisual_.targetCell.x - dialogueFocus_.speakerCell.x),
                 std::abs(hermesVisual_.targetCell.y - dialogueFocus_.speakerCell.y)) <= 2;
    hermesVisual_.targetCell = dialogueFocus_.speakerCell;
    hermesVisual_.targetFineX = tgtX;
    hermesVisual_.targetFineY = tgtY;
    hermesVisual_.groundFineZ = groundZ;
    hermesVisual_.departTicks = 0u;
    hermesVisual_.waitAfterDismiss = dlg.action.hermesWait;
    if (alreadyNearTarget) {
      if (hermesVisual_.phase == HermesVisualState::Phase::departing) {
        hermesVisual_.phase = HermesVisualState::Phase::descending;
        hermesVisual_.worldFacing = 3u;
      } else if (hermesVisual_.phase == HermesVisualState::Phase::perched) {
        hermesVisual_.fineX = tgtX;
        hermesVisual_.fineY = tgtY;
        hermesVisual_.fineZ = groundZ;
        hermesVisual_.prevFineX = tgtX;
        hermesVisual_.prevFineY = tgtY;
        hermesVisual_.prevFineZ = groundZ;
        hermesVisual_.worldFacing = 5u;
      }
    } else {
      hermesVisual_.phase = HermesVisualState::Phase::descending;
      hermesVisual_.fineX = std::clamp(tgtX - 96, 0, maxFineX);
      hermesVisual_.fineY = std::clamp(tgtY - 72, 0, maxFineY);
      hermesVisual_.fineZ = skyZ;
      hermesVisual_.prevFineX = hermesVisual_.fineX;
      hermesVisual_.prevFineY = hermesVisual_.fineY;
      hermesVisual_.prevFineZ = hermesVisual_.fineZ;
      hermesVisual_.worldFacing = 3u; // Swooping in from NW toward target
    }
  } else if (hermesVisual_.phase != HermesVisualState::Phase::inactive &&
             hermesVisual_.phase != HermesVisualState::Phase::departing) {
    hermesVisual_.phase = HermesVisualState::Phase::departing;
    hermesVisual_.departTicks = 0u;
    hermesVisual_.waitAfterDismiss = false;
  }
  // Force PE32 light grid refresh so Illuminate = True lights up SpeechLocation immediately.
  if (dialogueFocus_.illuminate)
    pe32LightSeeded_ = false;
  publishState(c);
}

void EncounterScene::showOpeningHermesDialogue() {
  if (!hermesAnimData_)
    return;
  const auto &c = committed();
  const auto dims = c.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0 || c.world.creatures.empty())
    return;
  const int localOwner =
      (c.world.localOwner >= 0 && c.world.localOwner < 8) ? c.world.localOwner : 0;
  unsigned wizSlot = 0u;
  if (c.native.wizards && unsigned(localOwner) < c.native.wizards->controllers.size() &&
      c.native.wizards->controllers[unsigned(localOwner)].actor < c.world.creatures.size()) {
    wizSlot = c.native.wizards->controllers[unsigned(localOwner)].actor;
  }
  const auto wizPos = c.world.creatures[wizSlot].ai.position;
  // Perch Hermes landed on the ground immediately beside Cornelius so clicking OK
  // makes him lift off and fly away cleanly in view of the player.
  const game::Point perchCell{
      std::clamp(wizPos.x + 1, 0, dims.x - 1),
      std::clamp(wizPos.y + 1, 0, dims.y - 1),
      std::clamp(wizPos.z, 0, dims.z - 1)};
  dialogueFocus_ = {};
  dialogueFocus_.active = true;
  dialogueFocus_.isHermes = true;
  dialogueFocus_.speakerName = "Hermes";
  dialogueFocus_.speakerCell = perchCell;
  dialogueFocus_.dontScrollBack = true;

  const int maxFineX = std::max(0, dims.x * 32 - 1);
  const int maxFineY = std::max(0, dims.y * 32 - 1);
  const int maxFineZ = std::max(0, dims.z * 16 - 16);
  const int tgtX = std::clamp(perchCell.x * 32 + 16, 0, maxFineX);
  const int tgtY = std::clamp(perchCell.y * 32 + 16, 0, maxFineY);
  const int groundZ = std::clamp(perchCell.z * 16, 0, maxFineZ);
  hermesVisual_.targetCell = perchCell;
  hermesVisual_.targetFineX = tgtX;
  hermesVisual_.targetFineY = tgtY;
  hermesVisual_.groundFineZ = groundZ;
  hermesVisual_.fineX = tgtX;
  hermesVisual_.fineY = tgtY;
  hermesVisual_.fineZ = groundZ;
  hermesVisual_.prevFineX = tgtX;
  hermesVisual_.prevFineY = tgtY;
  hermesVisual_.prevFineZ = groundZ;
  hermesVisual_.worldFacing = 5u;
  hermesVisual_.departTicks = 0u;
  hermesVisual_.waitAfterDismiss = false;
  hermesVisual_.phase = HermesVisualState::Phase::perched;
  publishState(c);
}

void EncounterScene::clearDialogueFocus(bool allowRestoreCamera) {
  if (!dialogueFocus_.active)
    return;
  const bool restoreCam =
      allowRestoreCamera && dialogueFocus_.hasSavedCamera && !dialogueFocus_.dontScrollBack;
  const auto saved = dialogueFocus_.savedCamera;
  const bool wasIlluminated = dialogueFocus_.illuminate;
  dialogueFocus_ = {};
  if (hermesVisual_.phase != HermesVisualState::Phase::inactive) {
    if (hermesVisual_.waitAfterDismiss) {
      hermesVisual_.fineX = hermesVisual_.targetFineX;
      hermesVisual_.fineY = hermesVisual_.targetFineY;
      hermesVisual_.fineZ = hermesVisual_.groundFineZ;
      hermesVisual_.worldFacing = 5u;
      hermesVisual_.phase = HermesVisualState::Phase::perched;
    } else {
      hermesVisual_.phase = HermesVisualState::Phase::departing;
      hermesVisual_.departTicks = 0u;
      hermesVisual_.worldFacing = 1u;
    }
  }
  if (wasIlluminated)
    pe32LightSeeded_ = false;
  if (restoreCam && scene_) {
    scene_->setCamera(saved);
  }
  publishState(committed());
}
} // namespace mnm::scene
