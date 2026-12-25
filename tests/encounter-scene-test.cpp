#include "../apps/scene-session/encounter_scene.hpp"
#include "../apps/command-session/runtime.hpp"
#include "../apps/native-encounter/encounter.hpp"
#include "../renderer/sprites/sprite.hpp"
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <iostream>
#include <limits>
#include <map>

namespace {
using namespace mnm;
using scene::EncounterScene;
using scene::SceneIdentity;
void require(bool condition, const char *message) {
  if (!condition)
    throw std::runtime_error(message);
}

void requireOrders(const EncounterScene &encounter, SceneIdentity actor,
                   std::optional<scene::EncounterOrderTarget> active,
                   const std::vector<scene::EncounterOrderTarget> &queued,
                   bool pending = false) {
  const auto orders = encounter.ordersFor(actor);
  require(orders && orders->active == active && orders->queued == queued &&
              orders->pending == pending,
          "The selected actor's order readout does not match the committed orders");
}

struct FrameResult {
  render::Image pixels;
  std::map<SceneIdentity, std::array<int, 2>> picks;
  std::map<SceneIdentity, std::tuple<int, int, std::size_t>> bodies;
};
FrameResult inspect(EncounterScene &encounter,
                    std::vector<std::optional<SceneIdentity>> *ownership = nullptr) {
  FrameResult result{encounter.read(), {}, {}};
  const auto &image = result.pixels;
  const auto c = command_session::decode(encounter.world().state().systems);
  const auto &camera = encounter.scene().camera();
  std::vector<std::uint32_t> reference(image.pixels.size(), 0x2124);
  std::vector<std::optional<SceneIdentity>> hits(reference.size());
  unsigned terrain = 0;
  for (const auto &entry : encounter.frame().queue) {
    const auto &draw = entry.draw;
    const auto &resource = encounter.scene().resources().resident(draw.resource);
    if (entry.actor) {
      const auto id = *entry.actor;
      const auto &actor = c.world.creatures.at(id.slot);
      require(id.generation == c.generations.at(id.slot) && actor.ai.active &&
                  actor.ai.type == 17 && draw.resource.name == "crocodile",
              "Body draw has the wrong checkpoint identity or art");
      const auto &ani = *resource.animation;
      const auto &body = c.native.animation.at(id.slot).body;
      const auto animation = encounter.scene().animationSnapshot(id, 0);
      const auto savedRecord = body.state.forward.displayedRecord;
      const auto sequence = savedRecord ? body.sequence
                                        : 288 + c.execution[id.slot].animationFacing;
      require(animation.sequence == sequence && animation.frame == draw.frame &&
                  (!savedRecord || savedRecord == animation.state.forward.displayedRecord),
              "Body draw did not restore the checkpoint ANI sequence and record");
      const auto &record = ani.records.at(
          ani.starts.at(sequence) + *animation.state.forward.displayedRecord);
      require(record.opcode == 0 && std::size_t(record.argument) == draw.frame,
              "Body draw is not the checkpoint animation bitmap");
      if (!actor.ai.motion &&
          c.execution[id.slot].actionRouteCounters[1] == 0 &&
          c.execution[id.slot].actionRouteCounters[2] == 0) {
        const auto p = actor.ai.position;
        // View zero starts at crop cell (0,0), including the subcell pan.
        require(camera.view == 0 && camera.column == 6 && camera.row == 6 &&
                    draw.anchorX == 384 + 32 * (p.x - p.y) - camera.f45 + camera.f49 +
                                        std::int32_t(record.metadata[0]) &&
                    draw.anchorY == 72 + 16 * (p.x + p.y) - actor.finePosition.z -
                                        (camera.f45 + camera.f49) / 2 +
                                        std::int32_t(record.metadata[1]),
                "Stationary body anchor does not match the crop and ANI record");
        const auto facing = c.actions.motion[id.slot].direction;
        const int correction = facing == 7 ? 62 : facing == 0 || facing == 6 ? 30 : 0;
        require(entry.key == 32 * (p.x + p.y) + 96 + correction +
                                 p.z * 16 * 82 / 100 + 6,
                "Stationary body depth does not use the far footprint corner");
      }
      require(result.bodies.emplace(id, std::make_tuple(
                  draw.anchorX, draw.anchorY, draw.frame)).second,
              "Duplicate checkpoint body");
    } else if (draw.visible) {
      ++terrain;
    }
    if (!draw.visible)
      continue;
    require(draw.composite.mode == render::CompositeMode::copy && draw.viewport,
            "Unexpected installed frame composite");
    const auto sprite = render::prepareSpriteFrame(
        std::get<assets::Sprite>(resource.image), draw.frame,
        draw.colours ? &*draw.colours : nullptr);
    for (int y = 0; y < sprite.pixels.height; ++y) {
      const int py = draw.anchorY - sprite.originY + y;
      if (py < draw.viewport->top || py >= draw.viewport->bottom)
        continue;
      for (int x = 0; x < sprite.pixels.width; ++x) {
        const int px = draw.anchorX - sprite.originX + x;
        const auto source = std::size_t(y) * sprite.pixels.width + x;
        if (px < draw.viewport->left || px >= draw.viewport->right ||
            !sprite.mask.pixels[source])
          continue;
        const auto target = std::size_t(py) * image.width + px;
        reference[target] = sprite.pixels.pixels[source];
        hits[target] = entry.actor;
      }
    }
  }
  require(terrain && reference == image.pixels,
          "GPU pixels differ from the installed SPR/queue CPU raster");
  for (std::size_t i = 0; i < hits.size(); ++i)
    if (hits[i])
      result.picks.try_emplace(*hits[i], std::array<int, 2>{
          int(i % image.width), int(i / image.width)});
  for (const auto &[id, point] : result.picks) {
    require(encounter.scene().pickActor(encounter.frame(), point[0], point[1]) == id,
            "Displayed opaque Crocodile pixel did not identify its drawn body");
    const auto expected = encounter.selectable(id) ? std::optional{id} : std::nullopt;
    require(encounter.pickActor(point[0], point[1]) == expected,
            "Displayed Crocodile pixel did not honor World revalidation");
  }
  require(!encounter.pickActor(0, image.height - 1) &&
              !encounter.pickActor(-1, 0),
          "Outside or background pixel selected an actor");
  if (ownership)
    *ownership = std::move(hits);
  return result;
}
constexpr int moveX = 284, moveY = 96;

int checkMove(const char *install, const char *checkpoint, const char *pendingPath,
              const char *arrivedPath) {
  auto encounter = EncounterScene::open(install, checkpoint);
  const auto initial = inspect(encounter);
  require(encounter.tick() == 0 && initial.picks.size() == 2,
          "Move test requires the initial two-Crocodile frame");
  const SceneIdentity id{game::Family::creature, 0, 1};
  const auto &[actorX, actorY] = initial.picks.at(id);
  const auto selected = encounter.pickActor(actorX, actorY);
  require(selected == id, "Visible Crocodile did not select its World handle");

  const auto beforeState = encounter.world().state();
  const auto before = command_session::decode(beforeState.systems);
  require(!encounter.requestMove(id, 0, initial.pixels.height - 1) &&
              !encounter.requestMove({game::Family::creature, 0, 2}, moveX, moveY) &&
              !encounter.requestOrder(id, moveX, moveY, true) &&
              game::encodeSnapshot(encounter.world().state()) == game::encodeSnapshot(beforeState),
          "Background or stale selection admitted a Move");
  const auto ground = encounter.scene().pickGround(encounter.frame(), moveX, moveY).ground;
  require(ground && ground->column == 1 && ground->row == 4 && ground->layer == 3,
          "The ground pixel no longer picks its fixture tile");
  const game::Point destination{1, 4, 3};
  const auto order = encounter.requestOrder(*selected, moveX, moveY);
  require(order && std::get_if<game::Point>(&*order) && std::get<game::Point>(*order) == destination,
          "Ground click did not admit the expected native Move");

  const auto &pendingState = encounter.world().state();
  const auto pending = command_session::decode(pendingState.systems);
  const auto &mover = pending.world.creatures.at(id.slot);
  const auto &peer = pending.world.creatures.at(1);
  require(pendingState.tick == beforeState.tick && encounter.tick() == 0 &&
              mover.finePosition == before.world.creatures[0].finePosition &&
              encounter.read().pixels == initial.pixels.pixels,
          "Issuing the Move advanced the paused scene");
  require(mover.destination == command_session::model::Cell{1, 4, 3} &&
              mover.ai.behavior == 2 && mover.routePhase &&
              peer.destination == before.world.creatures[1].destination &&
              peer.ai.behavior == before.world.creatures[1].ai.behavior &&
              pending.execution[1].orders.empty(),
          "A pending route was missing or the peer received the order");
  require(encounter.save(pendingPath).durable, "Pending Move save was not durable");

  encounter.step();
  require(encounter.tick() == 1, "Step did not commit one native tick");
  while (encounter.tick() < 64) {
    const auto *entity = encounter.world().find({id.slot, id.generation});
    require(entity, "Selected World handle disappeared during the Move");
    if (game::Point{entity->x, entity->y, entity->z} == destination)
      break;
    encounter.step();
  }
  require(encounter.tick() < 64, "The Crocodile did not reach the picked stand");
  const auto arrived = inspect(encounter);
  const auto &[x, y, bitmap] = arrived.bodies.at(id);
  const auto &[initialX, initialY, initialBitmap] = initial.bodies.at(id);
  require(arrived.picks.count(id) && (x != initialX || y != initialY) &&
              arrived.pixels.pixels != initial.pixels.pixels,
          "The selected Crocodile's visible placement did not change");
  require(encounter.save(arrivedPath).durable, "Arrival save was not durable");
  std::cout << QJsonDocument(QJsonObject{
      {"slot", int(id.slot)}, {"generation", int(id.generation)},
      {"actor_pixel", QJsonArray{actorX, actorY}}, {"ground_pixel", QJsonArray{moveX, moveY}},
      {"destination", QJsonArray{destination.x, destination.y, destination.z}},
      {"pending_tick", int(pending.native.tick)}, {"arrived_tick", int(encounter.tick())},
      {"renderer", QString::fromStdString(encounter.driver().renderer)}})
      .toJson(QJsonDocument::Compact).constData() << '\n';
  return 0;
}
int checkAttack(const char *install, const char *checkpoint, const char *pendingPath,
                const char *hitPath) {
  auto scene = EncounterScene::open(install, checkpoint);
  const auto initial = inspect(scene);
  require(scene.tick() == 0 && initial.picks.size() == 2,
          "Attack test requires the initial two-Crocodile frame");
  const SceneIdentity attacker{game::Family::creature, 0, 1};
  const SceneIdentity target{game::Family::creature, 1, 1};
  const auto &[actorX, actorY] = initial.picks.at(attacker);
  const auto &[targetX, targetY] = initial.picks.at(target);
  const auto selected = scene.pickActor(actorX, actorY);
  require(selected == attacker, "Displayed attacker did not select its World handle");

  const auto beforeBytes = game::encodeSnapshot(scene.world().state());
  const auto before = command_session::decode(scene.world().state().systems);
  auto staleTarget = target;
  ++staleTarget.generation;
  require(!scene.requestOrder(*selected, actorX, actorY) &&
              !scene.requestAttack(*selected, staleTarget) &&
              !scene.requestOrder(staleTarget, targetX, targetY) &&
              game::encodeSnapshot(scene.world().state()) == beforeBytes,
          "Self or stale handle accepted an order or fell through to Move");

  const auto order = scene.requestOrder(*selected, targetX, targetY);
  require(order && std::get_if<SceneIdentity>(&*order) && std::get<SceneIdentity>(*order) == target,
          "Right-click did not acquire the displayed opponent");
  const auto pending = command_session::decode(scene.world().state().systems);
  const game::Handle targetHandle{target.slot, target.generation};
  const game::Handle attackerHandle{attacker.slot, attacker.generation};
  const auto *actor = scene.world().find(attackerHandle);
  require(actor && actor->target == targetHandle && !before.world.creatures[0].ai.motion &&
              before.world.creatures[0].ai.target == -1 &&
              pending.world.creatures[0].ai.behavior == 3 &&
              pending.world.creatures[0].ai.target == int(target.slot) &&
              pending.world.creatures[1].ai.target == before.world.creatures[1].ai.target &&
              pending.world.creatures[1].ai.behavior == before.world.creatures[1].ai.behavior,
          "Pending Attack did not bind only the selected Crocodile to its opponent");
  require(pending.native.tick == 0 && scene.world().state().tick == 0 &&
              pending.world.creatures[0].finePosition == before.world.creatures[0].finePosition &&
              scene.read().pixels == initial.pixels.pixels,
          "Requesting an Attack advanced the paused scene");
  require(scene.save(pendingPath).durable, "Pending Attack save was not durable");

  unsigned pursuitTick = 0, hitTick = 0;
  const auto initialHealth = pending.world.creatures[1].ai.health;
  unsigned health = initialHealth;
  auto hits = encounter::statistics(pending).hits;
  while (scene.tick() < 192 && !hitTick) {
    scene.step();
    const auto c = command_session::decode(scene.world().state().systems);
    const auto &from = c.world.creatures[0];
    const auto &to = c.world.creatures[1];
    const auto *worldActor = scene.world().find(attackerHandle);
    if (!pursuitTick && worldActor && worldActor->target == targetHandle &&
        from.ai.behavior == 3 && from.ai.motion &&
        !(from.finePosition == before.world.creatures[0].finePosition))
      pursuitTick = scene.tick();
    const auto nextHits = encounter::statistics(c).hits;
    if (to.ai.health < health && nextHits > hits && worldActor &&
        worldActor->target == targetHandle && from.ai.action == 10)
      hitTick = scene.tick();
    health = to.ai.health;
    hits = nextHits;
  }
  require(pursuitTick && hitTick > pursuitTick, "No target-bound pursuit followed by a hit");
  const auto hit = inspect(scene);
  require(hit.picks.count(attacker) && hit.picks.count(target) &&
              hit.bodies.at(attacker) != initial.bodies.at(attacker) &&
              hit.pixels.pixels != initial.pixels.pixels,
          "Combat did not change the committed actor pose and rendered scene");
  require(scene.save(hitPath).durable, "Attack hit save was not durable");
  std::cout << QJsonDocument(QJsonObject{
      {"attacker", QJsonArray{int(attacker.slot), int(attacker.generation)}},
      {"target", QJsonArray{int(target.slot), int(target.generation)}},
      {"actor_pixel", QJsonArray{actorX, actorY}}, {"target_pixel", QJsonArray{targetX, targetY}},
      {"pending_tick", int(pending.native.tick)}, {"pursuit_tick", int(pursuitTick)},
      {"hit_tick", int(hitTick)}, {"target_health", int(health)},
      {"renderer", QString::fromStdString(scene.driver().renderer)}})
      .toJson(QJsonDocument::Compact).constData() << '\n';
  return 0;
}

int checkAttackCleanup(const char *install, const char *checkpoint,
                       const std::filesystem::path &output) {
  constexpr unsigned lethalTick = 758, removalTick = 771;
  const SceneIdentity attacker{game::Family::creature, 0, 1};
  const SceneIdentity target{game::Family::creature, 1, 1};
  const game::Handle attackerHandle{attacker.slot, attacker.generation};
  const game::Handle targetHandle{target.slot, target.generation};
  auto scene = EncounterScene::open(install, checkpoint);
  const auto save = [&](const char *name) {
    require(scene.save(output / name).durable, "Cleanup checkpoint was not durable");
  };
  if (scene.tick() == 0) {
    const auto initial = inspect(scene);
    const auto &[ax, ay] = initial.picks.at(attacker);
    const auto &[tx, ty] = initial.picks.at(target);
    const auto selected = scene.pickActor(ax, ay);
    require(selected == attacker &&
                scene.requestOrder(*selected, tx, ty) == scene::EncounterOrderTarget{target},
            "Cleanup test could not order the displayed Crocodile to Attack");
    while (scene.tick() < lethalTick - 1)
      scene.step();
  }

  require(scene.tick() == lethalTick - 1, "Resume must start just before the lethal tick");
  const auto before = inspect(scene);
  const auto preHit = command_session::decode(scene.world().state().systems);
  const auto *actor = scene.world().find(attackerHandle);
  require(before.picks.count(target) && scene.selectable(target) && actor &&
              actor->target == targetHandle &&
              preHit.world.creatures.at(attacker.slot).ai.target == int(target.slot),
          "Pre-lethal target was not visible, selectable and bound to the attacker");
  save("pre-lethal.mnw");

  std::array<int, 2> lastBodyPixel{};
  QJsonArray lethalPixel, lastCorpsePixel;
  for (unsigned tick = lethalTick; tick <= removalTick; ++tick) {
    scene.step();
    const auto state = command_session::decode(scene.world().state().systems);
    const auto &from = state.world.creatures.at(attacker.slot).ai;
    const auto &to = state.world.creatures.at(target.slot).ai;
    const auto *survivor = scene.world().find(attackerHandle);
    require(scene.tick() == tick && scene.world().find(targetHandle) &&
                !to.health && !scene.selectable(target) && scene.selectable(attacker),
            "The target did not become stale at death with its descriptor retained");
    require(survivor && !survivor->target && from.target == -1 &&
                from.behavior != 3 && from.pending != 3,
            "Lethal damage left an Attack target or order on the survivor");
    const bool hasBody = std::any_of(scene.frame().queue.begin(), scene.frame().queue.end(),
        [&](const auto &entry) { return entry.actor == target && entry.draw.visible; });
    require(to.active == (tick < removalTick) && hasBody == to.active,
            "Displayed corpse lifetime did not match native removal");

    if (tick == lethalTick || tick == removalTick - 1) {
      const auto frame = inspect(scene);
      const auto &[x, y] = frame.picks.at(target);
      const auto bytes = game::encodeSnapshot(scene.world().state());
      require(!scene.requestOrder(attacker, x, y) &&
                  !scene.requestAttack(attacker, target) &&
                  !scene.requestAttack(target, attacker) &&
                  !scene.requestMove(target, moveX, moveY) &&
                  game::encodeSnapshot(scene.world().state()) == bytes,
              "A corpse click or stale selection admitted an order");
      lastBodyPixel = {x, y};
      if (tick == lethalTick) {
        lethalPixel = QJsonArray{x, y};
        save("lethal.mnw");
      } else {
        lastCorpsePixel = QJsonArray{x, y};
        save("last-corpse.mnw");
      }
    }
  }

  const auto removed = inspect(scene);
  require(!removed.bodies.count(target) &&
              !(scene.scene().pickActor(scene.frame(), lastBodyPixel[0], lastBodyPixel[1]) == target),
          "Removed corpse remained in the draw list or pick buffer");
  save("removed.mnw");
  const auto &[x, y] = removed.picks.at(attacker);
  const auto selected = scene.pickActor(x, y);
  const game::Point destination{1, 4, 3};
  require(selected == attacker &&
              scene.requestOrder(*selected, moveX, moveY) == scene::EncounterOrderTarget{destination} &&
              scene.tick() == removalTick && scene.read().pixels == removed.pixels.pixels,
          "Post-combat ground click did not admit the survivor's paused Move");
  save("move-pending.mnw");
  while (scene.tick() < removalTick + 128) {
    const auto *mover = scene.world().find(attackerHandle);
    require(mover && !mover->target, "Moving survivor reacquired a dead target");
    if (game::Point{mover->x, mover->y, mover->z} == destination)
      break;
    scene.step();
  }
  require(scene.tick() < removalTick + 128, "The survivor did not reach the picked stand");
  const auto arrived = inspect(scene);
  require(arrived.picks.count(attacker) && !arrived.bodies.count(target) &&
              arrived.bodies.at(attacker) != removed.bodies.at(attacker) &&
              arrived.pixels.pixels != removed.pixels.pixels,
          "The survivor's Move did not reach the displayed scene");
  save("move-arrived.mnw");
  std::cout << QJsonDocument(QJsonObject{
      {"pre_lethal_tick", int(lethalTick - 1)}, {"lethal_tick", int(lethalTick)},
      {"removal_tick", int(removalTick)}, {"move_arrived_tick", int(scene.tick())},
      {"pre_lethal_target_health", int(preHit.world.creatures.at(target.slot).ai.health)},
      {"lethal_corpse_pixel", lethalPixel}, {"last_corpse_pixel", lastCorpsePixel},
      {"survivor_pixel", QJsonArray{x, y}}, {"move_ground_pixel", QJsonArray{moveX, moveY}},
      {"destination", QJsonArray{destination.x, destination.y, destination.z}},
      {"renderer", QString::fromStdString(scene.driver().renderer)}})
      .toJson(QJsonDocument::Compact).constData() << '\n';
  return 0;
}

using Pixel = std::array<int, 2>;
struct ActorMask {
  SceneIdentity actor;
  render::PreparedSpriteFrame sprite;
  render::Rect clip;
  int left, top;

  std::size_t index(int x, int y) const {
    return std::size_t(y - top) * sprite.pixels.width + (x - left);
  }
};

struct Overlap {
  SceneIdentity front, rear;
  Pixel opaque, transparent;
};

std::optional<Overlap> findOverlap(EncounterScene &encounter) {
  std::vector<ActorMask> bodies;
  for (const auto &entry : encounter.frame().queue) {
    const auto &draw = entry.draw;
    if (!entry.actor || !draw.visible || !encounter.selectable(*entry.actor))
      continue;
    require(draw.viewport && draw.composite.mode == render::CompositeMode::copy,
            "Overlap test requires clipped copy draws");
    const auto &resource = encounter.scene().resources().resident(draw.resource);
    auto sprite = render::prepareSpriteFrame(std::get<assets::Sprite>(resource.image),
        draw.frame, draw.colours ? &*draw.colours : nullptr);
    const int left = draw.anchorX - sprite.originX, top = draw.anchorY - sprite.originY;
    const auto &clip = *draw.viewport;
    const render::Rect bounds{std::max(left, clip.left), std::max(top, clip.top),
                              std::min(left + sprite.pixels.width, clip.right),
                              std::min(top + sprite.pixels.height, clip.bottom)};
    bodies.push_back({*entry.actor, std::move(sprite), bounds, left, top});
  }
  if (bodies.size() != 2)
    return {};
  const auto &rear = bodies.front(), &front = bodies.back();
  std::vector<Pixel> opaque, transparent;
  for (int y = std::max(rear.clip.top, front.clip.top);
       y < std::min(rear.clip.bottom, front.clip.bottom); ++y) {
    for (int x = std::max(rear.clip.left, front.clip.left);
         x < std::min(rear.clip.right, front.clip.right); ++x) {
      const auto backIndex = rear.index(x, y), frontIndex = front.index(x, y);
      if (!rear.sprite.mask.pixels[backIndex])
        continue;
      if (!front.sprite.mask.pixels[frontIndex])
        transparent.push_back({x, y});
      else if (front.sprite.pixels.pixels[frontIndex] != rear.sprite.pixels.pixels[backIndex])
        opaque.push_back({x, y});
    }
  }
  if (opaque.empty() || transparent.empty())
    return {};

  std::vector<std::optional<SceneIdentity>> ownership;
  const auto frame = inspect(encounter, &ownership);
  // Terrain may cover a geometrically overlapping pair. Use the final CPU
  // raster to choose pixels where the expected actor really reaches the frame.
  const auto coveredBy = [&](const auto &candidates, SceneIdentity actor)
      -> std::optional<Pixel> {
    for (const auto &p : candidates)
      if (ownership[std::size_t(p[1]) * frame.pixels.width + p[0]] == actor)
        return p;
    return {};
  };
  const auto shared = coveredBy(opaque, front.actor);
  const auto through = coveredBy(transparent, rear.actor);
  if (!shared || !through)
    return {};
  return Overlap{front.actor, rear.actor, *shared, *through};
}

int checkOverlap(const char *install, const char *checkpoint,
                 const std::filesystem::path &output) {
  auto encounter = EncounterScene::open(install, checkpoint);
  auto overlap = findOverlap(encounter);
  if (encounter.tick() == 0) {
    const auto *attacker = encounter.world().find({0, 1});
    require(attacker && attacker->target == game::Handle{1, 1},
            "Overlap search requires the pending seed-17 Attack");
    while (!overlap && encounter.tick() < 757) {
      encounter.step();
      overlap = findOverlap(encounter);
    }
  }
  require(overlap.has_value(), "No opaque and transparent overlap before the lethal hit");
  const auto checkPicks = [&](const Overlap &p) {
    require(encounter.pickActor(p.opaque[0], p.opaque[1]) == p.front,
            "The opaque overlap selected the wrong Crocodile");
    require(encounter.pickActor(p.transparent[0], p.transparent[1]) == p.rear,
            "The transparent overlap did not select the rear Crocodile");
  };
  checkPicks(*overlap);
  const auto tick = encounter.tick();
  const auto state = game::encodeSnapshot(encounter.world().state());
  const auto original = encounter.read().pixels;
  require(encounter.save(output / "overlap.mnw").durable &&
              encounter.present().save(QString::fromStdString((output / "overlap.png").string())),
          "Could not save the overlap checkpoint and frame");

  constexpr int verticalPan = 8;
  encounter.pan(0, verticalPan);
  const auto panned = findOverlap(encounter);
  const auto translate = [](Pixel p) { return Pixel{p[0], p[1] - verticalPan}; };
  require(panned && panned->front == overlap->front && panned->rear == overlap->rear &&
              panned->opaque == translate(overlap->opaque) &&
              panned->transparent == translate(overlap->transparent),
          "The paused pan changed opaque or transparent ownership");
  checkPicks(*panned);
  require(encounter.tick() == tick && game::encodeSnapshot(encounter.world().state()) == state &&
              encounter.read().pixels != original,
          "Paused pan changed the World or left the original pixels on screen");
  require(encounter.present().save(QString::fromStdString((output / "panned.png").string())),
          "Could not save the panned frame");
  encounter.pan(0, -verticalPan);
  checkPicks(*overlap);
  require(encounter.read().pixels == original && game::encodeSnapshot(encounter.world().state()) == state,
          "Returning the camera changed the overlap frame or its checkpoint");

  const auto handle = [](SceneIdentity id) { return QJsonArray{int(id.slot), int(id.generation)}; };
  const auto point = [](Pixel p) { return QJsonArray{p[0], p[1]}; };
  std::cout << QJsonDocument(QJsonObject{
      {"tick", int(tick)}, {"front", handle(overlap->front)}, {"rear", handle(overlap->rear)},
      {"opaque", point(overlap->opaque)}, {"transparent", point(overlap->transparent)},
      {"panned_opaque", point(panned->opaque)}, {"panned_transparent", point(panned->transparent)},
      {"pan", QJsonArray{0, verticalPan}},
      {"renderer", QString::fromStdString(encounter.driver().renderer)}})
      .toJson(QJsonDocument::Compact).constData() << '\n';
  return 0;
}

int checkOverlapAttack(const char *install, const char *checkpoint,
                       const std::filesystem::path &output, bool resume) {
  auto encounter = EncounterScene::open(install, checkpoint);
  const SceneIdentity front{game::Family::creature, 1, 1};
  const SceneIdentity rear{game::Family::creature, 0, 1};
  const game::Handle attacker{front.slot, front.generation};
  const game::Handle target{rear.slot, rear.generation};
  const auto tick = encounter.tick();
  require(tick == 25, "Overlap Attack requires the tick-25 encounter");

  if (!resume) {
    const auto overlap = findOverlap(encounter);
    require(overlap && overlap->front == front && overlap->rear == rear,
            "Overlap Attack requires the displayed front and rear Crocodiles");
    const auto &[ox, oy] = overlap->opaque;
    const auto &[tx, ty] = overlap->transparent;
    const auto selected = encounter.pickActor(ox, oy);
    require(selected == front, "Opaque overlap did not select the front Crocodile");
    const auto beforeBytes = game::encodeSnapshot(encounter.world().state());
    const auto before = command_session::decode(encounter.world().state().systems);
    const auto &from = before.world.creatures.at(front.slot);
    const auto &to = before.world.creatures.at(rear.slot);
    const auto pixels = encounter.read().pixels;
    require(from.ai.behavior != 3 && from.ai.pending != 3,
            "The front Crocodile already has an explicit Attack");
    require(!encounter.requestOrder(*selected, ox, oy) &&
                game::encodeSnapshot(encounter.world().state()) == beforeBytes &&
                encounter.read().pixels == pixels,
            "Opaque self-click admitted an order or changed the paused state");
    require(encounter.requestOrder(*selected, tx, ty) == scene::EncounterOrderTarget{rear},
            "Transparent overlap did not order an Attack on the rear Crocodile");
    const auto changed = command_session::decode(encounter.world().state().systems);
    const auto &peer = changed.world.creatures.at(rear.slot);
    require(encounter.tick() == tick && changed.native.tick == tick &&
                changed.world.creatures.at(front.slot).finePosition == from.finePosition &&
                peer.finePosition == to.finePosition && peer.ai.target == to.ai.target &&
                peer.ai.behavior == to.ai.behavior && encounter.read().pixels == pixels,
            "Admitting the transparent Attack advanced the frame or ordered its target");
  }

  const auto checkTarget = [&] {
    auto c = command_session::decode(encounter.world().state().systems);
    const auto &a = c.world.creatures.at(front.slot).ai;
    const auto *entity = encounter.world().find(attacker);
    require(entity && entity->target == target && a.target == int(rear.slot) &&
                (a.behavior == 3 || a.pending == 3),
            "The Attack lost the rear Crocodile's native slot or World handle");
    return c;
  };
  const auto save = [&](const char *name) {
    const auto path = output / name;
    require(encounter.save(path.string() + ".mnw").durable &&
                encounter.present().save(QString::fromStdString(path.string() + ".png")),
            "Could not save the overlap Attack checkpoint and frame");
  };
  const auto pending = checkTarget();
  const auto beforeHealth = pending.world.creatures.at(rear.slot).ai.health;
  const auto beforeHits = encounter::statistics(pending).hits;
  save("pending");

  encounter.step();
  require(encounter.tick() == tick + 1, "Step did not commit one overlap Attack tick");
  checkTarget();
  inspect(encounter);
  save("step");
  unsigned hitTick = 0, health = beforeHealth;
  while (encounter.tick() < tick + 128) {
    const auto current = checkTarget();
    health = current.world.creatures.at(rear.slot).ai.health;
    const auto &a = current.world.creatures.at(front.slot).ai;
    if (health < beforeHealth && encounter::statistics(current).hits > beforeHits &&
        a.behavior == 3 && a.action == 10) {
      hitTick = encounter.tick();
      break;
    }
    encounter.step();
  }
  require(hitTick, "The ordered front Crocodile did not strike the rear Crocodile");
  inspect(encounter);
  save("hit");
  std::cout << QJsonDocument(QJsonObject{
      {"attacker", QJsonArray{int(front.slot), int(front.generation)}},
      {"target", QJsonArray{int(rear.slot), int(rear.generation)}},
      {"pending_tick", int(tick)}, {"step_tick", int(tick + 1)}, {"hit_tick", int(hitTick)},
      {"target_health_before", int(beforeHealth)}, {"target_health_after", int(health)},
      {"renderer", QString::fromStdString(encounter.driver().renderer)}})
      .toJson(QJsonDocument::Compact).constData() << '\n';
  return 0;
}

int checkQueuedAttack(const char *install, const char *checkpoint,
                      const std::filesystem::path &output) {
  constexpr unsigned midTick = 12, tickLimit = 192;
  const SceneIdentity mover{game::Family::creature, 0, 1};
  const SceneIdentity opponent{game::Family::creature, 1, 1};
  const game::Handle moverHandle{mover.slot, mover.generation};
  const game::Handle target{opponent.slot, opponent.generation};
  const game::Point destination{1, 4, 3};
  const command_session::model::Cell stand{destination.x, destination.y, destination.z};
  auto encounter = EncounterScene::open(install, checkpoint);
  const auto save = [&](const char *name) {
    const auto path = output / name;
    inspect(encounter);
    require(encounter.save(path.string() + ".mnw").durable &&
                encounter.present().save(QString::fromStdString(path.string() + ".png")),
            "Could not save the queued Attack checkpoint and frame");
  };
  const auto read = [&] { return command_session::decode(encounter.world().state().systems); };
  const auto waiting = [&](const auto &c) {
    const auto &a = c.world.creatures.at(mover.slot);
    const auto &e = c.execution.at(mover.slot);
    require(a.ai.behavior == 2 && a.ai.target == -1 && a.destination == stand &&
                c.generations.at(target.slot) == target.generation &&
                e.orders.size() == 2 && e.queuedCount == 2 &&
                e.orders.front().kind == 2 && e.orders.front().destination == stand &&
                e.orderCursor == e.orders.front().serial && e.orders.back().kind == 3 &&
                e.orders.back().target == int(target.slot),
            "Attack did not stay in the native queue behind the Move");
  };
  if (encounter.tick() == 0) {
    const auto frame = inspect(encounter);
    const auto &[mx, my] = frame.picks.at(mover);
    const auto &[tx, ty] = frame.picks.at(opponent);
    const auto selected = encounter.pickActor(mx, my);
    require(selected == mover, "Queued Attack test did not select the mover");
    const auto before = game::encodeSnapshot(encounter.world().state());
    require(!encounter.queueAttack(*selected, tx, ty) &&
                game::encodeSnapshot(encounter.world().state()) == before,
            "Queueing without an active Move changed the checkpoint");
    require(encounter.requestOrder(*selected, moveX, moveY) ==
                scene::EncounterOrderTarget{destination},
            "Ground click did not start the queued Attack fixture's Move");
    const auto moving = game::encodeSnapshot(encounter.world().state());
    require(!encounter.queueAttack(*selected, moveX, moveY) &&
                !encounter.queueAttack(*selected, mx, my) &&
                game::encodeSnapshot(encounter.world().state()) == moving,
            "Shift-click admitted a second Move or self-Attack");
    require(encounter.requestOrder(*selected, tx, ty, true) == scene::EncounterOrderTarget{opponent},
            "Shift-click did not queue the displayed opponent behind the Move");
    waiting(read());
    const auto queued = game::encodeSnapshot(encounter.world().state());
    require(!encounter.queueAttack(*selected, tx, ty) &&
                game::encodeSnapshot(encounter.world().state()) == queued &&
                encounter.tick() == 0 && encounter.read().pixels == frame.pixels.pixels,
            "Queueing changed the paused frame or accepted a duplicate Attack");
    while (encounter.tick() < midTick) {
      encounter.step();
      waiting(read());
    }
  }

  const auto mid = read();
  const auto &midActor = mid.world.creatures.at(mover.slot);
  require(encounter.tick() == midTick && midActor.ai.motion && !(midActor.ai.position == stand),
          "The queued Attack checkpoint is not mid-route");
  waiting(mid);
  requireOrders(encounter, mover, scene::EncounterOrderTarget{destination}, {opponent});
  const auto serial = mid.execution.at(mover.slot).orders.back().serial;
  const auto nextSerial = mid.execution.at(mover.slot).nextOrderSerial;
  save("mid-move");

  unsigned arrival = 0, delivery = 0, hit = 0;
  auto health = mid.world.creatures.at(opponent.slot).ai.health;
  auto hits = encounter::statistics(mid).hits;
  while (encounter.tick() < tickLimit && !hit) {
    encounter.step();
    const auto c = read();
    const auto &actor = c.world.creatures.at(mover.slot);
    const auto &a = actor.ai;
    const auto &e = c.execution.at(mover.slot);
    const auto *entity = encounter.world().find(moverHandle);
    require(entity && e.nextOrderSerial == nextSerial, "Queued Attack identity or serial changed");
    // The scheduler can start the Attack's pursuit in the same tick that
    // commits the Move endpoint, so use the committed cell and fine position.
    if (!arrival && a.position == stand && actor.finePosition.x == stand.x * 32 &&
        actor.finePosition.y == stand.y * 32)
      arrival = encounter.tick();
    if (!delivery && !e.orders.empty()) {
      require(e.orders.back().serial == serial && !entity->target &&
                  a.behavior != 3 && a.pending != 3,
              "The queued target changed or Attack started before delivery");
    } else {
      require(arrival && e.orders.empty() && !e.orderCursor && e.queuedCount == 0 &&
                  entity->target == target && a.target == int(target.slot) &&
                  (a.behavior == 3 || a.pending == 3),
              "The Attack was delivered before arrival, repeated, or lost its target");
      if (!delivery) {
        delivery = encounter.tick();
        save("attack");
      }
      if (c.world.creatures.at(opponent.slot).ai.health < health &&
          encounter::statistics(c).hits > hits && a.behavior == 3 && a.action == 10)
        hit = encounter.tick();
    }
    health = c.world.creatures.at(opponent.slot).ai.health;
    hits = encounter::statistics(c).hits;
  }
  require(arrival && delivery && hit, "The Move and queued Attack did not reach their milestones");
  save("hit");
  std::cout << QJsonDocument(QJsonObject{
      {"attacker", QJsonArray{int(mover.slot), int(mover.generation)}},
      {"target", QJsonArray{int(opponent.slot), int(opponent.generation)}},
      {"destination", QJsonArray{destination.x, destination.y, destination.z}},
      {"serial", int(serial)}, {"mid_tick", int(midTick)}, {"arrival_tick", int(arrival)},
      {"attack_tick", int(delivery)}, {"hit_tick", int(hit)}, {"target_health", int(health)},
      {"renderer", QString::fromStdString(encounter.driver().renderer)}})
      .toJson(QJsonDocument::Compact).constData() << '\n';
  return 0;
}

enum class MoveRedirectFixture { queuedAttack, queuedMoveAndAttack };

int checkMoveRedirect(const char *install, const char *checkpoint,
                      const std::filesystem::path &output, bool resume,
                      MoveRedirectFixture fixture = MoveRedirectFixture::queuedAttack) {
  constexpr unsigned redirectTick = 12;
  const bool hasWaitingMove = fixture == MoveRedirectFixture::queuedMoveAndAttack;
  const unsigned discardedHitTick = hasWaitingMove ? 120 : 108;
  constexpr int redirectX = 312, redirectY = 108;
  const SceneIdentity mover{game::Family::creature, 0, 1};
  const SceneIdentity opponent{game::Family::creature, 1, 1};
  const game::Point destination{2, 4, 3};
  const command_session::model::Cell stand{destination.x, destination.y, destination.z};
  const command_session::model::Cell oldStand{1, 4, 3};
  auto encounter = EncounterScene::open(install, checkpoint);
  const auto frame = inspect(encounter);
  require(encounter.tick() == redirectTick, "Redirect requires the tick-12 route checkpoint");
  const auto &[mx, my] = frame.picks.at(mover);
  const int invalidY = frame.pixels.height - 1;
  const auto read = [&] { return command_session::decode(encounter.world().state().systems); };
  const auto initial = read();
  const auto &from = initial.world.creatures.at(mover.slot);
  const auto &queue = initial.execution.at(mover.slot);
  const auto checkDiscarded = [&](const auto &c) {
    const auto &a = c.world.creatures.at(mover.slot).ai;
    const auto &e = c.execution.at(mover.slot);
    require(e.orders.empty() && e.queuedCount == 0 && e.queuedFlag == 0 &&
                e.nextOrderSerial == queue.nextOrderSerial &&
                a.behavior != 3 && a.pending != 3,
            "The redirect retained a waiting order or ran the discarded Attack");
  };
  if (!resume) {
    require(from.ai.behavior == 2 && from.ai.motion && from.destination == oldStand &&
                queue.orders.size() == (hasWaitingMove ? 3u : 2u) &&
                queue.queuedCount == queue.orders.size() && queue.orders.front().kind == 2 &&
                queue.orderCursor == queue.orders.front().serial,
            "Redirect requires a moving Crocodile with the expected waiting orders");
    const scene::EncounterOrderTarget oldMove = game::Point{oldStand.x, oldStand.y, oldStand.z};
    const std::vector<scene::EncounterOrderTarget> waiting = hasWaitingMove
        ? std::vector<scene::EncounterOrderTarget>{destination, opponent}
        : std::vector<scene::EncounterOrderTarget>{opponent};
    requireOrders(encounter, mover, oldMove, waiting);
    const auto selected = encounter.pickActor(mx, my);
    require(selected == mover, "Displayed mover did not select its checkpoint handle");
    const auto before = game::encodeSnapshot(encounter.world().state());
    require(!encounter.requestOrder(*selected, 0, invalidY) &&
                game::encodeSnapshot(encounter.world().state()) == before &&
                encounter.read().pixels == frame.pixels.pixels,
            "Invalid redirect changed the active Move, queue or displayed frame");
    const auto order = encounter.requestOrder(*selected, redirectX, redirectY);
    require(order == scene::EncounterOrderTarget{destination},
            "The redirect pixel did not admit the new stand");
    require(encounter.read().pixels == frame.pixels.pixels,
            "Requesting a redirect changed the paused frame");
  }

  const auto pending = read();
  const auto &a = pending.world.creatures.at(mover.slot);
  checkDiscarded(pending);
  requireOrders(encounter, mover, scene::EncounterOrderTarget{destination}, {}, true);
  require(encounter.tick() == redirectTick && a.destination == stand && a.ai.pending == 2 &&
              a.ai.motion && a.finePosition == from.finePosition,
          "The redirect did not replace the Move at the current tick");
  const auto save = [&](const char *name) {
    const auto path = output / name;
    inspect(encounter);
    require(encounter.save(path.string() + ".mnw").durable &&
                encounter.present().save(QString::fromStdString(path.string() + ".png")),
            "Could not save the redirected checkpoint and frame");
  };
  save("redirected");

  unsigned arrival = 0;
  while (encounter.tick() < discardedHitTick) {
    encounter.step();
    const auto c = read();
    checkDiscarded(c);
    const auto &actor = c.world.creatures.at(mover.slot);
    if (!arrival && actor.ai.position == stand &&
        actor.finePosition.x == stand.x * 32 && actor.finePosition.y == stand.y * 32) {
      arrival = encounter.tick();
      save("arrived");
    }
  }
  require(arrival, "The redirected Move did not reach the new stand");
  save("later");
  std::cout << QJsonDocument(QJsonObject{
      {"actor", QJsonArray{int(mover.slot), int(mover.generation)}},
      {"actor_pixel", QJsonArray{mx, my}}, {"invalid_pixel", QJsonArray{0, invalidY}},
      {"ground_pixel", QJsonArray{redirectX, redirectY}},
      {"destination", QJsonArray{destination.x, destination.y, destination.z}},
      {"redirect_tick", int(redirectTick)}, {"arrival_tick", int(arrival)},
      {"checked_through_tick", int(discardedHitTick)},
      {"renderer", QString::fromStdString(encounter.driver().renderer)}})
      .toJson(QJsonDocument::Compact).constData() << '\n';
  return 0;
}

int checkAttackRedirect(const char *install, const char *checkpoint,
                        const std::filesystem::path &output, bool resume) {
  constexpr unsigned requestTick = 12, discardedHitTick = 108;
  const SceneIdentity mover{game::Family::creature, 0, 1};
  const SceneIdentity opponent{game::Family::creature, 1, 1};
  const game::Handle moverHandle{mover.slot, mover.generation};
  const game::Handle target{opponent.slot, opponent.generation};
  const command_session::model::Cell oldStand{1, 4, 3};
  auto encounter = EncounterScene::open(install, checkpoint);
  const auto frame = inspect(encounter);
  const auto &[mx, my] = frame.picks.at(mover);
  const auto &[tx, ty] = frame.picks.at(opponent);
  const auto read = [&] { return command_session::decode(encounter.world().state().systems); };
  const auto initial = read();
  const auto &from = initial.world.creatures.at(mover.slot);
  const auto &queue = initial.execution.at(mover.slot);
  require(encounter.tick() == requestTick && from.ai.behavior == 2 &&
              from.ai.motion && from.destination == oldStand,
          "Attack replacement requires the tick-12 in-flight Move");
  if (!resume) {
    require(queue.queuedCount == 2 && queue.orders.size() == 2 &&
                queue.orders.front().kind == 2 &&
                queue.orderCursor == queue.orders.front().serial &&
                queue.orders.back().kind == 3 && queue.orders.back().target == int(target.slot),
            "Attack replacement requires the queued Attack behind the Move");
    const auto selected = encounter.pickActor(mx, my);
    require(selected == mover && encounter.pickActor(tx, ty) == opponent,
            "Displayed bodies did not expose their checkpoint handles");
    const auto before = game::encodeSnapshot(encounter.world().state());
    require(!encounter.requestOrder(*selected, mx, my) &&
                game::encodeSnapshot(encounter.world().state()) == before &&
                encounter.read().pixels == frame.pixels.pixels,
            "Self-click changed the active Move, queue or displayed frame");
    require(encounter.requestOrder(*selected, tx, ty) == scene::EncounterOrderTarget{opponent},
            "Plain opponent click did not replace the Move with an Attack");
    require(encounter.tick() == requestTick && encounter.read().pixels == frame.pixels.pixels,
            "Requesting an Attack changed the paused frame");
  }

  const auto checkQueue = [&](const auto &c) {
    const auto &e = c.execution.at(mover.slot);
    require(e.orders.empty() && !e.queuedCount && !e.queuedFlag &&
                e.nextOrderSerial == queue.nextOrderSerial,
            "The direct Attack retained or dispatched the old queue");
  };
  const auto checkTarget = [&](const auto &a) {
    const auto *entity = encounter.world().find(moverHandle);
    require(entity && entity->target == target && a.target == int(target.slot),
            "The direct Attack lost the displayed target handle");
  };
  const auto pending = read();
  const auto &start = pending.world.creatures.at(mover.slot);
  checkQueue(pending);
  checkTarget(start.ai);
  requireOrders(encounter, mover, scene::EncounterOrderTarget{opponent}, {}, true);
  require(start.ai.behavior == 2 && start.ai.pending == 3 && start.ai.motion &&
              start.ai.position == from.ai.position && start.finePosition == from.finePosition,
          "Attack did not wait for the in-flight segment");
  const auto save = [&](const char *name) {
    const auto path = output / name;
    inspect(encounter);
    require(encounter.save(path.string() + ".mnw").durable &&
                encounter.present().save(QString::fromStdString(path.string() + ".png")),
            "Could not save the replacement Attack checkpoint and frame");
  };
  save("pending");

  unsigned activation = 0, hit = 0, healthAtHit = 0;
  auto health = pending.world.creatures.at(target.slot).ai.health;
  auto hits = encounter::statistics(pending).hits;
  while (encounter.tick() < discardedHitTick) {
    encounter.step();
    const auto c = read();
    checkQueue(c);
    const auto &a = c.world.creatures.at(mover.slot).ai;
    const auto nextHealth = c.world.creatures.at(target.slot).ai.health;
    const auto nextHits = encounter::statistics(c).hits;
    if (!activation) {
      checkTarget(a);
      require(!(a.position == oldStand), "Attack waited for the old Move destination");
      if (a.behavior == 3) {
        require(!(a.position == from.ai.position), "Attack started before the segment completed");
        activation = encounter.tick();
        requireOrders(encounter, mover, scene::EncounterOrderTarget{opponent}, {});
        save("active");
      } else {
        require(a.behavior == 2 && a.pending == 3 && a.motion &&
                    a.position == from.ai.position,
                "The Attack did not wait at the native movement boundary");
      }
    }
    if (activation && !hit && nextHealth < health) {
      checkTarget(a);
      require(nextHits > hits && a.behavior == 3 && a.action == 10,
              "The first health change did not come from the direct Attack");
      hit = encounter.tick();
      healthAtHit = nextHealth;
      save("hit");
    }
    health = nextHealth;
    hits = nextHits;
  }
  require(activation && hit > activation, "The direct Attack did not activate and hit");
  save("later");
  std::cout << QJsonDocument(QJsonObject{
      {"attacker", QJsonArray{int(mover.slot), int(mover.generation)}},
      {"target", QJsonArray{int(target.slot), int(target.generation)}},
      {"attacker_pixel", QJsonArray{mx, my}}, {"target_pixel", QJsonArray{tx, ty}},
      {"request_tick", int(requestTick)}, {"activation_tick", int(activation)},
      {"hit_tick", int(hit)}, {"target_health_at_hit", int(healthAtHit)},
      {"checked_through_tick", int(discardedHitTick)},
      {"renderer", QString::fromStdString(encounter.driver().renderer)}})
      .toJson(QJsonDocument::Compact).constData() << '\n';
  return 0;
}

int checkQueuedMove(const char *install, const char *checkpoint,
                     const std::filesystem::path &output, bool resume) {
  constexpr unsigned queueTick = 12, tickLimit = 192;
  constexpr int secondX = 312, secondY = 108;
  const SceneIdentity mover{game::Family::creature, 0, 1};
  const command_session::model::Cell first{1, 4, 3}, second{2, 4, 3};
  auto encounter = EncounterScene::open(install, checkpoint);
  const auto frame = inspect(encounter);
  const auto &[mx, my] = frame.picks.at(mover);
  const int invalidY = frame.pixels.height - 1;
  const auto read = [&] { return command_session::decode(encounter.world().state().systems); };
  const auto initial = read();
  const auto &moving = initial.world.creatures.at(mover.slot);
  require(encounter.tick() == queueTick && moving.ai.behavior == 2 && moving.ai.motion &&
              moving.destination == first && !(moving.ai.position == first),
          "Queued Move requires the first Move in flight at tick 12");
  if (!resume) {
    const auto &before = initial.execution.at(mover.slot);
    require(before.orders.empty(), "Queued Move requires an empty queue");
    const auto selected = encounter.pickActor(mx, my);
    require(selected == mover && !encounter.scene().pickActor(encounter.frame(), secondX, secondY),
            "The fixture pixels did not pick the mover and bare ground");
    const auto beforeBytes = game::encodeSnapshot(encounter.world().state());
    require(!encounter.requestOrder(*selected, 0, invalidY, true) &&
                !encounter.requestOrder(*selected, mx, my, true) &&
                !encounter.requestOrder(*selected, moveX, moveY, true) &&
                game::encodeSnapshot(encounter.world().state()) == beforeBytes,
            "A refused queued click mutated the first route or queue");
    require(encounter.requestOrder(*selected, secondX, secondY, true) ==
                scene::EncounterOrderTarget{game::Point{second.x, second.y, second.z}},
            "Shift-right-click did not append the ground Move");
    const auto queued = game::encodeSnapshot(encounter.world().state());
    require(!encounter.requestOrder(*selected, secondX, secondY, true) &&
                game::encodeSnapshot(encounter.world().state()) == queued &&
                encounter.tick() == queueTick && encounter.read().pixels == frame.pixels.pixels,
            "A duplicate Move was admitted or queueing changed the paused frame");
  }

  const auto pending = read();
  const auto &initialQueue = pending.execution.at(mover.slot);
  require(initialQueue.orders.size() == 2, "Saved Move queue has the wrong length");
  const auto firstSerial = initialQueue.orders.front().serial;
  const auto secondSerial = initialQueue.orders.back().serial;
  const auto nextSerial = initialQueue.nextOrderSerial;
  if (!resume) {
    const auto oldNext = initial.execution.at(mover.slot).nextOrderSerial;
    require(firstSerial == oldNext && secondSerial == oldNext + 1 && nextSerial == oldNext + 2,
            "Queueing did not allocate exactly two native records");
  }
  const auto waiting = [&](const auto &c) {
    const auto &actor = c.world.creatures.at(mover.slot);
    const auto &e = c.execution.at(mover.slot);
    require(actor.ai.behavior == 2 && actor.destination == first &&
                e.queuedCount == 2 && !e.queuedFlag && e.orders.size() == 2 &&
                e.nextOrderSerial == nextSerial && e.orderCursor == firstSerial &&
                e.orders.front().kind == 2 && e.orders.front().destination == first &&
                e.orders.front().serial == firstSerial && e.orders.back().kind == 2 &&
                e.orders.back().destination == second && e.orders.back().serial == secondSerial,
            "The second Move did not wait behind the first");
  };
  waiting(pending);
  const scene::EncounterOrderTarget firstMove = game::Point{first.x, first.y, first.z};
  const scene::EncounterOrderTarget secondMove = game::Point{second.x, second.y, second.z};
  requireOrders(encounter, mover, firstMove, {secondMove});
  const auto &start = pending.world.creatures.at(mover.slot);
  require(start.ai.motion && start.finePosition == moving.finePosition,
          "Queueing moved the actor before Step");
  const auto save = [&](const char *name) {
    const auto path = output / name;
    inspect(encounter);
    require(encounter.save(path.string() + ".mnw").durable &&
                encounter.present().save(QString::fromStdString(path.string() + ".png")),
            "Could not save the queued Move checkpoint and frame");
  };
  save("queued");

  const auto atStand = [](const auto &actor, const auto &stand) {
    return actor.ai.position == stand && actor.finePosition.x == 32 * stand.x &&
           actor.finePosition.y == 32 * stand.y;
  };
  unsigned firstArrival = 0, handoff = 0, secondArrival = 0;
  while (encounter.tick() < tickLimit && !secondArrival) {
    encounter.step();
    const auto c = read();
    const auto &actor = c.world.creatures.at(mover.slot);
    const auto &e = c.execution.at(mover.slot);
    require(encounter.world().find({mover.slot, mover.generation}) &&
                e.nextOrderSerial == nextSerial,
            "The queued Move changed actor identity or allocated another command");
    if (!firstArrival && atStand(actor, first)) {
      firstArrival = encounter.tick();
      save("first");
    }
    if (!firstArrival)
      waiting(c);
    if (!handoff && actor.destination == second) {
      require(firstArrival && actor.ai.behavior == 2,
              "The second Move started before the first arrival");
      handoff = encounter.tick();
      requireOrders(encounter, mover, secondMove, {});
    }
    if (handoff && atStand(actor, second)) {
      require(e.orders.empty() && !e.queuedCount && !e.queuedFlag && !e.orderCursor,
              "The queue did not drain at the second arrival");
      secondArrival = encounter.tick();
      requireOrders(encounter, mover, std::nullopt, {});
      save("second");
    } else if (handoff) {
      require(actor.destination == second && e.orders.size() == 1 && e.queuedCount == 1 &&
                  e.orderCursor == secondSerial && e.orders.front().serial == secondSerial,
              "The second Move did not retain its active queue record");
    }
  }
  require(firstArrival && handoff >= firstArrival && secondArrival > handoff,
          "The queued Moves did not reach both stands");
  std::cout << QJsonDocument(QJsonObject{
      {"actor", QJsonArray{int(mover.slot), int(mover.generation)}},
      {"actor_pixel", QJsonArray{mx, my}}, {"invalid_pixel", QJsonArray{0, invalidY}},
      {"ground_pixel", QJsonArray{secondX, secondY}},
      {"first_stand", QJsonArray{first.x, first.y, first.z}},
      {"second_stand", QJsonArray{second.x, second.y, second.z}},
      {"queue_tick", int(queueTick)}, {"first_arrival_tick", int(firstArrival)},
      {"handoff_tick", int(handoff)}, {"second_arrival_tick", int(secondArrival)},
      {"renderer", QString::fromStdString(encounter.driver().renderer)}})
      .toJson(QJsonDocument::Compact).constData() << '\n';
  return 0;
}

int checkMoveMoveAttack(const char *install, const char *checkpoint,
                        const std::filesystem::path &output, bool resume) {
  constexpr unsigned queueTick = 12, tickLimit = 192;
  const SceneIdentity mover{game::Family::creature, 0, 1};
  const SceneIdentity opponent{game::Family::creature, 1, 1};
  const game::Handle moverHandle{mover.slot, mover.generation};
  const game::Handle target{opponent.slot, opponent.generation};
  const command_session::model::Cell first{1, 4, 3}, second{2, 4, 3};
  const scene::EncounterOrderTarget firstMove = game::Point{first.x, first.y, first.z};
  const scene::EncounterOrderTarget secondMove = game::Point{second.x, second.y, second.z};
  const scene::EncounterOrderTarget attack = opponent;
  auto encounter = EncounterScene::open(install, checkpoint);
  const auto frame = inspect(encounter);
  const auto &[mx, my] = frame.picks.at(mover);
  const auto &[tx, ty] = frame.picks.at(opponent);
  const auto read = [&] { return command_session::decode(encounter.world().state().systems); };
  const auto initial = read();
  const auto &original = initial.world.creatures.at(mover.slot);
  require(encounter.tick() == queueTick && original.ai.motion &&
              original.destination == first,
          "The Attack append needs the tick-12 in-flight Move");
  if (!resume) {
    requireOrders(encounter, mover, firstMove, {secondMove});
    const auto selected = encounter.pickActor(mx, my);
    require(selected == mover && encounter.pickActor(tx, ty) == opponent,
            "The displayed bodies did not expose their checkpoint handles");
    require(encounter.requestOrder(*selected, tx, ty, true) == attack,
            "Shift-right-click did not append the Attack after both Moves");
    const auto queued = game::encodeSnapshot(encounter.world().state());
    require(!encounter.requestOrder(*selected, tx, ty, true) &&
                game::encodeSnapshot(encounter.world().state()) == queued &&
                encounter.tick() == queueTick && encounter.read().pixels == frame.pixels.pixels,
            "A repeated Attack changed the paused checkpoint or frame");
  }

  requireOrders(encounter, mover, firstMove, {secondMove, attack});
  const auto queued = read();
  const auto &start = queued.world.creatures.at(mover.slot);
  const auto &execution = queued.execution.at(mover.slot);
  require(start.ai.behavior == 2 && start.ai.target < 0 &&
              start.finePosition == original.finePosition &&
              execution.orders.size() == 3 && execution.queuedCount == 3 &&
              !execution.queuedFlag && execution.orderCursor == execution.orders.front().serial,
          "Appending an Attack changed the current Move");
  const auto firstSerial = execution.orders[0].serial;
  const auto secondSerial = execution.orders[1].serial;
  const auto attackSerial = execution.orders[2].serial;
  const auto nextSerial = execution.nextOrderSerial;
  if (!resume) {
    const auto &before = initial.execution.at(mover.slot);
    require(before.orders.size() == 2 && before.orders[0].serial == firstSerial &&
                before.orders[1].serial == secondSerial &&
                attackSerial == before.nextOrderSerial && nextSerial == attackSerial + 1,
            "Appending the Attack replaced a Move or allocated an extra record");
  }
  const auto save = [&](const char *name) {
    const auto path = output / name;
    inspect(encounter);
    require(encounter.save(path.string() + ".mnw").durable &&
                encounter.present().save(QString::fromStdString(path.string() + ".png")),
            "Could not save the Move, Move, Attack checkpoint and frame");
  };
  save("queued");
  const auto atStand = [](const auto &actor, const auto &stand) {
    return actor.ai.position == stand && actor.finePosition.x == 32 * stand.x &&
           actor.finePosition.y == 32 * stand.y;
  };
  const auto waiting = [&](const auto &c, bool afterFirst) {
    const auto &e = c.execution.at(mover.slot);
    const auto &actor = c.world.creatures.at(mover.slot);
    require(actor.ai.behavior == 2 && actor.ai.pending != 3 && actor.ai.target < 0 &&
                actor.destination == (afterFirst ? second : first) &&
                e.orders.size() == (afterFirst ? 2u : 3u) &&
                e.queuedCount == e.orders.size() &&
                e.orderCursor == (afterFirst ? secondSerial : firstSerial) &&
                e.orders.back().kind == 3 && e.orders.back().serial == attackSerial &&
                e.orders.back().target == int(target.slot),
            "The Attack did not wait behind both native Moves");
  };
  waiting(queued, false);

  unsigned firstArrival = 0, secondArrival = 0, delivery = 0, hit = 0;
  auto health = queued.world.creatures.at(target.slot).ai.health;
  auto hits = encounter::statistics(queued).hits;
  while (encounter.tick() < tickLimit && !hit) {
    encounter.step();
    const auto c = read();
    const auto &actor = c.world.creatures.at(mover.slot);
    const auto &a = actor.ai;
    const auto &e = c.execution.at(mover.slot);
    const auto *entity = encounter.world().find(moverHandle);
    require(entity && e.nextOrderSerial == nextSerial,
            "The Move, Move, Attack sequence changed actor identity or allocated another record");
    if (!firstArrival && atStand(actor, first)) {
      firstArrival = encounter.tick();
      requireOrders(encounter, mover, secondMove, {attack});
      save("first");
    }
    if (!secondArrival && atStand(actor, second)) {
      require(firstArrival, "The second Move completed before the first");
      secondArrival = encounter.tick();
      save("second");
    }
    if (!secondArrival || (!delivery && !entity->target)) {
      require(!entity->target, "The queued Attack selected its target before the second stand");
      waiting(c, firstArrival != 0);
    } else {
      require(e.orders.empty() && !e.queuedCount && !e.orderCursor &&
                  entity->target == target && a.target == int(target.slot) &&
                  (a.behavior == 3 || a.pending == 3),
              "The final Attack did not consume its queue record and bind its World target");
      if (!delivery) {
        delivery = encounter.tick();
        requireOrders(encounter, mover, attack, {}, a.pending == 3);
      }
      if (c.world.creatures.at(target.slot).ai.health < health &&
          encounter::statistics(c).hits > hits && a.behavior == 3 && a.action == 10)
        hit = encounter.tick();
    }
    health = c.world.creatures.at(target.slot).ai.health;
    hits = encounter::statistics(c).hits;
  }
  require(firstArrival && secondArrival > firstArrival && delivery >= secondArrival && hit > delivery,
          "The sequence did not reach both stands and the first hit in order");
  save("hit");
  std::cout << QJsonDocument(QJsonObject{
      {"actor", QJsonArray{int(mover.slot), int(mover.generation)}},
      {"target", QJsonArray{int(opponent.slot), int(opponent.generation)}},
      {"actor_pixel", QJsonArray{mx, my}}, {"target_pixel", QJsonArray{tx, ty}},
      {"queue_tick", int(queueTick)}, {"first_arrival_tick", int(firstArrival)},
      {"second_arrival_tick", int(secondArrival)}, {"attack_tick", int(delivery)},
      {"hit_tick", int(hit)}, {"target_health", int(health)}, {"attack_serial", int(attackSerial)},
      {"renderer", QString::fromStdString(encounter.driver().renderer)}})
      .toJson(QJsonDocument::Compact).constData() << '\n';
  return 0;
}
} // namespace

int main(int argc, char **argv) try {
  QGuiApplication app(argc, argv);
  if (argc == 6 && std::string_view(argv[1]) == "--move")
    return checkMove(argv[2], argv[3], argv[4], argv[5]);
  if (argc == 6 && std::string_view(argv[1]) == "--attack")
    return checkAttack(argv[2], argv[3], argv[4], argv[5]);
  if (argc == 5 && std::string_view(argv[1]) == "--attack-cleanup")
    return checkAttackCleanup(argv[2], argv[3], argv[4]);
  if (argc == 5 && std::string_view(argv[1]) == "--overlap")
    return checkOverlap(argv[2], argv[3], argv[4]);
  if (argc == 5 && std::string_view(argv[1]) == "--overlap-attack")
    return checkOverlapAttack(argv[2], argv[3], argv[4], false);
  if (argc == 5 && std::string_view(argv[1]) == "--resume-overlap-attack")
    return checkOverlapAttack(argv[2], argv[3], argv[4], true);
  if (argc == 5 && std::string_view(argv[1]) == "--queued-attack")
    return checkQueuedAttack(argv[2], argv[3], argv[4]);
  if (argc == 5 && std::string_view(argv[1]) == "--move-redirect")
    return checkMoveRedirect(argv[2], argv[3], argv[4], false);
  if (argc == 5 && std::string_view(argv[1]) == "--resume-move-redirect")
    return checkMoveRedirect(argv[2], argv[3], argv[4], true);
  if (argc == 5 && std::string_view(argv[1]) == "--sequence-redirect")
    return checkMoveRedirect(argv[2], argv[3], argv[4], false, MoveRedirectFixture::queuedMoveAndAttack);
  if (argc == 5 && std::string_view(argv[1]) == "--resume-sequence-redirect")
    return checkMoveRedirect(argv[2], argv[3], argv[4], true, MoveRedirectFixture::queuedMoveAndAttack);
  if (argc == 5 && std::string_view(argv[1]) == "--attack-redirect")
    return checkAttackRedirect(argv[2], argv[3], argv[4], false);
  if (argc == 5 && std::string_view(argv[1]) == "--resume-attack-redirect")
    return checkAttackRedirect(argv[2], argv[3], argv[4], true);
  if (argc == 5 && std::string_view(argv[1]) == "--queued-move")
    return checkQueuedMove(argv[2], argv[3], argv[4], false);
  if (argc == 5 && std::string_view(argv[1]) == "--resume-queued-move")
    return checkQueuedMove(argv[2], argv[3], argv[4], true);
  if (argc == 5 && std::string_view(argv[1]) == "--move-move-attack")
    return checkMoveMoveAttack(argv[2], argv[3], argv[4], false);
  if (argc == 5 && std::string_view(argv[1]) == "--resume-move-move-attack")
    return checkMoveMoveAttack(argv[2], argv[3], argv[4], true);
  if (argc != 5)
    throw std::invalid_argument(
        "encounter-scene-test INSTALL INITIAL_CHECKPOINT MOVED_CHECKPOINT SAVE_PATH");
  auto encounter = EncounterScene::open(argv[1], argv[2]);
  const auto initial = inspect(encounter);
  require(encounter.tick() == 0 && initial.bodies.size() == 2 &&
              initial.picks.size() == 2,
          "Initial frame does not show both fixture actors");
  auto copy = encounter.frame();
  const auto &[id, hit] = *initial.picks.begin();
  copy.queue.clear();
  require(encounter.scene().pickActor(copy, hit[0], hit[1]) == id,
          "Picking uses a mutable plan in place of the displayed queue");
  const auto stable = game::encodeSnapshot(encounter.world().state());
  encounter.pan(8, 0);
  require(game::encodeSnapshot(encounter.world().state()) == stable &&
              encounter.tick() == 0 && encounter.read().pixels != initial.pixels.pixels,
          "Paused camera pan changed the tick or failed to change the frame");
  encounter.pan(-8, 0);
  require(encounter.read().pixels == initial.pixels.pixels,
          "Returning to the paused camera changed the original frame");

  bool checkedInMotion = false;
  while (encounter.tick() < 24) {
    encounter.step();
    if (!checkedInMotion) {
      auto c = command_session::decode(encounter.world().state().systems);
      const auto moving = std::find_if(
          c.world.creatures.begin(), c.world.creatures.end(),
          [](const auto &actor) { return actor.ai.motion; });
      if (moving != c.world.creatures.end()) {
        require(inspect(encounter).picks.size() == 2,
                "Route tick did not show both checkpoint actors");
        const auto slot = moving->ai.slot;
        auto &route = c.actions.segments.at(slot);
        route.route.at(route.cursor).position.x = std::numeric_limits<int>::max();
        c.execution.at(slot).moveVariant = 0;
        auto bad = encounter.world().state();
        bad.systems = command_session::encode(c);
        bool rejected = false;
        try {
          EncounterScene invalid(argv[1], std::move(bad));
        } catch (const std::invalid_argument &error) {
          rejected = std::string_view(error.what()) ==
                     "View-zero Crocodile route leaves the crop";
        }
        require(rejected, "Out-of-crop route endpoint reached body placement");
        checkedInMotion = true;
      }
    }
  }
  require(checkedInMotion, "No committed route-motion pose before tick 24");
  const auto moved = inspect(encounter);
  const auto expected = game::readSnapshot(argv[3]);
  require(game::encodeSnapshot(encounter.world().state()) ==
              game::encodeSnapshot(expected),
          "Scene ticks diverged from the headless encounter");
  require(moved.bodies.size() == 2 && moved.picks.size() == 2 &&
              moved.pixels.pixels != initial.pixels.pixels,
          "Movement failed to change the visible frame");
  for (const auto &[id, body] : moved.bodies) {
    const auto &before = initial.bodies.at(id);
    require(std::get<0>(body) != std::get<0>(before) ||
                std::get<1>(body) != std::get<1>(before),
            "A moving actor's draw anchor stayed at its initial placement");
  }
  require(encounter.save(argv[4]).durable, "Native Save was not durable");

  // The encounter has a fixed pool. A coherent next-generation state exercises
  // World identity revalidation without giving this fixture a spawn service.
  {
    auto recycled = expected;
    auto c = command_session::decode(recycled.systems);
    const auto id = initial.picks.begin()->first;
    ++recycled.slots[id.slot].generation;
    ++c.generations[id.slot];
    for (auto &slot : recycled.slots)
      if (slot.entity && slot.entity->target && slot.entity->target->slot == id.slot)
        ++slot.entity->target->generation;
    recycled.systems = command_session::encode(c);
    EncounterScene successor(argv[1], std::move(recycled));
    const auto next = inspect(successor);
    auto newId = id;
    ++newId.generation;
    const auto beforeMove = game::encodeSnapshot(successor.world().state());
    require(!successor.selectable(id) && !successor.ordersFor(id) &&
                successor.selectable(newId) &&
                next.picks.count(newId) && !successor.requestMove(id, moveX, moveY) &&
                !successor.requestAttack({game::Family::creature, 1, 1}, id) &&
                game::encodeSnapshot(successor.world().state()) == beforeMove,
            "A recycled slot accepted a selection from its prior generation");
  }

  // Verify 120 Hz interpolated subframe post-draw & quantized water-draw caching.
  {
    EncounterScene cacheScene(argv[1], expected);
    cacheScene.setInWorldAmbientEnvironment(false);
    cacheScene.stepSimulationOnly();
    cacheScene.renderInterpolated(0.2);
    const auto hitsAfterFirst = cacheScene.postDrawCacheHits();
    const auto statsFirst = cacheScene.lastVfxStats();
    const auto postCountFirst = cacheScene.frame().postDraws.size();
    const auto pixelsFirst = cacheScene.read().pixels;
    cacheScene.renderInterpolated(0.5);
    cacheScene.renderInterpolated(0.8);
    require(cacheScene.postDrawCacheHits() >= hitsAfterFirst + 2u,
            "Interpolated subframes on a static tick failed to hit post-draw cache");
    const auto statsCached = cacheScene.lastVfxStats();
    require(statsCached.fowShadedTiles == statsFirst.fowShadedTiles &&
                statsCached.vfxDraws == statsFirst.vfxDraws &&
                statsCached.fowDraws == statsFirst.fowDraws &&
                cacheScene.frame().postDraws.size() == postCountFirst,
            "Cached post-draw stats or count diverged from uncached subframe");
    // Re-rendering at the exact same alpha on an idle tick produces identical pixels.
    cacheScene.renderInterpolated(0.2);
    require(cacheScene.read().pixels == pixelsFirst,
            "Cached post-draw frame pixels diverged from uncached render");
    const auto hitsBeforePan = cacheScene.postDrawCacheHits();
    cacheScene.pan(1, 0, true);
    require(cacheScene.postDrawCacheHits() == hitsBeforePan,
            "Camera pan failed to invalidate post-draw cache");
    const auto hitsBeforeStep = cacheScene.postDrawCacheHits();
    cacheScene.stepSimulationOnly();
    cacheScene.renderInterpolated(0.25);
    require(cacheScene.postDrawCacheHits() == hitsBeforeStep,
            "Simulation tick advance failed to invalidate post-draw cache");

    // Animated weather must bypass whole-postDraw caching across distinct alphas,
    // while quantized water draws still hit cachedWaterDraws_ when water is present.
    render::WeatherConfig rain{};
    rain.kind = render::WeatherKind::rain;
    rain.intensity = 0.6f;
    cacheScene.setWeatherOverride(rain);
    cacheScene.setInWorldAmbientEnvironment(true);
    const auto hitsBeforeWeather = cacheScene.postDrawCacheHits();
    const auto waterHitsBefore = cacheScene.waterDrawCacheHits();
    cacheScene.renderInterpolated(0.25);
    const auto waterTilesFound = cacheScene.lastVfxStats().waterTiles;
    cacheScene.renderInterpolated(0.75);
    require(cacheScene.postDrawCacheHits() == hitsBeforeWeather,
            "Animated weather unexpectedly hit static post-draw cache across distinct alphas");
    if (waterTilesFound > 0u) {
      require(cacheScene.waterDrawCacheHits() > waterHitsBefore,
              "Quantized water draws failed to hit water cache during animated weather");
    }
  }

  unsigned death = 0;
  while (encounter.tick() < 1024 && !death) {
    encounter.step();
    for (const auto &[id, point] : moved.picks) {
      if (!encounter.selectable(id)) {
        require(encounter.world().find({id.slot, id.generation}),
                "Death test expected a retained fixed-pool World descriptor");
        const auto &plan = encounter.frame();
        require(!(encounter.scene().pickActor(plan, point[0], point[1]) == id) ||
                    !encounter.pickActor(point[0], point[1]),
                "An opaque dying actor remained selectable");
        const auto beforeMove = game::encodeSnapshot(encounter.world().state());
        const SceneIdentity survivor{game::Family::creature, 1 - id.slot, 1};
        require(!encounter.requestMove(id, moveX, moveY) &&
                    !encounter.requestAttack(survivor, id) &&
                    !encounter.requestAttack(id, survivor) &&
                    game::encodeSnapshot(encounter.world().state()) == beforeMove,
                "A dying Crocodile accepted or became the target of an order");
        death = encounter.tick();
      }
    }
  }
  require(death && death < 1024, "Seed 17 did not make a selection stale at death");
  std::cout << "Verified two actors, 24 live ticks, pan, Save, recycled generation"
               " and route bounds, with death at tick " << death << '\n';
  return 0;
} catch (const std::exception &error) {
  std::cerr << error.what() << '\n';
  return 1;
}
