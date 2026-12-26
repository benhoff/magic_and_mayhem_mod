#include "../apps/gameplay-hud/control_groups.hpp"
#include "../apps/gameplay-hud/gameplay_hud.hpp"
#include "../apps/gameplay-hud/native_input_router.hpp"
#include <QApplication>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPushButton>
#include <QSignalSpy>
#include <QTest>
#include <QVBoxLayout>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
using namespace mnm::hud;

void check(bool condition, const char *reason) {
  if (!condition)
    throw std::runtime_error(reason);
}

std::vector<std::uint8_t> makeSyntheticCur32x32(std::uint16_t hotX, std::uint16_t hotY) {
  // 6-byte ICONDIR + 16-byte ICONDIRENTRY + 40-byte BITMAPINFOHEADER + 32*32*4 XOR + 32*4 AND
  constexpr std::uint32_t w = 32, h = 32;
  constexpr std::uint32_t xorSize = w * h * 4;
  constexpr std::uint32_t andSize = h * 4;
  constexpr std::uint32_t dibSize = 40 + xorSize + andSize;
  std::vector<std::uint8_t> out(22 + dibSize, 0);
  auto put16 = [&](std::size_t off, std::uint16_t v) {
    out[off] = std::uint8_t(v & 0xffu);
    out[off + 1] = std::uint8_t((v >> 8) & 0xffu);
  };
  auto put32 = [&](std::size_t off, std::uint32_t v) {
    out[off] = std::uint8_t(v & 0xffu);
    out[off + 1] = std::uint8_t((v >> 8) & 0xffu);
    out[off + 2] = std::uint8_t((v >> 16) & 0xffu);
    out[off + 3] = std::uint8_t((v >> 24) & 0xffu);
  };
  put16(0, 0);    // reserved
  put16(2, 2);    // CUR type
  put16(4, 1);    // count
  out[6] = w;     // width
  out[7] = h;     // height
  put16(10, hotX);
  put16(12, hotY);
  put32(14, dibSize);
  put32(18, 22);  // offset
  // BITMAPINFOHEADER
  put32(22, 40);
  put32(26, w);
  put32(30, h * 2);
  put16(34, 1);   // planes
  put16(36, 32);  // bpp
  put32(38, 0);   // BI_RGB
  // Fill XOR pixels opaque gold.
  for (std::size_t i = 0; i < w * h; ++i) {
    const std::size_t p = 62 + i * 4;
    out[p + 0] = 0x40;
    out[p + 1] = 0xd0;
    out[p + 2] = 0xff;
    out[p + 3] = 0xff;
  }
  return out;
}

HudSnapshot makeSampleSnapshot() {
  HudSnapshot snap;
  snap.revision = 1;
  snap.tick = 42;
  snap.paused = true;
  snap.speedMultiplier = 1.0;
  snap.outcome = BattleOutcome::playing;
  snap.missionTitle = QStringLiteral("Celtic Plains");
  snap.commanderEnabled = true;
  snap.activeFormation = Formation::line;
  snap.activeStance = Stance::aggressive;
  snap.feedbackMessage = QStringLiteral("Ready for orders");

  snap.minimap.mapWidth = 16;
  snap.minimap.mapHeight = 16;
  snap.minimap.orientation = 0;
  snap.minimap.terrainRgb565.assign(16 * 16, 0x35e6);
  snap.minimap.visibility.assign(16 * 16, 2);
  // Mark top-left quadrant unexplored (0) and top-right explored/dim (1).
  for (int y = 0; y < 8; ++y) {
    for (int x = 0; x < 8; ++x)
      snap.minimap.visibility[std::size_t(y * 16 + x)] = 0;
    for (int x = 8; x < 16; ++x)
      snap.minimap.visibility[std::size_t(y * 16 + x)] = 1;
  }
  snap.minimap.cameraCenter = {8, 8, 3};
  snap.minimap.cameraViewportCells = QRectF(4, 4, 8, 6);

  HudUnitSnapshot wiz;
  wiz.id = {0, 0, 1};
  wiz.type = 0;
  wiz.name = QStringLiteral("Wizard");
  wiz.title = QStringLiteral("Your Wizard");
  wiz.faction = Faction::friendly;
  wiz.isWizard = true;
  wiz.selected = true;
  wiz.health = 240;
  wiz.maxHealth = 300;
  wiz.cell = {5, 10, 3};
  snap.units.push_back(wiz);

  HudUnitSnapshot croc;
  croc.id = {0, 1, 1};
  croc.type = 17;
  croc.name = QStringLiteral("Crocodile");
  croc.title = QStringLiteral("Your Crocodile");
  croc.faction = Faction::friendly;
  croc.health = 310;
  croc.maxHealth = 360;
  croc.cell = {7, 11, 3};
  croc.statuses.push_back(
      {QStringLiteral("blood_lust"), QStringLiteral("Blood Lust"), 550, true, QColor("#ff5b52")});
  croc.veterancy = HudVeterancy{2, 62, 120, QStringLiteral("Veteran")};
  croc.orders = HudOrderSummary{QStringLiteral("Move (9, 12)"), {QStringLiteral("Attack")},
                                std::nullopt, false, false};
  snap.units.push_back(croc);

  HudUnitSnapshot faun;
  faun.id = {0, 2, 1};
  faun.type = 19;
  faun.name = QStringLiteral("Faun");
  faun.title = QStringLiteral("Your Faun");
  faun.faction = Faction::friendly;
  faun.health = 180;
  faun.maxHealth = 200;
  faun.cell = {6, 12, 3};
  faun.orders = HudOrderSummary{{}, {}, wiz.id, false, false};
  snap.units.push_back(faun);

  HudUnitSnapshot enemy;
  enemy.id = {0, 3, 1};
  enemy.type = 0;
  enemy.name = QStringLiteral("Wizard");
  enemy.title = QStringLiteral("Enemy Wizard");
  enemy.faction = Faction::enemy;
  enemy.isWizard = true;
  enemy.health = 190;
  enemy.maxHealth = 300;
  enemy.cell = {12, 12, 3};
  snap.units.push_back(enemy);

  snap.selection = {wiz.id};

  snap.wizard.id = wiz.id;
  snap.wizard.name = QStringLiteral("Cornelius");
  snap.wizard.health = 240;
  snap.wizard.maxHealth = 300;
  snap.wizard.mana = 50;
  snap.wizard.maxMana = 145;
  snap.wizard.manaRegenPerPulse = 5;
  snap.wizard.manaPulsePeriod = 5;
  snap.wizard.nextManaPulse = 3;
  snap.wizard.controlledCreatures = 2;
  snap.wizard.controlLimit = 6;
  snap.wizard.enemyWizardHealth = 190;
  snap.wizard.enemyWizardMaxHealth = 300;
  snap.wizard.talismans = {
      {QStringLiteral("t_law"), QStringLiteral("Talisman of Law"), QStringLiteral("Ginseng"),
       SpellAlignment::law, {41}},
      {QStringLiteral("t_neu"), QStringLiteral("Talisman of Neutrality"), QStringLiteral("Fang"),
       SpellAlignment::neutral, {17}},
      {QStringLiteral("t_cha"), QStringLiteral("Talisman of Chaos"), QStringLiteral("Brimstone"),
       SpellAlignment::chaos, {73}},
  };
  snap.wizard.spells = {
      {17, QStringLiteral("Summon Crocodile"), QStringLiteral("1"), QStringLiteral("Summon ally"),
       QStringLiteral("Talisman of Neutrality"), SpellAlignment::neutral, 51, 0, 0, true, true,
       true, false, false, false, {}, {}}, // Insufficient mana (50 < 51)
      {41, QStringLiteral("Cure"), QStringLiteral("2"), QStringLiteral("Heal ally"),
       QStringLiteral("Talisman of Law"), SpellAlignment::law, 10, 0, 0, true, true, true, true,
       true, false, QStringLiteral("Click injured ally"), {}},
      {73, QStringLiteral("Magic Sphere"), QStringLiteral("3"), QStringLiteral("Arcane missile"),
       QStringLiteral("Talisman of Chaos"), SpellAlignment::chaos, 8, 12, 20, true, true, true,
       true, true, false, QStringLiteral("Click enemy"), {}}, // On cooldown (12t)
  };

  HudPlaceOfPower pop;
  pop.cell = {8, 10, 3};
  pop.owner = Faction::friendly;
  pop.holder = croc.id;
  pop.rate = 5;
  pop.period = 5;
  pop.nextPulse = 3;
  pop.label = QStringLiteral("Place of Power");
  snap.placesOfPower.push_back(pop);

  snap.objectives = {
      {QStringLiteral("kill_wiz"), QStringLiteral("Defeat the enemy wizard"), false, false, true,
       std::nullopt},
      {QStringLiteral("hold_pop"), QStringLiteral("Control Place of Power"), true, false, false,
       400u},
  };
  snap.missionTimerTicks = 1200u;
  return snap;
}

void testMinimapWidget() {
  MinimapWidget minimap;
  minimap.resize(196, 196);
  minimap.show();
  QApplication::processEvents();

  auto snap = makeSampleSnapshot();
  for (unsigned orient = 0; orient < 4; ++orient) {
    snap.minimap.orientation = orient;
    minimap.applySnapshot(snap.minimap, snap.units, snap.placesOfPower);
    const CellCoord probe{4, 11, 3};
    const auto widgetPt = minimap.cellToWidget(probe);
    check(widgetPt.has_value(), "minimap cellToWidget failed");
    const auto back = minimap.widgetToCell(*widgetPt);
    check(back.has_value() && back->x == probe.x && back->y == probe.y,
          "minimap orientation round-trip mismatch");
  }

  // Verify fog & rendering output via grab().
  snap.minimap.orientation = 0;
  minimap.applySnapshot(snap.minimap, snap.units, snap.placesOfPower);
  const QImage rendered = minimap.grab().toImage();
  check(!rendered.isNull(), "minimap grab empty");
  const auto fogPt = minimap.cellToWidget({2, 2, 3});
  const auto visPt = minimap.cellToWidget({12, 14, 3});
  check(fogPt && visPt, "minimap fog/vis probe points");
  const QColor fogCol = rendered.pixelColor(fogPt->toPoint());
  const QColor visCol = rendered.pixelColor(visPt->toPoint());
  check(fogCol.red() + fogCol.green() + fogCol.blue() <
            visCol.red() + visCol.green() + visCol.blue(),
        "unexplored fog cell should be darker than visible terrain");

  // Explored-but-unseen (visibility == 1) enemy Place of Power must render neutral
  // gold (#ffda82) on the minimap rather than leaking enemy red (#ff8e75).
  {
    auto popFowSnap = makeSampleSnapshot();
    popFowSnap.minimap.orientation = 0;
    popFowSnap.units.clear();
    popFowSnap.placesOfPower.clear();
    const CellCoord popCell{8, 8, 3};
    HudPlaceOfPower enemyPop;
    enemyPop.cell = popCell;
    enemyPop.owner = Faction::enemy;
    enemyPop.label = QStringLiteral("Place of Power");
    popFowSnap.placesOfPower.push_back(enemyPop);
    const std::size_t popIdx =
        std::size_t(popCell.y) * std::size_t(popFowSnap.minimap.mapWidth) +
        std::size_t(popCell.x);

    popFowSnap.minimap.visibility.assign(
        std::size_t(popFowSnap.minimap.mapWidth) * std::size_t(popFowSnap.minimap.mapHeight), 1u);
    minimap.applySnapshot(popFowSnap.minimap, popFowSnap.units, popFowSnap.placesOfPower);
    QApplication::processEvents();
    const auto popPt = minimap.cellToWidget(popCell);
    check(popPt.has_value(), "minimap PoP FOW probe point");
    const QColor shroudedPopCol = minimap.grab().toImage().pixelColor(popPt->toPoint());
    check(shroudedPopCol.green() > 190,
          "shrouded enemy PoP on minimap must render neutral gold, not enemy red");

    popFowSnap.minimap.visibility[popIdx] = 2u;
    minimap.applySnapshot(popFowSnap.minimap, popFowSnap.units, popFowSnap.placesOfPower);
    QApplication::processEvents();
    const QColor visiblePopCol = minimap.grab().toImage().pixelColor(popPt->toPoint());
    check(visiblePopCol.red() > 220 && visiblePopCol.green() < 170,
          "visible enemy PoP on minimap must render enemy red");
  }

  // Left click + drag emits cameraMoveRequested.
  QSignalSpy camSpy(&minimap, &MinimapWidget::cameraMoveRequested);
  QSignalSpy ordSpy(&minimap, &MinimapWidget::minimapOrderRequested);
  const QPoint p1 = minimap.cellToWidget({3, 5, 3})->toPoint();
  const QPoint p2 = minimap.cellToWidget({10, 12, 3})->toPoint();
  QTest::mousePress(&minimap, Qt::LeftButton, Qt::NoModifier, p1);
  QTest::mouseMove(&minimap, p2);
  QTest::mouseRelease(&minimap, Qt::LeftButton, Qt::NoModifier, p2);
  check(camSpy.count() >= 2, "minimap left-click/drag did not emit camera moves");
  const auto movedTo = camSpy.last().at(0).value<CellCoord>();
  check(movedTo.x == 10 && movedTo.y == 12, "minimap drag destination mismatch");

  // Right-click & Shift+right-click emit minimapOrderRequested.
  QTest::mousePress(&minimap, Qt::RightButton, Qt::NoModifier, p1);
  QTest::mouseRelease(&minimap, Qt::RightButton, Qt::NoModifier, p1);
  QTest::mousePress(&minimap, Qt::RightButton, Qt::ShiftModifier, p2);
  QTest::mouseRelease(&minimap, Qt::RightButton, Qt::ShiftModifier, p2);
  check(ordSpy.count() == 2, "minimap right-click order count");
  check(!ordSpy.at(0).at(1).toBool() && ordSpy.at(1).at(1).toBool(),
        "minimap queued order flag mismatch");

  // Unwrapped viewport quad straddling x=0|mapWidth must draw wrapped gold outline on both edges.
  auto wrapSnap = makeSampleSnapshot();
  wrapSnap.minimap.orientation = 0;
  wrapSnap.minimap.visibility.assign(
      std::size_t(wrapSnap.minimap.mapWidth) * std::size_t(wrapSnap.minimap.mapHeight), 2u);
  wrapSnap.minimap.cameraViewportQuad = std::array<QPointF, 4>{
      QPointF(-2.0, 4.0), QPointF(3.0, 4.0), QPointF(3.0, 12.0), QPointF(-2.0, 12.0)};
  minimap.applySnapshot(wrapSnap.minimap, {}, {});
  QApplication::processEvents();
  const QImage wrapImg = minimap.grab().toImage();
  const auto hasGoldOutlineNear = [&](const CellCoord &cell) -> bool {
    const auto pt = minimap.cellToWidget(cell);
    if (!pt)
      return false;
    const int cx = int(std::lround(pt->x()));
    const int cy = int(std::lround(pt->y()));
    for (int dy = -6; dy <= 6; ++dy) {
      for (int dx = -6; dx <= 6; ++dx) {
        const int px = cx + dx;
        const int py = cy + dy;
        if (px < 0 || py < 0 || px >= wrapImg.width() || py >= wrapImg.height())
          continue;
        const QColor c = wrapImg.pixelColor(px, py);
        if (c.red() > 170 && c.green() > 160 && c.blue() > 110)
          return true;
      }
    }
    return false;
  };
  check(hasGoldOutlineNear({3, 8, 3}) && hasGoldOutlineNear({wrapSnap.minimap.mapWidth - 2, 8, 3}),
        "minimap viewport quad straddling x seam must render wrapped outline on opposite edge");

  // Clamped drag off the minimap border must still resolve edge map cell, and alert/order pings must animate & clear cleanly.
  const auto clampedEdge = minimap.widgetToCellClamped(QPointF(minimap.width() + 40.0, -25.0));
  check(clampedEdge.has_value() && clampedEdge->x == wrapSnap.minimap.mapWidth - 1 &&
            clampedEdge->y == 0,
        "widgetToCellClamped must clamp drag coordinates to map edge");

  minimap.addPing({8, 8, 3}, MinimapPingKind::order, 1600u);
  minimap.addPing({12, 6, 3}, MinimapPingKind::attackAlert, 2400u);
  minimap.addPing({4, 10, 3}, MinimapPingKind::placeOfPowerAlert, 2400u);
  check(minimap.activePingCount() == 3u, "minimap must track active order & alert pings");
  QApplication::processEvents();
  check(!minimap.grab().isNull(), "minimap paint with active pings must succeed");
  minimap.clearPings();
  check(minimap.activePingCount() == 0u, "minimap clearPings must remove all pings");
}

void testWizardSpellBar() {
  WizardSpellBar bar;
  bar.show();
  auto snap = makeSampleSnapshot();
  bar.applySnapshot(snap.wizard, snap.placesOfPower, BattleOutcome::playing, 41u);
  QApplication::processEvents();

  auto *summonBtn = bar.spellButton(17);
  auto *cureBtn = bar.spellButton(41);
  auto *sphereBtn = bar.spellButton(73);
  check(summonBtn && cureBtn && sphereBtn, "spell buttons missing");
  check(!summonBtn->isEnabled(), "insufficient-mana spell should be disabled");
  check(cureBtn->isEnabled(), "ready affordable spell should be enabled");
  check(!sphereBtn->isEnabled() && sphereBtn->text().contains("12t"),
        "cooldown spell should be disabled with remaining ticks");
  check(bar.manaSourceLabel()->isVisible() &&
            bar.manaSourceLabel()->text().contains("Yours") &&
            bar.manaSourceLabel()->text().contains("+5 mana"),
        "Place-of-Power badge missing");
  auto *limitLbl = bar.findChild<QLabel *>("hudControlLimit");
  check(limitLbl && limitLbl->text().contains("2 / 6"), "control limit readout mismatch");
  check(bar.findChild<QLabel *>("talisman_t_law") != nullptr &&
            bar.findChild<QLabel *>("talisman_t_neu") != nullptr &&
            bar.findChild<QLabel *>("talisman_t_cha") != nullptr,
        "equipped talisman badges missing");
  // Rich spell & talisman tooltips include alignment, target mode, cooldown seconds, and granted spells.
  check(cureBtn->toolTip().contains("Law") && cureBtn->toolTip().contains("Cost: 10 mana") &&
            cureBtn->toolTip().contains("Target:"),
        "spell button tooltip must show alignment, mana cost, and target hint");
  check(sphereBtn->toolTip().contains("Cooldown: 12 ticks (0.6s)"),
        "cooldown spell tooltip must show remaining ticks and seconds");
  auto *lawTal = bar.findChild<QLabel *>("talisman_t_law");
  check(lawTal != nullptr && lawTal->toolTip().contains("Cure") &&
            lawTal->toolTip().contains("10 mana"),
        "talisman badge tooltip must list granted spells and mana costs");

  QSignalSpy castSpy(&bar, &WizardSpellBar::spellRequested);
  QSignalSpy focusSpy(&bar, &WizardSpellBar::focusWizardRequested);
  check(!bar.triggerHotkey("1"), "insufficient mana hotkey must refuse");
  check(!bar.triggerHotkey("3"), "cooldown hotkey must refuse");
  check(bar.triggerHotkey("2") && castSpy.count() == 1 && castSpy.at(0).at(0).toUInt() == 41u,
        "valid spell hotkey failed");
  QTest::mouseClick(bar.findChild<QPushButton *>("hudFocusWizard"), Qt::LeftButton);
  check(focusSpy.count() == 1, "focus wizard signal missing");

  // An armed spell remains toggleable by click/hotkey even if mana is temporarily insufficient,
  // and WizardSpellBar displays exact cast cost / remaining mana preview.
  auto *manaLbl = bar.findChild<QLabel *>("hudWizardMana");
  auto *manaBar = bar.findChild<ManaPreviewBar *>("hudWizardManaBar");
  check(manaLbl != nullptr && manaBar != nullptr, "mana label/bar missing in WizardSpellBar");
  check(manaBar->previewCost() == 10u && manaLbl->text().contains("-10") &&
            manaLbl->text().contains("40 left"),
        "affordable armed spell must show cost and remaining mana preview");

  bar.applySnapshot(snap.wizard, snap.placesOfPower, BattleOutcome::playing, 17u);
  QApplication::processEvents();
  check(summonBtn->isEnabled() && bar.triggerHotkey("1") && castSpy.count() == 2 &&
            castSpy.at(1).at(0).toUInt() == 17u,
        "armed summon spell must remain enabled/hotkey-toggleable while playing");
  check(manaBar->previewCost() == 51u && manaLbl->text().contains("need 51"),
        "unaffordable armed spell must show mana shortfall preview");

  // ManaOrbWidget renders 3-zone radial mana feedback and focuses wizard on click.
  ManaOrbWidget orb;
  orb.show();
  QSignalSpy orbFocusSpy(&orb, &ManaOrbWidget::focusWizardRequested);
  orb.applySnapshot(snap.wizard, 41u);
  QApplication::processEvents();
  check(orb.previewCost() == 10u && orb.remainingAfterCast() == 40u && orb.hasEnoughMana(),
        "ManaOrbWidget affordable preview mismatch");
  check(!orb.grab().isNull(), "ManaOrbWidget fallback paint failed");
  orb.applySnapshot(snap.wizard, 17u);
  QApplication::processEvents();
  check(orb.previewCost() == 51u && orb.remainingAfterCast() == 0u && !orb.hasEnoughMana(),
        "ManaOrbWidget unaffordable preview mismatch");
  QTest::mouseClick(&orb, Qt::LeftButton);
  check(orbFocusSpy.count() == 1, "ManaOrbWidget click must emit focusWizardRequested");

  // Battle ended disables all spells.
  bar.applySnapshot(snap.wizard, snap.placesOfPower, BattleOutcome::victory, std::nullopt);
  check(!cureBtn->isEnabled() && !summonBtn->isEnabled() && !bar.triggerHotkey("2") &&
            !bar.triggerHotkey("1"),
        "spells must disable after battle ends");

  // Multi-wizard Quick Battle vitals & talisman layout: verify no talisman chip clips
  // off the right edge at 1024x740 (~740px), 800x600 (~540px), and 640x480 (~420px) widths.
  WizardSpellBar multiBar;
  auto multiSnap = makeSampleSnapshot();
  multiSnap.wizard.name = QStringLiteral("The Initiate");
  multiSnap.wizard.spellbookEnabled = true;
  multiSnap.wizard.controlLimit = 20;
  multiSnap.wizard.rivals = {
      {1u, QStringLiteral("The Overlord"), Faction::enemy, true, 100u, 100u, std::nullopt},
      {2u, QStringLiteral("The Archmage"), Faction::enemy, true, 100u, 100u, std::nullopt},
      {3u, QStringLiteral("The Druid"), Faction::enemy, true, 100u, 100u, std::nullopt},
  };
  multiSnap.wizard.talismans = {
      {QStringLiteral("law"), QStringLiteral("Talisman of Law"),
       QStringLiteral("Alectorius (×3)"), SpellAlignment::law, {}},
      {QStringLiteral("neutral"), QStringLiteral("Talisman of Neutrality"),
       QStringLiteral("Brimstone (×3)"), SpellAlignment::neutral, {}},
      {QStringLiteral("chaos"), QStringLiteral("Talisman of Chaos"),
       QStringLiteral("Ginseng Root (×3)"), SpellAlignment::chaos, {}},
  };
  multiBar.show();
  for (int targetWidth : {740, 540, 420}) {
    multiBar.setFixedWidth(targetWidth);
    multiBar.applySnapshot(multiSnap.wizard, multiSnap.placesOfPower, BattleOutcome::playing,
                           std::nullopt);
    QApplication::processEvents();
    auto *focusBtn = multiBar.findChild<QPushButton *>("hudFocusWizard");
    auto *enemyLbl = multiBar.findChild<QLabel *>("hudEnemyWizardHp");
    check(focusBtn && focusBtn->text() == QStringLiteral("The Initiate"),
          "focus wizard button must show configured wizard name");
    check(enemyLbl && enemyLbl->isVisible() &&
              enemyLbl->toolTip().contains(QStringLiteral("The Overlord: 100/100")) &&
              enemyLbl->toolTip().contains(QStringLiteral("The Archmage: 100/100")) &&
              enemyLbl->toolTip().contains(QStringLiteral("The Druid: 100/100")),
          "multi-wizard enemy readout tooltip must list all rivals");
    if (targetWidth >= 740) {
      check(enemyLbl->text().contains(QStringLiteral("The Overlord: 100/100")) &&
                enemyLbl->text().contains(QStringLiteral("The Archmage: 100/100")) &&
                enemyLbl->text().contains(QStringLiteral("The Druid: 100/100")),
            "at 1024x740 HUD width all 3 full rival names must remain visible");
    }
    const QRect enemyRect(enemyLbl->mapTo(&multiBar, QPoint(0, 0)), enemyLbl->size());
    for (const char *chipName : {"talisman_law", "talisman_neutral", "talisman_chaos"}) {
      auto *chip = multiBar.findChild<QLabel *>(QString::fromLatin1(chipName));
      check(chip != nullptr && chip->isVisible(), "multi-wizard talisman chip missing/hidden");
      const QRect chipRect(chip->mapTo(&multiBar, QPoint(0, 0)), chip->size());
      check(chipRect.right() <= multiBar.width() && chipRect.left() >= 0,
            "multi-wizard talisman chip clipped outside WizardSpellBar width");
      check(chipRect.left() >= enemyRect.right(),
            "multi-wizard talisman chip overlapped enemy wizard readout");
    }
  }
}

void testSelectionPanelAndHover() {
  SelectionPanel panel;
  panel.show();
  auto snap = makeSampleSnapshot();

  // Single unit with status, veterancy, and orders.
  snap.selection = {snap.units[1].id};
  snap.units[1].selected = true;
  panel.applySnapshot(snap);
  QApplication::processEvents();
  const QString singleText = panel.selectionSummaryLabel()->text();
  check(singleText.contains("Your Crocodile") && !singleText.contains("#") &&
            singleText.contains("Blood Lust") && singleText.contains("Veteran") &&
            singleText.contains("62 XP") && singleText.contains("Move (9, 12)") &&
            singleText.contains("Attack"),
        "single-unit selection summary incomplete");
  check(panel.findChild<QLabel *>("status_blood_lust") != nullptr, "status pill missing");

  // Multi-selection roster.
  snap.selection = {snap.units[1].id, snap.units[2].id};
  snap.units[2].selected = true;
  panel.applySnapshot(snap);
  QApplication::processEvents();
  const QString multiText = panel.selectionSummaryLabel()->text();
  check(multiText.contains("2 selected") && multiText.contains("Guard") &&
            !multiText.contains("#"),
        "multi-selection summary mismatch");
  auto *chip2 = panel.findChild<QPushButton *>("rosterUnit_2");
  check(chip2 != nullptr && !chip2->text().contains("#"), "roster chip missing or showed slot #");

  QSignalSpy rosterSpy(&panel, &SelectionPanel::rosterUnitClicked);
  QSignalSpy formSpy(&panel, &SelectionPanel::formationSelected);
  QSignalSpy stanceSpy(&panel, &SelectionPanel::stanceSelected);
  QSignalSpy dirSpy(&panel, &SelectionPanel::directiveSelected);
  QSignalSpy allSpy(&panel, &SelectionPanel::selectAllRequested);

  QTest::mouseClick(chip2, Qt::LeftButton);
  check(rosterSpy.count() == 1 && rosterSpy.at(0).at(0).value<UnitId>() == snap.units[2].id,
        "roster chip click failed");
  QTest::mouseClick(panel.findChild<QPushButton *>("Select all"), Qt::LeftButton);
  QTest::mouseClick(panel.findChild<QPushButton *>("Column"), Qt::LeftButton);
  QTest::mouseClick(panel.findChild<QPushButton *>("Wedge"), Qt::LeftButton);
  QTest::mouseClick(panel.findChild<QPushButton *>("Defensive"), Qt::LeftButton);
  QTest::mouseClick(panel.findChild<QPushButton *>("Guard"), Qt::LeftButton);
  QTest::mouseClick(panel.findChild<QPushButton *>("Patrol"), Qt::LeftButton);
  QTest::mouseClick(panel.findChild<QPushButton *>("Stop"), Qt::LeftButton);
  check(allSpy.count() == 1, "Select all failed");
  check(formSpy.count() == 2 && formSpy.at(0).at(0).value<Formation>() == Formation::column &&
            formSpy.at(1).at(0).value<Formation>() == Formation::wedge,
        "formation signals mismatch");
  check(stanceSpy.count() == 1 && stanceSpy.at(0).at(0).value<Stance>() == Stance::defensive,
        "stance signal mismatch");
  check(dirSpy.count() == 3 &&
            dirSpy.at(0).at(0).value<CommanderDirective>() == CommanderDirective::guard &&
            dirSpy.at(1).at(0).value<CommanderDirective>() == CommanderDirective::patrol &&
            dirSpy.at(2).at(0).value<CommanderDirective>() == CommanderDirective::stop,
        "commander directive signals mismatch");

  // Hover tooltip widget.
  QWidget host;
  host.resize(400, 300);
  host.show();
  HoverTooltipWidget tooltip(&host);
  tooltip.applyHover(snap.units[1], QPoint(120, 90), host.rect());
  QApplication::processEvents();
  check(tooltip.isVisible() && tooltip.titleText().contains("Crocodile") &&
            !tooltip.titleText().contains("#") &&
            tooltip.testAttribute(Qt::WA_TransparentForMouseEvents),
        "hover tooltip failed to display");
  tooltip.applyHover(std::nullopt, QPoint(120, 90), host.rect());
  check(!tooltip.isVisible(), "hover tooltip failed to hide");
}

void testMissionDialogueAndOutcome() {
  MissionOverlay mission;
  DialogueCardWidget dialogue;
  OutcomeBannerWidget outcome;
  mission.show();

  auto snap = makeSampleSnapshot();
  snap.dialogue = HudDialogueCard{7, 2, 1, QStringLiteral("Cornelius"),
                                  QStringLiteral("Claim the Place of Power!"), {}, true};
  snap.activeAlert = HudAlert{1, QStringLiteral("Enemy spotted!"), AlertSeverity::warning};

  mission.applySnapshot(snap);
  dialogue.applyDialogue(snap.dialogue);
  outcome.applyOutcome(snap.outcome, snap.outcomeTitle, snap.outcomeDetail);
  QApplication::processEvents();

  check(mission.pauseBadge()->text() == "PAUSED" && mission.stepButton()->isEnabled(),
        "paused state mismatch");
  check(mission.objectivesCard()->isVisible() &&
            mission.findChild<QLabel *>("objective_kill_wiz") != nullptr &&
            mission.findChild<QLabel *>("hudMissionTimer")->text().contains("01:00"),
        "objectives or timer missing");
  check(mission.feedbackLabel()->text() == "Enemy spotted!", "alert feedback mismatch");
  check(dialogue.isVisible() && !outcome.isVisible(), "dialogue/outcome visibility mismatch");

  QSignalSpy skipSpy(&dialogue, &DialogueCardWidget::skipRequested);
  QTest::mouseClick(dialogue.findChild<QPushButton *>("hudDialogueSkip"), Qt::LeftButton);
  check(skipSpy.count() == 1 && skipSpy.at(0).at(0).toUInt() == 7u &&
            skipSpy.at(0).at(1).toUInt() == 2u && skipSpy.at(0).at(2).toUInt() == 1u,
        "dialogue skip signal mismatch");

  QSignalSpy speedSpy(&mission, &MissionOverlay::speedChanged);
  QTest::mouseClick(mission.findChild<QPushButton *>("hudSpeedFast"), Qt::LeftButton);
  check(speedSpy.count() == 1 && std::abs(speedSpy.at(0).at(0).toDouble() - 2.0) < 0.01,
        "speed change signal mismatch");

  // Victory banner handoff.
  snap.outcome = BattleOutcome::victory;
  snap.outcomeTitle = QStringLiteral("VICTORY");
  snap.outcomeDetail = QStringLiteral("The enemy wizard has fallen.");
  mission.applySnapshot(snap);
  outcome.applyOutcome(snap.outcome, snap.outcomeTitle, snap.outcomeDetail);
  check(outcome.isVisible() && !mission.playButton()->isEnabled() &&
            !mission.stepButton()->isEnabled(),
        "victory banner or control lock mismatch");

  QSignalSpy contSpy(&outcome, &OutcomeBannerWidget::continueRequested);
  QTest::mouseClick(outcome.findChild<QPushButton *>("hudOutcomeContinue"), Qt::LeftButton);
  check(contSpy.count() == 1, "outcome continue handoff signal missing");

  // Multi-rival Quick Battle summary + countdown timer label + objective elision at 640px.
  MissionOverlay qbMission;
  qbMission.setFixedWidth(640);
  qbMission.show();
  auto qbSnap = makeSampleSnapshot();
  qbSnap.wizard.remainingLives = 3u;
  qbSnap.wizard.maxLives = 3u;
  qbSnap.wizard.rivals = {
      {1u, QStringLiteral("The Overlord"), Faction::enemy, true, 100u, 100u, 3u},
      {2u, QStringLiteral("The Archmage"), Faction::enemy, true, 100u, 100u, 3u},
      {3u, QStringLiteral("The Druid"), Faction::enemy, false, 0u, 100u, 0u},
  };
  qbSnap.missionTimerTicks = 18000u; // 15:00 at 20 Hz
  qbSnap.missionTimerLabel = QStringLiteral("Time Left");
  qbSnap.objectives = {
      {QStringLiteral("survive"), QStringLiteral("Protect Cornelius"), false, false, true,
       std::nullopt},
      {QStringLiteral("explore"),
       QStringLiteral("Explore The Forest of Pain and complete mission events"), false, false, true,
       std::nullopt},
      {QStringLiteral("xp"), QStringLiteral("Scripted Mission XP: 0"), false, false, false,
       std::nullopt},
      {QStringLiteral("ing"),
       QStringLiteral(
           "Acquired Ingredients: Brimstone, Mandrake, Holly, Dragon Scale, Phoenix Feather"),
       true, false, false, std::nullopt},
  };
  qbMission.applySnapshot(qbSnap);
  QApplication::processEvents();
  check(qbMission.summaryLabel()->toolTip().contains(QStringLiteral("Rivals 2/3")) &&
            qbMission.summaryLabel()->toolTip().contains(QStringLiteral("Lives 3")) &&
            !qbMission.summaryLabel()->toolTip().contains(QStringLiteral("Enemy ")),
        "multi-rival Quick Battle summary must show Rivals X/Y and Lives instead of single Enemy");
  auto *qbTimer = qbMission.findChild<QLabel *>("hudMissionTimer");
  check(qbTimer && qbTimer->text() == QStringLiteral("Time Left: 15:00"),
        "Quick Battle countdown timer label mismatch");
  auto *objCard = qbMission.objectivesCard();
  for (const char *id : {"objective_survive", "objective_explore", "objective_xp",
                         "objective_ing"}) {
    auto *lbl = qbMission.findChild<QLabel *>(QString::fromLatin1(id));
    check(lbl != nullptr && lbl->isVisible(), "objective label missing");
    check(lbl->geometry().right() <= objCard->width(),
          "objective label must not clip outside objectives card width at 640px");
  }
  auto *ingLbl = qbMission.findChild<QLabel *>("objective_ing");
  check(ingLbl && ingLbl->toolTip().contains(QStringLiteral("Phoenix Feather")),
        "elided objective label must preserve full text in tooltip");
}

void testNativeCursorAndInputRouter() {
  // Synthetic .cur decoding + rejection of corrupt data.
  const auto curBytes = makeSyntheticCur32x32(7, 11);
  const auto decoded = NativeCursorSet::decodeCurBytes(curBytes);
  check(decoded.has_value() && decoded->hotSpot() == QPoint(7, 11),
        "synthetic .cur decoding failed");
  check(!NativeCursorSet::decodeCurBytes({0, 1, 2, 3}).has_value(),
        "truncated .cur bytes must be rejected");

  QWidget window;
  auto *layout = new QVBoxLayout(&window);
  auto *seedEdit = new QLineEdit(&window);
  auto *viewport = new QLabel(&window);
  viewport->setFixedSize(320, 240);
  layout->addWidget(seedEdit);
  layout->addWidget(viewport);
  window.show();
  QApplication::processEvents();

  NativeInputRouter router(viewport, &window);
  router.setRightClickCancelsAim(true);

  const UnitId friendly{0, 1, 1};
  const UnitId enemy{0, 3, 1};
  std::optional<unsigned> aiming;
  bool hasMana = true;
  CommanderDirective directive = CommanderDirective::none;
  bool commanderEnabled = true;

  ViewportPickAdapter adapter;
  adapter.pickActor = [&](QPoint p) -> std::optional<UnitId> {
    if (QRect(40, 40, 30, 30).contains(p))
      return friendly;
    if (QRect(160, 40, 30, 30).contains(p))
      return enemy;
    return std::nullopt;
  };
  adapter.pickGround = [&](QPoint p) -> std::optional<CellCoord> {
    if (QRect(0, 0, 300, 220).contains(p))
      return CellCoord{p.x() / 16, p.y() / 16, 3};
    return std::nullopt;
  };
  adapter.pickBoxActors = [&](QRect r) -> std::vector<UnitId> {
    std::vector<UnitId> res;
    if (r.intersects(QRect(40, 40, 30, 30)))
      res.push_back(friendly);
    return res;
  };
  adapter.isFriendly = [&](UnitId id) { return id == friendly; };
  adapter.isEnemy = [&](UnitId id) { return id == enemy; };
  adapter.hasOrderableSelection = [&]() { return true; };
  adapter.isPlaying = [&]() { return true; };
  adapter.isCommanderEnabled = [&]() { return commanderEnabled; };
  adapter.aimingSpellId = [&]() { return aiming; };
  adapter.hasManaForSpell = [&](unsigned) { return hasMana; };
  adapter.activeDirective = [&]() { return directive; };
  router.setPickAdapter(std::move(adapter));

  QSignalSpy actorSpy(&router, &NativeInputRouter::actorClickRequested);
  QSignalSpy dblClickSpy(&router, &NativeInputRouter::actorDoubleClickRequested);
  QSignalSpy boxSpy(&router, &NativeInputRouter::boxSelectionRequested);
  QSignalSpy orderSpy(&router, &NativeInputRouter::orderClickRequested);
  QSignalSpy aimSpy(&router, &NativeInputRouter::aimClickRequested);
  QSignalSpy dirClickSpy(&router, &NativeInputRouter::directiveClickRequested);
  QSignalSpy hoverSpy(&router, &NativeInputRouter::hoverChanged);
  QSignalSpy panSpy(&router, &NativeInputRouter::cameraPanRequested);
  QSignalSpy rotSpy(&router, &NativeInputRouter::cameraRotateRequested);
  QSignalSpy spellKeySpy(&router, &NativeInputRouter::spellHotkeyRequested);
  QSignalSpy dirKeySpy(&router, &NativeInputRouter::directiveHotkeyRequested);
  QSignalSpy cancelSpy(&router, &NativeInputRouter::cancelRequested);

  // Hover contextual cursor transitions.
  QTest::mouseMove(viewport, QPoint(50, 50));
  check(router.hoveredUnit() == friendly && router.currentCursorKind() == CursorKind::select,
        "hover friendly should set select cursor");
  QTest::mouseMove(viewport, QPoint(170, 50));
  check(router.hoveredUnit() == enemy && router.currentCursorKind() == CursorKind::attack,
        "hover enemy with selection should set attack cursor");
  QTest::mouseMove(viewport, QPoint(100, 120));
  check(!router.hoveredUnit().has_value() && router.currentCursorKind() == CursorKind::move,
        "hover ground with selection should set move cursor");
  check(hoverSpy.count() >= 3, "hoverChanged did not fire");

  // Left-click selects; Shift-left-click toggles.
  QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier, QPoint(50, 50));
  QTest::mouseClick(viewport, Qt::LeftButton, Qt::ShiftModifier, QPoint(50, 50));
  check(actorSpy.count() == 2 && !actorSpy.at(0).at(1).toBool() && actorSpy.at(1).at(1).toBool(),
        "actor click/shift-toggle failed");

  // Unmodified double-click on a unit emits actorDoubleClickRequested once without
  // a spurious trailing actorClickRequested on release.
  {
    auto sendFullDoubleClick = [&](QPoint pos, Qt::KeyboardModifiers mods = Qt::NoModifier) {
      QTest::mouseClick(viewport, Qt::LeftButton, mods, pos);
      QMouseEvent dbl(QEvent::MouseButtonDblClick, QPointF(pos),
                      QPointF(viewport->mapToGlobal(pos)),
                      Qt::LeftButton, Qt::LeftButton, mods);
      QApplication::sendEvent(viewport, &dbl);
      QMouseEvent rel(QEvent::MouseButtonRelease, QPointF(pos),
                      QPointF(viewport->mapToGlobal(pos)),
                      Qt::LeftButton, Qt::NoButton, mods);
      QApplication::sendEvent(viewport, &rel);
    };

    const int clicksBefore = actorSpy.count();
    const int dblsBefore = dblClickSpy.count();
    sendFullDoubleClick(QPoint(50, 50));
    check(actorSpy.count() == clicksBefore + 1,
          "double-click must emit exactly one initial actorClickRequested");
    check(dblClickSpy.count() == dblsBefore + 1 &&
              dblClickSpy.last().at(0).toPoint() == QPoint(50, 50),
          "unmodified double-click must emit actorDoubleClickRequested");

    // Real QPA window-level double-click synthesis also triggers actorDoubleClickRequested once.
    if (QWindow *winHandle = window.windowHandle()) {
      const int clicksBeforeQpa = actorSpy.count();
      const int dblsBeforeQpa = dblClickSpy.count();
      QTest::mouseDClick(winHandle, Qt::LeftButton, Qt::NoModifier,
                         viewport->mapTo(&window, QPoint(52, 52)), 10);
      check(actorSpy.count() == clicksBeforeQpa + 1,
            "QPA double-click must emit exactly one initial actorClickRequested");
      check(dblClickSpy.count() == dblsBeforeQpa + 1,
            "QPA double-click must emit actorDoubleClickRequested once");
    }

    // Modified double-clicks (Shift / Ctrl) must not emit actorDoubleClickRequested.
    const int dblsAfterQpa = dblClickSpy.count();
    sendFullDoubleClick(QPoint(50, 50), Qt::ShiftModifier);
    sendFullDoubleClick(QPoint(50, 50), Qt::ControlModifier);
    check(dblClickSpy.count() == dblsAfterQpa,
          "Shift/Ctrl double-click must not emit actorDoubleClickRequested");

    // Clicking a different actor invalidates the double-click pair.
    QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier, QPoint(50, 50));
    QMouseEvent diffDbl(QEvent::MouseButtonDblClick, QPointF(170, 50),
                        QPointF(viewport->mapToGlobal(QPoint(170, 50))),
                        Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(viewport, &diffDbl);
    QMouseEvent diffRel(QEvent::MouseButtonRelease, QPointF(170, 50),
                        QPointF(viewport->mapToGlobal(QPoint(170, 50))),
                        Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(viewport, &diffRel);
    check(dblClickSpy.count() == dblsAfterQpa,
          "double-click across two different actors must not emit actorDoubleClickRequested");

    // An intervening key press invalidates the double-click pair.
    viewport->setFocus();
    QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier, QPoint(50, 50));
    QTest::keyClick(&window, Qt::Key_Right);
    QMouseEvent postKeyDbl(QEvent::MouseButtonDblClick, QPointF(50, 50),
                           QPointF(viewport->mapToGlobal(QPoint(50, 50))),
                           Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(viewport, &postKeyDbl);
    QMouseEvent postKeyRel(QEvent::MouseButtonRelease, QPointF(50, 50),
                           QPointF(viewport->mapToGlobal(QPoint(50, 50))),
                           Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(viewport, &postKeyRel);
    check(dblClickSpy.count() == dblsAfterQpa,
          "intervening key press must invalidate double-click pair");

    // Works with commanderEnabled = false as well.
    commanderEnabled = false;
    sendFullDoubleClick(QPoint(50, 50));
    check(dblClickSpy.count() == dblsAfterQpa + 1,
          "unmodified double-click must work when commander mode is disabled");
    commanderEnabled = true;
  }

  // Box-drag selects friendly units inside rect.
  QTest::mousePress(viewport, Qt::LeftButton, Qt::NoModifier, QPoint(20, 20));
  QTest::mouseMove(viewport, QPoint(100, 100));
  check(router.currentCursorKind() == CursorKind::dragBox, "box drag cursor not active");
  QTest::mouseRelease(viewport, Qt::LeftButton, Qt::NoModifier, QPoint(100, 100));
  check(boxSpy.count() == 1 &&
            boxSpy.at(0).at(0).value<std::vector<UnitId>>() == std::vector<UnitId>{friendly},
        "box selection mismatch");

  // Right-click & Shift-right-click orders.
  QTest::mouseClick(viewport, Qt::RightButton, Qt::NoModifier, QPoint(170, 50));
  QTest::mouseClick(viewport, Qt::RightButton, Qt::ShiftModifier, QPoint(120, 120));
  check(orderSpy.count() == 2 && !orderSpy.at(0).at(1).toBool() && orderSpy.at(1).at(1).toBool(),
        "right-click order routing failed");

  // Aiming mode left-click casts; right-click cancels when rightClickCancelsAim=true.
  aiming = 73u;
  router.refreshCursor();
  check(router.currentCursorKind() == CursorKind::cast, "aiming cursor mismatch");
  hasMana = false;
  router.syncCursor();
  check(router.currentCursorKind() == CursorKind::noMana,
        "insufficient mana while aiming must switch cursor to CursorKind::noMana");
  hasMana = true;
  router.syncCursor();
  check(router.currentCursorKind() == CursorKind::cast,
        "restoring sufficient mana while aiming must restore CursorKind::cast");
  QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier, QPoint(170, 50));
  check(aimSpy.count() == 1 && aimSpy.at(0).at(0).toUInt() == 73u, "aim click failed");
  QTest::mouseClick(viewport, Qt::RightButton, Qt::NoModifier, QPoint(100, 100));
  check(cancelSpy.count() == 1, "right-click aim cancel failed");

  // Default classic M&M control scheme (rightClickCancelsAim=false, matching Chaos.exe 0x004fdad0):
  // - Right-click while aiming casts the armed spell at the cursor (does not move or cancel).
  // - Left-click on empty ground or an enemy cancels aiming without casting or changing selection.
  // - Left-click on a friendly unit cancels aiming AND selects that unit.
  router.setRightClickCancelsAim(false);
  aiming = 71u; // Fireball
  router.refreshCursor();
  {
    const int ordersBefore = orderSpy.count();
    const int aimsBefore = aimSpy.count();
    const int cancelsBefore = cancelSpy.count();
    const int actorsBefore = actorSpy.count();
    QTest::mouseClick(viewport, Qt::RightButton, Qt::NoModifier, QPoint(170, 50));
    check(aimSpy.count() == aimsBefore + 1 && aimSpy.last().at(0).toUInt() == 71u,
          "right-click while aiming must cast armed spell when rightClickCancelsAim=false");
    check(orderSpy.count() == ordersBefore && cancelSpy.count() == cancelsBefore,
          "right-click while aiming must not issue a move order or cancel aim");

    // Left-click empty ground cancels aiming without casting or emitting actorClickRequested.
    QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier, QPoint(100, 120));
    check(cancelSpy.count() == cancelsBefore + 1,
          "left-click on ground while aiming must emit cancelRequested");
    check(aimSpy.count() == aimsBefore + 1 && actorSpy.count() == actorsBefore,
          "left-click on ground while aiming must not cast or emit actorClickRequested");

    // Left-click enemy cancels aiming without casting or emitting actorClickRequested.
    QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier, QPoint(170, 50));
    check(cancelSpy.count() == cancelsBefore + 2,
          "left-click on enemy while aiming must emit cancelRequested");
    check(aimSpy.count() == aimsBefore + 1 && actorSpy.count() == actorsBefore,
          "left-click on enemy while aiming must not cast or emit actorClickRequested");

    // Left-click friendly unit cancels aiming AND selects that friendly unit.
    QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier, QPoint(50, 50));
    check(cancelSpy.count() == cancelsBefore + 3,
          "left-click on friendly while aiming must emit cancelRequested");
    check(actorSpy.count() == actorsBefore + 1 && !actorSpy.last().at(1).toBool(),
          "left-click on friendly while aiming must also emit actorClickRequested");
    check(aimSpy.count() == aimsBefore + 1,
          "left-click on friendly while aiming must not cast the armed spell");
  }
  router.setRightClickCancelsAim(true);
  aiming.reset();

  // Guard directive click.
  directive = CommanderDirective::guard;
  QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier, QPoint(50, 50));
  check(dirClickSpy.count() == 1 &&
            dirClickSpy.at(0).at(0).value<CommanderDirective>() == CommanderDirective::guard,
        "directive click failed");
  directive = CommanderDirective::none;

  // Middle-drag camera pan.
  QTest::mousePress(viewport, Qt::MiddleButton, Qt::NoModifier, QPoint(100, 100));
  QTest::mouseMove(viewport, QPoint(85, 110));
  QTest::mouseRelease(viewport, Qt::MiddleButton, Qt::NoModifier, QPoint(85, 110));
  check(panSpy.count() >= 1 && panSpy.last().at(0).toInt() == 15 &&
            panSpy.last().at(1).toInt() == -10,
        "middle-drag camera pan delta mismatch");

  // Keyboard pan, rotate, spell hotkeys, commander directives, Escape.
  viewport->setFocus();
  const int cancelsBeforeEsc = cancelSpy.count();
  QTest::keyClick(&window, Qt::Key_Right);
  QTest::keyClick(&window, Qt::Key_W);
  QTest::keyClick(&window, Qt::Key_Period);
  QTest::keyClick(&window, Qt::Key_Comma);
  QTest::keyClick(&window, Qt::Key_2);
  QTest::keyClick(&window, Qt::Key_G);
  QTest::keyClick(&window, Qt::Key_H);
  QTest::keyClick(&window, Qt::Key_Escape);
  check(panSpy.count() >= 3, "keyboard pan failed");
  check(rotSpy.count() == 2 && rotSpy.at(0).at(0).toBool() && !rotSpy.at(1).at(0).toBool(),
        "camera rotate keys failed");
  check(spellKeySpy.count() == 1 && spellKeySpy.at(0).at(0).toString() == "2",
        "spell hotkey routing failed");
  check(dirKeySpy.count() == 2 &&
            dirKeySpy.at(0).at(0).value<CommanderDirective>() == CommanderDirective::guard &&
            dirKeySpy.at(1).at(0).value<CommanderDirective>() == CommanderDirective::stop,
        "directive hotkeys failed");
  check(cancelSpy.count() == cancelsBeforeEsc + 1, "Escape cancel failed");

  // Focus protection: typing in QLineEdit must not trigger pan/spell hotkeys.
  seedEdit->setFocus();
  QApplication::processEvents();
  const int panBefore = panSpy.count();
  const int spellBefore = spellKeySpy.count();
  QTest::keyClick(seedEdit, Qt::Key_1);
  QTest::keyClick(seedEdit, Qt::Key_W);
  check(panSpy.count() == panBefore && spellKeySpy.count() == spellBefore,
        "router stole keystrokes from focused QLineEdit");

  // Suspension clears hover and blocks further events.
  viewport->setFocus();
  QTest::mouseMove(viewport, QPoint(50, 50));
  check(router.hoveredUnit() == friendly, "pre-suspend hover missing");
  router.setSuspended(true);
  check(!router.hoveredUnit().has_value() && router.currentCursorKind() == CursorKind::normal,
        "suspend did not clear hover/cursor");
  const int actorBefore = actorSpy.count();
  QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier, QPoint(50, 50));
  check(actorSpy.count() == actorBefore, "suspended router still emitted click");

  // Native viewport 8-way edge scrolling + clean cancellation.
  router.setSuspended(false);
  router.setEdgeScrollingEnabled(true);
  router.setEdgeScrollMargin(12);
  router.setEdgeScrollStep(16);
  router.setEdgeScrollIntervalMs(10);
  struct EdgeCase {
    QPoint pos;
    int dx, dy;
    CursorKind cursor;
  };
  const EdgeCase edgeCases[] = {
      {QPoint(2, 120), -1, 0, CursorKind::scrollLeft},
      {QPoint(317, 120), 1, 0, CursorKind::scrollRight},
      {QPoint(160, 2), 0, -1, CursorKind::scrollUp},
      {QPoint(160, 237), 0, 1, CursorKind::scrollDown},
      {QPoint(2, 2), -1, -1, CursorKind::scrollUpLeft},
      {QPoint(317, 2), 1, -1, CursorKind::scrollUpRight},
      {QPoint(2, 237), -1, 1, CursorKind::scrollDownLeft},
      {QPoint(317, 237), 1, 1, CursorKind::scrollDownRight},
  };
  for (const auto &ec : edgeCases) {
    panSpy.clear();
    QTest::mouseMove(viewport, ec.pos);
    check(router.edgeScrollDirection() == std::pair<int, int>{ec.dx, ec.dy},
          "edge scroll direction mismatch");
    check(router.currentCursorKind() == ec.cursor, "edge scroll cursor mismatch");
    QTest::qWait(28);
    check(panSpy.count() >= 1 && panSpy.last().at(0).toInt() == ec.dx * 16 &&
              panSpy.last().at(1).toInt() == ec.dy * 16,
          "edge scroll timer did not emit expected pan delta");
  }
  // Returning to interior stops edge scrolling and restores contextual cursor.
  QTest::mouseMove(viewport, QPoint(100, 120));
  check(router.edgeScrollDirection() == std::pair<int, int>{0, 0} &&
            router.currentCursorKind() == CursorKind::move,
        "moving away from edge did not stop edge scroll");
  // Leave event stops edge scrolling.
  QTest::mouseMove(viewport, QPoint(2, 120));
  check(router.edgeScrollDirection() == std::pair<int, int>{-1, 0}, "pre-leave edge scroll missing");
  QEvent leave(QEvent::Leave);
  QApplication::sendEvent(viewport, &leave);
  check(router.edgeScrollDirection() == std::pair<int, int>{0, 0}, "leave did not stop edge scroll");
}

void testComposableGameplayHud() {
  auto *viewport = new QLabel;
  viewport->setFixedSize(640, 360);
  GameplayHudWidget hud(viewport);
  hud.show();
  auto snap = makeSampleSnapshot();
  snap.minimap.cameraViewportQuad = std::array<QPointF, 4>{
      QPointF(2.0, 6.0), QPointF(10.0, 2.0), QPointF(14.0, 10.0), QPointF(6.0, 14.0)};
  snap.hoveredUnit = snap.units[1];
  snap.hoverScreenPos = QPoint(120, 80);
  snap.dialogue = HudDialogueCard{1, 1, 0, QStringLiteral("Guide"),
                                  QStringLiteral("Use minimap to scout."), {}, true};
  hud.applySnapshot(snap);
  QApplication::processEvents();

  check(hud.minimap()->isVisible(), "HUD minimap hidden");
  check(hud.wizardSpellBar()->isVisible(), "HUD wizard bar hidden");
  check(hud.selectionPanel()->isVisible(), "HUD selection panel hidden");
  check(hud.dialogueCard()->isVisible(), "HUD dialogue card hidden");
  check(hud.hoverTooltip()->isVisible(), "HUD hover tooltip hidden");
  check(!hud.outcomeBanner()->isVisible(), "HUD outcome banner prematurely visible");

  QSignalSpy skipSpy(&hud, &GameplayHudWidget::dialogueSkipRequested);
  check(hud.triggerDialogueSkip() && skipSpy.count() == 1, "HUD dialogue skip relay failed");
  QSignalSpy castSpy(&hud, &GameplayHudWidget::spellCastRequested);
  check(hud.triggerSpellHotkey("2") && castSpy.count() == 1, "HUD spell hotkey relay failed");

  snap.dialogue.reset();
  snap.outcome = BattleOutcome::defeat;
  hud.applySnapshot(snap);
  QApplication::processEvents();
  check(!hud.dialogueCard()->isVisible() && hud.outcomeBanner()->isVisible(),
        "HUD defeat banner handoff failed");

  // Layout stability regression: toggling cast windup, idle creatures, and long feedback text
  // must never change viewport geometry or bottom HUD dock height.
  snap.outcome = BattleOutcome::playing;
  snap.wizard.pendingCast.reset();
  snap.idleCreatureCount = 0;
  snap.feedbackMessage.clear();
  hud.applySnapshot(snap);
  QApplication::processEvents();
  const QRect viewportRectBefore = viewport->geometry();
  auto *bottomDock = hud.findChild<QWidget *>("hudBottomDock");
  check(bottomDock != nullptr, "hudBottomDock missing");
  const int dockHeightBefore = bottomDock->height();

  HudPendingCast pc;
  pc.spellId = 1;
  pc.spellName = QStringLiteral("Summon Brownie");
  pc.remainingTicks = 12;
  pc.totalTicks = 15;
  snap.wizard.pendingCast = pc;
  snap.idleCreatureCount = 3;
  snap.feedbackMessage =
      QStringLiteral("Channeling Summon Brownie (12t)... click ground to place your summoned ally");
  hud.applySnapshot(snap);
  QApplication::processEvents();
  check(viewport->geometry() == viewportRectBefore && bottomDock->height() == dockHeightBefore,
        "summon windup / idle creature bar / feedback text must not shift HUD dock or viewport");

  snap.wizard.pendingCast.reset();
  snap.idleCreatureCount = 0;
  snap.feedbackMessage.clear();
  hud.applySnapshot(snap);
  QApplication::processEvents();
  check(viewport->geometry() == viewportRectBefore && bottomDock->height() == dockHeightBefore,
        "clearing summon windup / idle creature bar must keep HUD dock and viewport fixed");

  // Selection layout-stability regression on an expanding viewport (matching PureNativeBattleWindow):
  // selecting 2+ characters, then 1 character (with or without status badges/veterancy/long orders),
  // empty selection, many units, or control groups must never resize the viewport or HUD dock.
  for (const QSize windowSize : {QSize(1024, 740), QSize(800, 600)}) {
    auto *expViewport = new QLabel;
    expViewport->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    expViewport->setMinimumSize(320, 200);
    GameplayHudWidget expHud(expViewport);
    expHud.resize(windowSize);
    expHud.show();

    auto selSnap = makeSampleSnapshot();
    selSnap.outcome = BattleOutcome::playing;
    selSnap.dialogue.reset();
    selSnap.hoveredUnit.reset();
    selSnap.wizard.pendingCast.reset();
    selSnap.idleCreatureCount = 0;
    selSnap.controlGroupCounts.fill(0);
    selSnap.selection = {selSnap.units[0].id}; // single wizard, no status badges or veterancy
    expHud.applySnapshot(selSnap);
    QApplication::processEvents();

    auto *expDock = expHud.findChild<QWidget *>("hudBottomDock");
    check(expDock != nullptr, "expanding HUD missing hudBottomDock");
    const QRect stableViewportRect = expViewport->geometry();
    const int stableDockHeight = expDock->height();
    const QSize stableWindowSize = expHud.size();
    check(stableViewportRect.width() > 0 && stableViewportRect.height() > 0,
          "expanding viewport must have non-empty initial geometry");

    auto assertStable = [&](const char *phase) {
      QApplication::processEvents();
      if (expViewport->geometry() != stableViewportRect || expDock->height() != stableDockHeight ||
          expHud.size() != stableWindowSize) {
        throw std::runtime_error(std::string("selection HUD layout shifted during ") + phase);
      }
      auto *selLabel = expHud.selectionPanel()->selectionSummaryLabel();
      check(selLabel != nullptr && selLabel->width() >= selLabel->sizeHint().width(),
            "selection summary label must not clip its own sizeHint width");
    };

    // Select 2 characters -> then back to 1 character (exact user-reported transition).
    selSnap.selection = {selSnap.units[0].id, selSnap.units[1].id};
    expHud.applySnapshot(selSnap);
    assertStable("2-unit multi-selection");

    selSnap.selection = {selSnap.units[0].id};
    expHud.applySnapshot(selSnap);
    assertStable("2-unit -> 1-unit transition");

    // Single unit with status badges, veterancy, and queued orders -> back to plain single unit.
    selSnap.selection = {selSnap.units[1].id};
    expHud.applySnapshot(selSnap);
    assertStable("single unit with status badges and veterancy");

    selSnap.selection = {selSnap.units[0].id};
    expHud.applySnapshot(selSnap);
    assertStable("status-badged single unit -> plain single unit");

    // Empty selection -> back to single unit.
    selSnap.selection.clear();
    expHud.applySnapshot(selSnap);
    assertStable("empty selection");

    // Overflowing multi-selection (8 units with orders) + all 9 control groups -> back to 1 unit.
    selSnap.selection.clear();
    for (unsigned i = 0; i < 8; ++i) {
      HudUnitSnapshot extra = selSnap.units[2];
      extra.id = UnitId{0, 20 + i, 1};
      extra.name = QStringLiteral("Crocodile");
      extra.orders = HudOrderSummary{QStringLiteral("Move (%1, %2)").arg(10 + i).arg(14 + i),
                                     {QStringLiteral("Attack #3")}, std::nullopt, false, false};
      selSnap.units.push_back(extra);
      selSnap.selection.push_back(extra.id);
    }
    selSnap.controlGroupCounts.fill(2);
    selSnap.idleCreatureCount = 4;
    expHud.applySnapshot(selSnap);
    assertStable("8-unit overflowing roster + all 9 control groups");

    selSnap.selection = {selSnap.units[0].id};
    selSnap.controlGroupCounts.fill(0);
    selSnap.idleCreatureCount = 0;
    expHud.applySnapshot(selSnap);
    assertStable("8-unit overflowing roster -> 1-unit transition");
  }
}

void testControlGroupsAndIdleCycling() {
  // 1. Pure ControlGroupManager state, pruning, centroid, and round-robin idle cycling.
  auto snap = makeSampleSnapshot();
  HudUnitSnapshot busy = snap.units[1];
  busy.orders = HudOrderSummary{QStringLiteral("Attack"), {}, std::nullopt, false, false};
  snap.units[1] = busy;

  HudUnitSnapshot idle1;
  idle1.id = UnitId{1, 10, 1};
  idle1.name = QStringLiteral("Goblin");
  idle1.faction = Faction::friendly;
  idle1.alive = true;
  idle1.selectable = true;
  idle1.health = 40;
  idle1.maxHealth = 40;
  idle1.cell = CellCoord{12, 16, 0};

  HudUnitSnapshot idle2 = idle1;
  idle2.id = UnitId{1, 11, 1};
  idle2.name = QStringLiteral("Redcap");
  idle2.cell = CellCoord{20, 24, 0};

  HudUnitSnapshot deadUnit = idle1;
  deadUnit.id = UnitId{1, 12, 1};
  deadUnit.alive = false;

  snap.units.push_back(idle1);
  snap.units.push_back(idle2);
  snap.units.push_back(deadUnit);

  ControlGroupManager mgr;
  check(!mgr.assign(0, {idle1.id}) && !mgr.assign(10, {idle1.id}),
        "invalid control group indices must fail closed");
  check(mgr.assign(1, {idle1.id, idle1.id, deadUnit.id}), "assign group 1");
  check(mgr.append(1, {idle2.id}), "append group 1");
  check(mgr.recall(1, &snap) == std::vector<UnitId>({idle1.id, idle2.id}),
        "recall with liveSnapshot excludes dead units and deduplicates");
  check(mgr.firstGroupFor(idle2.id) == 1, "firstGroupFor returns group 1");
  const auto center = ControlGroupManager::centroidOf({idle1.id, idle2.id}, snap);
  check(center.has_value() && center->x == 16 && center->y == 20,
        "centroidOf averages live unit coordinates");

  mgr.prune(snap);
  check(mgr.recall(1).size() == 2, "prune removes dead members permanently");
  const auto counts = mgr.groupCounts(&snap);
  check(counts[0] == 2 && counts[1] == 0, "groupCounts reflects live members");

  const auto idleList = ControlGroupManager::idleFriendlyCreatures(snap);
  check(idleList == std::vector<UnitId>({idle1.id, idle2.id}),
        "idleFriendlyCreatures ignores wizards, enemies, dead, and ordered creatures");
  {
    HudSnapshot popSnap = snap;
    HudPlaceOfPower pop;
    pop.cell = idle1.cell;
    pop.owner = Faction::friendly;
    pop.holder = idle1.id;
    popSnap.placesOfPower.push_back(pop);
    const auto popIdle = ControlGroupManager::idleFriendlyCreatures(popSnap);
    check(popIdle == std::vector<UnitId>({idle2.id}),
          "idleFriendlyCreatures must exclude creatures producing mana on a Place of Power");
  }
  const auto firstIdle = mgr.cycleIdleCreature(snap, {});
  check(firstIdle == idle1.id, "first idle cycle selects first idle creature");
  const auto secondIdle = mgr.cycleIdleCreature(snap, {*firstIdle});
  check(secondIdle == idle2.id, "second idle cycle advances to second idle creature");
  const auto wrappedIdle = mgr.cycleIdleCreature(snap, {*secondIdle});
  check(wrappedIdle == idle1.id, "third idle cycle wraps round-robin");

  // 2. NativeInputRouter Ctrl+1..9 assign, Alt+1..9 recall + double-tap focus, digit-mode, Tab idle.
  QWidget window;
  auto *viewport = new QWidget(&window);
  viewport->resize(320, 240);
  window.show();
  NativeInputRouter router(viewport, &window);
  router.setGroupDoubleTapMs(400);

  QSignalSpy assignSpy(&router, &NativeInputRouter::controlGroupAssignRequested);
  QSignalSpy recallSpy(&router, &NativeInputRouter::controlGroupRecallRequested);
  QSignalSpy idleSpy(&router, &NativeInputRouter::cycleIdleCreatureRequested);
  QSignalSpy spellSpy(&router, &NativeInputRouter::spellHotkeyRequested);

  viewport->setFocus();
  QTest::keyClick(&window, Qt::Key_1, Qt::ControlModifier);
  QTest::keyClick(&window, Qt::Key_1, Qt::ControlModifier | Qt::ShiftModifier);
  check(assignSpy.count() == 2 && assignSpy.at(0).at(0).toInt() == 1 &&
            !assignSpy.at(0).at(1).toBool() && assignSpy.at(1).at(1).toBool(),
        "Ctrl+1 assign and Ctrl+Shift+1 append signals");

  QTest::keyClick(&window, Qt::Key_1, Qt::AltModifier);
  QTest::keyClick(&window, Qt::Key_1, Qt::AltModifier);
  check(recallSpy.count() == 2 && recallSpy.at(0).at(0).toInt() == 1 &&
            !recallSpy.at(0).at(1).toBool() && recallSpy.at(1).at(1).toBool(),
        "Alt+1 recall and rapid double-tap focusCamera");

  QTest::keyClick(&window, Qt::Key_3, Qt::NoModifier);
  check(spellSpy.count() == 1 && spellSpy.at(0).at(0).toString() == "3",
        "default digit mode keeps spell hotkeys");
  router.setControlGroupDigitMode(true);
  QTest::keyClick(&window, Qt::Key_3, Qt::NoModifier);
  check(recallSpy.count() == 3 && recallSpy.at(2).at(0).toInt() == 3 &&
            !recallSpy.at(2).at(1).toBool(),
        "controlGroupDigitMode routes plain digits to group recall");

  QTest::keyClick(&window, Qt::Key_Tab, Qt::NoModifier);
  check(idleSpy.count() == 1, "Tab emits cycleIdleCreatureRequested");
  QTest::keyClick(&window, Qt::Key_F2, Qt::NoModifier);
  check(idleSpy.count() == 2, "F2 emits cycleIdleCreatureRequested");

  // 3. GameplayHudWidget + SelectionPanel control-group chips & idle pill relay.
  auto *hudViewport = new QLabel;
  hudViewport->setFixedSize(640, 360);
  GameplayHudWidget hud(hudViewport);
  hud.show();

  snap.controlGroupCounts = counts;
  snap.controlGroupHealthPct = mgr.groupHealthPercents(snap);
  snap.controlGroupSummaries = mgr.groupSummaries(snap);
  check(snap.controlGroupHealthPct[0] > 0u && snap.controlGroupHealthPct[0] <= 100u &&
            !snap.controlGroupSummaries[0].isEmpty(),
        "ControlGroupManager must compute group health percentage and composition summary");
  snap.activeControlGroup = 1;
  snap.idleCreatureCount = static_cast<unsigned>(idleList.size());
  hud.applySnapshot(snap);
  QApplication::processEvents();

  auto *bar = hud.selectionPanel()->controlGroupsBar();
  auto *g1Btn = hud.selectionPanel()->findChild<QPushButton *>(QStringLiteral("hudControlGroup_1"));
  auto *g2Btn = hud.selectionPanel()->findChild<QPushButton *>(QStringLiteral("hudControlGroup_2"));
  auto *idleBtn = hud.selectionPanel()->idleCreaturesButton();
  check(bar != nullptr && bar->isVisible(), "control groups bar visible when populated");
  check(g1Btn != nullptr && g1Btn->isVisible() && g1Btn->text().contains("[1] 2") &&
            g1Btn->toolTip().contains("% HP") &&
            g1Btn->toolTip().contains(snap.controlGroupSummaries[0]),
        "group 1 chip visible with member count, health tooltip, and composition summary");
  check(g2Btn != nullptr && !g2Btn->isVisible(), "empty group 2 chip stays hidden");
  check(idleBtn != nullptr && idleBtn->isVisible() && idleBtn->text() == "Idle (2)",
        "idle creature pill displays count");

  QSignalSpy hudGroupSpy(&hud, &GameplayHudWidget::controlGroupSelected);
  QSignalSpy hudIdleSpy(&hud, &GameplayHudWidget::cycleIdleCreatureRequested);
  g1Btn->click();
  g1Btn->click();
  idleBtn->click();
  check(hudGroupSpy.count() == 2 && hudGroupSpy.at(0).at(0).toInt() == 1 &&
            !hudGroupSpy.at(0).at(1).toBool() && hudGroupSpy.at(1).at(1).toBool(),
        "HUD group chip single/double click relay");
  check(hudIdleSpy.count() == 1, "HUD idle pill click relay");
}

} // namespace

int main(int argc, char **argv) try {
  QApplication app(argc, argv);
  testMinimapWidget();
  testWizardSpellBar();
  testSelectionPanelAndHover();
  testMissionDialogueAndOutcome();
  testNativeCursorAndInputRouter();
  testComposableGameplayHud();
  testControlGroupsAndIdleCycling();
  std::cout << "gameplay-hud-test: all checks passed\n";
  return 0;
} catch (const std::exception &error) {
  std::cerr << "gameplay-hud-test failed: " << error.what() << '\n';
  return 1;
}
