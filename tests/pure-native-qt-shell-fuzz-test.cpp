#include "../apps/qt-shell/pure_native_battle.hpp"
#include "../apps/scene-session/encounter_scene.hpp"
#ifndef signals
#define signals Q_SIGNALS
#endif
#include "../apps/qt-shell/pure_native_campaign.hpp"

#include <QApplication>
#include <QMouseEvent>
#include <QResizeEvent>
#include <QSurfaceFormat>
#include <QTemporaryDir>
#include <QTest>
#include <QWheelEvent>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace fs = std::filesystem;
using namespace mnm;

struct SplitMix32 {
  std::uint32_t state;
  explicit SplitMix32(std::uint32_t seed) : state(seed ? seed : 0x9e3779b9u) {}
  std::uint32_t next() {
    std::uint32_t z = (state += 0x9e3779b9u);
    z = (z ^ (z >> 16)) * 0x85ebca6bu;
    z = (z ^ (z >> 13)) * 0xc2b2ae35u;
    return z ^ (z >> 16);
  }
  std::uint32_t range(std::uint32_t n) { return n ? (next() % n) : 0u; }
};

void require(bool cond, const std::string &msg) {
  if (!cond)
    throw std::runtime_error(msg);
}

void pump(int iterations = 3) {
  for (int i = 0; i < iterations; ++i)
    QApplication::processEvents();
}

void closeAllBattleModals(PureNativeBattleWindow &win) {
  if (auto *cm = win.confirmModalWidget(); cm && cm->isVisible()) {
    QTest::keyClick(cm, Qt::Key_Escape);
    pump(2);
  }
  if (auto *pref = win.preferencesWidget(); pref && pref->isVisible()) {
    Q_EMIT pref->cancelled();
    pump(2);
  }
  if (auto *mm = win.miniMenuWidget(); mm && mm->isVisible()) {
    win.closeInBattleMenu();
    pump(2);
  }
  if (auto *dlg = win.dialogueCardWidget(); dlg && dlg->isVisible()) {
    (void)win.acknowledgeActiveMissionDialogue(true);
    win.clearDialogueCard();
    pump(2);
  }
}

void verifyBattleWindowInvariants(const PureNativeBattleWindow &win, const std::string &ctx) {
  require(win.isSessionReady() && win.session() != nullptr, ctx + ": session not ready");
  const auto *sess = win.session();
  const auto &hud = win.lastHudSnapshot();
  require(hud.wizard.maxHealth > 0u && hud.wizard.health <= hud.wizard.maxHealth * 4u,
          ctx + ": corrupt wizard health in HUD snapshot");
  require(hud.wizard.maxMana > 0u && hud.wizard.mana <= hud.wizard.maxMana * 4u,
          ctx + ": corrupt wizard mana in HUD snapshot");

  // Every selected member must still be a valid selectable identity (no dangling selection handles).
  for (const auto &id : win.members()) {
    require(sess->selectable(id),
            ctx + ": dangling non-selectable identity in members() slot=" +
                std::to_string(id.slot));
  }

  // Viewport geometry must stay sane.
  const QSize vpSz = win.viewport().size();
  require(vpSz.width() > 0 && vpSz.height() > 0, ctx + ": degenerate viewport size");

  // Minimap camera viewport projection must remain finite (no NaN/Inf after zoom/pan/rotate/resize).
  const QRectF camRect = hud.minimap.cameraViewportCells;
  require(std::isfinite(camRect.x()) && std::isfinite(camRect.y()) &&
              std::isfinite(camRect.width()) && std::isfinite(camRect.height()),
          ctx + ": non-finite camera viewport projection");
}

void sendViewportMouseClick(PureNativeBattleWindow &win, Qt::MouseButton btn,
                            const QPoint &pos, Qt::KeyboardModifiers mods = Qt::NoModifier) {
  QTest::mouseMove(&win.viewport(), pos);
  QTest::mouseClick(&win.viewport(), btn, mods, pos);
}

void sendViewportDragBox(PureNativeBattleWindow &win, const QPoint &a, const QPoint &b) {
  QTest::mousePress(&win.viewport(), Qt::LeftButton, Qt::NoModifier, a);
  QTest::mouseMove(&win.viewport(), QPoint((a.x() + b.x()) / 2, (a.y() + b.y()) / 2));
  QTest::mouseMove(&win.viewport(), b);
  QTest::mouseRelease(&win.viewport(), Qt::LeftButton, Qt::NoModifier, b);
}

struct ArmAStats {
  unsigned actions = 0;
  unsigned quickSaves = 0;
  unsigned quickLoads = 0;
  unsigned spellsTriggered = 0;
  unsigned overlayToggles = 0;
  unsigned resizes = 0;
};

// Arm A: PureNativeBattleWindow raw mouse/key/hotkey/overlay/control-group/quick-save storm.
ArmAStats runArmABattleInputOverlayStorm(const fs::path &install, const fs::path &tmpRoot,
                                         std::uint32_t seed, unsigned totalActions) {
  SplitMix32 rng(seed ^ 0xA11CE001u);
  ArmAStats stats{};

  struct ScenarioArm {
    std::string label;
    bool campaignMission;
    std::string realm;
    int regionId;
  };
  const std::vector<ScenarioArm> scenarios{
      {"CelticR1_Mission", true, "Celtic", 1},
      {"CelticR2_Mission", true, "Celtic", 2},
      {"Skirmish_Roster", false, "", 0},
  };

  for (const auto &sc : scenarios) {
    PureNativeBattleOptions opts;
    opts.assetsRoot = install;
    opts.seed = seed + (sc.campaignMission ? std::uint32_t(sc.regionId * 13) : 99u);
    opts.enableAudio = true;
    opts.silentAudio = true;
    opts.checkpointDir = tmpRoot / ("armA_" + sc.label);
    fs::create_directories(*opts.checkpointDir);

    if (sc.campaignMission) {
      opts.mission.enabled = true;
      opts.mission.realm = sc.realm;
      opts.mission.regionId = sc.regionId;
      opts.mission.difficulty = 1;
    } else {
      opts.mode = encounter::BattleMode::roster;
      opts.summonRoster = {1u, 3u, 6u, 11u};
    }

    PureNativeBattleWindow win(opts);
    win.resize(1024, 700);
    win.show();
    win.initializeForTests();
    pump(4);
    verifyBattleWindowInvariants(win, sc.label + "@init");

    // Seed an interactive world object & door on campaign missions so clicks/activations hit them.
    if (sc.campaignMission) {
      win.grantMissionItem(16); // Hand of Glory
      win.grantMissionItem(51); // Door Key
      const auto &c = win.session()->committed();
      if (!c.world.creatures.empty()) {
        const auto p = c.world.creatures[0].ai.position;
        command_session::NativeWorldObject obj{};
        obj.active = true;
        obj.objectType = 16u;
        obj.position = {p.x + 1, p.y, p.z};
        (void)win.spawnWorldObject(obj);

        game::DoorInstance door{};
        door.name = "FuzzGate";
        door.minCorner = {p.x + 2, p.y, p.z};
        door.maxCorner = {p.x + 2, p.y, p.z};
        door.state = game::DoorState::closed;
        door.lockMode = game::DoorLockMode::keyObject;
        door.requiredObjectNum = 51;
        (void)win.spawnDoor(door);
      }
      pump(2);
    }

    bool hasQuickSave = false;
    std::uint32_t savedTick = 0;
    const unsigned perScenarioActions = std::max(40u, totalActions / unsigned(scenarios.size()));

    for (unsigned step = 1; step <= perScenarioActions; ++step) {
      const std::string ctx = sc.label + " step=" + std::to_string(step);
      const QSize vpSz = win.viewport().size();
      const auto randViewportPt = [&]() -> QPoint {
        const int w = std::max(20, vpSz.width());
        const int h = std::max(20, vpSz.height());
        return QPoint(int(rng.range(unsigned(w))), int(rng.range(unsigned(h))));
      };

      const unsigned op = rng.range(18u);
      switch (op) {
      case 0: // Step 1..4 simulation ticks
        win.stepSimulationTicksForTests(int(1u + rng.range(4u)));
        break;
      case 1: // Left click (select or cancel aim), sometimes with Shift
        sendViewportMouseClick(win, Qt::LeftButton, randViewportPt(),
                               (rng.range(3u) == 0u) ? Qt::ShiftModifier : Qt::NoModifier);
        break;
      case 2: // Double-click on viewport
        QTest::mouseDClick(&win.viewport(), Qt::LeftButton, Qt::NoModifier, randViewportPt());
        break;
      case 3: // Drag box-select (including degenerate/reverse rects)
        sendViewportDragBox(win, randViewportPt(), randViewportPt());
        break;
      case 4: // Right click (move / attack / cast / interact), sometimes Shift-queued
        sendViewportMouseClick(win, Qt::RightButton, randViewportPt(),
                               (rng.range(3u) == 0u) ? Qt::ShiftModifier : Qt::NoModifier);
        break;
      case 5: { // Trigger a learned spell or inventory slot (plus occasional invalid spell ID)
        const auto &learned = win.lastHudSnapshot().wizard.spells;
        unsigned spellId = 0;
        const unsigned sub = rng.range(5u);
        if (sub < 3u && !learned.empty()) {
          spellId = learned[rng.range(unsigned(learned.size()))].spellId;
        } else if (sub == 3u) {
          spellId = hud::kHudInventorySlotBase + rng.range(4u);
        } else {
          spellId = 999u; // out-of-range resilience probe
        }
        win.triggerSpellForTests(spellId);
        ++stats.spellsTriggered;
        // Half the time immediately aim-click right button on viewport.
        if (rng.range(2u) == 0u)
          sendViewportMouseClick(win, Qt::RightButton, randViewportPt());
        break;
      }
      case 6: { // Raw keyboard shortcut burst
        static constexpr std::array<Qt::Key, 12> kKeys{{
            Qt::Key_Escape, Qt::Key_Space, Qt::Key_Tab, Qt::Key_H, Qt::Key_R,
            Qt::Key_1, Qt::Key_2, Qt::Key_3, Qt::Key_Left, Qt::Key_Right,
            Qt::Key_Up, Qt::Key_Down,
        }};
        const Qt::Key key = kKeys[rng.range(unsigned(kKeys.size()))];
        const Qt::KeyboardModifiers mod =
            (key == Qt::Key_1 || key == Qt::Key_2 || key == Qt::Key_3) && rng.range(2u) == 0u
                ? Qt::ControlModifier
                : Qt::NoModifier;
        QTest::keyClick(&win, key, mod);
        break;
      }
      case 7: // Control groups + idle creature cycle + focus wizard
        if (rng.range(2u) == 0u)
          win.assignControlGroup(int(1u + rng.range(4u)), rng.range(2u) == 0u);
        else
          win.recallControlGroup(int(1u + rng.range(4u)), rng.range(2u) == 0u);
        if (rng.range(2u) == 0u)
          win.cycleIdleCreature();
        if (rng.range(3u) == 0u)
          (void)win.focusPlayerWizard();
        break;
      case 8: // Camera rotation + roof removal + commander + performance HUD toggles
        win.rotateCamera(rng.range(2u) == 0u);
        if (rng.range(2u) == 0u)
          win.toggleRoofRemoval();
        if (rng.range(3u) == 0u)
          win.setCommander(rng.range(2u) == 0u);
        if (rng.range(3u) == 0u)
          win.setPerformanceHudVisible(!win.isPerformanceHudVisible());
        break;
      case 9: { // Mouse wheel zoom in/out
        const QPoint pt = randViewportPt();
        const int delta = (rng.range(2u) == 0u) ? 120 : -120;
        QWheelEvent ev(QPointF(pt), win.viewport().mapToGlobal(pt), QPoint(0, 0),
                       QPoint(0, delta), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(&win.viewport(), &ev);
        break;
      }
      case 10: { // Overlay storm: MiniMenu open -> Preferences -> close
        win.openInBattleMenu();
        pump(2);
        if (auto *mm = win.miniMenuWidget(); mm && mm->isVisible()) {
          if (rng.range(2u) == 0u) {
            Q_EMIT mm->actionRequested(MiniMenuWidget::Action::Preferences);
            pump(2);
            if (auto *pref = win.preferencesWidget(); pref && pref->isVisible()) {
              if (rng.range(2u) == 0u)
                Q_EMIT pref->settingsApplied(win.preferences());
              else
                Q_EMIT pref->cancelled();
              pump(2);
            }
          }
          win.closeInBattleMenu();
        }
        ++stats.overlayToggles;
        break;
      }
      case 11: { // ConfirmModal open -> Yes / No / Escape
        bool confirmed = false;
        win.requestConfirm(QStringLiteral("Fuzz confirm?"), QStringLiteral("Yes"),
                           QStringLiteral("No"), [&]() { confirmed = true; });
        pump(2);
        if (auto *cm = win.confirmModalWidget(); cm && cm->isVisible()) {
          const unsigned choice = rng.range(3u);
          if (choice == 0u) {
            QTest::keyClick(cm, Qt::Key_Return);
          } else if (choice == 1u) {
            QTest::keyClick(cm, Qt::Key_Escape);
          } else {
            QTest::keyClick(cm, Qt::Key_N);
          }
          pump(2);
        }
        (void)confirmed;
        ++stats.overlayToggles;
        break;
      }
      case 12: { // Dialogue card show / acknowledge / clear
        if (rng.range(2u) == 0u) {
          HudDialogueCardSnapshot card;
          card.active = true;
          card.eventId = 9000u + step;
          card.heading = QStringLiteral("Hermes");
          card.body = QStringLiteral("Fuzz dialogue modal check.");
          win.showDialogueCard(card);
          pump(2);
        }
        if (rng.range(3u) != 0u) {
          (void)win.acknowledgeActiveMissionDialogue(rng.range(2u) == 0u);
          win.clearDialogueCard();
          pump(2);
        }
        ++stats.overlayToggles;
        break;
      }
      case 13: { // Window resize storm
        static constexpr std::array<std::pair<int, int>, 5> kSizes{{
            {640, 480}, {800, 600}, {1024, 700}, {1280, 720}, {1440, 900},
        }};
        const auto [w, h] = kSizes[rng.range(unsigned(kSizes.size()))];
        win.resize(w, h);
        ++stats.resizes;
        break;
      }
      case 14: { // Quick-save mid-action (even while aiming or with overlays!)
        QString err;
        const std::uint32_t tickBefore = win.session()->tick();
        if (win.quickSaveCheckpoint(&err)) {
          hasQuickSave = true;
          savedTick = tickBefore;
          ++stats.quickSaves;
        }
        break;
      }
      case 15: { // Quick-load back to last quick-save and verify tick + clean invariants!
        if (hasQuickSave) {
          QString err;
          require(win.quickLoadCheckpoint(&err),
                  ctx + ": quickLoadCheckpoint failed: " + err.toStdString());
          pump(2);
          require(win.session()->tick() == savedTick,
                  ctx + ": quickLoadCheckpoint tick mismatch (expected " +
                      std::to_string(savedTick) + ", got " +
                      std::to_string(win.session()->tick()) + ")");
          ++stats.quickLoads;
        }
        break;
      }
      case 16: // Pause / resume toggling
        if (win.isBattleRunning())
          win.pauseBattle();
        else
          win.resumeBattle();
        break;
      case 17: // Out-of-bounds / negative / edge hover + click resilience
        sendViewportMouseClick(win, Qt::LeftButton, QPoint(-5, -5));
        sendViewportMouseClick(win, Qt::RightButton, QPoint(vpSz.width() + 20, vpSz.height() + 20));
        break;
      }

      pump(2);
      ++stats.actions;
      verifyBattleWindowInvariants(win, ctx);

      // Periodically close all modals and assert inputRouter is NOT stuck suspended!
      if (step % 15u == 0u) {
        closeAllBattleModals(win);
        if (win.inputRouter().isSuspended()) {
          std::ostringstream d;
          d << ctx << ": inputRouter stuck suspended after closing all modals"
            << " cmVis=" << (win.confirmModalWidget() && win.confirmModalWidget()->isVisible())
            << " cmAct=" << (win.confirmModalWidget() && win.confirmModalWidget()->modalActive())
            << " mmVis=" << (win.miniMenuWidget() && !win.miniMenuWidget()->isHidden())
            << " prefVis=" << (win.preferencesWidget() && !win.preferencesWidget()->isHidden())
            << " dlgVis=" << (win.dialogueCardWidget() && win.dialogueCardWidget()->isVisible())
            << " dlgEv=" << (win.dialogueCardWidget() ? win.dialogueCardWidget()->activeEventId() : 0u);
          throw std::runtime_error(d.str());
        }
      }
    }

    // Final modal-clear and quick-save/load verification.
    closeAllBattleModals(win);
    require(!win.inputRouter().isSuspended(), sc.label + ": stuck inputRouter at end");
    {
      QString err;
      const std::uint32_t t = win.session()->tick();
      require(win.quickSaveCheckpoint(&err),
              sc.label + ": final quickSave failed: " + err.toStdString());
      win.stepSimulationTicksForTests(5);
      require(win.quickLoadCheckpoint(&err),
              sc.label + ": final quickLoad failed: " + err.toStdString());
      require(win.session()->tick() == t, sc.label + ": final quickLoad tick mismatch");
      ++stats.quickSaves;
      ++stats.quickLoads;
    }
    win.close();
    pump(3);
  }

  return stats;
}

struct ArmBStats {
  unsigned recordedTicks = 0;
  unsigned seeks = 0;
  unsigned readOnlyProbes = 0;
};

// Arm B: MNMREP01 Battle Replay recording + random seek / rewind / scrub / read-only input fuzz.
ArmBStats runArmBReplaySeekFuzz(const fs::path &install, const fs::path &tmpRoot,
                                std::uint32_t seed, unsigned seekCount) {
  SplitMix32 rng(seed ^ 0xB22EF002u);
  ArmBStats stats{};

  PureNativeBattleOptions opts;
  opts.assetsRoot = install;
  opts.seed = seed + 31u;
  opts.enableAudio = true;
  opts.silentAudio = true;
  opts.mission.enabled = true;
  opts.mission.realm = "Celtic";
  opts.mission.regionId = 1;
  opts.mission.difficulty = 1;

  PureNativeBattleWindow win(opts);
  win.resize(1024, 700);
  win.show();
  win.initializeForTests();
  pump(3);

  // Frequent keyframes to heavily stress snapshot restore + fast-forward on random seeks.
  win.replayController().setKeyframeIntervalTicks(15u);

  const unsigned recordTicks = 75u;
  for (unsigned t = 1; t <= recordTicks; ++t) {
    if (t == 5u || t == 25u || t == 50u) {
      const auto &learned = win.lastHudSnapshot().wizard.spells;
      if (!learned.empty()) {
        win.triggerSpellForTests(learned[t % learned.size()].spellId);
        sendViewportMouseClick(win, Qt::RightButton, QPoint(512, 350));
      }
    } else if (t % 12u == 3u) {
      sendViewportMouseClick(win, Qt::RightButton,
                             QPoint(320 + int(rng.range(380u)), 220 + int(rng.range(260u))));
    } else if (t % 20u == 10u) {
      (void)win.acknowledgeActiveMissionDialogue(false);
    }
    win.stepSimulationTicksForTests(1);
    pump(1);
  }
  stats.recordedTicks = win.session()->tick();
  require(stats.recordedTicks >= 50u, "Arm B: expected >= 50 recorded ticks");

  const fs::path replayPath = tmpRoot / "armB_fuzz.mnmrep";
  QString err;
  require(win.saveReplayTo(replayPath, &err),
          "Arm B: saveReplayTo failed: " + err.toStdString());

  require(win.loadReplayFrom(replayPath, &err),
          "Arm B: loadReplayFrom failed: " + err.toStdString());
  require(win.isReplayMode(), "Arm B: expected replay mode active");
  const std::uint32_t finalTick = win.replayController().finalTick();
  require(finalTick == stats.recordedTicks, "Arm B: replay finalTick mismatch");

  // Randomized seeks (forward, backward, 0, finalTick, repeated) + read-only mutation attempts.
  for (unsigned i = 0; i < seekCount; ++i) {
    std::uint32_t target = 0u;
    if (i == 0u) target = finalTick;
    else if (i == 1u) target = 0u;
    else if (i == 2u) target = finalTick / 2u;
    else if (i == 3u) target = finalTick / 2u; // repeated same-tick seek
    else target = rng.range(finalTick + 1u);

    require(win.seekReplayTo(target),
            "Arm B: seekReplayTo(" + std::to_string(target) + ") failed");
    pump(1);
    ++stats.seeks;

    require(!win.replayController().lastDesync().has_value(),
            "Arm B: replay desync detected at seek target=" + std::to_string(target));
    require(win.session()->tick() == target,
            "Arm B: session tick mismatch after seekReplayTo(" + std::to_string(target) + ")");
    verifyBattleWindowInvariants(win, "ArmB seek=" + std::to_string(target));

    // Probe read-only enforcement during replay playback.
    if (i % 3u == 0u) {
      win.triggerSpellForTests(1u);
      sendViewportMouseClick(win, Qt::RightButton, QPoint(500, 340));
      QTest::keyClick(&win, Qt::Key_Space);
      pump(1);
      ++stats.readOnlyProbes;
      require(win.isReplayMode(), "Arm B: read-only input broke replay mode");
      require(!win.replayController().lastDesync().has_value(),
              "Arm B: read-only input caused replay desync");
    }
  }

  // Rewind to 0 and step cleanly to finalTick, verifying final state hash.
  require(win.seekReplayTo(0u), "Arm B: rewind to 0 failed");
  win.stepSimulationTicksForTests(int(finalTick));
  pump(2);
  require(!win.replayController().lastDesync().has_value(),
          "Arm B: desync during full playback to finalTick");
  require(win.replayController().finalHashVerified(),
          "Arm B: finalHashVerified must be true at finalTick");

  win.close();
  pump(3);
  return stats;
}

struct ArmCStats {
  unsigned transitions = 0;
  unsigned battlesLaunched = 0;
  unsigned saves = 0;
  unsigned loads = 0;
};

// Arm C: PureNativeCampaignWindow screen-transition, crafting, save/load, battle & retry storm.
ArmCStats runArmCCampaignLifecycleStorm(const fs::path &install, const fs::path &tmpRoot,
                                        std::uint32_t seed) {
  SplitMix32 rng(seed ^ 0xC33CA003u);
  ArmCStats stats{};

  const fs::path saveDir = tmpRoot / "armC_saves";
  fs::create_directories(saveDir);

  PureNativeCampaignOptions opts;
  opts.assetsRoot = install;
  opts.saveDir = saveDir;
  opts.enableAudio = true;
  opts.silentAudio = true;

  PureNativeCampaignWindow win(opts);
  win.resize(1120, 760);
  QString err;
  require(win.loadAssets(&err), "Arm C: loadAssets failed: " + err.toStdString());
  win.show();
  pump(3);
  require(win.currentScreen() == PureNativeCampaignWindow::Screen::MainMenu,
          "Arm C: expected MainMenu at launch");

  // 1. New Campaign + Realm Map tutorial + dismiss
  require(win.startNewCampaign(&err), "Arm C: startNewCampaign failed: " + err.toStdString());
  ++stats.transitions;
  pump(2);
  require(win.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer,
          "Arm C: expected RealmViewer after startNewCampaign");
  if (win.startRealmMapTutorial()) {
    pump(2);
    if (auto *card = win.realmTutorialCardWidget(); card && card->isVisible()) {
      QTest::keyClick(card, Qt::Key_Escape);
      pump(2);
    }
  }

  // 2. Launch Celtic R1 battle -> step -> quick-save -> open MiniMenu -> resume ->
  //    defeat -> retry -> victory -> BattleResult -> Continue to RealmViewer.
  const QString r1Id = win.regions()[0][0].id;
  require(win.openRegionEntry(r1Id, &err), "Arm C: openRegionEntry R1 failed");
  ++stats.transitions;
  require(win.launchRegionBattle(r1Id, 1, &err),
          "Arm C: launchRegionBattle R1 failed: " + err.toStdString());
  ++stats.transitions;
  ++stats.battlesLaunched;
  pump(3);
  require(win.currentScreen() == PureNativeCampaignWindow::Screen::Battle,
          "Arm C: expected Battle screen");
  auto *bw = qobject_cast<PureNativeBattleWindow *>(win.battleWindow());
  require(bw != nullptr && bw->isSessionReady(), "Arm C: embedded battle window not ready");
  bw->stepSimulationTicksForTests(12);
  pump(2);
  require(bw->quickSaveCheckpoint(&err), "Arm C: embedded quickSave failed: " + err.toStdString());
  ++stats.saves;
  const auto cpPath = bw->lastQuickSavePath();
  require(cpPath.has_value() && fs::exists(*cpPath), "Arm C: checkpoint file missing");

  // Open MiniMenu from live battle and resume back into battle.
  require(win.openMiniMenu(&err), "Arm C: openMiniMenu from battle failed");
  ++stats.transitions;
  pump(2);
  win.resumeActiveBattle();
  ++stats.transitions;
  pump(2);
  require(win.currentScreen() == PureNativeCampaignWindow::Screen::Battle,
          "Arm C: resumeActiveBattle did not return to Battle");

  // Defeat -> BattleResult -> Retry -> Victory -> BattleResult -> Continue to RealmViewer.
  win.finishActiveBattle(false, 25u);
  ++stats.transitions;
  pump(2);
  require(win.currentScreen() == PureNativeCampaignWindow::Screen::BattleResult,
          "Arm C: expected BattleResult after defeat");
  require(win.retryLastBattle(&err), "Arm C: retryLastBattle failed: " + err.toStdString());
  ++stats.transitions;
  ++stats.battlesLaunched;
  pump(3);
  require(win.currentScreen() == PureNativeCampaignWindow::Screen::Battle,
          "Arm C: expected Battle after retry");
  bw = qobject_cast<PureNativeBattleWindow *>(win.battleWindow());
  require(bw != nullptr && bw->isSessionReady(), "Arm C: retried battle window not ready");
  bw->stepSimulationTicksForTests(10);
  win.finishActiveBattle(true, 95u);
  ++stats.transitions;
  pump(2);
  require(win.currentScreen() == PureNativeCampaignWindow::Screen::BattleResult,
          "Arm C: expected BattleResult after victory");
  Q_EMIT win.battleResultWidget()->continueRequested();
  ++stats.transitions;
  pump(2);
  require(win.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer,
          "Arm C: expected RealmViewer after BattleResult continue");
  require(win.state().isRegionCompleted(r1Id), "Arm C: R1 must be marked completed");

  // 3. Randomized auxiliary screen, crafting, save/load, QuickBattle & SaveLibrary storm.
  std::vector<QString> savedSlotIds;
  for (unsigned step = 0; step < 60u; ++step) {
    const unsigned op = rng.range(12u);
    switch (op) {
    case 0: // Character screen -> cancel or accept
      require(win.openCharacterScreen(&err), "Arm C: openCharacterScreen failed");
      pump(1);
      Q_EMIT win.characterScreenWidget()->cancelled();
      break;
    case 1: // Spellbox -> assign Mandrake + cancel
      require(win.openSpellbox(&err), "Arm C: openSpellbox failed");
      pump(1);
      (void)win.spellboxWidget()->assignItem(QStringLiteral("ingredient-mandrake"),
                                             QStringLiteral("talisman-0-0"), &err);
      Q_EMIT win.spellboxWidget()->cancelled();
      break;
    case 2: // Grimoire -> close
      require(win.openGrimoire(&err), "Arm C: openGrimoire failed");
      pump(1);
      Q_EMIT win.grimoireWidget()->closed();
      break;
    case 3: // SpellResearch + discovery mode toggle -> cancel
      win.setSpellDiscoveryMode((step % 2u == 0u) ? game::SpellDiscoveryMode::pe32FreePortmanteau
                                                  : game::SpellDiscoveryMode::nativeXpResearch);
      require(win.openSpellResearch(&err), "Arm C: openSpellResearch failed");
      pump(1);
      Q_EMIT win.spellResearchWidget()->cancelled();
      break;
    case 4: { // SaveGame -> write named campaign save -> return
      require(win.openSaveGame(&err), "Arm C: openSaveGame failed");
      pump(1);
      const QString slotName = QStringLiteral("FuzzSlot_%1").arg(step);
      Q_EMIT win.saveGameWidget()->saveRequested(slotName, QString());
      pump(2);
      const auto listed = mnm::shell::listPureNativeCampaignSaves(saveDir);
      if (!listed.empty())
        savedSlotIds.push_back(listed.back().id);
      ++stats.saves;
      if (win.currentScreen() == PureNativeCampaignWindow::Screen::SaveGame)
        Q_EMIT win.saveGameWidget()->cancelled();
      break;
    }
    case 5: { // LoadGame -> reload a saved slot if any
      require(win.openLoadGame(&err), "Arm C: openLoadGame failed");
      pump(1);
      if (!savedSlotIds.empty()) {
        const QString pick = savedSlotIds[rng.range(unsigned(savedSlotIds.size()))];
        Q_EMIT win.loadGameWidget()->loadRequested(pick);
        pump(2);
        ++stats.loads;
      }
      if (win.currentScreen() == PureNativeCampaignWindow::Screen::LoadGame)
        Q_EMIT win.loadGameWidget()->cancelled();
      break;
    }
    case 6: // Preferences -> apply or cancel
      require(win.openPreferences(&err), "Arm C: openPreferences failed");
      pump(1);
      if (rng.range(2u) == 0u)
        Q_EMIT win.preferencesWidget()->settingsApplied(win.preferences());
      else
        Q_EMIT win.preferencesWidget()->cancelled();
      break;
    case 7: // SaveLibrary -> inspect + export/rename probe -> return
      require(win.openSaveLibrary(&err), "Arm C: openSaveLibrary failed");
      pump(1);
      if (!win.saveLibraryReport().items.empty() && rng.range(3u) == 0u) {
        const fs::path expPath = tmpRoot / ("armC_export_" + std::to_string(step) + ".mnm");
        (void)win.exportSaveLibraryItem(0u, expPath, true, &err);
      }
      require(win.openRealmViewer(&err), "Arm C: return from SaveLibrary failed");
      break;
    case 8: // ReplayBrowser -> return
      require(win.openReplayBrowser(&err), "Arm C: openReplayBrowser failed");
      pump(1);
      require(win.openRealmViewer(&err), "Arm C: return from ReplayBrowser failed");
      break;
    case 9: // QuickBattle setup -> map selection -> launch -> finish -> back to RealmViewer
      if (stats.battlesLaunched < 5u) {
        require(win.openQuickBattleSetup(&err), "Arm C: openQuickBattleSetup failed");
        pump(1);
        require(win.openQuickBattleMapSelection(&err), "Arm C: openQuickBattleMapSelection failed");
        pump(1);
        require(win.launchQuickBattle(&err),
                "Arm C: launchQuickBattle failed: " + err.toStdString());
        ++stats.battlesLaunched;
        pump(2);
        if (auto *qbw = qobject_cast<PureNativeBattleWindow *>(win.battleWindow())) {
          qbw->stepSimulationTicksForTests(6);
          pump(1);
        }
        win.finishActiveBattle(rng.range(2u) == 0u, 30u);
        pump(2);
        require(win.currentScreen() == PureNativeCampaignWindow::Screen::QuickBattleResult,
                "Arm C: expected QuickBattleResult");
        require(win.openRealmViewer(&err), "Arm C: return from QuickBattleResult failed");
      }
      break;
    case 10: // Resume saved MNMMIS01 checkpoint -> step -> finish victory -> RealmViewer
      if (cpPath && fs::exists(*cpPath) && stats.battlesLaunched < 6u) {
        require(win.resumeCheckpoint(*cpPath, &err),
                "Arm C: resumeCheckpoint failed: " + err.toStdString());
        ++stats.battlesLaunched;
        ++stats.loads;
        pump(2);
        if (auto *rbw = qobject_cast<PureNativeBattleWindow *>(win.battleWindow())) {
          rbw->stepSimulationTicksForTests(5);
          pump(1);
        }
        win.finishActiveBattle(true, 45u);
        pump(2);
        if (win.currentScreen() == PureNativeCampaignWindow::Screen::BattleResult) {
          Q_EMIT win.battleResultWidget()->continueRequested();
          pump(2);
        }
      }
      break;
    case 11: // Window resize while on current screen
      win.resize(800 + int(rng.range(500u)), 600 + int(rng.range(300u)));
      break;
    }

    pump(2);
    ++stats.transitions;
    require(win.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer,
            "Arm C step " + std::to_string(step) + ": did not cleanly return to RealmViewer");
    require(win.state().isRegionCompleted(r1Id),
            "Arm C step " + std::to_string(step) + ": completed R1 lost across transition");
  }

  win.close();
  pump(3);
  return stats;
}

// Arm D: Rapid create / start timers / open overlays / immediate destroy UAF hunter.
unsigned runArmDLifecycleTeardownStorm(const fs::path &install, const fs::path &tmpRoot,
                                       std::uint32_t seed) {
  unsigned cycles = 0u;
  for (unsigned i = 0; i < 6u; ++i) {
    PureNativeBattleOptions opts;
    opts.assetsRoot = install;
    opts.seed = seed + 100u + i;
    opts.enableAudio = true;
    opts.silentAudio = true;
    opts.checkpointDir = tmpRoot / ("armD_" + std::to_string(i));
    fs::create_directories(*opts.checkpointDir);

    if (i % 2u == 0u) {
      opts.mission.enabled = true;
      opts.mission.realm = "Celtic";
      opts.mission.regionId = int(1u + (i % 3u));
      opts.mission.difficulty = 1;
    } else {
      opts.mode = encounter::BattleMode::roster;
      opts.summonRoster = {1u, 3u, 6u};
    }

    auto win = std::make_unique<PureNativeBattleWindow>(opts);
    win->resize(960, 640);
    win->show();
    win->initializeForTests();
    pump(2);
    win->stepSimulationTicksForTests(3);
    win->openInBattleMenu();
    win->requestConfirm(QStringLiteral("Tear down mid-modal?"), QStringLiteral("Yes"),
                        QStringLiteral("No"), []() {});
    win->resumeBattle(); // Live timers active right before destruction!
    pump(1);
    win.reset(); // Destroy with live timers, open MiniMenu, and active ConfirmModal!
    pump(4);     // Flush any pending QTimer / deleteLater callbacks (ASan catches UAF!).
    ++cycles;
  }
  return cycles;
}

} // namespace

int main(int argc, char **argv) {
  QSurfaceFormat fmt;
  fmt.setRenderableType(QSurfaceFormat::OpenGL);
  fmt.setVersion(3, 3);
  fmt.setProfile(QSurfaceFormat::CoreProfile);
  QSurfaceFormat::setDefaultFormat(fmt);

  QApplication app(argc, argv);

  if (argc < 2) {
    std::cerr << "Usage: pure-native-qt-shell-fuzz-test <install-root> "
                 "[--seed N] [--actions N] [--arm all|A|B|C|D]\n";
    return 2;
  }

  const fs::path installRoot = argv[1];
  std::uint32_t seed = 20261223u;
  unsigned armAActions = 240u;
  unsigned armBSeeks = 20u;
  std::string armFilter = "all";

  for (int i = 2; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--seed" && i + 1 < argc) {
      seed = static_cast<std::uint32_t>(std::stoul(argv[++i]));
    } else if (arg == "--actions" && i + 1 < argc) {
      armAActions = static_cast<unsigned>(std::stoul(argv[++i]));
    } else if (arg == "--seeks" && i + 1 < argc) {
      armBSeeks = static_cast<unsigned>(std::stoul(argv[++i]));
    } else if (arg == "--arm" && i + 1 < argc) {
      armFilter = argv[++i];
    } else {
      std::cerr << "Unknown argument: " << arg << "\n";
      return 2;
    }
  }

  QTemporaryDir tmpDir;
  if (!tmpDir.isValid()) {
    std::cerr << "pure-native-qt-shell-fuzz-test FAIL: failed to create temp dir\n";
    return 1;
  }
  const fs::path tmpRoot = tmpDir.path().toStdString();

  try {
    const auto t0 = std::chrono::steady_clock::now();

    if (armFilter == "all" || armFilter == "A") {
      const auto a = runArmABattleInputOverlayStorm(installRoot, tmpRoot, seed, armAActions);
      std::cout << "[QT_FUZZ PASS] Arm A (Battle Input/Overlay/QuickSave Storm): "
                << "actions=" << a.actions << " spells=" << a.spellsTriggered
                << " overlays=" << a.overlayToggles << " resizes=" << a.resizes
                << " quickSaves=" << a.quickSaves << " quickLoads=" << a.quickLoads << "\n"
                << std::flush;
    }

    if (armFilter == "all" || armFilter == "B") {
      const auto b = runArmBReplaySeekFuzz(installRoot, tmpRoot, seed, armBSeeks);
      std::cout << "[QT_FUZZ PASS] Arm B (MNMREP01 Record/Seek/ReadOnly Storm): "
                << "recordedTicks=" << b.recordedTicks << " seeks=" << b.seeks
                << " readOnlyProbes=" << b.readOnlyProbes << "\n"
                << std::flush;
    }

    if (armFilter == "all" || armFilter == "C") {
      const auto c = runArmCCampaignLifecycleStorm(installRoot, tmpRoot, seed);
      std::cout << "[QT_FUZZ PASS] Arm C (Campaign Screen/Craft/Save/Battle Lifecycle): "
                << "transitions=" << c.transitions << " battles=" << c.battlesLaunched
                << " saves=" << c.saves << " loads=" << c.loads << "\n"
                << std::flush;
    }

    if (armFilter == "all" || armFilter == "D") {
      const auto d = runArmDLifecycleTeardownStorm(installRoot, tmpRoot, seed);
      std::cout << "[QT_FUZZ PASS] Arm D (Mid-Modal/Live-Timer Teardown UAF Storm): "
                << "cycles=" << d << "\n"
                << std::flush;
    }

    const double wallSec =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::cout << "pure-native-qt-shell-fuzz-test: ALL ARMS PASSED (seed=" << seed
              << ", wallS=" << std::fixed << std::setprecision(1) << wallSec << ")\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "pure-native-qt-shell-fuzz-test FAIL: " << ex.what() << "\n";
    return 1;
  }
}
