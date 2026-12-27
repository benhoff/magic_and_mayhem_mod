#include "../gameplay-hud/minimap_widget.hpp"
#include "../gameplay-hud/native_input_router.hpp"
#include "../gameplay-hud/wizard_spell_bar.hpp"
#include "gl_viewport.hpp"
#include "native_cursor_presenter.hpp"
#include "pure_native_battle_entry.hpp"
#include "pure_native_campaign.hpp"
#include "save_game_widget.hpp"
#include <QApplication>
#include <QFile>
#include <QKeyEvent>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPushButton>
#include <QStatusBar>
#include <QTemporaryDir>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <string>

namespace {

void require(bool cond, const std::string &msg) {
  if (!cond)
    throw std::runtime_error(msg);
}

void pumpEvents(int rounds = 6) {
  for (int i = 0; i < rounds; ++i)
    QApplication::processEvents();
}

void sendKey(QWidget *target, int key, Qt::KeyboardModifiers mods = Qt::NoModifier) {
  QKeyEvent press(QEvent::KeyPress, key, mods);
  QApplication::sendEvent(target, &press);
  QKeyEvent release(QEvent::KeyRelease, key, mods);
  QApplication::sendEvent(target, &release);
  pumpEvents(4);
}

void arm1MultiResBattleChromeAndOverlays(const std::filesystem::path &install) {
  QTemporaryDir tmp;
  require(tmp.isValid(), "Arm1: temp save dir");

  PureNativeCampaignOptions opts;
  opts.assetsRoot = install;
  opts.saveDir = std::filesystem::path(tmp.path().toStdString());
  opts.enableAudio = true;
  opts.silentAudio = true;
  opts.enableCutscenes = false;

  PureNativeCampaignWindow window(opts);
  QString err;
  require(window.loadAssets(&err), "Arm1: loadAssets failed: " + err.toStdString());
  window.show();
  pumpEvents(6);

  require(window.launchRegionBattle(QStringLiteral("celtic-region-1"), 0, &err),
          "Arm1: launchRegionBattle failed: " + err.toStdString());
  QWidget *battle = window.battleWindow();
  require(battle != nullptr, "Arm1: expected embedded battle widget");
  initializeEmbeddedPureNativeBattleForTests(battle);
  pumpEvents(8);
  require(isEmbeddedPureNativeBattleReady(battle), "Arm1: battle session must initialize");

  auto *vp = battle->findChild<GlViewport *>(QStringLiteral("battlefield"));
  auto *perfHud = battle->findChild<QLabel *>(QStringLiteral("battlePerformanceHud"));
  auto *paused = battle->findChild<QLabel *>(QStringLiteral("battlePausedOverlay"));
  auto *toast = battle->findChild<QLabel *>(QStringLiteral("battleToastOverlay"));
  auto *idleBtn = battle->findChild<QPushButton *>(QStringLiteral("findIdleCreature"));
  auto *grimBtn = battle->findChild<QPushButton *>(QStringLiteral("openBattleGrimoire"));
  auto *minimap = battle->findChild<mnm::hud::MinimapWidget *>(QStringLiteral("hudMinimap"));
  auto *manaOrb = battle->findChild<mnm::hud::ManaOrbWidget *>(QStringLiteral("hudWizardManaOrb"));
  auto *confirmModal = window.confirmModalWidget();
  require(vp && perfHud && paused && toast && idleBtn && grimBtn && minimap && manaOrb &&
              confirmModal,
          "Arm1: expected battle chrome & overlay widgets");

  // Dismiss opening Hermes dialogue if active so paused banner & HUD overlays are unobstructed.
  sendKey(vp, Qt::Key_Escape);
  sendKey(vp, Qt::Key_F12);
  // Enable Performance HUD via F3.
  sendKey(battle, Qt::Key_F3);
  require(perfHud->isVisible(), "Arm1: F3 must show Performance HUD");

  struct ResCase {
    int w;
    int h;
    GlViewport::Scaling scaling;
    int expectedOrb;
    int maxMinimap;
  };
  const ResCase cases[] = {
      {800, 600, GlViewport::Scaling::Sharp, 80, 112},
      {1280, 720, GlViewport::Scaling::Smooth, 96, 168},
      {1920, 1080, GlViewport::Scaling::Integer, 96, 168},
      {1920, 1080, GlViewport::Scaling::Sharp, 96, 168},
      {800, 600, GlViewport::Scaling::Sharp, 80, 112},
  };

  for (const auto &rc : cases) {
    setEmbeddedPureNativeBattleScaling(battle, rc.scaling);
    window.resize(rc.w, rc.h);
    pumpEvents(8);

    // Trigger Ctrl+M toast so toastOverlay is visible & positioned at this resolution.
    sendKey(vp, Qt::Key_M, Qt::ControlModifier);
    pumpEvents(4);

    const QRect vpRect = vp->rect();
    const QRect imgRect = vp->imageRect().toRect();
    require(!imgRect.isEmpty() && vpRect.contains(imgRect),
            "Arm1: imageRect must be non-empty inside viewport at " + std::to_string(rc.w) + "x" +
                std::to_string(rc.h));

    require(manaOrb->width() == rc.expectedOrb && manaOrb->height() == rc.expectedOrb,
            "Arm1: ManaOrb responsive tier mismatch at " + std::to_string(rc.w) + "x" +
                std::to_string(rc.h) + " (got " + std::to_string(manaOrb->width()) + ")");
    require(minimap->width() <= rc.maxMinimap && minimap->height() <= rc.maxMinimap,
            "Arm1: Minimap responsive tier mismatch at " + std::to_string(rc.w) + "x" +
                std::to_string(rc.h) + " (got " + std::to_string(minimap->width()) + ")");

    // Performance HUD must stay inside the active imageRect (never in pillarbox void or clipped).
    const QRect perfGeo = perfHud->geometry();
    require(perfHud->isVisible() && perfGeo.left() >= imgRect.left() &&
                perfGeo.right() <= imgRect.right() && perfGeo.top() >= imgRect.top(),
            "Arm1: perfOverlay escaped imageRect at " + std::to_string(rc.w) + "x" +
                std::to_string(rc.h));

    // Toast must stay inside imageRect.
    const QRect toastGeo = toast->geometry();
    require(toast->isVisible() && toastGeo.left() >= imgRect.left() &&
                toastGeo.right() <= imgRect.right() && toastGeo.bottom() <= imgRect.bottom(),
            "Arm1: toastOverlay escaped imageRect at " + std::to_string(rc.w) + "x" +
                std::to_string(rc.h));

    // Paused banner must stay inside imageRect and never overlap right chrome.
    if (paused->isVisible()) {
      const QRect pauseGeo = paused->geometry();
      require(pauseGeo.left() >= imgRect.left() && pauseGeo.right() <= imgRect.right(),
              "Arm1: pausedOverlay escaped imageRect");
      require(!pauseGeo.intersects(perfGeo), "Arm1: pausedOverlay overlapped perfOverlay");
      if (idleBtn->isVisible()) {
        require(!pauseGeo.intersects(idleBtn->geometry()),
                "Arm1: pausedOverlay overlapped idleCreaturesButton");
      }
      if (grimBtn->isVisible()) {
        require(!pauseGeo.intersects(grimBtn->geometry()),
                "Arm1: pausedOverlay overlapped grimoireButton");
      }
    }
  }

  // Verify confirmModal stays synchronized with window rect across a resize.
  window.resize(800, 600);
  pumpEvents(4);
  if (auto *retreatBtn = battle->findChild<QPushButton *>(QStringLiteral("returnToRealm"))) {
    retreatBtn->click();
    pumpEvents(4);
    require(confirmModal->modalActive() && confirmModal->geometry() == window.rect(),
            "Arm1: confirmModal must match 800x600 window rect");
    window.resize(1600, 900);
    pumpEvents(6);
    require(confirmModal->modalActive() && confirmModal->geometry() == window.rect(),
            "Arm1: confirmModal must track resized 1600x900 window rect");
  }

  std::printf("[PASS] Arm1_MultiResBattleChromeAndOverlays\n");
}

void arm2WidescreenEdgeScrollAndCaseInsensitiveCursors(const std::filesystem::path &install) {
  QTemporaryDir tmp;
  require(tmp.isValid(), "Arm2: temp save dir");

  PureNativeCampaignOptions opts;
  opts.assetsRoot = install;
  opts.saveDir = std::filesystem::path(tmp.path().toStdString());
  opts.enableAudio = false;
  opts.enableCutscenes = false;

  PureNativeCampaignWindow window(opts);
  QString err;
  require(window.loadAssets(&err), "Arm2: loadAssets failed: " + err.toStdString());
  window.resize(1920, 1080);
  window.show();
  pumpEvents(6);

  require(window.launchRegionBattle(QStringLiteral("celtic-region-1"), 0, &err),
          "Arm2: launchRegionBattle failed: " + err.toStdString());
  QWidget *battle = window.battleWindow();
  require(battle != nullptr, "Arm2: expected embedded battle widget");
  initializeEmbeddedPureNativeBattleForTests(battle);
  pumpEvents(8);

  auto *vp = battle->findChild<GlViewport *>(QStringLiteral("battlefield"));
  auto *router = battle->findChild<mnm::hud::NativeInputRouter *>();
  require(vp && router, "Arm2: expected battlefield viewport and NativeInputRouter");

  // Dismiss opening dialogue so router is active.
  sendKey(vp, Qt::Key_Escape);
  sendKey(vp, Qt::Key_F12);
  router->setSuspended(false);
  router->setEdgeScrollingEnabled(true);
  router->setEdgeScrollMargin(14);

  const QRect img = vp->imageRect().toRect();
  require(img.left() > 40,
          "Arm2: expected horizontal pillarbox margins at 1920x1080 (img.left=" +
              std::to_string(img.left()) + ")");

  auto sendMove = [&](const QPoint &pt) {
    QMouseEvent ev(QEvent::MouseMove, QPointF(pt), QPointF(vp->mapToGlobal(pt)), Qt::NoButton,
                   Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(vp, &ev);
    pumpEvents(2);
  };

  sendMove(img.center());
  require(router->edgeScrollDirection() == std::make_pair(0, 0),
          "Arm2: center of battlefield must not edge-scroll");

  // Just inside the left & right edges of the visible 4:3 battlefield (well inside viewport->rect()):
  sendMove(QPoint(img.left() + 4, img.center().y()));
  require(router->edgeScrollDirection() == std::make_pair(-1, 0),
          "Arm2: left edge of widescreen imageRect must trigger left edge-scroll");

  sendMove(QPoint(img.right() - 4, img.center().y()));
  require(router->edgeScrollDirection() == std::make_pair(1, 0),
          "Arm2: right edge of widescreen imageRect must trigger right edge-scroll");

  // Outer physical window edge (inside pillarbox) must still scroll too:
  sendMove(QPoint(2, img.center().y()));
  require(router->edgeScrollDirection() == std::make_pair(-1, 0),
          "Arm2: outer left window edge must still trigger left edge-scroll");

  sendMove(img.center());
  require(router->edgeScrollDirection() == std::make_pair(0, 0),
          "Arm2: returning to center must stop edge-scroll");

  // 2B. Case-insensitive .cur loading on Linux (e.g. lowercase scrollupleft.cur / UPPERCASE DEFAULT.CUR).
  QTemporaryDir curTmp;
  require(curTmp.isValid(), "Arm2: temp cursor dir");
  const std::filesystem::path srcUpLeft = install / "Cursors" / "scrollUpLeft.cur";
  const std::filesystem::path srcDefault = install / "Cursors" / "default.cur";
  require(std::filesystem::is_regular_file(srcUpLeft) && std::filesystem::is_regular_file(srcDefault),
          "Arm2: expected installed Cursors/*.cur files");
  std::filesystem::copy_file(srcUpLeft,
                             std::filesystem::path(curTmp.path().toStdString()) / "scrollupleft.cur");
  std::filesystem::copy_file(srcDefault,
                             std::filesystem::path(curTmp.path().toStdString()) / "DEFAULT.CUR");

  mnm::hud::NativeCursorSet cset;
  const int loadedSet = cset.loadFromDirectory(std::filesystem::path(curTmp.path().toStdString()));
  require(loadedSet == 2 && cset.hasLoadedAsset(mnm::hud::CursorKind::scrollUpLeft) &&
              cset.hasLoadedAsset(mnm::hud::CursorKind::normal),
          "Arm2: NativeCursorSet must load case-mismatched .cur filenames on Linux");

  NativeCursorPresenter presenter;
  const int loadedPres = presenter.loadFromDirectory(curTmp.path());
  require(loadedPres == 2 && presenter.hasLoadedAsset(10u) && presenter.hasLoadedAsset(16u),
          "Arm2: NativeCursorPresenter must load case-mismatched .cur filenames on Linux");

  std::printf("[PASS] Arm2_WidescreenEdgeScrollAndCaseInsensitiveCursors\n");
}

void arm3SaveSlotUxSingleConfirmSortAndCorruptNotice(const std::filesystem::path &install) {
  QTemporaryDir tmp;
  require(tmp.isValid(), "Arm3: temp save dir");
  const std::filesystem::path saveDir(tmp.path().toStdString());

  const auto regions = mnm::shell::discoverCampaignRegions(install);
  const auto manaRules = mnm::shell::loadPe32ManaSystemRulesFromAssets(install);

  auto older = mnm::shell::createNewPureNativeCampaign(regions, manaRules);
  older.wizardName = QStringLiteral("Alpha");
  older.savedTimestampUtc = QStringLiteral("2026-01-15T09:30:00Z");
  require(mnm::shell::savePureNativeCampaign(saveDir, QStringLiteral("aaa-older"), older),
          "Arm3: save older campaign");

  auto newer = mnm::shell::createNewPureNativeCampaign(regions, manaRules);
  newer.wizardName = QStringLiteral("Zeta");
  newer.savedTimestampUtc = QStringLiteral("2026-12-26T20:15:00Z");
  require(mnm::shell::savePureNativeCampaign(saveDir, QStringLiteral("zzz-newer"), newer),
          "Arm3: save newer campaign");

  {
    QFile bad(tmp.filePath(QStringLiteral("corrupt-slot.json")));
    require(bad.open(QIODevice::WriteOnly), "Arm3: write corrupt save");
    bad.write("{not valid json!!!");
  }

  std::size_t corruptSkipped = 0u;
  const auto entries = mnm::shell::listPureNativeCampaignSaves(saveDir, &corruptSkipped);
  require(corruptSkipped == 1u, "Arm3: corruptSkipped must report 1 unreadable save");
  require(entries.size() == 2u, "Arm3: expected 2 valid saves");
  require(entries[0].id == QStringLiteral("zzz-newer") &&
              entries[1].id == QStringLiteral("aaa-older"),
          "Arm3: saves must be sorted newest-first by savedTimestampUtc");
  require(entries[0].summary.contains(QStringLiteral("Saved: 2026-12-26 20:15 UTC")),
          "Arm3: save summary must include human-readable UTC timestamp");

  PureNativeCampaignOptions opts;
  opts.assetsRoot = install;
  opts.saveDir = saveDir;
  opts.enableAudio = true;
  opts.silentAudio = true;
  opts.enableCutscenes = false;

  PureNativeCampaignWindow window(opts);
  QString err;
  require(window.loadAssets(&err), "Arm3: loadAssets failed: " + err.toStdString());
  window.show();
  pumpEvents(6);

  require(window.openLoadGame(&err), "Arm3: openLoadGame failed: " + err.toStdString());
  pumpEvents(4);
  require(window.statusBar()->currentMessage().contains(
              QStringLiteral("1 unreadable save file(s) skipped")),
          "Arm3: Load Game status bar must notify player of skipped corrupt save");

  require(window.openSaveGame(&err), "Arm3: openSaveGame failed: " + err.toStdString());
  pumpEvents(4);
  auto *saveWidget = window.saveGameWidget();
  require(saveWidget != nullptr, "Arm3: expected SaveGameWidget");
  auto *saveBtn = saveWidget->findChild<QPushButton *>(QStringLiteral("saveGameSave"));
  auto *delBtn = saveWidget->findChild<QPushButton *>(QStringLiteral("saveGameDelete"));
  require(saveBtn && delBtn && saveBtn->isEnabled() && delBtn->isEnabled(),
          "Arm3: expected enabled Save & Delete buttons on selected save");

  // Click REAL Save button on existing slot -> ZERO QMessageBox, ONE NativeConfirmModal.
  saveBtn->click();
  pumpEvents(4);
  require(saveWidget->findChildren<QMessageBox *>().isEmpty(),
          "Arm3: Save overwrite must NOT pop an unstyled QMessageBox");
  require(window.confirmModalWidget() && window.confirmModalWidget()->modalActive(),
          "Arm3: Save overwrite must open single NativeConfirmModal");

  auto *modalYes =
      window.confirmModalWidget()->findChild<QPushButton *>(QStringLiteral("nativeModalButton0"));
  require(modalYes != nullptr, "Arm3: expected modal Yes button");
  modalYes->click();
  pumpEvents(6);
  require(!window.confirmModalWidget()->modalActive(),
          "Arm3: Confirming overwrite must dismiss modal without double confirmation");

  // Click REAL Delete button -> ZERO QMessageBox, ONE NativeConfirmModal.
  require(window.openSaveGame(&err), "Arm3: reopen SaveGame for delete test");
  pumpEvents(4);
  delBtn = window.saveGameWidget()->findChild<QPushButton *>(QStringLiteral("saveGameDelete"));
  require(delBtn && delBtn->isEnabled(), "Arm3: expected enabled Delete button");
  delBtn->click();
  pumpEvents(4);
  require(window.saveGameWidget()->findChildren<QMessageBox *>().isEmpty(),
          "Arm3: Save delete must NOT pop an unstyled QMessageBox");
  require(window.confirmModalWidget() && window.confirmModalWidget()->modalActive(),
          "Arm3: Save delete must open single NativeConfirmModal");

  modalYes =
      window.confirmModalWidget()->findChild<QPushButton *>(QStringLiteral("nativeModalButton0"));
  modalYes->click();
  pumpEvents(6);
  require(!window.confirmModalWidget()->modalActive(),
          "Arm3: Confirming delete must dismiss modal cleanly");
  require(mnm::shell::listPureNativeCampaignSaves(saveDir).size() == 1u,
          "Arm3: deleting selected save must leave 1 valid save");

  std::printf("[PASS] Arm3_SaveSlotUxSingleConfirmSortAndCorruptNotice\n");
}

void arm4EmbeddedBattleMuteSyncAndDuckingReset(const std::filesystem::path &install) {
  QTemporaryDir tmp;
  require(tmp.isValid(), "Arm4: temp save dir");

  PureNativeCampaignOptions opts;
  opts.assetsRoot = install;
  opts.saveDir = std::filesystem::path(tmp.path().toStdString());
  opts.enableAudio = true;
  opts.silentAudio = true;
  opts.enableCutscenes = false;

  PureNativeCampaignWindow window(opts);
  QString err;
  require(window.loadAssets(&err), "Arm4: loadAssets failed: " + err.toStdString());
  window.show();
  pumpEvents(6);

  require(window.campaignMusic() != nullptr && !window.campaignMusic()->muted(),
          "Arm4: campaign music should start unmuted");

  require(window.launchRegionBattle(QStringLiteral("celtic-region-1"), 0, &err),
          "Arm4: launchRegionBattle failed: " + err.toStdString());
  QWidget *battle = window.battleWindow();
  require(battle != nullptr, "Arm4: expected embedded battle widget");
  initializeEmbeddedPureNativeBattleForTests(battle);
  pumpEvents(6);

  auto *vp = battle->findChild<GlViewport *>(QStringLiteral("battlefield"));
  auto *sfxBtn = battle->findChild<QPushButton *>(QStringLiteral("audioToggle"));
  auto *musicBtn = window.findChild<QPushButton *>(QStringLiteral("campaignMusicToggle"));
  require(vp && sfxBtn && musicBtn && musicBtn->isChecked(),
          "Arm4: expected viewport, audioToggle, and checked campaignMusicToggle before mute");

  // Dismiss opening dialogue if present.
  sendKey(vp, Qt::Key_Escape);
  sendKey(vp, Qt::Key_F12);

  // Real Ctrl+M shortcut inside embedded battle must mute BOTH SFX and campaign music!
  sendKey(vp, Qt::Key_M, Qt::ControlModifier);
  require(!sfxBtn->isChecked() && window.campaignMusic()->muted() && !musicBtn->isChecked() &&
              musicBtn->text() == QStringLiteral("Music Off"),
          "Arm4: embedded Ctrl+M must mute both battle SFX and campaign music");

  // Second Ctrl+M must unmute both cleanly.
  sendKey(vp, Qt::Key_M, Qt::ControlModifier);
  require(sfxBtn->isChecked() && !window.campaignMusic()->muted() && musicBtn->isChecked() &&
              musicBtn->text() == QStringLiteral("Music On"),
          "Arm4: second embedded Ctrl+M must unmute both battle SFX and campaign music");

  // Launch a fresh battle where opening Hermes dialogue ducks music, then leave directly to
  // Realm Viewer without dismissing dialogue -> teardownActiveBattle must clear ducking!
  require(window.launchRegionBattle(QStringLiteral("celtic-region-1"), 0, &err),
          "Arm4: second launchRegionBattle failed: " + err.toStdString());
  initializeEmbeddedPureNativeBattleForTests(window.battleWindow());
  pumpEvents(6);
  require(window.campaignMusic()->ducked(),
          "Arm4: opening Hermes dialogue must duck campaign music");
  require(window.openRealmViewer(&err), "Arm4: openRealmViewer failed: " + err.toStdString());
  pumpEvents(4);
  require(!window.campaignMusic()->ducked(),
          "Arm4: music ducking must reset cleanly on battle teardown");

  std::printf("[PASS] Arm4_EmbeddedBattleMuteSyncAndDuckingReset\n");
}

} // namespace

int main(int argc, char **argv) {
  QApplication app(argc, argv);
  const std::filesystem::path install =
      argc > 1 ? std::filesystem::path(argv[1]) : std::filesystem::path("working/game-clean");

  try {
    arm1MultiResBattleChromeAndOverlays(install);
    arm2WidescreenEdgeScrollAndCaseInsensitiveCursors(install);
    arm3SaveSlotUxSingleConfirmSortAndCorruptNotice(install);
    arm4EmbeddedBattleMuteSyncAndDuckingReset(install);
  } catch (const std::exception &e) {
    std::fprintf(stderr, "[FAIL] native-sp-multires-ux-test: %s\n", e.what());
    return 1;
  }
  std::printf("native-sp-multires-ux-test: ALL 4 ARMS PASSED\n");
  return 0;
}
