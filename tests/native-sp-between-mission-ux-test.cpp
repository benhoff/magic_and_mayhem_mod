#include "pure_native_battle.hpp"
#include "../apps/gameplay-hud/wizard_spell_bar.hpp"
#include "../game/persistence/battle_replay.hpp"
#include <QApplication>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPushButton>
#include <QSurfaceFormat>
#include <QTemporaryDir>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

namespace fs = std::filesystem;

void runBetweenMissionCampaignArms(const fs::path &assetsRoot,
                                   const fs::path &victoryReplayPath,
                                   const fs::path &defeatReplayPath);

namespace {

void require(bool cond, const std::string &msg) {
  if (!cond)
    throw std::runtime_error("FAIL: " + msg);
}

void pumpEvents(int ms = 25) {
  QElapsedTimer t;
  t.start();
  while (t.elapsed() < ms)
    QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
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

int main(int argc, char **argv) {
  QSurfaceFormat fmt;
  fmt.setRenderableType(QSurfaceFormat::OpenGL);
  fmt.setVersion(3, 3);
  fmt.setProfile(QSurfaceFormat::CoreProfile);
  QSurfaceFormat::setDefaultFormat(fmt);

  QApplication app(argc, argv);
  const fs::path assetsRoot =
      argc > 1 ? fs::path(argv[1]) : fs::path("working/game-clean");
  if (!fs::is_directory(assetsRoot)) {
    std::cerr << "Assets directory not found: " << assetsRoot << "\n";
    return 2;
  }

  try {
    QTemporaryDir replayTmp;
    require(replayTmp.isValid(), "QTemporaryDir failed");
    const fs::path replayDir(replayTmp.path().toStdString());
    const fs::path liveReplayPath = replayDir / "scrub_test.mnr";
    const fs::path victoryReplayPath = replayDir / "victory.mnr";
    const fs::path defeatReplayPath = replayDir / "defeat.mnr";

    // Launch real M1 OpenGL PureNativeBattleWindow for Arms 3 & 5 (and generate real .mnr files).
    PureNativeBattleOptions opts;
    opts.assetsRoot = assetsRoot;
    opts.mode = mnm::encounter::BattleMode::roster;
    opts.commander = true;
    opts.enableAudio = false;
    opts.silentAudio = true;
    opts.smokeTest = false;
    opts.seed = 17;
    opts.startingManaOverride = 10;
    opts.fullSpellbookOverride = true;
    opts.scaling = GlViewport::Scaling::Sharp;

    PureNativeBattleWindow win(opts);
    win.resize(1280, 900);
    win.show();
    win.initializeForTests();
    for (int i = 0; i < 60 && !win.isSessionReady(); ++i)
      pumpEvents(25);
    require(win.isSessionReady(), "PureNativeBattleWindow failed to initialize");
    win.pauseBattle();
    pumpEvents(30);

    // --- Arm 3: Right-click any battle spell button (including disabled!) -> context Grimoire ---
    {
      auto *spellBar = win.hud().findChild<mnm::hud::WizardSpellBar *>();
      require(spellBar != nullptr, "Arm 3: WizardSpellBar missing");
      const auto &spells = win.lastHudSnapshot().wizard.spells;
      QPushButton *targetBtn = nullptr;
      QPushButton *disabledBtn = nullptr;
      for (const auto &sp : spells) {
        if (sp.isItem || !sp.visible)
          continue;
        auto *btn = spellBar->spellButton(sp.spellId);
        if (!btn)
          continue;
        if (!targetBtn)
          targetBtn = btn;
        if (!btn->isEnabled() && !disabledBtn)
          disabledBtn = btn;
      }
      QPushButton *inspectBtn = disabledBtn ? disabledBtn : targetBtn;
      require(inspectBtn != nullptr, "Arm 3: no spell button found on WizardSpellBar");
      require(inspectBtn->toolTip().contains(QStringLiteral("Right-click to view in Grimoire")),
              "Arm 3: spell tooltip missing Grimoire right-click hint: " +
                  inspectBtn->toolTip().toStdString());
      require(!win.isGrimoireOverlayVisible(), "Arm 3: Grimoire should start hidden");

      sendRightClick(inspectBtn);
      pumpEvents(30);
      require(win.isGrimoireOverlayVisible() && win.grimoireOverlay() != nullptr,
              "Arm 3: right-clicking spell button did not open Grimoire overlay");
      require(win.grimoireOverlay()->location().section > 0,
              "Arm 3: Grimoire overlay did not jump to the spell/creature entry (section==0)");
      win.setGrimoireOverlayVisible(false);
      pumpEvents(20);
      require(!win.isGrimoireOverlayVisible(), "Arm 3: Grimoire overlay did not close");

      std::cout << "[PASS] Arm 3: Battle HUD right-click spell button -> context Grimoire jump ("
                << (disabledBtn ? "tested on disabled low-mana spell" : "tested on spell button")
                << ", ch=" << win.grimoireOverlay()->location().chapter
                << " sec=" << win.grimoireOverlay()->location().section << ")\n";
    }

    // Record 120 ticks (6 seconds at 20 Hz) and write live + Victory/Defeat .mnr replays.
    win.stepSimulationTicksForTests(120);
    pumpEvents(20);
    QString err;
    require(win.saveReplayTo(liveReplayPath, &err),
            "saveReplayTo failed: " + err.toStdString());
    {
      const auto vRes = win.replayController().saveRecordingTo(
          victoryReplayPath, *win.session(), mnm::game::ReplayOutcome::victory, true);
      const auto dRes = win.replayController().saveRecordingTo(
          defeatReplayPath, *win.session(), mnm::game::ReplayOutcome::defeat, true);
      require(vRes.durable && dRes.durable, "failed to save victory/defeat replays for Arm 4");
    }

    // --- Arm 5: Replay Viewer keyboard scrubbing (., ,, Shift+Right/Left, J/K/L, Home, End) ---
    {
      require(win.loadReplayFrom(liveReplayPath, &err),
              "Arm 5: loadReplayFrom failed: " + err.toStdString());
      pumpEvents(30);
      require(win.isReplayMode(), "Arm 5: window not in replay mode");
      require(win.session()->tick() == 0u, "Arm 5: replay should start at tick 0");
      const std::uint32_t fin = win.replayController().finalTick();
      require(fin >= 120u, "Arm 5: expected replay length >= 120 ticks, got " + std::to_string(fin));

      // '.' advances +1 tick (must NOT be eaten by NativeInputRouter camera rotation!).
      sendKey(&win, Qt::Key_Period);
      pumpEvents(20);
      require(win.session()->tick() == 1u,
              "Arm 5: Period key expected tick 1, got " + std::to_string(win.session()->tick()));

      // Shift+Right jumps +5s (+100 ticks -> 101).
      sendKey(&win, Qt::Key_Right, Qt::ShiftModifier);
      pumpEvents(20);
      require(win.session()->tick() == 101u,
              "Arm 5: Shift+Right expected tick 101, got " +
                  std::to_string(win.session()->tick()));

      // 'J' jumps -5s (-100 ticks -> 1).
      sendKey(&win, Qt::Key_J);
      pumpEvents(20);
      require(win.session()->tick() == 1u,
              "Arm 5: J key expected tick 1, got " + std::to_string(win.session()->tick()));

      // 'End' jumps to finalTick.
      sendKey(&win, Qt::Key_End);
      pumpEvents(20);
      require(win.session()->tick() == fin,
              "Arm 5: End key expected tick " + std::to_string(fin) + ", got " +
                  std::to_string(win.session()->tick()));

      // ',' jumps -1s (-20 ticks).
      sendKey(&win, Qt::Key_Comma);
      pumpEvents(20);
      require(win.session()->tick() == fin - 20u,
              "Arm 5: Comma key expected tick " + std::to_string(fin - 20u) + ", got " +
                  std::to_string(win.session()->tick()));

      // 'Home' jumps back to tick 0.
      sendKey(&win, Qt::Key_Home);
      pumpEvents(20);
      require(win.session()->tick() == 0u,
              "Arm 5: Home key expected tick 0, got " + std::to_string(win.session()->tick()));

      // 'L' jumps +5s (+100 ticks -> 100), then Shift+Left jumps -5s (-> 0).
      sendKey(&win, Qt::Key_L);
      pumpEvents(20);
      require(win.session()->tick() == 100u,
              "Arm 5: L key expected tick 100, got " + std::to_string(win.session()->tick()));
      sendKey(&win, Qt::Key_Left, Qt::ShiftModifier);
      pumpEvents(20);
      require(win.session()->tick() == 0u,
              "Arm 5: Shift+Left expected tick 0, got " + std::to_string(win.session()->tick()));

      // 'K' toggles play/pause.
      require(!win.isBattleRunning(), "Arm 5: replay should be paused before K");
      sendKey(&win, Qt::Key_K);
      pumpEvents(20);
      require(win.isBattleRunning(), "Arm 5: K key did not start replay playback");
      sendKey(&win, Qt::Key_K);
      pumpEvents(20);
      require(!win.isBattleRunning(), "Arm 5: second K key did not pause replay playback");

      std::cout << "[PASS] Arm 5: Replay Viewer keyboard scrubbing (., ,, Shift+Left/Right, J/K/L, Home, End)\n";
    }

    // Arms 1, 2, 4 (Spellbox, Grimoire search, Replay Browser & Save Library filters).
    runBetweenMissionCampaignArms(assetsRoot, victoryReplayPath, defeatReplayPath);
  } catch (const std::exception &e) {
    std::cerr << e.what() << "\n";
    return 1;
  }

  std::cout << "ALL 5 BETWEEN-MISSION UX ARMS PASSED\n";
  return 0;
}
