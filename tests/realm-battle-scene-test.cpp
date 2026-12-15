#include "../apps/scene-session/battle_viewer.hpp"
#include "../apps/scene-session/encounter_hud_adapter.hpp"
#include "../apps/scene-session/encounter_scene.hpp"
#include "../apps/native-encounter/encounter.hpp"
#include <QApplication>
#include <QPainter>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace mnm;

void require(bool condition, const char *message) {
  if (!condition)
    throw std::runtime_error(message);
}

double nonBlackFraction(const QImage &img) {
  if (img.isNull() || img.width() <= 0 || img.height() <= 0)
    return 0.0;
  const QImage rgb = img.convertToFormat(QImage::Format_RGBA8888);
  std::size_t lit = 0;
  const std::size_t total = std::size_t(rgb.width()) * std::size_t(rgb.height());
  for (int y = 0; y < rgb.height(); ++y) {
    const auto *row = rgb.constScanLine(y);
    for (int x = 0; x < rgb.width(); ++x) {
      if (row[x * 4 + 0] > 4 || row[x * 4 + 1] > 4 || row[x * 4 + 2] > 4)
        ++lit;
    }
  }
  return double(lit) / double(total);
}

} // namespace

int main(int argc, char **argv) try {
  QApplication app(argc, argv);
  require(argc == 2, "usage: realm-battle-scene-test INSTALL_ROOT");
  const std::filesystem::path install(argv[1]);
  const auto started = std::chrono::steady_clock::now();

  // 1. Render, cast dynamic summons, build HUD, paint overlays, and cold-reopen
  //    across Celtic, Greek, and Medieval realms in EncounterScene.
  struct RealmSceneCase {
    const char *realm;
    const char *section;
    std::vector<unsigned> roster;
    std::vector<unsigned> casts;
    unsigned seed;
  };
  const std::vector<RealmSceneCase> cases = {
      {"Celtic/Forest", "CFsec01", encounter::ordinaryGroundSpecies(), {1, 2, 5, 7, 21}, 17},
      {"Greek/Plains", "GPsec01", {2, 5, 16, 19}, {2, 16}, 29},
      {"Medieval/Camelot", "MCsec00", {1, 5, 7, 21}, {7, 21}, 41},
  };

  unsigned totalFrames = 0, totalCasts = 0, totalPowerSites = 0;
  for (const auto &rc : cases) {
    encounter::RealmBattleRequest req;
    req.realm = rc.realm;
    req.section = rc.section;
    req.summonRoster = rc.roster;
    req.poolCapacity = 12;
    req.startingMana = 400;
    req.humanPlayer = true;
    auto state = encounter::newRealmBattle(install, req, rc.seed);
    scene::EncounterScene scene(install, std::move(state));

    const auto status = scene.battle();
    require(status.has_value(), "realm battle scene missing BattleStatus");
    require(status->enemyWizardSlot == 1, "expected MNMBAT01 enemy wizard at slot 1");
    require(status->realmLabel == std::string(rc.realm) + "/" + rc.section,
            "realm label mismatch");
    require(status->summonSpells.size() == rc.roster.size(),
            "summon spell count mismatch");
    require(!status->realmPowerSites.empty(), "expected MPS power sites");
    totalPowerSites += unsigned(status->realmPowerSites.size());

    const auto img0 = scene.present();
    require(img0.width() == 1120 && img0.height() == 640, "unexpected viewport size");
    require(nonBlackFraction(img0) > 0.15, "rendered realm scene frame is mostly blank");

    // Cast dynamic multi-species summons live through EncounterScene.
    for (unsigned sp : rc.casts) {
      scene.cast(status->wizard, sp);
      ++totalCasts;
    }

    // Step and rotate camera to prove multi-view rendering across species.
    for (unsigned t = 0; t < 4; ++t) {
      scene.step();
      ++totalFrames;
    }
    scene.rotateCamera(true);
    auto imgRot = scene.present();
    require(nonBlackFraction(imgRot) > 0.15, "rotated realm scene frame is blank");

    // Verify HUD snapshot & overlay painting.
    scene::EncounterHudViewState view;
    view.revision = 1;
    view.mode = encounter::BattleMode::roster;
    view.commanderEnabled = true;
    view.selection = {status->wizard};
    const auto hud = scene::buildEncounterHudSnapshot(scene, view);
    require(hud.wizard.spells.size() == rc.roster.size() + 3,
            "HUD spell count should equal roster summons + Blood Lust + Cure + Magic Sphere");
    require(hud.placesOfPower.size() == status->realmPowerSites.size(),
            "HUD placesOfPower count mismatch");
    require(hud.wizard.enemyWizardMaxHealth ==
                scene.committed().world.creatures.at(1).ai.maximumHealth,
            "HUD enemy wizard max health mismatch");
    {
      QPainter painter(&imgRot);
      scene::paintEncounterOverlays(painter, scene, view.selection, view.mode);
    }

    // Save & cold-reopen via EncounterScene::open().
    const auto tmpSave =
        std::filesystem::temp_directory_path() /
        ("mnm_realm_scene_" + std::string(rc.section) + ".mnw");
    const auto saved = scene.save(tmpSave);
    require(saved.durable, "realm scene save failed");
    auto reopened = scene::EncounterScene::open(install, tmpSave);
    std::filesystem::remove(tmpSave);
    const auto reStatus = reopened.battle();
    require(reStatus.has_value() && reStatus->realmLabel == status->realmLabel &&
                reopened.tick() == scene.tick() &&
                reStatus->mana == scene.battle()->mana,
            "reopened realm scene diverged");
    reopened.step();
    require(nonBlackFraction(reopened.present()) > 0.15,
            "reopened realm scene rendered blank");
  }

  // 2. Non-wizard MNMMAP01 skirmish opens and renders cleanly in EncounterScene.
  {
    encounter::RealmMapRequest mapReq;
    mapReq.realm = "Celtic/Swamp";
    mapReq.section = "CSsec00";
    auto mapBytes = encounter::loadRealmMapSkirmishInputs(
        install, mapReq, {{3, 0}, {19, 0}, {16, 1}, {21, 1}});
    auto mapProfile = encounter::decodeInputs(mapBytes);
    auto mapState = encounter::createLive(mapProfile, 17).exportState();
    scene::EncounterScene mapScene(install, std::move(mapState));
    require(!mapScene.battle().has_value(), "MNMMAP01 skirmish should not report wizard battle");
    require(nonBlackFraction(mapScene.present()) > 0.15, "MNMMAP01 frame is blank");
    for (unsigned t = 0; t < 4; ++t) {
      mapScene.step();
      ++totalFrames;
    }
  }

  // 3. BattleViewer interactive widget initializes cleanly for BOTH
  //    MNMBAT01 RealmBattleRequest and legacy BattleMode::roster.
  {
    encounter::RealmBattleRequest req;
    req.realm = "Celtic/Forest";
    req.section = "CFsec01";
    req.summonRoster = encounter::ordinaryGroundSpecies();
    req.humanPlayer = true;
    scene::BattleViewer viewer(install, {}, encounter::BattleMode::roster, 17, req);
    viewer.setCommander(true);
    require(viewer.windowTitle().contains("Celtic/Forest/CFsec01"),
            "BattleViewer window title missing realm label");
    const auto status = viewer.session().battle();
    require(status.has_value() && status->summonSpells.size() == 9,
            "BattleViewer session missing all 9 ground summon spells");

    scene::BattleViewer legacy(install, {}, encounter::BattleMode::roster, 17);
    legacy.setCommander(true);
    const auto legacyStatus = legacy.session().battle();
    require(legacyStatus.has_value() && legacyStatus->enemyWizardSlot == 3 &&
                legacyStatus->roster && legacyStatus->realmLabel.empty(),
            "legacy BattleViewer roster regression");
  }

  const auto totalMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - started)
                           .count();
  std::cout << "realm-battle-scene-test PASS: realms=3 mnmmap01=CSsec00 battle_viewer=ok"
            << " casts=" << totalCasts
            << " power_sites=" << totalPowerSites
            << " frames=" << totalFrames
            << " total_ms=" << totalMs << '\n';
  return 0;
} catch (const std::exception &error) {
  std::cerr << "realm-battle-scene-test FAIL: " << error.what() << '\n';
  return 1;
}
