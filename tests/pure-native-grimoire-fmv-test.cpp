#include "pure_native_campaign.hpp"
#include "pure_native_campaign_state.hpp"
#include "pure_native_fmv_widget.hpp"
#include "pure_native_grimoire_adapter.hpp"
#include <QApplication>
#include <QKeyEvent>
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

void testGrimoireAdapterAndLiveStats(const std::filesystem::path &assetsRoot) {
  mnm::shell::PureNativeGrimoireAdapter adapter;
  QString err;
  require(adapter.load(assetsRoot, &err), "PureNativeGrimoireAdapter loaded installed assets");
  require(adapter.grimoireCatalog().sectionCount() == 148,
          "expected 148 installed Grimoire sections");
  require(adapter.grimoireCatalog().dynamicFieldCount() == 321,
          "expected 321 installed ~D dynamic fields");
  require(!adapter.dynamicStatValues().isEmpty(), "precomputed dynamic stat values populated");
  for (auto it = adapter.dynamicStatValues().cbegin(); it != adapter.dynamicStatValues().cend();
       ++it) {
    for (const auto &val : it.value()) {
      require(!val.isEmpty() && val != QStringLiteral("—"),
              "every installed ~D directive must resolve to a real value");
    }
  }

  GrimoireWidget widget;
  require(widget.loadAssets(QString::fromStdString(assetsRoot.string()), &err),
          "GrimoireWidget loaded installed assets");
  widget.setDynamicStatValues(adapter.dynamicStatValues());

  auto prog = mnm::game::CampaignProgression::startNew();
  const auto unlocked = adapter.buildUnlockedEntries(prog, widget.book());
  require(unlocked.contains({0, 0}) && unlocked.contains({1, 1}),
          "starter campaign unlocks Ch0 and Celtic Region 1");
  require(unlocked.contains({4, 1}) && unlocked.contains({5, 71}),
          "starter campaign unlocks Brownie (Ch4 S1) and Fireball (Ch5 S71)");
  require(!unlocked.contains({2, 0}) && !unlocked.contains({3, 0}),
          "Greek and Medieval chapters remain locked at campaign start");

  widget.setUnlockedEntries(unlocked, true);

  // Inspect Brownie (Ch 4, Section 1) and verify real resolved stats appear with zero dashes.
  require(widget.setLocation({4, 1, 0, 0}, &err), "navigated to Brownie Grimoire entry");
  const QString brownieText = widget.currentText();
  require(brownieText.contains(QStringLiteral("Health")) &&
              !brownieText.contains(QStringLiteral(": —")),
          "Brownie Grimoire page must show resolved dynamic stats without placeholder dashes");

  // Inspect Fireball (Ch 5, Section 71) and verify mana cost is resolved.
  require(widget.setLocation({5, 71, 0, 0}, &err), "navigated to Fireball Grimoire entry");
  const QString fireballText = widget.currentText();
  require(fireballText.contains(QStringLiteral("mana")) &&
              !fireballText.contains(QStringLiteral(": —")),
          "Fireball Grimoire page must show resolved mana cost without placeholder dashes");
}

void testSpellResearchAndPersistence(const std::filesystem::path &assetsRoot) {
  QTemporaryDir tmp;
  require(tmp.isValid(), "temp dir created");

  PureNativeCampaignOptions opts;
  opts.assetsRoot = assetsRoot;
  opts.saveDir = tmp.path().toStdString();
  opts.enableAudio = true;
  opts.silentAudio = true;
  opts.enableCutscenes = false;

  PureNativeCampaignWindow window(opts);
  QString err;
  require(window.loadAssets(&err), "campaign window loaded assets");
  require(window.startNewCampaign(&err), "started new campaign");

  // Confirm RealmViewer exposes SpellResearch auxiliary action as enabled.
  require(window.realmViewerWidget()->campaign().auxiliaryAvailable[4],
          "SpellResearch auxiliary button must be enabled on RealmViewer");

  // Clear Celtic Region 1 via state outcome simulation by launching/finishing isn't needed for
  // offscreen test; verify direct Grimoire + SpellResearch flow after earning XP via victory.
  // We simulate the campaign battle settlement cleanly via a saved/loaded state with XP.
  auto seeded = window.state();
  const auto victory = seeded.recordBattleOutcome(
      QStringLiteral("celtic-region-1"), QStringLiteral("The Forest of Pain"), 0, 1, 2, true, 120,
      {8, 12, 16});
  require(victory.victory && victory.firstClear && victory.totalAwarded == 110,
          "Adept first-clear victory awards 110 XP");
  require(!victory.newlyUnlockedRealmIndex.has_value(),
          "clearing Celtic Region 1 must not unlock Greek Realm yet");
  require(!victory.newlyGainedIngredients.empty(),
          "clearing Celtic Region 1 grants a new spell ingredient");
  require(victory.newlyUnlockedGrimoireCount > 0,
          "clearing Celtic Region 1 unlocks new Grimoire entries");

  // Conquer Celtic Region 8 (Joyous Garde) to unlock Greek Realm & its Grimoire entry.
  const auto celticFinal = seeded.recordBattleOutcome(
      QStringLiteral("celtic-region-8"), QStringLiteral("Joyous Garde"), 0, 8, 1, true, 120,
      {8, 12, 16});
  require(celticFinal.newlyUnlockedRealmIndex.has_value() &&
              *celticFinal.newlyUnlockedRealmIndex == 1,
          "conquering Celtic Region 8 flags Greek realm unlock");

  QString savedId;
  require(mnm::shell::savePureNativeCampaign(opts.saveDir, QStringLiteral("research-seed"), seeded,
                                             &savedId, &err),
          "saved seeded campaign");
  require(window.openLoadGame(&err), "opened Load Game");
  Q_EMIT window.loadGameWidget()->loadRequested(savedId);
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer,
          "loaded seeded campaign into Realm Viewer");
  require(window.state().experiencePoints == 200, "loaded seeded campaign XP == 200");

  // Open Grimoire from RealmViewer and confirm live dynamic stats + Greek chapter now unlocked.
  Q_EMIT window.realmViewerWidget()->auxiliaryRequested(
      RealmViewerWidget::AuxiliaryAction::Grimoire);
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::Grimoire,
          "Grimoire opened via RealmViewer auxiliary action");
  if (window.campaignUiAudio())
    window.campaignUiAudio()->clearPlayedHistory();
  require(window.grimoireWidget()->setLocation({2, 1, 1, 0}, &err),
          "Greek Region 1 Grimoire entry unlocked after conquering Celtic Region 8");
  if (window.campaignUiAudio() && window.campaignUiAudio()->running()) {
    Q_EMIT window.grimoireWidget()->pageChanged({2, 1, 1, 0});
    require(!window.campaignUiAudio()->recentPlayedSoundIds().empty(),
            "Grimoire pageChanged must trigger page-turn UI SFX");
  }
  require(window.grimoireWidget()->currentText().contains(QStringLiteral("Olympus")),
          "Greek Region 1 Grimoire displays The Base of Olympus text");
  Q_EMIT window.grimoireWidget()->closed();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer,
          "returned to Realm Viewer from Grimoire");

  // Verify CharacterScreen draftChanged emits UI SFX and live XP status updates.
  require(window.openCharacterScreen(&err), "opened Character Screen from Realm Viewer");
  if (window.campaignUiAudio())
    window.campaignUiAudio()->clearPlayedHistory();
  if (auto *incMana = window.characterScreenWidget()->findChild<QPushButton *>(
          QStringLiteral("characterButton0"));
      incMana && incMana->isEnabled()) {
    incMana->click();
    if (window.campaignUiAudio() && window.campaignUiAudio()->running()) {
      require(!window.campaignUiAudio()->recentPlayedSoundIds().empty(),
              "CharacterScreen stat adjustment must play UI click SFX");
    }
  }
  Q_EMIT window.characterScreenWidget()->cancelled();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer,
          "returned to Realm Viewer from Character Screen");

  // Open Spell Research via RealmViewer auxiliary action.
  Q_EMIT window.realmViewerWidget()->auxiliaryRequested(
      RealmViewerWidget::AuxiliaryAction::SpellResearch);
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::SpellResearch,
          "Spell Research opened via RealmViewer auxiliary action");
  require(window.spellResearchWidget() != nullptr, "SpellResearchWidget created");

  const auto catalogBefore = window.spellResearchWidget()->catalog();
  require(catalogBefore.spells.size() == 63, "SpellResearch catalog contains all 63 mitems recipes");

  QString targetSpellId;
  for (const auto &sp : catalogBefore.spells) {
    if (sp.available && !sp.learned) {
      targetSpellId = sp.id;
      break;
    }
  }
  require(!targetSpellId.isEmpty(), "at least one owned-ingredient spell is researchable with 110 XP");

  const int xpBefore = window.state().experiencePoints;
  const auto parsedId = mnm::shell::PureNativeGrimoireAdapter::parseResearchSpellId(targetSpellId);
  require(parsedId.has_value(), "parsed target research spell ID");

  // Research the spell through SpellResearchWidget signal.
  if (window.campaignUiAudio())
    window.campaignUiAudio()->clearPlayedHistory();
  Q_EMIT window.spellResearchWidget()->researchRequested({catalogBefore.ownerId, targetSpellId});
  require(window.state().experiencePoints < xpBefore, "spell research deducted XP");
  if (window.campaignUiAudio() && window.campaignUiAudio()->running()) {
    require(!window.campaignUiAudio()->recentPlayedSoundIds().empty(),
            "successful spell research must play authentic spell/SpellBoxSound cue");
  }

  const auto &unlockedSpells = window.state().progression.spellbook().unlockedSpells;
  require(std::find(unlockedSpells.begin(), unlockedSpells.end(), *parsedId) !=
              unlockedSpells.end(),
          "researched spell recorded in CampaignProgression spellbook");

  const auto catalogAfter = window.spellResearchWidget()->catalog();
  bool markedLearned = false;
  for (const auto &sp : catalogAfter.spells) {
    if (sp.id == targetSpellId) {
      markedLearned = sp.learned && !sp.available;
      break;
    }
  }
  require(markedLearned, "researched spell is immediately marked Learned in SpellResearchWidget");

  // Verify researched spell flows into battle loadout.
  const auto loadout = window.state().resolveBattleLoadout();
  const bool inRoster = std::find(loadout.summonRoster.begin(), loadout.summonRoster.end(),
                                  *parsedId) != loadout.summonRoster.end();
  const bool inExtra = std::find(loadout.extraSpells.begin(), loadout.extraSpells.end(),
                                 *parsedId) != loadout.extraSpells.end();
  require(inRoster || inExtra, "researched spell flows into resolveBattleLoadout()");

  // Close Spell Research and persist via Save -> New -> Load to verify MNMCAMP v6 round-trip.
  Q_EMIT window.spellResearchWidget()->cancelled();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer,
          "closed Spell Research back to Realm Viewer");

  const int xpAfterResearch = window.state().experiencePoints;
  const std::size_t grimoireAfterResearch = window.state().progression.spellbook().grimoire.size();
  require(window.openSaveGame(&err), "opened Save Game");
  Q_EMIT window.saveGameWidget()->saveRequested(QStringLiteral("post-research"), {});
  require(window.startNewCampaign(&err), "reset to fresh campaign");
  require(window.state().experiencePoints == 0, "fresh campaign has 0 XP");

  window.showMainMenu();
  require(window.openLoadGame(&err), "opened Load Game");
  Q_EMIT window.loadGameWidget()->loadRequested(QStringLiteral("post-research"));
  require(window.state().experiencePoints == xpAfterResearch,
          "loaded campaign restored post-research XP");
  require(window.state().progression.spellbook().grimoire.size() == grimoireAfterResearch,
          "loaded campaign restored MNMCAMP v6 Grimoire knowledge count");
  const auto &reloadedSpells = window.state().progression.spellbook().unlockedSpells;
  require(std::find(reloadedSpells.begin(), reloadedSpells.end(), *parsedId) !=
              reloadedSpells.end(),
          "loaded campaign restored researched spell via MNMCAMP v6");
}

void testFmvCutscenesAndGrandVictory(const std::filesystem::path &assetsRoot) {
  // Verify all 5 installed FMV AVI files resolve cleanly.
  for (const char *rel : {"FMV/Intro0.avi", "FMV/Intro1.avi", "FMV/Celtic.avi", "FMV/Greek.avi",
                          "FMV/Medieval.avi"}) {
    const QString path =
        mnm::shell::PureNativeFmvWidget::resolveInstalledFmvPath(assetsRoot, QLatin1String(rel));
    require(!path.isEmpty(), "expected installed FMV clip to resolve");
  }

  QTemporaryDir tmp;
  require(tmp.isValid(), "temp dir created");

  PureNativeCampaignOptions opts;
  opts.assetsRoot = assetsRoot;
  opts.saveDir = tmp.path().toStdString();
  opts.enableAudio = true;
  opts.silentAudio = true;
  opts.enableCutscenes = true;

  PureNativeCampaignWindow window(opts);
  QString err;
  require(window.loadAssets(&err), "campaign window loaded with cutscenes enabled");
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::Cutscene,
          "startup plays Intro0/Intro1 FMV cutscene sequence");
  require(window.fmvWidget() != nullptr && window.fmvWidget()->isPlaying(),
          "PureNativeFmvWidget actively playing Intro0");
  require(window.fmvWidget()->currentClip().endsWith(QStringLiteral("Intro0.avi"),
                                                     Qt::CaseInsensitive),
          "first intro clip is Intro0.avi");
  require(window.campaignMusic() != nullptr && window.campaignMusic()->muted(),
          "campaign music muted during FMV cutscene");

  // Space advances from Intro0.avi to Intro1.avi.
  QKeyEvent spacePress(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier);
  QApplication::sendEvent(window.fmvWidget(), &spacePress);
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::Cutscene &&
              window.fmvWidget()->currentClip().endsWith(QStringLiteral("Intro1.avi"),
                                                         Qt::CaseInsensitive),
          "Space advances cutscene queue to Intro1.avi");

  // Escape skips remaining intro sequence cleanly to Main Menu and unmutes music.
  QKeyEvent escPress(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
  QApplication::sendEvent(window.fmvWidget(), &escPress);
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::MainMenu,
          "Escape exits intro cutscene to Main Menu");
  require(!window.campaignMusic()->muted(), "campaign music restored after cutscene skip");

  // New Game with cutscenes enabled plays FMV/Celtic.avi before Realm Viewer.
  require(window.startNewCampaign(&err), "started new campaign with Celtic FMV");
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::Cutscene &&
              window.fmvWidget()->currentClip().endsWith(QStringLiteral("Celtic.avi"),
                                                         Qt::CaseInsensitive),
          "startNewCampaign plays FMV/Celtic.avi");
  window.skipActiveCutscene();
  require(window.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer,
          "skipping Celtic FMV lands on Realm Viewer");

  // Verify Grand Campaign Completion flag on conquering Medieval Region 16 (Dinas Emrys).
  auto endState = window.state();
  const auto grandSummary = endState.recordBattleOutcome(
      QStringLiteral("medieval-region-16"), QStringLiteral("Dinas Emrys"), 2, 16, 3, true, 300,
      {8, 12, 16});
  require(grandSummary.campaignCompleted && endState.isCampaignCompleted(),
          "conquering Dinas Emrys marks campaign complete");
}

} // namespace

int main(int argc, char **argv) try {
  QApplication app(argc, argv);
  const std::filesystem::path assetsRoot =
      (argc >= 2) ? std::filesystem::path(argv[1]) : std::filesystem::path("working/game-nocd");
  testGrimoireAdapterAndLiveStats(assetsRoot);
  testSpellResearchAndPersistence(assetsRoot);
  testFmvCutscenesAndGrandVictory(assetsRoot);
  std::cout << "pure-native-grimoire-fmv-test: all checks passed\n";
  return 0;
} catch (const std::exception &error) {
  std::cerr << "pure-native-grimoire-fmv-test failed: " << error.what() << '\n';
  return 1;
}
