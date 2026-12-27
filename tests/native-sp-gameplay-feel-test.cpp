#include "pure_native_battle.hpp"
#include "../apps/gameplay-hud/native_input_router.hpp"
#include "../apps/gameplay-hud/wizard_spell_bar.hpp"
#include "../apps/scene-session/encounter_hud_adapter.hpp"
#include <QApplication>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QImage>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSurfaceFormat>
#include <QWidget>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;

void runQuickBattlePersistenceArm(const fs::path &assetsRoot);

namespace {

void require(bool cond, const std::string &msg) {
  if (!cond)
    throw std::runtime_error("FAIL: " + msg);
}

void pumpEvents(int ms = 30) {
  QElapsedTimer t;
  t.start();
  while (t.elapsed() < ms)
    QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
}

void sendMousePress(QWidget *target, const QPoint &pos, Qt::MouseButton btn,
                    Qt::MouseButtons buttons, Qt::KeyboardModifiers mods = Qt::NoModifier) {
  QMouseEvent ev(QEvent::MouseButtonPress, QPointF(pos), QPointF(target->mapToGlobal(pos)),
                 btn, buttons, mods);
  QCoreApplication::sendEvent(target, &ev);
}

void sendMouseMove(QWidget *target, const QPoint &pos, Qt::MouseButtons buttons,
                   Qt::KeyboardModifiers mods = Qt::NoModifier) {
  QMouseEvent ev(QEvent::MouseMove, QPointF(pos), QPointF(target->mapToGlobal(pos)),
                 Qt::NoButton, buttons, mods);
  QCoreApplication::sendEvent(target, &ev);
}

void sendMouseRelease(QWidget *target, const QPoint &pos, Qt::MouseButton btn,
                      Qt::MouseButtons buttons, Qt::KeyboardModifiers mods = Qt::NoModifier) {
  QMouseEvent ev(QEvent::MouseButtonRelease, QPointF(pos), QPointF(target->mapToGlobal(pos)),
                 btn, buttons, mods);
  QCoreApplication::sendEvent(target, &ev);
}

void sendKeyPress(QWidget *target, Qt::Key key, Qt::KeyboardModifiers mods = Qt::NoModifier) {
  QKeyEvent ev(QEvent::KeyPress, key, mods);
  QCoreApplication::sendEvent(target, &ev);
}

// Arm 1: 1:1 zoom-scaled middle-mouse drag panning with sub-pixel residual accumulation.
void runMiddleDragScalingUnitArm() {
  QWidget viewport;
  viewport.resize(1920, 1080);

  QRect activeRect(0, 0, 800, 600);
  QSize frameSz(800, 600);

  mnm::hud::NativeInputRouter router(&viewport, &viewport);
  router.setEdgeScrollingEnabled(false);

  mnm::hud::ViewportPickAdapter adapter;
  adapter.activeViewportRect = [&]() { return activeRect; };
  adapter.sceneFrameSize = [&]() { return frameSz; };
  router.setPickAdapter(std::move(adapter));

  int sumX = 0;
  int sumY = 0;
  QObject::connect(&router, &mnm::hud::NativeInputRouter::cameraPanRequested,
                   [&](int dx, int dy) {
                     sumX += dx;
                     sumY += dy;
                   });

  // 1a. 1:1 scaling (800x600 -> 800x600)
  sendMousePress(&viewport, QPoint(400, 300), Qt::MiddleButton, Qt::MiddleButton);
  sendMouseMove(&viewport, QPoint(420, 310), Qt::MiddleButton);
  sendMouseRelease(&viewport, QPoint(420, 310), Qt::MiddleButton, Qt::NoButton);
  require(sumX == -20 && sumY == -10,
          "Arm 1a (1:1): expected (-20,-10), got (" + std::to_string(sumX) + "," +
              std::to_string(sumY) + ")");

  // 1b. 1080p Sharp pillarboxed (800x600 frame in 1440x1080 rect -> scale = 5/9).
  activeRect = QRect(240, 0, 1440, 1080);
  sumX = 0;
  sumY = 0;
  sendMousePress(&viewport, QPoint(500, 500), Qt::MiddleButton, Qt::MiddleButton);
  sendMouseMove(&viewport, QPoint(518, 509), Qt::MiddleButton);
  sendMouseRelease(&viewport, QPoint(518, 509), Qt::MiddleButton, Qt::NoButton);
  require(sumX == -10 && sumY == -5,
          "Arm 1b (1080p Sharp bulk): expected (-10,-5), got (" + std::to_string(sumX) + "," +
              std::to_string(sumY) + ")");

  // 1c. Sub-pixel residual accumulation: 18 single-pixel moves at 5/9 scale must sum to -10.
  sumX = 0;
  sumY = 0;
  sendMousePress(&viewport, QPoint(500, 500), Qt::MiddleButton, Qt::MiddleButton);
  for (int i = 1; i <= 18; ++i)
    sendMouseMove(&viewport, QPoint(500 + i, 500), Qt::MiddleButton);
  sendMouseRelease(&viewport, QPoint(518, 500), Qt::MiddleButton, Qt::NoButton);
  require(sumX == -10 && sumY == 0,
          "Arm 1c (1080p Sharp incremental): expected (-10,0), got (" + std::to_string(sumX) +
              "," + std::to_string(sumY) + ")");

  // 1d. 2x Integer scaling (800x600 -> 1600x1200 -> scale = 0.5) + residual reset on release.
  activeRect = QRect(0, 0, 1600, 1200);
  sumX = 0;
  sumY = 0;
  sendMousePress(&viewport, QPoint(200, 200), Qt::MiddleButton, Qt::MiddleButton);
  for (int i = 1; i <= 7; ++i)
    sendMouseMove(&viewport, QPoint(200 + i, 200 + i), Qt::MiddleButton);
  require(sumX == -3 && sumY == -3,
          "Arm 1d (2x Integer 7px): expected (-3,-3), got (" + std::to_string(sumX) + "," +
              std::to_string(sumY) + ")");
  sendMouseRelease(&viewport, QPoint(207, 207), Qt::MiddleButton, Qt::NoButton);
  // After release, residual (-0.5) must be cleared, so a single 1px drag emits 0, not -1.
  sumX = 0;
  sumY = 0;
  sendMousePress(&viewport, QPoint(200, 200), Qt::MiddleButton, Qt::MiddleButton);
  sendMouseMove(&viewport, QPoint(201, 200), Qt::MiddleButton);
  require(sumX == 0 && sumY == 0,
          "Arm 1d (residual reset): expected (0,0), got (" + std::to_string(sumX) + "," +
              std::to_string(sumY) + ")");
  sendMouseMove(&viewport, QPoint(202, 200), Qt::MiddleButton);
  sendMouseRelease(&viewport, QPoint(202, 200), Qt::MiddleButton, Qt::NoButton);
  require(sumX == -1 && sumY == 0,
          "Arm 1d (second 1px): expected (-1,0), got (" + std::to_string(sumX) + "," +
              std::to_string(sumY) + ")");

  std::cout << "[PASS] Arm 1a-d: Zoom-scaled middle-mouse drag panning & residual accumulator\n";
}

// Arm 5: Spell button tooltips (WA_AlwaysShowToolTips, casts available, exact mana shortfall).
void runSpellButtonTooltipArm() {
  mnm::hud::WizardSpellBar bar;
  bar.resize(900, 120);

  mnm::hud::HudWizardSnapshot wiz;
  wiz.name = QStringLiteral("Cornelius");
  wiz.health = 200;
  wiz.maxHealth = 200;
  wiz.mana = 50;
  wiz.maxMana = 100;
  wiz.spellbookEnabled = true;

  mnm::hud::HudSpellSlot spAffordable;
  spAffordable.spellId = 1;
  spAffordable.name = QStringLiteral("Summon Brownie");
  spAffordable.hotkey = QStringLiteral("1");
  spAffordable.manaCost = 20;
  spAffordable.alignment = mnm::hud::SpellAlignment::neutral;
  spAffordable.unlocked = true;
  spAffordable.ready = true;
  spAffordable.hasEnoughMana = true;
  spAffordable.visible = true;
  spAffordable.requiresTarget = true;
  spAffordable.targetsGround = true;

  mnm::hud::HudSpellSlot spSingleCast;
  spSingleCast.spellId = 2;
  spSingleCast.name = QStringLiteral("Fireball");
  spSingleCast.hotkey = QStringLiteral("2");
  spSingleCast.manaCost = 30;
  spSingleCast.alignment = mnm::hud::SpellAlignment::chaos;
  spSingleCast.unlocked = true;
  spSingleCast.ready = true;
  spSingleCast.hasEnoughMana = true;
  spSingleCast.visible = true;
  spSingleCast.requiresTarget = true;
  spSingleCast.targetsGround = true;

  mnm::hud::HudSpellSlot spUnaffordable;
  spUnaffordable.spellId = 3;
  spUnaffordable.name = QStringLiteral("Summon Dragon");
  spUnaffordable.hotkey = QStringLiteral("3");
  spUnaffordable.manaCost = 75;
  spUnaffordable.alignment = mnm::hud::SpellAlignment::law;
  spUnaffordable.unlocked = true;
  spUnaffordable.ready = true;
  spUnaffordable.hasEnoughMana = false;
  spUnaffordable.visible = true;
  spUnaffordable.requiresTarget = true;
  spUnaffordable.targetsGround = true;

  wiz.spells = {spAffordable, spSingleCast, spUnaffordable};
  bar.applySnapshot(wiz, {}, mnm::hud::BattleOutcome::playing, std::nullopt);

  auto *btn1 = bar.spellButton(1);
  auto *btn2 = bar.spellButton(2);
  auto *btn3 = bar.spellButton(3);
  require(btn1 && btn2 && btn3, "Arm 5: missing spell buttons");
  require(btn1->testAttribute(Qt::WA_AlwaysShowToolTips),
          "Arm 5: affordable button missing WA_AlwaysShowToolTips");
  require(btn3->testAttribute(Qt::WA_AlwaysShowToolTips),
          "Arm 5: disabled button missing WA_AlwaysShowToolTips");
  require(btn1->isEnabled(), "Arm 5: affordable button should be enabled");
  require(!btn3->isEnabled(), "Arm 5: low-mana button should be disabled");
  require(btn1->toolTip().contains(QStringLiteral("Cost: 20 mana (2 casts available)")),
          "Arm 5: unexpected multi-cast tooltip: " + btn1->toolTip().toStdString());
  require(btn2->toolTip().contains(QStringLiteral("Cost: 30 mana (1 cast available)")),
          "Arm 5: unexpected singular-cast tooltip: " + btn2->toolTip().toStdString());
  require(btn3->toolTip().contains(QStringLiteral("Insufficient mana (need 25 more)")),
          "Arm 5: unexpected mana shortfall tooltip: " + btn3->toolTip().toStdString());

  std::cout << "[PASS] Arm 5: Spell button tooltips (WA_AlwaysShowToolTips, casts available, mana shortfall)\n";
}

// Arms 1e, 2, 3 on real Apple M1 OpenGL PureNativeBattleWindow.
void runLiveBattleM1GlArms(const fs::path &assetsRoot) {
  PureNativeBattleOptions opts;
  opts.assetsRoot = assetsRoot;
  opts.mode = mnm::encounter::BattleMode::roster;
  opts.commander = true;
  opts.enableAudio = false;
  opts.silentAudio = true;
  opts.smokeTest = true;
  opts.seed = 17;
  opts.startingManaOverride = 200;
  opts.fullSpellbookOverride = true;
  opts.scaling = GlViewport::Scaling::Sharp;

  PureNativeBattleWindow win(opts);
  win.resize(1600, 1200);
  win.show();
  win.initializeForTests();
  for (int i = 0; i < 60 && !win.isSessionReady(); ++i)
    pumpEvents(25);
  require(win.isSessionReady(), "PureNativeBattleWindow failed to initialize session");
  win.pauseBattle();
  pumpEvents(40);
  require(!win.isBattleRunning(), "battle should be paused");

  const auto *session = win.session();
  require(session != nullptr, "session is null");
  const auto status = session->battle();
  require(status.has_value(), "battle status missing");
  const auto wizId = status->wizard;
  const auto &committed = session->committed();
  const auto dims = committed.world.dimensions;
  const auto wizCell = committed.world.creatures.at(wizId.slot).ai.position;

  // --- Arm 1e: Live PureNativeBattleWindow zoom-scaled middle-mouse drag ---
  {
    win.focusPlayerWizard();
    pumpEvents(30);
    const QSize frameSz = win.viewport().frameSize();
    const QRect imgRect = win.viewport().imageRect().toRect();
    require(!frameSz.isEmpty() && !imgRect.isEmpty(), "viewport frame/image rect empty");
    const mnm::game::Point wizPt{wizCell.x, wizCell.y, wizCell.z};
    const auto beforeSc = session->projectCellToScreen(wizPt);
    require(beforeSc.has_value(), "Arm 1e: could not project wizard cell before drag");
    const QPoint start = imgRect.center();
    const int dragDx = 120;
    const int dragDy = 60;
    sendMousePress(&win.viewport(), start, Qt::MiddleButton, Qt::MiddleButton);
    sendMouseMove(&win.viewport(), start + QPoint(dragDx, dragDy), Qt::MiddleButton);
    sendMouseRelease(&win.viewport(), start + QPoint(dragDx, dragDy), Qt::MiddleButton,
                     Qt::NoButton);
    pumpEvents(30);
    const auto afterSc = session->projectCellToScreen(wizPt);
    require(afterSc.has_value(), "Arm 1e: could not project wizard cell after drag");
    // Dragging the cursor (+dragDx, +dragDy) pulls the world with the cursor by the
    // exact zoom-scaled scene delta (dragDx * frameW / imgW, dragDy * frameH / imgH).
    const double actualDx = afterSc->x() - beforeSc->x();
    const double actualDy = afterSc->y() - beforeSc->y();
    const double expectedDx = double(dragDx) * double(frameSz.width()) / double(imgRect.width());
    const double expectedDy = double(dragDy) * double(frameSz.height()) / double(imgRect.height());
    require(std::abs(actualDx - expectedDx) <= 3.0 && std::abs(actualDy - expectedDy) <= 3.0,
            "Arm 1e live battle middle-drag mismatch: expected (" +
                std::to_string(expectedDx) + "," + std::to_string(expectedDy) + "), got (" +
                std::to_string(actualDx) + "," + std::to_string(actualDy) + ")");
    std::cout << "[PASS] Arm 1e: Live M1 GL zoom-scaled middle-drag panning (frame="
              << frameSz.width() << "x" << frameSz.height() << ", img=" << imgRect.width()
              << "x" << imgRect.height() << ", sceneDelta=" << actualDx << "," << actualDy
              << " vs expected=" << expectedDx << "," << expectedDy << ")\n";
  }

  // --- Arm 2: Visible Shift-queued waypoint chains ---
  {
    win.focusPlayerWizard();
    pumpEvents(30);

    // Collect candidate ground cells around the wizard visible inside the viewport.
    struct PickedCell {
      mnm::game::Point cell;
      QPoint widgetPos;
    };
    std::vector<PickedCell> waypoints;
    const QRect imgRect = win.viewport().imageRect().toRect();
    for (int dy = -6; dy <= 6; ++dy) {
      for (int dx = -6; dx <= 6; ++dx) {
        if (std::abs(dx) + std::abs(dy) < 3)
          continue;
        mnm::game::Point cand{wizCell.x + dx, wizCell.y + dy, wizCell.z};
        if (cand.x < 2 || cand.x >= dims.x - 2 || cand.y < 2 || cand.y >= dims.y - 2)
          continue;
        const auto scPt = session->projectCellToScreen(cand);
        if (!scPt)
          continue;
        const auto wPt = win.toWidgetPoint(*scPt);
        if (!wPt || !imgRect.adjusted(16, 16, -16, -16).contains(*wPt))
          continue;
        const auto scBack = win.toScenePoint(*wPt);
        if (!scBack)
          continue;
        const auto picked = session->pickGround(scBack->x(), scBack->y());
        if (!picked)
          continue;
        if (picked->x == wizCell.x && picked->y == wizCell.y)
          continue;
        bool dup = false;
        for (const auto &prev : waypoints) {
          if (std::abs(prev.cell.x - picked->x) <= 2 && std::abs(prev.cell.y - picked->y) <= 2)
            dup = true;
        }
        if (!dup)
          waypoints.push_back({*picked, *wPt});
      }
    }
    require(waypoints.size() >= 2u, "Arm 2: could not find at least 2 distinct ground waypoint cells");

    // Issue primary Move (Right-click) on the first walkable candidate.
    std::size_t firstIdx = waypoints.size();
    for (std::size_t i = 0; i < waypoints.size(); ++i) {
      sendMousePress(&win.viewport(), waypoints[i].widgetPos, Qt::RightButton, Qt::RightButton,
                     Qt::NoModifier);
      sendMouseRelease(&win.viewport(), waypoints[i].widgetPos, Qt::RightButton, Qt::NoButton,
                       Qt::NoModifier);
      pumpEvents(15);
      if (const auto ord = session->ordersFor(wizId); ord && ord->active.has_value()) {
        firstIdx = i;
        break;
      }
    }
    require(firstIdx < waypoints.size(),
            "Arm 2: no walkable primary Move cell accepted (feedback=" +
                win.lastHudSnapshot().feedbackMessage.toStdString() + ")");

    // Advance until the pathfinder activates the Move route (behavior==2 && (motion||routePhase)).
    for (int t = 0; t < 10; ++t) {
      const auto &curActor = session->committed().world.creatures.at(wizId.slot);
      if (curActor.ai.behavior == 2 && (curActor.ai.motion || curActor.routePhase))
        break;
      win.stepSimulationTicksForTests(1);
    }
    pumpEvents(15);

    // Shift+Right-click a distinct second walkable candidate to queue a waypoint behind the Move.
    bool queuedAccepted = false;
    for (std::size_t i = 0; i < waypoints.size(); ++i) {
      if (i == firstIdx)
        continue;
      sendMousePress(&win.viewport(), waypoints[i].widgetPos, Qt::RightButton, Qt::RightButton,
                     Qt::ShiftModifier);
      sendMouseRelease(&win.viewport(), waypoints[i].widgetPos, Qt::RightButton, Qt::NoButton,
                       Qt::ShiftModifier);
      pumpEvents(15);
      if (const auto ord = session->ordersFor(wizId); ord && !ord->queued.empty()) {
        queuedAccepted = true;
        break;
      }
    }

    const auto orders = session->ordersFor(wizId);
    const auto &curActor = session->committed().world.creatures.at(wizId.slot);
    require(queuedAccepted && orders.has_value() && orders->queued.size() == 1u,
            "Arm 2: expected 1 Shift-queued Move order, got " +
                std::to_string(orders ? orders->queued.size() : 0u) +
                " (beh=" + std::to_string(curActor.ai.behavior) +
                " pend=" + std::to_string(curActor.ai.pending) +
                " mot=" + std::to_string(curActor.ai.motion) +
                " rp=" + std::to_string(curActor.routePhase) +
                " fb=" + win.lastHudSnapshot().feedbackMessage.toStdString() + ")");

    const auto lines = mnm::scene::collectNativeOrderLines(*session, win.members());
    int activeCount = 0;
    int queuedCount = 0;
    const mnm::scene::NativeOrderLine *activeLine = nullptr;
    const mnm::scene::NativeOrderLine *queuedLine = nullptr;
    for (const auto &ln : lines) {
      if (ln.queued) {
        ++queuedCount;
        queuedLine = &ln;
      } else {
        ++activeCount;
        activeLine = &ln;
      }
    }
    require(activeCount == 1 && queuedCount == 1,
            "Arm 2: expected 1 active + 1 queued line, got active=" +
                std::to_string(activeCount) + " queued=" + std::to_string(queuedCount));
    require(activeLine != nullptr && queuedLine != nullptr, "Arm 2: order line pointer null");
    const double gap1 = std::hypot(queuedLine->from.x() - activeLine->to.x(),
                                   queuedLine->from.y() - activeLine->to.y());
    require(gap1 < 0.01, "Arm 2: waypoint chain endpoints not connected continuously");

    const auto grouped = mnm::scene::groupNativeOrderLines(lines, dims.x, dims.y);
    require(grouped.size() == 2u,
            "Arm 2: expected 2 separate grouped order lines (1 queued + 1 active), got " +
                std::to_string(grouped.size()));
    require(grouped[0].queued && !grouped[1].queued,
            "Arm 2: expected queued leg sorted before active order arrow");

    // Also verify groupNativeOrderLines keeps queued & active moves separate even on the same cell
    // and separates queued attack legs cleanly.
    {
      std::vector<mnm::scene::NativeOrderLine> synth;
      synth.push_back({1u, mnm::scene::NativeOrderLineKind::move, QPointF(100, 100),
                       QPointF(200, 200), mnm::game::Point{10, 10, 0}, false});
      synth.push_back({1u, mnm::scene::NativeOrderLineKind::move, QPointF(200, 200),
                       QPointF(205, 205), mnm::game::Point{10, 10, 0}, true});
      synth.push_back({1u, mnm::scene::NativeOrderLineKind::attack, QPointF(205, 205),
                       QPointF(300, 240), std::nullopt, true});
      const auto sg = mnm::scene::groupNativeOrderLines(synth, 32, 32);
      require(sg.size() == 3u && sg[0].queued && sg[1].queued && !sg[2].queued,
              "Arm 2: synthetic multi-leg active/queued separation failed");
    }

    // Verify paintEncounterOverlays draws the queued waypoint chain cleanly with visible pixels.
    QImage canvas(800, 600, QImage::Format_ARGB32_Premultiplied);
    canvas.fill(Qt::transparent);
    {
      QPainter p(&canvas);
      mnm::scene::paintEncounterOverlays(p, *session, win.members(),
                                         mnm::encounter::BattleMode::roster);
    }
    int nonTransparent = 0;
    for (int y = 0; y < canvas.height(); ++y) {
      const auto *row = reinterpret_cast<const QRgb *>(canvas.constScanLine(y));
      for (int x = 0; x < canvas.width(); ++x) {
        if (qAlpha(row[x]) > 0)
          ++nonTransparent;
      }
    }
    require(nonTransparent > 200,
            "Arm 2: paintEncounterOverlays produced unexpectedly few pixels (" +
                std::to_string(nonTransparent) + ")");
    std::cout << "[PASS] Arm 2: Visible Shift-queued waypoint chains (" << lines.size()
              << " chained legs, " << nonTransparent << " painted overlay px)\n";
  }

  // --- Arm 3: Live 3D ground-spell hover reticle updates while paused ---
  {
    win.pauseBattle();
    win.focusPlayerWizard();
    pumpEvents(30);
    require(!win.isBattleRunning(), "Arm 3: battle must be paused");

    const auto &hudSpells = win.lastHudSnapshot().wizard.spells;
    auto *spellBar = win.hud().findChild<mnm::hud::WizardSpellBar *>();
    require(spellBar != nullptr, "Arm 3: WizardSpellBar not found");
    unsigned groundSpell = 0u;
    QPushButton *spellBtn = nullptr;
    for (const auto &sp : hudSpells) {
      if (sp.isItem || !sp.visible || !sp.hasEnoughMana)
        continue;
      if (!sp.targetsGround && !mnm::command_session::isSummonSpell(sp.spellId))
        continue;
      if (auto *btn = spellBar->spellButton(sp.spellId); btn && btn->isEnabled()) {
        groundSpell = sp.spellId;
        spellBtn = btn;
        break;
      }
    }
    require(spellBtn != nullptr && groundSpell != 0u,
            "Arm 3: no enabled ground/summon spell button found");
    spellBtn->click();
    pumpEvents(20);
    require(win.lastHudSnapshot().aimingSpellId == groundSpell,
            "Arm 3: clicking ground spell button did not arm aimingSpellId");

    // Find 2 distinct valid ground cells within summon range of the wizard.
    const auto curWizPos = session->committed().world.creatures.at(wizId.slot).ai.position;
    const QRect imgRect = win.viewport().imageRect().toRect();
    std::vector<std::pair<mnm::game::Point, QPoint>> hoverTargets;
    for (int dy = -3; dy <= 3 && hoverTargets.size() < 2u; ++dy) {
      for (int dx = -3; dx <= 3 && hoverTargets.size() < 2u; ++dx) {
        if (std::abs(dx) + std::abs(dy) < 2)
          continue;
        mnm::game::Point cand{curWizPos.x + dx, curWizPos.y + dy, curWizPos.z};
        if (cand.x < 1 || cand.x >= dims.x - 1 || cand.y < 1 || cand.y >= dims.y - 1)
          continue;
        const auto scPt = session->projectCellToScreen(cand);
        if (!scPt)
          continue;
        const auto wPt = win.toWidgetPoint(*scPt);
        if (!wPt || !imgRect.adjusted(16, 16, -16, -16).contains(*wPt))
          continue;
        const auto scBack = win.toScenePoint(*wPt);
        if (!scBack)
          continue;
        const auto picked = session->pickGround(scBack->x(), scBack->y());
        if (!picked)
          continue;
        const int pdx = std::abs(picked->x - curWizPos.x);
        const int pdy = std::abs(picked->y - curWizPos.y);
        if (pdx * pdx + pdy * pdy > 25)
          continue;
        bool dup = false;
        for (const auto &prev : hoverTargets) {
          if (prev.first.x == picked->x && prev.first.y == picked->y && prev.first.z == picked->z)
            dup = true;
        }
        if (!dup)
          hoverTargets.push_back({*picked, *wPt});
      }
    }
    require(hoverTargets.size() == 2u, "Arm 3: could not find 2 valid in-range ground hover cells");

    const std::uint32_t tickBefore = session->tick();
    const std::uint64_t framesBefore = win.presentedRenderFrames();

    // Hover tile A while paused.
    sendMouseMove(&win.viewport(), hoverTargets[0].second, Qt::NoButton);
    pumpEvents(20);
    const auto targetA = session->hoveredGroundTarget();
    const std::uint64_t framesAfterA = win.presentedRenderFrames();
    require(session->tick() == tickBefore, "Arm 3: simulation tick advanced during paused hover A");
    require(targetA.has_value() && targetA->x == hoverTargets[0].first.x &&
                targetA->y == hoverTargets[0].first.y,
            "Arm 3: hoveredGroundTarget did not update to tile A");
    require(framesAfterA > framesBefore,
            "Arm 3: paused hover A did not re-present 3D reticle frame");

    // Hover tile B while paused.
    sendMouseMove(&win.viewport(), hoverTargets[1].second, Qt::NoButton);
    pumpEvents(20);
    const auto targetB = session->hoveredGroundTarget();
    const std::uint64_t framesAfterB = win.presentedRenderFrames();
    require(session->tick() == tickBefore, "Arm 3: simulation tick advanced during paused hover B");
    require(targetB.has_value() && targetB->x == hoverTargets[1].first.x &&
                targetB->y == hoverTargets[1].first.y &&
                (targetB->x != targetA->x || targetB->y != targetA->y),
            "Arm 3: hoveredGroundTarget did not move to tile B");
    require(framesAfterB > framesAfterA,
            "Arm 3: paused hover B did not re-present 3D reticle frame");

    // Cancel aiming via Escape while paused -> reticle must clear immediately on screen.
    sendKeyPress(&win.viewport(), Qt::Key_Escape);
    pumpEvents(20);
    const std::uint64_t framesAfterCancel = win.presentedRenderFrames();
    require(session->tick() == tickBefore, "Arm 3: simulation tick advanced on paused Esc cancel");
    require(!session->hoveredGroundTarget().has_value(),
            "Arm 3: hoveredGroundTarget not cleared after Esc cancel");
    require(framesAfterCancel > framesAfterB,
            "Arm 3: Esc cancel while paused did not re-present cleared reticle frame");

    std::cout << "[PASS] Arm 3: Live paused 3D ground-spell reticle tracking (tick frozen at "
              << tickBefore << ", frames " << framesBefore << " -> " << framesAfterA << " -> "
              << framesAfterB << " -> " << framesAfterCancel << ")\n";
  }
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
    runMiddleDragScalingUnitArm();
    runSpellButtonTooltipArm();
    runQuickBattlePersistenceArm(assetsRoot);
    runLiveBattleM1GlArms(assetsRoot);
  } catch (const std::exception &e) {
    std::cerr << e.what() << "\n";
    return 1;
  }

  std::cout << "ALL 5 GAMEPLAY FEEL ARMS PASSED\n";
  return 0;
}
