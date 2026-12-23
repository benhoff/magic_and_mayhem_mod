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
  // Fog-of-war visibility filters hidden enemies at tick 0; local wizard + 2 guards are visible.
  check(snap.units.size() >= 3, "expected living visible units in HUD snapshot");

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

void testArtifactHudInventoryAndActivation(const fs::path &install) {
  encounter::RealmBattleRequest req;
  req.realm = "Celtic/Forest";
  req.section = "CFsec01";
  auto state = encounter::newRealmBattle(install, req, 17);
  EncounterScene scene(install, std::move(state));

  const auto wizId = scene.battle()->wizard;
  const auto wizPos = scene.committed().world.creatures.at(wizId.slot).ai.position;

  command_session::NativeWorldObject gauntlet{};
  gauntlet.active = true;
  gauntlet.objectType = 7u; // Gauntlet of Might (Data4=3)
  gauntlet.category = command_session::NativeWorldObjectKind::manaArtifact;
  gauntlet.position = wizPos;
  (void)scene.spawnWorldObject(gauntlet);

  command_session::NativeWorldObject meat{};
  meat.active = true;
  meat.objectType = 0u; // Meat (Data1=25 -> 100 HP over 4 bites)
  meat.category = command_session::NativeWorldObjectKind::food;
  meat.position = wizPos;
  (void)scene.spawnWorldObject(meat);

  // Step 1 tick: wizard picks up both into inventory + spawns Effect 88 floating visuals.
  scene.step();
  const auto pickupsAfterPickup = encounter::activeArtifactPickups(scene.committed());
  check(pickupsAfterPickup.size() >= 2u,
        "Wizard pickup in EncounterScene must spawn floating pickup visuals");

  EncounterHudViewState view;
  view.revision = 2;
  view.mode = encounter::BattleMode::roster;
  view.commanderEnabled = true;
  view.selection = {wizId};

  const auto snap = buildEncounterHudSnapshot(scene, view);
  std::optional<hud::HudSpellSlot> gauntletSlot, meatSlot;
  for (const auto &sp : snap.wizard.spells) {
    if (!sp.isItem)
      continue;
    if (sp.objectId == 7u)
      gauntletSlot = sp;
    else if (sp.objectId == 0u)
      meatSlot = sp;
  }
  check(gauntletSlot.has_value() && gauntletSlot->chargeCount == 3u &&
            gauntletSlot->spellId == hud::kHudInventorySlotBase + gauntletSlot->inventoryIndex &&
            !gauntletSlot->icon.isNull() && gauntletSlot->ready,
        "Gauntlet of Might missing or invalid in native HUD snapshot");
  check(meatSlot.has_value() && meatSlot->chargeCount == 1u &&
            meatSlot->spellId == hud::kHudInventorySlotBase + meatSlot->inventoryIndex &&
            !meatSlot->icon.isNull() && meatSlot->ready,
        "Meat missing or invalid in native HUD snapshot");

  // Verify WizardSpellBar renders and emits click for the Gauntlet artifact button.
  hud::WizardSpellBar bar;
  bar.applySnapshot(snap.wizard, snap.placesOfPower, snap.outcome, std::nullopt);
  QPushButton *gauntletBtn = bar.spellButton(gauntletSlot->spellId);
  check(gauntletBtn != nullptr && gauntletBtn->isEnabled(),
        "WizardSpellBar did not create enabled button for Gauntlet of Might");
  QSignalSpy spy(&bar, &hud::WizardSpellBar::spellRequested);
  gauntletBtn->click();
  check(spy.count() == 1 && spy.takeFirst().at(0).toUInt() == gauntletSlot->spellId,
        "Clicking artifact button in WizardSpellBar did not emit spellRequested with inventory slot id");

  // Activate Gauntlet via EncounterScene::activateInventoryArtifact -> sets status81d & decrements charges 3->2.
  check(scene.activateInventoryArtifact(wizId, gauntletSlot->inventoryIndex),
        "EncounterScene::activateInventoryArtifact failed for Gauntlet of Might");
  check(scene.committed().maintenance.at(wizId.slot).status81d >= 998u,
        "Gauntlet activation via EncounterScene did not apply status81d");
  const auto snapAfterUse = buildEncounterHudSnapshot(scene, view);
  bool foundGauntlet2 = false;
  for (const auto &sp : snapAfterUse.wizard.spells) {
    if (sp.isItem && sp.objectId == 7u && sp.chargeCount == 2u)
      foundGauntlet2 = true;
  }
  check(foundGauntlet2, "HUD snapshot did not update Gauntlet charge count 3 -> 2");

  // Wound wizard and activate Meat via EncounterScene -> spawns Effect 38 EAT_FOOD and heals +100 HP.
  unsigned wizHpBefore = 0u;
  scene.mutateSandboxState(
      [&](command_session::Continuation &c) {
        auto &w = c.world.creatures.at(wizId.slot);
        w.ai.health = w.ai.maximumHealth > 120u ? (w.ai.maximumHealth - 120u) : 10u;
        wizHpBefore = w.ai.health;
      },
      false);
  check(scene.activateInventoryArtifact(wizId, meatSlot->inventoryIndex),
        "EncounterScene::activateInventoryArtifact failed for Meat");
  const auto eatPickups = encounter::activeArtifactPickups(scene.committed());
  bool sawEat = false;
  for (const auto &pk : eatPickups) {
    if (pk.kind == encounter::ArtifactPickupKind::eatFood && pk.carrierSlot == wizId.slot)
      sawEat = true;
  }
  check(sawEat, "Activating Meat via EncounterScene did not spawn Effect 38 EAT_FOOD");
  // Exact Chaos.exe Effects6.ani Meat bites occur at ticks {20, 32, 44, 56} (endTick=62).
  for (int t = 0; t < 64; ++t)
    scene.stepSimulationOnly();
  check(scene.committed().world.creatures.at(wizId.slot).ai.health == wizHpBefore + 100u,
        "Meat activated via EncounterScene did not heal wizard by +100 HP across 4 bites");
}

} // namespace

int main(int argc, char **argv) try {
  QApplication app(argc, argv);
  if (argc != 2) {
    std::cerr << "Usage: encounter-hud-test INSTALLED_GAME_ROOT\n";
    return 2;
  }
  const fs::path install(argv[1]);
  std::cout << "[1/4] testing installed cursors..." << std::endl;
  testInstalledCursors(install);
  std::cout << "[2/4] testing encounter HUD adapter and scene controls..." << std::endl;
  testEncounterHudAdapterAndSceneControls(install);
  std::cout << "[3/4] testing BattleViewer HUD integration..." << std::endl;
  testBattleViewerHudIntegration(install);
  std::cout << "[4/4] testing artifact HUD inventory & activation..." << std::endl;
  testArtifactHudInventoryAndActivation(install);
  std::cout << "encounter-hud-test: all checks passed" << std::endl;
  return 0;
} catch (const std::exception &error) {
  std::cerr << "encounter-hud-test failed: " << error.what() << '\n';
  return 1;
}
