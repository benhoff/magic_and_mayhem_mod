#include "pure_native_campaign.hpp"
#include "pure_native_campaign_state.hpp"
#include "pure_native_quick_battle.hpp"
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QTemporaryDir>
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void require(bool cond, const char *msg) {
  if (!cond)
    throw std::runtime_error(msg);
}

void testStateProgressionAndPersistence(const std::filesystem::path &assetsRoot) {
  const auto regions = mnm::shell::discoverCampaignRegions(assetsRoot);
  require(regions[0].size() == 8 && regions[1].size() == 12 && regions[2].size() == 16,
          "expected 8 Celtic, 12 Greek, 16 Medieval installed regions");
  for (int r = 0; r < 3; ++r) {
    for (const auto &rec : regions[std::size_t(r)])
      require(!rec.scenarioId.empty() && !rec.name.isEmpty(), "every region mapped to scenario");
  }

  auto state = mnm::shell::createNewPureNativeCampaign(regions);
  require(state.isRealmUnlocked(0) && !state.isRealmUnlocked(1) && !state.isRealmUnlocked(2),
          "only Celtic starts unlocked");
  require(state.isRegionUnlocked(0, 1) && !state.isRegionUnlocked(0, 2),
          "only Celtic Region 1 starts unlocked");

  // Defeat on Region 1 awards partial XP without unlocking Region 2.
  const auto defeat = state.recordBattleOutcome(
      regions[0][0].id, regions[0][0].name, 0, 1, 0, false, 40, {8, 12, 16});
  require(!defeat.victory && defeat.totalAwarded == 15 && state.experiencePoints == 15,
          "defeat awards 15 XP");
  require(!state.isRegionUnlocked(0, 2) && !state.isRealmUnlocked(1),
          "defeat does not unlock next region");

  // Victory on Celtic Region 1 at Apprentice (1): 40 + 20 + 30 first-clear = 90 XP.
  const auto victory = state.recordBattleOutcome(
      regions[0][0].id, regions[0][0].name, 0, 1, 1, true, 120, {8, 12, 16});
  require(victory.victory && victory.firstClear && victory.totalAwarded == 90,
          "first-clear Apprentice victory awards 90 XP");
  require(state.experiencePoints == 105, "cumulative XP is 105");
  require(state.isRegionCompleted(regions[0][0].id), "Celtic Region 1 completed");
  require(state.isRegionUnlocked(0, 2), "Celtic Region 2 unlocked");
  require(state.isRealmUnlocked(1) && state.isRegionUnlocked(1, 1),
          "Greek Realm Region 1 unlocked");
  require(state.unlockedSummonRoster().size() == 6, "roster expanded after 1 clear");

  // Atomic JSON save/load/list/delete round-trip + Spellbox battle loadout resolution.
  QTemporaryDir tmp;
  require(tmp.isValid(), "temp dir created");
  const std::filesystem::path saveDir = tmp.path().toStdString();
  state.stats[0] = 75; // Mana -> 225 starting mana
  state.stats[2] = 14; // Control limit
  state.talismanLoadout.push_back(
      {QStringLiteral("talisman-0-0"), QStringLiteral("ingredient-mandrake"),
       QStringLiteral("ingredient-mandrake-a0"), 0});
  state.talismanLoadout.push_back(
      {QStringLiteral("talisman-1-0"), QStringLiteral("ingredient-batwing"),
       QStringLiteral("ingredient-batwing-a1"), 1});
  state.talismanLoadout.push_back(
      {QStringLiteral("talisman-2-0"), QStringLiteral("ingredient-dragonscale"),
       QStringLiteral("ingredient-dragonscale-a2"), 2});

  const auto resolved = state.resolveBattleLoadout();
  require(resolved.startingMana == 225 && resolved.controlLimit == 14,
          "resolved loadout mana/controlLimit mismatch");
  require(resolved.talismanAssignments[0] == 2 && resolved.talismanAssignments[21] == 5 &&
              resolved.talismanAssignments[42] == 3,
          "resolved talismanAssignments mitem IDs mismatch");
  require(std::find(resolved.extraSpells.begin(), resolved.extraSpells.end(), 38u) !=
              resolved.extraSpells.end(),
          "Bat Wing Neutral should unlock Bury (38) in extraSpells");
  require(std::find(resolved.summonRoster.begin(), resolved.summonRoster.end(), 18u) !=
              resolved.summonRoster.end(),
          "Dragon Scale Chaos should unlock Summon Dragon (18) in summonRoster");

  QString savedId, err;
  require(mnm::shell::savePureNativeCampaign(saveDir, QStringLiteral("Hero Run"), state, &savedId,
                                             &err),
          "save campaign succeeded");
  require(savedId == QStringLiteral("Hero_Run"), "save name sanitized cleanly");

  const auto listed = mnm::shell::listPureNativeCampaignSaves(saveDir);
  require(listed.size() == 1 && listed[0].id == savedId, "listed 1 saved campaign");

  const auto loaded = mnm::shell::loadPureNativeCampaign(saveDir, savedId, &err);
  require(loaded.has_value(), "loaded saved campaign");
  require(loaded->experiencePoints == 105 && loaded->completedRegionCount() == 1 &&
              loaded->isRegionUnlocked(0, 2) && loaded->isRealmUnlocked(1) &&
              loaded->talismanLoadout.size() == 3,
          "loaded campaign matches saved progression");
  const auto loadedResolved = loaded->resolveBattleLoadout();
  require(loadedResolved.talismanAssignments == resolved.talismanAssignments &&
              loadedResolved.controlLimit == 14,
          "loaded campaign resolved loadout matches pre-save loadout");

  require(mnm::shell::deletePureNativeCampaignSave(saveDir, savedId, &err),
          "delete campaign save succeeded");
  require(mnm::shell::listPureNativeCampaignSaves(saveDir).empty(), "save list empty after delete");
}

void testCampaignWindowEndToEnd(const std::filesystem::path &assetsRoot) {
  QTemporaryDir tmp;
  require(tmp.isValid(), "temp save dir created");

  PureNativeCampaignOptions opts;
  opts.assetsRoot = assetsRoot;
  opts.saveDir = tmp.path().toStdString();
  opts.enableAudio = true;
  opts.silentAudio = true;

  PureNativeCampaignWindow window(opts);
  QString err;
  require(window.loadAssets(&err), "campaign window loaded installed assets");
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::MainMenu,
          "starts on Main Menu");
  require(window.campaignMusic() != nullptr && window.campaignMusic()->active() &&
              window.campaignMusic()->state().context == mnm::audio::MusicContext::mainMenu &&
              window.campaignMusic()->state().currentTrack == 2u,
          "campaign music starts on Main Menu track 2");

  // 1. New Game -> Realm Viewer
  require(window.startNewCampaign(&err), "started new campaign");
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer,
          "transitioned to Realm Viewer");
  require(window.campaignMusic()->state().context == mnm::audio::MusicContext::realmMap,
          "Realm Viewer switches music to realmMap context");
  require(window.realmViewerWidget() != nullptr, "RealmViewerWidget created");

  // 2. Auxiliary screens: Grimoire, Spellbox (assign + persist), Character
  require(window.openGrimoire(&err), "opened Grimoire");
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::Grimoire, "on Grimoire");
  Q_EMIT window.grimoireWidget()->closed();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer,
          "returned from Grimoire to Realm Viewer");

  require(window.openSpellbox(&err), "opened Spellbox");
  require(window.spellboxWidget()->assignItem(QStringLiteral("ingredient-mandrake"),
                                              QStringLiteral("talisman-0-0"), &err),
          "assigned Mandrake to Law talisman");
  require(window.spellboxWidget()->assignItem(QStringLiteral("ingredient-batwing"),
                                              QStringLiteral("talisman-1-0"), &err),
          "assigned Bat Wing to Neutral talisman");
  require(window.spellboxWidget()->assignItem(QStringLiteral("ingredient-dragonscale"),
                                              QStringLiteral("talisman-2-0"), &err),
          "assigned Dragon Scale to Chaos talisman");
  const auto draftLoadout = window.spellboxWidget()->draftRequest();
  Q_EMIT window.spellboxWidget()->loadoutAccepted(draftLoadout);
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer,
          "returned from Spellbox to Realm Viewer");
  require(window.state().talismanLoadout.size() == 3, "all 3 talisman assignments persisted");

  // 3. Open Region Entry on Celtic Region 1 -> launch live PureNativeBattleWindow
  require(!window.openRegionEntry(QStringLiteral("celtic-region-2"), &err),
          "locked region 2 refused");
  require(window.openRegionEntry(QStringLiteral("celtic-region-1"), &err),
          "opened Region Entry for Celtic Region 1");
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::RegionEntry,
          "on Region Entry");

  require(window.launchRegionBattle(QStringLiteral("celtic-region-1"), 1, &err),
          "launched pure-native battle for Celtic Region 1");
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::Battle, "on Battle screen");
  require(window.campaignMusic()->state().context == mnm::audio::MusicContext::battle &&
              window.campaignMusic()->state().realm == mnm::audio::MusicRealm::celtic,
          "campaign battle switches music to Celtic battle realm");
  require(window.battleWindow() != nullptr, "PureNativeBattleWindow mounted");
  initializeEmbeddedPureNativeBattleForTests(window.battleWindow());
  require(isEmbeddedPureNativeBattleReady(window.battleWindow()),
          "live EncounterScene initialized in campaign");
  require(window.battleWindow()->windowTitle().contains(QStringLiteral("The Forest of Pain")),
          "campaign Region 1 battle did not launch scripted Forest of Pain mission");
  // Verify Spellbox talisman loadout flowed live into the mounted battle HUD!
  auto *buryBtn = window.battleWindow()->findChild<QPushButton *>(QStringLiteral("Bury"));
  auto *dragonBtn =
      window.battleWindow()->findChild<QPushButton *>(QStringLiteral("Summon Dragon"));
  require(buryBtn != nullptr && dragonBtn != nullptr,
          "Spellbox Neutral Bat Wing (Bury) & Chaos Dragon Scale (Summon Dragon) missing in battle HUD");
  require(!buryBtn->icon().isNull() && !dragonBtn->icon().isNull(),
          "Spellbox battle spell buttons missing real installed SplIcons.spr art");
  require(window.battleWindow()->findChild<QLabel *>(QStringLiteral("hudAlignmentBalance")) !=
              nullptr &&
          window.battleWindow()->findChild<QLabel *>(QStringLiteral("talisman_law")) != nullptr &&
          window.battleWindow()->findChild<QLabel *>(QStringLiteral("talisman_neutral")) !=
              nullptr &&
          window.battleWindow()->findChild<QLabel *>(QStringLiteral("talisman_chaos")) != nullptr,
          "Spellbox battle HUD missing S6 alignment balance or Law/Neutral/Chaos talisman badges");

  // 3b. Verify authentic Hermes opening briefing card appeared and dismisses cleanly.
  auto *dlgCard = window.battleWindow()->findChild<QWidget *>("nativeDialogueCard");
  auto *dlgContinue =
      window.battleWindow()->findChild<QPushButton *>("nativeDialogueContinue");
  require(dlgCard != nullptr && !dlgCard->isHidden() && dlgContinue != nullptr,
          "Campaign region battle must show opening Hermes NativeDialogueCardWidget");
  dlgContinue->click();
  QApplication::processEvents();
  require(dlgCard->isHidden(), "Clicking Continue must dismiss Hermes briefing card");

  // 3c. Verify in-battle Menu button opens MiniMenuWidget (Campaign mode), supports
  // Preferences + SaveGame round-trips, and resumes battle cleanly on Cancel.
  auto *battleMenuBtn = window.battleWindow()->findChild<QPushButton *>("battleMenuButton");
  require(battleMenuBtn != nullptr, "battleMenuButton missing in embedded campaign battle");
  battleMenuBtn->click();
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::MiniMenu &&
              window.miniMenuWidget() != nullptr &&
              window.miniMenuWidget()->mode() == MiniMenuWidget::Mode::Campaign,
          "Menu button during campaign battle must open MiniMenuWidget in Campaign mode");
  Q_EMIT window.miniMenuWidget()->actionRequested(MiniMenuWidget::Action::Preferences);
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::Preferences &&
              window.preferencesWidget() != nullptr,
          "MiniMenu Preferences must open PreferencesWidget");
  Q_EMIT window.preferencesWidget()->cancelled();
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::MiniMenu,
          "Canceling Preferences from MiniMenu must return to MiniMenu");
  Q_EMIT window.miniMenuWidget()->actionRequested(MiniMenuWidget::Action::SaveGame);
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::SaveGame,
          "MiniMenu SaveGame must open SaveGameWidget");
  Q_EMIT window.saveGameWidget()->cancelled();
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::MiniMenu,
          "Canceling SaveGame from MiniMenu must return to MiniMenu");
  Q_EMIT window.miniMenuWidget()->actionRequested(MiniMenuWidget::Action::Cancel);
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::Battle &&
              window.battleWindow() != nullptr,
          "MiniMenu Cancel must resume active battle without teardown");

  // 3d. Verify Return to Realm triggers NativeConfirmModal ("No" stays in battle).
  auto *retreatBtn = window.battleWindow()->findChild<QPushButton *>("returnToRealm");
  require(retreatBtn != nullptr, "returnToRealm button missing in embedded campaign battle");
  retreatBtn->click();
  QApplication::processEvents();
  require(window.confirmModalWidget() != nullptr && window.confirmModalWidget()->modalActive(),
          "Return to Realm must open NativeConfirmModal");
  auto *modalNo = window.confirmModalWidget()->findChild<QPushButton *>("nativeModalButton1");
  auto *modalYes = window.confirmModalWidget()->findChild<QPushButton *>("nativeModalButton0");
  require(modalYes != nullptr && modalNo != nullptr, "Campaign confirm modal buttons missing");
  modalNo->click();
  QApplication::processEvents();
  require(!window.confirmModalWidget()->modalActive() &&
              window.currentScreen() == PureNativeCampaignWindow::Screen::Battle,
          "Answering No on retreat confirm must stay in battle");

  // 4. Finish battle as Victory -> BattleResultWidget -> Continue -> Realm Viewer unlocked!
  window.finishActiveBattle(true, 180);
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::BattleResult,
          "on BattleResult screen");
  require(window.battleWindow() == nullptr, "battle window torn down cleanly");
  require(window.battleResultWidget()->outcome() == BattleResultWidget::Outcome::Victory,
          "Victory artwork active");
  require(window.campaignMusic()->state().context == mnm::audio::MusicContext::victory,
          "Victory battle result switches music to victory context");
  auto *musicBtn = window.findChild<QPushButton *>(QStringLiteral("campaignMusicToggle"));
  require(musicBtn != nullptr && musicBtn->isChecked(), "campaignMusicToggle present");
  musicBtn->click();
  require(window.campaignMusic()->muted() && musicBtn->text() == QStringLiteral("Music Off"),
          "campaignMusicToggle mutes campaign music");
  musicBtn->click();
  require(!window.campaignMusic()->muted() && musicBtn->text() == QStringLiteral("Music On"),
          "campaignMusicToggle unmutes campaign music");
  require(window.state().experiencePoints == 90 &&
              window.state().isRegionUnlocked(0, 2) &&
              window.state().isRealmUnlocked(1),
          "campaign progression recorded (+90 XP, Region 2 & Greek unlocked)");

  Q_EMIT window.battleResultWidget()->continueRequested();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer,
          "Continue returned to Realm Viewer");

  // 5. Spend earned XP on Character Screen
  require(window.openCharacterScreen(&err), "opened Character Screen");
  CharacterScreenWidget::Request upgradeReq;
  upgradeReq.characterId = QStringLiteral("cornelius");
  upgradeReq.values = window.state().stats;
  upgradeReq.values[0] += 5; // +5 Mana for 10 XP
  upgradeReq.remainingExperience = window.state().experiencePoints - 10;
  Q_EMIT window.characterScreenWidget()->characterAccepted(upgradeReq);
  require(window.state().experiencePoints == 80 && window.state().stats[0] == 55,
          "XP spend and Mana upgrade persisted");

  // 6. Save campaign -> Main Menu -> Load campaign -> verify state restored!
  require(window.openSaveGame(&err), "opened Save Game screen");
  Q_EMIT window.saveGameWidget()->saveRequested(QStringLiteral("forest-victory"), {});
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer,
          "returned to Realm Viewer after save");

  // Reset via New Campaign, then reload "forest-victory" through LoadGameWidget.
  require(window.startNewCampaign(&err), "reset to fresh campaign");
  require(window.state().experiencePoints == 0 && !window.state().isRegionUnlocked(0, 2),
          "fresh campaign has 0 XP and Region 2 locked");

  window.showMainMenu();
  require(window.openLoadGame(&err), "opened Load Game screen");
  Q_EMIT window.loadGameWidget()->loadRequested(QStringLiteral("forest-victory"));
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer,
          "loaded campaign opened Realm Viewer");
  require(window.state().experiencePoints == 80 && window.state().stats[0] == 55 &&
              window.state().isRegionUnlocked(0, 2) && window.state().isRealmUnlocked(1),
          "loaded campaign restored XP, upgraded Mana, and unlocks");

  // 7. Verify Save overwrite confirm, Delete confirm, and Main Menu Quit confirm modals.
  require(window.openSaveGame(&err), "re-opened Save Game screen");
  Q_EMIT window.saveGameWidget()->saveRequested(QStringLiteral("forest-victory"), {});
  QApplication::processEvents();
  require(window.confirmModalWidget()->modalActive(),
          "Saving over an existing campaign save must open NativeConfirmModal");
  modalNo->click();
  QApplication::processEvents();
  require(!window.confirmModalWidget()->modalActive() &&
              window.currentScreen() == PureNativeCampaignWindow::Screen::SaveGame,
          "Answering No on overwrite confirm keeps Save Game screen open");
  Q_EMIT window.saveGameWidget()->saveRequested(QStringLiteral("forest-victory"), {});
  QApplication::processEvents();
  modalYes->click();
  QApplication::processEvents();
  require(!window.confirmModalWidget()->modalActive() &&
              window.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer,
          "Answering Yes on overwrite confirm saves and returns to Realm Viewer");

  require(window.openSaveGame(&err), "opened Save Game screen for delete confirm");
  Q_EMIT window.saveGameWidget()->deleteRequested(QStringLiteral("forest-victory"));
  QApplication::processEvents();
  require(window.confirmModalWidget()->modalActive(),
          "Delete save must open NativeConfirmModal");
  modalNo->click();
  QApplication::processEvents();
  require(mnm::shell::listPureNativeCampaignSaves(tmp.path().toStdString()).size() == 1,
          "Answering No on delete confirm preserves save");
  Q_EMIT window.saveGameWidget()->deleteRequested(QStringLiteral("forest-victory"));
  QApplication::processEvents();
  modalYes->click();
  QApplication::processEvents();
  require(mnm::shell::listPureNativeCampaignSaves(tmp.path().toStdString()).empty(),
          "Answering Yes on delete confirm removes save");

  window.showMainMenu();
  // 8. Verify Main Menu Preferences screen, live music preview, JSON persistence & reload.
  Q_EMIT window.mainMenuWidget()->actionRequested(MainMenuWidget::Action::Preferences);
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::Preferences &&
              window.preferencesWidget() != nullptr,
          "Main Menu Preferences must open PreferencesWidget");
  Q_EMIT window.preferencesWidget()->audioLevelChanged(0, -3200);
  require(window.campaignMusic() != nullptr &&
              window.campaignMusic()->masterVolumeAttenuation() == -3200,
          "Preferences music slider preview must update campaign music attenuation");
  PreferencesWidget::Settings newPrefs = window.preferences();
  newPrefs.musicLevel = -900;
  newPrefs.soundLevel = -700;
  newPrefs.gameSpeed = PreferencesWidget::Speed::Fast;
  require(window.preferencesWidget()->setSettings(newPrefs, &err),
          "setSettings failed on campaign PreferencesWidget");
  auto *prefsOk = window.preferencesWidget()->findChild<QPushButton *>("preferencesOk");
  require(prefsOk != nullptr, "preferencesOk button missing");
  prefsOk->click();
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::MainMenu &&
              window.preferences().musicLevel == -900 &&
              window.preferences().soundLevel == -700 &&
              window.campaignMusic()->masterVolumeAttenuation() == -900,
          "Applying Main Menu Preferences must save, apply, and return to Main Menu");

  // Reload a fresh PureNativeCampaignWindow from the same saveDir and verify preferences persisted.
  {
    PureNativeCampaignWindow reloaded(opts);
    QString reloadErr;
    require(reloaded.loadAssets(&reloadErr), "reloaded campaign window failed loadAssets");
    require(reloaded.preferences().musicLevel == -900 &&
                reloaded.preferences().soundLevel == -700 &&
                reloaded.preferences().gameSpeed == PreferencesWidget::Speed::Fast &&
                reloaded.campaignMusic() != nullptr &&
                reloaded.campaignMusic()->masterVolumeAttenuation() == -900,
            "Saved preferences.json must be restored on next campaign launch");
  }

  Q_EMIT window.mainMenuWidget()->actionRequested(MainMenuWidget::Action::Quit);
  QApplication::processEvents();
  require(window.confirmModalWidget()->modalActive(),
          "Main Menu Quit must open NativeConfirmModal");
  modalNo->click();
  QApplication::processEvents();
  require(!window.confirmModalWidget()->modalActive() &&
              window.currentScreen() == PureNativeCampaignWindow::Screen::MainMenu,
          "Answering No on Quit confirm stays on Main Menu");
}

void testQuickBattleModelAndSpecResolver(const std::filesystem::path &assetsRoot) {
  const auto maps = mnm::shell::catalogQuickBattleMaps(assetsRoot);
  require(maps.size() >= 10, "expected >= 10 deduplicated quick battle maps");
  for (const auto &m : maps) {
    require(!m.id.startsWith(QStringLiteral("spellbook:"), Qt::CaseInsensitive),
            "quick battle map catalog should deduplicate spellbook:* aliases");
  }
  const auto celtic = mnm::shell::filterQuickBattleMaps(maps, mnm::shell::QuickBattleRealmFilter::Celtic);
  const auto greek = mnm::shell::filterQuickBattleMaps(maps, mnm::shell::QuickBattleRealmFilter::Greek);
  const auto medieval = mnm::shell::filterQuickBattleMaps(maps, mnm::shell::QuickBattleRealmFilter::Medieval);
  const auto legacy = mnm::shell::filterQuickBattleMaps(maps, mnm::shell::QuickBattleRealmFilter::Legacy);
  require(!celtic.isEmpty() && !greek.isEmpty() && !medieval.isEmpty() && legacy.size() == 4,
          "expected maps across Celtic, Greek, Medieval, and 4 Legacy 32x32 modes");

  const auto names = mnm::shell::loadQuickBattleWizardNames(assetsRoot);
  require(names.size() == 12 && names[0] == QStringLiteral("The Initiate") &&
              names[11] == QStringLiteral("The Warlock"),
          "expected 12 installed wizard names from wizardnames.cfg");

  QString err;
  const auto all23 = mnm::shell::resolveQuickBattleRoster(mnm::shell::QuickBattleRosterPreset::All23, {}, &err);
  require(all23.has_value() && all23->size() == 23, "All23 roster should resolve 23 species");
  const auto customOk = mnm::shell::resolveQuickBattleRoster(
      mnm::shell::QuickBattleRosterPreset::Custom, QStringLiteral("1,4,11,18,22"), &err);
  require(customOk.has_value() && customOk->size() == 5, "Custom CSV roster should resolve 5 species");
  const auto customBad = mnm::shell::resolveQuickBattleRoster(
      mnm::shell::QuickBattleRosterPreset::Custom, QStringLiteral("99,bad"), &err);
  require(!customBad.has_value() && !err.isEmpty(), "invalid custom species CSV must be rejected");

  auto cfg = mnm::shell::createDefaultQuickBattleConfig(maps, names);
  cfg.mapId = QStringLiteral("Greek/Plains/GPsec01");
  cfg.mapName = QStringLiteral("Greek Plains — Sunlit Steppe");
  cfg.difficulty = 3; // Wizard
  cfg.modMode = mnm::shell::QuickBattleModMode::FullSpellbook;
  cfg.rosterPreset = mnm::shell::QuickBattleRosterPreset::Custom;
  cfg.customSpeciesCsv = QStringLiteral("1,4,11,18,22");
  cfg.startingMana = 260;
  cfg.controlLimit = 15;
  cfg.magicItems = 10;
  cfg.talismans = {4u, 2u, 5u};
  cfg.seed = 42;
  cfg.commander = true;

  PureNativeEmbeddedBattleSpec spec;
  require(mnm::shell::buildQuickBattleEmbeddedSpec(cfg, maps, assetsRoot, true, true,
                                                   GlViewport::Scaling::Sharp, &spec, &err),
          "buildQuickBattleEmbeddedSpec failed for FullSpellbook");
  require(spec.realmScenario == "Greek/Plains/GPsec01" && spec.seed == 42 && spec.commander &&
              spec.startingManaOverride == 260u && spec.poolCapacityOverride == 28u &&
              spec.fullSpellbookOverride == true && spec.strategicAiOverride == true &&
              spec.powerPointsOnlyOverride == false && spec.spellbox.enabled &&
              spec.spellbox.controlLimit == 15u && spec.spellbox.defaultCastWindup == 2u &&
              spec.spellbox.talismans == std::array<unsigned, 3>{4u, 2u, 5u} &&
              spec.spellbox.grantIngredients.size() == 10 && spec.summonRoster.size() == 5,
          "FullSpellbook embedded battle spec mismatch");

  cfg.modMode = mnm::shell::QuickBattleModMode::PlacesOfPower;
  cfg.startingMana = 80;
  cfg.difficulty = 0; // Initiate
  require(mnm::shell::buildQuickBattleEmbeddedSpec(cfg, maps, assetsRoot, true, true,
                                                   GlViewport::Scaling::Sharp, &spec, &err),
          "buildQuickBattleEmbeddedSpec failed for PlacesOfPower");
  require(spec.fullSpellbookOverride == false && spec.powerPointsOnlyOverride == true &&
              spec.strategicAiOverride == false && spec.startingManaOverride == 80u &&
              spec.poolCapacityOverride == 16u && !spec.spellbox.enabled,
          "PlacesOfPower embedded battle spec mismatch");

  cfg.modMode = mnm::shell::QuickBattleModMode::LegacyPower;
  require(mnm::shell::buildQuickBattleEmbeddedSpec(cfg, maps, assetsRoot, true, true,
                                                   GlViewport::Scaling::Sharp, &spec, &err),
          "buildQuickBattleEmbeddedSpec failed for LegacyPower");
  require(spec.realmScenario == "legacy:power" && !spec.spellbox.enabled,
          "LegacyPower embedded battle spec mismatch");
}

void testQuickBattleSetupAndLaunchEndToEnd(const std::filesystem::path &assetsRoot) {
  QTemporaryDir tmp;
  require(tmp.isValid(), "temp dir created for quick battle test");

  PureNativeCampaignOptions opts;
  opts.assetsRoot = assetsRoot;
  opts.saveDir = tmp.path().toStdString();
  opts.enableAudio = true;
  opts.silentAudio = true;

  PureNativeCampaignWindow window(opts);
  QString err;
  require(window.loadAssets(&err), "window loaded installed assets for quick battle test");
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::MainMenu,
          "starts on Main Menu");

  // 1. Clicking Quick Battle on Main Menu opens SinglePlayerBattleWidget setup (NOT immediate battle).
  auto *quickBtn = window.mainMenuWidget()->findChild<QPushButton *>(QStringLiteral("mainMenuAction2"));
  require(quickBtn != nullptr, "mainMenuAction2 (Quick Battle) button missing");
  quickBtn->click();
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::QuickBattleSetup,
          "Quick Battle menu button should open QuickBattleSetup screen");
  require(window.battleWindow() == nullptr, "should not launch battle before Start is clicked");
  require(window.quickBattleSetupWidget() != nullptr, "SinglePlayerBattleWidget should exist");

  auto *sp = window.quickBattleSetupWidget();
  auto *startBtn = sp->findChild<QPushButton *>(QStringLiteral("singlePlayerStart"));
  auto *mapBtn = sp->findChild<QPushButton *>(QStringLiteral("singlePlayerMap"));
  auto *manaSlider = sp->findChild<QSlider *>(QStringLiteral("singlePlayerSlider1"));
  auto *lawSlider = sp->findChild<QSlider *>(QStringLiteral("singlePlayerSlider5"));
  auto *neutralSlider = sp->findChild<QSlider *>(QStringLiteral("singlePlayerSlider6"));
  auto *chaosSlider = sp->findChild<QSlider *>(QStringLiteral("singlePlayerSlider7"));
  auto *controlSlider = sp->findChild<QSlider *>(QStringLiteral("singlePlayerSlider13"));
  require(startBtn && startBtn->isEnabled() && mapBtn && manaSlider && lawSlider && neutralSlider &&
              chaosSlider && controlSlider,
          "SinglePlayerBattleWidget controls missing or Start disabled");

  // Cycle wizard portrait & colour.
  const int initialPortrait = sp->setup().players[0].portraitIndex;
  const int initialColour = sp->setup().players[0].colourIndex;
  sp->findChild<QPushButton *>(QStringLiteral("singlePlayerPortrait0"))->click();
  sp->findChild<QPushButton *>(QStringLiteral("singlePlayerColour0"))->click();
  require(sp->setup().players[0].portraitIndex != initialPortrait &&
              sp->setup().players[0].colourIndex != initialColour,
          "portrait and colour buttons should cycle player 0 selections");

  // 2. Open MapSelectionWidget -> filter Greek -> Cancel preserves previous map & filter.
  const QString beforeMapId = window.quickBattleConfig().mapId;
  mapBtn->click();
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::QuickBattleMapSelection,
          "Map button should open QuickBattleMapSelection");
  require(window.quickBattleMapSelectionWidget() != nullptr, "MapSelectionWidget missing");
  auto *mapFilter = window.findChild<QComboBox *>(QStringLiteral("quickBattleMapRealmFilter"));
  require(mapFilter != nullptr, "quickBattleMapRealmFilter missing");
  mapFilter->setCurrentIndex(int(mnm::shell::QuickBattleRealmFilter::Greek));
  window.quickBattleMapSelectionWidget()
      ->findChild<QPushButton *>(QStringLiteral("mapSelectionCancel"))
      ->click();
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::QuickBattleSetup &&
              window.quickBattleConfig().mapId == beforeMapId &&
              window.quickBattleConfig().realmFilter == mnm::shell::QuickBattleRealmFilter::All,
          "Cancelling MapSelectionWidget must preserve prior map and realm filter");

  // 3. Reopen MapSelectionWidget -> filter Greek -> select Greek/Plains/GPsec01 -> OK.
  mapBtn->click();
  QApplication::processEvents();
  mapFilter->setCurrentIndex(int(mnm::shell::QuickBattleRealmFilter::Greek));
  auto *mapList = window.quickBattleMapSelectionWidget()->findChild<QListWidget *>(
      QStringLiteral("mapSelectionList"));
  require(mapList != nullptr && mapList->count() > 0, "Greek map list should be non-empty");
  int gpRow = -1;
  for (int i = 0; i < mapList->count(); ++i) {
    if (mapList->item(i)->data(Qt::UserRole).toString() == QStringLiteral("Greek/Plains/GPsec01")) {
      gpRow = i;
      break;
    }
  }
  require(gpRow >= 0, "Greek/Plains/GPsec01 missing from Greek map list");
  mapList->setCurrentRow(gpRow);
  window.quickBattleMapSelectionWidget()
      ->findChild<QPushButton *>(QStringLiteral("mapSelectionOk"))
      ->click();
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::QuickBattleSetup &&
              window.quickBattleConfig().mapId == QStringLiteral("Greek/Plains/GPsec01") &&
              sp->setup().mapId == QStringLiteral("Greek/Plains/GPsec01"),
          "MapSelectionWidget OK should update Quick Battle map to Greek/Plains/GPsec01");

  // 4. Configure Roster, Difficulty, Mode, Starting Mana (slider + spinbox), Talismans, Control, Seed.
  auto *rosterCombo = window.findChild<QComboBox *>(QStringLiteral("quickBattleRoster"));
  auto *customEdit = window.findChild<QLineEdit *>(QStringLiteral("quickBattleCustomSpecies"));
  auto *diffCombo = window.findChild<QComboBox *>(QStringLiteral("quickBattleDifficulty"));
  auto *modeCombo = window.findChild<QComboBox *>(QStringLiteral("quickBattleMode"));
  auto *manaSpin = window.findChild<QSpinBox *>(QStringLiteral("quickBattleStartingMana"));
  auto *seedSpin = window.findChild<QSpinBox *>(QStringLiteral("quickBattleSeed"));
  auto *commanderCheck = window.findChild<QCheckBox *>(QStringLiteral("quickBattleCommander"));
  require(rosterCombo && customEdit && diffCombo && modeCombo && manaSpin && seedSpin &&
              commanderCheck,
          "skirmish configurator controls missing");

  rosterCombo->setCurrentIndex(int(mnm::shell::QuickBattleRosterPreset::Custom));
  customEdit->setText(QStringLiteral("1,4,11,18,22"));
  diffCombo->setCurrentIndex(3); // Wizard
  modeCombo->setCurrentIndex(int(mnm::shell::QuickBattleModMode::FullSpellbook));
  manaSlider->setValue(180);
  require(manaSpin->value() == 180 && window.quickBattleConfig().startingMana == 180u,
          "Mana slider should sync starting mana spinbox to 180");
  manaSpin->setValue(260);
  require(manaSlider->value() == 200 && window.quickBattleConfig().startingMana == 260u,
          "Starting mana spinbox >200 should pin slider at 200 while keeping 260 MP");
  lawSlider->setValue(4);
  neutralSlider->setValue(2);
  chaosSlider->setValue(5);
  controlSlider->setValue(15);
  seedSpin->setValue(42);
  commanderCheck->setChecked(true);

  // 5. Click Start -> verify live PureNativeBattleWindow receives all configured parameters!
  startBtn->click();
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::Battle &&
              window.battleWindow() != nullptr,
          "Start button should launch live Quick Battle");
  initializeEmbeddedPureNativeBattleForTests(window.battleWindow());
  const auto st1 = inspectEmbeddedPureNativeBattleForTests(window.battleWindow());
  require(st1.ready, "Quick Battle EncounterScene failed to initialize");
  require(st1.realmLabel == "Greek/Plains/GPsec01", "live battle map mismatch");
  require(st1.spellbookEnabled, "Full Spellbook mode did not enable spellbook in live battle");
  require(st1.mana == 260u, "Starting Mana (260 MP) did not flow into live battle");
  require(st1.summonSpells.size() == 5 &&
              std::find(st1.summonSpells.begin(), st1.summonSpells.end(), 4u) !=
                  st1.summonSpells.end() &&
              std::find(st1.summonSpells.begin(), st1.summonSpells.end(), 18u) !=
                  st1.summonSpells.end(),
          "Custom species roster (1,4,11,18,22) did not flow into live battle");
  require(st1.seed == 42u, "Quick Battle seed 42 mismatch");
  require(window.campaignMusic()->state().realm == mnm::audio::MusicRealm::greek,
          "Quick Battle on Greek map should switch music to Greek realm");

  auto *returnBtn = window.battleWindow()->findChild<QPushButton *>(QStringLiteral("returnToRealm"));
  require(returnBtn != nullptr && returnBtn->text() == QStringLiteral("Return to Setup"),
          "Quick Battle return button should read 'Return to Setup'");
  returnBtn->click();
  QApplication::processEvents();
  require(window.confirmModalWidget() != nullptr && window.confirmModalWidget()->modalActive(),
          "Return to Setup should open NativeConfirmModal");
  window.confirmModalWidget()->findChild<QPushButton *>(QStringLiteral("nativeModalButton0"))->click();
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::QuickBattleSetup &&
              window.battleWindow() == nullptr &&
              window.quickBattleConfig().mapId == QStringLiteral("Greek/Plains/GPsec01") &&
              window.quickBattleConfig().startingMana == 260u,
          "Confirming Return to Setup should tear down battle and restore Quick Battle draft");

  // 6. Switch to Classic Realm Skirmish with 80 MP via Mana slider & Classic 9 roster -> verify!
  modeCombo->setCurrentIndex(int(mnm::shell::QuickBattleModMode::ClassicRealm));
  rosterCombo->setCurrentIndex(int(mnm::shell::QuickBattleRosterPreset::Classic9));
  manaSlider->setValue(80);
  require(manaSpin->value() == 80 && window.quickBattleConfig().startingMana == 80u,
          "Mana slider 80 should update startingMana to 80");
  startBtn->click();
  QApplication::processEvents();
  initializeEmbeddedPureNativeBattleForTests(window.battleWindow());
  const auto st2 = inspectEmbeddedPureNativeBattleForTests(window.battleWindow());
  require(st2.ready, "Classic Realm battle session missing");
  require(!st2.spellbookEnabled && st2.mana == 80u && st2.summonSpells.size() == 9,
          "Classic Realm mode should disable spellbook, use 80 MP, and expose 9 ground summons");

  // 7. Finish Quick Battle -> QuickBattleResultWidget -> Continue back to Setup -> Legacy Power -> Quit.
  window.finishActiveBattle(true, 110);
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::QuickBattleResult &&
              window.quickBattleResultWidget() != nullptr && window.battleWindow() == nullptr,
          "Quick Battle completion should show QuickBattleResultWidget");
  require(window.campaignMusic()->state().context == mnm::audio::MusicContext::victory,
          "Quick Battle victory should play victory music context");
  window.quickBattleResultWidget()
      ->findChild<QPushButton *>(QStringLiteral("quickResultAction1"))
      ->click();
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::QuickBattleSetup,
          "QuickBattleResult Continue should return to QuickBattleSetup");

  // Switch to Legacy 32x32 Place of Power mode and launch!
  modeCombo->setCurrentIndex(int(mnm::shell::QuickBattleModMode::LegacyPower));
  startBtn->click();
  QApplication::processEvents();
  initializeEmbeddedPureNativeBattleForTests(window.battleWindow());
  const auto st3 = inspectEmbeddedPureNativeBattleForTests(window.battleWindow());
  require(st3.ready && st3.powerBattle,
          "Legacy Power mode should launch Place of Power battle");

  window.finishActiveBattle(false, 95);
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::QuickBattleResult &&
              window.campaignMusic()->state().context == mnm::audio::MusicContext::defeat,
          "Quick Battle defeat should show QuickBattleResultWidget with defeat music");
  window.quickBattleResultWidget()
      ->findChild<QPushButton *>(QStringLiteral("quickResultAction2"))
      ->click();
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::MainMenu,
          "QuickBattleResult Quit should return to Main Menu");
}

} // namespace

int main(int argc, char **argv) try {
  QApplication app(argc, argv);
  if (argc < 2) {
    std::cerr << "Usage: pure-native-campaign-test ASSETS_ROOT\n";
    return 2;
  }
  const std::filesystem::path assetsRoot(argv[1]);
  testStateProgressionAndPersistence(assetsRoot);
  testCampaignWindowEndToEnd(assetsRoot);
  testQuickBattleModelAndSpecResolver(assetsRoot);
  testQuickBattleSetupAndLaunchEndToEnd(assetsRoot);
  std::cout << "pure-native-campaign-test: all checks passed\n";
  return 0;
} catch (const std::exception &error) {
  std::cerr << "pure-native-campaign-test failed: " << error.what() << '\n';
  return 1;
}
