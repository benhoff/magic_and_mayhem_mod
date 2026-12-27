#include "pure_native_campaign.hpp"
#include "pure_native_quick_battle.hpp"
#include <QFile>
#include <QTemporaryDir>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace fs = std::filesystem;

namespace {

void require(bool cond, const std::string &msg) {
  if (!cond)
    throw std::runtime_error("FAIL [Arm 4 - Quick Battle Persistence]: " + msg);
}

} // namespace

void runQuickBattlePersistenceArm(const fs::path &assetsRoot) {
  const auto maps = mnm::shell::catalogQuickBattleMaps(assetsRoot);
  require(!maps.empty(), "catalogQuickBattleMaps returned no maps");
  const auto names = mnm::shell::loadQuickBattleWizardNames(assetsRoot);
  require(!names.isEmpty(), "loadQuickBattleWizardNames returned empty list");

  QTemporaryDir tempDir;
  require(tempDir.isValid(), "QTemporaryDir failed");
  const fs::path saveDir(tempDir.path().toStdString());

  // 1. Customize every persisted Quick Battle field and save to quick_battle.json.
  auto custom = mnm::shell::createDefaultQuickBattleConfig(maps, names);
  const auto &chosenMap = maps.size() > 1u ? maps[1] : maps[0];
  custom.realmFilter = mnm::shell::QuickBattleRealmFilter::Greek;
  custom.mapId = chosenMap.id;
  custom.mapName = chosenMap.displayName;
  custom.rosterPreset = mnm::shell::QuickBattleRosterPreset::Custom;
  custom.customSpeciesCsv = QStringLiteral("1,4,11,18");
  custom.difficulty = 2; // Adept
  custom.modMode = chosenMap.legacyMode ? *chosenMap.legacyMode
                                        : mnm::shell::QuickBattleModMode::ClassicRealm;
  custom.wizardCount = 4;
  custom.teamMode = mnm::shell::QuickBattleTeamMode::TwoTeams;
  custom.startingMana = 250;
  custom.wizardHealth = 600;
  custom.controlLimit = 18;
  custom.magicItems = 12;
  custom.placesOfPower = 6;
  custom.manaSprites = 15;
  custom.artefacts = 20;
  custom.lives = 3;
  custom.gameTime = 30;
  custom.talismans = {5u, 2u, 4u};
  custom.handicaps = {5u, 15u, 25u, 35u, 0u, 0u, 0u, 0u};
  custom.seed = 4242;
  custom.commander = false;
  mnm::shell::syncWidgetSetupFromConfig(custom);
  custom.widgetSetup.values[int(SinglePlayerBattleWidget::Rule::SelectionTime)] = 120;
  custom.widgetSetup.players[0].portraitIndex = 3;
  custom.widgetSetup.players[0].name = names[3 % names.size()];
  custom.widgetSetup.players[0].colourIndex = 4;
  custom.widgetSetup.players[2].active = true;
  custom.widgetSetup.players[2].portraitIndex = 5;
  custom.widgetSetup.players[2].name = names[5 % names.size()];
  custom.widgetSetup.players[2].colourIndex = 6;
  custom.widgetSetup.players[3].active = true;
  custom.widgetSetup.players[3].portraitIndex = 7;
  custom.widgetSetup.players[3].name = names[7 % names.size()];
  custom.widgetSetup.players[3].colourIndex = 0;

  QString err;
  require(mnm::shell::saveQuickBattleConfig(saveDir, custom, &err),
          "saveQuickBattleConfig failed: " + err.toStdString());
  require(fs::is_regular_file(saveDir / "quick_battle.json"),
          "quick_battle.json not written");

  // 2. Direct loadQuickBattleConfig round-trip into a fresh default config.
  auto reloaded = mnm::shell::createDefaultQuickBattleConfig(maps, names);
  require(mnm::shell::loadQuickBattleConfig(saveDir, maps, names, reloaded, &err),
          "loadQuickBattleConfig failed: " + err.toStdString());
  require(reloaded.mapId == custom.mapId, "mapId mismatch");
  require(reloaded.realmFilter == custom.realmFilter, "realmFilter mismatch");
  require(reloaded.rosterPreset == custom.rosterPreset, "rosterPreset mismatch");
  require(reloaded.customSpeciesCsv == custom.customSpeciesCsv, "customSpeciesCsv mismatch");
  require(reloaded.difficulty == 2, "difficulty mismatch");
  require(reloaded.modMode == custom.modMode, "modMode mismatch");
  require(reloaded.wizardCount == 4u, "wizardCount mismatch");
  require(reloaded.teamMode == mnm::shell::QuickBattleTeamMode::TwoTeams, "teamMode mismatch");
  require(reloaded.startingMana == 250u, "startingMana mismatch");
  require(reloaded.wizardHealth == 600u, "wizardHealth mismatch");
  require(reloaded.controlLimit == 18u, "controlLimit mismatch");
  require(reloaded.magicItems == 12u, "magicItems mismatch");
  require(reloaded.placesOfPower == 6u, "placesOfPower mismatch");
  require(reloaded.manaSprites == 15u, "manaSprites mismatch");
  require(reloaded.artefacts == 20u, "artefacts mismatch");
  require(reloaded.lives == 3u, "lives mismatch");
  require(reloaded.gameTime == 30u, "gameTime mismatch");
  require(reloaded.widgetSetup.values[int(SinglePlayerBattleWidget::Rule::SelectionTime)] == 120,
          "selectionTime mismatch");
  require(reloaded.talismans == custom.talismans, "talismans mismatch");
  require(reloaded.handicaps[0] == 5u && reloaded.handicaps[1] == 15u &&
              reloaded.handicaps[2] == 25u && reloaded.handicaps[3] == 35u,
          "handicaps mismatch");
  require(reloaded.seed == 4242u, "seed mismatch");
  require(!reloaded.commander, "commander mismatch");
  require(reloaded.widgetSetup.players[0].portraitIndex == 3 &&
              reloaded.widgetSetup.players[0].colourIndex == 4,
          "player 0 portrait/colour mismatch");
  require(reloaded.widgetSetup.players[2].active &&
              reloaded.widgetSetup.players[2].portraitIndex == 5 &&
              reloaded.widgetSetup.players[3].active &&
              reloaded.widgetSetup.players[3].portraitIndex == 7,
          "players 2..3 mismatch");

  // 3. End-to-end PureNativeCampaignWindow reload picks up quick_battle.json automatically.
  {
    PureNativeCampaignOptions opts;
    opts.assetsRoot = assetsRoot;
    opts.saveDir = saveDir;
    opts.enableAudio = false;
    opts.silentAudio = true;
    opts.smokeTest = true;
    opts.enableCutscenes = false;
    PureNativeCampaignWindow campWin(opts);
    QString loadErr;
    require(campWin.loadAssets(&loadErr),
            "PureNativeCampaignWindow::loadAssets failed: " + loadErr.toStdString());
    const auto &loaded = campWin.quickBattleConfig();
    require(loaded.mapId == custom.mapId, "campaign reload mapId mismatch");
    require(loaded.wizardCount == 4u && loaded.startingMana == 250u &&
                loaded.lives == 3u && loaded.gameTime == 30u && loaded.seed == 4242u &&
                loaded.difficulty == 2 && !loaded.commander,
            "campaign window did not restore persisted Quick Battle settings");
  }

  // 4. Corrupt JSON returns false and leaves configOut unchanged.
  {
    QTemporaryDir corruptDir;
    require(corruptDir.isValid(), "corrupt temp dir failed");
    const fs::path cSave(corruptDir.path().toStdString());
    std::ofstream out(cSave / "quick_battle.json", std::ios::binary);
    out << "{not valid json!!!";
    out.close();

    auto baseline = mnm::shell::createDefaultQuickBattleConfig(maps, names);
    const QString origMap = baseline.mapId;
    const unsigned origMana = baseline.startingMana;
    require(!mnm::shell::loadQuickBattleConfig(cSave, maps, names, baseline, &err),
            "corrupt quick_battle.json should fail to load");
    require(baseline.mapId == origMap && baseline.startingMana == origMana,
            "corrupt quick_battle.json mutated configOut");
  }

  // 5. Symlink quick_battle.json is rejected on both save and load.
  {
    QTemporaryDir symDir;
    require(symDir.isValid(), "symlink temp dir failed");
    const fs::path sSave(symDir.path().toStdString());
    const fs::path target = sSave / "real_target.json";
    std::ofstream out(target, std::ios::binary);
    out << "{\"version\":1}";
    out.close();
    fs::create_symlink(target, sSave / "quick_battle.json");

    auto probe = mnm::shell::createDefaultQuickBattleConfig(maps, names);
    require(!mnm::shell::saveQuickBattleConfig(sSave, custom, &err),
            "saveQuickBattleConfig must refuse symlinks");
    require(!mnm::shell::loadQuickBattleConfig(sSave, maps, names, probe, &err),
            "loadQuickBattleConfig must refuse symlinks");
  }

  std::cout << "[PASS] Arm 4: Quick Battle persistence (round-trip, campaign reload, corrupt & symlink guards)\n";
}
