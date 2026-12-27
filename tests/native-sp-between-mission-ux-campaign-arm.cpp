#include "grimoire_widget.hpp"
#include "pure_native_campaign.hpp"
#include "pure_native_campaign_state.hpp"
#include "spellbox_widget.hpp"
#include <QApplication>
#include <QComboBox>
#include <QCoreApplication>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPushButton>
#include <QTemporaryDir>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

namespace fs = std::filesystem;

namespace {

void require(bool cond, const std::string &msg) {
  if (!cond)
    throw std::runtime_error("FAIL [Campaign/Between-Mission Arm]: " + msg);
}

void sendKey(QWidget *w, Qt::Key key, Qt::KeyboardModifiers mods = Qt::NoModifier) {
  QKeyEvent ev(QEvent::KeyPress, key, mods);
  QCoreApplication::sendEvent(w, &ev);
}

void sendRightClick(QWidget *w) {
  const QPoint c = w->rect().center();
  QMouseEvent press(QEvent::MouseButtonPress, QPointF(c), QPointF(w->mapToGlobal(c)),
                    Qt::RightButton, Qt::RightButton, Qt::NoModifier);
  QCoreApplication::sendEvent(w, &press);
  QMouseEvent rel(QEvent::MouseButtonRelease, QPointF(c), QPointF(w->mapToGlobal(c)),
                  Qt::RightButton, Qt::NoButton, Qt::NoModifier);
  QCoreApplication::sendEvent(w, &rel);
}

} // namespace

void runBetweenMissionCampaignArms(const fs::path &assetsRoot,
                                   const fs::path &victoryReplayPath,
                                   const fs::path &defeatReplayPath) {
  QTemporaryDir tmpDir;
  require(tmpDir.isValid(), "QTemporaryDir failed");
  const fs::path saveDir(tmpDir.path().toStdString());
  const fs::path replaysDir = saveDir / "replays";
  fs::create_directories(replaysDir);
  fs::copy_file(victoryReplayPath, replaysDir / "celtic_victory_s17.mnr");
  fs::copy_file(defeatReplayPath, replaysDir / "greek_defeat_s99.mnr");

  // Save two distinct campaign files for Save Library live search verification.
  {
    const auto regions = mnm::shell::discoverCampaignRegions(assetsRoot);
    const auto rules = mnm::shell::loadPe32ManaSystemRulesFromAssets(assetsRoot);
    auto st1 = mnm::shell::createNewPureNativeCampaign(regions, rules);
    st1.wizardName = QStringLiteral("AlphaCornelius");
    auto st2 = mnm::shell::createNewPureNativeCampaign(regions, rules);
    st2.wizardName = QStringLiteral("BetaWizard");
    QString err;
    require(mnm::shell::savePureNativeCampaign(saveDir, QStringLiteral("Alpha Run"), st1, nullptr,
                                               &err),
            "save Alpha Run failed: " + err.toStdString());
    require(mnm::shell::savePureNativeCampaign(saveDir, QStringLiteral("Beta Run"), st2, nullptr,
                                               &err),
            "save Beta Run failed: " + err.toStdString());
  }

  PureNativeCampaignOptions opts;
  opts.assetsRoot = assetsRoot;
  opts.saveDir = saveDir;
  opts.enableAudio = false;
  opts.silentAudio = true;
  opts.smokeTest = true;
  opts.enableCutscenes = false;

  PureNativeCampaignWindow win(opts);
  win.resize(1024, 768);
  QString err;
  require(win.loadAssets(&err), "loadAssets failed: " + err.toStdString());

  // --- Arm 1: Spellbox 3-alignment tooltips + mana costs + right-click quick-unassign ---
  {
    require(win.openSpellbox(&err), "Arm 1: openSpellbox failed: " + err.toStdString());
    auto *sb = win.spellboxWidget();
    require(sb != nullptr, "Arm 1: spellboxWidget null");
    auto *item0 = sb->findChild<QPushButton *>(QStringLiteral("spellboxItem0"));
    auto *tal0 = sb->findChild<QPushButton *>(QStringLiteral("spellboxTalisman0"));
    require(item0 != nullptr && tal0 != nullptr, "Arm 1: missing spellboxItem0 or spellboxTalisman0");

    const QString shelfTip = item0->toolTip();
    require(shelfTip.contains(QStringLiteral("Law:")) &&
                shelfTip.contains(QStringLiteral("Neutral:")) &&
                shelfTip.contains(QStringLiteral("Chaos:")) &&
                shelfTip.contains(QStringLiteral("mana)")),
            "Arm 1: shelf tooltip missing 3-alignment spells or mana costs: " +
                shelfTip.toStdString());

    const auto inv = sb->inventory();
    require(!inv.items.isEmpty() && !inv.talismans.isEmpty(), "Arm 1: empty spellbox inventory");
    // Ensure slot 0 is assigned an ingredient, verify rich talisman tooltip, then right-click remove.
    const QString itemId = inv.items.front().id;
    const QString talId = inv.talismans.front().id;
    require(sb->assignItem(itemId, talId, &err),
            "Arm 1: assignItem failed: " + err.toStdString());
    const QString talTip = tal0->toolTip();
    require(talTip.contains(QStringLiteral("mana)")) &&
                talTip.contains(QStringLiteral("Ingredient:")) &&
                talTip.contains(QStringLiteral("Right-click to remove")),
            "Arm 1: slotted talisman tooltip missing mana/ingredient/remove hint: " +
                talTip.toStdString());
    require(sb->draftRequest().assignments.front().itemId == itemId,
            "Arm 1: assignment did not stick before right-click");

    sendRightClick(tal0);
    QCoreApplication::processEvents();
    require(sb->draftRequest().assignments.front().itemId.isEmpty(),
            "Arm 1: right-click on slotted talisman did not unassign ingredient");

    std::cout << "[PASS] Arm 1: Spellbox 3-alignment tooltips, mana costs, and right-click quick-unassign\n";
  }

  // --- Arm 2: Grimoire cross-chapter search, Ctrl+F, Escape-clears-search, unlocked filter ---
  {
    GrimoireWidget grim;
    grim.resize(800, 600);
    grim.show();
    require(grim.loadAssets(QString::fromStdString(assetsRoot.string()), &err),
            "Arm 2: GrimoireWidget::loadAssets failed: " + err.toStdString());
    QCoreApplication::processEvents();

    auto *search = grim.findChild<QLineEdit *>(QStringLiteral("grimoireSearch"));
    auto *entries = grim.findChild<QListWidget *>(QStringLiteral("grimoireEntries"));
    require(search != nullptr && entries != nullptr, "Arm 2: missing grimoireSearch or grimoireEntries");
    require(search->isVisible(), "Arm 2: grimoireSearch should be visible on contents page");

    // Pick a real entry from a chapter > 0 (e.g., Chapter 4 creatures or Chapter 5 spells).
    int targetChap = -1;
    int targetSec = -1;
    QString targetTitle;
    const auto &book = grim.book();
    for (int c = 1; c < book.chapters.size(); ++c) {
      if (!book.chapters[c].entries.isEmpty()) {
        targetChap = c;
        targetSec = book.chapters[c].entries.front().section;
        targetTitle = book.chapters[c].entries.front().title;
        break;
      }
    }
    require(targetChap > 0 && !targetTitle.isEmpty(), "Arm 2: no chapter>0 entry in Grimoire book");

    // Starting on chapter 0, search for the chapter>0 entry title.
    require(grim.location().chapter == 0 && grim.location().section == 0,
            "Arm 2: Grimoire did not start on chapter 0 contents");
    search->setText(targetTitle);
    QCoreApplication::processEvents();
    require(entries->count() >= 1, "Arm 2: search returned no matches for " + targetTitle.toStdString());

    // Find the exact match and activate it via Return on grimoireSearch.
    int matchRow = -1;
    for (int r = 0; r < entries->count(); ++r) {
      auto *it = entries->item(r);
      if (it && it->data(Qt::UserRole).toInt() == targetSec &&
          it->data(Qt::UserRole + 1).toInt() == targetChap) {
        matchRow = r;
        break;
      }
    }
    require(matchRow >= 0, "Arm 2: target entry not found in cross-chapter search results");
    entries->setCurrentRow(matchRow);
    emit search->returnPressed();
    QCoreApplication::processEvents();
    require(grim.location().chapter == targetChap && grim.location().section == targetSec,
            "Arm 2: activating search result did not jump to chapter " +
                std::to_string(targetChap) + " section " + std::to_string(targetSec));
    require(!search->isVisible(), "Arm 2: search bar should hide while reading an entry");

    // Ctrl+F jumps back to contents and reveals search.
    sendKey(&grim, Qt::Key_F, Qt::ControlModifier);
    QCoreApplication::processEvents();
    require(grim.location().section == 0 && search->isVisible(),
            "Arm 2: Ctrl+F did not return to contents and show grimoireSearch");

    // First Escape clears search instead of closing; second Escape emits closed().
    int closedCount = 0;
    QObject::connect(&grim, &GrimoireWidget::closed, [&] { ++closedCount; });
    search->setText(QStringLiteral("testquery"));
    QCoreApplication::processEvents();
    sendKey(search, Qt::Key_Escape);
    QCoreApplication::processEvents();
    require(search->text().isEmpty() && closedCount == 0,
            "Arm 2: first Escape should clear search without closing Grimoire");
    sendKey(search, Qt::Key_Escape);
    QCoreApplication::processEvents();
    require(closedCount == 1, "Arm 2: second Escape should close Grimoire");

    // Verify unlockedFilter_ hides locked entries even during cross-chapter search.
    QMap<QPair<int, int>, int> onlyCh0;
    onlyCh0.insert({0, 0}, 0);
    grim.setUnlockedEntries(onlyCh0, true);
    search->setText(targetTitle);
    QCoreApplication::processEvents();
    bool leaked = false;
    for (int r = 0; r < entries->count(); ++r) {
      auto *it = entries->item(r);
      if (it && it->data(Qt::UserRole + 1).toInt() == targetChap &&
          it->data(Qt::UserRole).toInt() == targetSec) {
        leaked = true;
      }
    }
    require(!leaked, "Arm 2: locked entry leaked into Grimoire search results");

    std::cout << "[PASS] Arm 2: Grimoire cross-chapter search, Ctrl+F, Escape clear, and unlocked filter\n";
  }

  // --- Arm 4: Replay Browser & Save Library live search & outcome filter ---
  {
    require(win.openReplayBrowser(&err), "Arm 4: openReplayBrowser failed");
    auto *rList = win.findChild<QListWidget *>(QStringLiteral("replayBrowserList"));
    auto *rFilter = win.findChild<QLineEdit *>(QStringLiteral("replayBrowserFilterEdit"));
    auto *rOutcome = win.findChild<QComboBox *>(QStringLiteral("replayBrowserOutcomeCombo"));
    require(rList && rFilter && rOutcome, "Arm 4: Replay Browser filter widgets missing");
    require(rList->count() == 2,
            "Arm 4: expected 2 replays in Replay Browser, got " + std::to_string(rList->count()));

    rFilter->setText(QStringLiteral("greek_defeat"));
    QCoreApplication::processEvents();
    require(rList->count() == 1, "Arm 4: replay text filter did not narrow to 1 match");
    rFilter->clear();
    QCoreApplication::processEvents();
    require(rList->count() == 2, "Arm 4: clearing replay text filter did not restore all 2 replays");

    // Outcome combo: 1 = Victory, 2 = Defeat
    rOutcome->setCurrentIndex(1);
    QCoreApplication::processEvents();
    require(rList->count() == 1, "Arm 4: Victory outcome filter expected 1 match");
    rOutcome->setCurrentIndex(2);
    QCoreApplication::processEvents();
    require(rList->count() == 1, "Arm 4: Defeat outcome filter expected 1 match");
    rOutcome->setCurrentIndex(0);
    QCoreApplication::processEvents();
    require(rList->count() == 2, "Arm 4: All Outcomes filter expected 2 matches");

    // Save Library live search
    require(win.openSaveLibrary(&err), "Arm 4: openSaveLibrary failed");
    auto *sList = win.findChild<QListWidget *>(QStringLiteral("saveLibraryList"));
    auto *sSearch = win.findChild<QLineEdit *>(QStringLiteral("saveLibrarySearchEdit"));
    require(sList && sSearch, "Arm 4: Save Library search widgets missing");
    const int totalItems = sList->count();
    require(totalItems >= 4,
            "Arm 4: expected >=4 items in Save Library, got " + std::to_string(totalItems));
    sSearch->setText(QStringLiteral("Alpha"));
    QCoreApplication::processEvents();
    require(sList->count() == 1,
            "Arm 4: Save Library search for 'Alpha' expected 1 match, got " +
                std::to_string(sList->count()));
    sSearch->clear();
    QCoreApplication::processEvents();
    require(sList->count() == totalItems,
            "Arm 4: clearing Save Library search did not restore all items");

    std::cout << "[PASS] Arm 4: Replay Browser & Save Library live search and outcome filtering\n";
  }
}
