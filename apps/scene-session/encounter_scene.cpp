#include "encounter_scene.hpp"
#include "../native-encounter/encounter.hpp"
#include "../command-session/native_geometry.hpp"
#include "../../reconstruction/rendering/terrain_camera.hpp"
#include <algorithm>
#include <iterator>
#include <stdexcept>

namespace mnm::scene {
namespace {
const assets::ResourceId body{assets::ResourceKind::creature, "crocodile"};
constexpr reconstruction::TerrainViewport viewport{0, 0, 768, 432};

game::CreatureRuleSession restore(game::State saved,
                                  const encounter::Profile &profile) {
  game::World world(0);
  world.restore(std::move(saved));
  return {std::move(world), encounter::runtime(profile)};
}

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

bool hasActiveMove(const command_session::model::AutonomousCreature &actor) {
  return actor.ai.behavior == 2 && (actor.ai.motion || actor.routePhase);
}

bool canQueueAttack(const command_session::model::AutonomousCreature &actor,
                    const command_session::model::CreatureExecution &execution) {
  if (!hasActiveMove(actor))
    return false;
  const auto &orders = execution.orders;
  // Extend the two-Move sequence once. The cursor already names its first Move.
  return orders.empty() ||
         (orders.size() == 2 && !execution.queuedFlag &&
          (actor.ai.pending == 0 || actor.ai.pending == 2) &&
          execution.orderCursor == orders.front().serial &&
          orders.front().kind == 2 && orders.back().kind == 2 &&
          !orders.front().repeat && !orders.back().repeat &&
          orders.front().destination == actor.destination);
}

assets::AssetStore assetStore(const std::filesystem::path &root) {
  auto result = assets::AssetStore::create(root);
  if (const auto *error = std::get_if<assets::Error>(&result))
    throw std::runtime_error(error->detail);
  return std::get<assets::AssetStore>(std::move(result));
}
} // namespace

EncounterScene EncounterScene::open(const std::filesystem::path &install,
                                    const std::filesystem::path &checkpoint) {
  return {install, game::readSnapshot(checkpoint)};
}

EncounterScene::EncounterScene(const std::filesystem::path &install,
                               game::State saved)
    : simulation_([&] {
        auto installed = encounter::loadInputs(install, {0, 0, 12, 12});
        if (saved.campaign != installed)
          throw std::invalid_argument(
              "Checkpoint does not match the installed 12x12 Plains encounter profile");
        auto profile = encounter::decodeInputs(std::move(installed));
        bindings_ = nativeSceneBindings(profile.native, {body},
                                        profile.initial.native.profileStamp);
        bindings_.crocodileViewZero = true;
        auto session = restore(std::move(saved), profile);
        profile_ = std::make_shared<const command_session::NativeCreatureProfile>(
            std::move(profile.native));
        return session;
      }()) {
  SceneManifest manifest;
  manifest.terrain = {assets::ResourceKind::terrain, "celtic/plains"};
  manifest.assets = {
      {manifest.terrain,
       {assets::ResourceImageFormat::sprite, "Realms/Celtic/Plains/Terrain.spr",
        {}, "Realms/Celtic/Plains/Terrain.ttd", {}}},
      {body,
       {assets::ResourceImageFormat::sprite, "Creatures/Crocodile.spr",
        "Creatures/crocodile.ani", {}, {}}}};
  manifest.terrainAnimation = "Realms/Celtic/Plains/terrain.ani";
  manifest.viewport = viewport;
  manifest.autoFocus = false;
  manifest.lightPlayer = -1;
  manifest.admission.forceVisible = true;

  const auto c = command_session::decode(world().state().systems);
  auto source = nativeSceneSnapshot(c, bindings_, 1, std::uint64_t(c.native.tick) + 1);
  const auto &d = source.dimensions;
  reconstruction::setTerrainCameraCellPosition(
      manifest.camera, d.x, d.y, d.z, d.x / 2, d.y / 2, 3);
  scene_ = std::make_unique<SceneSession>(
      gl_, assetStore(install), std::move(manifest), SceneSessionLimits{},
      source.terrain, SceneMapInputKind::assetSequences);
  publish(std::move(source));
}

void EncounterScene::redraw(SceneFramePlan next) {
  scene_->render(next);
  frame_ = std::move(next);
}

void EncounterScene::publish(SceneSourceSnapshot source) {
  const auto tick = source.tick;
  auto next = scene_->prepare(std::move(source));
  preparedTick_ = tick;
  redraw(std::move(next));
  tick_ = tick;
}

void EncounterScene::step() {
  // If a previous step committed but presentation failed, the scene must
  // recover that tick before another simulation step can be admitted.
  const auto before = command_session::decode(world().state().systems).native.tick;
  if (before == tick_)
    simulation_.step();
  const auto c = command_session::decode(world().state().systems);
  const auto revision = std::uint64_t(c.native.tick) + 1;
  if (preparedTick_ == c.native.tick) {
    redraw(scene_->recompose());
    tick_ = c.native.tick;
  } else {
    publish(nativeSceneSnapshot(c, bindings_, 1, revision));
  }
}

void EncounterScene::pan(int horizontal, int vertical) {
  auto camera = scene_->camera();
  const auto &map = scene_->map().map();
  reconstruction::scrollTerrainCamera(camera, map.width, map.height,
                                      horizontal, vertical);
  scene_->setCamera(camera);
  redraw(scene_->recompose());
  tick_ = preparedTick_;
}

game::CommitResult EncounterScene::save(const std::filesystem::path &path) const {
  return game::writeSnapshot(path, world().state());
}

bool EncounterScene::selectable(SceneIdentity identity) const {
  const auto state = command_session::decode(world().state().systems);
  return liveCreature(world(), state, identity) != nullptr;
}

std::optional<EncounterOrders> EncounterScene::ordersFor(SceneIdentity identity) const {
  const auto state = command_session::decode(world().state().systems);
  const auto *actor = liveCreature(world(), state, identity);
  if (!actor || state.native.tick != tick_)
    return {};

  const auto describe = [&](unsigned kind, command_session::model::Cell cell,
                            int target) -> std::optional<EncounterOrderTarget> {
    if (kind == 2)
      return game::Point{cell.x, cell.y, cell.z};
    if (kind == 3 && target >= 0 && std::size_t(target) < state.generations.size()) {
      const game::Handle handle{unsigned(target), state.generations.at(target)};
      const auto *entity = world().find(handle);
      if (entity && entity->family == game::Family::creature)
        return SceneIdentity{entity->family, handle.slot, handle.generation};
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
  return orderMove(identity, x, y, false);
}

std::optional<game::Point> EncounterScene::orderMove(SceneIdentity identity,
                                                      int x, int y, bool queued) {
  if (!selectable(identity) || x < viewport.left || x >= viewport.right ||
      y < viewport.top || y >= viewport.bottom)
    return {};
  auto state = command_session::decode(world().state().systems);
  if (state.native.tick != tick_)
    return {};
  const auto pick = scene_->pickGround(frame_, x, y).ground;
  if (!pick)
    return {};
  const auto d = state.world.dimensions;
  command_session::model::Cell cell{int(pick->column), int(pick->row),
                                    int(pick->layer)};
  const auto &actor = state.world.creatures.at(identity.slot);
  if (queued && (!hasActiveMove(actor) || !state.execution.at(identity.slot).orders.empty() ||
                 (actor.ai.pending != 0 && actor.ai.pending != 2)))
    return {};
  const auto index = (std::size_t(cell.z) * d.y + cell.y) * d.x + cell.x;
  // A full-height terrain tile supports a stand in the cell immediately above
  // it. Other ground hits retain their picked layer.
  if (profile_->terrain.at(state.native.cells.at(index).kind).classification_94 == 16)
    ++cell.z;
  command_session::NativeCreatureGeometry geometry(state, *profile_);
  if (cell.z >= d.z || cell == actor.ai.position ||
      (queued && cell == actor.destination) ||
      !geometry.legal(actor, cell) || !geometry.ground(actor, cell))
    return {};
  const game::Point destination{cell.x, cell.y, cell.z};
  const game::Handle handle{identity.slot, identity.generation};
  auto candidate = simulation_;
  candidate.command({handle, game::CreatureOrderKind::move, destination, {}, queued});
  const auto accepted = command_session::decode(candidate.world().state().systems);
  const auto &mover = accepted.world.creatures.at(identity.slot);
  const auto &execution = accepted.execution.at(identity.slot);
  if (queued) {
    const auto &orders = execution.orders;
    if (mover.ai.behavior != 2 || !(mover.destination == actor.destination) ||
        orders.size() != 2 || orders.front().kind != 2 ||
        !(orders.front().destination == actor.destination) ||
        execution.orderCursor != orders.front().serial ||
        orders.back().kind != 2 || !(orders.back().destination == cell))
      return {};
  } else {
    if (!(mover.destination == cell) ||
        (mover.ai.pending != 2 && (mover.ai.behavior != 2 || !mover.routePhase)))
      return {};
    // Commit the admitted Move and the cleared queue together.
    if (!execution.orders.empty())
      candidate.command({handle, game::CreatureOrderKind::clear, {}, {}});
  }
  simulation_ = std::move(candidate);
  return destination;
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
  if (attacker == target || !selectable(attacker) || !selectable(target))
    return false;
  const auto state = command_session::decode(world().state().systems);
  const auto &from = state.world.creatures.at(attacker.slot);
  const auto &a = from.ai;
  const auto &b = state.world.creatures.at(target.slot).ai;
  if (state.native.tick != tick_ || state.world.relation.at(a.owner).at(b.owner))
    return false;
  const auto &before = state.execution.at(attacker.slot);
  if (queued && !canQueueAttack(from, before))
    return false;

  const game::Handle handle{attacker.slot, attacker.generation};
  auto candidate = simulation_;
  candidate.command({handle, game::CreatureOrderKind::attack, {},
                     game::Handle{target.slot, target.generation}, queued});
  const auto accepted = command_session::decode(candidate.world().state().systems);
  const auto &actor = accepted.world.creatures.at(attacker.slot).ai;
  if (queued) {
    const auto &execution = accepted.execution.at(attacker.slot);
    const auto &orders = execution.orders;
    const auto &oldOrders = before.orders;
    const auto expectedSize = oldOrders.empty() ? 2 : oldOrders.size() + 1;
    if (actor.behavior != 2 || orders.size() != expectedSize || orders.front().kind != 2 ||
        execution.orderCursor != orders.front().serial ||
        !(accepted.world.creatures.at(attacker.slot).destination == from.destination) ||
        orders.back().kind != 3 || orders.back().target != int(target.slot))
      return false;
    if (!std::equal(oldOrders.begin(), oldOrders.end(), orders.begin(),
                    [](const auto &oldOrder, const auto &retained) {
                      return oldOrder.kind == retained.kind && oldOrder.serial == retained.serial &&
                             oldOrder.destination == retained.destination;
                    }))
      return false;
  } else {
    if (actor.target != int(target.slot) || (actor.behavior != 3 && actor.pending != 3))
      return false;
    // Commit the admitted Attack and the cleared queue together.
    if (!accepted.execution.at(attacker.slot).orders.empty())
      candidate.command({handle, game::CreatureOrderKind::clear, {}, {}});
  }
  simulation_ = std::move(candidate);
  return true;
}

std::optional<EncounterOrderTarget>
EncounterScene::requestOrder(SceneIdentity actor, int x, int y, bool queued) {
  if (const auto target = scene_->pickActor(frame_, x, y)) {
    if (orderAttack(actor, *target, queued))
      return *target;
    return {};
  }
  if (const auto destination = orderMove(actor, x, y, queued))
    return *destination;
  return {};
}

std::optional<SceneIdentity> EncounterScene::pickActor(int x, int y) const {
  const auto identity = scene_->pickActor(frame_, x, y);
  return identity && selectable(*identity) ? identity : std::nullopt;
}
} // namespace mnm::scene
