#include "../apps/qt-shell/pure_native_battle.hpp"
#include "../apps/scene-session/encounter_scene.hpp"
#ifndef signals
#define signals Q_SIGNALS
#endif
#include "../apps/qt-shell/pure_native_campaign.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QFont>
#include <QImage>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QRadioButton>
#include <QRect>
#include <QSlider>
#include <QTest>
#include <QWidget>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

namespace {
namespace fs = std::filesystem;
using namespace mnm;

struct Finding {
  std::string scope;
  std::string check;
  std::string detail;
};

struct UiPanel {
  std::string title;
  std::string subtitle;
  bool passed = true;
  QImage image;
};

struct UiAudit {
  unsigned checksRun = 0;
  std::vector<Finding> fails;
  std::vector<UiPanel> panels;

  bool expect(bool cond, const std::string &scope, const std::string &check,
              const std::string &detail) {
    ++checksRun;
    if (!cond) {
      fails.push_back({scope, check, detail});
      std::cerr << "  [FAIL] [" << scope << "] " << check << ": " << detail << "\n";
      return false;
    }
    return true;
  }
};

void pumpEvents(int ms = 40) {
  QTest::qWait(ms);
  QApplication::processEvents();
}

QRect widgetRectInWindow(const QWidget *w, const QWidget *win) {
  if (!w || !win)
    return {};
  const QPoint tl = w->mapTo(const_cast<QWidget *>(win), QPoint(0, 0));
  return QRect(tl, w->size());
}

void writeUiContactSheet(const fs::path &outPath, const std::vector<UiPanel> &panels,
                         unsigned checksRun, std::size_t failCount, double wallMs) {
  if (outPath.empty() || panels.empty())
    return;
  if (outPath.has_parent_path())
    fs::create_directories(outPath.parent_path());

  constexpr int kCols = 3;
  constexpr int kPW = 520;
  constexpr int kPH = 320;
  constexpr int kHdr = 32;
  constexpr int kPad = 10;
  constexpr int kBannerH = 46;

  const int rows = (int(panels.size()) + kCols - 1) / kCols;
  const int totalW = kCols * kPW + (kCols + 1) * kPad;
  const int totalH = kBannerH + kPad + rows * (kPH + kHdr + kPad) + kPad;

  QImage sheet(totalW, totalH, QImage::Format_ARGB32);
  sheet.fill(QColor(16, 20, 26));
  QPainter p(&sheet);
  p.setRenderHint(QPainter::TextAntialiasing, true);
  p.fillRect(0, 0, totalW, kBannerH, failCount == 0 ? QColor(20, 48, 34) : QColor(68, 22, 24));
  p.setPen(Qt::white);
  p.setFont(QFont("Sans", 13, QFont::Bold));
  p.drawText(kPad, 29,
             QString("Real UI / Input / HUD Round-Trip Audit  |  Checks: %1  |  Fails: %2  |  %3 ms")
                 .arg(checksRun)
                 .arg(failCount)
                 .arg(std::lround(wallMs)));

  for (std::size_t i = 0; i < panels.size(); ++i) {
    const auto &pl = panels[i];
    const int c = int(i) % kCols;
    const int r = int(i) / kCols;
    const int x = kPad + c * (kPW + kPad);
    const int y = kBannerH + kPad + r * (kPH + kHdr + kPad);
    p.fillRect(x, y, kPW, kHdr, pl.passed ? QColor(24, 68, 44) : QColor(120, 28, 30));
    p.setPen(Qt::white);
    p.setFont(QFont("Sans", 9, QFont::Bold));
    p.drawText(x + 8, y + 14, QString::fromStdString(pl.title));
    p.setPen(QColor(215, 228, 238));
    p.setFont(QFont("Sans", 8));
    p.drawText(x + 8, y + 27, QString::fromStdString(pl.subtitle));
    if (!pl.image.isNull()) {
      p.drawImage(x, y + kHdr,
                  pl.image.scaled(kPW, kPH, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    }
    p.setPen(pl.passed ? QColor(60, 120, 82) : QColor(220, 68, 68));
    p.drawRect(x, y, kPW - 1, kPH + kHdr - 1);
  }
  p.end();
  sheet.save(QString::fromStdString(outPath.string()));
}

void auditHudLayoutAtResolution(PureNativeBattleWindow &win, int w, int h, UiAudit &audit) {
  const std::string scope = "HUD_" + std::to_string(w) + "x" + std::to_string(h);
  win.resize(w, h);
  win.show();
  win.activateWindow();
  pumpEvents(60);

  const QRect winRect(0, 0, win.width(), win.height());
  const QRect vpRect = widgetRectInWindow(&win.viewport(), &win);
  const QRect topRect = widgetRectInWindow(win.hud().missionOverlay(), &win);
  const QRect mapRect = widgetRectInWindow(win.hud().minimap(), &win);
  const QRect spellRect = widgetRectInWindow(win.hud().wizardSpellBar(), &win);
  const QRect selRect = widgetRectInWindow(win.hud().selectionPanel(), &win);

  bool ok = true;
  ok &= audit.expect(win.width() == w && win.height() == h, scope, "WINDOW_SIZE",
                     "Expected " + std::to_string(w) + "x" + std::to_string(h) + " got " +
                         std::to_string(win.width()) + "x" + std::to_string(win.height()));
  ok &= audit.expect(vpRect.width() > 200 && vpRect.height() > 200, scope, "VIEWPORT_NONEMPTY",
                     "Viewport collapsed: " + std::to_string(vpRect.width()) + "x" +
                         std::to_string(vpRect.height()));

  const double vpAreaRatio =
      double(vpRect.width() * vpRect.height()) / double(std::max(1, win.width() * win.height()));
  ok &= audit.expect(vpAreaRatio >= 0.45, scope, "VIEWPORT_AREA_RATIO",
                     "Viewport area ratio too small: " + std::to_string(vpAreaRatio));

  auto checkInside = [&](const char *name, const QRect &r, const QWidget *widget) {
    if (!widget || !widget->isVisible())
      return;
    const bool inside = r.left() >= -2 && r.top() >= -2 && r.right() <= winRect.right() + 2 &&
                        r.bottom() <= winRect.bottom() + 2 && r.width() > 0 && r.height() > 0;
    ok &= audit.expect(inside, scope, std::string(name) + "_IN_BOUNDS",
                       std::string(name) + " rect=(" + std::to_string(r.left()) + "," +
                           std::to_string(r.top()) + "," + std::to_string(r.width()) + "x" +
                           std::to_string(r.height()) + ") outside window " +
                           std::to_string(winRect.width()) + "x" + std::to_string(winRect.height()));
  };
  const QRect orbRect = win.hud().manaOrb() ? widgetRectInWindow(win.hud().manaOrb(), &win) : QRect();
  checkInside("MISSION_OVERLAY", topRect, win.hud().missionOverlay());
  checkInside("MINIMAP", mapRect, win.hud().minimap());
  checkInside("SPELL_BAR", spellRect, win.hud().wizardSpellBar());
  checkInside("SELECTION_PANEL", selRect, win.hud().selectionPanel());
  checkInside("MANA_ORB", orbRect, win.hud().manaOrb());

  // Check pairwise non-overlap among the bottom dock panels + top mission overlay
  auto checkNoOverlap = [&](const char *aName, const QRect &a, const QWidget *aw,
                            const char *bName, const QRect &b, const QWidget *bw) {
    if (!aw || !bw || !aw->isVisible() || !bw->isVisible())
      return;
    const QRect inter = a.intersected(b);
    const bool noOverlap = inter.isEmpty() || (inter.width() <= 2 || inter.height() <= 2);
    ok &= audit.expect(noOverlap, scope, std::string(aName) + "_VS_" + bName + "_OVERLAP",
                       std::string(aName) + " overlaps " + bName + " by " +
                           std::to_string(inter.width()) + "x" + std::to_string(inter.height()));
  };
  checkNoOverlap("MINIMAP", mapRect, win.hud().minimap(), "SPELL_BAR", spellRect,
                 win.hud().wizardSpellBar());
  checkNoOverlap("SPELL_BAR", spellRect, win.hud().wizardSpellBar(), "SELECTION_PANEL", selRect,
                 win.hud().selectionPanel());
  checkNoOverlap("MINIMAP", mapRect, win.hud().minimap(), "SELECTION_PANEL", selRect,
                 win.hud().selectionPanel());
  checkNoOverlap("MANA_ORB", orbRect, win.hud().manaOrb(), "SPELL_BAR", spellRect,
                 win.hud().wizardSpellBar());
  checkNoOverlap("MANA_ORB", orbRect, win.hud().manaOrb(), "SELECTION_PANEL", selRect,
                 win.hud().selectionPanel());
  checkNoOverlap("TOP_OVERLAY", topRect, win.hud().missionOverlay(), "SPELL_BAR", spellRect,
                 win.hud().wizardSpellBar());

  // Verify every visible QPushButton in WizardSpellBar fits inside WizardSpellBar (no clipped buttons)
  const auto spellButtons = win.hud().wizardSpellBar()->findChildren<QPushButton *>();
  int visibleSpellBtns = 0;
  for (const auto *btn : spellButtons) {
    if (!btn->isVisible())
      continue;
    ++visibleSpellBtns;
    const QRect br = widgetRectInWindow(btn, &win);
    const bool fits = br.left() >= spellRect.left() - 2 && br.right() <= spellRect.right() + 2 &&
                      br.top() >= spellRect.top() - 2 && br.bottom() <= spellRect.bottom() + 2 &&
                      br.width() >= 14 && br.height() >= 14;
    ok &= audit.expect(fits, scope, "SPELL_BTN_CLIP",
                       "Button '" + btn->text().toStdString() + "' rect=(" +
                           std::to_string(br.left()) + "," + std::to_string(br.top()) + "," +
                           std::to_string(br.width()) + "x" + std::to_string(br.height()) +
                           ") clipped outside spellBar (" + std::to_string(spellRect.left()) + "," +
                           std::to_string(spellRect.top()) + "," + std::to_string(spellRect.width()) +
                           "x" + std::to_string(spellRect.height()) + ")");
  }
  ok &= audit.expect(visibleSpellBtns >= 1, scope, "SPELL_BTNS_VISIBLE",
                     "Expected >=1 visible spell button in WizardSpellBar");

  audit.panels.push_back(
      {"Battle HUD " + std::to_string(w) + "x" + std::to_string(h),
       "vp=" + std::to_string(int(vpAreaRatio * 100.0)) + "% btns=" +
           std::to_string(visibleSpellBtns),
       ok, win.grab().toImage()});
}

void auditBattleRealInputs(PureNativeBattleWindow &win, const fs::path &ckptDir, UiAudit &audit) {
  const std::string scope = "BATTLE_INPUT";
  win.resize(1280, 720);
  win.show();
  win.activateWindow();
  win.viewport().setFocus();
  pumpEvents(60);

  // Dismiss any opening dialogue first via real Space key
  if (win.dialogueCardWidget() && win.dialogueCardWidget()->isVisible()) {
    QTest::keyClick(&win, Qt::Key_Space);
    pumpEvents(40);
    audit.expect(!win.dialogueCardWidget()->isVisible(), scope, "DIALOGUE_SPACE_DISMISS",
                 "Space key did not dismiss opening dialogue card");
  }

  // 1. Hotkey R -> Roof Removal toggle
  const bool roof0 = win.isRoofRemovalActive();
  QTest::keyClick(&win, Qt::Key_R);
  pumpEvents(30);
  const bool roof1 = win.isRoofRemovalActive();
  QTest::keyClick(&win, Qt::Key_R);
  pumpEvents(30);
  const bool roof2 = win.isRoofRemovalActive();
  audit.expect(roof1 != roof0 && roof2 == roof0, scope, "HOTKEY_R_ROOF_TOGGLE",
               "R key failed roof toggle: " + std::to_string(roof0) + "->" + std::to_string(roof1) +
                   "->" + std::to_string(roof2));

  // 2. Hotkey Space -> Pause / Resume toggle
  win.resumeBattle();
  pumpEvents(25);
  const bool run0 = win.isBattleRunning();
  QTest::keyClick(&win.viewport(), Qt::Key_Space);
  pumpEvents(30);
  const bool run1 = win.isBattleRunning();
  QTest::keyClick(&win.viewport(), Qt::Key_Space);
  pumpEvents(30);
  const bool run2 = win.isBattleRunning();
  audit.expect(run0 && !run1 && run2, scope, "HOTKEY_SPACE_PAUSE_RESUME",
               "Space key failed pause/resume: " + std::to_string(run0) + "->" +
                   std::to_string(run1) + "->" + std::to_string(run2));
  win.pauseBattle(); // Keep simulation deterministic during mouse/cursor checks
  pumpEvents(25);

  // 3. Hotkeys Q and E -> Camera rotation CCW & CW
  const unsigned view0 = win.session()->scene().camera().view & 3u;
  QTest::keyClick(&win.viewport(), Qt::Key_E);
  pumpEvents(30);
  const unsigned viewAfterE = win.session()->scene().camera().view & 3u;
  QTest::keyClick(&win.viewport(), Qt::Key_Q);
  pumpEvents(30);
  const unsigned viewAfterQ = win.session()->scene().camera().view & 3u;
  audit.expect(viewAfterE == ((view0 + 1u) & 3u) && viewAfterQ == view0, scope,
               "HOTKEY_QE_CAMERA_ROTATE",
               "Q/E camera rotation failed: v0=" + std::to_string(view0) +
                   " afterE=" + std::to_string(viewAfterE) +
                   " afterQ=" + std::to_string(viewAfterQ));

  // 4. Hotkey F3 -> Performance HUD toggle
  const bool perf0 = win.isPerformanceHudVisible();
  QTest::keyClick(&win, Qt::Key_F3);
  pumpEvents(25);
  const bool perf1 = win.isPerformanceHudVisible();
  QTest::keyClick(&win, Qt::Key_F3);
  pumpEvents(25);
  audit.expect(perf1 != perf0, scope, "HOTKEY_F3_PERF_HUD",
               "F3 shortcut did not toggle performance HUD");

  // 5. Hotkey Home -> Center camera on player wizard
  QTest::keyClick(&win, Qt::Key_Home);
  pumpEvents(30);

  // Locate player wizard, friendly ally (or summon one), enemy actor, and walkable ground
  const auto *sess = win.session();
  audit.expect(sess != nullptr, scope, "SESSION_READY", "Battle session null");
  if (!sess)
    return;

  // Helper to project a world cell to GlViewport widget coordinates
  auto cellToViewportPos = [&](game::Point cell) -> std::optional<QPoint> {
    const auto sp = win.session()->projectCellToScreen(cell);
    if (!sp)
      return std::nullopt;
    return win.toWidgetPoint(*sp);
  };

  // Ensure we have a second friendly unit: click Summon Brownie in WizardSpellBar ->
  // verify CursorKind::cast aim mode -> click walkable ground to cast & spawn Brownie!
  const auto spellBtns = win.hud().wizardSpellBar()->findChildren<QPushButton *>();
  QPushButton *summonBtn = nullptr;
  QPushButton *targetedBtn = nullptr;
  for (auto *b : spellBtns) {
    if (!b->isVisible() || !b->isEnabled())
      continue;
    const QString tip = (b->text() + " " + b->toolTip()).toLower();
    if (!summonBtn && (tip.contains("brownie") || tip.contains("zombie") || tip.contains("elf") ||
                       tip.contains("summon"))) {
      summonBtn = b;
    } else if (!targetedBtn &&
               (tip.contains("fireball") || tip.contains("magic sphere") || tip.contains("bolt") ||
                tip.contains("lightning") || tip.contains("cure"))) {
      targetedBtn = b;
    }
  }
  if (summonBtn) {
    const auto castsBefore =
        sess->committed().native.wizards ? sess->committed().native.wizards->casts : 0u;
    const auto w0 = sess->committed().world.creatures.at(0).ai.position;
    win.centerCameraOnCell({w0.x, w0.y, w0.z});
    pumpEvents(30);
    QTest::mouseClick(summonBtn, Qt::LeftButton);
    pumpEvents(30);
    // Hover walkable ground beside wizard -> must show CursorKind::cast while aiming
    const game::Point aimCell{w0.x + 1, w0.y, w0.z};
    if (const auto aimPt = cellToViewportPos(aimCell)) {
      QTest::mouseMove(&win.viewport(), *aimPt);
      pumpEvents(30);
      audit.expect(win.inputRouter().currentCursorKind() == hud::CursorKind::cast, scope,
                   "HUD_SPELL_AIM_CURSOR",
                   "Clicking summon spell button did not activate CursorKind::cast");
      QTest::mouseClick(&win.viewport(), Qt::RightButton, Qt::NoModifier, *aimPt);
      pumpEvents(30);
    }
    win.stepSimulationTicksForTests(18);
    pumpEvents(30);
    // Summon stays armed after placing the first Brownie: summon a second Brownie on the
    // opposite side directly without re-clicking the spell button, so drag-box multi-selects >= 2
    // combat creatures.
    audit.expect(win.lastHudSnapshot().aimingSpellId.has_value(), scope,
                 "HUD_SUMMON_STAYS_ARMED",
                 "Summon spell cancelled aiming mode after placing the first creature");
    const game::Point aimCell2{w0.x - 1, w0.y, w0.z};
    if (const auto aimPt2 = cellToViewportPos(aimCell2)) {
      QTest::mouseMove(&win.viewport(), *aimPt2);
      pumpEvents(25);
      QTest::mouseClick(&win.viewport(), Qt::RightButton, Qt::NoModifier, *aimPt2);
      pumpEvents(25);
      win.stepSimulationTicksForTests(18);
      pumpEvents(25);
    }
    // Exit summon targeting mode via Esc before testing normal unit selection clicks.
    QTest::keyClick(&win.viewport(), Qt::Key_Escape);
    pumpEvents(25);
    audit.expect(!win.lastHudSnapshot().aimingSpellId.has_value(), scope,
                 "HUD_SUMMON_ESC_CANCEL",
                 "Pressing Escape did not cancel persistent summon aiming mode");
    const auto castsAfter =
        sess->committed().native.wizards ? sess->committed().native.wizards->casts : 0u;
    audit.expect(castsAfter > castsBefore, scope, "HUD_SPELL_BUTTON_CLICK",
                 "Clicking real WizardSpellBar button '" + summonBtn->text().toStdString() +
                     "' + right-clicking ground did not cast spell (castsBefore=" +
                     std::to_string(castsBefore) + " after=" + std::to_string(castsAfter) + ")");
  }

  // Advance a few ticks if needed so opening Redcap enemies deploy into visible range
  for (int stepTry = 0; stepTry < 4; ++stepTry) {
    if (win.dialogueCardWidget() && win.dialogueCardWidget()->isVisible()) {
      QTest::keyClick(&win, Qt::Key_Space);
      pumpEvents(25);
    }
    const auto &cur = win.session()->committed();
    bool hasVisibleEnemy = false;
    for (unsigned i = 1u; i < cur.world.creatures.size(); ++i) {
      const auto &a = cur.world.creatures[i];
      if (a.ai.active && a.ai.health > 0 && a.ai.owner != 0 && a.ai.visible[0] > 0) {
        hasVisibleEnemy = true;
        break;
      }
    }
    if (hasVisibleEnemy)
      break;
    win.stepSimulationTicksForTests(12);
    pumpEvents(25);
  }
  if (win.dialogueCardWidget() && win.dialogueCardWidget()->isVisible()) {
    QTest::keyClick(&win, Qt::Key_Space);
    pumpEvents(25);
  }

  // Find living player wizard (slot 0), another friendly unit, and a visible enemy unit
  const auto &st = win.session()->committed();
  const auto wizPos = st.world.creatures.at(0).ai.position;
  win.centerCameraOnCell({wizPos.x, wizPos.y, wizPos.z});
  pumpEvents(30);

  std::vector<unsigned> allySlots;
  std::optional<unsigned> enemySlot;
  for (unsigned i = 1u; i < st.world.creatures.size(); ++i) {
    const auto &a = st.world.creatures[i];
    if (!a.ai.active || a.ai.health == 0)
      continue;
    if (a.ai.owner == 0)
      allySlots.push_back(i);
    else if (a.ai.owner != 0 && a.ai.visible[0] > 0 && !enemySlot)
      enemySlot = i;
  }

  // 6. Real Left-Click on Player Wizard -> Selection
  if (const auto wizPt = cellToViewportPos({wizPos.x, wizPos.y, wizPos.z})) {
    const QPoint clickPt(wizPt->x(), wizPt->y() - 8);
    QTest::mouseMove(&win.viewport(), clickPt);
    pumpEvents(30);
    QTest::mouseClick(&win.viewport(), Qt::LeftButton, Qt::NoModifier, clickPt);
    pumpEvents(30);
    const bool selectedWiz = !win.members().empty() && win.members().front().slot == 0u;
    audit.expect(selectedWiz, scope, "MOUSE_LEFT_CLICK_SELECT_WIZARD",
                 "Left-clicking projected wizard did not select slot 0 (selected count=" +
                     std::to_string(win.members().size()) + ")");
  }

  // 7. Real Control Groups via Ctrl+1 and 1 hotkeys
  if (!win.members().empty()) {
    QTest::keyClick(&win.viewport(), Qt::Key_1, Qt::ControlModifier);
    pumpEvents(30);
    const bool assignedG1 = !win.controlGroups().recall(1).empty();
    // Switch selection or verify recall via Key_1
    QTest::keyClick(&win.viewport(), Qt::Key_1, Qt::NoModifier);
    pumpEvents(30);
    const bool recalledG1 = !win.members().empty();
    audit.expect(assignedG1 && recalledG1, scope, "HOTKEY_CONTROL_GROUP_1",
                 "Ctrl+1 / 1 failed: assigned=" + std::to_string(assignedG1) +
                     " recalled=" + std::to_string(recalledG1));
  }

  // 8. Hotkey C (Commander Mode) + Real Drag-Box Selection around wizard + ally
  QTest::keyClick(&win.viewport(), Qt::Key_C);
  pumpEvents(30);
  {
    const auto *cmdBar = win.hud().selectionPanel()->findChild<QWidget *>("hudCommanderBar");
    audit.expect(cmdBar != nullptr && cmdBar->isVisible(), scope, "HOTKEY_C_COMMANDER_MODE",
                 "Pressing C did not enable Commander mode bar");
  }
  if (allySlots.size() >= 2u) {
    const auto &curSt = win.session()->committed();
    const auto posA = curSt.world.creatures.at(allySlots[0]).ai.position;
    const auto posB = curSt.world.creatures.at(allySlots[1]).ai.position;
    const auto pA = cellToViewportPos({posA.x, posA.y, posA.z});
    const auto pB = cellToViewportPos({posB.x, posB.y, posB.z});
    if (pA && pB) {
      const QPoint tl(std::max(10, std::min(pA->x(), pB->x()) - 55),
                      std::max(10, std::min(pA->y(), pB->y()) - 65));
      const QPoint br(std::min(win.viewport().width() - 10, std::max(pA->x(), pB->x()) + 55),
                      std::min(win.viewport().height() - 10, std::max(pA->y(), pB->y()) + 40));
      QTest::mousePress(&win.viewport(), Qt::LeftButton, Qt::NoModifier, tl);
      pumpEvents(20);
      QTest::mouseMove(&win.viewport(), QPoint((tl.x() + br.x()) / 2, (tl.y() + br.y()) / 2));
      pumpEvents(20);
      QTest::mouseMove(&win.viewport(), br);
      pumpEvents(20);
      const auto dragCur = win.inputRouter().currentCursorKind();
      QTest::mouseRelease(&win.viewport(), Qt::LeftButton, Qt::NoModifier, br);
      pumpEvents(40);
      std::string selSlots;
      for (const auto &m : win.members())
        selSlots += std::to_string(m.slot) + ",";
      audit.expect(win.members().size() >= 2u, scope, "MOUSE_DRAG_BOX_MULTISELECT",
                   "Drag-box around allies #" + std::to_string(allySlots[0]) + "(" +
                       std::to_string(pA->x()) + "," + std::to_string(pA->y()) + ")+#" +
                       std::to_string(allySlots[1]) + "(" + std::to_string(pB->x()) + "," +
                       std::to_string(pB->y()) + ") box=[" + std::to_string(tl.x()) + "," +
                       std::to_string(tl.y()) + ".." + std::to_string(br.x()) + "," +
                       std::to_string(br.y()) + "] selected " +
                       std::to_string(win.members().size()) + " units [" + selSlots +
                       "] (expected >=2; dragCursor=" + std::to_string(unsigned(dragCur)) + ")");
    }
  }

  // 9. Real Mouse Hover -> Cursor State Verification (Ground Move, World Object Pickup, Chest, Enemy Attack, Spell Cast Aim)
  // 9a. Hover open walkable ground -> CursorKind::move
  {
    const game::Point groundCell{wizPos.x + 2, wizPos.y, wizPos.z};
    if (const auto gpt = cellToViewportPos(groundCell)) {
      QTest::mouseMove(&win.viewport(), *gpt);
      pumpEvents(35);
      const auto ck = win.inputRouter().currentCursorKind();
      audit.expect(ck == hud::CursorKind::move || ck == hud::CursorKind::select, scope,
                   "CURSOR_HOVER_GROUND",
                   "Hovering ground with selection gave unexpected cursor=" +
                       std::to_string(unsigned(ck)));
      // Real Right-Click Move Order!
      QTest::mouseClick(&win.viewport(), Qt::RightButton, Qt::NoModifier, *gpt);
      pumpEvents(30);
      const auto beforeFine = win.session()->committed().world.creatures.at(0).finePosition;
      const auto &membersBefore = win.members();
      unsigned movingSlot = !membersBefore.empty() ? membersBefore.front().slot : 0u;
      const auto beforeSelFine =
          win.session()->committed().world.creatures.at(movingSlot).finePosition;
      win.stepSimulationTicksForTests(12);
      pumpEvents(30);
      const auto afterFine = win.session()->committed().world.creatures.at(0).finePosition;
      const auto afterSelFine =
          win.session()->committed().world.creatures.at(movingSlot).finePosition;
      const bool moved = !(beforeFine.x == afterFine.x && beforeFine.y == afterFine.y) ||
                         !(beforeSelFine.x == afterSelFine.x && beforeSelFine.y == afterSelFine.y);
      audit.expect(moved, scope, "MOUSE_RIGHT_CLICK_MOVE_ORDER",
                   "Right-clicking ground did not move selected unit #" +
                       std::to_string(movingSlot) + " (members=" +
                       std::to_string(membersBefore.size()) + ")");
    }
  }

  // 9b. Spawn Mana Sprite & Chest -> Hover verifies pickupObject & openChest cursors
  {
    const auto curWiz = win.session()->committed().world.creatures.at(0).ai.position;
    win.centerCameraOnCell({curWiz.x, curWiz.y, curWiz.z});
    pumpEvents(25);

    command_session::NativeWorldObject manaObj{};
    manaObj.active = true;
    manaObj.objectType = 19u; // Mana Sprite
    manaObj.category = command_session::NativeWorldObjectKind::manaArtifact;
    manaObj.position = {curWiz.x + 3, curWiz.y, curWiz.z};
    (void)win.spawnWorldObject(manaObj);

    command_session::NativeWorldObject chestObj{};
    chestObj.active = true;
    chestObj.objectType = 50u; // Chest
    chestObj.category = command_session::NativeWorldObjectKind::chest;
    chestObj.position = {curWiz.x - 3, curWiz.y, curWiz.z};
    (void)win.spawnWorldObject(chestObj);
    pumpEvents(35);

    if (const auto mpt = cellToViewportPos({manaObj.position.x, manaObj.position.y, manaObj.position.z})) {
      QTest::mouseMove(&win.viewport(), QPoint(mpt->x(), mpt->y() - 6));
      pumpEvents(35);
      const auto ck = win.inputRouter().currentCursorKind();
      audit.expect(ck == hud::CursorKind::pickupObject, scope, "CURSOR_HOVER_PICKUP",
                   "Hovering Mana Sprite gave cursor=" + std::to_string(unsigned(ck)) +
                       " expected pickupObject(" +
                       std::to_string(unsigned(hud::CursorKind::pickupObject)) + ")");
    }
    if (const auto cpt = cellToViewportPos({chestObj.position.x, chestObj.position.y, chestObj.position.z})) {
      QTest::mouseMove(&win.viewport(), QPoint(cpt->x(), cpt->y() - 6));
      pumpEvents(35);
      const auto ck = win.inputRouter().currentCursorKind();
      audit.expect(ck == hud::CursorKind::openChest, scope, "CURSOR_HOVER_CHEST",
                   "Hovering Chest gave cursor=" + std::to_string(unsigned(ck)) +
                       " expected openChest(" +
                       std::to_string(unsigned(hud::CursorKind::openChest)) + ")");
    }
  }

  // 9c. Hover Enemy -> CursorKind::attack (re-query live visible enemy after wizard moved in 9a)
  {
    std::optional<unsigned> liveEnemy;
    const auto &curSt = win.session()->committed();
    for (unsigned i = 1u; i < curSt.world.creatures.size(); ++i) {
      const auto &a = curSt.world.creatures[i];
      if (a.ai.active && a.ai.health > 0 && a.ai.owner != 0 && a.ai.visible[0] > 0) {
        liveEnemy = i;
        break;
      }
    }
    if (!liveEnemy)
      liveEnemy = enemySlot;
    if (liveEnemy && curSt.world.creatures.at(*liveEnemy).ai.active &&
        curSt.world.creatures.at(*liveEnemy).ai.health > 0) {
      const auto enPos = curSt.world.creatures.at(*liveEnemy).ai.position;
      win.centerCameraOnCell({enPos.x, enPos.y, enPos.z});
      pumpEvents(35);
      if (const auto ept = cellToViewportPos({enPos.x, enPos.y, enPos.z})) {
        QTest::mouseMove(&win.viewport(), QPoint(ept->x(), ept->y() - 8));
        pumpEvents(35);
        const auto ck = win.inputRouter().currentCursorKind();
        audit.expect(ck == hud::CursorKind::attack, scope, "CURSOR_HOVER_ENEMY",
                     "Hovering enemy slot " + std::to_string(*liveEnemy) + " gave cursor=" +
                         std::to_string(unsigned(ck)) + " expected attack(" +
                         std::to_string(unsigned(hud::CursorKind::attack)) + ")");
      }
    }
  }

  // 9d. Click targeted spell button -> aim mode -> left-click cancels cleanly (Chaos.exe 0x004fdad0)
  if (targetedBtn) {
    QTest::mouseClick(targetedBtn, Qt::LeftButton);
    pumpEvents(30);
    QTest::mouseClick(&win.viewport(), Qt::LeftButton, Qt::NoModifier,
                      QPoint(win.viewport().width() / 2, win.viewport().height() / 2));
    pumpEvents(30);
    audit.expect(!win.lastHudSnapshot().aimingSpellId.has_value(), scope,
                 "TARGETED_SPELL_AIM_CANCEL",
                 "Targeted spell aim did not cancel on left-click");
  }

  // 10. Hotkey F5 (Quick Save) & F8 (Quick Load)
  {
    fs::create_directories(ckptDir);
    QTest::keyClick(&win, Qt::Key_F5);
    pumpEvents(60);
    const auto savedPath = win.lastQuickSavePath();
    const bool saveOk = savedPath.has_value() && fs::exists(*savedPath);
    audit.expect(saveOk, scope, "HOTKEY_F5_QUICKSAVE",
                 "F5 quick-save did not write a checkpoint file");
    if (saveOk) {
      QTest::keyClick(&win, Qt::Key_F8);
      pumpEvents(80);
      audit.expect(win.isSessionReady(), scope, "HOTKEY_F8_QUICKLOAD",
                   "F8 quick-load left battle session unready");
    }
  }

  // 11. Hotkey Escape -> opens & closes in-battle mini menu
  {
    QTest::keyClick(&win.viewport(), Qt::Key_Escape);
    pumpEvents(40);
    const bool opened = win.miniMenuWidget() && win.miniMenuWidget()->isVisible();
    if (opened) {
      QTest::keyClick(&win, Qt::Key_Escape);
      pumpEvents(40);
    }
    audit.expect(opened, scope, "HOTKEY_ESC_MINIMENU",
                 "Escape key did not open in-battle mini menu");
  }
}

void saveDump(const fs::path &dumpDir, const std::string &name, QWidget &w) {
  if (dumpDir.empty())
    return;
  fs::create_directories(dumpDir);
  w.grab().toImage().save(QString::fromStdString((dumpDir / (name + ".png")).string()));
}

void auditInteractiveNonOverlap(QWidget *screenWidget, const std::string &scope, UiAudit &audit) {
  if (!screenWidget || !screenWidget->isVisible())
    return;
  const QRect bounds(0, 0, screenWidget->width(), screenWidget->height());
  std::vector<std::pair<std::string, QRect>> controls;
  for (QWidget *child : screenWidget->findChildren<QWidget *>()) {
    if (!child || !child->isVisibleTo(screenWidget) || child == screenWidget)
      continue;
    const bool isInteractive =
        qobject_cast<QPushButton *>(child) || qobject_cast<QRadioButton *>(child) ||
        qobject_cast<QCheckBox *>(child) || qobject_cast<QComboBox *>(child) ||
        qobject_cast<QSlider *>(child);
    if (!isInteractive)
      continue;
    // Skip transparent hit overlays that intentionally overlap artwork or have zero text.
    const QRect r = widgetRectInWindow(child, screenWidget);
    if (r.isEmpty())
      continue;
    const std::string name =
        child->objectName().isEmpty() ? child->metaObject()->className() : child->objectName().toStdString();
    const bool inside = r.left() >= -2 && r.top() >= -2 && r.right() <= bounds.right() + 2 &&
                        r.bottom() <= bounds.bottom() + 2;
    audit.expect(inside, scope, "CTRL_IN_BOUNDS_" + name,
                 name + " rect=(" + std::to_string(r.left()) + "," + std::to_string(r.top()) +
                     "," + std::to_string(r.width()) + "x" + std::to_string(r.height()) +
                     ") outside " + std::to_string(bounds.width()) + "x" +
                     std::to_string(bounds.height()));
    controls.emplace_back(name, r);
  }
  for (std::size_t i = 0; i < controls.size(); ++i) {
    for (std::size_t j = i + 1; j < controls.size(); ++j) {
      const QRect inter = controls[i].second.intersected(controls[j].second);
      if (inter.width() > 3 && inter.height() > 3) {
        audit.expect(false, scope, "CTRL_OVERLAP",
                     controls[i].first + " overlaps " + controls[j].first + " by " +
                         std::to_string(inter.width()) + "x" + std::to_string(inter.height()));
      }
    }
  }
}

void auditCampaignWindowResolutions(const fs::path &installRoot, const fs::path &saveDir,
                                    const fs::path &dumpDir, UiAudit &audit) {
  PureNativeCampaignOptions opts;
  opts.assetsRoot = installRoot;
  opts.saveDir = saveDir;
  opts.enableAudio = true;
  opts.silentAudio = true;
  opts.enableCutscenes = false;

  PureNativeCampaignWindow camp(opts);
  QString err;
  if (!audit.expect(camp.loadAssets(&err), "CAMPAIGN_UI", "LOAD_ASSETS",
                    "loadAssets failed: " + err.toStdString())) {
    return;
  }

  const std::array<std::pair<int, int>, 4> resolutions = {
      {{640, 480}, {800, 600}, {1280, 720}, {1920, 1080}}};
  for (const auto &[w, h] : resolutions) {
    const std::string resTag = std::to_string(w) + "x" + std::to_string(h);
    const std::string scope = "CAMPAIGN_" + resTag;
    camp.resize(w, h);
    camp.show();
    pumpEvents(40);

    bool ok = true;
    camp.showMainMenu();
    pumpEvents(35);
    ok &= audit.expect(camp.currentScreen() == PureNativeCampaignWindow::Screen::MainMenu, scope,
                       "SCREEN_MAIN_MENU", "MainMenu did not activate");
    ok &= audit.expect(camp.mainMenuWidget() && camp.mainMenuWidget()->isVisible(), scope,
                       "MAIN_MENU_VISIBLE", "MainMenuWidget not visible");
    auditInteractiveNonOverlap(camp.mainMenuWidget(), scope + "_MAIN_MENU", audit);
    if (w != 1920)
      saveDump(dumpDir, "native_main_menu_" + resTag, camp);

    QString stepErr;
    ok &= audit.expect(camp.openPreferences(&stepErr), scope, "OPEN_PREFERENCES",
                       "openPreferences failed: " + stepErr.toStdString());
    pumpEvents(35);
    auditInteractiveNonOverlap(camp.preferencesWidget(), scope + "_PREFERENCES", audit);
    if (w != 1920)
      saveDump(dumpDir, "native_preferences_" + resTag, camp);

    camp.showMainMenu();
    pumpEvents(25);
    ok &= audit.expect(camp.startNewCampaign(&stepErr), scope, "START_NEW_CAMPAIGN",
                       "startNewCampaign failed: " + stepErr.toStdString());
    pumpEvents(40);
    ok &= audit.expect(camp.currentScreen() == PureNativeCampaignWindow::Screen::RealmViewer, scope,
                       "SCREEN_REALM_VIEWER", "RealmViewer did not activate");
    if (w != 1920) {
      // Hover first region in RealmViewer to also inspect authentic canvas tooltip
      if (auto *rv = camp.realmViewerWidget()) {
        if (auto *regBtn = rv->findChild<QPushButton *>("realmViewerRegion0")) {
          QTest::mouseMove(rv, regBtn->geometry().center());
          pumpEvents(25);
        }
      }
      saveDump(dumpDir, "native_realm_viewer_" + resTag, camp);
    }

    const QString firstRegionId =
        !camp.regions()[0].empty() ? camp.regions()[0].front().id : QStringLiteral("celtic_1");
    ok &= audit.expect(camp.openRegionEntry(firstRegionId, &stepErr), scope, "OPEN_REGION_ENTRY",
                       "openRegionEntry failed: " + stepErr.toStdString());
    pumpEvents(35);
    ok &= audit.expect(camp.currentScreen() == PureNativeCampaignWindow::Screen::RegionEntry, scope,
                       "SCREEN_REGION_ENTRY", "RegionEntry did not activate");
    auditInteractiveNonOverlap(camp.regionEntryWidget(), scope + "_REGION_ENTRY", audit);
    if (w != 1920)
      saveDump(dumpDir, "native_region_entry_" + resTag, camp);

    if (w != 1920) {
      if (camp.openCharacterScreen(&stepErr)) {
        pumpEvents(35);
        auditInteractiveNonOverlap(camp.characterScreenWidget(), scope + "_CHARACTER", audit);
        saveDump(dumpDir, "native_character_" + resTag, camp);
      }
      if (camp.openSpellbox(&stepErr)) {
        pumpEvents(35);
        auditInteractiveNonOverlap(camp.spellboxWidget(), scope + "_SPELLBOX", audit);
        saveDump(dumpDir, "native_spellbox_" + resTag, camp);
      }
      if (camp.openGrimoire(&stepErr)) {
        pumpEvents(35);
        saveDump(dumpDir, "native_grimoire_" + resTag, camp);
        if (w == 800 && camp.grimoireWidget()) {
          QString gErr;
          // Open Celtic chapter (chapter 1) so left/right open-book tab split matches wine_grimoire.png
          if (camp.grimoireWidget()->setLocation({1, 0, 0, 0}, &gErr)) {
            pumpEvents(30);
            saveDump(dumpDir, "native_grimoire_celtic_800x600", camp);
          }
        }
      }
      if (camp.openMiniMenu(&stepErr)) {
        pumpEvents(35);
        auditInteractiveNonOverlap(camp.miniMenuWidget(), scope + "_MINIMENU", audit);
        saveDump(dumpDir, "native_minimenu_campaign_" + resTag, camp);
      }
      if (camp.openLoadGame(&stepErr)) {
        pumpEvents(35);
        auditInteractiveNonOverlap(camp.loadGameWidget(), scope + "_LOAD_GAME", audit);
        saveDump(dumpDir, "native_load_game_" + resTag, camp);
      }
      if (camp.openSaveGame(&stepErr)) {
        pumpEvents(35);
        auditInteractiveNonOverlap(camp.saveGameWidget(), scope + "_SAVE_GAME", audit);
        saveDump(dumpDir, "native_save_game_" + resTag, camp);
      }
      if (camp.openSpellResearch(&stepErr)) {
        pumpEvents(35);
        auditInteractiveNonOverlap(camp.spellResearchWidget(), scope + "_SPELL_RESEARCH", audit);
        saveDump(dumpDir, "native_spell_research_" + resTag, camp);
      }
      if (camp.openQuickBattleSetup(&stepErr)) {
        pumpEvents(35);
        audit.expect(camp.width() == w && camp.height() == h, scope + "_QUICK_BATTLE_SETUP",
                     "QUICK_BATTLE_WINDOW_SIZE",
                     "QuickBattleSetup pushed window from " + resTag + " to " +
                         std::to_string(camp.width()) + "x" + std::to_string(camp.height()));
        auditInteractiveNonOverlap(camp.quickBattleSetupWidget(), scope + "_QUICK_BATTLE_SETUP",
                                   audit);
        saveDump(dumpDir, "native_quick_battle_setup_" + resTag, camp);
      }
      if (camp.openQuickBattleMapSelection(&stepErr)) {
        pumpEvents(35);
        audit.expect(camp.width() == w && camp.height() == h, scope + "_MAP_SELECTION",
                     "MAP_SELECTION_WINDOW_SIZE",
                     "MapSelection pushed window from " + resTag + " to " +
                         std::to_string(camp.width()) + "x" + std::to_string(camp.height()));
        auditInteractiveNonOverlap(camp.quickBattleMapSelectionWidget(), scope + "_MAP_SELECTION",
                                   audit);
        saveDump(dumpDir, "native_map_selection_" + resTag, camp);
      }
      {
        BattleResultWidget br;
        QString brErr;
        if (br.loadAssets(QString::fromStdString(installRoot.string()),
                          BattleResultWidget::Outcome::Victory, &brErr)) {
          BattleResultWidget::Results res;
          res.title = QStringLiteral("The Forest of Pain");
          res.rewards[0] = {QStringLiteral("Defeated Camulos"), QStringLiteral("250")};
          res.rewards[1] = {QStringLiteral("Found Brimstone"), QStringLiteral("50")};
          res.rewards[2] = {QStringLiteral("Found Mandrake"), QStringLiteral("50")};
          res.rewards[3] = {QStringLiteral("Found Holly"), QStringLiteral("50")};
          res.rewards[4] = {QStringLiteral("Found Phoenix Feather"), QStringLiteral("75")};
          res.rewards[5] = {QStringLiteral("Kept Brownies Alive"), QStringLiteral("100")};
          res.rewards[6] = {QStringLiteral("Speed Bonus"), QStringLiteral("125")};
          res.totalPoints = QStringLiteral("700");
          res.maximumPoints = QStringLiteral("700");
          res.summary = QStringLiteral("You have conquered The Forest of Pain and claimed its secrets.");
          br.setResults(res);
          br.resize(w, h);
          br.show();
          pumpEvents(30);
          auditInteractiveNonOverlap(&br, scope + "_BATTLE_RESULT_VICTORY", audit);
          saveDump(dumpDir, "native_battle_result_victory_" + resTag, br);
        }
        if (br.loadAssets(QString::fromStdString(installRoot.string()),
                          BattleResultWidget::Outcome::Defeat, &brErr)) {
          BattleResultWidget::Results res;
          res.title = QStringLiteral("The Forest of Pain");
          res.summary = QStringLiteral("Cornelius was defeated by Camulos in the Forest of Pain.");
          br.setResults(res);
          br.resize(w, h);
          br.show();
          pumpEvents(30);
          auditInteractiveNonOverlap(&br, scope + "_BATTLE_RESULT_DEFEAT", audit);
          saveDump(dumpDir, "native_battle_result_defeat_" + resTag, br);
        }
      }
      {
        QuickBattleResultWidget qbr;
        QString qbrErr;
        if (qbr.loadAssets(QString::fromStdString(installRoot.string()), &qbrErr)) {
          QuickBattleResultWidget::Results res;
          res.primaryAction = QuickBattleResultWidget::PrimaryAction::Continue;
          res.canQuit = true;
          res.players[0] = {true, QStringLiteral("Cornelius"), QStringLiteral("P1"),
                            QStringLiteral("12"), QStringLiteral("1"), QStringLiteral("0"),
                            QStringLiteral("1450")};
          res.players[1] = {true, QStringLiteral("Camulos"), QStringLiteral("P2"),
                            QStringLiteral("7"), QStringLiteral("3"), QStringLiteral("100"),
                            QStringLiteral("820")};
          res.players[2] = {true, QStringLiteral("Ariadne"), QStringLiteral("P3"),
                            QStringLiteral("5"), QStringLiteral("4"), QStringLiteral("50"),
                            QStringLiteral("540")};
          res.players[3] = {true, QStringLiteral("Lucifer"), QStringLiteral("P4"),
                            QStringLiteral("2"), QStringLiteral("6"), QStringLiteral("0"),
                            QStringLiteral("190")};
          qbr.setResults(res);
          qbr.resize(w, h);
          qbr.show();
          pumpEvents(30);
          auditInteractiveNonOverlap(&qbr, scope + "_QUICK_BATTLE_RESULT", audit);
          saveDump(dumpDir, "native_quick_battle_result_" + resTag, qbr);
        }
      }
    }

    if (w == 1280 && h == 720) {
      camp.openRegionEntry(firstRegionId, &stepErr);
      pumpEvents(25);
      audit.panels.push_back({"Campaign MainMenu/Realm/Region 1280x720",
                              "RegionEntry visible", ok, camp.grab().toImage()});
    }
    if (w == 800 && h == 600) {
      camp.openRegionEntry(firstRegionId, &stepErr);
      pumpEvents(25);
      audit.panels.push_back({"Campaign RegionEntry 800x600", "4:3 min res", ok,
                              camp.grab().toImage()});
    }
    if (w == 1920 && h == 1080) {
      camp.openRegionEntry(firstRegionId, &stepErr);
      pumpEvents(25);
      audit.panels.push_back({"Campaign RegionEntry 1920x1080", "16:9 FullHD", ok,
                              camp.grab().toImage()});
    }
  }
}

void dumpBattleVisualStates(const fs::path &installRoot, const fs::path &ckptDir,
                            const fs::path &dumpDir, UiAudit &audit) {
  if (dumpDir.empty())
    return;
  const std::array<std::pair<int, int>, 3> sizes = {{{640, 480}, {800, 600}, {1280, 720}}};

  // 1. Celtic 1: opening speech, clean HUD + commander + spell aiming, scroll viewer, mini menu, confirm modal
  {
    PureNativeBattleOptions opts;
    opts.assetsRoot = installRoot;
    opts.mission.enabled = true;
    opts.mission.realm = "Celtic";
    opts.mission.regionId = 1;
    opts.mission.difficulty = 1;
    opts.seed = 18u;
    opts.enableAudio = true;
    opts.silentAudio = true;
    opts.checkpointDir = ckptDir;

    PureNativeBattleWindow win(opts);
    win.initializeForTests();
    win.stepSimulationTicksForTests(4);

    for (const auto &[w, h] : sizes) {
      const std::string tag = std::to_string(w) + "x" + std::to_string(h);
      win.resize(w, h);
      win.show();
      pumpEvents(50);
      saveDump(dumpDir, "native_celtic1_speech1_" + tag, win);
    }

    // Dismiss speech -> clean battle HUD + Commander mode + unit selected
    if (win.dialogueCardWidget() && win.dialogueCardWidget()->isVisible()) {
      win.acknowledgeActiveMissionDialogue(true);
      pumpEvents(40);
    }
    win.setCommander(true);
    pumpEvents(35);
    for (const auto &[w, h] : sizes) {
      const std::string tag = std::to_string(w) + "x" + std::to_string(h);
      win.resize(w, h);
      win.show();
      pumpEvents(50);
      audit.expect(win.width() == w && win.height() == h, "HUD_CMD_" + tag, "COMMANDER_WINDOW_SIZE",
                   "Commander mode pushed window from " + tag + " to " +
                       std::to_string(win.width()) + "x" + std::to_string(win.height()));
      saveDump(dumpDir, "native_battle_hud_cmd_" + tag, win);
    }
    win.setCommander(false);

    // Parchment Scroll Viewer (Scroll.BMP, [Scroll1] "Sacrificial altar")
    win.openScrollModal(1u);
    pumpEvents(420); // wait for unroll animation
    for (const auto &[w, h] : sizes) {
      const std::string tag = std::to_string(w) + "x" + std::to_string(h);
      win.resize(w, h);
      win.show();
      pumpEvents(50);
      const QImage img = win.grab().toImage().convertToFormat(QImage::Format_RGB32);
      int yellowKeyPixels = 0;
      for (int y = 0; y < img.height(); ++y) {
        const auto *row = reinterpret_cast<const QRgb *>(img.constScanLine(y));
        for (int x = 0; x < img.width(); ++x) {
          if (qRed(row[x]) >= 250 && qGreen(row[x]) >= 250 && qBlue(row[x]) <= 5)
            ++yellowKeyPixels;
        }
      }
      audit.expect(yellowKeyPixels == 0, "SCROLL_" + tag, "NO_YELLOW_CHROMA_KEY",
                   "Found " + std::to_string(yellowKeyPixels) + " unstripped yellow key pixels");
      saveDump(dumpDir, "native_battle_scroll_" + tag, win);
    }
    win.closeScrollModal();
    pumpEvents(30);

    // Battle MiniMenu & Confirm Modal at 800x600
    win.resize(800, 600);
    win.openInBattleMenu();
    pumpEvents(40);
    saveDump(dumpDir, "native_battle_minimenu_800x600", win);
    win.closeInBattleMenu();
    pumpEvents(30);

    win.requestConfirm(QStringLiteral("Quit this battle and return to the campaign map?"),
                       QStringLiteral("Yes"), QStringLiteral("No"), [] {});
    pumpEvents(40);
    saveDump(dumpDir, "native_battle_confirm_800x600", win);
  }

  // 2. Celtic 9 (Tutorial Island): step until Hermes's dynamic speech card opens!
  {
    PureNativeBattleOptions opts;
    opts.assetsRoot = installRoot;
    opts.mission.enabled = true;
    opts.mission.realm = "Celtic";
    opts.mission.regionId = 9;
    opts.mission.difficulty = 0;
    opts.seed = 18u;
    opts.enableAudio = true;
    opts.silentAudio = true;
    opts.checkpointDir = ckptDir;

    PureNativeBattleWindow win(opts);
    win.initializeForTests();
    win.resize(800, 600);
    win.show();
    pumpEvents(40);
    for (int step = 0; step < 80; ++step) {
      if (win.dialogueCardWidget() && win.dialogueCardWidget()->isVisible())
        break;
      win.stepSimulationTicksForTests(2);
      pumpEvents(15);
    }
    audit.expect(win.dialogueCardWidget() && win.dialogueCardWidget()->isVisible(),
                 "SPEECH_CELTIC9", "HERMES_SPEECH_VISIBLE",
                 "Hermes opening speech card did not appear on Tutorial Island");

    for (const auto &[w, h] : sizes) {
      const std::string tag = std::to_string(w) + "x" + std::to_string(h);
      win.resize(w, h);
      win.show();
      pumpEvents(50);
      saveDump(dumpDir, "native_celtic9_speech1_" + tag, win);
    }
    win.acknowledgeActiveMissionDialogue(false);
    for (int step = 0; step < 40; ++step) {
      if (win.dialogueCardWidget() && win.dialogueCardWidget()->isVisible())
        break;
      win.stepSimulationTicksForTests(2);
      pumpEvents(15);
    }
    win.resize(800, 600);
    pumpEvents(50);
    saveDump(dumpDir, "native_celtic9_speech2_800x600", win);
  }
}

} // namespace

int main(int argc, char **argv) try {
  std::cout << std::unitbuf;
  QApplication app(argc, argv);

  if (argc < 2) {
    std::cerr << "Usage: pure-native-ui-audit <install-root> [--ui-sheet FILE] [--dump-dir DIR]\n";
    return 2;
  }
  const fs::path installRoot(argv[1]);
  fs::path uiSheetPath;
  fs::path dumpDir;
  for (int i = 2; i < argc; ++i) {
    if (std::string(argv[i]) == "--ui-sheet" && i + 1 < argc)
      uiSheetPath = argv[++i];
    else if (std::string(argv[i]) == "--dump-dir" && i + 1 < argc)
      dumpDir = argv[++i];
  }

  const auto t0 = std::chrono::steady_clock::now();
  UiAudit audit;

  const fs::path tmpRoot =
      fs::temp_directory_path() / ("mnm-ui-audit-" + std::to_string(std::chrono::steady_clock::now()
                                                                        .time_since_epoch()
                                                                        .count()));
  const fs::path ckptDir = tmpRoot / "checkpoints";
  const fs::path saveDir = tmpRoot / "saves";
  fs::create_directories(ckptDir);
  fs::create_directories(saveDir);

  // 1. PureNativeBattleWindow: Layout across 640x480, 800x600, 1280x720, 1920x1080 + Real Input/Cursor/Hotkey Audit
  {
    PureNativeBattleOptions opts;
    opts.assetsRoot = installRoot;
    opts.mission.enabled = true;
    opts.mission.realm = "Celtic";
    opts.mission.regionId = 1;
    opts.mission.difficulty = 1;
    opts.seed = 18u;
    opts.enableAudio = true;
    opts.silentAudio = true;
    opts.checkpointDir = ckptDir;

    PureNativeBattleWindow win(opts);
    win.initializeForTests();
    win.stepSimulationTicksForTests(4);

    auditHudLayoutAtResolution(win, 640, 480, audit);
    auditHudLayoutAtResolution(win, 800, 600, audit);
    auditHudLayoutAtResolution(win, 1280, 720, audit);
    auditHudLayoutAtResolution(win, 1920, 1080, audit);
    auditBattleRealInputs(win, ckptDir, audit);
  }

  // 2. PureNativeCampaignWindow: Multi-screen layout across 640x480, 800x600, 1280x720, 1920x1080
  auditCampaignWindowResolutions(installRoot, saveDir, dumpDir, audit);

  // 3. Detailed Battle Visual States (speech cards, scrolls, commander HUD, mini menu, confirm modal)
  dumpBattleVisualStates(installRoot, ckptDir, dumpDir, audit);

  std::error_code ec;
  fs::remove_all(tmpRoot, ec);

  const double wallMs =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  if (!uiSheetPath.empty())
    writeUiContactSheet(uiSheetPath, audit.panels, audit.checksRun, audit.fails.size(), wallMs);

  std::cout << "pure-native-ui-audit SUMMARY: checks=" << audit.checksRun
            << " fails=" << audit.fails.size() << " wallMs=" << std::fixed << std::setprecision(0)
            << wallMs;
  if (!uiSheetPath.empty())
    std::cout << " sheet=" << uiSheetPath;
  std::cout << "\n";
  return audit.fails.empty() ? 0 : 1;
} catch (const std::exception &ex) {
  std::cerr << "pure-native-ui-audit FATAL: " << ex.what() << "\n";
  return 1;
}
