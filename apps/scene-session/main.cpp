#include "../../game/persistence/snapshot.hpp"
#include "actor_body_source.hpp"
#include "session.hpp"
#ifdef MNM_ENCOUNTER_SCENE
#include "encounter_scene.hpp"
#include <QJsonArray>
#endif
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <fstream>
#include <iostream>
#include <string_view>

namespace {
mnm::assets::Bytes readInput(const char *path, std::streamoff limit) {
  std::ifstream input(path, std::ios::binary | std::ios::ate);
  if (!input || input.tellg() < 0 || input.tellg() > limit)
    throw std::runtime_error(
        "Scene input exceeds its size limit or cannot be read");
  mnm::assets::Bytes bytes(static_cast<std::size_t>(input.tellg()));
  input.seekg(0);
  input.read(reinterpret_cast<char *>(bytes.data()),
             std::streamsize(bytes.size()));
  if (!input)
    throw std::runtime_error("Scene input read failed");
  return bytes;
}
} // namespace

int main(int argc, char **argv) try {
  QGuiApplication app(argc, argv);
#ifdef MNM_ENCOUNTER_SCENE
  if (argc == 5 && std::string_view(argv[1]) == "--encounter") {
    auto encounter = mnm::scene::EncounterScene::open(argv[2], argv[3]);
    if (!encounter.present().save(QString::fromLocal8Bit(argv[4])))
      throw std::runtime_error("Could not save encounter scene image");
    QJsonArray actors;
    for (const auto &entry : encounter.frame().queue) {
      if (entry.actor && entry.draw.visible)
        actors.append(QJsonObject{
            {"slot", int(entry.actor->slot)},
            {"generation", qint64(entry.actor->generation)},
            {"frame", qint64(entry.draw.frame)},
            {"x", entry.draw.anchorX},
            {"y", entry.draw.anchorY}});
    }
    std::cout << QJsonDocument(QJsonObject{
                     {"success", true}, {"tick", qint64(encounter.tick())},
                     {"actors", actors},
                     {"renderer", QString::fromStdString(encounter.driver().renderer)}})
                     .toJson(QJsonDocument::Compact).constData() << '\n';
    return 0;
  }
#endif
  const bool actorBodies =
      argc == 6 && std::string_view(argv[1]) == "--actor-bodies";
  if (argc != 5 && !actorBodies) {
    std::cerr << "Usage: native-scene-session ASSET_ROOT MANIFEST_PATH "
                 "WORLD_CHECKPOINT OUTPUT.png\n"
                 "       native-scene-session --actor-bodies ASSET_ROOT "
                 "MANIFEST_PATH BODY_FRAME.json OUTPUT.png\n";
#ifdef MNM_ENCOUNTER_SCENE
    std::cerr << "       native-scene-session --encounter ASSET_ROOT "
                 "ENCOUNTER_CHECKPOINT OUTPUT.png\n";
#endif
    return 2;
  }
  const auto first = actorBodies ? 2 : 1;
  using namespace mnm;
  auto created = assets::AssetStore::create(argv[first]);
  if (auto *e = std::get_if<assets::Error>(&created))
    throw std::runtime_error(e->detail);
  auto store = std::get<assets::AssetStore>(std::move(created));
  auto manifest = scene::decodeSceneManifest(
      readInput(argv[first + 1], 1024 * 1024), store);
  const auto profiles = manifest.types;
  render::GlBlitter gl;
  scene::SceneSession session(gl, std::move(store), std::move(manifest));
  const auto source = [&] {
    if (actorBodies) {
      const auto &map = session.map().map();
      return scene::decodeActorBodyFrame(
          readInput(argv[first + 2], 64 * 1024),
          {int(map.width), int(map.height), int(map.layers)}, profiles);
    }
    const auto state = game::readSnapshot(argv[first + 2]);
    return scene::worldSceneSnapshot(
        state, game::decodeCombat(state.systems), profiles, 1, 1);
  }();
  if (actorBodies && session.camera().view != source.sourceView) {
    auto camera = session.camera();
    camera.view = source.sourceView;
    session.setCamera(camera);
  }
  auto plan = session.prepare(source);
  session.render(plan);
  auto image = session.present();
  if (!image.save(QString::fromLocal8Bit(argv[first + 3])))
    throw std::runtime_error("Could not save scene image");
  std::cout << QJsonDocument(
                   QJsonObject{{"success", true},
                               {"entities", int(source.entities.size())},
                               {"draws", int(plan.queue.size())},
                               {"width", image.width()},
                               {"height", image.height()}})
                   .toJson(QJsonDocument::Compact)
                   .constData()
            << '\n';
  return 0;
} catch (const std::exception &e) {
  std::cerr << e.what() << '\n';
  return 1;
}
