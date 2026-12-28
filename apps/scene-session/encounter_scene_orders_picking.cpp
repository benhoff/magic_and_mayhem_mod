#include "encounter_scene.hpp"
#include "../command-session/native_geometry.hpp"
#include "../native-encounter/encounter_combat_api.hpp"
#include "../../reconstruction/rendering/terrain_camera.hpp"
#include <algorithm>
#include <cmath>
#include <iterator>
#include <stdexcept>

namespace mnm::scene {
namespace {
const command_session::model::AutonomousCreature *
liveCreature(const game::World &world, const command_session::Continuation &state,
             SceneIdentity identity) {
  const auto *entity = world.find({identity.slot, identity.generation});
  if (!entity || identity.family != game::Family::creature ||
      entity->family != identity.family)
    return nullptr;
  const auto &actor = state.world.creatures.at(identity.slot);
  return actor.ai.active && actor.ai.health > 0 ? &actor : nullptr;
}

const command_session::model::AutonomousCreature *
liveCreatureInSlots(const std::vector<game::Slot> &slots,
                    const command_session::Continuation &state, SceneIdentity identity) {
  if (identity.family != game::Family::creature || identity.slot >= slots.size() ||
      identity.slot >= state.world.creatures.size())
    return nullptr;
  const auto &slot = slots[identity.slot];
  if (!slot.entity || slot.generation != identity.generation ||
      slot.entity->family != game::Family::creature)
    return nullptr;
  const auto &actor = state.world.creatures[identity.slot];
  return actor.ai.active && actor.ai.health > 0 ? &actor : nullptr;
}
} // namespace

bool EncounterScene::selectable(SceneIdentity identity) const {
  const auto &state = committed();
  if (mission_)
    return liveCreatureInSlots(mission_->session().slots(), state, identity) != nullptr;
  return liveCreature(simulation_.worldView(), state, identity) != nullptr;
}

std::optional<EncounterOrders> EncounterScene::ordersFor(SceneIdentity identity) const {
  const auto &state = committed();
  const auto *actor = mission_ ? liveCreatureInSlots(mission_->session().slots(), state, identity)
                               : liveCreature(simulation_.worldView(), state, identity);
  if (!actor || state.native.tick != tick_)
    return {};

  const auto describe = [&](unsigned kind, command_session::model::Cell cell,
                            int target) -> std::optional<EncounterOrderTarget> {
    if (kind == 2)
      return game::Point{cell.x, cell.y, cell.z};
    if (kind == 3 && target >= 0 && std::size_t(target) < state.generations.size()) {
      const game::Handle handle{unsigned(target), state.generations.at(target)};
      if (mission_) {
        const auto &slots = mission_->session().slots();
        if (handle.slot < slots.size() && slots[handle.slot].entity &&
            slots[handle.slot].generation == handle.generation &&
            slots[handle.slot].entity->family == game::Family::creature) {
          return SceneIdentity{game::Family::creature, handle.slot, handle.generation};
        }
      } else if (const auto *entity = simulation_.worldView().find(handle);
                 entity && entity->family == game::Family::creature) {
        return SceneIdentity{entity->family, handle.slot, handle.generation};
      }
    }
    return {};
  };

  EncounterOrders result;
  const auto &ai = actor->ai;
  result.active = describe(ai.pending, actor->destination, ai.target);
  result.pending = result.active.has_value();
  if (!result.pending)
    result.active = describe(ai.behavior, actor->destination, ai.target);

  const auto &execution = state.execution.at(identity.slot);
  const auto &queue = execution.orders;
  if (execution.follow >= 0) {
    const auto slot = unsigned(execution.follow);
    SceneIdentity ward{game::Family::creature, slot, state.generations.at(slot)};
    if (selectable(ward))
      result.guard = ward;
  }
  result.patrol = queue.size() == 2 && queue.front().kind == 2 && queue.back().kind == 2 &&
                  (execution.queuedFlag || queue.front().repeat);
  const auto current = std::find_if(queue.begin(), queue.end(), [&](const auto &order) {
    return execution.orderCursor == order.serial;
  });
  // The cursor names the active queue record, which is displayed above.
  for (auto next = current == queue.end() ? queue.begin() : std::next(current);
       next != queue.end(); ++next) {
    if (const auto order = describe(next->kind, next->destination, next->target))
      result.queued.push_back(*order);
  }
  return result;
}

std::optional<game::Point> EncounterScene::requestMove(SceneIdentity identity,
                                                        int x, int y) {
  const auto point = pickedStand(x, y);
  if (!point || !selectable(identity))
    return {};
  clearDestructibleTargets({identity});
  if (mission_) {
    if (!mission_->movePlayerGroup({{identity.slot, identity.generation}}, *point,
                                   encounter::Formation::line, false, false))
      return {};
    triggerGroundOrderBeacon(*point);
    return point;
  }
  if (!encounter::moveGroup(simulation_, *profile_, {{identity.slot, identity.generation}},
                            *point, encounter::Formation::line, false, false))
    return {};
  current_.reset();
  triggerGroundOrderBeacon(*point);
  return point;
}

std::optional<game::Point> EncounterScene::pickedStand(int x, int y) const {
  if (x < manifest_.viewport.left || x >= manifest_.viewport.right ||
      y < manifest_.viewport.top || y >= manifest_.viewport.bottom)
    return {};
  const auto &state = committed();
  if (state.native.tick != tick_)
    return {};
  const auto pick = frame_.pickSnapshot
                        ? scene_->pickScene(frame_, x, y).ground
                        : scene_->pickGround(frame_, x, y).ground;
  if (!pick)
    return {};
  const auto d = state.world.dimensions;
  if (d.x <= 0 || d.y <= 0 || d.z <= 0)
    return {};
  game::Point cell{int(pick->column % unsigned(d.x)), int(pick->row % unsigned(d.y)),
                   int(pick->layer)};
  if (cell.z < 0 || cell.z >= d.z)
    return {};
  const auto index = (std::size_t(cell.z) * d.y + cell.y) * d.x + cell.x;
  // A full-height terrain tile supports a stand one cell above the hit.
  if (profile_->terrain.at(state.native.cells.at(index).kind).classification_94 == 16)
    ++cell.z;
  return cell;
}

bool EncounterScene::requestAttack(SceneIdentity attacker, SceneIdentity target) {
  return orderAttack(attacker, target, false);
}

std::optional<SceneIdentity> EncounterScene::queueAttack(SceneIdentity attacker,
                                                         int x, int y) {
  const auto target = scene_->pickActor(frame_, x, y);
  return target && orderAttack(attacker, *target, true) ? target : std::nullopt;
}

bool EncounterScene::orderAttack(SceneIdentity attacker, SceneIdentity target,
                                 bool queued) {
  if (!selectable(attacker) || !selectable(target) || committed().native.tick != tick_)
    return false;
  if (!queued)
    clearDestructibleTargets({attacker});
  if (mission_) {
    return mission_->targetPlayerGroup({{attacker.slot, attacker.generation}},
                                       {target.slot, target.generation}, queued, false);
  }
  if (!encounter::targetGroup(simulation_, {{attacker.slot, attacker.generation}},
                              {target.slot, target.generation}, queued, false))
    return false;
  current_.reset();
  return true;
}

std::optional<EncounterOrderTarget>
EncounterScene::requestOrder(SceneIdentity actor, int x, int y, bool queued) {
  return requestGroup({actor}, x, y, encounter::Formation::line,
                      encounter::Directive::automatic, queued);
}

std::optional<EncounterOrderTarget>
EncounterScene::requestGroup(const std::vector<SceneIdentity> &members, int x, int y,
                             encounter::Formation formation, encounter::Directive directive,
                             bool queued) {
  using encounter::Directive;
  const auto &state = committed();
  if (members.empty() || state.native.tick != tick_)
    return {};
  std::vector<game::Handle> group;
  for (auto id : members) {
    if (!selectable(id))
      return {};
    group.push_back({id.slot, id.generation});
  }
  if (const auto target = scene_->pickActor(frame_, x, y)) {
    if (directive == Directive::patrol || !selectable(*target))
      return {};
    if (!queued)
      clearDestructibleTargets(members);
    if (mission_) {
      if (!mission_->targetPlayerGroup(group, {target->slot, target->generation}, queued,
                                       directive == Directive::guard))
        return {};
      return *target;
    }
    if (!encounter::targetGroup(simulation_, group, {target->slot, target->generation},
                                queued, directive == Directive::guard))
      return {};
    current_.reset();
    return *target;
  }

  // Interactive open mission portal, door, or world-object click.
  // When both a collectible/interactive world object and an open portal match
  // the pointer, disambiguate via exact ground column and screen proximity
  // (breaking ties in favor of the world object so pickups beside or on a
  // portal can be collected without prematurely triggering portal exit).
  if (directive != Directive::guard && directive != Directive::patrol) {
    const auto portalHit = pickPortal(x, y);
    const auto objHit = pickWorldObject(x, y);
    const bool preferObjOverPortal =
        objHit.has_value() &&
        (!portalHit.has_value() || prefersWorldObjectOverPortal(x, y, *objHit, *portalHit));

    if (portalHit && !preferObjOverPortal) {
      game::Point goal{portalHit->arenaPosition.x, portalHit->arenaPosition.y,
                       portalHit->arenaPosition.z};
      if (mission_) {
        if (const auto entry = mission_->resolvePortalEntryStand(*portalHit))
          goal = {entry->x, entry->y, entry->z};
        else if (const auto stand = resolveStandAtColumn(goal.x, goal.y))
          goal = *stand;
        if (!queued)
          clearDestructibleTargets(members);
        if (!mission_->movePlayerGroup(std::move(group), goal, formation, queued, false))
          return {};
        return goal;
      }
    }

    // Interactive door / gate click: toggle immediately if already adjacent,
    // otherwise move to the nearest walkable stand beside the doorway and toggle on arrival.
    if (mission_ && !preferObjOverPortal) {
      if (const auto door = pickDoor(x, y); door && door->state != game::DoorState::destroyed) {
        return requestGroupInteractDoor(members, door->id, formation, queued);
      }
    }

    // Interactive world object or map item click (chest, mana shard, ingredient,
    // talisman, food, or destructible crate/barrel).
    if (objHit) {
      const auto &obj = objHit;
      if (obj->destructible && obj->source == EncounterWorldObjectSource::worldObject)
        return requestGroupAttackWorldObject(members, obj->id, formation, queued);
      const auto resolved =
          resolveInteractionStand(state, members.front().slot, obj->position, obj->destructible);
      const game::Point goal = resolved ? *resolved : obj->position;
      if (!queued)
        clearDestructibleTargets(members);
      bool moved = false;
      if (mission_) {
        moved = mission_->movePlayerGroup(std::move(group), goal, formation, queued, false);
      } else {
        moved = encounter::moveGroup(simulation_, *profile_, std::move(group), goal, formation,
                                     queued, false);
        if (moved)
          current_.reset();
      }
      if (!moved)
        return {};
      return goal;
    }
  }

  const auto point = pickedStand(x, y);
  if (!point || directive == Directive::guard)
    return {};
  if (!queued)
    clearDestructibleTargets(members);
  if (mission_) {
    if (!mission_->movePlayerGroup(std::move(group), *point, formation, queued,
                                   directive == Directive::patrol))
      return {};
    triggerGroundOrderBeacon(*point);
    return *point;
  }
  if (!encounter::moveGroup(simulation_, *profile_, std::move(group), *point,
                            formation, queued, directive == Directive::patrol))
    return {};
  current_.reset();
  triggerGroundOrderBeacon(*point);
  return *point;
}

std::optional<game::Point> EncounterScene::resolveStandAtColumn(int column, int row) const {
  const auto &state = committed();
  const auto d = state.world.dimensions;
  if (column < 0 || column >= d.x || row < 0 || row >= d.y || state.native.tick != tick_)
    return {};
  for (int z = d.z - 1; z >= 0; --z) {
    const auto index = (std::size_t(z) * d.y + std::size_t(row)) * d.x + std::size_t(column);
    const auto kind = state.native.cells.at(index).kind;
    if (kind == 0)
      continue;
    int standZ = z;
    if (profile_->terrain.at(kind).classification_94 == 16 && standZ + 1 < d.z)
      ++standZ;
    return game::Point{column, row, standZ};
  }
  return {};
}

std::optional<game::Point> EncounterScene::requestGroupInteractDoor(
    const std::vector<SceneIdentity> &members, std::uint32_t doorId,
    encounter::Formation formation, bool queued) {
  const auto &state = committed();
  if (!mission_ || members.empty() || state.native.tick != tick_)
    return {};
  std::vector<game::Handle> group;
  for (auto id : members) {
    if (!selectable(id))
      return {};
    group.push_back({id.slot, id.generation});
  }
  const auto *door = mission_->doors().findDoor(doorId);
  if (!door || door->state == game::DoorState::destroyed)
    return {};
  if (!queued)
    clearDestructibleTargets(members);
  const game::Point doorCenter{(door->minCorner.x + door->maxCorner.x) / 2,
                               (door->minCorner.y + door->maxCorner.y) / 2,
                               door->minCorner.z};
  for (const auto &id : members) {
    if (id.slot < state.world.creatures.size()) {
      const auto &pos = state.world.creatures[id.slot].ai.position;
      const int dxy = door->distanceXY({pos.x, pos.y, pos.z});
      const int dz = std::abs(pos.z - door->minCorner.z);
      if (dxy <= 1 && dz <= 2 + std::max(0, door->tileHeight)) {
        (void)mission_->interactDoor(door->id, id.slot);
        publishState(mission_->continuation());
        return doorCenter;
      }
    }
  }
  const auto &leadPos = state.world.creatures[members.front().slot].ai.position;
  const auto stand = mission_->resolveDoorInteractionStand(*door, leadPos);
  const game::Point goal = stand ? game::Point{stand->x, stand->y, stand->z} : doorCenter;
  if (!mission_->movePlayerGroup(std::move(group), goal, formation, queued, false))
    return {};
  for (const auto &id : members)
    pendingDoorTargets_[id.slot] = door->id;
  return goal;
}

std::optional<game::Point> EncounterScene::requestGroupAttackWorldObject(
    const std::vector<SceneIdentity> &members, unsigned objectId,
    encounter::Formation formation, bool queued) {
  const auto &state = committed();
  if (members.empty() || state.native.tick != tick_ ||
      objectId >= state.native.worldObjects.size()) {
    return {};
  }
  const auto &obj = state.native.worldObjects[objectId];
  if (!obj.active || obj.category != command_session::NativeWorldObjectKind::destructible)
    return {};
  std::vector<game::Handle> group;
  for (auto id : members) {
    if (!selectable(id))
      return {};
    group.push_back({id.slot, id.generation});
  }
  const game::Point objPos{obj.position.x, obj.position.y, obj.position.z};
  const auto resolved = resolveInteractionStand(state, members.front().slot, objPos, true);
  const game::Point goal = resolved ? *resolved : objPos;
  if (!queued)
    clearDestructibleTargets(members);

  bool anyAlreadyAdjacent = false;
  const auto d = state.world.dimensions;
  auto wrappedAbs = [](int a, int b, int span) {
    int delta = std::abs(a - b);
    return span > 0 ? std::min(delta, span - delta) : delta;
  };
  for (const auto &id : members) {
    if (id.slot < state.world.creatures.size()) {
      const auto &pos = state.world.creatures[id.slot].ai.position;
      const int dxy = std::max(wrappedAbs(pos.x, objPos.x, d.x),
                               wrappedAbs(pos.y, objPos.y, d.y));
      const int dz = std::abs(pos.z - objPos.z);
      if (dxy <= 1 && dz <= 2)
        anyAlreadyAdjacent = true;
    }
  }

  bool moved = false;
  if (mission_) {
    moved = mission_->movePlayerGroup(std::move(group), goal, formation, queued, false);
  } else {
    moved = encounter::moveGroup(simulation_, *profile_, std::move(group), goal, formation,
                                 queued, false);
    if (moved)
      current_.reset();
  }
  if (!moved && !anyAlreadyAdjacent)
    return {};
  for (const auto &id : members)
    pendingDestructibleTargets_[id.slot] = PendingDestructibleTarget{objectId, 0u};
  return goal;
}

std::optional<game::Point> EncounterScene::requestGroupAtCell(
    const std::vector<SceneIdentity> &members, game::Point cell, encounter::Formation formation,
    encounter::Directive directive, bool queued, bool exactCell) {
  using encounter::Directive;
  const auto &state = committed();
  if (members.empty() || state.native.tick != tick_ || directive == Directive::guard)
    return {};
  std::vector<game::Handle> group;
  for (auto id : members) {
    if (!selectable(id))
      return {};
    group.push_back({id.slot, id.generation});
  }
  game::Point target = cell;
  bool useExact = false;
  if (exactCell) {
    const auto d = state.world.dimensions;
    if (cell.x >= 0 && cell.x < d.x && cell.y >= 0 && cell.y < d.y &&
        cell.z >= 1 && cell.z < d.z) {
      const std::size_t idx =
          (std::size_t(cell.z) * std::size_t(d.y) + std::size_t(cell.y)) *
              std::size_t(d.x) +
          std::size_t(cell.x);
      if (idx < state.native.cells.size()) {
        const auto kind = state.native.cells[idx].kind;
        useExact = (kind == 0u ||
                    (profile_ && kind < profile_->terrain.size() &&
                     profile_->terrain[kind].classification_94 != 16));
      }
    }
  }
  if (!useExact) {
    const auto stand = resolveStandAtColumn(cell.x, cell.y);
    target = stand ? *stand : cell;
  }
  if (!queued)
    clearDestructibleTargets(members);
  if (mission_) {
    if (!mission_->movePlayerGroup(std::move(group), target, formation, queued,
                                   directive == Directive::patrol))
      return {};
    triggerGroundOrderBeacon(target);
    return target;
  }
  if (!encounter::moveGroup(simulation_, *profile_, std::move(group), target, formation, queued,
                            directive == Directive::patrol))
    return {};
  current_.reset();
  triggerGroundOrderBeacon(target);
  return target;
}

bool EncounterScene::requestGroupTarget(const std::vector<SceneIdentity> &members,
                                        SceneIdentity target, bool queued, bool guard) {
  if (members.empty() || committed().native.tick != tick_ || !selectable(target))
    return false;
  std::vector<game::Handle> group;
  group.reserve(members.size());
  for (auto id : members) {
    if (!selectable(id))
      return false;
    group.push_back({id.slot, id.generation});
  }
  if (mission_) {
    return mission_->targetPlayerGroup(group, {target.slot, target.generation}, queued, guard);
  }
  if (!encounter::targetGroup(simulation_, group, {target.slot, target.generation}, queued, guard))
    return false;
  current_.reset();
  return true;
}

bool EncounterScene::stopGroup(const std::vector<SceneIdentity> &members) {
  if (members.empty() || committed().native.tick != tick_)
    return false;
  clearDestructibleTargets(members);
  if (mission_) {
    std::vector<game::Handle> group;
    group.reserve(members.size());
    for (auto id : members)
      group.push_back({id.slot, id.generation});
    return mission_->stopPlayerGroup(group);
  }
  const auto &state = committed();
  const int localOwner =
      (state.world.localOwner >= 0 && state.world.localOwner < 8) ? state.world.localOwner : 0;
  return stopGroupForOwner(members, localOwner);
}

bool EncounterScene::stopGroupForOwner(const std::vector<SceneIdentity> &members, int owner) {
  if (members.empty() || committed().native.tick != tick_ || owner < 0 || owner >= 8)
    return false;
  clearDestructibleTargets(members);
  const auto &state = committed();
  auto candidate = simulation_;
  for (auto id : members) {
    if (!selectable(id) || state.world.creatures.at(id.slot).ai.owner != owner)
      return false;
    candidate.command({{id.slot, id.generation}, game::CreatureOrderKind::clear, {}, {}});
  }
  simulation_ = std::move(candidate);
  current_.reset();
  return true;
}

render::Pe32IsoCamera EncounterScene::pe32IsoCamera() const {
  const auto &tc = scene_->camera();
  render::Pe32IsoCamera cam;
  cam.viewLeft = tc.f11;
  // TerrainCamera.f15 aligns with the tile's top diamond vertex while Pe32IsoCamera
  // adds the +16 half-tile center bias in camSubX/Y; adding +16 to viewTop yields
  // exact pixel-for-pixel agreement with TerrainViewProjection across rotations 0..3.
  cam.viewTop = tc.f15 + 16;
  cam.viewWidth = tc.f51;
  cam.viewHeight = tc.f55;
  cam.rotation = static_cast<std::uint8_t>(tc.view & 3u);
  cam.tileX = tc.column;
  cam.tileY = tc.row;
  cam.tileZ = tc.f41;
  cam.offX = tc.f45;
  cam.offY = tc.f49;
  cam.offZ = tc.f4d;
  cam.selectTolerance = pe32SelectTolerance_;
  return cam;
}

std::optional<SceneIdentity> EncounterScene::pickActor(int x, int y) const {
  const auto identity = scene_->pickActor(frame_, x, y);
  if (!identity || !selectable(*identity))
    return std::nullopt;
  if (identity->family == game::Family::creature && !actorVisibleToLocal(identity->slot))
    return std::nullopt;
  return identity;
}

std::optional<SceneIdentity> EncounterScene::pickActorPe32(int x, int y) const {
  if (const auto exact = pickActor(x, y))
    return exact;
  if (pe32SelectTolerance_ <= 0 ||
      x < manifest_.viewport.left || x >= manifest_.viewport.right ||
      y < manifest_.viewport.top || y >= manifest_.viewport.bottom) {
    return std::nullopt;
  }
  const auto &state = committed();
  if (state.native.tick != tick_)
    return std::nullopt;
  const auto dims = state.world.dimensions;
  if (dims.x <= 0 || dims.x > 128 || dims.y <= 0 || dims.y > 128 || dims.z <= 0 || dims.z > 32)
    return std::nullopt;

  const render::Pe32IsoCamera cam = pe32IsoCamera();
  const render::Pe32ScreenPoint cursor{x, y};
  std::optional<SceneIdentity> best;
  std::int64_t bestDistSq =
      static_cast<std::int64_t>(pe32SelectTolerance_) * pe32SelectTolerance_ + 1;
  for (std::size_t slot = 0; slot < state.world.creatures.size(); ++slot) {
    const auto &c = state.world.creatures[slot];
    if (!c.ai.active || c.ai.health == 0 || slot >= state.generations.size() ||
        state.generations[slot] == 0u) {
      continue;
    }
    const SceneIdentity id{game::Family::creature, static_cast<std::uint32_t>(slot),
                           state.generations[slot]};
    if (!selectable(id) || !actorVisibleToLocal(state, static_cast<unsigned>(slot)))
      continue;
    const auto fine = interpolatedActorFineCenter(id);
    const int subX = fine ? fine->x
                          : (c.finePosition.x != 0 || c.finePosition.y != 0
                                 ? c.finePosition.x
                                 : (c.ai.position.x << render::kPe32IsoSubTileShiftXY) +
                                       render::kPe32IsoTileHalfSubXY);
    const int subY = fine ? fine->y
                          : (c.finePosition.x != 0 || c.finePosition.y != 0
                                 ? c.finePosition.y
                                 : (c.ai.position.y << render::kPe32IsoSubTileShiftXY) +
                                       render::kPe32IsoTileHalfSubXY);
    const int subZ = fine ? fine->z
                          : (c.finePosition.x != 0 || c.finePosition.y != 0
                                 ? c.finePosition.z
                                 : (c.ai.position.z << render::kPe32IsoSubTileShiftZ));
    const auto projected =
        render::pe32ProjectSubTile(cam, subX, subY, subZ, dims.x, dims.y);
    if (!render::pe32IsWithinSelectTolerance(cursor, projected, pe32SelectTolerance_))
      continue;
    const std::int64_t dx = static_cast<std::int64_t>(x) - projected.x;
    const std::int64_t dy = static_cast<std::int64_t>(y) - projected.y;
    const std::int64_t distSq = dx * dx + dy * dy;
    if (distSq < bestDistSq) {
      bestDistSq = distSq;
      best = id;
    }
  }
  return best;
}

std::vector<SceneIdentity>
EncounterScene::visibleSameTypeFriendlyActors(SceneIdentity clicked) const {
  std::vector<SceneIdentity> result;
  if (clicked.family != game::Family::creature || !selectable(clicked))
    return result;
  const auto &state = committed();
  if (clicked.slot >= state.world.creatures.size())
    return result;
  const int localOwner = state.world.localOwner;
  if (localOwner < 0 || localOwner >= 8)
    return result;
  const auto &seed = state.world.creatures[clicked.slot];
  if (!seed.ai.active || seed.ai.health == 0 || seed.ai.owner != localOwner)
    return result;
  const auto dims = state.world.dimensions;
  if (dims.x <= 0 || dims.x > 128 || dims.y <= 0 || dims.y > 128 || dims.z <= 0 || dims.z > 32)
    return result;

  const render::Pe32IsoCamera cam = pe32IsoCamera();
  const auto &vp = manifest_.viewport;
  const auto inViewport = [&](int x, int y) {
    return x >= vp.left && x < vp.right && y >= vp.top && y < vp.bottom;
  };

  result.push_back(clicked);
  const unsigned targetType = seed.ai.type;
  for (std::size_t slot = 0; slot < state.world.creatures.size(); ++slot) {
    if (slot == clicked.slot || slot >= state.generations.size() || state.generations[slot] == 0u)
      continue;
    const auto &c = state.world.creatures[slot];
    if (!c.ai.active || c.ai.health == 0 || c.ai.owner != localOwner || c.ai.type != targetType)
      continue;
    const SceneIdentity id{game::Family::creature, static_cast<std::uint32_t>(slot),
                           state.generations[slot]};
    if (!selectable(id))
      continue;
    const auto fine = interpolatedActorFineCenter(id);
    const int subX = fine ? fine->x
                          : (c.finePosition.x != 0 || c.finePosition.y != 0
                                 ? c.finePosition.x
                                 : (c.ai.position.x << render::kPe32IsoSubTileShiftXY) +
                                       render::kPe32IsoTileHalfSubXY);
    const int subY = fine ? fine->y
                          : (c.finePosition.x != 0 || c.finePosition.y != 0
                                 ? c.finePosition.y
                                 : (c.ai.position.y << render::kPe32IsoSubTileShiftXY) +
                                       render::kPe32IsoTileHalfSubXY);
    const int subZ = fine ? fine->z
                          : (c.finePosition.x != 0 || c.finePosition.y != 0
                                 ? c.finePosition.z
                                 : (c.ai.position.z << render::kPe32IsoSubTileShiftZ));
    const auto projected =
        render::pe32ProjectSubTile(cam, subX, subY, subZ, dims.x, dims.y);
    if (inViewport(projected.x, projected.y))
      result.push_back(id);
  }
  return result;
}

std::optional<game::Point> EncounterScene::pickGround(int x, int y) const {
  return pickedStand(x, y);
}

std::optional<game::Point> EncounterScene::pickGroundPe32(
    int x, int y, std::optional<int> planeZ) const {
  if (x < manifest_.viewport.left || x >= manifest_.viewport.right ||
      y < manifest_.viewport.top || y >= manifest_.viewport.bottom) {
    return {};
  }
  const auto &state = committed();
  if (state.native.tick != tick_)
    return {};
  const auto dims = state.world.dimensions;
  if (dims.x <= 0 || dims.x > 128 || dims.y <= 0 || dims.y > 128 || dims.z <= 0 || dims.z > 32)
    return {};

  const render::Pe32IsoCamera cam = pe32IsoCamera();
  if (planeZ) {
    const int z = std::clamp(*planeZ, 0, dims.z - 1);
    const auto tile = render::pe32PickTileAtZ(cam, x, y, z, dims.x, dims.y);
    return game::Point{tile.x, tile.y, z};
  }

  const bool hasCells =
      profile_ &&
      state.native.cells.size() ==
          std::size_t(dims.x) * std::size_t(dims.y) * std::size_t(dims.z);
  if (hasCells) {
    for (int z = dims.z - 1; z >= 0; --z) {
      const auto tile = render::pe32PickTileAtZ(cam, x, y, z, dims.x, dims.y);
      const std::size_t idx =
          (std::size_t(z) * std::size_t(dims.y) + std::size_t(tile.y)) * std::size_t(dims.x) +
          std::size_t(tile.x);
      const auto kind = state.native.cells[idx].kind;
      if (kind == 0u || kind >= profile_->terrain.size())
        continue;
      int standZ = z;
      if (profile_->terrain[kind].classification_94 == 16 && standZ + 1 < dims.z)
        ++standZ;
      return game::Point{tile.x, tile.y, standZ};
    }
  }
  const int fallbackZ = std::clamp(cam.tileZ, 0, dims.z - 1);
  const auto tile = render::pe32PickTileAtZ(cam, x, y, fallbackZ, dims.x, dims.y);
  return game::Point{tile.x, tile.y, fallbackZ};
}

std::optional<QPointF> EncounterScene::projectCellToScreen(game::Point cell) const {
  const auto &state = committed();
  const auto dims = state.world.dimensions;
  if (dims.x <= 0 || dims.x > 128 || dims.y <= 0 || dims.y > 128 || dims.z <= 0 || dims.z > 32)
    return {};
  const auto p = render::pe32ProjectTileCenter(
      pe32IsoCamera(), cell.x, cell.y, cell.z, dims.x, dims.y);
  return QPointF(double(p.x), double(p.y));
}

std::optional<game::Point>
EncounterScene::interpolatedActorFineCenter(SceneIdentity identity) const {
  if (identity.family != game::Family::creature || !selectable(identity))
    return {};
  const auto &state = committed();
  if (identity.slot >= state.world.creatures.size())
    return {};
  const auto &a = state.world.creatures[identity.slot];
  if (!a.ai.active || a.ai.health == 0)
    return {};

  const bool hasFine =
      a.finePosition.x != 0 || a.finePosition.y != 0 || a.finePosition.z != 0 ||
      (a.ai.position.x == 0 && a.ai.position.y == 0 && a.ai.position.z == 0);
  game::Point fine = hasFine
                         ? game::Point{a.finePosition.x, a.finePosition.y, a.finePosition.z}
                         : game::Point{a.ai.position.x * 32, a.ai.position.y * 32,
                                       a.ai.position.z * 16};

  const auto signedWord = [](std::uint32_t value) {
    return static_cast<int>(static_cast<std::int32_t>(value));
  };
  const unsigned view = scene_->camera().view & 3u;
  if (!(bindings_.crocodileViewZero && view == 0 && a.ai.type == 17) &&
      identity.slot < state.execution.size()) {
    const auto &execution = state.execution[identity.slot];
    const int residualX = signedWord(execution.actionRouteCounters[1]);
    const int residualY = signedWord(execution.actionRouteCounters[2]);
    fine.x = signedWord(std::uint32_t(fine.x) + std::uint32_t(residualX));
    fine.y = signedWord(std::uint32_t(fine.y) + std::uint32_t(residualY));
  }

  const double clampedAlpha = std::clamp(lastInterpolationAlpha_, 0.0, 1.0);
  if (bindings_.visualElevationAndShadows && a.ai.health > 0 && clampedAlpha < 0.9999) {
    if (const auto prevIt = previousFinePositions_.find(identity);
        prevIt != previousFinePositions_.end()) {
      const auto &prev = prevIt->second;
      auto wrappedDelta = [](int cur, int old, int spanFine) {
        int d = cur - old;
        if (spanFine > 0) {
          if (d > spanFine / 2)
            d -= spanFine;
          else if (d < -spanFine / 2)
            d += spanFine;
        }
        return d;
      };
      const int dx = wrappedDelta(a.finePosition.x, prev[0], state.world.dimensions.x * 32);
      const int dy = wrappedDelta(a.finePosition.y, prev[1], state.world.dimensions.y * 32);
      const int dz = a.finePosition.z - prev[2];
      if (std::abs(dx) + std::abs(dy) <= 96 && std::abs(dz) <= 48) {
        const double lag = 1.0 - clampedAlpha;
        fine.x -= static_cast<int>(std::lround(double(dx) * lag));
        fine.y -= static_cast<int>(std::lround(double(dy) * lag));
        fine.z -= static_cast<int>(std::lround(double(dz) * lag));
      }
    }
  }

  // Match native_source.cpp visual flight altitude for flying / levitating units.
  if (bindings_.visualElevationAndShadows && a.ai.health > 0) {
    const bool hasMaint = identity.slot < state.maintenance.size();
    const bool levitating = hasMaint && state.maintenance[identity.slot].status819 > 0;
    const bool ornithopter = hasMaint && state.maintenance[identity.slot].flight809 > 0;
    const bool naturalFlyer = bindings_.naturalFlyers[a.ai.type];
    const bool flying = a.ai.flying > 0 || levitating || (naturalFlyer && a.flag104 != 0);
    if (flying) {
      const auto dimensions = state.world.dimensions;
      int surfaceFineZ = a.ai.position.z * 16;
      if (dimensions.x > 0 && dimensions.y > 0 && dimensions.z > 0 &&
          !state.native.cells.empty()) {
        const int cx = std::clamp(a.ai.position.x, 0, dimensions.x - 1);
        const int cy = std::clamp(a.ai.position.y, 0, dimensions.y - 1);
        const int topZ = std::clamp(a.ai.position.z, 0, dimensions.z - 1);
        const auto columnSurface = [&](int x, int y) -> int {
          for (int z = topZ; z >= 0; --z) {
            const std::size_t idx =
                (std::size_t(z) * std::size_t(dimensions.y) + std::size_t(y)) *
                    std::size_t(dimensions.x) +
                std::size_t(x);
            if (idx >= state.native.cells.size())
              continue;
            const auto kind = state.native.cells[idx].kind;
            if (kind != 0 && kind < bindings_.terrainHeights.size() &&
                bindings_.terrainHeights[kind] > 0)
              return z * 16 + int(bindings_.terrainHeights[kind]);
          }
          return -1;
        };
        int foundSurface = columnSurface(cx, cy);
        if (a.width == 2) {
          for (int dy = 0; dy <= 1; ++dy) {
            for (int dx = 0; dx <= 1; ++dx) {
              const int nx = (cx + dx) % dimensions.x;
              const int ny = (cy + dy) % dimensions.y;
              foundSurface = std::max(foundSurface, columnSurface(nx, ny));
            }
          }
        }
        if (foundSurface >= 0)
          surfaceFineZ = foundSurface;
      }
      const int targetLift =
          levitating    ? 28
          : ornithopter ? 24
                        : std::clamp(int(bindings_.flyingHeights.at(a.ai.type)) * 4, 20, 32);
      const double visualTick = std::max(0.0, double(state.native.tick) - (1.0 - clampedAlpha));
      const int bob = static_cast<int>(
          std::lround(std::sin((visualTick + double(identity.slot * 7u)) * 0.35) * 3.0));
      fine.z = std::max(fine.z, surfaceFineZ + targetLift) + bob;
    }
  }

  // Anchor at the actor's 3D center of mass (torso midpoint: aimXY, aimZ)
  // rather than ground feet, matching projectiles, spells, and visibility.
  const int aimXY = a.aimXY > 0 ? a.aimXY : (a.width >= 2u ? 32 : 16);
  const int aimZ = a.aimZ > 0 ? a.aimZ : int(std::max(1u, a.height)) * 8;
  return game::Point{fine.x + aimXY, fine.y + aimXY, fine.z + aimZ};
}

std::optional<PickedWorldObject> EncounterScene::pickWorldObject(int x, int y) const {
  if (x < manifest_.viewport.left || x >= manifest_.viewport.right ||
      y < manifest_.viewport.top || y >= manifest_.viewport.bottom)
    return {};
  const auto &state = committed();
  if (state.native.tick != tick_)
    return {};
  const auto dims = state.world.dimensions;
  if (dims.x <= 0 || dims.x > 128 || dims.y <= 0 || dims.y > 128 || dims.z <= 0 || dims.z > 32)
    return {};

  const render::Pe32IsoCamera cam = pe32IsoCamera();
  const int pickTol = std::min(22, std::max(1, pe32SelectTolerance_));
  const auto ground = pickedStand(x, y);

  std::optional<PickedWorldObject> best;
  double bestDistSq = double(pickTol) * double(pickTol);

  auto consider = [&](const PickedWorldObject &cand, int iconOffsetY) {
    const auto p = render::pe32ProjectTileCenter(
        cam, cand.position.x, cand.position.y, cand.position.z, dims.x, dims.y);
    const render::Pe32ScreenPoint target{p.x, p.y + iconOffsetY};
    const bool exactColumn =
        ground.has_value() && ground->x == cand.position.x && ground->y == cand.position.y;
    if (!exactColumn && !render::pe32IsWithinSelectTolerance({x, y}, target, pickTol))
      return;
    const double dx = double(x) - double(target.x);
    const double dy = double(y) - double(target.y);
    double distSq = dx * dx + dy * dy;
    if (exactColumn)
      distSq = std::min(distSq, 1.0);
    if (distSq <= bestDistSq) {
      bestDistSq = distSq;
      best = cand;
    }
  };

  for (const auto &obj : state.native.worldObjects) {
    // Object 61 is a non-collectible Place of Power marker (objects.cfg UsedBy=NONE,
    // AnimNum=0); right-clicking a Place of Power must issue a normal ground Move
    // order (with selcur ground beacon) rather than a world-object collect order.
    if (!obj.active || obj.objectType == 61u)
      continue;
    PickedWorldObject cand;
    cand.source = EncounterWorldObjectSource::worldObject;
    cand.id = obj.id;
    cand.category = obj.category;
    cand.itemId = obj.objectType;
    cand.position = {obj.position.x, obj.position.y, obj.position.z};
    cand.health = obj.health;
    cand.maximumHealth = obj.maximumHealth;
    cand.destructible = (obj.category == command_session::NativeWorldObjectKind::destructible);
    if (obj.category == command_session::NativeWorldObjectKind::destructible &&
        obj.objectType == 0u) {
      cand.label = "Destructible Object";
    } else {
      const std::string resolvedName = worldObjectDisplayName(obj.objectType);
      if (!resolvedName.empty() && resolvedName != "Unused") {
        cand.label = resolvedName;
      } else {
        switch (obj.category) {
        case command_session::NativeWorldObjectKind::food:
          cand.label = "Food";
          break;
        case command_session::NativeWorldObjectKind::manaArtifact:
          cand.label = "Mana Artifact";
          break;
        case command_session::NativeWorldObjectKind::talisman:
          cand.label = "Talisman";
          break;
        case command_session::NativeWorldObjectKind::chest:
          cand.label = "Treasure Chest";
          break;
        case command_session::NativeWorldObjectKind::destructible:
          cand.label = "Destructible Object";
          break;
        }
      }
    }
    consider(cand, -6);
  }

  if (state.native.wizards) {
    const auto &items = state.native.wizards->strategic.items;
    for (unsigned idx = 0; idx < items.size(); ++idx) {
      const auto &item = items[idx];
      if (!item.active)
        continue;
      PickedWorldObject cand;
      cand.source = EncounterWorldObjectSource::mapItem;
      cand.id = idx;
      cand.mapItemKind = item.kind;
      cand.itemId = item.itemId;
      cand.position = {item.position.x, item.position.y, item.position.z};
      cand.destructible = false;
      switch (item.kind) {
      case command_session::NativeMapItemKind::manaShard:
        cand.category = command_session::NativeWorldObjectKind::manaArtifact;
        cand.label = "Mana Shard";
        break;
      case command_session::NativeMapItemKind::ingredient:
        cand.category = command_session::NativeWorldObjectKind::manaArtifact;
        cand.label = std::string("Ingredient: ") + ingredientName(item.itemId);
        break;
      case command_session::NativeMapItemKind::talisman:
        cand.category = command_session::NativeWorldObjectKind::talisman;
        cand.label = item.itemId == 0u   ? "Talisman of Law"
                     : item.itemId == 2u ? "Talisman of Chaos"
                                         : "Talisman of Neutrality";
        break;
      case command_session::NativeMapItemKind::food:
        cand.category = command_session::NativeWorldObjectKind::food;
        cand.label = "Food";
        break;
      }
      consider(cand, -8);
    }
  }

  return best;
}

std::optional<encounter::MissionPortal> EncounterScene::pickPortal(int x, int y) const {
  if (!mission_ || x < manifest_.viewport.left || x >= manifest_.viewport.right ||
      y < manifest_.viewport.top || y >= manifest_.viewport.bottom)
    return {};
  const auto &state = committed();
  if (state.native.tick != tick_)
    return {};
  const auto dims = state.world.dimensions;
  if (dims.x <= 0 || dims.x > 128 || dims.y <= 0 || dims.y > 128 || dims.z <= 0 || dims.z > 32)
    return {};

  const render::Pe32IsoCamera cam = pe32IsoCamera();
  const int pickTol = std::min(24, std::max(1, pe32SelectTolerance_));
  const auto ground = pickedStand(x, y);
  std::optional<encounter::MissionPortal> best;
  double bestDistSq = double(pickTol) * double(pickTol);

  for (const auto &portal : mission_->portals()) {
    if (!portal.open)
      continue;
    const auto p = render::pe32ProjectTileCenter(
        cam, portal.arenaPosition.x, portal.arenaPosition.y, portal.arenaPosition.z,
        dims.x, dims.y);
    const render::Pe32ScreenPoint target{p.x, p.y - 6};
    const bool exactColumn =
        ground.has_value() && ground->x == portal.arenaPosition.x &&
        ground->y == portal.arenaPosition.y;
    if (!exactColumn && !render::pe32IsWithinSelectTolerance({x, y}, target, pickTol))
      continue;
    const double dx = double(x) - double(target.x);
    const double dy = double(y) - double(target.y);
    double distSq = dx * dx + dy * dy;
    if (exactColumn) {
      distSq = std::min(distSq, 1.0);
    }
    if (distSq <= bestDistSq) {
      bestDistSq = distSq;
      best = portal;
    }
  }
  return best;
}

bool EncounterScene::prefersWorldObjectOverPortal(
    int x, int y, const PickedWorldObject &obj,
    const encounter::MissionPortal &portal) const {
  const auto &state = committed();
  const auto dims = state.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return true;
  const auto ground = pickedStand(x, y);
  const bool exactObj =
      ground.has_value() && ground->x == obj.position.x && ground->y == obj.position.y;
  const bool exactPortal =
      ground.has_value() && ground->x == portal.arenaPosition.x &&
      ground->y == portal.arenaPosition.y;
  if (exactObj)
    return true;
  if (exactPortal)
    return false;
  const render::Pe32IsoCamera cam = pe32IsoCamera();
  const int objOffsetY =
      (obj.source == EncounterWorldObjectSource::mapItem) ? -8 : -6;
  const auto po = render::pe32ProjectTileCenter(
      cam, obj.position.x, obj.position.y, obj.position.z, dims.x, dims.y);
  const auto pp = render::pe32ProjectTileCenter(
      cam, portal.arenaPosition.x, portal.arenaPosition.y, portal.arenaPosition.z,
      dims.x, dims.y);
  const double odx = double(x) - double(po.x);
  const double ody = double(y) - double(po.y + objOffsetY);
  const double pdx = double(x) - double(pp.x);
  const double pdy = double(y) - double(pp.y - 6);
  return (odx * odx + ody * ody) <= (pdx * pdx + pdy * pdy);
}

std::optional<game::DoorInstance> EncounterScene::pickDoor(int x, int y) const {
  if (!mission_ || x < manifest_.viewport.left || x >= manifest_.viewport.right ||
      y < manifest_.viewport.top || y >= manifest_.viewport.bottom)
    return {};
  const auto &state = committed();
  if (state.native.tick != tick_)
    return {};
  const auto dims = state.world.dimensions;
  if (dims.x <= 0 || dims.x > 128 || dims.y <= 0 || dims.y > 128 || dims.z <= 0 || dims.z > 32)
    return {};

  const render::Pe32IsoCamera cam = pe32IsoCamera();
  const int pickTol = std::min(34, std::max(1, pe32SelectTolerance_));
  const auto ground = pickedStand(x, y);
  std::optional<game::DoorInstance> best;
  double bestDistSq = double(pickTol) * double(pickTol);

  for (const auto &door : mission_->doors().doors()) {
    if (door.state == game::DoorState::destroyed)
      continue;
    const int cx = (door.minCorner.x + door.maxCorner.x) / 2;
    const int cy = (door.minCorner.y + door.maxCorner.y) / 2;
    const int cz = door.minCorner.z;
    const auto p = render::pe32ProjectSubTile(
        cam, cx * 32 + 16, cy * 32 + 16, cz * 16 + 8, dims.x, dims.y);
    const render::Pe32ScreenPoint target{p.x, p.y - 8};
    const bool exactDoor = ground.has_value() && door.distanceXY(*ground) == 0;
    if (!exactDoor && !render::pe32IsWithinSelectTolerance({x, y}, target, pickTol))
      continue;
    const double dx = double(x) - double(target.x);
    const double dy = double(y) - double(target.y);
    double distSq = dx * dx + dy * dy;
    if (exactDoor)
      distSq = std::min(distSq, 1.0);
    if (distSq <= bestDistSq) {
      bestDistSq = distSq;
      best = door;
    }
  }
  return best;
}

unsigned EncounterScene::spawnWorldObject(command_session::NativeWorldObject object) {
  if (mission_) {
    const unsigned id = mission_->addWorldObject(std::move(object));
    publishState(mission_->continuation());
    return id;
  }
  if (!encounterProfile_)
    throw std::invalid_argument("EncounterScene cannot spawn world objects without encounter profile");
  const unsigned id = encounter::addWorldObject(simulation_, *encounterProfile_, std::move(object));
  current_.reset();
  publishState(committed());
  return id;
}

std::uint32_t EncounterScene::spawnDoor(game::DoorInstance spec) {
  if (!mission_)
    throw std::invalid_argument("EncounterScene doors require a scripted campaign mission");
  const std::uint32_t id = mission_->addDoor(std::move(spec));
  publishState(mission_->continuation());
  return id;
}

std::optional<game::DoorInteractionResult>
EncounterScene::interactDoor(std::uint32_t doorId, SceneIdentity actor) {
  if (!mission_)
    return std::nullopt;
  const auto result = mission_->interactDoor(doorId, actor.slot);
  publishState(mission_->continuation());
  return result;
}

std::optional<game::Point> EncounterScene::resolveInteractionStand(
    const command_session::Continuation &state, unsigned actorSlot, game::Point targetCell,
    bool preferAdjacent) const {
  if (!profile_ || actorSlot >= state.world.creatures.size())
    return resolveStandAtColumn(targetCell.x, targetCell.y);
  const auto &probe = state.world.creatures[actorSlot];
  const auto dims = state.world.dimensions;
  auto mutState = state;
  command_session::NativeCreatureGeometry geom(mutState, *profile_);
  const bool allowAir = probe.ai.flying != 0;

  auto wrapAxis = [](int coord, int span) {
    int r = coord % span;
    return r < 0 ? r + span : r;
  };
  auto wrappedAbs = [](int a, int b, int span) {
    int delta = std::abs(a - b);
    return span > 0 ? std::min(delta, span - delta) : delta;
  };
  auto legalAt = [&](int cx, int cy) -> std::optional<game::Point> {
    if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
      return {};
    const int wx = wrapAxis(cx, dims.x);
    const int wy = wrapAxis(cy, dims.y);
    for (int dz : {0, 1, -1, 2, -2}) {
      const int cz = targetCell.z + dz;
      if (cz < 1 || cz >= dims.z - 1)
        continue;
      const command_session::model::Cell q{wx, wy, cz};
      if (geom.legal(probe, q) && (allowAir || geom.ground(probe, q)))
        return game::Point{q.x, q.y, q.z};
    }
    if (const auto col = resolveStandAtColumn(wx, wy)) {
      const command_session::model::Cell q{col->x, col->y, col->z};
      if (geom.legal(probe, q) && (allowAir || geom.ground(probe, q)))
        return col;
    }
    return {};
  };

  if (!preferAdjacent) {
    if (const auto exact = legalAt(targetCell.x, targetCell.y))
      return exact;
  }

  // Pick the closest legal adjacent cell (radius 1) to the actor's current cell.
  std::optional<game::Point> bestAdj;
  int bestScore = 1'000'000;
  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      if (dx == 0 && dy == 0)
        continue;
      if (const auto cand = legalAt(targetCell.x + dx, targetCell.y + dy)) {
        const int score = wrappedAbs(cand->x, probe.ai.position.x, dims.x) +
                          wrappedAbs(cand->y, probe.ai.position.y, dims.y);
        if (score < bestScore) {
          bestScore = score;
          bestAdj = cand;
        }
      }
    }
  }
  if (bestAdj)
    return bestAdj;
  if (preferAdjacent) {
    if (const auto exact = legalAt(targetCell.x, targetCell.y))
      return exact;
  }
  return resolveStandAtColumn(targetCell.x, targetCell.y);
}

void EncounterScene::clearDestructibleTargets(const std::vector<SceneIdentity> &members) {
  for (const auto &id : members) {
    pendingDestructibleTargets_.erase(id.slot);
    pendingDoorTargets_.erase(id.slot);
  }
}

bool EncounterScene::advancePendingDoorTargets() {
  if (!mission_ || pendingDoorTargets_.empty())
    return false;
  bool interacted = false;
  std::vector<std::pair<unsigned, std::uint32_t>> triggers;
  {
    const auto &state = committed();
    const int localOwner =
        (state.world.localOwner >= 0 && state.world.localOwner < 8) ? state.world.localOwner : 0;
    for (auto it = pendingDoorTargets_.begin(); it != pendingDoorTargets_.end();) {
      const unsigned slot = it->first;
      const std::uint32_t doorId = it->second;
      const auto *door = mission_->doors().findDoor(doorId);
      if (slot >= state.world.creatures.size() || !door ||
          door->state == game::DoorState::destroyed) {
        it = pendingDoorTargets_.erase(it);
        continue;
      }
      const auto &actor = state.world.creatures[slot];
      if (!actor.ai.active || actor.ai.health == 0 || actor.ai.owner != localOwner) {
        it = pendingDoorTargets_.erase(it);
        continue;
      }
      const int dxy = door->distanceXY({actor.ai.position.x, actor.ai.position.y,
                                        actor.ai.position.z});
      const int dz = std::abs(actor.ai.position.z - door->minCorner.z);
      if (dxy <= 1 && dz <= 2 + std::max(0, door->tileHeight)) {
        triggers.emplace_back(slot, doorId);
        it = pendingDoorTargets_.erase(it);
        continue;
      }
      ++it;
    }
  }
  std::set<std::uint32_t> triggeredDoors;
  for (const auto &[slot, doorId] : triggers) {
    if (!triggeredDoors.insert(doorId).second)
      continue;
    (void)mission_->interactDoor(doorId, slot);
    interacted = true;
    // Clear any other units queued for the same door now that it was toggled.
    for (auto it = pendingDoorTargets_.begin(); it != pendingDoorTargets_.end();) {
      if (it->second == doorId)
        it = pendingDoorTargets_.erase(it);
      else
        ++it;
    }
  }
  return interacted;
}

bool EncounterScene::advancePendingDestructibleTargets() {
  if (pendingDestructibleTargets_.empty())
    return false;
  bool mutated = false;
  std::vector<std::pair<unsigned, unsigned>> strikes; // (objectId, damage)

  {
    const auto &state = committed();
    const int localOwner =
        (state.world.localOwner >= 0 && state.world.localOwner < 8) ? state.world.localOwner : 0;
    for (auto it = pendingDestructibleTargets_.begin(); it != pendingDestructibleTargets_.end();) {
      const unsigned slot = it->first;
      auto &entry = it->second;
      if (slot >= state.world.creatures.size() ||
          entry.objectId >= state.native.worldObjects.size()) {
        it = pendingDestructibleTargets_.erase(it);
        continue;
      }
      const auto &actor = state.world.creatures[slot];
      const auto &obj = state.native.worldObjects[entry.objectId];
      if (!actor.ai.active || actor.ai.health == 0 || actor.ai.owner != localOwner ||
          !obj.active || obj.category != command_session::NativeWorldObjectKind::destructible) {
        it = pendingDestructibleTargets_.erase(it);
        continue;
      }
      const auto d = state.world.dimensions;
      auto wrappedAbs = [](int a, int b, int span) {
        int delta = std::abs(a - b);
        return span > 0 ? std::min(delta, span - delta) : delta;
      };
      const int dxy = std::max(wrappedAbs(actor.ai.position.x, obj.position.x, d.x),
                               wrappedAbs(actor.ai.position.y, obj.position.y, d.y));
      const int dz = std::abs(actor.ai.position.z - obj.position.z);
      if (dxy <= 1 && dz <= 2) {
        if (entry.cooldown == 0) {
          const int hth = actor.ai.type < actor.ai.hth.size() ? actor.ai.hth[actor.ai.type] : 0;
          const unsigned dmg = unsigned(hth > 0 ? hth : 10);
          strikes.emplace_back(entry.objectId, dmg);
          entry.cooldown = 3u;
        } else {
          --entry.cooldown;
        }
      }
      ++it;
    }
  }

  for (const auto &[objId, dmg] : strikes) {
    bool destroyed = false;
    if (mission_) {
      destroyed = mission_->damageWorldObject(objId, dmg);
      mutated = true;
    } else if (encounterProfile_) {
      destroyed = encounter::damageWorldObject(simulation_, *encounterProfile_, objId, dmg);
      current_.reset();
      mutated = true;
    }
    if (destroyed) {
      for (auto it = pendingDestructibleTargets_.begin(); it != pendingDestructibleTargets_.end();) {
        if (it->second.objectId == objId)
          it = pendingDestructibleTargets_.erase(it);
        else
          ++it;
      }
    }
  }
  return mutated;
}
} // namespace mnm::scene
