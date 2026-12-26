#include "selection_panel.hpp"
#include <QApplication>
#include <QButtonGroup>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>
#include <algorithm>

namespace mnm::hud {
namespace {

QColor factionColor(Faction faction) {
  switch (faction) {
  case Faction::friendly:
    return QColor(QStringLiteral("#4fcaff"));
  case Faction::enemy:
    return QColor(QStringLiteral("#ff675a"));
  case Faction::neutral:
  default:
    return QColor(QStringLiteral("#ffda82"));
  }
}

QString factionPrefix(Faction faction) {
  switch (faction) {
  case Faction::friendly:
    return QStringLiteral("Your");
  case Faction::enemy:
    return QStringLiteral("Enemy");
  case Faction::neutral:
  default:
    return QStringLiteral("Neutral");
  }
}

QString orderSummaryCompact(const HudOrderSummary &orders) {
  QString out;
  if (orders.guardTarget)
    out = QStringLiteral("Guard");
  else if (orders.patrolling)
    out = QStringLiteral("Patrol");
  else if (!orders.activeText.isEmpty())
    out = orders.activeText;
  if (!orders.queuedTexts.empty())
    out += QStringLiteral(" +%1").arg(orders.queuedTexts.size());
  return out;
}

QString buttonStyle(bool highlighted) {
  if (highlighted) {
    return QStringLiteral(
        "QPushButton { background:#2b3d57; color:#fff5d0; border:1px solid #ffe086; "
        "border-radius:3px; padding:1px 6px; font-size:11px; font-weight:700; }");
  }
  return QStringLiteral(
      "QPushButton { background:#1a2433; color:#e6dec8; border:1px solid #4a5a72; "
      "border-radius:3px; padding:1px 6px; font-size:11px; font-weight:600; }"
      "QPushButton:checked { background:#2a405c; color:#fff4cf; border:1px solid #ffe086; }"
      "QPushButton:hover { background:#243347; border:1px solid #96a8c2; }"
      "QPushButton:disabled { background:#151b24; color:#606a78; border:1px solid #2b3240; }");
}

QString portraitStyle(bool multi) {
  if (multi) {
    return QStringLiteral(
        "background:#172436; color:#ffe086; border:1px solid #c8a45c; border-radius:4px; "
        "font-weight:700; font-size:14px;");
  }
  return QStringLiteral(
      "background:#101724; border:1px solid #8a6f3d; border-radius:4px;");
}

} // namespace

HoverTooltipWidget::HoverTooltipWidget(QWidget *parent) : QWidget(parent) {
  setObjectName(QStringLiteral("hudHoverTooltip"));
  setAttribute(Qt::WA_TransparentForMouseEvents, true);
  setFocusPolicy(Qt::NoFocus);
  setStyleSheet(QStringLiteral(
      "QWidget#hudHoverTooltip { background:rgba(14, 20, 30, 232); "
      "border:1px solid #b59454; border-radius:4px; }"));

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(8, 5, 8, 5);
  layout->setSpacing(3);

  titleLabel_ = new QLabel;
  titleLabel_->setObjectName(QStringLiteral("hudHoverTitle"));
  titleLabel_->setStyleSheet(QStringLiteral("color:#f6ebd0; font-weight:700; font-size:12px;"));
  layout->addWidget(titleLabel_);

  hpBar_ = new QProgressBar;
  hpBar_->setTextVisible(false);
  hpBar_->setFixedHeight(6);
  hpBar_->setMinimumWidth(120);
  layout->addWidget(hpBar_);

  metaLabel_ = new QLabel;
  metaLabel_->setObjectName(QStringLiteral("hudHoverMeta"));
  metaLabel_->setStyleSheet(QStringLiteral("color:#c7d3e3; font-size:11px;"));
  layout->addWidget(metaLabel_);

  hide();
}

void HoverTooltipWidget::applyHover(const std::optional<HudUnitSnapshot> &hovered,
                                    const QPoint &viewportPos,
                                    const QRect &viewportBounds) {
  if (!hovered || !hovered->alive) {
    hide();
    return;
  }

  const QColor accent = factionColor(hovered->faction);
  const QString title =
      hovered->title.isEmpty()
          ? QStringLiteral("%1 %2").arg(factionPrefix(hovered->faction), hovered->name)
          : hovered->title;
  titleLabel_->setText(title);
  const QString titleStyle =
      QStringLiteral("color:%1; font-weight:700; font-size:12px;").arg(accent.name());
  if (titleLabel_->styleSheet() != titleStyle)
    titleLabel_->setStyleSheet(titleStyle);

  hpBar_->setRange(0, int(std::max(1u, hovered->maxHealth)));
  hpBar_->setValue(int(std::min(hovered->health, hovered->maxHealth)));
  const QString hpStyle =
      QStringLiteral("QProgressBar { background:#0f141d; border:1px solid #3c4657; border-radius:2px; }"
                     "QProgressBar::chunk { background:%1; }")
          .arg(accent.name());
  if (hpBar_->styleSheet() != hpStyle)
    hpBar_->setStyleSheet(hpStyle);

  QStringList meta;
  const unsigned hpPct = (hovered->health * 100u) / std::max(1u, hovered->maxHealth);
  meta.append(QStringLiteral("%1 / %2 HP (%3%)")
                  .arg(hovered->health)
                  .arg(hovered->maxHealth)
                  .arg(hpPct));
  if (hovered->veterancy && !hovered->veterancy->rankName.isEmpty()) {
    meta.append(QStringLiteral("%1 (%2 XP)")
                    .arg(hovered->veterancy->rankName)
                    .arg(hovered->veterancy->xp));
  }
  if (hovered->orders) {
    const QString ord = orderSummaryCompact(*hovered->orders);
    if (!ord.isEmpty())
      meta.append(ord);
  }
  for (const auto &status : hovered->statuses) {
    meta.append(status.remainingTicks > 0
                    ? QStringLiteral("%1 %2t").arg(status.name).arg(status.remainingTicks)
                    : status.name);
  }
  metaLabel_->setText(meta.join(QStringLiteral("  ·  ")));

  adjustSize();
  const int pad = 14;
  int x = viewportPos.x() + pad;
  int y = viewportPos.y() + pad;
  if (x + width() > viewportBounds.right() - 4)
    x = viewportPos.x() - width() - pad;
  if (y + height() > viewportBounds.bottom() - 4)
    y = viewportPos.y() - height() - pad;
  x = std::clamp(x, viewportBounds.left() + 4, std::max(viewportBounds.left() + 4, viewportBounds.right() - width() - 4));
  y = std::clamp(y, viewportBounds.top() + 4, std::max(viewportBounds.top() + 4, viewportBounds.bottom() - height() - 4));
  move(x, y);
  show();
  raise();
}

QString HoverTooltipWidget::titleText() const { return titleLabel_->text(); }

SelectionPanel::SelectionPanel(QWidget *parent) : QWidget(parent) {
  setObjectName(QStringLiteral("hudSelectionPanel"));
  setAccessibleName(QStringLiteral("Selection and commander panel"));

  auto *root = new QVBoxLayout(this);
  root->setContentsMargins(3, 1, 3, 1);
  root->setSpacing(1);

  // Commander orders bar inside a zero-min-width horizontal scroll strip so enabling
  // Commander mode never pushes a 640x480 or 800x600 window wider.
  auto *commanderScroll = new QScrollArea(this);
  commanderScroll->setObjectName(QStringLiteral("hudCommanderScroll"));
  commanderScroll->setFrameShape(QFrame::NoFrame);
  commanderScroll->setWidgetResizable(true);
  commanderScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  commanderScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  commanderScroll->setStyleSheet(QStringLiteral(
      "QScrollArea { background:transparent; }"
      "QScrollBar:horizontal { height:4px; background:#10151f; border:none; }"
      "QScrollBar::handle:horizontal { background:#45556e; border-radius:2px; min-width:20px; }"
      "QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width:0px; }"));
  commanderScroll->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  commanderScroll->setMinimumWidth(0);
  commanderScroll->setFixedHeight(22);

  commanderBar_ = new QWidget;
  commanderBar_->setObjectName(QStringLiteral("hudCommanderBar"));
  commanderBar_->setStyleSheet(QStringLiteral("background:transparent;"));
  auto *cmdRow = new QHBoxLayout(commanderBar_);
  cmdRow->setContentsMargins(0, 0, 0, 0);
  cmdRow->setSpacing(3);

  auto makeButton = [&](const char *name, auto handler, bool checkable = false) {
    auto *btn = new QPushButton(QString::fromLatin1(name));
    btn->setObjectName(QString::fromLatin1(name));
    btn->setFocusPolicy(Qt::NoFocus);
    btn->setCheckable(checkable);
    btn->setStyleSheet(buttonStyle(false));
    connect(btn, &QPushButton::clicked, this, handler);
    cmdRow->addWidget(btn);
    return btn;
  };

  makeButton("Select all", [this] { Q_EMIT selectAllRequested(); });

  formationGroup_ = new QButtonGroup(this);
  formationGroup_->setExclusive(true);
  lineButton_ = makeButton("Line", [this] { Q_EMIT formationSelected(Formation::line); }, true);
  columnButton_ = makeButton("Column", [this] { Q_EMIT formationSelected(Formation::column); }, true);
  wedgeButton_ = makeButton("Wedge", [this] { Q_EMIT formationSelected(Formation::wedge); }, true);
  boxButton_ = makeButton("Box", [this] { Q_EMIT formationSelected(Formation::box); }, true);
  for (auto *b : {lineButton_, columnButton_, wedgeButton_, boxButton_})
    formationGroup_->addButton(b);
  lineButton_->setChecked(true);

  stanceGroup_ = new QButtonGroup(this);
  stanceGroup_->setExclusive(true);
  aggressiveButton_ =
      makeButton("Aggressive", [this] { Q_EMIT stanceSelected(Stance::aggressive); }, true);
  defensiveButton_ =
      makeButton("Defensive", [this] { Q_EMIT stanceSelected(Stance::defensive); }, true);
  holdButton_ =
      makeButton("Hold", [this] { Q_EMIT stanceSelected(Stance::holdGround); }, true);
  for (auto *b : {aggressiveButton_, defensiveButton_, holdButton_})
    stanceGroup_->addButton(b);
  aggressiveButton_->setChecked(true);

  guardButton_ = makeButton("Guard", [this] { Q_EMIT directiveSelected(CommanderDirective::guard); });
  patrolButton_ = makeButton("Patrol", [this] { Q_EMIT directiveSelected(CommanderDirective::patrol); });
  stopButton_ = makeButton("Stop", [this] { Q_EMIT directiveSelected(CommanderDirective::stop); });

  commandHint_ = new QLabel(QStringLiteral("Drag • Shift toggle • C hide"));
  commandHint_->setObjectName(QStringLiteral("hudCommandHint"));
  commandHint_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  commandHint_->setStyleSheet(QStringLiteral("color:#9aa8bd; font-size:10px;"));
  commandHint_->setToolTip(QStringLiteral(
      "Drag box to select • Shift-click to toggle selection • Press C to hide command bar"));
  cmdRow->addWidget(commandHint_, 1);
  commanderScroll->setWidget(commanderBar_);
  commanderScroll->hide();
  root->addWidget(commanderScroll);

  // Unit detail + multi-selection roster row
  auto *unitRow = new QHBoxLayout;
  unitRow->setSpacing(5);

  portraitLabel_ = new QLabel;
  portraitLabel_->setObjectName(QStringLiteral("hudUnitPortrait"));
  portraitLabel_->setFixedSize(32, 32);
  portraitLabel_->setAlignment(Qt::AlignCenter);
  portraitLabel_->setStyleSheet(portraitStyle(false));
  unitRow->addWidget(portraitLabel_, 0, Qt::AlignVCenter);

  auto *infoCol = new QVBoxLayout;
  infoCol->setContentsMargins(0, 0, 0, 0);
  infoCol->setSpacing(2);

  // Single-line selection summary + HP/veterancy row inside a zero-min-width fixed-height
  // scroll strip so long selection/order/status text never widens or resizes the viewport.
  headerScroll_ = new QScrollArea(this);
  headerScroll_->setObjectName(QStringLiteral("hudUnitHeaderScroll"));
  headerScroll_->setFrameShape(QFrame::NoFrame);
  headerScroll_->setWidgetResizable(true);
  headerScroll_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  headerScroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  headerScroll_->setStyleSheet(QStringLiteral("QScrollArea { background:transparent; }"));
  headerScroll_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  headerScroll_->setMinimumWidth(0);
  headerScroll_->setFixedHeight(20);

  headerHost_ = new QWidget;
  headerHost_->setStyleSheet(QStringLiteral("background:transparent;"));
  auto *headerRow = new QHBoxLayout(headerHost_);
  headerRow->setContentsMargins(0, 0, 0, 0);
  headerRow->setSpacing(8);

  selectionSummaryLabel_ = new QLabel(QStringLiteral("No unit selected"));
  selectionSummaryLabel_->setObjectName(QStringLiteral("selection"));
  selectionSummaryLabel_->setStyleSheet(QStringLiteral("color:#f4ead0; font-weight:600;"));
  selectionSummaryLabel_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
  headerRow->addWidget(selectionSummaryLabel_);

  unitHpBar_ = new QProgressBar;
  unitHpBar_->setObjectName(QStringLiteral("hudUnitHpBar"));
  unitHpBar_->setTextVisible(false);
  unitHpBar_->setFixedSize(88, 10);
  unitHpBar_->hide();
  headerRow->addWidget(unitHpBar_);

  veterancyLabel_ = new QLabel;
  veterancyLabel_->setObjectName(QStringLiteral("hudUnitVeterancy"));
  veterancyLabel_->setStyleSheet(QStringLiteral("color:#ffda82; font-weight:600; font-size:11px;"));
  veterancyLabel_->hide();
  headerRow->addWidget(veterancyLabel_);

  veterancyBar_ = new QProgressBar;
  veterancyBar_->setObjectName(QStringLiteral("hudUnitVeterancyBar"));
  veterancyBar_->setTextVisible(false);
  veterancyBar_->setFixedSize(64, 8);
  veterancyBar_->setStyleSheet(QStringLiteral(
      "QProgressBar { background:#111722; border:1px solid #6b5734; border-radius:2px; }"
      "QProgressBar::chunk { background:#ffda82; }"));
  veterancyBar_->hide();
  headerRow->addWidget(veterancyBar_);

  headerRow->addStretch();
  headerScroll_->setWidget(headerHost_);
  infoCol->addWidget(headerScroll_);

  // Status effect badges + multi-select roster inside a fixed-height horizontal scroll strip
  // so transitioning between multi-selection, single selection (with or without status badges),
  // and empty selection never resizes the bottom HUD dock or game viewport.
  subRowScroll_ = new QScrollArea(this);
  subRowScroll_->setObjectName(QStringLiteral("hudUnitSubRowScroll"));
  subRowScroll_->setFrameShape(QFrame::NoFrame);
  subRowScroll_->setWidgetResizable(true);
  subRowScroll_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  subRowScroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  subRowScroll_->setStyleSheet(QStringLiteral(
      "QScrollArea { background:transparent; }"
      "QScrollBar:horizontal { height:6px; background:#10151f; border:none; }"
      "QScrollBar::handle:horizontal { background:#45556e; border-radius:3px; min-width:24px; }"
      "QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width:0px; }"));
  subRowScroll_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  subRowScroll_->setMinimumWidth(0);
  subRowScroll_->setFixedHeight(20);

  auto *subRowHost = new QWidget;
  subRowHost->setStyleSheet(QStringLiteral("background:transparent;"));
  auto *subRow = new QHBoxLayout(subRowHost);
  subRow->setContentsMargins(0, 0, 0, 0);
  subRow->setSpacing(6);

  statusContainer_ = new QWidget;
  statusContainer_->setObjectName(QStringLiteral("hudUnitStatuses"));
  statusContainer_->setStyleSheet(QStringLiteral("background:transparent;"));
  statusLayout_ = new QHBoxLayout(statusContainer_);
  statusLayout_->setContentsMargins(0, 0, 0, 0);
  statusLayout_->setSpacing(4);
  subRow->addWidget(statusContainer_, 0, Qt::AlignTop);

  rosterContainer_ = new QWidget;
  rosterContainer_->setObjectName(QStringLiteral("hudSelectionRoster"));
  rosterContainer_->setStyleSheet(QStringLiteral("background:transparent;"));
  rosterLayout_ = new QHBoxLayout(rosterContainer_);
  rosterLayout_->setContentsMargins(0, 0, 0, 0);
  rosterLayout_->setSpacing(4);
  subRow->addWidget(rosterContainer_, 0, Qt::AlignTop);

  subRow->addStretch();
  subRowScroll_->setWidget(subRowHost);
  infoCol->addWidget(subRowScroll_);
  unitRow->addLayout(infoCol, 1);

  root->addLayout(unitRow);

  // Compact control-group chips + idle-creature cycle pill (auto-shown when populated).
  // Retain reserved vertical space when hidden so spawning/moving the first creature
  // never resizes the bottom HUD dock or shifts the game viewport/window.
  controlGroupsBar_ = new QWidget(this);
  controlGroupsBar_->setObjectName(QStringLiteral("hudControlGroupsBar"));
  controlGroupsBar_->setFixedHeight(19);
  controlGroupsBar_->setMinimumWidth(0);
  {
    QSizePolicy sp(QSizePolicy::Ignored, QSizePolicy::Fixed);
    sp.setRetainSizeWhenHidden(true);
    controlGroupsBar_->setSizePolicy(sp);
  }
  auto *groupLayout = new QHBoxLayout(controlGroupsBar_);
  groupLayout->setContentsMargins(0, 0, 0, 0);
  groupLayout->setSpacing(4);
  for (int g = 1; g <= 9; ++g) {
    auto *btn = new QPushButton(QStringLiteral("%1").arg(g), controlGroupsBar_);
    btn->setObjectName(QStringLiteral("hudControlGroup_%1").arg(g));
    btn->setFocusPolicy(Qt::NoFocus);
    btn->setStyleSheet(buttonStyle(false));
    btn->hide();
    connect(btn, &QPushButton::clicked, this, [this, g] {
      const bool focus =
          lastGroupClickTimer_.isValid() && lastClickedGroup_ == g &&
          lastGroupClickTimer_.elapsed() <= 400;
      lastClickedGroup_ = g;
      lastGroupClickTimer_.restart();
      Q_EMIT controlGroupSelected(g, focus);
    });
    groupLayout->addWidget(btn);
    groupButtons_[std::size_t(g - 1)] = btn;
  }
  idleCreaturesButton_ = new QPushButton(QStringLiteral("Idle (0)"), controlGroupsBar_);
  idleCreaturesButton_->setObjectName(QStringLiteral("hudIdleCreaturesButton"));
  idleCreaturesButton_->setFocusPolicy(Qt::NoFocus);
  idleCreaturesButton_->setToolTip(
      QStringLiteral("Cycle idle friendly creatures (F2 / Tab).\nCreatures following, guarding or producing mana are excluded."));
  idleCreaturesButton_->setStyleSheet(buttonStyle(true));
  idleCreaturesButton_->hide();
  connect(idleCreaturesButton_, &QPushButton::clicked, this,
          &SelectionPanel::cycleIdleCreatureRequested);
  groupLayout->addWidget(idleCreaturesButton_);
  groupLayout->addStretch();
  controlGroupsBar_->hide();
  root->addWidget(controlGroupsBar_);
}

bool SelectionPanel::isCommanderVisible() const { return !commanderBar_->isHidden(); }

QPixmap SelectionPanel::renderPortrait(const HudUnitSnapshot &unit) const {
  if (!unit.portrait.isNull()) {
    return QPixmap::fromImage(
        unit.portrait.scaled(42, 42, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation));
  }
  QPixmap pix(42, 42);
  pix.fill(QColor(18, 26, 38));
  QPainter p(&pix);
  p.setRenderHint(QPainter::Antialiasing, true);
  const QColor accent = factionColor(unit.faction);
  p.setPen(QPen(accent, 2));
  p.setBrush(QColor(accent.red(), accent.green(), accent.blue(), 42));
  if (unit.isWizard) {
    p.drawEllipse(QRectF(7, 7, 28, 28));
  } else {
    p.drawRoundedRect(QRectF(6, 6, 30, 30), 6, 6);
  }
  const QString monogram =
      unit.name.isEmpty() ? QStringLiteral("?") : unit.name.left(2).toUpper();
  QFont f = p.font();
  f.setBold(true);
  f.setPointSize(11);
  p.setFont(f);
  p.setPen(QColor("#f7eed6"));
  p.drawText(pix.rect(), Qt::AlignCenter, monogram);
  return pix;
}

void SelectionPanel::applySnapshot(const HudSnapshot &snapshot) {
  const bool playing = snapshot.outcome == BattleOutcome::playing;
  if (auto *scroll = findChild<QScrollArea *>(QStringLiteral("hudCommanderScroll"))) {
    scroll->setVisible(snapshot.commanderEnabled);
    scroll->setEnabled(playing);
  }
  commanderBar_->setVisible(snapshot.commanderEnabled);
  commanderBar_->setEnabled(playing);

  lineButton_->setChecked(snapshot.activeFormation == Formation::line);
  columnButton_->setChecked(snapshot.activeFormation == Formation::column);
  wedgeButton_->setChecked(snapshot.activeFormation == Formation::wedge);
  boxButton_->setChecked(snapshot.activeFormation == Formation::box);

  aggressiveButton_->setChecked(snapshot.activeStance == Stance::aggressive);
  defensiveButton_->setChecked(snapshot.activeStance == Stance::defensive);
  holdButton_->setChecked(snapshot.activeStance == Stance::holdGround);

  const QString guardStyle = buttonStyle(snapshot.activeDirective == CommanderDirective::guard);
  if (guardButton_->styleSheet() != guardStyle)
    guardButton_->setStyleSheet(guardStyle);
  const QString patrolStyle = buttonStyle(snapshot.activeDirective == CommanderDirective::patrol);
  if (patrolButton_->styleSheet() != patrolStyle)
    patrolButton_->setStyleSheet(patrolStyle);

  bool anyGroupOrIdle = false;
  for (int g = 1; g <= 9; ++g) {
    const std::size_t idx = std::size_t(g - 1);
    const unsigned count = snapshot.controlGroupCounts[idx];
    auto *btn = groupButtons_[idx];
    if (count > 0) {
      const unsigned hpPct = snapshot.controlGroupHealthPct[idx];
      const bool hasHp = hpPct > 0u;
      const QString btnText =
          (hasHp && hpPct < 100u)
              ? QStringLiteral("[%1] %2 · %3%").arg(g).arg(count).arg(hpPct)
              : QStringLiteral("[%1] %2").arg(g).arg(count);
      if (btn->text() != btnText)
        btn->setText(btnText);
      const QString summary = snapshot.controlGroupSummaries[idx];
      QString btnTip =
          hasHp ? QStringLiteral("Control Group %1 (%2 %3 • %4% HP)")
                      .arg(g)
                      .arg(count)
                      .arg(count == 1u ? QStringLiteral("unit") : QStringLiteral("units"))
                      .arg(hpPct)
                : QStringLiteral("Control Group %1 (%2 %3)")
                      .arg(g)
                      .arg(count)
                      .arg(count == 1u ? QStringLiteral("unit") : QStringLiteral("units"));
      if (!summary.isEmpty())
        btnTip += QStringLiteral("\n%1").arg(summary);
      btnTip += QStringLiteral("\nClick to select • Double-click to center • Alt+%1").arg(g);
      if (btn->toolTip() != btnTip)
        btn->setToolTip(btnTip);
      const bool active = snapshot.activeControlGroup == g;
      QString gStyle;
      if (hasHp) {
        const QString hpAccent =
            hpPct >= 65u ? QStringLiteral("#38c172")
            : hpPct >= 30u ? QStringLiteral("#f0b840")
                           : QStringLiteral("#ff5a4f");
        if (active) {
          gStyle = QStringLiteral(
                       "QPushButton { background:#2b3d57; color:#fff5d0; "
                       "border:1px solid #ffe086; border-bottom:2px solid %1; "
                       "border-radius:3px; padding:1px 6px; font-size:11px; font-weight:700; }")
                       .arg(hpAccent);
        } else {
          gStyle = QStringLiteral(
                       "QPushButton { background:#1a2433; color:#e6dec8; "
                       "border:1px solid #4a5a72; border-bottom:2px solid %1; "
                       "border-radius:3px; padding:1px 6px; font-size:11px; font-weight:600; }"
                       "QPushButton:hover { background:#243347; border-color:#96a8c2; "
                       "border-bottom:2px solid %1; }"
                       "QPushButton:disabled { background:#151b24; color:#606a78; border:1px solid #2b3240; }")
                       .arg(hpAccent);
        }
      } else {
        gStyle = buttonStyle(active);
      }
      if (btn->styleSheet() != gStyle)
        btn->setStyleSheet(gStyle);
      btn->setEnabled(playing);
      if (btn->isHidden())
        btn->show();
      anyGroupOrIdle = true;
    } else if (!btn->isHidden()) {
      btn->hide();
    }
  }
  if (snapshot.idleCreatureCount > 0) {
    const QString idleText = QStringLiteral("Idle (%1)").arg(snapshot.idleCreatureCount);
    if (idleCreaturesButton_->text() != idleText)
      idleCreaturesButton_->setText(idleText);
    idleCreaturesButton_->setEnabled(playing);
    if (idleCreaturesButton_->isHidden())
      idleCreaturesButton_->show();
    anyGroupOrIdle = true;
  } else if (!idleCreaturesButton_->isHidden()) {
    idleCreaturesButton_->hide();
  }
  if (controlGroupsBar_->isVisible() != anyGroupOrIdle)
    controlGroupsBar_->setVisible(anyGroupOrIdle);

  std::vector<const HudUnitSnapshot *> selectedUnits;
  selectedUnits.reserve(snapshot.selection.size());
  for (const auto &id : snapshot.selection) {
    const auto it = std::find_if(snapshot.units.begin(), snapshot.units.end(),
                                 [&](const HudUnitSnapshot &u) { return u.id == id && u.alive; });
    if (it != snapshot.units.end())
      selectedUnits.push_back(&*it);
  }

  if (selectedUnits.empty()) {
    if (lastPortraitKey_ != QStringLiteral("empty")) {
      portraitLabel_->setPixmap(QPixmap());
      portraitLabel_->setText(QStringLiteral("—"));
      const QString singleStyle = portraitStyle(false);
      if (portraitLabel_->styleSheet() != singleStyle)
        portraitLabel_->setStyleSheet(singleStyle);
      lastPortraitKey_ = QStringLiteral("empty");
    }
    selectionSummaryLabel_->setText(QString());
    if (!unitHpBar_->isHidden())
      unitHpBar_->hide();
    if (!veterancyLabel_->isHidden())
      veterancyLabel_->hide();
    if (!veterancyBar_->isHidden())
      veterancyBar_->hide();
    syncHeaderLayout();
    rebuildStatuses({});
    rebuildRoster({});
    return;
  }

  if (selectedUnits.size() == 1) {
    const HudUnitSnapshot &unit = *selectedUnits.front();
    const QString portraitKey =
        QStringLiteral("unit:%1:%2:%3:%4:%5")
            .arg(unit.portrait.isNull() ? qint64(0) : unit.portrait.cacheKey())
            .arg(unit.type)
            .arg(int(unit.faction))
            .arg(int(unit.isWizard))
            .arg(unit.name);
    if (lastPortraitKey_ != portraitKey) {
      if (cachedPortraitCacheKey_ != portraitKey) {
        cachedPortraitPixmap_ = renderPortrait(unit);
        cachedPortraitCacheKey_ = portraitKey;
      }
      portraitLabel_->setText(QString());
      portraitLabel_->setPixmap(cachedPortraitPixmap_);
      const QString singleStyle = portraitStyle(false);
      if (portraitLabel_->styleSheet() != singleStyle)
        portraitLabel_->setStyleSheet(singleStyle);
      lastPortraitKey_ = portraitKey;
    }

    const QString unitHeading =
        unit.title.isEmpty()
            ? QStringLiteral("%1 %2").arg(factionPrefix(unit.faction), unit.name)
            : unit.title;
    QString label =
        QStringLiteral("%1   %2 / %3 HP")
            .arg(unitHeading)
            .arg(unit.health)
            .arg(unit.maxHealth);
    for (const auto &st : unit.statuses) {
      if (st.remainingTicks > 0)
        label += QStringLiteral("   %1 · %2t").arg(st.name).arg(st.remainingTicks);
      else
        label += QStringLiteral("   %1").arg(st.name);
    }
    if (unit.veterancy) {
      label += QStringLiteral("   %1  ·  %2 XP")
                   .arg(unit.veterancy->rankName)
                   .arg(unit.veterancy->xp);
      if (unit.veterancy->nextThreshold > unit.veterancy->xp) {
        static constexpr const char *kNextRanks[] = {"Recruit", "Blooded", "Veteran", "Elite"};
        const QString nextName =
            unit.veterancy->rank + 1 < 4
                ? QString::fromLatin1(kNextRanks[unit.veterancy->rank + 1])
                : QStringLiteral("Max");
        label += QStringLiteral("  ·  %1 to %2")
                     .arg(unit.veterancy->nextThreshold - unit.veterancy->xp)
                     .arg(nextName);
      }
    }
    if (unit.orders) {
      if (unit.orders->guardTarget)
        label += QStringLiteral("   Guard");
      if (unit.orders->patrolling)
        label += QStringLiteral("   Patrol");
      if (!unit.orders->activeText.isEmpty())
        label += QStringLiteral("   ") + unit.orders->activeText;
      for (const auto &q : unit.orders->queuedTexts)
        label += QStringLiteral(" → ") + q;
    }
    selectionSummaryLabel_->setText(label);

    const QColor accent = factionColor(unit.faction);
    unitHpBar_->setRange(0, int(std::max(1u, unit.maxHealth)));
    unitHpBar_->setValue(int(std::min(unit.health, unit.maxHealth)));
    const QString unitHpStyle =
        QStringLiteral("QProgressBar { background:#0f141d; border:1px solid #3c4657; border-radius:2px; }"
                       "QProgressBar::chunk { background:%1; }")
            .arg(accent.name());
    if (unitHpBar_->styleSheet() != unitHpStyle)
      unitHpBar_->setStyleSheet(unitHpStyle);
    if (unitHpBar_->isHidden())
      unitHpBar_->show();

    if (unit.veterancy) {
      QString pips;
      for (unsigned i = 0; i < unit.veterancy->rank; ++i)
        pips += QStringLiteral("◆");
      veterancyLabel_->setText(
          pips.isEmpty() ? unit.veterancy->rankName
                         : QStringLiteral("%1 %2").arg(pips, unit.veterancy->rankName));
      veterancyLabel_->show();
      if (unit.veterancy->nextThreshold > 0) {
        veterancyBar_->setRange(0, int(unit.veterancy->nextThreshold));
        veterancyBar_->setValue(int(std::min(unit.veterancy->xp, unit.veterancy->nextThreshold)));
        veterancyBar_->show();
      } else {
        veterancyBar_->setRange(0, 1);
        veterancyBar_->setValue(1);
        veterancyBar_->show();
      }
    } else {
      veterancyLabel_->hide();
      veterancyBar_->hide();
    }

    syncHeaderLayout();
    rebuildStatuses(unit.statuses);
    rebuildRoster({});
    return;
  }

  // Multi-selection view
  const QString multiKey = QStringLiteral("multi:%1").arg(selectedUnits.size());
  if (lastPortraitKey_ != multiKey) {
    portraitLabel_->setPixmap(QPixmap());
    portraitLabel_->setText(QStringLiteral("%1×").arg(selectedUnits.size()));
    const QString multiStyle = portraitStyle(true);
    if (portraitLabel_->styleSheet() != multiStyle)
      portraitLabel_->setStyleSheet(multiStyle);
    lastPortraitKey_ = multiKey;
  }

  QString label = QStringLiteral("%1 selected").arg(selectedUnits.size());
  for (const auto *u : selectedUnits) {
    label += QStringLiteral("   %1").arg(u->name);
    if (u->orders) {
      const QString compact = orderSummaryCompact(*u->orders);
      if (!compact.isEmpty())
        label += QStringLiteral(" ") + compact;
    }
  }
  selectionSummaryLabel_->setText(label);
  unitHpBar_->hide();
  veterancyLabel_->hide();
  veterancyBar_->hide();
  syncHeaderLayout();
  rebuildStatuses({});
  rebuildRoster(selectedUnits);
}

void SelectionPanel::syncHeaderLayout() {
  if (!headerScroll_ || !headerHost_ || !headerHost_->layout())
    return;
  const QSize vpSize = headerScroll_->viewport()->size();
  const int targetW = std::max(vpSize.width(), headerHost_->minimumSizeHint().width());
  const int targetH = vpSize.height() > 0 ? vpSize.height() : headerScroll_->height();
  if (headerHost_->width() != targetW || headerHost_->height() != targetH)
    headerHost_->resize(targetW, targetH);
  headerHost_->layout()->activate();
}

void SelectionPanel::rebuildStatuses(const std::vector<HudStatusEffect> &statuses) {
  std::vector<QString> keys;
  keys.reserve(statuses.size());
  for (const auto &s : statuses) {
    keys.push_back(QStringLiteral("%1|%2|%3|%4")
                       .arg(s.id, s.name)
                       .arg(s.remainingTicks)
                       .arg(s.badgeColor.name()));
  }
  if (keys == lastStatusKeys_)
    return;
  lastStatusKeys_ = std::move(keys);

  while (statusLayout_->count() > 0) {
    auto *item = statusLayout_->takeAt(0);
    if (auto *w = item->widget()) {
      w->hide();
      w->deleteLater();
    }
    delete item;
  }
  statusContainer_->setVisible(!statuses.empty());
  for (const auto &s : statuses) {
    const QColor c = s.badgeColor.isValid() ? s.badgeColor
                                            : (s.beneficial ? QColor("#4ad991") : QColor("#ff5a4f"));
    auto *pill = new QLabel(
        s.remainingTicks > 0 ? QStringLiteral("%1 · %2t").arg(s.name).arg(s.remainingTicks)
                             : s.name);
    pill->setObjectName(QStringLiteral("status_%1").arg(s.id));
    pill->setStyleSheet(
        QStringLiteral("background:#1e1620; color:%1; border:1px solid %1; "
                       "border-radius:3px; padding:1px 6px; font-size:11px; font-weight:600;")
            .arg(c.name()));
    statusLayout_->addWidget(pill);
  }
}

void SelectionPanel::rebuildRoster(const std::vector<const HudUnitSnapshot *> &selectedUnits) {
  std::vector<QString> keys;
  keys.reserve(selectedUnits.size());
  for (const auto *u : selectedUnits) {
    const QString ord = u->orders ? orderSummaryCompact(*u->orders) : QString();
    keys.push_back(QStringLiteral("%1:%2:%3|%4/%5|%6")
                       .arg(u->id.slot)
                       .arg(u->id.generation)
                       .arg(u->name)
                       .arg(u->health)
                       .arg(u->maxHealth)
                       .arg(ord));
  }
  if (keys == lastRosterKeys_)
    return;
  lastRosterKeys_ = std::move(keys);

  while (rosterLayout_->count() > 0) {
    auto *item = rosterLayout_->takeAt(0);
    if (auto *w = item->widget()) {
      w->hide();
      w->deleteLater();
    }
    delete item;
  }

  rosterContainer_->setVisible(!selectedUnits.empty());
  for (const auto *u : selectedUnits) {
    const int hpPct = int(100 * u->health / std::max(1u, u->maxHealth));
    QString text = QStringLiteral("%1 %2%").arg(u->name).arg(hpPct);
    if (u->veterancy && u->veterancy->rank > 0)
      text += QStringLiteral(" ★%1").arg(u->veterancy->rank);
    auto *chip = new QPushButton(text);
    chip->setObjectName(QStringLiteral("rosterUnit_%1").arg(u->id.slot));
    chip->setFocusPolicy(Qt::NoFocus);
    chip->setStyleSheet(QStringLiteral(
        "QPushButton { background:#182436; color:#e9f4ff; border:1px solid #4fcaff; "
        "border-radius:3px; padding:1px 6px; font-size:11px; }"
        "QPushButton:hover { background:#233852; border:1px solid #ffe086; }"));
    const UnitId uid = u->id;
    connect(chip, &QPushButton::clicked, this, [this, uid] {
      const bool toggle = QApplication::keyboardModifiers().testFlag(Qt::ShiftModifier);
      Q_EMIT rosterUnitClicked(uid, toggle);
    });
    rosterLayout_->addWidget(chip);
  }
}

} // namespace mnm::hud
