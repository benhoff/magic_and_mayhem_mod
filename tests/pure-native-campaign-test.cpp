#include "../assets/save_world.hpp"
#include "../game/persistence/campaign.hpp"
#include "pure_native_campaign.hpp"
#include "pure_native_campaign_state.hpp"
#include "pure_native_quick_battle.hpp"
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPushButton>
#include <QRubberBand>
#include <QShortcut>
#include <QSlider>
#include <QSpinBox>
#include <QStatusBar>
#include <QTemporaryDir>
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

namespace {

void require(bool cond, const char *msg) {
  if (!cond)
    throw std::runtime_error(msg);
}

void testStateProgressionAndPersistence(const std::filesystem::path &assetsRoot) {
  const auto regions = mnm::shell::discoverCampaignRegions(assetsRoot);
  require(regions[0].size() == 9 && regions[1].size() == 14 && regions[2].size() == 17,
          "expected 8+1 Celtic, 12+2 Greek, 16+1 Medieval installed regions + ship nodes");
  for (int r = 0; r < 3; ++r) {
    for (const auto &rec : regions[std::size_t(r)]) {
      require(!rec.name.isEmpty(), "every region has non-empty name");
      if (!rec.isShipNode)
        require(!rec.scenarioId.empty() && rec.scriptIngredientsKnown,
                "every playable region mapped to scenario with script ingredients");
    }
  }

  auto state = mnm::shell::createNewPureNativeCampaign(regions);
  require(state.isRealmUnlocked(0) && !state.isRealmUnlocked(1) && !state.isRealmUnlocked(2),
          "only Celtic starts unlocked");
  require(state.isRegionUnlocked(0, 1) && !state.isRegionUnlocked(0, 2) &&
              !state.isRegionUnlocked(0, 3),
          "only Celtic Region 1 starts unlocked");

  // Defeat on Region 1 awards 0 XP without unlocking Region 2.
  const auto defeat = state.recordBattleOutcome(
      regions[0][0].id, regions[0][0].name, 0, 1, 0, false, 40, {8, 12, 16});
  require(!defeat.victory && defeat.totalAwarded == 0 && state.experiencePoints == 0,
          "defeat awards 0 XP");
  require(!state.isRegionUnlocked(0, 2) && !state.isRealmUnlocked(1),
          "defeat does not unlock next region");

  // Victory on Celtic Region 1 at Apprentice (1): 40 + 20 + 30 completion = 90 XP.
  // Branching adjacency unlocks BOTH Celtic Region 2 and Region 3; Greek stays locked
  // until Celtic Region 8 (Joyous Garde) is conquered.
  const auto victory = state.recordBattleOutcome(
      regions[0][0].id, regions[0][0].name, 0, 1, 1, true, 120, {8, 12, 16});
  require(victory.victory && victory.firstClear && victory.totalAwarded == 90,
          "first-clear Apprentice victory awards 90 XP");
  require(state.experiencePoints == 90, "cumulative XP is 90");
  require(state.isRegionCompleted(regions[0][0].id), "Celtic Region 1 completed");
  require(state.isRegionUnlocked(0, 2) && state.isRegionUnlocked(0, 3) &&
              !state.isRegionUnlocked(0, 4),
          "Celtic Region 1 unlocks adjacent Regions 2 and 3 (not 4)");
  require(!state.isRealmUnlocked(1) && !state.isRegionUnlocked(1, 1),
          "Greek Realm stays locked until Celtic Region 8 is conquered");
  require(state.unlockedSummonRoster().size() == 6, "roster expanded after 1 clear");

  // Fresh campaign defaults must match Wizards/_start.wzd (50 mana, 200 HP, 15 control).
  {
    const auto fresh = mnm::shell::createNewPureNativeCampaign(regions);
    const auto freshLoadout = fresh.resolveBattleLoadout();
    require(fresh.stats[0] == 50 && fresh.stats[1] == 200 && fresh.stats[2] == 15 &&
                freshLoadout.startingMana == 50u && freshLoadout.maxHealth == 200u &&
                freshLoadout.controlLimit == 15u,
            "fresh campaign stats/loadout must match _start.wzd (50 mana, 200 HP, 15 control)");
  }

  // Verify complete 21-ingredient retail Spellbox catalog parity with canonicalInstalledSpellRecipes().
  {
    const auto &catalog = mnm::shell::campaignSpellboxCatalog();
    const auto recipes = mnm::game::canonicalInstalledSpellRecipes();
    require(catalog.size() == 21u, "campaignSpellboxCatalog must expose all 21 retail ingredients");
    for (unsigned id = 0u; id < 21u; ++id) {
      const auto *spec = mnm::shell::findCampaignSpellboxIngredientByMitemId(id);
      require(spec != nullptr && spec->mitemId == id && spec->artIndex == int(id),
              "every mitemId 0..20 must map 1:1 to mitems.spr frame index");
      require(mnm::shell::findCampaignSpellboxIngredient(QLatin1String(spec->id)) == spec &&
                  mnm::shell::findCampaignSpellboxIngredient(QString::number(id)) == spec,
              "findCampaignSpellboxIngredient must resolve canonical and numeric mitem IDs");
      for (unsigned a = 0u; a < 3u; ++a) {
        const unsigned expectedSpell = recipes.ingredients[id].spells[a];
        require(spec->spellIds[a] == expectedSpell && spec->spellArt[a] == int(expectedSpell + 2u),
                "Spellbox catalog recipe spellId and Talisman.spr frame must match mitems.cfg");
      }
    }
    // Verify legacy pre-21-ingredient save IDs migrate cleanly.
    require(mnm::shell::findCampaignSpellboxIngredient(QStringLiteral("ingredient-sulfur"))->mitemId == 1u &&
                mnm::shell::findCampaignSpellboxIngredient(QStringLiteral("ingredient-feather"))->mitemId == 14u &&
                mnm::shell::findCampaignSpellboxIngredient(QStringLiteral("ingredient-dragonscale"))->mitemId == 20u &&
                mnm::shell::findCampaignSpellboxIngredient(QStringLiteral("ingredient-batwing"))->mitemId == 11u,
            "legacy placeholder Spellbox save IDs must map cleanly to retail ingredients");
  }

  // Atomic JSON save/load/list/delete round-trip + Spellbox battle loadout resolution.
  QTemporaryDir tmp;
  require(tmp.isValid(), "temp dir created");
  const std::filesystem::path saveDir = tmp.path().toStdString();
  state.stats[0] = 75;  // Mana -> exact 75 starting mana (no 3x inflation)
  state.stats[1] = 320; // Upgraded Health -> flows into battle loadout
  state.stats[2] = 14;  // Control limit
  state.talismanLoadout.push_back(
      {QStringLiteral("talisman-0-0"), QStringLiteral("ingredient-iron"),
       QStringLiteral("ingredient-iron-a0"), 0});
  state.talismanLoadout.push_back(
      {QStringLiteral("talisman-1-0"), QStringLiteral("ingredient-diamond"),
       QStringLiteral("ingredient-diamond-a1"), 1});
  state.talismanLoadout.push_back(
      {QStringLiteral("talisman-2-0"), QStringLiteral("ingredient-mandrake"),
       QStringLiteral("ingredient-mandrake-a2"), 2});

  const auto resolved = state.resolveBattleLoadout();
  require(resolved.startingMana == 75 && resolved.maxHealth == 320 && resolved.controlLimit == 14,
          "resolved loadout mana/maxHealth/controlLimit mismatch");
  require(resolved.talismanAssignments[0] == 18 && resolved.talismanAssignments[21] == 20 &&
              resolved.talismanAssignments[42] == 3,
          "resolved talismanAssignments mitem IDs mismatch (Iron=18, Diamond=20, Mandrake=3)");
  require(std::find(resolved.extraSpells.begin(), resolved.extraSpells.end(), 38u) !=
              resolved.extraSpells.end(),
          "Iron Law should unlock Bury (38) in extraSpells");
  require(std::find(resolved.summonRoster.begin(), resolved.summonRoster.end(), 18u) !=
              resolved.summonRoster.end(),
          "Diamond Neutral should unlock Summon Dragon (18) in summonRoster");
  require(std::find(resolved.summonRoster.begin(), resolved.summonRoster.end(), 10u) !=
              resolved.summonRoster.end(),
          "Mandrake Chaos should unlock Summon Redcap (10) in summonRoster");

  QString savedId, err;
  require(mnm::shell::savePureNativeCampaign(saveDir, QStringLiteral("Hero Run"), state, &savedId,
                                             &err),
          "save campaign succeeded");
  require(savedId == QStringLiteral("Hero_Run"), "save name sanitized cleanly");

  const auto listed = mnm::shell::listPureNativeCampaignSaves(saveDir);
  require(listed.size() == 1 && listed[0].id == savedId, "listed 1 saved campaign");

  const auto loaded = mnm::shell::loadPureNativeCampaign(saveDir, savedId, &err);
  require(loaded.has_value(), "loaded saved campaign");
  require(loaded->experiencePoints == 90 && loaded->completedRegionCount() == 1 &&
              loaded->isRegionUnlocked(0, 2) && loaded->isRegionUnlocked(0, 3) &&
              !loaded->isRealmUnlocked(1) && loaded->talismanLoadout.size() == 3,
          "loaded campaign matches saved progression");
  const auto loadedResolved = loaded->resolveBattleLoadout();
  require(loadedResolved.talismanAssignments == resolved.talismanAssignments &&
              loadedResolved.controlLimit == 14,
          "loaded campaign resolved loadout matches pre-save loadout");

  // Verify the companion .mnmc sidecar also persisted and reloads the real talisman loadout.
  const auto mnmcLoaded = mnm::shell::loadPureNativeCampaignFromMnmc(
      saveDir / (savedId.toStdString() + ".mnmc"), regions, &err);
  require(mnmcLoaded.has_value() && mnmcLoaded->talismanLoadout.size() == 3 &&
              mnmcLoaded->resolveBattleLoadout().talismanAssignments == resolved.talismanAssignments,
          "MNMCAMP sidecar must persist and restore equipped 21-ingredient talisman loadout");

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
  {
    const auto inv = window.spellboxWidget()->inventory();
    require(inv.items.size() == 3,
            "fresh campaign Spellbox must expose only the 3 starter _start.wzd ingredients (Brimstone, Mandrake, Holly)");
    for (const auto &it : inv.items) {
      require(it.quantity == 1, "authentic Spellbox items must have quantity 1 per owned ingredient");
    }
    require(!window.spellboxWidget()->assignItem(QStringLiteral("ingredient-diamond"),
                                                 QStringLiteral("talisman-1-0"), &err),
            "unowned ingredient (Diamond) must not be assignable before it is collected");
  }
  const auto *cureEntry = window.grimoireAdapter().recipeCatalog().findSpell(41u);
  require(cureEntry != nullptr && cureEntry->spellBoxSound > 0 && cureEntry->spellBoxSound < 9999,
          "installed spells.cfg must provide authentic Cure SpellBoxSound");
  if (window.campaignUiAudio())
    window.campaignUiAudio()->clearPlayedHistory();
  require(window.spellboxWidget()->assignItem(QStringLiteral("ingredient-brimstone"),
                                              QStringLiteral("talisman-0-0"), &err),
          "assigned Brimstone to Law talisman (Cure)");
  if (window.campaignUiAudio() && window.campaignUiAudio()->running()) {
    const auto playedIds = window.campaignUiAudio()->recentPlayedSoundIds();
    require(std::find(playedIds.begin(), playedIds.end(), cureEntry->spellBoxSound) !=
                playedIds.end(),
            "assigning Brimstone to Law talisman must play Cure's authentic CFG SpellBoxSound");
  }
  require(!window.spellboxWidget()->assignItem(QStringLiteral("ingredient-brimstone"),
                                               QStringLiteral("talisman-1-0"), &err),
          "already-slotted ingredient must not be assignable to a second talisman simultaneously");
  require(window.spellboxWidget()->assignItem(QStringLiteral("ingredient-mandrake"),
                                              QStringLiteral("talisman-1-0"), &err),
          "assigned Mandrake to Neutral talisman (Summon Bat)");
  require(window.spellboxWidget()->assignItem(QStringLiteral("ingredient-holly"),
                                              QStringLiteral("talisman-2-0"), &err),
          "assigned Holly to Chaos talisman (Summon Zombie)");
  const auto draftLoadout = window.spellboxWidget()->draftRequest();
  Q_EMIT window.spellboxWidget()->loadoutAccepted(draftLoadout);
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer,
          "returned from Spellbox to Realm Viewer");
  require(window.state().talismanLoadout.size() == 3 &&
              window.state().progression.spellbook().equippedTalismans.size() == 3,
          "all 3 talisman assignments persisted to both campaign state and CampaignProgression");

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
  auto *cureBtn = window.battleWindow()->findChild<QPushButton *>(QStringLiteral("Cure"));
  auto *batBtn =
      window.battleWindow()->findChild<QPushButton *>(QStringLiteral("Summon Bat"));
  require(cureBtn != nullptr && batBtn != nullptr,
          "Spellbox Law Brimstone (Cure) & Neutral Mandrake (Summon Bat) missing in battle HUD");
  require(!cureBtn->icon().isNull() && !batBtn->icon().isNull(),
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
  require(window.campaignMusic() != nullptr && window.campaignMusic()->ducked(),
          "Opening Hermes briefing card must duck campaign battle music");
  dlgContinue->click();
  QApplication::processEvents();
  require(dlgCard->isHidden(), "Clicking Continue must dismiss Hermes briefing card");
  require(window.campaignMusic() != nullptr && !window.campaignMusic()->ducked(),
          "Dismissing Hermes briefing card must restore unducked campaign battle music");
  require(isEmbeddedPureNativeBattleRunning(window.battleWindow()),
          "Dismissing opening Hermes briefing card must automatically start the battle loop");

  // 3c. Verify in-battle Menu button opens MiniMenuWidget (Campaign mode), supports
  // Preferences (change + OK and Cancel) + SaveGame round-trips, and resumes battle cleanly on Cancel.
  auto *battleMenuBtn = window.battleWindow()->findChild<QPushButton *>("battleMenuButton");
  require(battleMenuBtn != nullptr, "battleMenuButton missing in embedded campaign battle");
  battleMenuBtn->click();
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::MiniMenu &&
              window.miniMenuWidget() != nullptr &&
              window.miniMenuWidget()->mode() == MiniMenuWidget::Mode::Campaign &&
              !isEmbeddedPureNativeBattleRunning(window.battleWindow()),
          "Menu button during campaign battle must pause battle and open MiniMenuWidget in Campaign mode");
  Q_EMIT window.miniMenuWidget()->actionRequested(MiniMenuWidget::Action::Preferences);
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::Preferences &&
              window.preferencesWidget() != nullptr,
          "MiniMenu Preferences must open PreferencesWidget");
  {
    PreferencesWidget::Settings edited = window.preferences();
    edited.gameSpeed = PreferencesWidget::Speed::Fast;
    require(window.preferencesWidget()->setSettings(edited),
            "setSettings failed on in-battle PreferencesWidget");
    auto *prefsOk = window.preferencesWidget()->findChild<QPushButton *>("preferencesOk");
    require(prefsOk != nullptr, "preferencesOk button missing on in-battle PreferencesWidget");
    prefsOk->click();
    QApplication::processEvents();
    require(window.currentScreen() == PureNativeCampaignWindow::Screen::MiniMenu &&
                window.preferences().gameSpeed == PreferencesWidget::Speed::Fast,
            "Applying in-battle Preferences must update settings and return to MiniMenu");
  }
  Q_EMIT window.miniMenuWidget()->actionRequested(MiniMenuWidget::Action::Preferences);
  QApplication::processEvents();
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
              window.battleWindow() != nullptr &&
              isEmbeddedPureNativeBattleRunning(window.battleWindow()),
          "MiniMenu Cancel must resume active battle loop after Preferences changes");

  // Also verify manual pause is preserved across a MiniMenu round-trip.
  pauseEmbeddedPureNativeBattle(window.battleWindow());
  require(!isEmbeddedPureNativeBattleRunning(window.battleWindow()),
          "manual pause stopped embedded battle");
  battleMenuBtn->click();
  QApplication::processEvents();
  Q_EMIT window.miniMenuWidget()->actionRequested(MiniMenuWidget::Action::Cancel);
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::Battle &&
              !isEmbeddedPureNativeBattleRunning(window.battleWindow()),
          "MiniMenu Cancel must preserve manual pause state");
  resumeEmbeddedPureNativeBattle(window.battleWindow());
  require(isEmbeddedPureNativeBattleRunning(window.battleWindow()),
          "re-resumed battle before retreat confirm test");

  // 3d. Verify Return to Realm triggers NativeConfirmModal ("No" stays in battle and resumes).
  auto *retreatBtn = window.battleWindow()->findChild<QPushButton *>("returnToRealm");
  require(retreatBtn != nullptr, "returnToRealm button missing in embedded campaign battle");
  retreatBtn->click();
  QApplication::processEvents();
  require(window.confirmModalWidget() != nullptr && window.confirmModalWidget()->modalActive() &&
              !isEmbeddedPureNativeBattleRunning(window.battleWindow()),
          "Return to Realm must pause battle and open NativeConfirmModal");
  auto *modalNo = window.confirmModalWidget()->findChild<QPushButton *>("nativeModalButton1");
  auto *modalYes = window.confirmModalWidget()->findChild<QPushButton *>("nativeModalButton0");
  require(modalYes != nullptr && modalNo != nullptr, "Campaign confirm modal buttons missing");
  modalNo->click();
  QApplication::processEvents();
  require(!window.confirmModalWidget()->modalActive() &&
              window.currentScreen() == PureNativeCampaignWindow::Screen::Battle &&
              isEmbeddedPureNativeBattleRunning(window.battleWindow()),
          "Answering No on retreat confirm must stay in battle and resume running loop");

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
              window.state().isRegionUnlocked(0, 3) &&
              !window.state().isRealmUnlocked(1),
          "campaign progression recorded (+90 XP, Celtic Regions 2 & 3 unlocked, Greek locked until Celtic 8)");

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
              window.state().isRegionUnlocked(0, 2) && window.state().isRegionUnlocked(0, 3) &&
              !window.state().isRealmUnlocked(1),
          "loaded campaign restored XP, upgraded Mana, and branching unlocks");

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
  {
    // Verify PE32 0x004addc0 / 0x004ba850 slider clamping and SP regionIndex selection.
    mnm::assets::QuickBattleDefaults rawDefaults{};
    rawDefaults.mana = 999;
    rawDefaults.health = 50;
    rawDefaults.controlLimit = 99;
    rawDefaults.regionIndex = 1;
    const auto clamped = mnm::shell::clampQuickBattleDefaults(rawDefaults);
    require(clamped.mana == 200 && clamped.health == 100 && clamped.controlLimit == 30 &&
                clamped.regionIndex == 1,
            "clampQuickBattleDefaults must enforce PE32 slider bounds and preserve regionIndex");
    const auto secondMapCfg =
        mnm::shell::createDefaultQuickBattleConfig(maps, names, &rawDefaults);
    if (maps.size() >= 2 && maps[0].isRealmBattle && maps[1].isRealmBattle) {
      require(secondMapCfg.mapId != cfg.mapId,
              "createDefaultQuickBattleConfig must honor QuickBattleDefaults::regionIndex");
    }
    // Verify GAP-11 (#40 0x004ba850 QuickBattleMP::LoadDefaults) multiplayer lobby defaults consumer.
    const auto mpLobby = mnm::shell::createDefaultMultiplayerLobby(maps, &rawDefaults);
    require(mpLobby.values[0] == 200 && mpLobby.values[1] == 100 && mpLobby.values[12] == 30 &&
                !mpLobby.mapId.isEmpty(),
            "createDefaultMultiplayerLobby must clamp MP defaults and select regionIndex map");
    if (maps.size() >= 2 && maps[0].isRealmBattle && maps[1].isRealmBattle) {
      require(mpLobby.mapId == secondMapCfg.mapId,
              "createDefaultMultiplayerLobby must resolve the same regionIndex map");
    }
  }
  cfg.mapId = QStringLiteral("Greek/Plains/GPsec01");
  cfg.mapName = QStringLiteral("Greek Plains — Sunlit Steppe");
  cfg.difficulty = 3; // Wizard
  cfg.modMode = mnm::shell::QuickBattleModMode::FullSpellbook;
  cfg.rosterPreset = mnm::shell::QuickBattleRosterPreset::Custom;
  cfg.customSpeciesCsv = QStringLiteral("1,4,11,18,22");
  cfg.startingMana = 260;
  cfg.controlLimit = 15;
  cfg.magicItems = 10;
  cfg.placesOfPower = 6;
  cfg.manaSprites = 8;
  cfg.artefacts = 15;
  cfg.wizardHealth = 520;
  cfg.lives = 4;
  cfg.gameTime = 25;
  cfg.handicaps = {10u, 0u, 25u, 0u};
  cfg.talismans = {4u, 2u, 5u};
  cfg.seed = 42;
  cfg.commander = true;
  mnm::shell::syncWidgetSetupFromConfig(cfg);
  require(cfg.widgetSetup.values[int(SinglePlayerBattleWidget::Rule::Health)] == 520 &&
              cfg.widgetSetup.values[int(SinglePlayerBattleWidget::Rule::Lives)] == 4 &&
              cfg.widgetSetup.values[int(SinglePlayerBattleWidget::Rule::GameTime)] == 25 &&
              cfg.widgetSetup.players[0].handicap == 10 &&
              cfg.widgetSetup.players[2].handicap == 25 &&
              cfg.widgetSetup.values[int(SinglePlayerBattleWidget::Rule::PlacesOfPower)] == 6 &&
              cfg.widgetSetup.values[int(SinglePlayerBattleWidget::Rule::ManaSprites)] == 8 &&
              cfg.widgetSetup.values[int(SinglePlayerBattleWidget::Rule::Artefacts)] == 15,
          "syncWidgetSetupFromConfig must mirror Health/Lives/GameTime/Handicap/PlacesOfPower/ManaSprites/Artefacts");
  cfg.wizardHealth = 400;
  cfg.lives = 1;
  cfg.gameTime = 0;
  cfg.handicaps = {0u, 0u, 0u, 0u};
  cfg.placesOfPower = 0;
  cfg.manaSprites = 0;
  cfg.artefacts = 0;
  mnm::shell::syncConfigFromWidgetSetup(cfg, cfg.widgetSetup);
  require(cfg.wizardHealth == 520u && cfg.lives == 4u && cfg.gameTime == 25u &&
              cfg.handicaps[0] == 10u && cfg.handicaps[2] == 25u &&
              cfg.placesOfPower == 6u && cfg.manaSprites == 8u && cfg.artefacts == 15u,
          "syncConfigFromWidgetSetup must preserve Health/Lives/GameTime/Handicap/PlacesOfPower/ManaSprites/Artefacts");

  PureNativeEmbeddedBattleSpec spec;
  require(mnm::shell::buildQuickBattleEmbeddedSpec(cfg, maps, assetsRoot, true, true,
                                                   GlViewport::Scaling::Sharp, &spec, &err),
          "buildQuickBattleEmbeddedSpec failed for FullSpellbook");
  require(spec.realmScenario == "Greek/Plains/GPsec01" && spec.seed == 42 && spec.commander &&
              spec.startingManaOverride == 260u && spec.poolCapacityOverride == 28u &&
              spec.fullSpellbookOverride == true && spec.strategicAiOverride == true &&
              spec.powerPointsOnlyOverride == false &&
              spec.quickBattleHealth == 520u && spec.quickBattleControlLimit == 15u &&
              spec.quickBattleLives == 4u && spec.quickBattleGameTime == 25u &&
              spec.quickBattleHandicaps.has_value() && (*spec.quickBattleHandicaps)[0] == 10u &&
              (*spec.quickBattleHandicaps)[2] == 25u && spec.quickBattleNoInitialGuards &&
              spec.quickBattlePlacesOfPower == 6u && spec.quickBattleManaSprites == 8u &&
              spec.quickBattleArtefacts == 15u && spec.spellbox.enabled &&
              spec.spellbox.controlLimit == 15u && spec.spellbox.defaultCastWindup == 2u &&
              spec.spellbox.talismans == std::array<unsigned, 3>{4u, 2u, 5u} &&
              // Exact Chaos.exe 0x004ae749: 10 magic items truncated by 10% slot-0 handicap -> 9.
              spec.spellbox.grantIngredients.size() == 9 && spec.summonRoster.size() == 5,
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

  // 1. Clicking Quick Battle on Main Menu opens QuickBattleMenuWidget (Create MP / Join MP / Single Player),
  //    and clicking Create Single Player Game opens SinglePlayerBattleWidget setup (NOT immediate battle).
  auto *quickBtn = window.mainMenuWidget()->findChild<QPushButton *>(QStringLiteral("mainMenuAction2"));
  require(quickBtn != nullptr, "mainMenuAction2 (Quick Battle) button missing");
  quickBtn->click();
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::QuickBattleMenu,
          "Quick Battle menu button should open QuickBattleMenu screen");
  auto *spMenuBtn = window.findChild<QPushButton *>(QStringLiteral("quickBattleAction2"));
  require(spMenuBtn != nullptr, "quickBattleAction2 (Create Single Player Game) button missing");
  spMenuBtn->click();
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::QuickBattleSetup,
          "Create Single Player Game button should open QuickBattleSetup screen");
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

  // 5. Click Start in Full Spellbook mode -> opens authentic Quick Battle Portmanteau (Spell Box)!
  auto *qbSpellboxBtn = window.findChild<QPushButton *>(QStringLiteral("quickBattleSpellbox"));
  require(qbSpellboxBtn != nullptr && qbSpellboxBtn->isEnabled(),
          "Quick Battle Setup must expose enabled 'Spell Box...' button in Full Spellbook mode");
  startBtn->click();
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::QuickBattleSpellbox &&
              window.spellboxWidget() != nullptr && window.battleWindow() == nullptr,
          "Start in Full Spellbook Quick Battle must open QuickBattleSpellbox before launching battle");
  {
    auto *okBtn = window.spellboxWidget()->findChild<QPushButton *>(QStringLiteral("spellboxOK"));
    auto *cancelBtn =
        window.spellboxWidget()->findChild<QPushButton *>(QStringLiteral("spellboxCancel"));
    require(okBtn && okBtn->text() == QStringLiteral("Start battle") && cancelBtn &&
                cancelBtn->text() == QStringLiteral("Back"),
            "Quick Battle Portmanteau buttons must read 'Start battle' and 'Back'");
    const auto qbInv = window.spellboxWidget()->inventory();
    require(!qbInv.items.isEmpty() && qbInv.talismans.size() == 11,
            "Quick Battle Portmanteau must expose sampled ingredients and Law(4)+Neutral(2)+Chaos(5)=11 talismans");
    for (const auto &it : qbInv.items)
      require(it.quantity == 1, "Quick Battle Portmanteau items must have quantity 1");

    // Clicking Back returns to Quick Battle Setup preserving configured sliders & map.
    cancelBtn->click();
    QApplication::processEvents();
    require(window.currentScreen() == PureNativeCampaignWindow::Screen::QuickBattleSetup &&
                window.quickBattleConfig().mapId == QStringLiteral("Greek/Plains/GPsec01") &&
                window.quickBattleConfig().startingMana == 260u &&
                window.quickBattleConfig().seed == 42u,
            "Clicking Back in Quick Battle Portmanteau must return to Setup preserving draft");
  }

  // Reopen Quick Battle Portmanteau via 'Spell Box...', slot sampled ingredients, and click Start battle!
  qbSpellboxBtn->click();
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::QuickBattleSpellbox,
          "Spell Box button must open QuickBattleSpellbox");
  QString slottedLawSpellName;
  QString slottedNeutralSpellName;
  {
    const auto qbInv = window.spellboxWidget()->inventory();
    require(qbInv.items.size() >= 2, "expected at least 2 sampled Quick Battle ingredients");
    if (window.campaignUiAudio())
      window.campaignUiAudio()->clearPlayedHistory();
    require(window.spellboxWidget()->assignItem(qbInv.items[0].id, QStringLiteral("talisman-0-0"),
                                                &err),
            "assigned sampled item 0 to Quick Battle Law talisman");
    slottedLawSpellName = qbInv.items[0].spells[0].name;
    if (window.campaignUiAudio() && window.campaignUiAudio()->running()) {
      require(!window.campaignUiAudio()->recentPlayedSoundIds().empty(),
              "assigning Quick Battle ingredient must play Portmanteau audio cue");
    }
    require(window.spellboxWidget()->assignItem(qbInv.items[1].id, QStringLiteral("talisman-1-0"),
                                                &err),
            "assigned sampled item 1 to Quick Battle Neutral talisman");
    slottedNeutralSpellName = qbInv.items[1].spells[1].name;
    window.spellboxWidget()
        ->findChild<QPushButton *>(QStringLiteral("spellboxOK"))
        ->click();
    QApplication::processEvents();
  }
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::Battle &&
              window.battleWindow() != nullptr &&
              window.quickBattleConfig().talismanAssignments.has_value(),
          "Start battle in Quick Battle Portmanteau must launch live Quick Battle with talisman loadout");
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
  require(window.battleWindow()->findChild<QPushButton *>(slottedLawSpellName) != nullptr &&
              window.battleWindow()->findChild<QPushButton *>(slottedNeutralSpellName) != nullptr,
          "Quick Battle Portmanteau slotted spells must appear as castable buttons in battle HUD");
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
  {
    auto *p1 = window.quickBattleResultWidget()->findChild<QLabel *>(QStringLiteral("quickResultPortrait1"));
    auto *p2 = window.quickBattleResultWidget()->findChild<QLabel *>(QStringLiteral("quickResultPortrait2"));
    require(p1 != nullptr && !p1->pixmap().isNull() && p1->text().isEmpty() &&
                p2 != nullptr && !p2->pixmap().isNull() && p2->text().isEmpty(),
            "QuickBattleResultWidget must render authentic wizard portrait sprites");
  }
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

void appendU32(std::vector<std::uint8_t> &out, std::uint32_t v) {
  for (unsigned i = 0; i < 4; ++i)
    out.push_back(static_cast<std::uint8_t>((v >> (8 * i)) & 0xffu));
}

void putU32(std::vector<std::uint8_t> &buf, std::size_t off, std::uint32_t v) {
  for (unsigned i = 0; i < 4; ++i)
    buf.at(off + i) = static_cast<std::uint8_t>((v >> (8 * i)) & 0xffu);
}

void putI32(std::vector<std::uint8_t> &buf, std::size_t off, std::int32_t v) {
  putU32(buf, off, static_cast<std::uint32_t>(v));
}

void putStr(std::vector<std::uint8_t> &buf, std::size_t off, std::size_t cap,
            const std::string &s) {
  std::fill(buf.begin() + static_cast<std::ptrdiff_t>(off),
            buf.begin() + static_cast<std::ptrdiff_t>(off + cap), 0);
  const std::size_t n = std::min(cap, s.size());
  std::memcpy(buf.data() + off, s.data(), n);
}

std::uint32_t packChecksum(const std::vector<std::uint8_t> &b) {
  std::uint32_t v = 0;
  for (std::size_t p = 0; p + 4 <= b.size(); p += 4) {
    std::uint32_t w = 0;
    for (unsigned i = 0; i < 4; ++i)
      w |= std::uint32_t(b[p + i]) << (8 * i);
    if ((p / 4) & 1)
      v += w;
    else
      v ^= w;
  }
  return v;
}

std::vector<std::uint8_t> packNoCdContainer(const std::vector<std::uint8_t> &decoded,
                                            std::uint32_t seed) {
  std::vector<std::uint8_t> clear;
  clear.reserve(20 + decoded.size());
  appendU32(clear, seed);
  appendU32(clear, std::uint32_t(decoded.size()));
  const std::uint32_t csum = packChecksum(decoded);
  appendU32(clear, csum);
  appendU32(clear, csum);
  appendU32(clear, 0u);
  clear.insert(clear.end(), decoded.begin(), decoded.end());

  std::array<std::uint32_t, 250> state{};
  std::uint32_t s = seed;
  for (std::size_t i = 250; i-- > 0;) {
    const std::uint64_t product = std::uint64_t(s) * 0x41c64e6dULL;
    const auto old = static_cast<std::uint32_t>(product);
    s = old + 0x3039U;
    const auto high = static_cast<std::uint32_t>((product >> 32) << 16) + 0xffffU +
                      std::uint32_t(s < old);
    state[i] = (s >> 16) | (high & 0xffff0000U);
  }
  std::uint32_t bit = 0x80000000U, keep = 0xffffffffU;
  for (std::size_t i = 3; i < 224; i += 7) {
    state[i] = (state[i] & keep) | bit;
    bit >>= 1;
    keep >>= 1;
  }
  std::size_t left = 0, right = 103;
  auto nextRng = [&]() {
    const auto v = state[left] ^ state[right];
    state[left] = v;
    left = (left + 1) % 250;
    right = (right + 1) % 250;
    return v;
  };
  std::size_t p = 4;
  for (; p + 4 <= clear.size(); p += 4) {
    std::uint32_t w = 0;
    for (unsigned i = 0; i < 4; ++i)
      w |= std::uint32_t(clear[p + i]) << (8 * i);
    w ^= nextRng();
    for (unsigned i = 0; i < 4; ++i)
      clear[p + i] = static_cast<std::uint8_t>(w >> (8 * i));
  }
  const std::size_t rem = clear.size() - p;
  for (std::size_t i = 0; i < rem; ++i)
    clear[p] ^= static_cast<std::uint8_t>(nextRng());
  return clear;
}

std::vector<std::uint8_t> buildSyntheticGreekSavBytes(bool withActiveBattle) {
  std::vector<std::uint8_t> raw;
  appendU32(raw, 0x00564153u);
  appendU32(raw, 20u);
  appendU32(raw, 42u);

  std::vector<std::uint8_t> paths(0x200, 0);
  putStr(paths, 0, 256, "realms\\Greek\\Greek.CFG");
  putStr(paths, 256, 256, "greek");
  raw.insert(raw.end(), paths.begin(), paths.end());

  for (unsigned w = 0; w < 80; ++w) {
    std::vector<std::uint8_t> prefix(0x14a, 0);
    for (unsigned s = 0; s < 25; ++s)
      putU32(prefix, 0x8c + s * 4, 0xffffffffu);
    putStr(prefix, 0x104, 0x46, "noname");

    std::vector<std::uint32_t> spellList(30, 0u);
    std::array<std::uint32_t, 2> listHeader{0u, 0u};
    bool hasExt = false;

    if (w == 0) {
      putU32(prefix, 0x00, 1u);
      putU32(prefix, 0x04, 1u);
      putU32(prefix, 0x08, 0u);
      putStr(prefix, 0x0c, 16, "Cornelius");
      putI32(prefix, 0x3c, 125);
      putI32(prefix, 0x40, 460);
      putI32(prefix, 0x44, 22);
      putI32(prefix, 0x48, 45);
      putI32(prefix, 0x4c, 45);
      putU32(prefix, 0x58, 208);
      const std::vector<std::uint32_t> inv = {0, 1, 2, 3, 4, 5, 7, 13};
      for (std::size_t i = 0; i < inv.size(); ++i)
        putU32(prefix, 0x8c + i * 4, inv[i]);
      putU32(prefix, 0xf0, 2u);
      putU32(prefix, 0xf4, 2u);
      putU32(prefix, 0xf8, 1u);
      putU32(prefix, 0xfc, 4u);
      putU32(prefix, 0x100, 15u);
      const std::vector<std::uint32_t> spells = {1, 3, 18, 38, 41, 71};
      listHeader = {std::uint32_t(spells.size()), std::uint32_t(spells.size())};
      for (std::size_t i = 0; i < spells.size(); ++i)
        spellList[i] = spells[i];
      hasExt = true;
    }

    raw.insert(raw.end(), prefix.begin(), prefix.end());
    appendU32(raw, 0u);
    raw.insert(raw.end(), 1000, 0u);
    appendU32(raw, listHeader[0]);
    appendU32(raw, listHeader[1]);
    appendU32(raw, std::uint32_t(spellList.size()));
    for (auto v : spellList)
      appendU32(raw, v);
    raw.push_back(hasExt ? 1u : 0u);
    if (hasExt) {
      std::vector<std::uint8_t> ext(0x57c, 0);
      ext[12] = 2;
      ext[400] = 4;
      raw.insert(raw.end(), ext.begin(), ext.end());
    }
  }

  std::vector<std::uint8_t> realm(0x13dc, 0);
  putStr(realm, 0x00, 256, "Greek");
  putI32(realm, 0x100, 0);
  putI32(realm, 0x104, 13);
  putI32(realm, 0x108, 14);
  putStr(realm, 0x10c, 256, "realms\\medieval\\medieval.cfg");
  for (std::int32_t i = 0; i < 13; ++i) {
    putStr(realm, 0x84c + std::size_t(i) * 16, 16, "<_wizard_name_>");
    putI32(realm, 0xd4c + std::size_t(i) * 4, 1);
    putI32(realm, 0xe8c + std::size_t(i) * 4, i == 0 ? 1 : 5);
    putI32(realm, 0xfcc + std::size_t(i) * 4, i == 0 ? 8 : i);
    putI32(realm, 0x110c + std::size_t(i) * 4, i == 0 ? 8 : i);
    putI32(realm, 0x124c + std::size_t(i) * 4, i);
  }
  const std::vector<std::int32_t> owners = {0, 0, 0, 0, 0, 0, 0, 8, 9, 10, 11, 12, 0, 12};
  for (std::size_t i = 0; i < owners.size(); ++i)
    putI32(realm, 0x138c + i * 4, owners[i]);
  raw.insert(raw.end(), realm.begin(), realm.end());

  std::vector<std::uint8_t> ctrl(0x16c, 0);
  for (std::size_t i = 0; i < 63 + 25; ++i)
    putI32(ctrl, 12 + i * 4, -1);
  putU32(ctrl, 0, 2u);
  putU32(ctrl, 4, 2u);
  putU32(ctrl, 8, 1u);
  putI32(ctrl, 12 + 0 * 4, 2);
  putI32(ctrl, 12 + 1 * 4, 0);
  putI32(ctrl, 12 + 21 * 4, 5);
  putI32(ctrl, 12 + 22 * 4, 7);
  putI32(ctrl, 12 + 42 * 4, 3);
  putI32(ctrl, 12 + 63 * 4 + 0, 1);
  putI32(ctrl, 12 + 63 * 4 + 4, 4);
  putI32(ctrl, 12 + 63 * 4 + 8, 13);
  raw.insert(raw.end(), ctrl.begin(), ctrl.end());

  std::vector<std::uint8_t> globals(0x18, 0);
  putU32(globals, 0x10, 5u); // gameMode = 5 (single-player campaign)
  putU32(globals, 0x14, 2u); // difficulty = 2 (Adept)
  raw.insert(raw.end(), globals.begin(), globals.end());

  std::vector<std::uint8_t> scriptState(0x3268, 0u);
  putU32(scriptState, 0x00, 1u); // valid
  putStr(scriptState, 0x04, 32, "Cornelius");
  putI32(scriptState, 0x24, 3); // ALIVE_IN_CAMPAIGN
  putI32(scriptState, 0x28, 77);
  scriptState[0x3200 + 5] = 1u;  // EVT campaign flag 5
  scriptState[0x323c + 0] = 1u;  // Celtic region 1
  scriptState[0x323c + 8] = 1u;  // Greek region 1
  scriptState[0x323c + 15] = 1u; // Greek region 8 (cross-realm ScriptState completion)
  raw.insert(raw.end(), scriptState.begin(), scriptState.end());
  appendU32(raw, 400u); // ratingMax (0x006e2034)
  appendU32(raw, 300u); // ratingEarned (0x006e2038) -> Adept 100%

  if (withActiveBattle) {
    appendU32(raw, 0x17u);
    std::vector<std::uint8_t> wGlobals(0x18, 0u);
    putU32(wGlobals, 0x00, 14u);         // activeBattleRegionId
    putU32(wGlobals, 0x04, 0x13572468u); // activeBattlePrngSeed
    raw.insert(raw.end(), wGlobals.begin(), wGlobals.end());
    std::vector<std::uint8_t> tail(264, 0);
    putStr(tail, 0, 256, "Realms\\Greek\\Plains");
    raw.insert(raw.end(), tail.begin(), tail.end());
  } else {
    appendU32(raw, 0u);
  }
  return raw;
}

// Builds a complete, structurally valid 0x17 mid-battle Medieval Region 15 (Anglesey) .sav
// with maxMana=325, difficulty=2 (Adept), carried inventory, world objects, open exit portal,
// completed EVT events at tick 249, and state-slot diplomacy so PureNativeCampaignWindow can
// resume directly into Battle without external files.
std::vector<std::uint8_t> buildSyntheticMedievalResumableBattleSavBytes() {
  std::vector<std::uint8_t> raw;
  appendU32(raw, 0x00564153u);
  appendU32(raw, 20u);
  appendU32(raw, 42u);

  std::vector<std::uint8_t> paths(0x200, 0);
  putStr(paths, 0, 256, "realms\\Medieval\\Medieval.CFG");
  putStr(paths, 256, 256, "medieval");
  raw.insert(raw.end(), paths.begin(), paths.end());

  for (unsigned w = 0; w < 80; ++w) {
    std::vector<std::uint8_t> prefix(0x14a, 0);
    for (unsigned s = 0; s < 25; ++s)
      putU32(prefix, 0x8c + s * 4, 0xffffffffu);
    putStr(prefix, 0x104, 0x46, "noname");

    std::vector<std::uint32_t> spellList(30, 0u);
    std::array<std::uint32_t, 2> listHeader{0u, 0u};
    bool hasExt = false;

    if (w == 0) {
      putU32(prefix, 0x00, 1u);
      putU32(prefix, 0x04, 1u);
      putU32(prefix, 0x08, 0u);
      putStr(prefix, 0x0c, 16, "Cornelius");
      putI32(prefix, 0x3c, 325); // Authentic Medieval _startMEDIEVAL.wzd maxMana (> 200!)
      putI32(prefix, 0x40, 480);
      putI32(prefix, 0x44, 24);
      putI32(prefix, 0x48, 45);
      putI32(prefix, 0x4c, 45);
      putU32(prefix, 0x58, 350);
      const std::vector<std::uint32_t> inv = {0, 1, 2, 3, 4};
      for (std::size_t i = 0; i < inv.size(); ++i)
        putU32(prefix, 0x8c + i * 4, inv[i]);
      putU32(prefix, 0xf0, 2u);
      putU32(prefix, 0xf4, 2u);
      putU32(prefix, 0xf8, 1u);
      putU32(prefix, 0xfc, 4u);
      putU32(prefix, 0x100, 15u);
      const std::vector<std::uint32_t> spells = {1, 14, 71};
      listHeader = {std::uint32_t(spells.size()), std::uint32_t(spells.size())};
      for (std::size_t i = 0; i < spells.size(); ++i)
        spellList[i] = spells[i];
      hasExt = true;
    }

    raw.insert(raw.end(), prefix.begin(), prefix.end());
    appendU32(raw, 0u);
    raw.insert(raw.end(), 1000, 0u);
    appendU32(raw, listHeader[0]);
    appendU32(raw, listHeader[1]);
    appendU32(raw, std::uint32_t(spellList.size()));
    for (auto v : spellList)
      appendU32(raw, v);
    raw.push_back(hasExt ? 1u : 0u);
    if (hasExt) {
      std::vector<std::uint8_t> ext(0x57c, 0);
      raw.insert(raw.end(), ext.begin(), ext.end());
    }
  }

  std::vector<std::uint8_t> realm(0x13dc, 0);
  putStr(realm, 0x00, 256, "Medieval");
  putI32(realm, 0x100, 0);
  putI32(realm, 0x104, 17);
  putI32(realm, 0x108, 17);
  putStr(realm, 0x10c, 256, "realms\\medieval\\medieval.cfg");
  for (std::int32_t i = 0; i < 17; ++i) {
    putStr(realm, 0x84c + std::size_t(i) * 16, 16, "<_wizard_name_>");
    putI32(realm, 0xd4c + std::size_t(i) * 4, 1);
    putI32(realm, 0xe8c + std::size_t(i) * 4, i == 0 ? 1 : 5);
    putI32(realm, 0xfcc + std::size_t(i) * 4, i == 0 ? 15 : i);
    putI32(realm, 0x110c + std::size_t(i) * 4, i == 0 ? 15 : i);
    putI32(realm, 0x124c + std::size_t(i) * 4, i);
  }
  for (std::size_t i = 0; i < 17; ++i)
    putI32(realm, 0x138c + i * 4, i < 14 ? 0 : static_cast<std::int32_t>(i));
  raw.insert(raw.end(), realm.begin(), realm.end());

  std::vector<std::uint8_t> ctrl(0x16c, 0);
  for (std::size_t i = 0; i < 63 + 25; ++i)
    putI32(ctrl, 12 + i * 4, -1);
  putU32(ctrl, 0, 2u);
  putU32(ctrl, 4, 2u);
  putU32(ctrl, 8, 1u);
  putI32(ctrl, 12 + 0 * 4, 3);  // Law slot 0: Mandrake
  putI32(ctrl, 12 + 21 * 4, 1); // Neutral slot 0: Brimstone
  putI32(ctrl, 12 + 42 * 4, 4); // Chaos slot 0: Holly
  putI32(ctrl, 12 + 63 * 4 + 0, 0);
  putI32(ctrl, 12 + 63 * 4 + 4, 2);
  raw.insert(raw.end(), ctrl.begin(), ctrl.end());

  std::vector<std::uint8_t> globals(0x18, 0);
  putU32(globals, 0x10, 5u); // single-player campaign
  putU32(globals, 0x14, 2u); // difficulty = 2 (Adept)
  raw.insert(raw.end(), globals.begin(), globals.end());

  std::vector<std::uint8_t> scriptState(0x3268, 0u);
  putU32(scriptState, 0x00, 1u);
  putStr(scriptState, 0x04, 32, "Cornelius");
  putI32(scriptState, 0x24, 1); // ALIVE_IN_BATTLE
  putI32(scriptState, 0x28, 0); // creatureId 0
  raw.insert(raw.end(), scriptState.begin(), scriptState.end());
  appendU32(raw, 400u);
  appendU32(raw, 300u);

  // World section (0x17) with complete structurally valid SavedWorld!
  appendU32(raw, 0x17u);
  std::vector<std::uint8_t> wGlobals(0x18, 0u);
  putU32(wGlobals, 0x00, 15u); // Medieval Region 15 (Anglesey)
  putU32(wGlobals, 0x04, 17u); // PRNG seed
  raw.insert(raw.end(), wGlobals.begin(), wGlobals.end());

  auto zero = [&](std::size_t n) { raw.resize(raw.size() + n, 0u); };
  const auto mapPathOff = raw.size();
  zero(256);
  putStr(raw, mapPathOff, 256, "Realms\\Medieval\\Coastal");
  for (std::uint32_t i = 0; i < 4; ++i)
    appendU32(raw, i == 0 ? 15u : (i == 1 ? 17u : 0u));
  appendU32(raw, 0u);   // resource-registry count
  appendU32(raw, 249u); // counter = tick 249
  // map (0 cells -> falls back to stitched map terrain cleanly)
  zero(76);
  appendU32(raw, 0u);
  zero(20); zero(20); zero(1864);
  appendU32(raw, 0u); appendU32(raw, 0u);
  zero(20); zero(20);
  zero(8); appendU32(raw, 0u); appendU32(raw, 0u);
  // eight-state-slots: slot 0 Cornelius (human), slot 1 Wandering
  for (unsigned s = 0; s < 8; ++s) {
    if (s == 0 || s == 1) {
      appendU32(raw, 1u);
      const auto off = raw.size();
      zero(0x150);
      putU32(raw, off + 0u, s == 0 ? 1u : 0u);
      raw[off + 0x14u + 0u] = 1u;
      raw[off + 0x14u + 1u] = (s == 0) ? 0u : 1u;
      putStr(raw, off + 0x4cu, 32, s == 0 ? "Cornelius" : "Wandering");
      putI32(raw, off + 0x14cu, s == 0 ? 0 : -1);
    } else {
      appendU32(raw, 0u);
    }
  }
  appendU32(raw, 0u);
  // creatures: 1 living player wizard carrying key(51) + Garlic(101)
  zero(8); appendU32(raw, 0u); appendU32(raw, 1u);
  {
    mnm::assets::SavedWorldCreature wiz{};
    wiz.creatureId = 0u;
    wiz.active = true;
    wiz.speciesId = 0u;
    wiz.animationFile = "creatures\\wizard5.ani";
    wiz.tileX = 20; wiz.tileY = 20; wiz.tileZ = 4;
    wiz.worldX = 20 * 32; wiz.worldY = 20 * 32; wiz.worldZ = 4 * 16 + 1;
    wiz.health = 420; wiz.maxHealth = 480;
    wiz.manaFp8 = 260 * 256; wiz.maxMana = 325;
    wiz.owner = 0;
    wiz.inventory.push_back({0u, 51u, 0u, 0u, 0u, 1u, 1u});
    wiz.inventory.push_back({1u, 101u, 0u, 0u, 0u, 1u, 1u});
    const bool ok = mnm::assets::encodeSavedWorldCreature(
        wiz, [&](const void *data, std::size_t n) {
          const auto *p = static_cast<const std::uint8_t *>(data);
          raw.insert(raw.end(), p, p + n);
          return true;
        });
    require(ok, "failed to encode synthetic Medieval wizard creature");
  }
  zero(28 * 4); appendU32(raw, 0u); zero(16 * 4);
  zero(12);
  // missiles (EffectManager): 1 open exit portal (EffectType 62)
  appendU32(raw, 1u); // count
  appendU32(raw, 0u); // pad
  {
    appendU32(raw, 126u); // effectId
    appendU32(raw, 1u);   // active
    const auto hOff = raw.size();
    zero(8 * 4);
    putI32(raw, hOff + 0, 24);
    putI32(raw, hOff + 4, 24);
    putI32(raw, hOff + 8, 4);
    putU32(raw, hOff + 28, 62u); // ET 62 = exit portal
    zero(0xfc + 0x38);
    appendU32(raw, 0u); // attached=0
    zero(0x9a);
  }
  zero(12);
  for (unsigned i = 0; i < 4; ++i)
    appendU32(raw, 0u);
  // effects (ObjectManager): 2 world objects (Mana Sprite 19 + Tincal 99)
  appendU32(raw, 2u);
  for (unsigned oi = 0; oi < 2; ++oi) {
    appendU32(raw, oi);
    appendU32(raw, 1u);
    const auto hOff = raw.size();
    zero(7 * 4 + 2);
    putI32(raw, hOff + 0, 22 + static_cast<std::int32_t>(oi * 2));
    putI32(raw, hOff + 4, 22);
    putI32(raw, hOff + 8, 4);
    appendU32(raw, oi == 0 ? 19u : 99u);
    appendU32(raw, 0xffffffffu); // null animation
    const auto tOff = raw.size();
    zero(0x1c);
    putI32(raw, tOff + 8, oi == 0 ? 30 : 1); // dataA
  }
  zero(8);
  zero(104 * 256);
  appendU32(raw, 0u); appendU32(raw, 0u);
  zero(100 * 4);
  // records-1148 (EventManager): 2 completed events (EVENT_1 and EVENT_2)
  appendU32(raw, 0u);
  appendU32(raw, 2u);
  for (unsigned ei = 0; ei < 2; ++ei) {
    const auto eOff = raw.size();
    zero(0x47c);
    putU32(raw, eOff + 0x00, 1u); // valid
    putU32(raw, eOff + 0x04, ei == 0 ? 8u : 4u);
    putU32(raw, eOff + 0x08, 2u); // completed
  }
  zero(0x19c);
  zero(4 + 8 + 4 + 4);
  appendU32(raw, 0u);
  zero(8);
  return raw;
}

void writeBytes(const std::filesystem::path &path, const std::vector<std::uint8_t> &bytes) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  require(out.good(), "failed to open temp file for writing");
  out.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
  require(out.good(), "failed to write temp bytes");
}

void testNativePreferencesAndOriginalSavImport(const std::filesystem::path &assetsRoot) {
  QTemporaryDir tmp;
  require(tmp.isValid(), "temp dir created for native preferences and .sav import");
  const std::filesystem::path saveDir = tmp.path().toStdString();

  PureNativeCampaignOptions opts;
  opts.assetsRoot = assetsRoot;
  opts.saveDir = saveDir;
  opts.enableAudio = true;
  opts.silentAudio = true;

  PureNativeCampaignWindow window(opts);
  QString err;
  require(window.loadAssets(&err), "campaign window loaded assets");

  // 1. Native Preferences controls: Scaling, Fullscreen, Campaign Difficulty + persistence.
  Q_EMIT window.mainMenuWidget()->actionRequested(MainMenuWidget::Action::Preferences);
  QApplication::processEvents();
  auto *prefsWidget = window.preferencesWidget();
  require(prefsWidget != nullptr && prefsWidget->nativeOptionsVisible(),
          "PreferencesWidget must display pure-native Scaling/Fullscreen/Difficulty controls");
  auto *fullscreenCheck = prefsWidget->findChild<QCheckBox *>(QStringLiteral("preferencesFullscreen"));
  auto *scalingCombo = prefsWidget->findChild<QComboBox *>(QStringLiteral("preferencesScaling"));
  auto *diffCombo = prefsWidget->findChild<QComboBox *>(QStringLiteral("preferencesDifficulty"));
  auto *uiSlider = prefsWidget->findChild<QSlider *>(QStringLiteral("preferencesUiSlider"));
  auto *spellsSlider = prefsWidget->findChild<QSlider *>(QStringLiteral("preferencesSpellsSlider"));
  auto *creaturesSlider = prefsWidget->findChild<QSlider *>(QStringLiteral("preferencesCreaturesSlider"));
  auto *ambientSlider = prefsWidget->findChild<QSlider *>(QStringLiteral("preferencesAmbientSlider"));
  auto *prefsOk = prefsWidget->findChild<QPushButton *>(QStringLiteral("preferencesOk"));
  auto *prefsCancel = prefsWidget->findChild<QPushButton *>(QStringLiteral("preferencesCancel"));
  require(fullscreenCheck && scalingCombo && diffCombo && uiSlider && spellsSlider &&
              creaturesSlider && ambientSlider && prefsOk && prefsCancel,
          "native Preferences controls (including per-channel audio mix sliders) missing");

  // Cancel reverts draft native options including per-channel audio mix sliders.
  scalingCombo->setCurrentIndex(int(PreferencesWidget::Scaling::Smooth));
  fullscreenCheck->setChecked(true);
  diffCombo->setCurrentIndex(3);
  uiSlider->setValue(-1200);
  spellsSlider->setValue(-1500);
  creaturesSlider->setValue(-1800);
  ambientSlider->setValue(-2400);
  prefsCancel->click();
  QApplication::processEvents();
  require(window.options().scaling == GlViewport::Scaling::Sharp &&
              !window.options().fullscreen && window.nativeOptions().difficulty == 0 &&
              window.nativeOptions().uiLevel == 0 && window.nativeOptions().spellsLevel == 0 &&
              window.nativeOptions().creaturesLevel == 0 && window.nativeOptions().ambientLevel == 0,
          "Preferences Cancel must revert Scaling, Fullscreen, Difficulty, and per-channel audio mix");

  // Apply Integer scaling, Fullscreen, Adept (2) difficulty, and per-channel audio mix levels.
  Q_EMIT window.mainMenuWidget()->actionRequested(MainMenuWidget::Action::Preferences);
  QApplication::processEvents();
  scalingCombo->setCurrentIndex(int(PreferencesWidget::Scaling::Integer));
  fullscreenCheck->setChecked(true);
  diffCombo->setCurrentIndex(2);
  uiSlider->setValue(-600);
  spellsSlider->setValue(-1100);
  creaturesSlider->setValue(-1400);
  ambientSlider->setValue(-2200);
  prefsOk->click();
  QApplication::processEvents();
  require(window.options().scaling == GlViewport::Scaling::Integer &&
              window.options().fullscreen && window.isFullScreen() &&
              window.nativeOptions().difficulty == 2 && window.state().defaultDifficulty == 2 &&
              window.nativeOptions().uiLevel == -600 && window.nativeOptions().spellsLevel == -1100 &&
              window.nativeOptions().creaturesLevel == -1400 &&
              window.nativeOptions().ambientLevel == -2200,
          "Preferences OK must apply Scaling, Fullscreen, Difficulty, and per-channel audio mix");
  require(mnm::shell::listPureNativeCampaignSaves(saveDir).empty(),
          "preferences.json must be excluded from campaign save list");

  // Reload in a fresh window and verify native options + per-channel audio mix restored.
  {
    PureNativeCampaignWindow reloaded(opts);
    QString reloadErr;
    require(reloaded.loadAssets(&reloadErr), "reloaded campaign window loaded assets");
    require(reloaded.options().scaling == GlViewport::Scaling::Integer &&
                reloaded.options().fullscreen && reloaded.nativeOptions().difficulty == 2 &&
                reloaded.state().defaultDifficulty == 2 &&
                reloaded.nativeOptions().uiLevel == -600 &&
                reloaded.nativeOptions().spellsLevel == -1100 &&
                reloaded.nativeOptions().creaturesLevel == -1400 &&
                reloaded.nativeOptions().ambientLevel == -2200,
            "fresh PureNativeCampaignWindow must restore Scaling, Fullscreen, Difficulty, and per-channel audio mix");
  }

  // Verify RegionEntry inherits defaultDifficulty and mounted battle inherits & live-updates Scaling.
  require(window.startNewCampaign(&err), "started new campaign");
  require(window.openRegionEntry(QStringLiteral("celtic-region-1"), &err), "opened Region Entry");
  require(window.regionEntryWidget()->region().difficulty == RegionEntryWidget::Difficulty::Adept,
          "Region Entry must inherit defaultDifficulty from Preferences");
  require(window.launchRegionBattle(QStringLiteral("celtic-region-1"), 2, &err),
          "launched campaign battle");
  initializeEmbeddedPureNativeBattleForTests(window.battleWindow());
  require(embeddedPureNativeBattleScaling(window.battleWindow()) == GlViewport::Scaling::Integer,
          "mounted battle must inherit Integer scaling from Preferences");

  // Dismiss opening briefing so the battle is running, then open MiniMenu via the in-battle
  // Menu button -> battle pauses -> change Scaling to Smooth & disable Fullscreen -> live applied
  // -> Cancel MiniMenu -> battle resumes running!
  if (auto *dlgCard =
          window.battleWindow()->findChild<QWidget *>(QStringLiteral("nativeDialogueCard"));
      dlgCard && !dlgCard->isHidden()) {
    if (auto *dlgCont = dlgCard->findChild<QPushButton *>(QStringLiteral("nativeDialogueContinue"))) {
      dlgCont->click();
      QApplication::processEvents();
    }
  }
  resumeEmbeddedPureNativeBattle(window.battleWindow());
  require(isEmbeddedPureNativeBattleRunning(window.battleWindow()),
          "battle should be running before opening in-battle Menu");
  auto *inBattleMenuBtn =
      window.battleWindow()->findChild<QPushButton *>(QStringLiteral("battleMenuButton"));
  require(inBattleMenuBtn != nullptr, "battleMenuButton missing in native preferences test");
  inBattleMenuBtn->click();
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::MiniMenu &&
              !isEmbeddedPureNativeBattleRunning(window.battleWindow()),
          "battle must be paused while MiniMenu is open");
  Q_EMIT window.miniMenuWidget()->actionRequested(MiniMenuWidget::Action::Preferences);
  QApplication::processEvents();
  scalingCombo->setCurrentIndex(int(PreferencesWidget::Scaling::Smooth));
  fullscreenCheck->setChecked(false);
  prefsOk->click();
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::MiniMenu &&
              embeddedPureNativeBattleScaling(window.battleWindow()) == GlViewport::Scaling::Smooth &&
              !window.isFullScreen(),
          "in-battle Preferences must update mounted battle scaling and fullscreen live");
  Q_EMIT window.miniMenuWidget()->actionRequested(MiniMenuWidget::Action::Cancel);
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::Battle &&
              isEmbeddedPureNativeBattleRunning(window.battleWindow()),
          "returning from MiniMenu after changing Preferences must resume running battle");

  // 2. Original .sav / MNMCAMP v6 Importer surfaced in LoadGameWidget.
  window.showMainMenu();
  require(window.openLoadGame(&err), "opened Load Game screen");
  auto *importBtn =
      window.loadGameWidget()->findChild<QPushButton *>(QStringLiteral("loadGameImportSav"));
  require(importBtn != nullptr && window.loadGameWidget()->importOriginalVisible(),
          "LoadGameWidget must surface 'Import Original .sav' button");

  const auto greekCampaignRaw = buildSyntheticGreekSavBytes(false);
  const auto greekCampaignPacked = packNoCdContainer(greekCampaignRaw, 0x12345678u);
  const std::filesystem::path campaignSavPath = saveDir / "greek_hero.sav";
  writeBytes(campaignSavPath, greekCampaignPacked);

  require(window.importOriginalSave(campaignSavPath, false, &err),
          "imported packed original campaign .sav via MNMCAMP v6");
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer,
          "original .sav import must open Realm Viewer");
  require(window.state().wizardName == QStringLiteral("Cornelius") &&
              window.state().activeRealm == 1 && window.state().experiencePoints == 208 &&
              window.state().defaultDifficulty == 2 && window.state().stats[0] == 125 &&
              window.state().stats[1] == 460 && window.state().stats[2] == 22 &&
              window.state().isRealmUnlocked(1) && window.state().completedRegionCount() >= 8 &&
              window.state().talismanLoadout.size() == 5 &&
              window.state().progression.campaignRating().ratingMax == 400 &&
              window.state().progression.campaignRating().ratingEarned == 300 &&
              window.state().isRegionCompleted(QStringLiteral("celtic-region-1")) &&
              window.state().isRegionCompleted(QStringLiteral("greek-region-8")),
          "imported original .sav must map wizard, Greek realm, XP, stats, rating, ScriptState regions, and talismans");

  const std::filesystem::path mnmcPath = saveDir / "greek_hero.mnmc";
  require(std::filesystem::is_regular_file(mnmcPath), "MNMCAMP v6 .mnmc sidecar persisted");
  {
    std::ifstream in(mnmcPath, std::ios::binary);
    std::vector<std::uint8_t> mnmcBytes((std::istreambuf_iterator<char>(in)),
                                        std::istreambuf_iterator<char>());
    const auto decoded = mnm::game::decodeCampaign(mnmcBytes);
    require(decoded.player == "Cornelius" && decoded.realm == "Greek" && decoded.difficulty == 2 &&
                decoded.spellbook.has_value() && decoded.spellbook->equippedTalismans.size() == 5 &&
                decoded.pe32Rating.has_value() && decoded.pe32Rating->ratingMax == 400 &&
                decoded.pe32Rating->ratingEarned == 300,
            "persisted MNMCAMP v7 sidecar must decode cleanly with S7 spellbook and PE32 rating state");
    const auto fromMnmc = mnm::shell::loadPureNativeCampaignFromMnmc(mnmcPath, window.regions(), &err);
    require(fromMnmc.has_value() &&
                fromMnmc->progression.campaignRating().ratingMax == 400 &&
                fromMnmc->progression.campaignRating().ratingEarned == 300,
            "reloading MNMCAMP v7 .mnmc sidecar must restore PE32 campaign rating");
  }

  // Active-battle .sav fails closed by default and opens NativeConfirmModal to strip battle.
  const auto activeBattleRaw = buildSyntheticGreekSavBytes(true);
  const auto activeBattlePacked = packNoCdContainer(activeBattleRaw, 0x87654321u);
  const std::filesystem::path activeBattleSavPath = saveDir / "greek_midbattle.sav";
  writeBytes(activeBattleSavPath, activeBattlePacked);

  window.showMainMenu();
  require(window.openLoadGame(&err), "re-opened Load Game screen");
  require(!window.importOriginalSave(activeBattleSavPath, false, &err),
          "active-battle .sav must be refused fail-closed by default");
  require(window.confirmModalWidget() != nullptr && window.confirmModalWidget()->modalActive(),
          "active-battle .sav must open NativeConfirmModal to confirm stripping active battle");
  Q_EMIT window.confirmModalWidget()->answerRequested(
      0u, window.confirmModalWidget()->modalSequence());
  QApplication::processEvents();
  require(!window.confirmModalWidget()->modalActive() &&
              window.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer &&
              std::filesystem::is_regular_file(saveDir / "greek_midbattle.mnmc"),
          "confirmed strip-active-battle import must succeed and persist MNMCAMP v6 sidecar");

  // Corrupt .sav is rejected cleanly without mutating state.
  const std::filesystem::path corruptPath = saveDir / "corrupt.sav";
  writeBytes(corruptPath, {0x01, 0x02, 0x03, 0x04});
  require(!window.importOriginalSave(corruptPath, false, &err) && !err.isEmpty(),
          "corrupt .sav must be rejected cleanly");

  // Full 0x17 real Chaos.exe mid-battle .sav lossless resume -> MNMMIS01 checkpoint + live Battle!
  const std::filesystem::path realMidBattleSav =
      assetsRoot.parent_path() /
      "forest-post-load-presentation-custody/live-roundtrip/forest-post-load-presentation.sav";
  if (std::filesystem::is_regular_file(realMidBattleSav)) {
    window.showMainMenu();
    require(window.openLoadGame(&err), "re-opened Load Game screen for real mid-battle .sav");
    require(!window.importOriginalSave(realMidBattleSav, false, &err),
            "real mid-battle .sav must pause for Resume Battle confirmation");
    require(window.confirmModalWidget() != nullptr && window.confirmModalWidget()->modalActive(),
            "real mid-battle .sav must open NativeConfirmModal");
    if (auto *resumeBtn =
            window.confirmModalWidget()->findChild<QPushButton *>(QStringLiteral("nativeModalButton0"))) {
      const int textPx = QFontMetrics(resumeBtn->font()).horizontalAdvance(resumeBtn->text());
      require(textPx < resumeBtn->width(),
              "NativeConfirmModal 'Resume Battle' label must fit inside its button without clipping");
    }
    Q_EMIT window.confirmModalWidget()->answerRequested(
        0u, window.confirmModalWidget()->modalSequence());
    QApplication::processEvents();
    require(!window.confirmModalWidget()->modalActive() &&
                window.currentScreen() == PureNativeCampaignWindow::Screen::Battle &&
                window.battleWindow() != nullptr &&
                window.lastSavedCheckpointPath().has_value() &&
                std::filesystem::is_regular_file(*window.lastSavedCheckpointPath()),
            "confirming 'Resume Battle' on real Chaos.exe 0x17 .sav must emit MNMMIS01 checkpoint and launch Battle");
    const auto cpMeta = mnm::game::inspectSaveFile(*window.lastSavedCheckpointPath());
    require(cpMeta.valid && cpMeta.format == mnm::game::SaveFormatKind::missionCheckpoint &&
                cpMeta.actorCount >= 20u,
            "converted real Chaos.exe 0x17 battle checkpoint must validate as MNMMIS01 with living creatures");
    initializeEmbeddedPureNativeBattleForTests(window.battleWindow());
    require(isEmbeddedPureNativeBattleReady(window.battleWindow()),
            "resumed real Chaos.exe 0x17 mid-battle encounter must initialize cleanly");
  }

  // Self-contained full 0x17 Medieval R15 mid-battle .sav resume test: verifies maxMana=325,
  // Adept difficulty=2, world objects, open exit portal, completed EVT events, carried inventory,
  // and live battle stepping end-to-end through PureNativeCampaignWindow.
  {
    const auto medBattleRaw = buildSyntheticMedievalResumableBattleSavBytes();
    const auto medBattlePacked = packNoCdContainer(medBattleRaw, 0x55aa3311u);
    const std::filesystem::path medSavPath = saveDir / "medieval_r15_midbattle.sav";
    writeBytes(medSavPath, medBattlePacked);

    window.showMainMenu();
    require(window.openLoadGame(&err), "re-opened Load Game screen for Medieval mid-battle .sav");
    require(!window.importOriginalSave(medSavPath, false, &err),
            "Medieval mid-battle .sav must pause for Resume Battle confirmation");
    require(window.confirmModalWidget() != nullptr && window.confirmModalWidget()->modalActive(),
            "Medieval mid-battle .sav must open NativeConfirmModal");
    Q_EMIT window.confirmModalWidget()->answerRequested(
        0u, window.confirmModalWidget()->modalSequence());
    QApplication::processEvents();
    require(!window.confirmModalWidget()->modalActive() &&
                window.currentScreen() == PureNativeCampaignWindow::Screen::Battle &&
                window.battleWindow() != nullptr,
            "confirming 'Resume Battle' on Medieval R15 .sav must launch live Battle");
    require(window.state().stats[0] == 325 && window.state().progression.maxMana() == 325,
            "Medieval .sav maxMana=325 must not be truncated to 200 in PureNativeCampaignState");
    initializeEmbeddedPureNativeBattleForTests(window.battleWindow());
    const auto sum = inspectEmbeddedPureNativeBattleForTests(window.battleWindow());
    require(sum.ready && sum.isMission && sum.realmLabel == "Medieval/REGION15" &&
                sum.maxMana == 325u && sum.missionDifficulty == 2 &&
                sum.activeWorldObjects == 2u && sum.openPortals == 1u &&
                sum.completedEvents >= 2u && sum.totalInventoryItems == 2u &&
                sum.scenarioTick == 249u,
            "resumed Medieval R15 live battle must preserve maxMana=325, difficulty=2, worldObjects, portal, completed events, inventory, and tick 249");
    stepEmbeddedPureNativeBattleForTests(window.battleWindow(), 5);
    const auto sumAfter = inspectEmbeddedPureNativeBattleForTests(window.battleWindow());
    require(sumAfter.ready && sumAfter.scenarioTick >= 249u,
            "resumed Medieval R15 live battle must step cleanly without soft-lock");
  }

  // Optional real Chaos.exe active-encounter milestone .sav resume checks (Medieval R15 & Celtic R6).
  // Note: Wine oracle saves boot directly into battle without traversing the realm map, so their
  // campaign envelope keeps default realm/region while the 0x17 SavedWorld carries the live
  // Medieval/Celtic wizard stats (maxMana=325), open portals, world objects, events & inventory.
  const std::filesystem::path milestoneDir = assetsRoot.parent_path() / "milestone-sav";
  for (const auto &[relPath, minMaxMana, minPortals, minInv] :
       std::vector<std::tuple<const char *, unsigned, std::size_t, std::size_t>>{
           {"Medieval_R15/saves/ms_1.sav", 325u, 1u, 1u},
           {"Celtic_R6/saves/ms_1.sav", 50u, 0u, 2u},
       }) {
    const auto realSav = milestoneDir / relPath;
    if (!std::filesystem::is_regular_file(realSav))
      continue;
    window.showMainMenu();
    require(window.openLoadGame(&err), "re-opened Load Game screen for real milestone .sav");
    require(window.importOriginalSaveAndResumeBattle(realSav, &err),
            "importOriginalSaveAndResumeBattle must succeed on real Chaos.exe milestone .sav");
    require(window.currentScreen() == PureNativeCampaignWindow::Screen::Battle &&
                window.battleWindow() != nullptr,
            "real milestone .sav resume must mount live Battle screen");
    initializeEmbeddedPureNativeBattleForTests(window.battleWindow());
    const auto sum = inspectEmbeddedPureNativeBattleForTests(window.battleWindow());
    if (!(sum.ready && sum.isMission && !sum.realmLabel.empty() &&
          sum.maxMana >= minMaxMana && sum.activeWorldObjects > 0u &&
          sum.openPortals >= minPortals && sum.completedEvents > 0u &&
          sum.totalInventoryItems >= minInv)) {
      std::cerr << "Milestone resume mismatch for " << relPath
                << ": ready=" << sum.ready << " isMission=" << sum.isMission
                << " realmLabel=" << sum.realmLabel
                << " maxMana=" << sum.maxMana << " (min " << minMaxMana << ")"
                << " objs=" << sum.activeWorldObjects
                << " portals=" << sum.openPortals << " (min " << minPortals << ")"
                << " completedEvts=" << sum.completedEvents
                << " inv=" << sum.totalInventoryItems << " (min " << minInv << ")\n";
    }
    require(sum.ready && sum.isMission && !sum.realmLabel.empty() &&
                sum.maxMana >= minMaxMana && sum.activeWorldObjects > 0u &&
                sum.openPortals >= minPortals && sum.completedEvents > 0u &&
                sum.totalInventoryItems >= minInv,
            "real Chaos.exe milestone .sav resume must hydrate live PureNativeBattleWindow state");
    stepEmbeddedPureNativeBattleForTests(window.battleWindow(), 5);
    require(inspectEmbeddedPureNativeBattleForTests(window.battleWindow()).ready,
            "real Chaos.exe milestone .sav live battle must step cleanly");
  }
}

void testQuickBattleMultiWizardAndMultiplayerCatalog(const std::filesystem::path &assetsRoot) {
  const auto maps = mnm::shell::catalogQuickBattleMaps(assetsRoot);
  const auto mpMaps =
      mnm::shell::filterQuickBattleMaps(maps, mnm::shell::QuickBattleRealmFilter::Multiplayer);
  require(!mpMaps.isEmpty(),
          "Quick Battle catalog must discover installed Multiplayer.cfg maps");

  QTemporaryDir tmp;
  require(tmp.isValid(), "temp dir created for multi-wizard Quick Battle test");
  const std::filesystem::path saveDir = tmp.path().toStdString();

  PureNativeCampaignOptions opts;
  opts.assetsRoot = assetsRoot;
  opts.saveDir = saveDir;
  opts.enableAudio = false;
  opts.silentAudio = true;

  PureNativeCampaignWindow window(opts);
  QString err;
  require(window.loadAssets(&err), "loaded campaign window for multi-wizard Quick Battle test");
  require(window.openQuickBattleSetup(&err), "opened Quick Battle setup");

  auto *realmCombo = window.findChild<QComboBox *>(QStringLiteral("quickBattleRealm"));
  auto *wizardsSpin = window.findChild<QSpinBox *>(QStringLiteral("quickBattleWizards"));
  auto *teamCombo = window.findChild<QComboBox *>(QStringLiteral("quickBattleTeamMode"));
  require(realmCombo != nullptr && wizardsSpin != nullptr && teamCombo != nullptr,
          "Quick Battle bar missing Realm, Wizards, or Teams controls");

  // Select Multiplayer Maps filter -> 4 wizards -> 2 Teams (2v2).
  realmCombo->setCurrentIndex(int(mnm::shell::QuickBattleRealmFilter::Multiplayer));
  wizardsSpin->setValue(4);
  teamCombo->setCurrentIndex(int(mnm::shell::QuickBattleTeamMode::TwoTeams));
  QApplication::processEvents();

  require(window.quickBattleConfig().realmFilter == mnm::shell::QuickBattleRealmFilter::Multiplayer,
          "Quick Battle realmFilter must switch to Multiplayer");
  require(window.quickBattleConfig().wizardCount == 4u &&
              window.quickBattleConfig().teamMode == mnm::shell::QuickBattleTeamMode::TwoTeams,
          "Quick Battle config must reflect 4 wizards / TwoTeams");
  require(window.quickBattleSetupWidget()->setup().players[2].active &&
              window.quickBattleSetupWidget()->setup().players[3].active,
          "Setting 4 wizards must activate slots 2 and 3 in SinglePlayerBattleWidget");

  // Raise to 6 wizards and verify slot count preserved, then launch 4-wizard 2v2 MP battle.
  wizardsSpin->setValue(6);
  QApplication::processEvents();
  require(window.quickBattleConfig().wizardCount == 6u,
          "Quick Battle config must support 6 wizards (up to 8)");
  wizardsSpin->setValue(4);
  QApplication::processEvents();

  require(window.launchQuickBattle(&err),
          "Failed to launch 4-wizard 2v2 Multiplayer Quick Battle");
  initializeEmbeddedPureNativeBattleForTests(window.battleWindow());
  const auto summary = inspectEmbeddedPureNativeBattleForTests(window.battleWindow());
  require(summary.ready &&
              summary.realmLabel.rfind("Multiplayer/REGION", 0) == 0 &&
              summary.wizardCount == 4u &&
              summary.survivingFactions == 2u &&
              summary.wizardTeams == std::vector<unsigned>({0u, 1u, 0u, 1u}) &&
              summary.wizardNames == std::vector<std::string>(
                                         {"The Initiate", "The Overlord", "The Archmage",
                                          "The Druid"}),
          "Embedded 4-wizard 2v2 Multiplayer Quick Battle summary mismatch");
  QApplication::processEvents();
  auto *focusWizBtn =
      window.battleWindow()->findChild<QPushButton *>(QStringLiteral("hudFocusWizard"));
  auto *enemyHpLbl =
      window.battleWindow()->findChild<QLabel *>(QStringLiteral("hudEnemyWizardHp"));
  auto *falseExcalibur =
      window.battleWindow()->findChild<QLabel *>(QStringLiteral("status_excalibur"));
  require(focusWizBtn && focusWizBtn->text() == QStringLiteral("The Initiate"),
          "Quick Battle HUD focus button must display configured player wizard name");
  require(enemyHpLbl && !enemyHpLbl->isHidden() &&
              enemyHpLbl->toolTip().contains(QStringLiteral("The Overlord")) &&
              enemyHpLbl->toolTip().contains(QStringLiteral("The Archmage")) &&
              enemyHpLbl->toolTip().contains(QStringLiteral("The Druid")),
          "Quick Battle HUD rival readout must display configured rival wizard names");
  require(falseExcalibur == nullptr,
          "Quick Battle wizard must not show false Excalibur status pill at tick 0");
  auto *feedbackLbl = window.battleWindow()->findChild<QLabel *>(QStringLiteral("feedback"));
  auto *summaryLbl = window.battleWindow()->findChild<QLabel *>(QStringLiteral("summary"));
  require(feedbackLbl && feedbackLbl->text().contains(QStringLiteral("Quick Battle")) &&
              feedbackLbl->text().contains(QStringLiteral("The Initiate")) &&
              !feedbackLbl->text().contains(QStringLiteral("Defeat the red wizard")),
          "Quick Battle opening banner must show Quick Battle rival summary instead of legacy 1v1 text");
  require(summaryLbl && summaryLbl->toolTip().contains(QStringLiteral("Rivals 2/2")) &&
              !summaryLbl->toolTip().contains(QStringLiteral("Enemy ")),
          "4-wizard 2v2 Quick Battle top-bar summary must show Rivals 2/2 instead of single Enemy HP");
}

void testCampaignReplayBrowserAndWatchFlow(const std::filesystem::path &assetsRoot) {
  QTemporaryDir tmpDir;
  require(tmpDir.isValid(), "replay browser temporary directory created");
  const std::filesystem::path saveDir(tmpDir.path().toStdString());

  PureNativeCampaignOptions opts;
  opts.assetsRoot = assetsRoot;
  opts.saveDir = saveDir;
  opts.enableAudio = true;
  opts.silentAudio = true;

  PureNativeCampaignWindow window(opts);
  QString err;
  require(window.loadAssets(&err), "replay browser test loaded assets");
  window.show();
  QApplication::processEvents();

  // Launch a quick battle, step a few ticks, and save a real MNMREP01 .mnr into replaysDir().
  require(window.openQuickBattleSetup(&err), "opened Quick Battle setup for replay recording");
  require(window.launchQuickBattle(&err), "launched Quick Battle for replay recording");
  require(window.battleWindow() != nullptr, "embedded Quick Battle window created");
  initializeEmbeddedPureNativeBattleForTests(window.battleWindow());
  QApplication::processEvents();
  require(isEmbeddedPureNativeBattleReady(window.battleWindow()), "embedded battle ready");
  auto *stepBtn = window.battleWindow()->findChild<QPushButton *>(QStringLiteral("Step"));
  require(stepBtn != nullptr, "embedded battle Step button missing");
  for (int i = 0; i < 6; ++i)
    stepBtn->click();
  QApplication::processEvents();

  std::filesystem::create_directories(window.replaysDir());
  const auto savedPath = window.replaysDir() / "quickbattle-demo.mnr";
  require(saveEmbeddedPureNativeBattleReplay(window.battleWindow(), savedPath),
          "saveEmbeddedPureNativeBattleReplay must write valid .mnr file");
  require(std::filesystem::is_regular_file(savedPath), "saved campaign replay file missing");

  // Verify live-battle PAUSED banner and Ctrl+M quick audio mute toast before finishing battle.
  {
    auto *pausedLbl =
        window.battleWindow()->findChild<QLabel *>(QStringLiteral("battlePausedOverlay"));
    auto *toastLbl =
        window.battleWindow()->findChild<QLabel *>(QStringLiteral("battleToastOverlay"));
    require(pausedLbl != nullptr && !pausedLbl->isHidden() &&
                pausedLbl->text().contains(QStringLiteral("PAUSED")),
            "live paused battle must show non-blocking PAUSED viewport banner");
    QKeyEvent ctrlM1(QEvent::KeyPress, Qt::Key_M, Qt::ControlModifier);
    QApplication::sendEvent(window.battleWindow(), &ctrlM1);
    QApplication::processEvents();
    require(toastLbl != nullptr && !toastLbl->isHidden() &&
                toastLbl->text().contains(QStringLiteral("Muted")),
            "Ctrl+M must mute audio and show Audio Muted viewport toast");
    QKeyEvent ctrlM2(QEvent::KeyPress, Qt::Key_M, Qt::ControlModifier);
    QApplication::sendEvent(window.battleWindow(), &ctrlM2);
    QApplication::processEvents();
    require(toastLbl->text().contains(QStringLiteral("Unmuted")),
            "second Ctrl+M must unmute audio and update toast");
  }

  // Finish the Quick Battle and verify Match Stats + one-click Watch Replay on QuickBattleResultWidget!
  window.finishActiveBattle(true, 120u);
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::QuickBattleResult &&
              window.quickBattleResultWidget() != nullptr,
          "finishing Quick Battle must show QuickBattleResult screen");
  {
    auto *statsLbl = window.quickBattleResultWidget()->findChild<QLabel *>(
        QStringLiteral("quickResultMatchStats"));
    auto *qbWatchBtn = window.quickBattleResultWidget()->findChild<QPushButton *>(
        QStringLiteral("quickResultWatchReplay"));
    require(statsLbl != nullptr && !statsLbl->isHidden() &&
                statsLbl->text().contains(QStringLiteral("Duration")) &&
                statsLbl->text().contains(QStringLiteral("Spells")),
            "QuickBattleResult must display match stats breakdown");
    require(qbWatchBtn != nullptr && !qbWatchBtn->isHidden() && qbWatchBtn->isEnabled(),
            "QuickBattleResult must enable one-click Watch Replay when replay was recorded");
    qbWatchBtn->click();
    QApplication::processEvents();
    require(window.currentScreen() == PureNativeCampaignWindow::Screen::Battle &&
                window.battleWindow() != nullptr,
            "clicking Watch Replay on QuickBattleResult must launch embedded Replay Viewer");
  }

  // Navigate back to MainMenu, click Replays, watch the saved replay, seek, and return.
  window.showMainMenu();
  auto *replaysBtn = window.findChild<QPushButton *>(QStringLiteral("campaignReplaysButton"));
  require(replaysBtn != nullptr && !replaysBtn->isHidden(),
          "campaignReplaysButton must be visible on MainMenu");
  replaysBtn->click();
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::Replays,
          "clicking Replays must open Replay Browser screen");
  require(window.savedReplays().size() == 1u && window.replayBrowserListWidget() != nullptr &&
              window.replayBrowserListWidget()->count() == 1,
          "Replay Browser must list the saved .mnr replay");

  auto *watchBtn = window.findChild<QPushButton *>(QStringLiteral("replayBrowserWatchButton"));
  require(watchBtn != nullptr && watchBtn->isEnabled(), "Watch Replay button must be enabled");
  watchBtn->click();
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::Battle &&
              window.battleWindow() != nullptr,
          "Watch Replay must open embedded Replay Viewer");
  initializeEmbeddedPureNativeBattleForTests(window.battleWindow());
  QApplication::processEvents();
  require(isEmbeddedPureNativeBattleReady(window.battleWindow()) &&
              isEmbeddedPureNativeBattleReplayMode(window.battleWindow()),
          "embedded Replay Viewer must initialize in replay mode");
  {
    // Verify Replay Observer controls: perspective switch to enemy AI wizard (slot 1),
    // Reveal-All Fog of War toggle, Follow Camera toggle, seek persistence, and zero desyncs.
    auto *perspCombo =
        window.battleWindow()->findChild<QComboBox *>(QStringLiteral("replayPerspectiveCombo"));
    auto *fowBtn =
        window.battleWindow()->findChild<QPushButton *>(QStringLiteral("replayFowToggle"));
    auto *followBtn =
        window.battleWindow()->findChild<QPushButton *>(QStringLiteral("replayFollowToggle"));
    auto *stepBackBtn =
        window.battleWindow()->findChild<QPushButton *>(QStringLiteral("replayStepBackButton"));
    auto *stepFwdBtn =
        window.battleWindow()->findChild<QPushButton *>(QStringLiteral("replayStepForwardButton"));
    auto *verifyLbl =
        window.battleWindow()->findChild<QLabel *>(QStringLiteral("replayVerifyLabel"));
    require(perspCombo != nullptr && perspCombo->count() >= 3 &&
                fowBtn != nullptr && followBtn != nullptr &&
                stepBackBtn != nullptr && stepFwdBtn != nullptr && verifyLbl != nullptr,
            "Replay Observer controls (perspective, reveal map, follow, -5s/+5s) must exist");
    // Switch to enemy AI wizard (data == 1) and verify zero desync on seek!
    const int aiIdx = perspCombo->findData(1);
    require(aiIdx >= 0, "Replay perspective combo must include enemy wizard slot 1");
    perspCombo->setCurrentIndex(aiIdx);
    QMetaObject::invokeMethod(perspCombo, "activated", Q_ARG(int, aiIdx));
    QApplication::processEvents();
    fowBtn->click();
    QApplication::processEvents();
    require(fowBtn->isChecked(), "Reveal Map toggle must check cleanly");
    followBtn->click();
    QApplication::processEvents();
    require(followBtn->isChecked(), "Follow Camera toggle must check cleanly");
    require(seekEmbeddedPureNativeBattleReplay(window.battleWindow(), 4u),
            "embedded Replay Viewer must seek to tick 4 under AI observer perspective");
    QApplication::processEvents();
    require(perspCombo->currentData().toInt() == 1 && fowBtn->isChecked() && followBtn->isChecked(),
            "Replay Observer settings must persist across keyframe seek");
    require(!verifyLbl->text().contains(QStringLiteral("Desync")),
            "Observing AI wizard with Reveal Map must never cause replay hash desync");

    // Verify F1 Hotkeys & Controls overlay opens in Replay Observer Mode and closes via Escape.
    auto *controlsOverlay =
        window.battleWindow()->findChild<QWidget *>(QStringLiteral("battleControlsOverlay"));
    auto *controlsSubtitle =
        window.battleWindow()->findChild<QLabel *>(QStringLiteral("battleControlsModeSubtitle"));
    require(controlsOverlay != nullptr && controlsSubtitle != nullptr &&
                controlsOverlay->isHidden(),
            "F1 controls overlay must exist and start hidden");
    QKeyEvent f1Press(QEvent::KeyPress, Qt::Key_F1, Qt::NoModifier);
    QApplication::sendEvent(window.battleWindow(), &f1Press);
    QApplication::processEvents();
    require(!controlsOverlay->isHidden() &&
                controlsSubtitle->text().contains(QStringLiteral("Replay Observer Mode")),
            "F1 must open Controls & Hotkeys overlay with Replay Observer Mode subtitle");
    QKeyEvent escPress(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(window.battleWindow(), &escPress);
    QApplication::processEvents();
    require(controlsOverlay->isHidden() &&
                window.currentScreen() == PureNativeCampaignWindow::Screen::Battle,
            "Escape must close F1 controls overlay without leaving battle/replay");

    // Verify F4 opens the authentic in-battle Grimoire overlay with live dynamic stats and closes via F4.
    QKeyEvent f4Open(QEvent::KeyPress, Qt::Key_F4, Qt::NoModifier);
    QApplication::sendEvent(window.battleWindow(), &f4Open);
    QApplication::processEvents();
    auto *grimOverlay =
        window.battleWindow()->findChild<GrimoireWidget *>(QStringLiteral("battleGrimoireOverlay"));
    require(grimOverlay != nullptr && !grimOverlay->isHidden() &&
                !grimOverlay->dynamicStatValues().isEmpty(),
            "F4 must open in-battle Grimoire overlay with live dynamic stat values");
    QKeyEvent f4Close(QEvent::KeyPress, Qt::Key_F4, Qt::NoModifier);
    QApplication::sendEvent(window.battleWindow(), &f4Close);
    QApplication::processEvents();
    require(grimOverlay->isHidden() &&
                window.currentScreen() == PureNativeCampaignWindow::Screen::Battle,
            "Pressing F4 again must close in-battle Grimoire overlay without leaving battle/replay");
  }

  auto *retBtn = window.battleWindow()->findChild<QPushButton *>(QStringLiteral("returnToRealm"));
  require(retBtn != nullptr && retBtn->text() == QStringLiteral("Return to Replays"),
          "embedded Replay Viewer exit button must say Return to Replays");
  retBtn->click();
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::Replays,
          "Return to Replays must navigate back to Replay Browser");

  auto *backBtn = window.findChild<QPushButton *>(QStringLiteral("replayBrowserBackButton"));
  require(backBtn != nullptr, "replayBrowserBackButton missing");
  backBtn->click();
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::MainMenu,
          "Back from Replay Browser must return to MainMenu");
}

void testMissionLootAndPortalCarryover(const std::filesystem::path &assetsRoot) {
  QTemporaryDir tmp;
  require(tmp.isValid(), "temp dir created for mission loot carryover test");
  const std::filesystem::path saveDir = tmp.path().toStdString();

  PureNativeCampaignOptions opts;
  opts.assetsRoot = assetsRoot;
  opts.saveDir = saveDir;
  opts.enableAudio = false;
  opts.silentAudio = true;

  PureNativeCampaignWindow window(opts);
  QString err;
  require(window.loadAssets(&err), "loaded campaign window for mission loot carryover test");
  require(window.startNewCampaign(&err), "started new campaign");
  require(window.launchRegionBattle(QStringLiteral("celtic-region-1"), 1, &err),
          "launched celtic-region-1 mission battle");
  initializeEmbeddedPureNativeBattleForTests(window.battleWindow());

  const auto initialCarryover = inspectEmbeddedPureNativeBattleCarryover(window.battleWindow());
  require(initialCarryover.isMission && !initialCarryover.exitedViaPortal,
          "embedded Celtic Region 1 battle must report active mission carryover");

  // Simulate completing the mission via open portal with scripted XP and collected ingredients.
  mnm::shell::CampaignMissionLoot loot;
  loot.exitedViaPortal = true;
  loot.scriptedExperience = 75u;
  loot.awardedIngredients = {6u, 11u};
  loot.gainedItems = {25};
  const int xpBefore = window.state().experiencePoints;
  window.finishActiveBattle(true, 180u, loot);
  QApplication::processEvents();

  require(window.currentScreen() == PureNativeCampaignWindow::Screen::BattleResult,
          "expected BattleResult screen after mission portal exit");
  const int expectedAward = 40 + 20 + 30 + 75; // base + difficulty(1) + firstClear + scripted
  require(window.state().experiencePoints == xpBefore + expectedAward,
          "scripted mission XP must be added to campaign wizard XP");

  const auto &owned = window.state().progression.spellbook().ownedIngredients;
  require(std::find(owned.begin(), owned.end(), 6u) != owned.end() &&
              std::find(owned.begin(), owned.end(), 11u) != owned.end(),
          "mission awarded ingredients (6, 11) must persist in CampaignProgression");

  const auto loadout = window.state().resolveBattleLoadout();
  require(std::find(loadout.grantIngredients.begin(), loadout.grantIngredients.end(), 6u) !=
                  loadout.grantIngredients.end() &&
              std::find(loadout.grantIngredients.begin(), loadout.grantIngredients.end(), 11u) !=
                  loadout.grantIngredients.end(),
          "persisted mission ingredients must carry into subsequent battle loadouts");

  bool sawPortalExit = false;
  bool sawQuestBonus = false;
  bool sawQuestPoints = false;
  for (auto *lbl : window.battleResultWidget()->findChildren<QLabel *>()) {
    const QString text = lbl->text();
    if (text.contains(QStringLiteral("exited through the portal")))
      sawPortalExit = true;
    if (text == QStringLiteral("Mission quest bonus"))
      sawQuestBonus = true;
    if (text == QStringLiteral("75"))
      sawQuestPoints = true;
  }
  require(sawPortalExit, "BattleResultWidget summary must note portal exit");
  require(sawQuestBonus && sawQuestPoints,
          "BattleResultWidget must display Mission quest bonus row (75)");
  {
    auto *resultWidget = window.battleResultWidget();
    auto *totalsLbl = resultWidget->findChild<QLabel *>(QStringLiteral("battleResultText18"));
    auto *maxLbl = resultWidget->findChild<QLabel *>(QStringLiteral("battleResultText19"));
    auto *summaryLbl = resultWidget->findChild<QLabel *>(QStringLiteral("battleResultText20"));
    require(totalsLbl && !totalsLbl->isHidden() && maxLbl && !maxLbl->isHidden(),
            "Campaign victory must display Total Experience Points Gained pill readout");
    for (auto *lbl : resultWidget->findChildren<QLabel *>()) {
      if (lbl->isHidden() || lbl->text().isEmpty())
        continue;
      const QFontMetrics fm(lbl->font());
      if (lbl->wordWrap()) {
        const QRect br = fm.boundingRect(QRect(0, 0, lbl->width(), 10000),
                                         int(lbl->alignment()) | Qt::TextWordWrap, lbl->text());
        require(br.width() <= lbl->width() && br.height() <= lbl->height(),
                "Campaign victory wrapped text must fit within its label geometry");
      } else {
        require(fm.horizontalAdvance(lbl->text()) <= lbl->width(),
                "Campaign victory single-line text must fit within its label width");
      }
    }
    if (summaryLbl && !summaryLbl->isHidden()) {
      for (int idx = 3; idx <= 16; ++idx) {
        auto *rowLbl =
            resultWidget->findChild<QLabel *>(QStringLiteral("battleResultText%1").arg(idx));
        if (rowLbl && !rowLbl->isHidden()) {
          require(!rowLbl->geometry().intersects(summaryLbl->geometry()),
                  "Campaign victory reward rows must not overlap summary label");
        }
      }
    }
  }

  // Verify mission-looted Phosphorus (6) & Bloodstone (11) immediately appear in Spellbox
  // with authentic mitems.spr art and slot cleanly into talismans (plus 0-XP PE32 discovery).
  {
    window.setSpellDiscoveryMode(mnm::game::SpellDiscoveryMode::pe32FreePortmanteau);
    require(window.openSpellbox(&err), "opened Spellbox after mission loot");
    const auto postLootInv = window.spellboxWidget()->inventory();
    require(postLootInv.items.size() == 5,
            "Spellbox must expose all 5 owned ingredients (1, 3, 4, 6, 11) after mission loot");
    require(window.spellboxWidget()->assignItem(QStringLiteral("ingredient-bloodstone"),
                                                QStringLiteral("talisman-0-0"), &err),
            "mission-looted Bloodstone (11) must be assignable to Law talisman");
    require(window.spellboxWidget()->assignItem(QStringLiteral("ingredient-phosphorus"),
                                                QStringLiteral("talisman-1-0"), &err),
            "mission-looted Phosphorus (6) must be assignable to Neutral talisman");
    Q_EMIT window.spellboxWidget()->loadoutAccepted(window.spellboxWidget()->draftRequest());
    const auto postSlotLoadout = window.state().resolveBattleLoadout();
    require(postSlotLoadout.talismanAssignments[0] == 11 &&
                postSlotLoadout.talismanAssignments[21] == 6 &&
                std::find(postSlotLoadout.summonRoster.begin(), postSlotLoadout.summonRoster.end(),
                          4u) != postSlotLoadout.summonRoster.end() &&
                std::find(postSlotLoadout.extraSpells.begin(), postSlotLoadout.extraSpells.end(),
                          82u) != postSlotLoadout.extraSpells.end(),
            "slotted mission-looted Bloodstone (Griffin=4) & Phosphorus (Haste=82) must flow into battle loadout");
    const auto &unlocked = window.state().progression.spellbook().unlockedSpells;
    require(std::find(unlocked.begin(), unlocked.end(), 4u) != unlocked.end() &&
                std::find(unlocked.begin(), unlocked.end(), 82u) != unlocked.end(),
            "PE32 Portmanteau mode must discover slotted recipe spells (4, 82) at 0 XP");
    window.setSpellDiscoveryMode(mnm::game::SpellDiscoveryMode::nativeXpResearch);
  }

  // Verify MNMCAMP v6 cold save/reload preserves collected mission ingredients and XP.
  QString savedId;
  require(mnm::shell::savePureNativeCampaign(saveDir, QStringLiteral("portal-loot"),
                                             window.state(), &savedId, &err),
          "saving campaign with mission loot failed");
  const auto reloaded = mnm::shell::loadPureNativeCampaign(saveDir, savedId, &err);
  require(reloaded.has_value(), "reloading campaign with mission loot failed");
  const auto &reloadedOwned = reloaded->progression.spellbook().ownedIngredients;
  require(reloaded->experiencePoints == xpBefore + expectedAward &&
              std::find(reloadedOwned.begin(), reloadedOwned.end(), 6u) != reloadedOwned.end() &&
              std::find(reloadedOwned.begin(), reloadedOwned.end(), 11u) != reloadedOwned.end(),
          "reloaded MNMCAMP v6 campaign must retain mission XP and collected ingredients");
}

void testUnifiedSaveLibraryAutosavesAndCheckpoints(const std::filesystem::path &assetsRoot) {
  QTemporaryDir tmp;
  require(tmp.isValid(), "temp dir created for unified save library test");
  const std::filesystem::path saveDir = tmp.path().toStdString();

  PureNativeCampaignOptions opts;
  opts.assetsRoot = assetsRoot;
  opts.saveDir = saveDir;
  opts.enableAudio = false;
  opts.silentAudio = true;

  PureNativeCampaignWindow window(opts);
  QString err;
  require(window.loadAssets(&err), "loaded campaign window for unified save library test");
  require(window.startNewCampaign(&err), "started new campaign");

  // 1. Launching a campaign mission writes rolling autosave-1 (JSON + MNMCAMP v6 sidecar)
  //    in saveDir/autosaves without polluting manual saves.
  require(window.launchRegionBattle(QStringLiteral("celtic-region-1"), 1, &err),
          "launched celtic-region-1 for autosave + quick-save test");
  require(mnm::shell::listPureNativeCampaignSaves(saveDir).empty(),
          "mission-entry autosave must stay isolated from manual campaign save list");
  require(std::filesystem::is_regular_file(window.autosavesDir() / "autosave-1.json") &&
              std::filesystem::is_regular_file(window.autosavesDir() / "autosave-1.mnmc"),
          "mission-entry autosave must create autosave-1.json and autosave-1.mnmc");
  const auto autoMeta = mnm::game::inspectSaveFile(window.autosavesDir() / "autosave-1.mnmc");
  require(autoMeta.valid && autoMeta.format == mnm::game::SaveFormatKind::campaignState,
          "autosave-1.mnmc must validate as MNMCAMP campaignState via SaveLibrary");

  // 2. Quick-saving an embedded mission writes a validated MNMMIS01 checkpoint in checkpointsDir().
  initializeEmbeddedPureNativeBattleForTests(window.battleWindow());
  require(quickSaveEmbeddedPureNativeBattle(window.battleWindow(), &err),
          "quickSaveEmbeddedPureNativeBattle failed");
  require(window.lastSavedCheckpointPath().has_value() &&
              std::filesystem::is_regular_file(*window.lastSavedCheckpointPath()),
          "onCheckpointSaved must record saved mission checkpoint path");
  const auto ckPath = *window.lastSavedCheckpointPath();
  const auto ckMeta = mnm::game::inspectSaveFile(ckPath);
  require(ckMeta.valid && ckMeta.format == mnm::game::SaveFormatKind::missionCheckpoint,
          "embedded quick-save must validate as MNMMIS01 missionCheckpoint");

  // 3. Finishing the battle rotates autosave-1 -> autosave-2 and writes updated autosave-1.
  window.finishActiveBattle(true, 100u);
  QApplication::processEvents();
  require(std::filesystem::is_regular_file(window.autosavesDir() / "autosave-2.json") &&
              std::filesystem::is_regular_file(window.autosavesDir() / "autosave-1.json"),
          "battle completion must rotate rolling campaign autosaves");

  // 4. Manual campaign save writes both JSON and validated MNMCAMP v6 sidecar.
  QString savedId;
  require(mnm::shell::savePureNativeCampaign(saveDir, QStringLiteral("hero-run"), window.state(),
                                             &savedId, &err),
          "manual campaign save failed");
  require(std::filesystem::is_regular_file(saveDir / "hero-run.mnmc"),
          "manual campaign save must write companion MNMCAMP v6 .mnmc sidecar");

  // 5. Drop a corrupt checkpoint and a symlink to verify SaveLibrary quarantine/safety reporting.
  {
    std::ofstream bad(window.checkpointsDir() / "corrupt-save.mnw",
                      std::ios::binary | std::ios::trunc);
    bad << "CORRUPT_GARBAGE_PAYLOAD";
  }
  std::error_code symEc;
  std::filesystem::create_symlink(saveDir / "hero-run.json", saveDir / "symlink-escape.json", symEc);

  // 5b. Drop a real packed/encrypted No-CD 1998 .sav into saveDir to verify LegacySaves
  //     discovery, UI "Import .sav" button semantics, and one-click import from SaveLibrary.
  const auto legacySavRaw = buildSyntheticGreekSavBytes(false);
  const auto legacySavPacked = packNoCdContainer(legacySavRaw, 0x2468ace1u);
  const std::filesystem::path legacySavPath = saveDir / "library_greek.sav";
  writeBytes(legacySavPath, legacySavPacked);

  // 6. Open Unified Save Library screen and verify counts, filtering, rename, export, resume, delete.
  require(window.openSaveLibrary(&err), "openSaveLibrary failed");
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::SaveLibrary,
          "expected SaveLibrary screen");
  const auto &rep = window.saveLibraryReport();
  require(rep.validCount >= 5u, "expected >=5 valid entries (1 campaign + 2 autosaves + 1 checkpoint + 1 packed .sav)");
  require(rep.invalidCount == 1u, "expected exactly 1 invalid/corrupt entry (corrupt-save.mnw)");
  if (!symEc)
    require(rep.skippedSymlinks >= 1u, "SaveLibrary must skip symlinked files and report count");

  auto *filterCombo = window.findChild<QComboBox *>(QStringLiteral("saveLibraryFilterCombo"));
  auto *listWidget = window.saveLibraryListWidget();
  auto *importSavBtn = window.findChild<QPushButton *>(QStringLiteral("saveLibraryImportSavButton"));
  auto *openBtn = window.findChild<QPushButton *>(QStringLiteral("saveLibraryOpenButton"));
  require(filterCombo != nullptr && listWidget != nullptr && importSavBtn != nullptr && openBtn != nullptr,
          "SaveLibrary widgets (including Import .sav...) missing");
  filterCombo->setCurrentIndex(int(mnm::shell::SaveLibraryCategory::LegacySaves));
  QApplication::processEvents();
  require(listWidget->count() >= 1, "LegacySaves filter must surface packed No-CD 1998 .sav");
  std::optional<int> legacyRow;
  for (int row = 0; row < listWidget->count(); ++row) {
    if (listWidget->item(row)->text().contains(QStringLiteral("library_greek.sav"))) {
      legacyRow = row;
      break;
    }
  }
  require(legacyRow.has_value(), "LegacySaves list must include library_greek.sav");
  listWidget->setCurrentRow(*legacyRow);
  QApplication::processEvents();
  require(openBtn->text() == QStringLiteral("Import .sav") &&
              listWidget->item(*legacyRow)->text().contains(QStringLiteral("packed-sav")) &&
              listWidget->item(*legacyRow)->text().contains(QStringLiteral("Greek")),
          "selecting packed .sav in SaveLibrary must show Greek/packed-sav summary and 'Import .sav' action");

  filterCombo->setCurrentIndex(int(mnm::shell::SaveLibraryCategory::Invalid));
  QApplication::processEvents();
  require(listWidget->count() == 1, "Invalid filter must show only the 1 corrupt entry");
  filterCombo->setCurrentIndex(int(mnm::shell::SaveLibraryCategory::All));
  QApplication::processEvents();

  // Rename manual campaign hero-run -> hero-renamed via SaveLibrary API.
  std::optional<std::size_t> heroIdx;
  std::optional<std::size_t> corruptIdx;
  for (std::size_t i = 0; i < window.saveLibraryReport().items.size(); ++i) {
    const auto &it = window.saveLibraryReport().items[i];
    if (it.category == mnm::shell::SaveLibraryCategory::Campaigns &&
        it.campaignSaveId == QStringLiteral("hero-run"))
      heroIdx = i;
    if (!it.valid && it.filename == "corrupt-save.mnw")
      corruptIdx = i;
  }
  require(heroIdx.has_value() && corruptIdx.has_value(),
          "SaveLibrary report must index hero-run and corrupt-save.mnw");

  require(window.renameSaveLibraryItem(*heroIdx, QStringLiteral("hero-renamed"), &err),
          "renameSaveLibraryItem failed");
  require(std::filesystem::is_regular_file(saveDir / "hero-renamed.json") &&
              std::filesystem::is_regular_file(saveDir / "hero-renamed.mnmc") &&
              !std::filesystem::exists(saveDir / "hero-run.json"),
          "renaming campaign save must atomically rename both .json and .mnmc");

  // Export renamed campaign as standalone .mnmc and verify loadPureNativeCampaignFromMnmc decodes it.
  std::optional<std::size_t> renamedIdx;
  corruptIdx.reset();
  for (std::size_t i = 0; i < window.saveLibraryReport().items.size(); ++i) {
    const auto &it = window.saveLibraryReport().items[i];
    if (it.category == mnm::shell::SaveLibraryCategory::Campaigns &&
        it.campaignSaveId == QStringLiteral("hero-renamed"))
      renamedIdx = i;
    if (!it.valid && it.filename == "corrupt-save.mnw")
      corruptIdx = i;
  }
  require(renamedIdx.has_value() && corruptIdx.has_value(),
          "SaveLibrary must list hero-renamed after rename");

  const std::filesystem::path exportedMnmc = saveDir / "exported-hero.mnmc";
  require(window.exportSaveLibraryItem(*renamedIdx, exportedMnmc, true, &err),
          "exportSaveLibraryItem(.mnmc) failed");
  const auto exportedLoaded =
      mnm::shell::loadPureNativeCampaignFromMnmc(exportedMnmc, window.regions(), &err);
  require(exportedLoaded.has_value() && exportedLoaded->completedRegionCount() >= 1u,
          "exported standalone .mnmc must decode back into PureNativeCampaignState");

  // Delete corrupt file cleanly through SaveLibrary.
  require(window.deleteSaveLibraryItem(*corruptIdx, &err),
          "deleteSaveLibraryItem on corrupt file failed");
  require(window.saveLibraryReport().invalidCount == 0u &&
              !std::filesystem::exists(window.checkpointsDir() / "corrupt-save.mnw"),
          "deleting corrupt entry must clear invalidCount to 0");

  // One-click import of packed .sav from SaveLibrary into native MNMCAMP v6 campaign.
  filterCombo->setCurrentIndex(int(mnm::shell::SaveLibraryCategory::LegacySaves));
  QApplication::processEvents();
  std::optional<int> importRow;
  for (int row = 0; row < listWidget->count(); ++row) {
    if (listWidget->item(row)->text().contains(QStringLiteral("library_greek.sav"))) {
      importRow = row;
      break;
    }
  }
  require(importRow.has_value(), "library_greek.sav still present in SaveLibrary");
  listWidget->setCurrentRow(*importRow);
  QApplication::processEvents();
  openBtn->click();
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer &&
              window.state().activeRealm == 1 &&
              window.state().progression.campaignRating().ratingMax == 400 &&
              window.state().progression.campaignRating().ratingEarned == 300 &&
              window.state().isRegionCompleted(QStringLiteral("greek-region-8")) &&
              std::filesystem::is_regular_file(saveDir / "library_greek.mnmc"),
          "one-click 'Import .sav' from SaveLibrary must convert packed .sav and open RealmViewer");

  // Resume saved mission checkpoint directly from SaveLibrary into live embedded battle.
  require(window.resumeCheckpoint(ckPath, &err), "resumeCheckpoint from SaveLibrary failed");
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::Battle &&
              window.battleWindow() != nullptr,
          "resumeCheckpoint must mount Battle screen");
  initializeEmbeddedPureNativeBattleForTests(window.battleWindow());
  require(isEmbeddedPureNativeBattleReady(window.battleWindow()),
          "resumed mission checkpoint battle must initialize cleanly");
}

void testPe32ProgressionCharacterUpgradesRatingAndPortmanteau(
    const std::filesystem::path &assetsRoot) {
  // 1. Verify installed CFG/Encrypted/chaos.cfg loads exact PE32 [MANA_SYSTEM] & [WIZARD_LEVEL].
  const auto manaRules = mnm::shell::loadPe32ManaSystemRulesFromAssets(assetsRoot);
  require(manaRules.manaGeneration == 20 && manaRules.lordBooster == 50 &&
              manaRules.kingBooster == 100 &&
              manaRules.spUpgradeLevels == std::array<std::int32_t, 5>{4, 8, 14, 20, 28},
          "installed chaos.cfg PE32 mana/level rules mismatch");

  QTemporaryDir tmp;
  require(tmp.isValid(), "temp dir created for PE32 campaign UI progression test");
  const std::filesystem::path saveDir = tmp.path().toStdString();

  PureNativeCampaignOptions opts;
  opts.assetsRoot = assetsRoot;
  opts.saveDir = saveDir;
  opts.enableAudio = false;
  opts.silentAudio = true;

  PureNativeCampaignWindow window(opts);
  QString err;
  require(window.loadAssets(&err), "loaded campaign window for PE32 progression test");
  require(window.startNewCampaign(&err), "started new campaign");
  require(window.state().wizardLevel() == 1u &&
              window.state().wizardRating() == QStringLiteral("Rating: Initiate (0%)"),
          "new campaign must start at Level 1 and Rating: Initiate (0%)");

  // 2. Win Celtic Region 1 at Apprentice (difficulty=1) without scripted XP events:
  //    CelticScript1.CFG has 50 max scripted XP -> earned=90, max=130+50=180 ->
  //    ratingMax=720, ratingEarned=180, quarter=180 -> tier 0 (Initiate), pct=18000/180=100%.
  require(window.launchRegionBattle(QStringLiteral("celtic-region-1"), 1, &err),
          "launched celtic-region-1 battle");
  window.finishActiveBattle(true, 150u);
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::BattleResult,
          "expected BattleResult after victory");
  require(window.state().progression.campaignRating().ratingMax == 720 &&
              window.state().progression.campaignRating().ratingEarned == 180 &&
              window.state().wizardRating() == QStringLiteral("Rating: Initiate (100%)"),
          "PE32 campaign rating mismatch after Apprentice first-clear victory with real script max XP");

  Q_EMIT window.battleResultWidget()->continueRequested();
  QApplication::processEvents();

  // 3. Open CharacterScreenWidget and verify exact Chaos.exe 0x004b5d10 upgrade cost curves.
  require(window.openCharacterScreen(&err), "openCharacterScreen failed");
  const auto ch = window.characterScreenWidget()->character();
  require(ch.rating == QStringLiteral("Rating: Initiate (100%)"),
          "CharacterScreenWidget must display exact PE32 campaign rating");
  require(ch.stats[0].value == 50 && ch.stats[0].upgradeCosts.size() == 30 &&
              ch.stats[0].upgradeCosts[0] == 11 && ch.stats[0].upgradeCosts[1] == 13,
          "Mana PE32 upgrade costs mismatch (expected 11, 13, ... for 50->200)");
  require(ch.stats[1].value == 200 && ch.stats[1].upgradeCosts.size() == 30 &&
              ch.stats[1].upgradeCosts[0] == 11,
          "Health PE32 upgrade costs mismatch (expected 11 for 200->220)");
  require(ch.stats[2].value == 15 && ch.stats[2].upgradeCosts.size() == 25 &&
              ch.stats[2].upgradeCosts[0] == 18,
          "Control Limit PE32 upgrade costs mismatch (expected 18 for 15->16)");
  require(ch.stats[3].value == 1 && ch.stats[3].upgradeCosts.size() == 6 &&
              ch.stats[3].upgradeCosts[0] == 64 && ch.stats[3].upgradeCosts[1] == 100,
          "Talisman PE32 upgrade costs mismatch (expected 64, 100, ... for 1->7)");

  // Click + on Mana (50->55, costs 11 XP) and click OK -> verify exact XP deduction
  // AND that Pe32CampaignRating survives syncProgressionFromUiState()!
  auto *manaPlus = window.characterScreenWidget()->findChild<QPushButton *>(
      QStringLiteral("characterAdjustment0"));
  auto *okBtn =
      window.characterScreenWidget()->findChild<QPushButton *>(QStringLiteral("characterOk"));
  require(manaPlus != nullptr && okBtn != nullptr, "Character screen Mana+/OK buttons missing");
  const int xpBeforeUpgrade = window.state().experiencePoints;
  manaPlus->click();
  okBtn->click();
  QApplication::processEvents();
  require(window.state().stats[0] == 55 && window.state().experiencePoints == xpBeforeUpgrade - 11,
          "Character screen Mana+ must deduct exact PE32 cost (11 XP)");
  require(window.state().progression.campaignRating().ratingMax == 720 &&
              window.state().progression.campaignRating().ratingEarned == 180 &&
              window.state().wizardRating() == QStringLiteral("Rating: Initiate (100%)"),
          "Character screen stat upgrade must preserve PE32 campaign rating");

  // 4. Verify PE32 Free Portmanteau mode (0 XP discovery) in SpellResearchWidget + cold JSON save.
  window.setSpellDiscoveryMode(mnm::game::SpellDiscoveryMode::pe32FreePortmanteau);
  require(window.openSpellResearch(&err), "openSpellResearch in PE32 Portmanteau mode failed");
  const auto resCatalog = window.spellResearchWidget()->catalog();
  QString freeSpellId;
  for (const auto &sp : resCatalog.spells) {
    if (sp.available && !sp.learned) {
      freeSpellId = sp.id;
      require(sp.description.contains(QStringLiteral("0 XP (PE32 Portmanteau discovery)")),
              "PE32 Portmanteau spell description must report 0 XP discovery");
      break;
    }
  }
  require(!freeSpellId.isEmpty(), "expected at least one researchable spell in Portmanteau mode");
  const int xpBeforeResearch = window.state().experiencePoints;
  Q_EMIT window.spellResearchWidget()->researchRequested({window.state().wizardName, freeSpellId});
  QApplication::processEvents();
  require(window.state().experiencePoints == xpBeforeResearch,
          "PE32 Free Portmanteau research must spend 0 XP");

  // 5. Cold JSON save/load preserves PE32 rating and spellDiscoveryMode.
  QString savedId;
  require(mnm::shell::savePureNativeCampaign(saveDir, QStringLiteral("pe32-prog"),
                                             window.state(), &savedId, &err),
          "saving campaign with PE32 rating failed");
  const auto reloaded = mnm::shell::loadPureNativeCampaign(saveDir, savedId, &err);
  require(reloaded.has_value() &&
              reloaded->progression.campaignRating().ratingMax == 720 &&
              reloaded->progression.campaignRating().ratingEarned == 180 &&
              reloaded->wizardRating() == QStringLiteral("Rating: Initiate (100%)") &&
              reloaded->spellDiscoveryMode == mnm::game::SpellDiscoveryMode::pe32FreePortmanteau,
          "cold campaign JSON reload must preserve PE32 rating and spellDiscoveryMode");

  // 6. Verify Wizard Level progression across 4 conquered regions (Level 1 -> Level 2).
  auto levelState = *reloaded;
  levelState.pe32ManaRules = manaRules;
  require(levelState.wizardLevel() == 1u, "1 conquered region must be Level 1");
  for (int reg = 2; reg <= 4; ++reg) {
    levelState.recordBattleOutcome(QStringLiteral("celtic-region-%1").arg(reg),
                                   QStringLiteral("Celtic %1").arg(reg), 0, reg, 3, true, 100u,
                                   {8, 12, 16});
  }
  require(levelState.completedRegionCount() == 4u && levelState.wizardLevel() == 2u,
          "4 conquered regions must advance PE32 Wizard Level to 2 (SPUpgradeLevel[0]=4)");
}

void testUiConfigBundleQuickBattleDefaultsAndDefeatText(const std::filesystem::path &assetsRoot) {
  const auto tempRoot = std::filesystem::temp_directory_path() /
                        ("mnm-pure-campaign-uicfg-" +
                         std::to_string(QCoreApplication::applicationPid()));
  std::error_code ec;
  std::filesystem::remove_all(tempRoot, ec);
  std::filesystem::create_directories(tempRoot, ec);
  struct Guard {
    std::filesystem::path p;
    ~Guard() {
      std::error_code e;
      std::filesystem::remove_all(p, e);
    }
  } guard{tempRoot};

  PureNativeCampaignOptions opts;
  opts.assetsRoot = assetsRoot;
  opts.saveDir = tempRoot / "saves";
  opts.enableAudio = false;
  opts.silentAudio = true;
  opts.enableCutscenes = false;

  PureNativeCampaignWindow window(opts);
  QString err;
  require(window.loadAssets(&err), "PureNativeCampaignWindow::loadAssets failed");
  require(window.uiConfig() != nullptr, "PureNativeCampaignWindow must load UiConfigBundle");

  // Verify Quick Battle defaults flow from installed CFG/QuickBattleSetup.cfg [DEFAULTS-SINGLE].
  const auto &qb = window.quickBattleConfig();
  require(qb.startingMana == 120u && qb.controlLimit == 20u && qb.magicItems == 15u &&
              qb.talismans == std::array<unsigned, 3>{3u, 3u, 3u},
          "QuickBattle config must apply CFG/QuickBattleSetup.cfg [DEFAULTS-SINGLE]");
  const auto &vals = qb.widgetSetup.values;
  require(vals[int(SinglePlayerBattleWidget::Rule::Mana)] == 120 &&
              vals[int(SinglePlayerBattleWidget::Rule::Health)] == 400 &&
              vals[int(SinglePlayerBattleWidget::Rule::MagicItems)] == 15 &&
              vals[int(SinglePlayerBattleWidget::Rule::SelectionTime)] == 200 &&
              vals[int(SinglePlayerBattleWidget::Rule::GameTime)] == 45 &&
              vals[int(SinglePlayerBattleWidget::Rule::Lives)] == 1 &&
              vals[int(SinglePlayerBattleWidget::Rule::PlacesOfPower)] == 4 &&
              vals[int(SinglePlayerBattleWidget::Rule::ManaSprites)] == 5 &&
              vals[int(SinglePlayerBattleWidget::Rule::Artefacts)] == 5 &&
              vals[int(SinglePlayerBattleWidget::Rule::ControlLimit)] == 20,
          "SinglePlayerBattleWidget setup values must match CFG/QuickBattleSetup.cfg");

  // Verify CFG/mitt.cfg ingredient names via PureNativeGrimoireAdapter.
  require(window.grimoireAdapter().ingredientName(0u) == QStringLiteral("Alectorius"),
          "PureNativeGrimoireAdapter::ingredientName(0) must use CFG/mitt.cfg");

  // Verify CFG/interface screens text.cfg STR_79..82 in Quick Battle difficulty dropdown.
  require(window.openQuickBattleSetup(&err), "openQuickBattleSetup failed");
  auto *diffCombo = window.findChild<QComboBox *>(QStringLiteral("quickBattleDifficulty"));
  require(diffCombo != nullptr && diffCombo->count() == 4 &&
              diffCombo->itemText(0) == QStringLiteral("Initiate") &&
              diffCombo->itemText(3) == QStringLiteral("Wizard"),
          "Quick Battle difficulty labels must come from CFG/interface screens text.cfg");

  // Verify CFG/battle defeat messages.cfg STR_01 formatted into BattleResultWidget defeat summary.
  require(window.startNewCampaign(&err), "startNewCampaign failed");
  require(!window.regions()[0].empty(), "Celtic regions missing");
  require(window.launchRegionBattle(window.regions()[0].front().id, 1, &err),
          "launchRegionBattle failed");
  QApplication::processEvents();
  window.finishActiveBattle(false, 42);
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::BattleResult &&
              window.battleResultWidget() != nullptr,
          "defeat must transition to BattleResultWidget");
  bool foundDefeatSummary = false;
  for (const auto *lbl : window.battleResultWidget()->findChildren<QLabel *>()) {
    if (lbl->text().contains(QStringLiteral("You let Cornelius die."))) {
      foundDefeatSummary = true;
      break;
    }
  }
  require(foundDefeatSummary,
          "BattleResultWidget defeat summary must include formatted CFG/battle defeat messages.cfg STR_01");
}

void testQolPreferencesPersistenceAndBattleSync(const std::filesystem::path &assetsRoot) {
  const auto tempRoot = std::filesystem::temp_directory_path() /
                        ("mnm-pure-campaign-qol-" +
                         std::to_string(QCoreApplication::applicationPid()));
  std::error_code ec;
  std::filesystem::remove_all(tempRoot, ec);
  std::filesystem::create_directories(tempRoot, ec);
  struct Guard {
    std::filesystem::path p;
    ~Guard() {
      std::error_code e;
      std::filesystem::remove_all(p, e);
    }
  } guard{tempRoot};

  PureNativeCampaignOptions opts;
  opts.assetsRoot = assetsRoot;
  opts.saveDir = tempRoot / "saves";
  opts.enableAudio = false;
  opts.silentAudio = true;
  opts.enableCutscenes = false;

  {
    PureNativeCampaignWindow window(opts);
    QString err;
    require(window.loadAssets(&err), "QoL campaign loadAssets failed");
    require(window.nativeOptions().edgeScrolling && !window.nativeOptions().showPerformanceHud,
            "QoL nativeOptions defaults mismatch");
    require(window.openPreferences(&err), "QoL openPreferences failed");
    auto *pw = window.preferencesWidget();
    require(pw != nullptr, "PreferencesWidget missing");
    auto *edgeCheck = pw->findChild<QCheckBox *>(QStringLiteral("preferencesEdgeScrolling"));
    auto *perfCheck = pw->findChild<QCheckBox *>(QStringLiteral("preferencesPerformanceHud"));
    auto *okBtn = pw->findChild<QPushButton *>(QStringLiteral("preferencesOk"));
    require(edgeCheck && perfCheck && okBtn, "QoL Preferences checkboxes or OK button missing");
    edgeCheck->setChecked(false);
    perfCheck->setChecked(true);
    okBtn->click();
    QApplication::processEvents();
    require(!window.nativeOptions().edgeScrolling && window.nativeOptions().showPerformanceHud,
            "QoL Preferences OK did not update campaign nativeOptions");
  }

  // Cold reload into a fresh campaign window verifies preferences.json persistence.
  {
    PureNativeCampaignWindow reloaded(opts);
    QString err;
    require(reloaded.loadAssets(&err), "QoL reloaded campaign loadAssets failed");
    require(!reloaded.nativeOptions().edgeScrolling &&
                reloaded.nativeOptions().showPerformanceHud,
            "preferences.json cold reload must preserve edgeScrolling and showPerformanceHud");
  }
}

void testPureNativeTutorialFlowAndHandoff(const std::filesystem::path &assetsRoot) {
  QTemporaryDir tmp;
  require(tmp.isValid(), "temp dir created for tutorial flow test");
  const std::filesystem::path saveDir = tmp.path().toStdString();

  auto containsCmd = [](const std::vector<std::string> &cmds, std::string_view wanted) {
    return std::find(cmds.begin(), cmds.end(), wanted) != cmds.end();
  };

  // 1. Launch via status-bar Tutorial button and verify Celtic Region 9 script + tutorial hooks.
  {
    PureNativeCampaignOptions opts;
    opts.assetsRoot = assetsRoot;
    opts.saveDir = saveDir;
    opts.enableAudio = false;
    opts.silentAudio = true;
    opts.enableCutscenes = false;

    PureNativeCampaignWindow window(opts);
    QString err;
    require(window.loadAssets(&err), "tutorial test loadAssets failed");
    require(!window.state().tutorialCompleted, "new campaign starts with tutorialCompleted=false");

    auto *tutBtn = window.findChild<QPushButton *>(QStringLiteral("campaignTutorialButton"));
    require(tutBtn != nullptr, "campaignTutorialButton missing in PureNativeCampaignWindow");
    tutBtn->click();
    QApplication::processEvents();
    require(window.currentScreen() == PureNativeCampaignWindow::Screen::Battle &&
                window.tutorialActive() && window.battleWindow() != nullptr,
            "clicking Tutorial button must launch Celtic Region 9 tutorial battle");

    initializeEmbeddedPureNativeBattleForTests(window.battleWindow());
    require(isEmbeddedPureNativeBattleReady(window.battleWindow()),
            "tutorial embedded battle failed to initialize");

    const auto summary = inspectEmbeddedPureNativeBattleForTests(window.battleWindow());
    require(summary.ready && summary.spellbookEnabled,
            "tutorial battle must enable the authentic spellbook");
    const bool hasBrownie = std::find(summary.summonSpells.begin(), summary.summonSpells.end(), 1u) !=
                            summary.summonSpells.end();
    const bool hasZombie = std::find(summary.summonSpells.begin(), summary.summonSpells.end(), 14u) !=
                           summary.summonSpells.end();
    require(hasBrownie && hasZombie,
            "tutorial spellbox must include Brownie (1) and Zombie (14)");

    // Step until CelticScript9.CFG [EVENT_1] Hermes greeting pauses the mission.
    EmbeddedPureNativeTutorialSnapshot tutSnap;
    for (int i = 0; i < 60; ++i) {
      stepEmbeddedPureNativeBattleForTests(window.battleWindow(), 1);
      tutSnap = inspectEmbeddedPureNativeBattleTutorialForTests(window.battleWindow());
      if (tutSnap.pausedForDialogue && tutSnap.pendingDialogueEventId == 1u)
        break;
    }
    require(tutSnap.isMission && tutSnap.pausedForDialogue &&
                tutSnap.pendingDialogueEventId == 1u &&
                tutSnap.pendingDialogueSpeaker.contains(QStringLiteral("Hermes"), Qt::CaseInsensitive) &&
                tutSnap.pendingDialogueText.contains(QStringLiteral("Hello Cornelius"), Qt::CaseInsensitive),
            "CelticScript9 [EVENT_1] Hermes greeting must fire cleanly in pure-native tutorial");

    // Acknowledge [EVENT_1] and advance to [EVENT_2] (select zombie spell prompt).
    require(acknowledgeEmbeddedPureNativeBattleDialogueForTests(window.battleWindow()),
            "acknowledging tutorial [EVENT_1] dialogue failed");
    for (int i = 0; i < 60; ++i) {
      stepEmbeddedPureNativeBattleForTests(window.battleWindow(), 1);
      tutSnap = inspectEmbeddedPureNativeBattleTutorialForTests(window.battleWindow());
      if (tutSnap.pausedForDialogue && tutSnap.pendingDialogueEventId == 2u)
        break;
    }
    require(tutSnap.pausedForDialogue && tutSnap.pendingDialogueEventId == 2u &&
                tutSnap.pendingDialogueText.contains(QStringLiteral("zombie"), Qt::CaseInsensitive),
            "CelticScript9 [EVENT_2] zombie prompt must fire after acknowledging [EVENT_1]");

    require(acknowledgeEmbeddedPureNativeBattleDialogueForTests(window.battleWindow()),
            "acknowledging tutorial [EVENT_2] dialogue failed");

    // Exercise player tutorial actions: Zombie spell (14), roof removal (R), and map rotation.
    triggerEmbeddedPureNativeBattleSpellForTests(window.battleWindow(), 14u);
    toggleEmbeddedPureNativeBattleRoofRemovalForTests(window.battleWindow());
    rotateEmbeddedPureNativeBattleCameraForTests(window.battleWindow(), true);
    stepEmbeddedPureNativeBattleForTests(window.battleWindow(), 5);

    tutSnap = inspectEmbeddedPureNativeBattleTutorialForTests(window.battleWindow());
    require(tutSnap.roofRemovalActive, "toggleRoofRemoval must flip roofRemovalActive");
    require(tutSnap.selectedTutorialSpell.has_value() && *tutSnap.selectedTutorialSpell == 14,
            "triggering Zombie spell must set selectedTutorialSpell=14");
    require(containsCmd(tutSnap.observedTutorialCommands, "SPELL_SELECTED") &&
                containsCmd(tutSnap.observedTutorialCommands, "SPELL_CAST") &&
                containsCmd(tutSnap.observedTutorialCommands, "ROOF_REMOVAL") &&
                containsCmd(tutSnap.observedTutorialCommands, "MAP_ROTATED"),
            "tutorial player hooks must record SPELL_SELECTED, SPELL_CAST, ROOF_REMOVAL, and MAP_ROTATED");

    // Complete tutorial -> marks tutorialCompleted, persists to JSON, opens RealmViewer + Region 1 handoff modal.
    window.finishActiveBattle(true, 120u);
    QApplication::processEvents();
    require(!window.tutorialActive() && window.state().tutorialCompleted,
            "completing tutorial must mark tutorialCompleted=true and clear tutorialActive");
    require(window.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer,
            "completing tutorial must return to RealmViewer");
    require(tutBtn->text() == QStringLiteral("Tutorial (Done)"),
            "status bar Tutorial button must reflect completed state");

    QString savedId;
    require(mnm::shell::savePureNativeCampaign(saveDir, QStringLiteral("after-tutorial"),
                                               window.state(), &savedId, &err),
            "saving campaign after tutorial completion failed");
    const auto reloaded = mnm::shell::loadPureNativeCampaign(saveDir, savedId, &err);
    require(reloaded.has_value() && reloaded->tutorialCompleted,
            "campaign JSON round-trip must persist tutorialCompleted=true");

    require(window.confirmModalWidget() != nullptr && window.confirmModalWidget()->modalActive(),
            "completing tutorial must show handoff NativeConfirmModal for Celtic Region 1");
    auto *modalYes = window.confirmModalWidget()->findChild<QPushButton *>(
        QStringLiteral("nativeModalButton0"));
    require(modalYes != nullptr, "tutorial handoff modal Yes button missing");
    modalYes->click();
    QApplication::processEvents();
    require(window.currentScreen() == PureNativeCampaignWindow::Screen::RegionEntry &&
                window.state().selectedRegionIds[0] == QStringLiteral("celtic-region-1"),
            "accepting tutorial completion handoff must open Celtic Region 1 entry screen");
  }

  // 2. Verify startTutorial option (--native-tutorial path) launches straight into Tutorial.
  {
    PureNativeCampaignOptions opts;
    opts.assetsRoot = assetsRoot;
    opts.saveDir = saveDir;
    opts.enableAudio = false;
    opts.silentAudio = true;
    opts.enableCutscenes = false;
    opts.startTutorial = true;

    PureNativeCampaignWindow directWindow(opts);
    QString err;
    require(directWindow.loadAssets(&err), "startTutorial loadAssets failed");
    require(directWindow.currentScreen() == PureNativeCampaignWindow::Screen::Battle &&
                directWindow.tutorialActive() && directWindow.battleWindow() != nullptr,
            "startTutorial=true must launch directly into the Tutorial battle");
  }
}

void testFreshCelticRegion1LoadoutSpritesAndAmbient(const std::filesystem::path &assetsRoot) {
  QTemporaryDir tmp;
  require(tmp.isValid(), "fresh campaign temp dir");
  PureNativeCampaignOptions opts;
  opts.assetsRoot = assetsRoot;
  opts.saveDir = std::filesystem::path(tmp.path().toStdString());
  opts.enableAudio = true;
  opts.silentAudio = true;
  opts.enableCutscenes = false;

  PureNativeCampaignWindow window(opts);
  QString err;
  require(window.loadAssets(&err), "fresh campaign loadAssets failed");
  require(window.startNewCampaign(&err), "fresh startNewCampaign failed");
  require(window.launchRegionBattle(QStringLiteral("celtic-region-1"), 0, &err),
          "fresh launchRegionBattle celtic-region-1 failed");
  require(window.battleWindow() != nullptr, "fresh Region 1 battle window missing");
  initializeEmbeddedPureNativeBattleForTests(window.battleWindow());
  require(isEmbeddedPureNativeBattleReady(window.battleWindow()),
          "fresh Region 1 battle failed to initialize");

  // Authentic _start.wzd starter spells only (Brownie, Zombie, Fireball) — no 23-species dump.
  auto *brownieBtn = window.battleWindow()->findChild<QPushButton *>(QStringLiteral("Summon Brownie"));
  auto *zombieBtn = window.battleWindow()->findChild<QPushButton *>(QStringLiteral("Summon Zombie"));
  auto *fireballBtn = window.battleWindow()->findChild<QPushButton *>(QStringLiteral("Fireball"));
  auto *centaurBtn = window.battleWindow()->findChild<QPushButton *>(QStringLiteral("Summon Centaur"));
  auto *dragonBtn = window.battleWindow()->findChild<QPushButton *>(QStringLiteral("Summon Dragon"));
  require(brownieBtn != nullptr && zombieBtn != nullptr && fireballBtn != nullptr,
          "fresh Celtic Region 1 must expose _start.wzd starter spells (Brownie, Zombie, Fireball)");
  require(centaurBtn == nullptr && dragonBtn == nullptr,
          "fresh Celtic Region 1 must not expose unlearned late-game summons (Centaur/Dragon)");

  // Talisman badges must use exact mitems.cfg ingredient names (Mandrake, Brimstone, Holly).
  auto *lawLbl = window.battleWindow()->findChild<QLabel *>(QStringLiteral("talisman_law"));
  auto *neuLbl = window.battleWindow()->findChild<QLabel *>(QStringLiteral("talisman_neutral"));
  auto *chaLbl = window.battleWindow()->findChild<QLabel *>(QStringLiteral("talisman_chaos"));
  require(lawLbl != nullptr && lawLbl->text().contains(QStringLiteral("Mandrake")),
          "Law talisman must display Mandrake");
  require(neuLbl != nullptr && neuLbl->text().contains(QStringLiteral("Brimstone")),
          "Neutral talisman must display Brimstone");
  require(chaLbl != nullptr && chaLbl->text().contains(QStringLiteral("Holly")),
          "Chaos talisman must display Holly");

  // Embedded campaign battles hide sandbox-only controls.
  auto *scenarioBox = window.battleWindow()->findChild<QWidget *>(QStringLiteral("scenarioSelector"));
  auto *modeBox = window.battleWindow()->findChild<QWidget *>(QStringLiteral("modeSelector"));
  require(scenarioBox != nullptr && scenarioBox->isHidden() &&
              modeBox != nullptr && modeBox->isHidden(),
          "sandbox scenario/mode selectors must be hidden in embedded campaign battles");
}

void testAuthenticRealmMapVisualsAdjacencyShipsAndIngredients(
    const std::filesystem::path &assetsRoot) {
  QTemporaryDir tmp;
  require(tmp.isValid(), "temp dir for authentic realm map test");

  PureNativeCampaignOptions opts;
  opts.assetsRoot = assetsRoot;
  opts.saveDir = tmp.path().toStdString();
  opts.enableAudio = true;
  opts.silentAudio = true;
  opts.smokeTest = true;
  opts.enableCutscenes = false;

  PureNativeCampaignWindow window(opts);
  QString err;
  require(window.loadAssets(&err), "authentic realm map loadAssets failed");
  require(window.startNewCampaign(&err), "authentic realm map startNewCampaign failed");
  auto *rv = window.realmViewerWidget();
  require(rv != nullptr, "RealmViewerWidget present");
  rv->resize(800, 600);
  QApplication::processEvents();

  // 1. Authentic flags, FP anchors, wizard figures, and per-region script ingredients on fresh start.
  const auto freshModel = rv->campaign();
  require(freshModel.authenticChrome, "PureNativeCampaignWindow must enable authenticChrome");
  require(freshModel.regions[0].size() == 9 && freshModel.regions[1].size() == 14 &&
              freshModel.regions[2].size() == 17,
          "authentic campaign model includes playable regions + ship nodes (9/14/17)");

  // Celtic Region 1 starts enemy-owned (enemy banner seq 1, NOT green player flag 0!).
  const auto &celtic1 = freshModel.regions[0][0];
  require(celtic1.available && !celtic1.completed && celtic1.showFlag &&
              celtic1.flagAnimationSequence == 1 && celtic1.flagAnchor.has_value(),
          "uncompleted Celtic Region 1 must show enemy banner seq 1 at FP anchor");
  require(celtic1.ingredients.has_value() && celtic1.ingredients->isEmpty(),
          "Celtic Region 1 must report known empty ingredient list");

  // Celtic Region 2 (The Plains of Greenhenge) has Tincal (mitem 2), initially uncollected,
  // and starts hidden behind frontier fog until Region 1 is conquered.
  const auto &celtic2 = freshModel.regions[0][1];
  require(!celtic2.available && !celtic2.showFlag && celtic2.flagAnimationSequence == 2,
          "locked Celtic Region 2 uses enemy banner seq 2 and stays hidden behind frontier");
  require(celtic2.ingredients.has_value() && celtic2.ingredients->size() == 1 &&
              !celtic2.ingredients->first().collected,
          "Celtic Region 2 must report 1 uncollected script ingredient (Tincal)");

  // Fresh Celtic map has 2 wizards visible: enemy wizard on Region 1 + Young Cornelius (icon 0).
  require(freshModel.wizards[0].size() == 2,
          "fresh Celtic map shows defending rival wizard + Cornelius");
  bool sawPlayer = false, sawEnemy = false;
  for (const auto &w : freshModel.wizards[0]) {
    if (w.isPlayer) {
      sawPlayer = true;
      require(w.iconIndex == 0 && w.locationArtwork == 1 && !w.ownsLocation,
              "Young Cornelius stands at Region 1 contesting enemy ownership");
    } else {
      sawEnemy = true;
      require(w.locationArtwork == 1 && w.ownsLocation,
              "Celtic Region 1 rival wizard stands beside banner");
    }
  }
  require(sawPlayer && sawEnemy, "both Cornelius and Region 1 rival wizard present");

  // Capture authentic realm map frames when MNM_CAPTURE_REALM_MAP_DIR is set.
  const QString captureDir = qEnvironmentVariable("MNM_CAPTURE_REALM_MAP_DIR");
  auto maybeCapture = [&](const QString &name) {
    if (captureDir.isEmpty())
      return;
    QDir().mkpath(captureDir);
    rv->resize(800, 600);
    rv->show();
    QApplication::processEvents();
    rv->grab().save(captureDir + QLatin1Char('/') + name);
  };
  maybeCapture(QStringLiteral("01-celtic-start.png"));

  // 1b. Stationary Cornelius on unowned Celtic Region 1 must NOT jitter across animation ticks,
  // and focused flag hit buttons must NOT paint a yellow focus box around the flag.
  {
    window.resize(800, 600);
    window.show();
    window.activateWindow();
    rv->focusFirstControl();
    auto *r0Btn = rv->findChild<QPushButton *>(QStringLiteral("realmViewerRegion0"));
    for (int waitIter = 0; waitIter < 30 && r0Btn && !r0Btn->hasFocus(); ++waitIter) {
      QApplication::processEvents(QEventLoop::AllEvents, 15);
      if (waitIter == 5) {
        window.activateWindow();
        rv->focusFirstControl();
      }
    }
    require(r0Btn != nullptr && r0Btn->isVisible() &&
                (r0Btn->hasFocus() || window.focusWidget() == r0Btn),
            "Celtic Region 1 flag button visible and focused");
    const QImage focusedTick0 = rv->grab().toImage();
    for (int tick = 1; tick <= 12; ++tick) {
      rv->advanceAnimation();
      QApplication::processEvents();
      const QImage nextImg = rv->grab().toImage();
      require(nextImg == focusedTick0,
              "stationary Cornelius on unowned Celtic Region 1 must not jitter across ticks");
    }
    r0Btn->clearFocus();
    QApplication::processEvents();
    const QImage unfocusedImg = rv->grab().toImage();
    require(unfocusedImg == focusedTick0,
            "focused authentic flag button must not draw a yellow box or fill around the flag");
    window.hide();
  }

  // 2. Options button on Realm Map opens Campaign Mini Menu (not direct Save Game) and returns cleanly.
  Q_EMIT rv->auxiliaryRequested(RealmViewerWidget::AuxiliaryAction::Options);
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::MiniMenu &&
              window.miniMenuWidget() != nullptr &&
              window.miniMenuWidget()->mode() == MiniMenuWidget::Mode::Campaign,
          "Realm Map Options button must open Campaign Mini Menu");
  Q_EMIT window.miniMenuWidget()->actionRequested(MiniMenuWidget::Action::Cancel);
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer,
          "Cancelling Campaign Mini Menu returns to Realm Map");

  // 3. Conquer Celtic Region 1 -> switches to animated green player flag (seq 0),
  // unlocks branching frontier (Celtic 2 & 3), and supports smooth FP road walking!
  auto progressed = window.state();
  (void)progressed.recordBattleOutcome(QStringLiteral("celtic-region-1"),
                                       QStringLiteral("The Forest of Pain"), 0, 1, 1, true, 90,
                                       {8, 12, 16});
  QString savedId;
  require(mnm::shell::savePureNativeCampaign(opts.saveDir, QStringLiteral("celtic-r1-clear"),
                                             progressed, &savedId, &err),
          "saved Celtic R1 progression");
  require(window.openLoadGame(&err), "opened Load Game");
  Q_EMIT window.loadGameWidget()->loadRequested(savedId);
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer,
          "loaded Celtic R1 campaign into Realm Viewer");

  const auto afterR1 = rv->campaign();
  require(afterR1.regions[0][0].completed && afterR1.regions[0][0].flagAnimationSequence == 0,
          "conquered Celtic Region 1 must display animated green Cornelius flag (seq 0)");
  require(afterR1.regions[0][1].available && afterR1.regions[0][1].showFlag &&
              afterR1.regions[0][2].available && afterR1.regions[0][2].showFlag &&
              !afterR1.regions[0][3].available,
          "branching frontier shows Celtic Regions 2 & 3 unlocked while Region 4 remains locked");

  // Enable animated walking and walk Cornelius from Region 1 -> Region 2 along FlagPath!
  rv->setInstantTravel(false);
  require(rv->selectRegion(QStringLiteral("celtic-region-2"), &err), "selected Region 2");
  require(rv->isTraveling(), "selecting unlocked Region 2 starts FP road walking animation");
  int walkTicks = 0;
  while (rv->isTraveling() && walkTicks < 100) {
    if (walkTicks == 8)
      maybeCapture(QStringLiteral("02-celtic-r1-clear-walking.png"));
    rv->advanceAnimation();
    ++walkTicks;
  }
  require(!rv->isTraveling() && walkTicks > 0 && walkTicks < 100,
          "Cornelius completes FP road walk cleanly");
  rv->setInstantTravel(true);

  // 4. Conquer Celtic Region 8 (Joyous Garde) -> unlocks "On to Aegea" exit ship & Greek Realm!
  (void)progressed.recordBattleOutcome(QStringLiteral("celtic-region-8"),
                                       QStringLiteral("Joyous Garde"), 0, 8, 1, true, 120,
                                       {8, 12, 16});
  require(mnm::shell::savePureNativeCampaign(opts.saveDir, QStringLiteral("celtic-conquered"),
                                             progressed, &savedId, &err),
          "saved conquered Celtic campaign");
  require(window.openLoadGame(&err), "opened Load Game for Celtic conquest");
  Q_EMIT window.loadGameWidget()->loadRequested(savedId);
  QApplication::processEvents();

  const auto afterCeltic = rv->campaign();
  require(afterCeltic.realmAvailable[1] && !afterCeltic.realmAvailable[2],
          "conquering Celtic 8 unlocks Greek Realm while Medieval remains locked");
  const auto &aegeaShip = afterCeltic.regions[0][8];
  require(aegeaShip.isShipNode && aegeaShip.shipTargetRealm == 1 && aegeaShip.available &&
              aegeaShip.showFlag,
          "Celtic 09 (On to Aegea) exit ship unlocks after conquering Celtic Region 8");
  maybeCapture(QStringLiteral("03-celtic-conquered-ship.png"));

  // Sailing on "On to Aegea" switches active realm to Greek!
  require(rv->selectRegion(aegeaShip.id, &err), "selected On to Aegea ship");
  rv->findChild<QPushButton *>(QStringLiteral("realmViewerEnter"))->click();
  QApplication::processEvents();
  const auto greekModel = rv->campaign();
  require(window.state().activeRealm == 1 &&
              greekModel.realm == RealmViewerWidget::Realm::Greek,
          "activating On to Aegea ship sails into Greek Realm");
  maybeCapture(QStringLiteral("04-greek-arrival.png"));

  // Greek Region 2 (Thessaly) reports Belladonna (mitem 8) in script ingredients!
  const auto &thessaly = greekModel.regions[1][1];
  require(thessaly.ingredients.has_value() && thessaly.ingredients->size() == 1 &&
              thessaly.ingredients->first().name.contains(QStringLiteral("Belladonna"),
                                                          Qt::CaseInsensitive),
          "Greek Region 2 (Thessaly) tooltip must list Belladonna");

  // Also conquer Greek 12 (Knossos) to verify Medieval Realm & Elder Cornelius portrait.
  (void)progressed.recordBattleOutcome(QStringLiteral("greek-region-12"),
                                       QStringLiteral("Knossos"), 1, 12, 1, true, 120,
                                       {8, 12, 16});
  require(mnm::shell::savePureNativeCampaign(opts.saveDir, QStringLiteral("greek-conquered"),
                                             progressed, &savedId, &err),
          "saved conquered Greek campaign");
  require(window.openLoadGame(&err), "opened Load Game for Greek conquest");
  Q_EMIT window.loadGameWidget()->loadRequested(savedId);
  QApplication::processEvents();
  require(rv->selectRealm(RealmViewerWidget::Realm::Medieval, &err),
          "Medieval Realm unlocks after conquering Greek Region 12 (Knossos)");
  maybeCapture(QStringLiteral("05-medieval-arrival.png"));

  // 5. Verify zero geometry collisions between authentic chrome controls and ALL 40 flag anchors.
  const QList<QRect> chromeRects{
      {208, 6, 79, 28},   {291, 6, 79, 28},  {374, 6, 79, 28},  // Realm tabs
      {468, 6, 118, 28},  {592, 4, 48, 48},  {644, 4, 48, 48},  // Research, Options, Char
      {696, 4, 48, 48},   {748, 4, 48, 48},                     // Grimoire, Spellbox
      {96, 558, 88, 34},  {188, 558, 278, 34}, {472, 558, 88, 34}, // Bottom bar
  };
  for (int r = 0; r < 3; ++r) {
    for (const auto &reg : afterCeltic.regions[std::size_t(r)]) {
      require(reg.flagAnchor.has_value(), "every authentic campaign region has FP flagAnchor");
      for (const QRect &cr : chromeRects) {
        require(!cr.contains(*reg.flagAnchor),
                "authentic Realm Map chrome must not overlap any region flagpole anchor");
      }
    }
  }

  // 6. Verify custom animated game cursors, in-canvas hover tooltip card, Sharp/Smooth scaling,
  // Realm Map UI SFX cues, and first-time realmviewtutorial.cfg 4-card dialogue sequence.
  require(rv->hasCustomCursors(), "RealmViewerWidget must load Bitmaps/cursors.bmp cursors");
  require(!rv->smoothScaling(), "default Sharp scaling must set smoothScaling == false on RealmViewer");
  require(window.openPreferences(&err), "opened Preferences from Realm Viewer");
  {
    auto nOpts = window.nativeOptions();
    nOpts.scaling = PreferencesWidget::Scaling::Smooth;
    window.preferencesWidget()->setNativeOptions(nOpts);
    window.preferencesWidget()->findChild<QPushButton *>(QStringLiteral("preferencesOk"))->click();
    QApplication::processEvents();
  }
  require(rv->smoothScaling(), "Smooth scaling preference must propagate live to RealmViewer");
  {
    require(window.openPreferences(&err), "re-opened Preferences to restore Sharp scaling");
    auto nOpts = window.nativeOptions();
    nOpts.scaling = PreferencesWidget::Scaling::Sharp;
    window.preferencesWidget()->setNativeOptions(nOpts);
    window.preferencesWidget()->findChild<QPushButton *>(QStringLiteral("preferencesOk"))->click();
    QApplication::processEvents();
  }
  require(!rv->smoothScaling(), "Sharp scaling preference restored on RealmViewer");

  // Switch back to Celtic and verify in-canvas hover tooltip over Celtic Region 2 (The Plains of Greenhenge).
  require(rv->selectRealm(RealmViewerWidget::Realm::Celtic, &err), "switched back to Celtic");
  rv->resize(800, 600);
  rv->show();
  QApplication::processEvents();
  const auto *uiAudio = window.campaignUiAudio();
  require(uiAudio != nullptr && uiAudio->running(), "campaign UI audio adapter must be active");
  window.campaignUiAudio()->clearPlayedHistory();
  window.campaignUiAudio()->advanceClockForTests(500);
  require(rv->selectRegion(QStringLiteral("celtic-region-2"), &err), "selected Celtic Region 2");
  window.campaignUiAudio()->advanceClockForTests(500);
  // Trigger blocked-region SFX on locked Celtic Region 4.
  require(rv->selectRegion(QStringLiteral("celtic-region-4"), &err), "selected locked Region 4");
  rv->findChild<QPushButton *>(QStringLiteral("realmViewerEnter"))->setEnabled(true);
  Q_EMIT rv->regionBlocked(QStringLiteral("celtic-region-4"));
  const auto playedIds = uiAudio->recentPlayedSoundIds();
  require(std::find(playedIds.begin(), playedIds.end(), 821) != playedIds.end(),
          "selecting a region must play UI region-select SFX (821)");
  require(uiAudio->playedCount() >= 2u, "UI audio must record region select + blocked cues");

  // Hover Celtic Region 2 anchor to render the in-canvas medieval tooltip card (with Tincal ingredient!).
  const QPoint r2Hover(569, 249);
  QMouseEvent hoverEvt(QEvent::MouseMove, QPointF(r2Hover), QPointF(rv->mapToGlobal(r2Hover)),
                       Qt::NoButton, Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(rv, &hoverEvt);
  QApplication::processEvents();
  require(rv->activeCanvasTooltipTitle().contains(QStringLiteral("Greenhenge")),
          "hovering Celtic Region 2 must activate in-canvas medieval tooltip card");
  maybeCapture(QStringLiteral("06-celtic-hover-tooltip.png"));
  QEvent leaveEvt(QEvent::Leave);
  QApplication::sendEvent(rv, &leaveEvt);
  require(rv->activeCanvasTooltipTitle().isEmpty(), "leaving map clears in-canvas tooltip");

  // Trigger first-time realmviewtutorial.cfg 4-card sequence and step through Continue -> Seen persisted!
  require(window.startRealmMapTutorial() && window.isRealmMapTutorialActive(),
          "startRealmMapTutorial must activate DIALOG_0 via NativeDialogueCardWidget");
  require(window.realmTutorialCardWidget() != nullptr &&
              window.realmTutorialCardWidget()->activeEventId() == 1u,
          "first realm tutorial card must have eventId 1");
  maybeCapture(QStringLiteral("07-celtic-tutorial-card.png"));
  auto *tutContinue =
      window.realmTutorialCardWidget()->findChild<QPushButton *>(QStringLiteral("nativeDialogueContinue"));
  require(tutContinue != nullptr, "realm tutorial card Continue button missing");
  for (int step = 0; step < 4; ++step) {
    require(window.isRealmMapTutorialActive(), "tutorial card must stay active through 4 dialogs");
    tutContinue->click();
    QApplication::processEvents();
  }
  require(!window.isRealmMapTutorialActive() && window.state().realmTutorialSeen,
          "completing all 4 realmviewtutorial.cfg cards dismisses overlay and marks realmTutorialSeen");
  QString tutSaveId;
  require(mnm::shell::savePureNativeCampaign(opts.saveDir, QStringLiteral("tut-seen"),
                                             window.state(), &tutSaveId, &err),
          "saved campaign with realmTutorialSeen");
  const auto tutReloaded = mnm::shell::loadPureNativeCampaign(opts.saveDir, tutSaveId, &err);
  require(tutReloaded.has_value() && tutReloaded->realmTutorialSeen,
          "realmTutorialSeen must round-trip across campaign JSON save/load");

  // 7. Verify hover-only PCX borders (preserving locked tooltips) and single-click
  // walk-into-Region-Entry on enemy frontier vs single-click walk-only on owned regions.
  auto mapPointToWidget = [&](QPoint mapPt) {
    const QRect canvas = rv->contentRect();
    return QPoint(canvas.x() + mapPt.x() * canvas.width() / 800,
                  canvas.y() + mapPt.y() * canvas.height() / 600);
  };
  const auto celticModel = rv->campaign();
  require(celticModel.realm == RealmViewerWidget::Realm::Celtic &&
              celticModel.regions[0][0].completed &&
              celticModel.regions[0][1].available && !celticModel.regions[0][1].completed &&
              !celticModel.regions[0][3].available &&
              celticModel.regions[0][1].flagAnchor.has_value() &&
              celticModel.regions[0][3].flagAnchor.has_value(),
          "Celtic test state expects R1 completed, R2 enemy frontier, and R4 locked");

  // 7a. With no hover, authenticChrome draws NO permanent selected-region border.
  QApplication::sendEvent(rv, &leaveEvt);
  QApplication::processEvents();
  require(rv->activeBorderRegionId().isEmpty(),
          "authenticChrome must not draw a persistent PCX border when nothing is hovered");
  maybeCapture(QStringLiteral("08-celtic-clean-no-hover.png"));

  // 7b. Hovering reachable frontier Region 2 lights its border and shows click-to-battle hint.
  const QPoint r2WidgetPt = mapPointToWidget(*celticModel.regions[0][1].flagAnchor);
  QMouseEvent hoverR2(QEvent::MouseMove, QPointF(r2WidgetPt), QPointF(rv->mapToGlobal(r2WidgetPt)),
                      Qt::NoButton, Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(rv, &hoverR2);
  QApplication::processEvents();
  require(rv->activeBorderRegionId() == QStringLiteral("celtic-region-2") &&
              rv->activeCanvasTooltipTitle().contains(QStringLiteral("Greenhenge")) &&
              rv->activeCanvasTooltipLines().join(QLatin1Char('\n')).contains(
                  QStringLiteral("Click to travel & enter battle")),
          "hovering reachable Region 2 lights its PCX border and shows single-click battle hint");

  // 7c. Hovering locked Region 4 draws NO border glow, yet STILL shows its locked tooltip card!
  const QPoint r4WidgetPt = mapPointToWidget(*celticModel.regions[0][3].flagAnchor);
  QMouseEvent hoverR4(QEvent::MouseMove, QPointF(r4WidgetPt), QPointF(rv->mapToGlobal(r4WidgetPt)),
                      Qt::NoButton, Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(rv, &hoverR4);
  QApplication::processEvents();
  require(rv->activeBorderRegionId().isEmpty() &&
              rv->activeCanvasTooltipTitle().contains(QStringLiteral("Fiddlers")),
          "hovering locked Region 4 must suppress PCX border while preserving in-canvas tooltip");
  maybeCapture(QStringLiteral("09-celtic-locked-hover-tooltip.png"));
  QApplication::sendEvent(rv, &leaveEvt);

  // 7d. Single-clicking enemy frontier Region 2 walks Cornelius there and opens Region Entry on arrival!
  rv->setInstantTravel(true);
  require(rv->selectRegion(QStringLiteral("celtic-region-1"), &err), "parked Cornelius on R1");
  rv->setInstantTravel(false);
  const QPoint r2ClickPt = mapPointToWidget(*celticModel.regions[0][1].flagAnchor);
  QMouseEvent clickR2(QEvent::MouseButtonPress, QPointF(r2ClickPt),
                      QPointF(rv->mapToGlobal(r2ClickPt)), Qt::LeftButton, Qt::LeftButton,
                      Qt::NoModifier);
  QApplication::sendEvent(rv, &clickR2);
  QApplication::processEvents();
  require(rv->isTraveling() && window.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer,
          "single-clicking enemy frontier Region 2 starts FP walk before opening Region Entry");
  int autoWalkTicks = 0;
  while (rv->isTraveling() && autoWalkTicks < 100) {
    rv->advanceAnimation();
    ++autoWalkTicks;
  }
  QApplication::processEvents();
  require(!rv->isTraveling() && autoWalkTicks > 0 && autoWalkTicks < 100 &&
              window.currentScreen() == PureNativeCampaignWindow::Screen::RegionEntry &&
              window.regionEntryWidget()->region().id == QStringLiteral("celtic-region-2"),
          "arriving from single-click on enemy frontier automatically opens Region Entry");

  // Cancel Region Entry returns to Realm Map without forcing battle.
  auto *entryCancel = window.regionEntryWidget()->findChild<QPushButton *>(
      QStringLiteral("regionEntryCancel"));
  require(entryCancel != nullptr, "regionEntryCancel missing");
  entryCancel->click();
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer,
          "Cancelling Region Entry returns cleanly to Realm Map");

  // 7e. Single-clicking owned Region 1 walks Cornelius there and STAYS on Realm Map (no auto-replay).
  const QPoint r1ClickPt = mapPointToWidget(*celticModel.regions[0][0].flagAnchor);
  QMouseEvent clickR1(QEvent::MouseButtonPress, QPointF(r1ClickPt),
                      QPointF(rv->mapToGlobal(r1ClickPt)), Qt::LeftButton, Qt::LeftButton,
                      Qt::NoModifier);
  QApplication::sendEvent(rv, &clickR1);
  QApplication::processEvents();
  require(rv->isTraveling(), "single-clicking owned Region 1 walks Cornelius along FP road");
  int ownWalkTicks = 0;
  while (rv->isTraveling() && ownWalkTicks < 100) {
    rv->advanceAnimation();
    ++ownWalkTicks;
  }
  QApplication::processEvents();
  require(!rv->isTraveling() && ownWalkTicks > 0 &&
              window.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer,
          "single-clicking owned Region 1 walks without auto-opening Region Entry");

  // Double-clicking owned Region 1 opens Region Entry for replay!
  QMouseEvent dblClickR1(QEvent::MouseButtonDblClick, QPointF(r1ClickPt),
                         QPointF(rv->mapToGlobal(r1ClickPt)), Qt::LeftButton, Qt::LeftButton,
                         Qt::NoModifier);
  QApplication::sendEvent(rv, &dblClickR1);
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::RegionEntry &&
              window.regionEntryWidget()->region().id == QStringLiteral("celtic-region-1"),
          "double-clicking owned Region 1 opens Region Entry for replay");
  entryCancel->click();
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer,
          "returned to Realm Map after owned replay cancel");

  // 7f. Single-clicking locked Region 4 stays on Realm Map without walking and plays blocked SFX.
  window.campaignUiAudio()->clearPlayedHistory();
  window.campaignUiAudio()->advanceClockForTests(500);
  const QPoint r4ClickPt = mapPointToWidget(*celticModel.regions[0][3].flagAnchor);
  QMouseEvent clickR4(QEvent::MouseButtonPress, QPointF(r4ClickPt),
                      QPointF(rv->mapToGlobal(r4ClickPt)), Qt::LeftButton, Qt::LeftButton,
                      Qt::NoModifier);
  QApplication::sendEvent(rv, &clickR4);
  QApplication::processEvents();
  require(!rv->isTraveling() &&
              window.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer &&
              window.campaignUiAudio()->playedCount() >= 1u,
          "single-clicking locked Region 4 stays on Realm Map and plays blocked SFX");
  rv->setInstantTravel(true);
}

void testReplayDeltaXpMaxExperienceAndArtifactTracking(const std::filesystem::path &assetsRoot) {
  const auto regions = mnm::shell::discoverCampaignRegions(assetsRoot);
  // Verify script max XP and persistent campaign artifacts discovered across all 3 realms.
  require(regions[0][0].scriptMaxExperienceKnown && regions[0][0].scriptMaxExperience == 50u,
          "Celtic Region 1 script max XP must be 50");
  require(regions[0][3].scriptArtifactsKnown &&
              std::find(regions[0][3].scriptArtifacts.begin(), regions[0][3].scriptArtifacts.end(),
                        27u) != regions[0][3].scriptArtifacts.end(),
          "Celtic Region 4 (Fiddlers Green) must list Syrinx Pipes (27)");
  require(regions[0][5].scriptMaxExperienceKnown && regions[0][5].scriptMaxExperience == 130u &&
              regions[0][5].scriptArtifactsKnown &&
              std::find(regions[0][5].scriptArtifacts.begin(), regions[0][5].scriptArtifacts.end(),
                        26u) != regions[0][5].scriptArtifacts.end() &&
              std::find(regions[0][5].scriptArtifacts.begin(), regions[0][5].scriptArtifacts.end(),
                        120u) != regions[0][5].scriptArtifacts.end(),
          "Celtic Region 6 (Misty Marshes) must list 130 max XP, Seven League Boots (26) & The Grail (120)");
  require(regions[1][7].scriptArtifactsKnown &&
              std::find(regions[1][7].scriptArtifacts.begin(), regions[1][7].scriptArtifacts.end(),
                        121u) != regions[1][7].scriptArtifacts.end(),
          "Greek Region 8 (Colchis) must list The Golden Fleece (121)");
  require(regions[2][8].scriptArtifactsKnown &&
              std::find(regions[2][8].scriptArtifacts.begin(), regions[2][8].scriptArtifacts.end(),
                        122u) != regions[2][8].scriptArtifacts.end(),
          "Medieval Region 9 (Camelot) must list The Emerald Tablet (122)");

  QTemporaryDir tmp;
  require(tmp.isValid(), "temp dir created for replay XP/artifact test");
  PureNativeCampaignOptions opts;
  opts.assetsRoot = assetsRoot;
  opts.saveDir = tmp.path().toStdString();
  opts.enableAudio = false;
  opts.silentAudio = true;
  opts.enableCutscenes = false;

  PureNativeCampaignWindow window(opts);
  QString err;
  require(window.loadAssets(&err), "loaded campaign window for replay test");
  require(window.startNewCampaign(&err), "started new campaign for replay test");

  // Unlock path to Celtic Region 6 (Misty Marshes): 1 -> 2 -> 5 -> 6 via direct settlement.
  auto seeded = window.state();
  for (int rNum : {1, 2, 5}) {
    const auto &rec = regions[0][std::size_t(rNum - 1)];
    mnm::shell::CampaignMissionLoot loot;
    loot.maxScriptedExperience = rec.scriptMaxExperience;
    (void)seeded.recordBattleOutcome(rec.id, rec.name, 0, rNum, 0, true, 80u, {8, 12, 16}, loot);
  }
  QString seedSaveId;
  require(mnm::shell::savePureNativeCampaign(opts.saveDir, QStringLiteral("before-r6"), seeded,
                                             &seedSaveId, &err),
          "saved pre-R6 state");
  require(window.openLoadGame(&err), "opened Load Game");
  Q_EMIT window.loadGameWidget()->loadRequested(seedSaveId);
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer,
          "loaded pre-R6 state into Realm Viewer");

  // 1. First clear of Celtic Region 6 at Apprentice (1) with partial scripted XP (50 / 130)
  //    and without picking up The Grail (120) or Seven League Boots (26):
  //    runScore = 40 + 20 + 30 + 50 = 140; max = 130 + 130 = 260 (120 XP remaining!).
  const int xpBeforeR6 = window.state().experiencePoints;
  const auto ratingBeforeR6 = window.state().progression.campaignRating();
  require(window.launchRegionBattle(QStringLiteral("celtic-region-6"), 1, &err),
          "launched Celtic Region 6 first run");
  mnm::shell::CampaignMissionLoot firstLoot;
  firstLoot.scriptedExperience = 50u;
  firstLoot.maxScriptedExperience = 130u;
  window.finishActiveBattle(true, 200u, firstLoot);
  QApplication::processEvents();
  require(window.state().experiencePoints == xpBeforeR6 + 140,
          "first clear of Celtic Region 6 awards full 140 XP");
  const auto ratingAfterFirstR6 = window.state().progression.campaignRating();
  require(ratingAfterFirstR6.ratingMax == ratingBeforeR6.ratingMax + 4 * 260 &&
              ratingAfterFirstR6.ratingEarned == ratingBeforeR6.ratingEarned + 2 * 140,
          "first clear of Celtic Region 6 adds 4*260 max and 2*140 earned to campaign rating");

  Q_EMIT window.battleResultWidget()->continueRequested();
  QApplication::processEvents();

  // Verify Realm Viewer model for Celtic Region 6 exposes 140/260 XP + missing Boots & Grail!
  const auto rvAfterFirst = window.realmViewerWidget()->campaign();
  const auto &r6First = rvAfterFirst.regions[0][5];
  require(r6First.completed && r6First.replayAvailable && r6First.result.has_value() &&
              r6First.result->experience == 140u && r6First.result->maxExperience == 260u &&
              r6First.result->difficulty == 1,
          "Realm Viewer Celtic Region 6 must report 140/260 XP on Apprentice");
  require(r6First.artifacts.has_value() && r6First.artifacts->size() == 2 &&
              !(*r6First.artifacts)[0].collected && !(*r6First.artifacts)[1].collected,
          "Realm Viewer Celtic Region 6 must list Seven League Boots and The Grail as missing");
  const QString r6TipFirst =
      window.realmViewerWidget()->findChild<QPushButton *>(QStringLiteral("realmViewerRegion5"))->toolTip();
  require(r6TipFirst.contains(QStringLiteral("140/260 XP")) &&
              r6TipFirst.contains(QStringLiteral("120 XP remaining")) &&
              r6TipFirst.contains(QStringLiteral("The Grail")) &&
              r6TipFirst.contains(QStringLiteral("Seven League Boots")),
          "Realm Viewer tooltip must display remaining XP and missing artifact names");

  // 2. Replay Celtic Region 6 with LOWER score (Apprentice, 20 scripted XP -> runScore 110 < 140):
  //    Must award 0 XP and leave campaign rating unchanged (no farming!).
  require(window.launchRegionBattle(QStringLiteral("celtic-region-6"), 1, &err),
          "launched Celtic Region 6 lower-score replay");
  mnm::shell::CampaignMissionLoot lowerLoot;
  lowerLoot.scriptedExperience = 20u;
  lowerLoot.maxScriptedExperience = 130u;
  window.finishActiveBattle(true, 180u, lowerLoot);
  QApplication::processEvents();
  require(window.state().experiencePoints == xpBeforeR6 + 140,
          "lower-score replay must award 0 XP");
  require(window.state().progression.campaignRating() == ratingAfterFirstR6,
          "lower-score replay must not double-count campaign rating");
  Q_EMIT window.battleResultWidget()->continueRequested();
  QApplication::processEvents();

  // 3. Replay Celtic Region 6 on Wizard (3), earning all 130 scripted XP + snagging The Grail (120):
  //    runScore = 40 + 60 + 30 + 130 = 260 -> exact delta = 260 - 140 = +120 XP!
  //    Rating replaces 2*140 (280) with 4*260 (1040) without inflating ratingMax!
  require(window.launchRegionBattle(QStringLiteral("celtic-region-6"), 3, &err),
          "launched Celtic Region 6 Wizard replay to snag Grail & remaining XP");
  mnm::shell::CampaignMissionLoot bestLoot;
  bestLoot.scriptedExperience = 130u;
  bestLoot.maxScriptedExperience = 130u;
  bestLoot.gainedItems = {120}; // The Grail
  window.finishActiveBattle(true, 240u, bestLoot);
  QApplication::processEvents();
  require(window.state().experiencePoints == xpBeforeR6 + 260,
          "Wizard replay must award exact delta (+120 XP) up to 260 total");
  const auto ratingAfterBestR6 = window.state().progression.campaignRating();
  require(ratingAfterBestR6.ratingMax == ratingAfterFirstR6.ratingMax &&
              ratingAfterBestR6.ratingEarned == ratingBeforeR6.ratingEarned + 4 * 260,
          "Wizard replay must replace region rating earned without inflating ratingMax");
  bool sawGrailReward = false;
  for (auto *lbl : window.battleResultWidget()->findChildren<QLabel *>()) {
    if (lbl->text().contains(QStringLiteral("Artifact: The Grail")))
      sawGrailReward = true;
  }
  require(sawGrailReward, "BattleResultWidget must display newly snagged Artifact: The Grail");

  Q_EMIT window.battleResultWidget()->continueRequested();
  QApplication::processEvents();

  // Verify Realm Map now shows 260/260 XP (Max XP) and The Grail collected (1/2 artifacts)!
  const auto rvAfterBest = window.realmViewerWidget()->campaign();
  const auto &r6Best = rvAfterBest.regions[0][5];
  require(r6Best.result.has_value() && r6Best.result->experience == 260u &&
              r6Best.result->maxExperience == 260u && r6Best.result->difficulty == 3,
          "Realm Viewer must update Celtic Region 6 to 260/260 XP on Wizard");
  bool grailCollected = false;
  bool bootsMissing = false;
  for (const auto &a : *r6Best.artifacts) {
    if (a.name == QStringLiteral("The Grail") && a.collected)
      grailCollected = true;
    if (a.name == QStringLiteral("Seven League Boots") && !a.collected)
      bootsMissing = true;
  }
  require(grailCollected && bootsMissing,
          "Realm Viewer must show The Grail collected and Seven League Boots still missing");

  // 4. Cold JSON save & reload preserves maxExperience, bestRating, collectedArtifacts,
  //    and subsequent replay still awards 0 XP!
  QString finalSaveId;
  require(mnm::shell::savePureNativeCampaign(opts.saveDir, QStringLiteral("after-r6-replay"),
                                             window.state(), &finalSaveId, &err),
          "saved post-replay campaign");
  const auto reloaded = mnm::shell::loadPureNativeCampaign(opts.saveDir, finalSaveId, &err);
  require(reloaded.has_value(), "reloaded post-replay campaign");
  const auto r6It = reloaded->regionProgress.find(QStringLiteral("celtic-region-6"));
  require(r6It != reloaded->regionProgress.end() && r6It->second.bestExperience == 260u &&
              r6It->second.maxExperience == 260u && r6It->second.bestRatingMax == 4 * 260 &&
              r6It->second.bestRatingEarned == 4 * 260 &&
              std::find(r6It->second.collectedArtifacts.begin(),
                        r6It->second.collectedArtifacts.end(),
                        120u) != r6It->second.collectedArtifacts.end(),
          "cold JSON reload must preserve maxExperience, per-region rating, and collectedArtifacts");

  auto postReload = *reloaded;
  const auto dupReplay = postReload.recordBattleOutcome(
      QStringLiteral("celtic-region-6"), regions[0][5].name, 0, 6, 3, true, 120u, {8, 12, 16},
      bestLoot);
  require(dupReplay.totalAwarded == 0u &&
              postReload.experiencePoints == reloaded->experiencePoints &&
              postReload.progression.campaignRating() == reloaded->progression.campaignRating(),
          "post-reload replay at already-achieved max score must award 0 XP and unchanged rating");
}

void testSp1BalanceSpellboxAndQuickBattle(const std::filesystem::path &assetsRoot) {
  // 1. Direct Quick Battle ingredient sampling & spec builder check:
  //    Hemlock (mitemId=7: Totem of Life=69, Lightning=72, Pestilence=65) has
  //    Totem of Life at 90 mana in v1.000 (>60) vs 45 mana in SP1 (all 3 <= 60).
  const auto maps = mnm::shell::catalogQuickBattleMaps(assetsRoot);
  const auto names = mnm::shell::loadQuickBattleWizardNames(assetsRoot);
  auto cfg = mnm::shell::createDefaultQuickBattleConfig(maps, names);
  cfg.modMode = mnm::shell::QuickBattleModMode::FullSpellbook;
  cfg.rosterPreset = mnm::shell::QuickBattleRosterPreset::All23;
  cfg.startingMana = 60u;
  cfg.magicItems = 21u;
  cfg.seed = 17u;

  const auto v1000Sampled =
      mnm::shell::sampleQuickBattleIngredients(cfg, assetsRoot, /*sp1Balance=*/false);
  const auto sp1Sampled =
      mnm::shell::sampleQuickBattleIngredients(cfg, assetsRoot, /*sp1Balance=*/true);
  const bool hasHemlockV1000 =
      std::find(v1000Sampled.begin(), v1000Sampled.end(), 7u) != v1000Sampled.end();
  const bool hasHemlockSp1 =
      std::find(sp1Sampled.begin(), sp1Sampled.end(), 7u) != sp1Sampled.end();
  require(!hasHemlockV1000,
          "Hemlock (Totem of Life=90 mana in v1.000) must not be sampled at 60 MP without SP1");
  require(hasHemlockSp1,
          "Hemlock (Totem of Life=45, Lightning=35, Pestilence=25 in SP1) must be sampled at 60 MP with SP1");

  PureNativeEmbeddedBattleSpec v1000Spec, sp1Spec;
  QString err;
  require(mnm::shell::buildQuickBattleEmbeddedSpec(cfg, maps, assetsRoot, false, true,
                                                   GlViewport::Scaling::Sharp, &v1000Spec, &err,
                                                   /*sp1Balance=*/false),
          "buildQuickBattleEmbeddedSpec v1.000 failed");
  require(mnm::shell::buildQuickBattleEmbeddedSpec(cfg, maps, assetsRoot, false, true,
                                                   GlViewport::Scaling::Sharp, &sp1Spec, &err,
                                                   /*sp1Balance=*/true),
          "buildQuickBattleEmbeddedSpec SP1 failed");
  require(v1000Spec.spellbox.grantIngredients == v1000Sampled &&
              sp1Spec.spellbox.grantIngredients == sp1Sampled,
          "Quick Battle embedded spec grantIngredients must match sampleQuickBattleIngredients for SP1 state");

  // 2. End-to-end PureNativeCampaignWindow check: toggling Preferences SP1 Balance
  //    updates Campaign Spellbox status previews, Spell Research mana costs, and
  //    Quick Battle Portmanteau offered ingredients consistently.
  QTemporaryDir tmp;
  require(tmp.isValid(), "temp dir created for SP1 Spellbox/Quick Battle test");
  PureNativeCampaignOptions opts;
  opts.assetsRoot = assetsRoot;
  opts.saveDir = tmp.path().toStdString();
  opts.enableAudio = false;
  opts.silentAudio = true;

  PureNativeCampaignWindow window(opts);
  require(window.loadAssets(&err), "SP1 test window loaded assets");
  require(!window.nativeOptions().sp1Balance, "SP1 balance defaults off");

  // Helper to toggle SP1 balance via PreferencesWidget UI.
  auto setSp1ViaPreferences = [&](bool enabled) {
    require(window.openPreferences(&err), "opened preferences");
    auto *prefs = window.preferencesWidget();
    require(prefs != nullptr, "preferences widget present");
    auto *sp1Check = prefs->findChild<QCheckBox *>(QStringLiteral("preferencesSp1Balance"));
    auto *okBtn = prefs->findChild<QPushButton *>(QStringLiteral("preferencesOk"));
    require(sp1Check != nullptr && okBtn != nullptr, "SP1 checkbox or OK button missing");
    sp1Check->setChecked(enabled);
    okBtn->click();
    QApplication::processEvents();
    require(window.nativeOptions().sp1Balance == enabled, "SP1 preference did not commit");
  };

  auto previewBrimstoneFireballStatus = [&]() -> QString {
    require(window.openSpellbox(&err), "opened campaign spellbox");
    auto *sb = window.spellboxWidget();
    require(sb != nullptr, "spellbox widget present");
    SpellboxWidget::Preview preview;
    preview.ownerId = QStringLiteral("cornelius");
    preview.talismanId = QStringLiteral("talisman-1-0");
    preview.itemId = QStringLiteral("ingredient-brimstone");
    preview.spellId = QStringLiteral("ingredient-brimstone-a1");
    preview.alignment = SpellboxWidget::Alignment::Neutral;
    Q_EMIT sb->spellPreviewRequested(preview);
    QApplication::processEvents();
    return window.statusBar()->currentMessage();
  };

  auto hasHemlockInQuickBattleSpellbox = [&]() -> bool {
    require(window.openQuickBattleSetup(&err), "opened quick battle setup");
    auto *manaSpin = window.findChild<QSpinBox *>(QStringLiteral("quickBattleStartingMana"));
    auto *spWidget = window.quickBattleSetupWidget();
    require(manaSpin != nullptr && spWidget != nullptr, "quick battle controls present");
    manaSpin->setValue(60);
    auto setup = spWidget->setup();
    setup.values[int(SinglePlayerBattleWidget::Rule::Mana)] = 60;
    setup.values[int(SinglePlayerBattleWidget::Rule::MagicItems)] = 21;
    require(spWidget->setSetup(setup), "applied 60 MP / 21 magic items quick battle setup");
    require(window.openQuickBattleSpellbox(&err), "opened quick battle spellbox");
    const auto inv = window.spellboxWidget()->inventory();
    for (const auto &it : inv.items) {
      if (it.id == QStringLiteral("ingredient-hemlock"))
        return true;
    }
    return false;
  };

  // Baseline v1.000: Fireball preview shows 6 mana; Quick Battle 60 MP excludes Hemlock.
  require(previewBrimstoneFireballStatus().contains(QStringLiteral("(6 mana)")),
          "Campaign Spellbox preview must show v1.000 Fireball (6 mana) when SP1 is off");
  require(!hasHemlockInQuickBattleSpellbox(),
          "Quick Battle Portmanteau at 60 MP must exclude Hemlock when SP1 is off");

  // Enable SP1 (v1.1) Balance via Preferences -> Spellbox preview shows 7 mana,
  // Quick Battle Portmanteau at 60 MP now offers Hemlock, and Spell Research reflects SP1!
  setSp1ViaPreferences(true);
  require(previewBrimstoneFireballStatus().contains(QStringLiteral("(7 mana)")),
          "Campaign Spellbox preview must show SP1 Fireball (7 mana) when SP1 is on");
  require(hasHemlockInQuickBattleSpellbox(),
          "Quick Battle Portmanteau at 60 MP must offer Hemlock when SP1 is on");
  {
    require(window.openSpellResearch(&err), "opened spell research with SP1 on");
    const auto cat = window.spellResearchWidget()->catalog();
    bool checkedFireball = false;
    for (const auto &sp : cat.spells) {
      if (sp.id == QStringLiteral("spell-71")) {
        require(sp.description.contains(QStringLiteral("Mana Cost: 7")),
                "Spell Research must show SP1 Fireball Mana Cost: 7");
        checkedFireball = true;
        break;
      }
    }
    require(checkedFireball, "Fireball (spell-71) missing from Spell Research catalog");
  }
}

void testLiveUxWalkthroughRegressions(const std::filesystem::path &assetsRoot) {
  QTemporaryDir tempDir;
  require(tempDir.isValid(), "temp dir valid for live UX regression test");

  PureNativeCampaignOptions opts;
  opts.assetsRoot = assetsRoot;
  opts.saveDir = std::filesystem::path(tempDir.path().toStdString());
  opts.enableAudio = false;
  opts.silentAudio = true;

  QString err;
  PureNativeCampaignWindow window(opts);
  window.resize(1024, 740);
  require(window.loadAssets(&err), "UX regression test window loaded assets");
  window.show();
  QApplication::processEvents();

  // 1. F9 fullscreen toggle must work on PureNativeCampaignWindow via real Key_F9 events.
  {
    require(!window.nativeOptions().fullscreen, "fullscreen starts off");
    QKeyEvent f9Press1(QEvent::KeyPress, Qt::Key_F9, Qt::NoModifier);
    QApplication::sendEvent(window.mainMenuWidget(), &f9Press1);
    QApplication::processEvents();
    require(window.nativeOptions().fullscreen, "F9 KeyPress on MainMenu must enable fullscreen");
    QKeyEvent f9Press2(QEvent::KeyPress, Qt::Key_F9, Qt::NoModifier);
    QApplication::sendEvent(window.mainMenuWidget(), &f9Press2);
    QApplication::processEvents();
    require(!window.nativeOptions().fullscreen, "second F9 KeyPress on MainMenu must restore windowed");
  }

  // 2. Save Library & Battle Replays must update status bar text and exit cleanly on Escape.
  {
    require(window.openSaveLibrary(&err), "openSaveLibrary succeeded");
    QApplication::processEvents();
    require(window.currentScreen() == PureNativeCampaignWindow::Screen::SaveLibrary,
            "on SaveLibrary screen");
    require(window.statusBar()->currentMessage().contains(QStringLiteral("Save Library")),
            "SaveLibrary must update status bar message");
    auto *saveLibPage = window.findChild<QWidget *>(QStringLiteral("saveLibraryPage"));
    require(saveLibPage != nullptr, "saveLibraryPage widget present");
    bool triggeredEsc = false;
    for (auto *sc : saveLibPage->findChildren<QShortcut *>()) {
      if (sc && sc->key() == QKeySequence(Qt::Key_Escape)) {
        Q_EMIT sc->activated();
        triggeredEsc = true;
        break;
      }
    }
    QApplication::processEvents();
    require(triggeredEsc && window.currentScreen() == PureNativeCampaignWindow::Screen::MainMenu,
            "Escape on SaveLibrary must return to MainMenu");

    require(window.openReplayBrowser(&err), "openReplayBrowser succeeded");
    QApplication::processEvents();
    require(window.currentScreen() == PureNativeCampaignWindow::Screen::Replays,
            "on Replays screen");
    require(window.statusBar()->currentMessage().contains(QStringLiteral("Battle Replays")),
            "ReplayBrowser must update status bar message");
    auto *replaysPage = window.findChild<QWidget *>(QStringLiteral("replayBrowserPage"));
    require(replaysPage != nullptr, "replayBrowserPage widget present");
    triggeredEsc = false;
    for (auto *sc : replaysPage->findChildren<QShortcut *>()) {
      if (sc && sc->key() == QKeySequence(Qt::Key_Escape)) {
        Q_EMIT sc->activated();
        triggeredEsc = true;
        break;
      }
    }
    QApplication::processEvents();
    require(triggeredEsc && window.currentScreen() == PureNativeCampaignWindow::Screen::MainMenu,
            "Escape on ReplayBrowser must return to MainMenu");
  }

  // 3. Realm Map Hermes tutorial card must intercept Space (advance) & Escape (dismiss)
  // without leaking to RealmViewerWidget underneath to enter Region 1.
  {
    require(window.startNewCampaign(&err), "startNewCampaign succeeded");
    QApplication::processEvents();
    require(window.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer,
            "on RealmViewer");
    require(window.isRealmMapTutorialActive(), "Realm Map Hermes tutorial card active");
    auto *card = window.realmTutorialCardWidget();
    require(card != nullptr, "realmTutorialCardWidget present");
    const std::uint32_t firstEvent = card->activeEventId();
    QKeyEvent spacePress(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier, QStringLiteral(" "));
    QApplication::sendEvent(card, &spacePress);
    QApplication::processEvents();
    require(window.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer,
            "Space on Realm Map tutorial card must NOT enter Region 1 behind it");
    require(window.isRealmMapTutorialActive() && card->activeEventId() != firstEvent,
            "Space on Realm Map tutorial card must advance to next card");
    QKeyEvent escPress(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(card, &escPress);
    QApplication::processEvents();
    require(!window.isRealmMapTutorialActive() &&
                window.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer,
            "Escape on Realm Map tutorial card must dismiss tutorial cleanly");
  }

  // 4. Tutorial battle: HUD hint labels must fit at 1024x740, embedded battle must NOT duplicate
  // F9 shortcut, MiniMenu must hide status-bar nav buttons while paused, Cancel keeps Tutorial
  // window title, SaveGame saves mid-battle checkpoint too, and RestartLevel restarts Tutorial!
  {
    require(window.launchTutorial(&err), "launchTutorial succeeded");
    QApplication::processEvents();
    require(window.battleWindow() != nullptr, "tutorial battle widget created");
    initializeEmbeddedPureNativeBattleForTests(window.battleWindow());
    QApplication::processEvents();

    // Verify zero duplicate F9 ApplicationShortcut inside embedded battle, and F9 works on battlefield!
    int battleF9Count = 0;
    for (auto *sc : window.battleWindow()->findChildren<QShortcut *>()) {
      if (sc && sc->key() == QKeySequence(Qt::Key_F9))
        ++battleF9Count;
    }
    require(battleF9Count == 0,
            "Embedded battle must NOT register a duplicate F9 shortcut");
    auto *bf = window.battleWindow()->findChild<QWidget *>(QStringLiteral("battlefield"));
    require(bf != nullptr, "battlefield widget present");
    QKeyEvent battleF9On(QEvent::KeyPress, Qt::Key_F9, Qt::NoModifier);
    QApplication::sendEvent(bf, &battleF9On);
    QApplication::processEvents();
    require(window.nativeOptions().fullscreen, "F9 inside embedded battle must enable fullscreen");
    QKeyEvent battleF9Off(QEvent::KeyPress, Qt::Key_F9, Qt::NoModifier);
    QApplication::sendEvent(bf, &battleF9Off);
    QApplication::processEvents();
    require(!window.nativeOptions().fullscreen, "second F9 inside embedded battle must restore windowed");

    // Verify HUD controlsHint and commandHint fit inside their widgets at 1024x740 without clipping.
    auto *controlsHint = window.battleWindow()->findChild<QLabel *>(QStringLiteral("hudControlsHint"));
    auto *commandHint = window.battleWindow()->findChild<QLabel *>(QStringLiteral("hudCommandHint"));
    require(controlsHint != nullptr && commandHint != nullptr, "HUD hint labels present");
    const int controlsTextW = controlsHint->fontMetrics().horizontalAdvance(controlsHint->text());
    require(controlsTextW <= controlsHint->width(),
            "hudControlsHint text must fit inside 1024x740 HUD without clipping");
    if (commandHint->isVisible() && commandHint->width() > 0) {
      const int commandTextW = commandHint->fontMetrics().horizontalAdvance(commandHint->text());
      require(commandTextW <= commandHint->width(),
              "hudCommandHint text must fit inside commander bar without clipping");
    }

    // Open MiniMenu in Tutorial: status-bar Tutorial/Save Library/Replays buttons must be hidden!
    require(window.openMiniMenu(&err), "openMiniMenu in tutorial succeeded");
    QApplication::processEvents();
    auto *tutBtn = window.findChild<QPushButton *>(QStringLiteral("campaignTutorialButton"));
    auto *libBtn = window.findChild<QPushButton *>(QStringLiteral("campaignSaveLibraryButton"));
    auto *repBtn = window.findChild<QPushButton *>(QStringLiteral("campaignReplaysButton"));
    require(tutBtn && libBtn && repBtn, "status bar buttons exist");
    require(!tutBtn->isVisible() && !libBtn->isVisible() && !repBtn->isVisible(),
            "In-battle MiniMenu must hide status-bar navigation buttons so active battle cannot be nuked");

    // Cancel resumes Tutorial with authentic Tutorial window title (not Quick Battle).
    Q_EMIT window.miniMenuWidget()->actionRequested(MiniMenuWidget::Action::Cancel);
    QApplication::processEvents();
    require(window.currentScreen() == PureNativeCampaignWindow::Screen::Battle &&
                window.windowTitle().contains(QStringLiteral("Tutorial")),
            "Resuming tutorial from MiniMenu must keep Tutorial window title");

    // Mid-battle SaveGame from MiniMenu must also persist a mid-battle checkpoint.
    require(window.openMiniMenu(&err), "reopened MiniMenu for mid-battle save");
    QApplication::processEvents();
    Q_EMIT window.miniMenuWidget()->actionRequested(MiniMenuWidget::Action::SaveGame);
    QApplication::processEvents();
    require(window.currentScreen() == PureNativeCampaignWindow::Screen::SaveGame,
            "MiniMenu SaveGame opened SaveGame screen");
    Q_EMIT window.saveGameWidget()->saveRequested(QStringLiteral("midbattle_test"), QString{});
    QApplication::processEvents();
    require(window.lastSavedCheckpointPath().has_value() &&
                std::filesystem::exists(*window.lastSavedCheckpointPath()),
            "Mid-battle SaveGame from MiniMenu must also save a mid-battle checkpoint");
    require(window.statusBar()->currentMessage().contains(QStringLiteral("checkpoint")),
            "Mid-battle SaveGame status bar message must confirm checkpoint save");

    // RestartLevel in Tutorial MiniMenu -> Yes must actually restart Tutorial!
    QPointer<QWidget> oldBattle(window.battleWindow());
    Q_EMIT window.miniMenuWidget()->actionRequested(MiniMenuWidget::Action::RestartLevel);
    QApplication::processEvents();
    require(window.confirmModalWidget() != nullptr && window.confirmModalWidget()->isVisible(),
            "Tutorial RestartLevel must show confirm modal");
    auto *yesBtn =
        window.confirmModalWidget()->findChild<QPushButton *>(QStringLiteral("nativeModalButton0"));
    require(yesBtn != nullptr, "confirm modal Yes button present");
    yesBtn->click();
    QApplication::processEvents();
    require(window.currentScreen() == PureNativeCampaignWindow::Screen::Battle &&
                window.tutorialActive() && window.battleWindow() != nullptr &&
                oldBattle.isNull(),
            "Confirming RestartLevel in Tutorial must cleanly relaunch Tutorial battle");
  }
}

void testContinuousRealmTransitionLoadoutContinuity(const std::filesystem::path &assetsRoot) {
  QTemporaryDir tmp;
  require(tmp.isValid(), "realm transition continuity temp dir");
  PureNativeCampaignOptions opts;
  opts.assetsRoot = assetsRoot;
  opts.saveDir = std::filesystem::path(tmp.path().toStdString());
  opts.enableAudio = false;
  opts.silentAudio = true;
  opts.enableCutscenes = false;

  const auto regions = mnm::shell::discoverCampaignRegions(assetsRoot);
  auto seeded = mnm::shell::createNewPureNativeCampaign(regions);
  // Conquer all 8 Celtic regions to unlock Greek, with custom upgraded campaign stats
  // (80 mana < _startGREEK.wzd 115, 280 HP, 18 control, 2/2/2 talismans) and ONLY
  // 3 owned ingredients {1, 3, 4} so any _startGREEK.wzd phantom ingredient leak is caught!
  for (int rNum = 1; rNum <= 8; ++rNum) {
    const auto &rec = regions[0][std::size_t(rNum - 1)];
    mnm::shell::CampaignMissionLoot loot;
    loot.exitedViaPortal = true;
    loot.awardedIngredients = {1u, 3u, 4u}; // Keep owned set strictly to starter 3 ingredients
    (void)seeded.recordBattleOutcome(rec.id, rec.name, 0, rNum, 1, true, 80u, {8, 12, 16}, loot);
  }
  seeded.applyCharacterStats(seeded.experiencePoints, {80, 280, 18, 2, 2, 2});
  seeded.talismanLoadout.clear();
  seeded.talismanLoadout.push_back(
      {QStringLiteral("talisman-0-0"), QStringLiteral("ingredient-mandrake"),
       QStringLiteral("ingredient-mandrake-a0"), 0});
  seeded.talismanLoadout.push_back(
      {QStringLiteral("talisman-1-0"), QStringLiteral("ingredient-brimstone"),
       QStringLiteral("ingredient-brimstone-a1"), 1});
  seeded.talismanLoadout.push_back(
      {QStringLiteral("talisman-2-0"), QStringLiteral("ingredient-holly"),
       QStringLiteral("ingredient-holly-a2"), 2});
  seeded.syncProgressionFromUiState();

  QString savedId, err;
  require(mnm::shell::savePureNativeCampaign(opts.saveDir, QStringLiteral("greek_handoff"), seeded,
                                             &savedId, &err),
          "save greek_handoff campaign failed");

  PureNativeCampaignWindow window(opts);
  require(window.loadAssets(&err), "loadAssets failed for realm transition continuity");
  require(window.openLoadGame(&err), "openLoadGame failed for greek_handoff");
  Q_EMIT window.loadGameWidget()->loadRequested(savedId);
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer,
          "loadRequested greek_handoff must enter Realm Viewer");
  require(window.state().isRealmUnlocked(1) && window.state().isRegionUnlocked(1, 1),
          "Greek Realm & Region 1 must be unlocked after clearing Celtic 1..8");
  require(window.launchRegionBattle(QStringLiteral("greek-region-1"), 1, &err),
          "launchRegionBattle greek-region-1 failed");
  require(window.battleWindow() != nullptr, "Greek Region 1 battle window missing");
  initializeEmbeddedPureNativeBattleForTests(window.battleWindow());
  require(isEmbeddedPureNativeBattleReady(window.battleWindow()),
          "Greek Region 1 battle failed to initialize");

  const auto summary = inspectEmbeddedPureNativeBattleForTests(window.battleWindow());
  require(summary.ready && summary.isMission,
          "Greek Region 1 live mission summary missing");
  require(summary.creaturePoolSize >= 96u,
          "Live campaign mission must use poolCapacity >= 96 (not 32)");
  require(summary.playerMaxHealth == 280u,
          "Greek Region 1 Cornelius maxHealth must match campaign stats (280)");
  require(summary.maxMana == 80u,
          "Greek Region 1 Cornelius maxMana must match campaign stats (80, not _startGREEK 115)");
  require(summary.mana == 80u,
          "Greek Region 1 Cornelius startMana must match campaign stats (80)");
  require(summary.playerControlLimit == 18u,
          "Greek Region 1 Cornelius controlLimit must match campaign stats (18)");
  require(summary.playerTalismans == std::array<unsigned, 3>({2u, 2u, 2u}),
          "Greek Region 1 talismanCounts must match campaign stats (2/2/2)");
  require(summary.playerOwnedIngredients == std::vector<unsigned>({1u, 3u, 4u}),
          "Greek Region 1 must NOT leak phantom _startGREEK.wzd ingredients");
  require(summary.completedRegions.size() == 8u && summary.completedRegions.count(1) == 1u &&
              summary.completedRegions.count(8) == 1u,
          "Greek Region 1 ScenarioWorldView must receive completedRegions {1..8} from campaign");

  // Verify Realm Viewer title updates on realm switch and Medieval Region 16 Campaign Complete flow.
  require(window.openRealmViewer(&err), "openRealmViewer after Greek battle failed");
  require(window.windowTitle().contains(QStringLiteral("Greek")),
          "Realm Viewer title must reflect active Greek realm");
  window.realmViewerWidget()->selectRealm(RealmViewerWidget::Realm::Celtic);
  QApplication::processEvents();
  require(window.windowTitle().contains(QStringLiteral("Celtic")),
          "Realm Viewer title must update to Celtic on realmChanged");

  // Complete Greek 12 and Medieval 16 to verify Campaign Complete screen and post-campaign Realm Viewer.
  require(window.launchRegionBattle(QStringLiteral("greek-region-12"), 1, &err),
          "launchRegionBattle greek-region-12 failed");
  window.finishActiveBattle(true, 120u);
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::BattleResult &&
              window.state().isRealmUnlocked(2),
          "Clearing Greek Region 12 must unlock Medieval Realm");
  require(window.launchRegionBattle(QStringLiteral("medieval-region-16"), 1, &err),
          "launchRegionBattle medieval-region-16 failed");
  initializeEmbeddedPureNativeBattleForTests(window.battleWindow());
  require(isEmbeddedPureNativeBattleReady(window.battleWindow()),
          "Medieval Region 16 (Dinas Emrys) failed to initialize");
  window.finishActiveBattle(true, 200u);
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::BattleResult &&
              window.windowTitle() == QStringLiteral("Magic & Mayhem • Campaign Complete") &&
              window.state().isCampaignCompleted(),
          "Completing Medieval Region 16 must show Campaign Complete result screen");
  window.battleResultWidget()->findChild<QPushButton *>(QStringLiteral("battleResultContinue"))->click();
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer &&
              window.windowTitle().contains(QStringLiteral("Medieval")) &&
              window.statusBar()->currentMessage().contains(QStringLiteral("Campaign Complete")),
          "Returning from Campaign Complete must open Medieval Realm Viewer with completion banner");
}

void testMusicCatalogEnvAndCliOverridePrecedence(const std::filesystem::path &assetsRoot) {
  QTemporaryDir tmp;
  require(tmp.isValid(), "temp dir for music/preferences test");
  const std::filesystem::path root = tmp.path().toStdString();
  const std::filesystem::path saveDir = root / "saves";
  std::filesystem::create_directories(saveDir);

  // 1. Saved preferences.json with fullscreen=true, scaling=Integer, sp1Balance=true
  {
    std::ofstream out(saveDir / "preferences.json");
    out << R"({"schema":1,"fullscreen":true,"scaling":2,"sp1Balance":true,"difficulty":2,"musicLevel":-900})";
  }

  // Without explicit CLI overrides, saved fullscreen=true and scaling=Integer must restore.
  {
    PureNativeCampaignOptions opts;
    opts.assetsRoot = assetsRoot;
    opts.saveDir = saveDir;
    opts.enableAudio = false;
    opts.smokeTest = true;
    opts.fullscreen = false;
    opts.fullscreenExplicit = false;
    opts.scaling = GlViewport::Scaling::Sharp;
    opts.scalingExplicit = false;
    PureNativeCampaignWindow win(opts);
    QString err;
    require(win.loadAssets(&err), "loadAssets for saved fullscreen/scaling restore failed");
    require(win.options().fullscreen, "saved fullscreen=true must restore into window.options().fullscreen");
    require(win.options().scaling == GlViewport::Scaling::Integer,
            "saved scaling=Integer must restore into window.options().scaling");
    require(win.nativeOptions().sp1Balance && win.nativeOptions().difficulty == 2 &&
                win.preferences().musicLevel == -900,
            "other saved preferences must restore alongside fullscreen/scaling");
  }

  // With explicit CLI overrides, CLI scaling/fullscreen take precedence without losing other prefs.
  {
    PureNativeCampaignOptions opts;
    opts.assetsRoot = assetsRoot;
    opts.saveDir = saveDir;
    opts.enableAudio = false;
    opts.smokeTest = true;
    opts.fullscreen = true;
    opts.fullscreenExplicit = true;
    opts.scaling = GlViewport::Scaling::Smooth;
    opts.scalingExplicit = true;
    PureNativeCampaignWindow win(opts);
    QString err;
    require(win.loadAssets(&err), "loadAssets with explicit CLI overrides failed");
    require(win.options().fullscreen && win.options().scaling == GlViewport::Scaling::Smooth,
            "explicit CLI fullscreen/scaling overrides must take precedence over preferences.json");
    require(win.nativeOptions().sp1Balance && win.nativeOptions().difficulty == 2,
            "non-overridden preferences must still load when CLI overrides are active");
  }

  // 2. PureNativeMusicHost honors MNM_MUSIC_CATALOG and rejects symlinked catalog/manifest.
  const auto existingCatalog = assetsRoot.parent_path() / "assets" / "native-cd-audio-20261012";
  if (std::filesystem::is_regular_file(existingCatalog / "manifest.json")) {
    // Use an isolated minimal assets root (no sibling assets/native-cd-audio-20261012)
    // so PureNativeMusicHost can ONLY resolve existingCatalog via MNM_MUSIC_CATALOG.
    const std::filesystem::path isolatedAssets = root / "isolated-assets";
    std::filesystem::create_directories(isolatedAssets / "CFG");
    if (std::filesystem::is_regular_file(assetsRoot / "CFG" / "music.cfg")) {
      std::filesystem::copy_file(assetsRoot / "CFG" / "music.cfg",
                                 isolatedAssets / "CFG" / "music.cfg",
                                 std::filesystem::copy_options::overwrite_existing);
    }
    const char *prevEnv = std::getenv("MNM_MUSIC_CATALOG");
    const std::string savedEnv = prevEnv ? std::string(prevEnv) : std::string();
    const bool hadPrev = prevEnv != nullptr;
    ::setenv("MNM_MUSIC_CATALOG", existingCatalog.c_str(), 1);
    {
      mnm::shell::PureNativeMusicHost host;
      require(host.start(isolatedAssets, {}, /*preferSilent=*/true),
              "music host start with MNM_MUSIC_CATALOG");
      require(host.hasPreparedTracks(), "music host must load tracks from MNM_MUSIC_CATALOG");
      require(host.catalogPath() == existingCatalog,
              "music host must resolve MNM_MUSIC_CATALOG");
      host.stop();
    }
    // Symlinked MNM_MUSIC_CATALOG must be ignored (never follows symlink).
    const std::filesystem::path symlinkCatalog = root / "symlink-music";
    std::filesystem::create_directory_symlink(existingCatalog, symlinkCatalog);
    ::setenv("MNM_MUSIC_CATALOG", symlinkCatalog.c_str(), 1);
    {
      mnm::shell::PureNativeMusicHost host;
      require(host.start(isolatedAssets, {}, /*preferSilent=*/true),
              "music host start with symlinked env");
      require(host.catalogPath() != symlinkCatalog,
              "music host must ignore symlinked MNM_MUSIC_CATALOG");
      host.stop();
    }
    if (hadPrev)
      ::setenv("MNM_MUSIC_CATALOG", savedEnv.c_str(), 1);
    else
      ::unsetenv("MNM_MUSIC_CATALOG");
  }
}

void testUnhappyPathCampaignTransitionsAndCutscenes(const std::filesystem::path &assetsRoot) {
  QTemporaryDir tmp;
  require(tmp.isValid(), "temp dir for campaign unhappy-path test");

  PureNativeCampaignOptions opts;
  opts.assetsRoot = assetsRoot;
  opts.saveDir = tmp.path().toStdString();
  opts.enableAudio = true;
  opts.silentAudio = true;
  opts.smokeTest = false;
  opts.enableCutscenes = false;

  PureNativeCampaignWindow window(opts);
  QString err;
  require(window.loadAssets(&err), "campaign window loadAssets for unhappy-path test");
  window.resize(1024, 720);
  window.show();
  QApplication::processEvents();

  // 1. Cutscene failure rollback & skip music/focus handoff.
  require(window.campaignMusic() != nullptr && !window.campaignMusic()->muted(),
          "campaign music starts unmuted");
  {
    bool badCbFired = false;
    const bool startedMissing = window.playCutsceneSequence(
        {QStringLiteral("FMV/DoesNotExist_999.avi")}, QStringLiteral("Missing"),
        [&] { badCbFired = true; });
    require(!startedMissing && !badCbFired,
            "missing cutscene must return false without invoking completion callback");
    require(!window.campaignMusic()->muted(),
            "failed cutscene launch must roll back music mute state");
    require(window.currentScreen() == PureNativeCampaignWindow::Screen::MainMenu,
            "failed cutscene launch must not switch screen to Cutscene");

    bool skipCbFired = false;
    const bool startedIntro = window.playIntroCutscene([&] {
      skipCbFired = true;
      window.showMainMenu();
    });
    if (startedIntro) {
      QApplication::processEvents();
      if (!skipCbFired) {
        require(window.currentScreen() == PureNativeCampaignWindow::Screen::Cutscene,
                "active intro cutscene must switch to Cutscene screen");
        require(window.campaignMusic()->muted(),
                "active cutscene must temporarily mute campaign music");
        auto *fmv = window.findChild<QWidget *>(QStringLiteral("pureNativeFmvWidget"));
        require(fmv != nullptr, "pureNativeFmvWidget missing during cutscene");
        QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QApplication::sendEvent(fmv, &esc);
        QApplication::processEvents();
      }
      require(skipCbFired, "Esc on intro cutscene must fire completion callback");
      require(!window.campaignMusic()->muted(),
              "skipping cutscene must restore unmuted campaign music");
      require(window.currentScreen() == PureNativeCampaignWindow::Screen::MainMenu,
              "skipping intro cutscene must return cleanly to MainMenu");
    }
  }

  // 2. Embedded Tutorial focus-loss mid-drag + Abandon via MiniMenu -> Realm Viewer.
  require(window.startNewCampaign(&err), "startNewCampaign");
  require(window.launchTutorial(&err), "launchTutorial");
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::Battle &&
              window.tutorialActive() && window.battleWindow() != nullptr,
          "tutorial battle mounted");
  initializeEmbeddedPureNativeBattleForTests(window.battleWindow());
  QApplication::processEvents();

  // Verify embedded battle viewport cancels active QRubberBand on FocusOut (Alt-Tab in QStackedWidget).
  {
    auto *vp = window.battleWindow()->findChild<GlViewport *>();
    require(vp != nullptr, "embedded battle GlViewport missing");
    auto *rb = vp->findChild<QRubberBand *>();
    require(rb != nullptr, "embedded battle QRubberBand missing");
    const QPoint p0(100, 100);
    const QPoint p1(240, 210);
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(p0), QPointF(vp->mapToGlobal(p0)),
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent move(QEvent::MouseMove, QPointF(p1), QPointF(vp->mapToGlobal(p1)),
                     Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(vp, &press);
    QApplication::sendEvent(vp, &move);
    QApplication::processEvents();
    require(rb->isVisible(), "embedded battle box-drag must show QRubberBand");

    QFocusEvent focusOut(QEvent::FocusOut, Qt::ActiveWindowFocusReason);
    QApplication::sendEvent(vp, &focusOut);
    QApplication::processEvents();
    require(!rb->isVisible(), "FocusOut in campaign-embedded battle must hide QRubberBand");
  }

  // Abandon Tutorial via MiniMenu -> QuitBattle -> Confirm Yes -> Realm Viewer teardown check.
  require(window.openMiniMenu(&err), "openMiniMenu during embedded tutorial");
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::MiniMenu,
          "screen switched to MiniMenu");
  Q_EMIT window.miniMenuWidget()->actionRequested(MiniMenuWidget::Action::QuitBattle);
  QApplication::processEvents();
  require(window.confirmModalWidget() != nullptr && window.confirmModalWidget()->modalActive(),
          "QuitBattle must present NativeConfirmModal");
  auto *yesBtn =
      window.confirmModalWidget()->findChild<QPushButton *>(QStringLiteral("nativeModalButton0"));
  require(yesBtn != nullptr, "confirm modal Yes button missing");
  yesBtn->click();
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer,
          "confirming Abandon Battle must return to RealmViewer");
  require(window.battleWindow() == nullptr && !window.tutorialActive(),
          "Abandoning tutorial must tear down battleWindow and clear tutorialActive");
  require(window.campaignMusic()->state().context == mnm::audio::MusicContext::realmMap &&
              !window.campaignMusic()->muted(),
          "Returning to RealmViewer after abandon must restore unmuted realmMap music");

  // 3. Defeat -> BattleResult -> Retry last campaign battle cleanly.
  require(window.launchRegionBattle(QStringLiteral("celtic-region-1"), 1, &err),
          "launchRegionBattle Celtic R1");
  initializeEmbeddedPureNativeBattleForTests(window.battleWindow());
  QApplication::processEvents();

  window.finishActiveBattle(false, 42u);
  QApplication::processEvents();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::BattleResult,
          "defeat must transition to BattleResult screen");
  require(window.battleWindow() == nullptr, "defeat must tear down finished battleWindow");
  require(window.campaignMusic()->state().context == mnm::audio::MusicContext::defeat,
          "defeat must switch music context to defeat");

  require(window.retryLastBattle(&err), "retryLastBattle after defeat must succeed");
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::Battle &&
              window.battleWindow() != nullptr,
          "retryLastBattle must remount fresh Battle screen");
  initializeEmbeddedPureNativeBattleForTests(window.battleWindow());
  require(isEmbeddedPureNativeBattleReady(window.battleWindow()),
          "retried battle session must initialize cleanly");
  require(window.campaignMusic()->state().context == mnm::audio::MusicContext::battle,
          "retrying battle must restore battle music context");
}

} // namespace

int main(int argc, char **argv) try {
  QApplication app(argc, argv);
  if (argc < 2) {
    std::cerr << "Usage: pure-native-campaign-test ASSETS_ROOT [--ux-unhappy-only]\n";
    return 2;
  }
  const std::filesystem::path assetsRoot(argv[1]);
  if (argc >= 3 && std::string_view(argv[2]) == "--ux-unhappy-only") {
    testUnhappyPathCampaignTransitionsAndCutscenes(assetsRoot);
    std::cout << "pure-native-campaign-test (--ux-unhappy-only): all unhappy-path checks passed\n";
    return 0;
  }
  testStateProgressionAndPersistence(assetsRoot);
  testCampaignWindowEndToEnd(assetsRoot);
  testQuickBattleModelAndSpecResolver(assetsRoot);
  testQuickBattleSetupAndLaunchEndToEnd(assetsRoot);
  testNativePreferencesAndOriginalSavImport(assetsRoot);
  testQuickBattleMultiWizardAndMultiplayerCatalog(assetsRoot);
  testCampaignReplayBrowserAndWatchFlow(assetsRoot);
  testMissionLootAndPortalCarryover(assetsRoot);
  testUnifiedSaveLibraryAutosavesAndCheckpoints(assetsRoot);
  testPe32ProgressionCharacterUpgradesRatingAndPortmanteau(assetsRoot);
  testUiConfigBundleQuickBattleDefaultsAndDefeatText(assetsRoot);
  testQolPreferencesPersistenceAndBattleSync(assetsRoot);
  testPureNativeTutorialFlowAndHandoff(assetsRoot);
  testFreshCelticRegion1LoadoutSpritesAndAmbient(assetsRoot);
  testAuthenticRealmMapVisualsAdjacencyShipsAndIngredients(assetsRoot);
  testReplayDeltaXpMaxExperienceAndArtifactTracking(assetsRoot);
  testSp1BalanceSpellboxAndQuickBattle(assetsRoot);
  testLiveUxWalkthroughRegressions(assetsRoot);
  testContinuousRealmTransitionLoadoutContinuity(assetsRoot);
  testMusicCatalogEnvAndCliOverridePrecedence(assetsRoot);
  testUnhappyPathCampaignTransitionsAndCutscenes(assetsRoot);
  std::cout << "pure-native-campaign-test: all checks passed\n";
  return 0;
} catch (const std::exception &error) {
  std::cerr << "pure-native-campaign-test failed: " << error.what() << '\n';
  return 1;
}
