#include "../apps/scene-session/encounter_scene.hpp"
#include "../apps/command-session/runtime.hpp"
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

struct FrameResult {
  render::Image pixels;
  std::map<SceneIdentity, std::array<int, 2>> picks;
  std::map<SceneIdentity, std::tuple<int, int, std::size_t>> bodies;
};
FrameResult inspect(EncounterScene &encounter) {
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
        // The frame's fixed view-zero camera starts at crop cell (0,0).
        require(camera.view == 0 && camera.column == 6 && camera.row == 6 &&
                    draw.anchorX == 384 + 32 * (p.x - p.y) + std::int32_t(record.metadata[0]) &&
                    draw.anchorY == 72 + 16 * (p.x + p.y) - actor.finePosition.z +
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
  for (const auto &[id, point] : result.picks)
    require(encounter.pickActor(point[0], point[1]) == id,
            "Displayed opaque Crocodile pixel did not pick its checkpoint handle");
  require(!encounter.pickActor(0, image.height - 1) &&
              !encounter.pickActor(-1, 0),
          "Outside or background pixel selected an actor");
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
              game::encodeSnapshot(encounter.world().state()) == game::encodeSnapshot(beforeState),
          "Background or stale selection admitted a Move");
  const auto ground = encounter.scene().pickGround(encounter.frame(), moveX, moveY).ground;
  require(ground && ground->column == 1 && ground->row == 4 && ground->layer == 3,
          "The ground pixel no longer picks its fixture tile");
  const game::Point destination{1, 4, 3};
  require(encounter.requestMove(*selected, moveX, moveY) == destination,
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
} // namespace

int main(int argc, char **argv) try {
  QGuiApplication app(argc, argv);
  if (argc == 6 && std::string_view(argv[1]) == "--move")
    return checkMove(argv[2], argv[3], argv[4], argv[5]);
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
    require(!successor.selectable(id) && successor.selectable(newId) &&
                next.picks.count(newId) && !successor.requestMove(id, moveX, moveY) &&
                game::encodeSnapshot(successor.world().state()) == beforeMove,
            "A recycled slot accepted a selection from its prior generation");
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
        require(!encounter.requestMove(id, moveX, moveY) &&
                    game::encodeSnapshot(encounter.world().state()) == beforeMove,
                "A dying Crocodile accepted a Move");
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
