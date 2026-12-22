#include "../apps/gameplay-hud/native_input_router.hpp"
#include "../apps/scene-session/battle_viewer.hpp"
#include "../apps/scene-session/encounter_hud_adapter.hpp"
#include "../apps/scene-session/encounter_scene.hpp"
#include <QApplication>
#include <QLabel>
#include <QPushButton>
#include <QSignalSpy>
#include <QTest>
#include <filesystem>
#include <iostream>
#include <set>
#include <stdexcept>

namespace {
using namespace mnm;
using namespace mnm::scene;
namespace fs = std::filesystem;

void check(bool condition, const std::string &reason) {
  if (!condition)
    throw std::runtime_error(reason);
}

void testInstalledCursors(const fs::path &install) {
  hud::NativeCursorSet cursors;
  const int loaded = cursors.loadFromDirectory(install / "Cursors");
  check(loaded >= 10, "expected >= 10 installed .cur cursors loaded, got " + std::to_string(loaded));
  check(cursors.hasLoadedAsset(hud::CursorKind::normal) &&
            cursors.hasLoadedAsset(hud::CursorKind::attack) &&
            cursors.hasLoadedAsset(hud::CursorKind::move) &&
            cursors.hasLoadedAsset(hud::CursorKind::cast),
        "core gameplay cursors failed to load");
}

void testEncounterHudAdapterAndSceneControls(const fs::path &install) {
  auto state = encounter::newBattle(install, encounter::BattleMode::roster, 17);
  EncounterScene scene(install, std::move(state));

  EncounterHudViewState view;
  view.revision = 1;
  view.mode = encounter::BattleMode::roster;
  view.commanderEnabled = true;
  view.selection = {scene.battle()->wizard};
  view.feedbackMessage = QStringLiteral("Ready");

  const auto snap = buildEncounterHudSnapshot(scene, view);
  check(snap.minimap.mapWidth == 32 && snap.minimap.mapHeight == 32, "minimap dimensions");
  check(snap.minimap.terrainRgb565.size() == 32u * 32u, "minimap terrain buffer size");
  const std::set<std::uint16_t> uniqueColors(snap.minimap.terrainRgb565.begin(),
                                             snap.minimap.terrainRgb565.end());
  check(uniqueColors.size() > 1, "minimap terrain colors should not be uniform");
  check(snap.wizard.spells.size() == 5, "roster battle should expose 5 spell slots");
  check(snap.wizard.talismans.size() == 3, "expected 3 equipped talismans");
  check(snap.placesOfPower.size() == 1 && snap.placesOfPower.front().cell.x == 1 &&
            snap.placesOfPower.front().cell.y == 4,
        "Place of Power missing from HUD snapshot");
  check(snap.objectives.size() == 2, "expected primary + Place of Power objectives");
  check(snap.units.size() >= 6, "expected living units in HUD snapshot");

  // Camera center on cell (minimap click) and 4-way camera rotation.
  const auto camBefore = scene.scene().camera();
  scene.centerCameraOnCell({10, 10, 3});
  const auto camMoved = scene.scene().camera();
  check(camMoved.column != camBefore.column || camMoved.row != camBefore.row,
        "centerCameraOnCell did not move camera");

  for (unsigned expectedView = 1; expectedView <= 4; ++expectedView) {
    scene.rotateCamera(true);
    check(scene.scene().camera().view == (expectedView & 3u), "rotateCamera orientation mismatch");
  }
  // Rotate to view 1 and step simulation once to verify stepping works while rotated.
  scene.rotateCamera(true);
  check(scene.scene().camera().view == 1u, "rotated view 1");
  const auto tickBefore = scene.tick();
  scene.step();
  check(scene.tick() == tickBefore + 1, "simulation step failed while camera rotated");
  scene.rotateCamera(false);
  check(scene.scene().camera().view == 0u, "rotate back to view 0 failed");

  // Minimap-originated group move order + Stop group order.
  const auto &c = scene.committed();
  const SceneIdentity croc1{game::Family::creature, 1, c.generations.at(1)};
  const auto ordered = scene.requestGroupAtCell({croc1}, {5, 2, 3}, encounter::Formation::line,
                                                encounter::Directive::automatic, false);
  check(ordered.has_value() && ordered->x == 5 && ordered->y == 2,
        "requestGroupAtCell failed");
  check(scene.stopGroup({croc1}), "stopGroup failed");
}

void testBattleViewerHudIntegration(const fs::path &install) {
  BattleViewer viewer(install, {}, encounter::BattleMode::roster, 17);
  viewer.setCommander(true);
  viewer.show();
  QApplication::processEvents();

  // Verify legacy battle-player contracts are preserved alongside the new HUD.
  check(viewer.findChild<QLabel *>("battlefield") != nullptr, "battlefield missing");
  check(viewer.findChild<QLabel *>("feedback") != nullptr, "feedback missing");
  check(viewer.findChild<QLabel *>("selection") != nullptr, "selection missing");
  check(viewer.findChild<QLabel *>("manaSource") != nullptr, "manaSource missing");
  check(viewer.findChild<QLabel *>("summary") != nullptr, "summary missing");
  check(viewer.findChild<QPushButton *>("Summon Crocodile") != nullptr, "Summon Crocodile missing");
  check(viewer.findChild<QPushButton *>("Summon Faun") != nullptr, "Summon Faun missing");
  check(viewer.findChild<QPushButton *>("Blood Lust") != nullptr, "Blood Lust missing");
  check(viewer.findChild<QPushButton *>("Cure") != nullptr, "Cure missing");
  check(viewer.findChild<QPushButton *>("Magic Sphere") != nullptr, "Magic Sphere missing");
  check(viewer.findChild<QPushButton *>("Stop") != nullptr, "Stop commander button missing");

  // Cast Summon Crocodile via HUD hotkey '1', then step until the THROWCAST orb lands.
  const auto manaBefore = viewer.session().battle()->mana;
  QTest::keyClick(&viewer, Qt::Key_1);
  QApplication::processEvents();
  check(viewer.session().battle()->mana < manaBefore, "hotkey '1' did not cast Summon Crocodile");

  auto *stepBtn = viewer.findChild<QPushButton *>("Step");
  auto *selectAllBtn = viewer.findChild<QPushButton *>("Select all");
  check(stepBtn != nullptr && selectAllBtn != nullptr, "expected Step and Select all buttons");
  for (int t = 0; t < 24; ++t) {
    QTest::mouseClick(selectAllBtn, Qt::LeftButton);
    QApplication::processEvents();
    if (viewer.members().size() >= 3)
      break;
    stepBtn->click();
    QApplication::processEvents();
  }
  check(viewer.members().size() == 3, "Select all count mismatch after summon");

  // Rotate camera via '.' key and rotate back via ',' key.
  QTest::keyClick(&viewer, Qt::Key_Period);
  QApplication::processEvents();
  check(viewer.session().scene().camera().view == 1u, "'.' key did not rotate camera clockwise");
  QTest::keyClick(&viewer, Qt::Key_Comma);
  QApplication::processEvents();
  check(viewer.session().scene().camera().view == 0u, "',' key did not rotate camera back");

  // Minimap left-click pans camera.
  const auto camBefore = viewer.session().scene().camera();
  auto *minimap = viewer.findChild<hud::MinimapWidget *>("hudMinimap");
  check(minimap != nullptr, "hudMinimap missing");
  const auto clickPt = minimap->cellToWidget({14, 14, 3});
  check(clickPt.has_value(), "minimap click point missing");
  QTest::mouseClick(minimap, Qt::LeftButton, Qt::NoModifier, clickPt->toPoint());
  QApplication::processEvents();
  const auto camAfter = viewer.session().scene().camera();
  check(camAfter.column != camBefore.column || camAfter.row != camBefore.row,
        "minimap left-click did not pan BattleViewer camera");
}

} // namespace

int main(int argc, char **argv) try {
  QApplication app(argc, argv);
  if (argc != 2) {
    std::cerr << "Usage: encounter-hud-test INSTALLED_GAME_ROOT\n";
    return 2;
  }
  const fs::path install(argv[1]);
  std::cout << "[1/3] testing installed cursors..." << std::endl;
  testInstalledCursors(install);
  std::cout << "[2/3] testing encounter HUD adapter and scene controls..." << std::endl;
  testEncounterHudAdapterAndSceneControls(install);
  std::cout << "[3/3] testing BattleViewer HUD integration..." << std::endl;
  testBattleViewerHudIntegration(install);
  std::cout << "encounter-hud-test: all checks passed" << std::endl;
  return 0;
} catch (const std::exception &error) {
  std::cerr << "encounter-hud-test failed: " << error.what() << '\n';
  return 1;
}
