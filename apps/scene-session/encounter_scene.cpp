#include "encounter_scene.hpp"
#include "../native-encounter/encounter.hpp"
#include "../../reconstruction/rendering/terrain_camera.hpp"
#include <stdexcept>

namespace mnm::scene {
namespace {
const assets::ResourceId body{assets::ResourceKind::creature, "crocodile"};

game::CreatureRuleSession restore(game::State saved,
                                  const encounter::Profile &profile) {
  game::World world(0);
  world.restore(std::move(saved));
  return {std::move(world), encounter::runtime(profile)};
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
        const auto profile = encounter::decodeInputs(std::move(installed));
        bindings_ = nativeSceneBindings(profile.native, {body},
                                        profile.initial.native.profileStamp);
        bindings_.crocodileViewZero = true;
        return restore(std::move(saved), profile);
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
  manifest.viewport = {0, 0, 768, 432};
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
  const auto *entity = world().find({identity.slot, identity.generation});
  if (!entity || identity.family != game::Family::creature ||
      entity->family != identity.family)
    return false;
  const auto c = command_session::decode(world().state().systems);
  const auto &actor = c.world.creatures.at(identity.slot).ai;
  return actor.active && actor.health > 0;
}

std::optional<SceneIdentity> EncounterScene::pickActor(int x, int y) const {
  const auto identity = scene_->pickActor(frame_, x, y);
  return identity && selectable(*identity) ? identity : std::nullopt;
}
} // namespace mnm::scene
