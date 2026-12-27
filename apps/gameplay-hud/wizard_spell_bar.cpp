#include "wizard_spell_bar.hpp"
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QProgressBar>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QStackedWidget>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

namespace mnm::hud {
namespace {

QString alignmentColorHex(SpellAlignment alignment) {
  switch (alignment) {
  case SpellAlignment::law:
    return QStringLiteral("#7cc6ff");
  case SpellAlignment::chaos:
    return QStringLiteral("#f26d7d");
  case SpellAlignment::neutral:
  default:
    return QStringLiteral("#f0c96b");
  }
}

QString alignmentTag(SpellAlignment alignment) {
  switch (alignment) {
  case SpellAlignment::law:
    return QStringLiteral("Law");
  case SpellAlignment::chaos:
    return QStringLiteral("Chaos");
  case SpellAlignment::neutral:
  default:
    return QStringLiteral("Neutral");
  }
}

QString spellButtonStyle(SpellAlignment alignment, bool aiming, bool castable,
                         bool tutorialTarget = false, bool tutorialDimmed = false,
                         bool isItem = false, bool compact = false) {
  const QString accent = isItem ? QStringLiteral("#d89b44") : alignmentColorHex(alignment);
  const QString pad = compact ? QStringLiteral("padding:1px 3px; font-size:10px;")
                              : QStringLiteral("padding:2px 4px; font-size:11px;");
  if (tutorialTarget) {
    return QStringLiteral(
               "QPushButton { background:#352c14; color:#fff8dc; border:2px solid #ffd859; "
               "border-radius:4px; %1 font-weight:700; }"
               "QPushButton:hover { background:#473b1a; border:2px solid #fff099; }")
        .arg(pad);
  }
  if (tutorialDimmed) {
    return QStringLiteral(
               "QPushButton { background:#12161e; color:#555d6b; border:1px solid #262c38; "
               "border-radius:4px; %1 }")
        .arg(pad);
  }
  if (aiming) {
    return QStringLiteral(
               "QPushButton { background:#2a3a52; color:#fff6d6; border:2px solid #ffe086; "
               "border-radius:4px; %1 font-weight:700; }")
        .arg(pad);
  }
  if (!castable) {
    return isItem
               ? QStringLiteral(
                     "QPushButton { background:#1e1914; color:#8d7f6c; border:1px solid #4a3c2a; "
                     "border-radius:4px; %1 }")
                     .arg(pad)
               : QStringLiteral(
                     "QPushButton { background:#181e28; color:#6d7686; border:1px solid #303949; "
                     "border-radius:4px; %1 }")
                     .arg(pad);
  }
  if (isItem) {
    return QStringLiteral(
               "QPushButton { background:#2b2114; color:#f7ebd0; border:1px solid #d89b44; "
               "border-radius:4px; %1 font-weight:600; }"
               "QPushButton:hover { background:#3d2f1a; border:1px solid #ffe086; }")
        .arg(pad);
  }
  return QStringLiteral(
             "QPushButton { background:#1b2636; color:#efe6cf; border:1px solid %1; "
             "border-radius:4px; %2 font-weight:600; }"
             "QPushButton:hover { background:#25354c; border:1px solid #ffe086; }")
      .arg(accent, pad);
}

} // namespace

ManaPreviewBar::ManaPreviewBar(QWidget *parent) : QProgressBar(parent) {
  setTextVisible(false);
  setAttribute(Qt::WA_OpaquePaintEvent, true);
}

void ManaPreviewBar::setManaPreview(unsigned mana, unsigned maxMana, unsigned cost) {
  const unsigned denom = std::max(1u, maxMana);
  const bool changed = mana_ != mana || maxMana_ != denom || previewCost_ != cost;
  if (!changed)
    return;
  mana_ = mana;
  maxMana_ = denom;
  previewCost_ = cost;
  setRange(0, int(denom));
  setValue(int(std::min(mana, denom)));
  update();
}

void ManaPreviewBar::paintEvent(QPaintEvent *event) {
  Q_UNUSED(event);
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, false);
  const QRect outer = rect().adjusted(0, 0, -1, -1);
  p.fillRect(rect(), QColor(0x10, 0x15, 0x1f));
  p.setPen(previewCost_ > 0u
               ? (mana_ >= previewCost_ ? QColor(0xc9, 0xa2, 0x3b) : QColor(0xb8, 0x4b, 0x42))
               : QColor(0x35, 0x4c, 0x6b));
  p.drawRect(outer);

  const QRect inner = rect().adjusted(1, 1, -1, -1);
  if (inner.width() <= 0 || inner.height() <= 0)
    return;
  const unsigned denom = std::max(1u, maxMana_);
  const unsigned clampedMana = std::min(mana_, denom);
  const int filledW =
      clampedMana == 0u
          ? 0
          : std::clamp(int((std::uint64_t(clampedMana) * std::uint64_t(inner.width())) / denom),
                       1, inner.width());
  if (filledW <= 0)
    return;

  if (previewCost_ == 0u) {
    p.fillRect(inner.left(), inner.top(), filledW, inner.height(), QColor(0x49, 0xa8, 0xff));
    return;
  }

  int brightW = 0;
  if (clampedMana < previewCost_) {
    brightW = 0;
  } else if (clampedMana == previewCost_ && clampedMana > 0u) {
    brightW = std::min(2, filledW);
  } else {
    brightW = int((std::uint64_t(clampedMana - previewCost_) * std::uint64_t(inner.width())) / denom);
    brightW = std::clamp(brightW, 1, std::max(1, filledW - 1));
  }

  if (brightW > 0) {
    p.fillRect(inner.left(), inner.top(), brightW, inner.height(), QColor(0xf5, 0xd1, 0x42));
  }
  const int costW = filledW - brightW;
  if (costW > 0) {
    const QColor costColor =
        clampedMana >= previewCost_ ? QColor(0x9e, 0x7b, 0x24) : QColor(0xb5, 0x48, 0x3a);
    p.fillRect(inner.left() + brightW, inner.top(), costW, inner.height(), costColor);
  }
}

ManaOrbWidget::ManaOrbWidget(QWidget *parent) : QWidget(parent) {
  setObjectName(QStringLiteral("hudWizardManaOrb"));
  setAccessibleName(QStringLiteral("Wizard mana ring"));
  setAttribute(Qt::WA_OpaquePaintEvent, true);
  setFocusPolicy(Qt::NoFocus);
  setCursor(Qt::PointingHandCursor);
  setFixedSize(96, 96);
  setToolTip(QStringLiteral("Wizard mana ring • Click to focus your wizard"));
}

void ManaOrbWidget::applySnapshot(const HudWizardSnapshot &wizard,
                                  std::optional<unsigned> aimingSpellId) {
  unsigned cost = 0u;
  QString armedName;
  if (aimingSpellId) {
    for (const auto &sp : wizard.spells) {
      if (sp.spellId == *aimingSpellId) {
        cost = sp.isItem ? 0u : sp.manaCost;
        armedName = sp.name;
        break;
      }
    }
  }
  const unsigned maxM = std::max(1u, wizard.maxMana);
  const bool changed = mana_ != wizard.mana || maxMana_ != maxM || previewCost_ != cost ||
                       armedSpellName_ != armedName ||
                       portrait_.cacheKey() != wizard.portrait.cacheKey() ||
                       manaOrb_.cacheKey() != wizard.manaOrb.cacheKey();
  mana_ = wizard.mana;
  maxMana_ = maxM;
  previewCost_ = cost;
  armedSpellName_ = armedName;
  portrait_ = wizard.portrait;
  manaOrb_ = wizard.manaOrb;

  QString tip = QStringLiteral("Mana: %1 / %2").arg(mana_).arg(maxMana_);
  if (previewCost_ > 0u) {
    const QString sname =
        armedSpellName_.isEmpty() ? QStringLiteral("Armed spell") : armedSpellName_;
    if (mana_ >= previewCost_) {
      const unsigned rem = mana_ - previewCost_;
      const unsigned casts = mana_ / previewCost_;
      tip += QStringLiteral("\n%1 • Cost: %2 mana\nRemaining after cast: %3 (%4 %5)")
                 .arg(sname)
                 .arg(previewCost_)
                 .arg(rem)
                 .arg(casts)
                 .arg(casts == 1u ? QStringLiteral("cast") : QStringLiteral("casts"));
    } else {
      tip += QStringLiteral("\n%1 • Cost: %2 mana (need %3 more)")
                 .arg(sname)
                 .arg(previewCost_)
                 .arg(previewCost_ - mana_);
    }
  }
  tip += QStringLiteral("\nClick to focus your wizard");
  if (toolTip() != tip)
    setToolTip(tip);
  if (changed)
    update();
}

void ManaOrbWidget::mousePressEvent(QMouseEvent *event) {
  if (event && event->button() == Qt::LeftButton) {
    Q_EMIT focusWizardRequested();
    event->accept();
    return;
  }
  QWidget::mousePressEvent(event);
}

void ManaOrbWidget::paintEvent(QPaintEvent *event) {
  Q_UNUSED(event);
  QPainter p(this);
  p.fillRect(rect(), QColor(0x11, 0x17, 0x23));
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setRenderHint(QPainter::SmoothPixmapTransform, true);

  const QRectF bounds(2.0, 2.0, double(width() - 4), double(height() - 4));
  const QPointF center = bounds.center();
  const double outerR = bounds.width() * 0.5;
  const double innerR = outerR * 0.63;

  // Dark circular backdrop inside the ring.
  p.setPen(Qt::NoPen);
  p.setBrush(QColor(0x0c, 0x10, 0x18));
  p.drawEllipse(center, outerR, outerR);

  // Circular wizard portrait in the center hole (just like original Chaos.exe).
  if (!portrait_.isNull()) {
    p.save();
    QPainterPath clip;
    clip.addEllipse(center, innerR, innerR);
    p.setClipPath(clip);
    const QRectF portRect(center.x() - innerR, center.y() - innerR, innerR * 2.0, innerR * 2.0);
    p.drawImage(portRect, portrait_);
    p.restore();
  }

  // Authentic 128-slice Sprites/ManaYellow + ManaDullYellow + manablack ring when loaded;
  // otherwise draw a crisp 3-band radial ring using the exact Chaos.exe 0x4c5ab0 math.
  if (!manaOrb_.isNull()) {
    p.drawImage(bounds, manaOrb_);
  } else {
    constexpr int kSlices = 128;
    const unsigned denom = std::max(1u, maxMana_);
    const unsigned clampedMana = std::min(mana_, denom);
    const int filled = clampedMana == 0u
                           ? 0
                           : std::min<int>(kSlices, int((std::uint64_t(clampedMana) * kSlices) / denom));
    int brightEnd = filled;
    if (previewCost_ > 0u) {
      if (clampedMana < previewCost_) {
        brightEnd = 0;
      } else if (clampedMana == previewCost_ && clampedMana > 0u) {
        brightEnd = std::min(1, filled);
      } else {
        brightEnd = std::min<int>(
            filled, int((std::uint64_t(clampedMana - previewCost_) * kSlices) / denom));
        if (brightEnd == filled && filled > 1)
          brightEnd = filled - 1;
      }
    }

    const double ringW = outerR - innerR;
    const double midR = innerR + ringW * 0.5;
    const QRectF arcRect(center.x() - midR, center.y() - midR, midR * 2.0, midR * 2.0);

    // Base black ring (empty mana).
    p.setPen(QPen(QColor(0x16, 0x1a, 0x22), ringW, Qt::SolidLine, Qt::FlatCap));
    p.drawEllipse(arcRect);

    // Dull yellow (or coral-red when unaffordable) for cost segment [brightEnd, filled).
    if (filled > brightEnd) {
      const double startDeg = 90.0 - (360.0 * double(brightEnd) / double(kSlices));
      const double spanDeg = -360.0 * double(filled - brightEnd) / double(kSlices);
      const QColor dull =
          clampedMana >= previewCost_ ? QColor(0x9e, 0x7b, 0x24) : QColor(0xb5, 0x48, 0x3a);
      p.setPen(QPen(dull, ringW - 1.5, Qt::SolidLine, Qt::FlatCap));
      p.drawArc(arcRect, int(std::lround(startDeg * 16.0)), int(std::lround(spanDeg * 16.0)));
    }

    // Bright golden yellow for mana remaining after cast [0, brightEnd).
    if (brightEnd > 0) {
      const double spanDeg = -360.0 * double(brightEnd) / double(kSlices);
      p.setPen(QPen(QColor(0xf5, 0xd1, 0x42), ringW - 1.5, Qt::SolidLine, Qt::FlatCap));
      p.drawArc(arcRect, 90 * 16, int(std::lround(spanDeg * 16.0)));
    }

    // Subtle metallic rim accents.
    p.setPen(QPen(QColor(0x59, 0x48, 0x2a), 1.2));
    p.setBrush(Qt::NoBrush);
    p.drawEllipse(center, outerR - 0.5, outerR - 0.5);
    p.drawEllipse(center, innerR, innerR);
  }

  // Compact numeric overlay badges so remaining mana after cast is legible at a glance.
  QFont f = font();
  f.setPixelSize(10);
  f.setBold(true);
  p.setFont(f);

  auto drawPill = [&](const QRectF &r, const QString &text, const QColor &fg, const QColor &border) {
    p.setPen(QPen(border, 1.0));
    p.setBrush(QColor(12, 16, 24, 215));
    p.drawRoundedRect(r, 4.0, 4.0);
    p.setPen(fg);
    p.drawText(r, Qt::AlignCenter, text);
  };

  if (previewCost_ > 0u) {
    const bool affordable = mana_ >= previewCost_;
    const QString topText = affordable ? QStringLiteral("-%1").arg(previewCost_)
                                       : QStringLiteral("%1/%2").arg(mana_).arg(previewCost_);
    const QString bottomText =
        affordable ? QStringLiteral("%1 left").arg(mana_ - previewCost_)
                   : QStringLiteral("NO MANA");
    const QColor border = affordable ? QColor(0xc9, 0xa2, 0x3b) : QColor(0xc9, 0x51, 0x47);
    const QColor topFg = affordable ? QColor(0xf0, 0xb8, 0x40) : QColor(0xff, 0x96, 0x8a);
    const QColor bottomFg = affordable ? QColor(0xff, 0xe8, 0x8a) : QColor(0xff, 0x80, 0x75);
    drawPill(QRectF(center.x() - 22.0, 4.0, 44.0, 15.0), topText, topFg, border);
    drawPill(QRectF(center.x() - 32.0, double(height()) - 20.0, 64.0, 16.0), bottomText, bottomFg,
             border);
  } else {
    const QString bottomText = QStringLiteral("%1/%2").arg(mana_).arg(maxMana_);
    drawPill(QRectF(center.x() - 30.0, double(height()) - 20.0, 60.0, 16.0), bottomText,
             QColor(0xff, 0xe0, 0x86), QColor(0x59, 0x48, 0x2a));
  }
}

WizardSpellBar::WizardSpellBar(QWidget *parent) : QWidget(parent) {
  setObjectName(QStringLiteral("hudWizardSpellBar"));
  setAccessibleName(QStringLiteral("Wizard and spell bar"));

  auto *root = new QVBoxLayout(this);
  root->setContentsMargins(3, 1, 3, 1);
  root->setSpacing(1);

  // Top row: Local wizard identity, HP, Mana, Control Limit, and Alignment inside a
  // zero-min-width scroll strip so narrow (640x480 / 800x600) windows never widen.
  auto *vitalsScroll = new QScrollArea;
  vitalsScroll->setObjectName(QStringLiteral("hudVitalsScroll"));
  vitalsScroll->setFrameShape(QFrame::NoFrame);
  vitalsScroll->setWidgetResizable(true);
  vitalsScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  vitalsScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  vitalsScroll->setStyleSheet(QStringLiteral("QScrollArea { background:transparent; }"));
  vitalsScroll->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  vitalsScroll->setMinimumWidth(0);
  vitalsScroll->setFixedHeight(19);

  auto *vitalsHost = new QWidget;
  vitalsHost->setStyleSheet(QStringLiteral("background:transparent;"));
  auto *vitals = new QHBoxLayout(vitalsHost);
  vitals->setContentsMargins(0, 0, 0, 0);
  vitals->setSpacing(4);

  wizardFocusButton_ = new QPushButton(QStringLiteral("Wizard"));
  wizardFocusButton_->setObjectName(QStringLiteral("hudFocusWizard"));
  wizardFocusButton_->setFocusPolicy(Qt::NoFocus);
  wizardFocusButton_->setToolTip(QStringLiteral("Select and focus your wizard"));
  wizardFocusButton_->setStyleSheet(QStringLiteral(
      "QPushButton { background:#1c2c40; color:#89dcff; border:1px solid #4fcaff; "
      "border-radius:3px; padding:1px 5px; font-size:11px; font-weight:700; }"
      "QPushButton:hover { background:#27405c; }"));
  connect(wizardFocusButton_, &QPushButton::clicked, this,
          [this] { Q_EMIT focusWizardRequested(); });
  vitals->addWidget(wizardFocusButton_);

  healthBar_ = new QProgressBar;
  healthBar_->setObjectName(QStringLiteral("hudWizardHpBar"));
  healthBar_->setTextVisible(false);
  healthBar_->setFixedSize(32, 10);
  healthBar_->setStyleSheet(QStringLiteral(
      "QProgressBar { background:#10151f; border:1px solid #4d3c28; border-radius:2px; }"
      "QProgressBar::chunk { background:#38c172; }"));
  vitals->addWidget(healthBar_);

  healthValue_ = new QLabel(QStringLiteral("0/0 HP"));
  healthValue_->setObjectName(QStringLiteral("hudWizardHp"));
  healthValue_->setStyleSheet(QStringLiteral("color:#d9f5e3; font-size:11px; font-weight:600;"));
  vitals->addWidget(healthValue_);

  manaBar_ = new ManaPreviewBar;
  manaBar_->setObjectName(QStringLiteral("hudWizardManaBar"));
  manaBar_->setFixedSize(42, 12);
  vitals->addWidget(manaBar_);

  manaValue_ = new QLabel(QStringLiteral("0/0"));
  manaValue_->setObjectName(QStringLiteral("hudWizardMana"));
  manaValue_->setStyleSheet(QStringLiteral("color:#9ad4ff; font-size:11px; font-weight:600;"));
  vitals->addWidget(manaValue_);

  controlLimitLabel_ = new QLabel;
  controlLimitLabel_->setObjectName(QStringLiteral("hudControlLimit"));
  controlLimitLabel_->setStyleSheet(QStringLiteral(
      "background:#18212f; color:#e9d8a6; border:1px solid #594b32; border-radius:3px; "
      "padding:1px 4px; font-size:11px; font-weight:600;"));
  vitals->addWidget(controlLimitLabel_);

  alignmentLabel_ = new QLabel;
  alignmentLabel_->setObjectName(QStringLiteral("hudAlignmentBalance"));
  alignmentLabel_->hide();
  vitals->addWidget(alignmentLabel_);
  vitals->addStretch(1);

  vitalsScroll->setWidget(vitalsHost);
  root->addWidget(vitalsScroll);

  // Second row: Rival wizard HP chips on the left and equipped talismans on the right.
  // Keeping rivals & talismans on their own width-budgeted row guarantees multi-wizard
  // skirmishes (e.g. 4-wizard Quick Battle at 1024x740 or 800x600) never clip talisman chips.
  rivalsTalismansRow_ = new QWidget;
  rivalsTalismansRow_->setObjectName(QStringLiteral("hudRivalsTalismansRow"));
  rivalsTalismansRow_->setStyleSheet(QStringLiteral("background:transparent;"));
  rivalsTalismansRow_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  rivalsTalismansRow_->setMinimumWidth(0);
  rivalsTalismansRow_->setFixedHeight(19);
  auto *rivalsTalismansLayout = new QHBoxLayout(rivalsTalismansRow_);
  rivalsTalismansLayout->setContentsMargins(0, 0, 0, 0);
  rivalsTalismansLayout->setSpacing(4);

  enemyHealthLabel_ = new QLabel;
  enemyHealthLabel_->setObjectName(QStringLiteral("hudEnemyWizardHp"));
  enemyHealthLabel_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
  enemyHealthLabel_->setMinimumWidth(0);
  enemyHealthLabel_->setStyleSheet(QStringLiteral(
      "background:#2a171c; color:#ff968a; border:1px solid #6b3038; border-radius:3px; "
      "padding:1px 4px; font-size:11px; font-weight:600;"));
  rivalsTalismansLayout->addWidget(enemyHealthLabel_);
  rivalsTalismansLayout->addStretch(1);

  talismanContainer_ = new QWidget;
  talismanContainer_->setObjectName(QStringLiteral("hudTalismans"));
  talismanContainer_->setStyleSheet(QStringLiteral("background:transparent;"));
  talismanContainer_->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
  talismanLayout_ = new QHBoxLayout(talismanContainer_);
  talismanLayout_->setContentsMargins(0, 0, 0, 0);
  talismanLayout_->setSpacing(3);
  rivalsTalismansLayout->addWidget(talismanContainer_);
  root->addWidget(rivalsTalismansRow_);

  // Shared fixed-height status strip: shows Place of Power / mana-regen readout normally,
  // or switches to the interruptible cast windup bar while channeling (zero layout jitter
  // and keeps compact 640x480 viewport area ratio cleanly above 45%).
  statusStack_ = new QStackedWidget;
  statusStack_->setObjectName(QStringLiteral("hudStatusStack"));
  statusStack_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  statusStack_->setMinimumWidth(0);
  statusStack_->setFixedHeight(18);

  statusEmptyPage_ = new QWidget;
  statusEmptyPage_->setStyleSheet(QStringLiteral("background:transparent;"));
  statusStack_->addWidget(statusEmptyPage_);

  manaSourceLabel_ = new QLabel;
  manaSourceLabel_->setObjectName(QStringLiteral("manaSource"));
  manaSourceLabel_->setAlignment(Qt::AlignCenter);
  manaSourceLabel_->setFixedHeight(18);
  manaSourceLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  statusStack_->addWidget(manaSourceLabel_);

  windupContainer_ = new QWidget;
  windupContainer_->setObjectName(QStringLiteral("hudCastWindup"));
  windupContainer_->setFixedHeight(18);
  auto *windupLayout = new QHBoxLayout(windupContainer_);
  windupLayout->setContentsMargins(0, 0, 0, 0);
  windupLayout->setSpacing(6);
  windupLabel_ = new QLabel;
  windupLabel_->setObjectName(QStringLiteral("hudCastWindupLabel"));
  windupLabel_->setStyleSheet(QStringLiteral("color:#ffe086; font-weight:700; font-size:11px;"));
  windupLayout->addWidget(windupLabel_);
  windupBar_ = new QProgressBar;
  windupBar_->setObjectName(QStringLiteral("hudCastWindupBar"));
  windupBar_->setTextVisible(false);
  windupBar_->setFixedHeight(8);
  windupBar_->setStyleSheet(QStringLiteral(
      "QProgressBar { background:#10151f; border:1px solid #8a6c2f; border-radius:2px; }"
      "QProgressBar::chunk { background:#f5c542; }"));
  windupLayout->addWidget(windupBar_, 1);
  statusStack_->addWidget(windupContainer_);
  statusStack_->setCurrentWidget(statusEmptyPage_);
  root->addWidget(statusStack_);

  // Spell bar row inside a compact horizontal scroll area for full S5+S6 spellbooks.
  spellScroll_ = new QScrollArea;
  spellScroll_->setObjectName(QStringLiteral("hudSpellScroll"));
  spellScroll_->setFrameShape(QFrame::NoFrame);
  spellScroll_->setWidgetResizable(true);
  spellScroll_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  spellScroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  spellScroll_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  spellScroll_->setMinimumWidth(0);
  spellScroll_->setStyleSheet(QStringLiteral(
      "QScrollArea { background:transparent; }"
      "QScrollBar:horizontal { height:5px; background:#10151f; border:none; }"
      "QScrollBar::handle:horizontal { background:#45556e; border-radius:2px; min-width:24px; }"
      "QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width:0px; }"));
  spellContainer_ = new QWidget;
  spellContainer_->setObjectName(QStringLiteral("hudSpellRow"));
  spellContainer_->setStyleSheet(QStringLiteral("background:transparent;"));
  spellLayout_ = new QHBoxLayout(spellContainer_);
  spellLayout_->setContentsMargins(0, 0, 0, 0);
  spellLayout_->setSpacing(3);
  spellLayout_->addStretch();
  spellScroll_->setWidget(spellContainer_);
  spellScroll_->setFixedHeight(26);
  root->addWidget(spellScroll_);
}

void WizardSpellBar::resizeEvent(QResizeEvent *event) {
  QWidget::resizeEvent(event);
  updateManaSourceElision();
  const bool wantCompact = width() > 0 && width() < 460;
  if (wantCompact != compactSpells_) {
    compactSpells_ = wantCompact;
    if (!lastSpells_.empty())
      syncSpells(lastSpells_, playing_, lastAimingSpellId_);
  }
  const bool wantCompactVitals = width() > 0 && width() < 620;
  if (wantCompactVitals != compactVitals_) {
    compactVitals_ = wantCompactVitals;
    if (healthBar_)
      healthBar_->setFixedSize(compactVitals_ ? 24 : 32, 10);
    if (manaBar_)
      manaBar_->setFixedSize(compactVitals_ ? 30 : 42, 12);
  }
  updateRivalsAndTalismansLayout();
}

QSize WizardSpellBar::sizeHint() const {
  const QSize base = QWidget::sizeHint();
  return QSize(std::max(base.width(), 640), base.height());
}

void WizardSpellBar::updateManaSourceElision() {
  if (!manaSourceLabel_ || manaSourceFullText_.isEmpty())
    return;
  const int avail = manaSourceLabel_->width() - 16;
  QString chosen = manaSourceFullText_;
  if (avail > 40) {
    const QFontMetrics fm(manaSourceLabel_->font());
    if (fm.horizontalAdvance(chosen) > avail) {
      chosen = manaSourceCompactText_;
      if (fm.horizontalAdvance(chosen) > avail)
        chosen = fm.elidedText(chosen, Qt::ElideRight, avail);
    }
  }
  if (manaSourceLabel_->text() != chosen)
    manaSourceLabel_->setText(chosen);
}

void WizardSpellBar::applySnapshot(const HudWizardSnapshot &wizard,
                                   const std::vector<HudPlaceOfPower> &placesOfPower,
                                   BattleOutcome outcome,
                                   std::optional<unsigned> aimingSpellId) {
  playing_ = outcome == BattleOutcome::playing;
  lastWizardMana_ = wizard.mana;

  const QString wizName = wizard.name.isEmpty() ? QStringLiteral("Wizard") : wizard.name;
  wizardFocusButton_->setText(wizName);
  wizardFocusButton_->setToolTip(
      QStringLiteral("%1 • Click to select and focus your wizard").arg(wizName));

  const int maxHp = std::max(1u, wizard.maxHealth);
  healthBar_->setRange(0, maxHp);
  healthBar_->setValue(int(std::min(wizard.health, wizard.maxHealth)));
  if (wizard.remainingLives && wizard.maxLives && *wizard.maxLives > 1u) {
    healthValue_->setText(QStringLiteral("%1/%2 HP (×%3)")
                              .arg(wizard.health)
                              .arg(wizard.maxHealth)
                              .arg(*wizard.remainingLives));
    healthValue_->setToolTip(QStringLiteral("Wizard HP: %1 / %2 • Remaining lives: %3 / %4")
                                 .arg(wizard.health)
                                 .arg(wizard.maxHealth)
                                 .arg(*wizard.remainingLives)
                                 .arg(*wizard.maxLives));
  } else {
    healthValue_->setText(QStringLiteral("%1/%2 HP").arg(wizard.health).arg(wizard.maxHealth));
    healthValue_->setToolTip(QStringLiteral("Wizard HP: %1 / %2").arg(wizard.health).arg(wizard.maxHealth));
  }

  unsigned armedCost = 0u;
  if (aimingSpellId) {
    for (const auto &sp : wizard.spells) {
      if (sp.spellId == *aimingSpellId) {
        armedCost = sp.isItem ? 0u : sp.manaCost;
        break;
      }
    }
  }
  const unsigned maxManaU = std::max(1u, wizard.maxMana);
  manaBar_->setManaPreview(wizard.mana, maxManaU, armedCost);
  QString manaText = QStringLiteral("%1/%2").arg(wizard.mana).arg(wizard.maxMana);
  if (armedCost > 0u) {
    if (wizard.mana >= armedCost) {
      manaText += QStringLiteral(" (-%1, %2 left)")
                      .arg(armedCost)
                      .arg(wizard.mana - armedCost);
      const QString style = QStringLiteral("color:#ffe086; font-size:11px; font-weight:700;");
      if (manaValue_->styleSheet() != style)
        manaValue_->setStyleSheet(style);
    } else {
      manaText += QStringLiteral(" (need %1)").arg(armedCost);
      const QString style = QStringLiteral("color:#ff968a; font-size:11px; font-weight:700;");
      if (manaValue_->styleSheet() != style)
        manaValue_->setStyleSheet(style);
    }
  } else {
    if (wizard.manaRegenPerPulse > 0 && wizard.manaPulsePeriod > 0) {
      manaText +=
          QStringLiteral(" (+%1/%2t)").arg(wizard.manaRegenPerPulse).arg(wizard.manaPulsePeriod);
    }
    const QString style = QStringLiteral("color:#9ad4ff; font-size:11px; font-weight:600;");
    if (manaValue_->styleSheet() != style)
      manaValue_->setStyleSheet(style);
  }
  manaValue_->setText(manaText);

  if (wizard.controlLimit > 0) {
    controlLimitLabel_->setVisible(true);
    controlLimitLabel_->setText(
        QStringLiteral("%1 / %2").arg(wizard.controlledCreatures).arg(wizard.controlLimit));
    controlLimitLabel_->setToolTip(QStringLiteral("Controlled creatures: %1 / %2")
                                       .arg(wizard.controlledCreatures)
                                       .arg(wizard.controlLimit));
  } else {
    controlLimitLabel_->setVisible(false);
  }

  if (wizard.spellbookEnabled) {
    const int bal = wizard.alignmentBalance;
    const SpellAlignment align = bal > 15 ? SpellAlignment::law
                                 : bal < -15 ? SpellAlignment::chaos
                                             : SpellAlignment::neutral;
    const QString accent = alignmentColorHex(align);
    const QString text = bal > 0
                             ? QStringLiteral("Law +%1").arg(bal)
                             : bal < 0 ? QStringLiteral("Chaos %1").arg(bal)
                                       : QStringLiteral("Neutral 0");
    const QString style = QStringLiteral(
                              "background:#151d2b; color:%1; border:1px solid %1; "
                              "border-radius:3px; padding:1px 4px; font-size:11px; font-weight:700;")
                              .arg(accent);
    if (alignmentLabel_->styleSheet() != style)
      alignmentLabel_->setStyleSheet(style);
    alignmentLabel_->setText(text);
    alignmentLabel_->setToolTip(
        QStringLiteral("Wizard alignment balance (%1) • Cast interruptions: %2")
            .arg(bal)
            .arg(wizard.castInterruptions));
    alignmentLabel_->setVisible(true);
  } else {
    alignmentLabel_->setVisible(false);
  }

  const bool hasPendingCast = wizard.pendingCast.has_value();
  if (hasPendingCast) {
    const auto &pc = *wizard.pendingCast;
    const unsigned total = std::max(1u, pc.totalTicks);
    const unsigned done = total > pc.remainingTicks ? total - pc.remainingTicks : 0u;
    windupBar_->setRange(0, int(total));
    windupBar_->setValue(int(std::min(done, total)));
    windupLabel_->setText(QStringLiteral("Channeling %1 (%2 / %3t)")
                              .arg(pc.spellName)
                              .arg(pc.remainingTicks)
                              .arg(total));
  }

  const qint64 wizKey = wizard.portrait.isNull() ? qint64(0) : wizard.portrait.cacheKey();
  if (wizKey != lastWizardIconKey_) {
    if (!wizard.portrait.isNull()) {
      wizardFocusButton_->setIcon(QIcon(QPixmap::fromImage(
          wizard.portrait.scaled(20, 20, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation))));
      wizardFocusButton_->setIconSize(QSize(20, 20));
    } else {
      wizardFocusButton_->setIcon(QIcon());
    }
    lastWizardIconKey_ = wizKey;
  }
  if (!wizard.rivals.empty()) {
    QStringList fullParts;
    QStringList compactParts;
    for (std::size_t i = 0; i < wizard.rivals.size(); ++i) {
      const auto &r = wizard.rivals[i];
      const QString tag = r.name.isEmpty() ? QStringLiteral("Enemy %1").arg(i + 1) : r.name;
      QString shortTag = tag;
      if (shortTag.startsWith(QStringLiteral("The "), Qt::CaseInsensitive) && shortTag.size() > 4)
        shortTag = shortTag.mid(4);
      if (!r.alive || r.health == 0) {
        if (r.remainingLives && *r.remainingLives > 0u) {
          fullParts.push_back(QStringLiteral("%1: Respawning (×%2)").arg(tag).arg(*r.remainingLives));
          compactParts.push_back(QStringLiteral("%1 ×%2").arg(shortTag).arg(*r.remainingLives));
        } else {
          fullParts.push_back(QStringLiteral("%1: Fallen").arg(tag));
          compactParts.push_back(QStringLiteral("%1 Fallen").arg(shortTag));
        }
      } else if (r.remainingLives && *r.remainingLives > 1u) {
        fullParts.push_back(QStringLiteral("%1: %2/%3 (×%4)")
                                .arg(tag)
                                .arg(r.health)
                                .arg(r.maxHealth)
                                .arg(*r.remainingLives));
        compactParts.push_back(
            QStringLiteral("%1 %2 ×%3").arg(shortTag).arg(r.health).arg(*r.remainingLives));
      } else {
        fullParts.push_back(QStringLiteral("%1: %2/%3").arg(tag).arg(r.health).arg(r.maxHealth));
        compactParts.push_back(QStringLiteral("%1 %2").arg(shortTag).arg(r.health));
      }
    }
    hasEnemyReadout_ = true;
    enemyFullText_ = fullParts.join(QStringLiteral("  •  "));
    enemyCompactText_ = compactParts.join(QStringLiteral(" • "));
    enemyHealthLabel_->setToolTip(enemyFullText_);
  } else if (wizard.enemyWizardMaxHealth > 0 || wizard.enemyWizardHealth > 0) {
    hasEnemyReadout_ = true;
    enemyFullText_ = QStringLiteral("Enemy %1 HP").arg(wizard.enemyWizardHealth);
    enemyCompactText_ = QStringLiteral("Foe %1").arg(wizard.enemyWizardHealth);
    enemyHealthLabel_->setToolTip(enemyFullText_);
  } else {
    hasEnemyReadout_ = false;
    enemyFullText_.clear();
    enemyCompactText_.clear();
    enemyHealthLabel_->setToolTip(QString());
  }

  // Place of Power / Mana-regen indicator.
  bool hasManaSource = false;
  if (!placesOfPower.empty()) {
    hasManaSource = true;
    const auto &site = placesOfPower.front();
    const bool blue = site.owner == Faction::friendly && !site.contested;
    const bool red = site.owner == Faction::enemy && !site.contested;
    const QColor tint(site.contested ? "#ffda82" : blue ? "#78dafa" : red ? "#ff8e75" : "#ffda82");
    const QString holder = site.contested ? QStringLiteral("Contested")
                           : blue         ? QStringLiteral("Yours")
                           : red          ? QStringLiteral("Enemy")
                                          : QStringLiteral("Unclaimed");
    const QString income =
        !playing_ ? QStringLiteral("Battle ended")
        : (!blue && !red)
            ? QStringLiteral("Hold the diamond to earn %1 mana every %2 ticks")
                  .arg(site.rate)
                  .arg(site.period)
            : QStringLiteral("+%1 mana every %2 ticks   •   Next pulse in %3")
                  .arg(site.rate)
                  .arg(site.period)
                  .arg(site.nextPulse);
    const QString style =
        QStringLiteral("background:#132433; color:%1; font-size:11px; font-weight:600; padding:1px 6px; "
                       "border:1px solid #355068; border-radius:3px;")
            .arg(tint.name());
    if (manaSourceLabel_->styleSheet() != style)
      manaSourceLabel_->setStyleSheet(style);
    const QString sourceKey =
        QStringLiteral("pop|%1|%2|%3|%4|%5|%6")
            .arg(site.cell.x)
            .arg(site.cell.y)
            .arg(holder)
            .arg(site.rate)
            .arg(site.period)
            .arg(int(playing_));
    const unsigned pulseBucket = site.nextPulse / 10u;
    if (sourceKey != lastManaSourceKey_ || pulseBucket != lastManaPulseBucket_ ||
        site.nextPulse == 0u) {
      manaSourceFullText_ =
          QStringLiteral("◆  Place of Power (%1, %2)  •  %3  •  %4")
              .arg(site.cell.x)
              .arg(site.cell.y)
              .arg(holder, income);
      manaSourceCompactText_ =
          QStringLiteral("◆ PoP (%1,%2) • %3 • +%4/%5t")
              .arg(site.cell.x)
              .arg(site.cell.y)
              .arg(holder)
              .arg(site.rate)
              .arg(site.period);
      manaSourceLabel_->setToolTip(manaSourceFullText_);
      updateManaSourceElision();
      lastManaSourceKey_ = sourceKey;
      lastManaPulseBucket_ = pulseBucket;
    }
  } else if (wizard.manaRegenPerPulse > 0 && wizard.manaPulsePeriod > 0) {
    hasManaSource = true;
    const QString regenStyle = QStringLiteral(
        "background:#132433; color:#78dafa; font-size:11px; font-weight:600; padding:1px 6px; "
        "border:1px solid #2b475f; border-radius:3px;");
    if (manaSourceLabel_->styleSheet() != regenStyle)
      manaSourceLabel_->setStyleSheet(regenStyle);
    const QString sourceKey =
        QStringLiteral("regen|%1|%2").arg(wizard.manaRegenPerPulse).arg(wizard.manaPulsePeriod);
    const unsigned pulseBucket = wizard.nextManaPulse / 10u;
    if (sourceKey != lastManaSourceKey_ || pulseBucket != lastManaPulseBucket_ ||
        wizard.nextManaPulse == 0u) {
      manaSourceFullText_ =
          QStringLiteral("Mana regeneration: +%1 every %2 ticks • Next in %3")
              .arg(wizard.manaRegenPerPulse)
              .arg(wizard.manaPulsePeriod)
              .arg(wizard.nextManaPulse);
      manaSourceCompactText_ =
          QStringLiteral("Mana regen +%1/%2t (next %3)")
              .arg(wizard.manaRegenPerPulse)
              .arg(wizard.manaPulsePeriod)
              .arg(wizard.nextManaPulse);
      manaSourceLabel_->setToolTip(manaSourceFullText_);
      updateManaSourceElision();
      lastManaSourceKey_ = sourceKey;
      lastManaPulseBucket_ = pulseBucket;
    }
  } else {
    lastManaSourceKey_.clear();
    manaSourceFullText_.clear();
    manaSourceCompactText_.clear();
    lastManaPulseBucket_ = ~0u;
  }

  if (statusStack_) {
    if (hasPendingCast)
      statusStack_->setCurrentWidget(windupContainer_);
    else if (hasManaSource)
      statusStack_->setCurrentWidget(manaSourceLabel_);
    else
      statusStack_->setCurrentWidget(statusEmptyPage_);
  }

  syncSpells(wizard.spells, playing_, aimingSpellId, wizard.tutorialHighlightSpellId);
  lastTalismans_ = wizard.talismans;
  updateRivalsAndTalismansLayout();
}

void WizardSpellBar::updateRivalsAndTalismansLayout() {
  const bool showRow = hasEnemyReadout_ || !lastTalismans_.empty();
  if (rivalsTalismansRow_)
    rivalsTalismansRow_->setVisible(showRow);
  if (!showRow) {
    enemyHealthLabel_->setVisible(false);
    rebuildTalismans(lastTalismans_);
    return;
  }

  const int availW = width() - 6;
  QFont enemyFont = enemyHealthLabel_->font();
  enemyFont.setPixelSize(11);
  enemyFont.setBold(true);
  const QFontMetrics enemyFm(enemyFont);

  QFont talFont = font();
  talFont.setPixelSize(10);
  talFont.setBold(true);
  const QFontMetrics talFm(talFont);

  auto measureTalismans = [&](TalismanDisplayMode mode) -> int {
    if (lastTalismans_.empty())
      return 0;
    const int pad = (mode == TalismanDisplayMode::full) ? 4 : 3;
    const int chipChrome = 2 * pad + 2 + 4; // padding + border + safety slack
    int total = int(lastTalismans_.size() - 1) * 3;
    for (const auto &t : lastTalismans_) {
      const QString label = t.ingredientName.isEmpty() ? t.name : t.ingredientName;
      const QString text = (mode == TalismanDisplayMode::full)
                               ? QStringLiteral("[%1] %2").arg(alignmentTag(t.alignment), label)
                               : label;
      total += talFm.horizontalAdvance(text) + chipChrome;
    }
    return total;
  };

  const int talFullW = measureTalismans(TalismanDisplayMode::full);
  const int talCompactW = measureTalismans(TalismanDisplayMode::compact);
  const int enemyFullW = hasEnemyReadout_ ? (enemyFm.horizontalAdvance(enemyFullText_) + 14) : 0;
  const int enemyCompactW =
      hasEnemyReadout_ ? (enemyFm.horizontalAdvance(enemyCompactText_) + 14) : 0;
  const int gap = (hasEnemyReadout_ && !lastTalismans_.empty()) ? 8 : 0;

  TalismanDisplayMode chosenMode = TalismanDisplayMode::full;
  int maxChipTextW = 0;
  QString chosenEnemy = enemyFullText_;
  int enemyMaxW = QWIDGETSIZE_MAX;

  if (availW > 120) {
    if (enemyFullW + talFullW + gap <= availW) {
      chosenMode = TalismanDisplayMode::full;
      chosenEnemy = enemyFullText_;
    } else if (enemyFullW + talCompactW + gap <= availW) {
      chosenMode = TalismanDisplayMode::compact;
      chosenEnemy = enemyFullText_;
    } else if (enemyCompactW + talCompactW + gap <= availW) {
      chosenMode = TalismanDisplayMode::compact;
      chosenEnemy = enemyCompactText_;
    } else {
      const int minEnemyW =
          hasEnemyReadout_ ? std::min(enemyCompactW, std::max(76, availW * 42 / 100)) : 0;
      const int talBudget = std::max(0, availW - minEnemyW - gap);
      int talUsedW = talCompactW;
      if (lastTalismans_.empty() || talCompactW <= talBudget) {
        chosenMode = TalismanDisplayMode::compact;
        maxChipTextW = 0;
      } else {
        chosenMode = TalismanDisplayMode::ultraCompact;
        const int n = int(lastTalismans_.size());
        const int spacingTotal = std::max(0, n - 1) * 3;
        const int perChipTotal = std::max(28, (talBudget - spacingTotal) / std::max(1, n));
        maxChipTextW = std::max(16, perChipTotal - 12);
        talUsedW = n * perChipTotal + spacingTotal;
      }
      if (hasEnemyReadout_) {
        const int enemyBudget = std::max(56, availW - talUsedW - gap);
        enemyMaxW = enemyBudget;
        chosenEnemy = enemyFm.elidedText(enemyCompactText_, Qt::ElideRight,
                                         std::max(24, enemyBudget - 12));
      }
    }
  }

  talismanMode_ = chosenMode;
  talismanMaxChipTextWidth_ = maxChipTextW;

  enemyHealthLabel_->setVisible(hasEnemyReadout_);
  if (hasEnemyReadout_) {
    enemyHealthLabel_->setMaximumWidth(enemyMaxW);
    if (enemyHealthLabel_->text() != chosenEnemy)
      enemyHealthLabel_->setText(chosenEnemy);
  }
  rebuildTalismans(lastTalismans_);
}

void WizardSpellBar::rebuildTalismans(const std::vector<HudTalismanSlot> &talismans) {
  lastTalismans_ = talismans;
  std::vector<QString> keys;
  keys.reserve(talismans.size());
  for (const auto &t : talismans) {
    QStringList spellKeyParts;
    for (unsigned sid : t.spellIds) {
      for (const auto &sp : lastSpells_) {
        if (!sp.isItem && sp.spellId == sid) {
          spellKeyParts.push_back(QStringLiteral("%1:%2").arg(sp.name).arg(sp.manaCost));
          break;
        }
      }
    }
    keys.push_back(QStringLiteral("%1|%2|%3|%4|%5|%6|%7")
                       .arg(t.id, t.name, t.ingredientName)
                       .arg(int(t.alignment))
                       .arg(int(talismanMode_))
                       .arg(talismanMaxChipTextWidth_)
                       .arg(spellKeyParts.join(QLatin1Char(','))));
  }
  if (keys == lastTalismanKeys_)
    return;
  lastTalismanKeys_ = std::move(keys);

  while (talismanLayout_->count() > 0) {
    auto *item = talismanLayout_->takeAt(0);
    if (auto *w = item->widget()) {
      w->hide();
      w->setParent(nullptr);
      w->deleteLater();
    }
    delete item;
  }

  talismanContainer_->setVisible(!talismans.empty());
  QFont talFont = font();
  talFont.setPixelSize(10);
  talFont.setBold(true);
  const QFontMetrics talFm(talFont);

  for (const auto &t : talismans) {
    const QString label = t.ingredientName.isEmpty() ? t.name : t.ingredientName;
    QString text;
    if (talismanMode_ == TalismanDisplayMode::full) {
      text = QStringLiteral("[%1] %2").arg(alignmentTag(t.alignment), label);
    } else if (talismanMode_ == TalismanDisplayMode::ultraCompact &&
               talismanMaxChipTextWidth_ > 0) {
      text = talFm.elidedText(label, Qt::ElideRight, talismanMaxChipTextWidth_);
    } else {
      text = label;
    }
    auto *badge = new QLabel(text);
    badge->setObjectName(QStringLiteral("talisman_%1").arg(t.id));
    QString talTip = QStringLiteral("[%1] %2").arg(alignmentTag(t.alignment), label);
    if (!t.name.isEmpty() && t.name.compare(label, Qt::CaseInsensitive) != 0)
      talTip += QStringLiteral(" • %1").arg(t.name);
    QStringList grantedSpells;
    for (unsigned sid : t.spellIds) {
      for (const auto &sp : lastSpells_) {
        if (!sp.isItem && sp.spellId == sid) {
          grantedSpells.push_back(
              QStringLiteral("• %1 (%2 mana)").arg(sp.name).arg(sp.manaCost));
          break;
        }
      }
    }
    if (!grantedSpells.isEmpty())
      talTip += QStringLiteral("\nSpells:\n") + grantedSpells.join(QLatin1Char('\n'));
    badge->setToolTip(talTip);
    badge->setStyleSheet(
        QStringLiteral("background:#151d2b; color:%1; border:1px solid %1; "
                       "border-radius:3px; padding:1px %2px; font-size:10px; font-weight:600;")
            .arg(alignmentColorHex(t.alignment))
            .arg(talismanMode_ == TalismanDisplayMode::full ? 4 : 3));
    talismanLayout_->addWidget(badge);
  }
}

void WizardSpellBar::syncSpells(const std::vector<HudSpellSlot> &spells,
                                bool playing,
                                std::optional<unsigned> aimingSpellId,
                                std::optional<unsigned> tutorialHighlightSpellId) {
  bool structureChanged = spells.size() != lastSpells_.size();
  if (!structureChanged) {
    for (std::size_t i = 0; i < spells.size(); ++i) {
      if (spells[i].spellId != lastSpells_[i].spellId || spells[i].name != lastSpells_[i].name ||
          spells[i].isItem != lastSpells_[i].isItem ||
          spells[i].objectId != lastSpells_[i].objectId) {
        structureChanged = true;
        break;
      }
    }
  }

  if (structureChanged) {
    spellButtons_.clear();
    while (spellLayout_->count() > 0) {
      auto *item = spellLayout_->takeAt(0);
      if (auto *w = item->widget()) {
        w->hide();
        w->setParent(nullptr);
        w->deleteLater();
      }
      delete item;
    }
    bool addedItemDivider = false;
    bool sawNonItem = false;
    for (const auto &spell : spells) {
      if (!spell.isItem) {
        sawNonItem = true;
      } else if (sawNonItem && !addedItemDivider) {
        auto *divider = new QLabel(QStringLiteral("| Artifacts:"));
        divider->setObjectName(QStringLiteral("hudArtifactsDivider"));
        divider->setStyleSheet(
            QStringLiteral("color:#d89b44; font-size:10px; font-weight:700; padding:0 4px;"));
        spellLayout_->addWidget(divider);
        addedItemDivider = true;
      }
      auto *btn = new QPushButton(spell.name);
      btn->setObjectName(spell.name);
      btn->setFocusPolicy(Qt::NoFocus);
      btn->setAttribute(Qt::WA_AlwaysShowToolTips, true);
      if (!spell.isItem) {
        btn->setProperty("mnmInspectSpellId", spell.spellId);
        btn->installEventFilter(this);
      }
      const unsigned spellId = spell.spellId;
      connect(btn, &QPushButton::clicked, this, [this, spellId] { Q_EMIT spellRequested(spellId); });
      spellLayout_->addWidget(btn);
      spellButtons_.insert(spellId, btn);
    }
    spellLayout_->addStretch();
  }

  lastSpells_ = spells;
  lastAimingSpellId_ = playing ? aimingSpellId : std::nullopt;

  for (const auto &spell : spells) {
    auto *btn = spellButtons_.value(spell.spellId, nullptr);
    if (!btn)
      continue;
    if (btn->isVisible() != spell.visible)
      btn->setVisible(spell.visible);
    const bool onCooldown = spell.cooldownTicks > 0;
    const bool tutorialRestrict = tutorialHighlightSpellId.has_value();
    const bool tutorialTarget = tutorialRestrict && *tutorialHighlightSpellId == spell.spellId;
    const bool tutorialDimmed = tutorialRestrict && !tutorialTarget;
    const bool castable =
        playing && spell.unlocked && spell.ready && !onCooldown && spell.hasEnoughMana && !tutorialDimmed;
    const bool aiming = aimingSpellId && *aimingSpellId == spell.spellId;

    const bool compact = compactSpells_ || (width() > 0 && width() < 460);
    if (!spell.icon.isNull()) {
      const qint64 prevKey = btn->property("mnmIconKey").toLongLong();
      const bool prevDim = btn->property("mnmIconDim").toBool();
      if (prevKey != spell.icon.cacheKey() || prevDim != tutorialDimmed) {
        QImage img = spell.icon;
        if (tutorialDimmed)
          img = img.convertToFormat(QImage::Format_Grayscale8).convertToFormat(QImage::Format_ARGB32);
        btn->setIcon(QIcon(QPixmap::fromImage(img)));
        btn->setProperty("mnmIconKey", spell.icon.cacheKey());
        btn->setProperty("mnmIconDim", tutorialDimmed);
      }
      const QSize wantIconSz = compact ? QSize(13, 13) : QSize(16, 16);
      if (btn->iconSize() != wantIconSz)
        btn->setIconSize(wantIconSz);
    } else if (!btn->icon().isNull()) {
      btn->setIcon(QIcon());
      btn->setProperty("mnmIconKey", 0);
      btn->setProperty("mnmIconDim", false);
    }

    QString label = spell.name;
    if (compact && label.startsWith(QStringLiteral("Summon "), Qt::CaseInsensitive))
      label = label.mid(7);
    if (!spell.hotkey.isEmpty())
      label = QStringLiteral("[%1] %2").arg(spell.hotkey, label);
    if (spell.isItem) {
      if (spell.chargeCount > 1u)
        label += QStringLiteral(" ×%1").arg(spell.chargeCount);
    } else {
      label += compact ? QStringLiteral("·%1").arg(spell.manaCost)
                       : QStringLiteral(" · %1").arg(spell.manaCost);
      if (spell.chargeCount > 1u)
        label += QStringLiteral(" ×%1").arg(spell.chargeCount);
    }
    if (onCooldown)
      label += QStringLiteral(" (%1t)").arg(spell.cooldownTicks);
    if (btn->text() != label)
      btn->setText(label);
    const bool wantEnabled = castable || (playing && aiming);
    if (btn->isEnabled() != wantEnabled)
      btn->setEnabled(wantEnabled);

    QString tip = spell.name;
    if (!spell.hotkey.isEmpty())
      tip += QStringLiteral(" [%1]").arg(spell.hotkey);
    if (!spell.isItem)
      tip += QStringLiteral(" • %1").arg(alignmentTag(spell.alignment));
    if (!spell.talismanName.isEmpty())
      tip += QStringLiteral(" (%1)").arg(spell.talismanName);
    if (spell.isItem) {
      tip += spell.chargeCount > 1u
                 ? QStringLiteral("\nArtifact / Item (×%1)").arg(spell.chargeCount)
                 : QStringLiteral("\nArtifact / Item");
    } else {
      QString statsLine = QStringLiteral("\nCost: %1 mana").arg(spell.manaCost);
      if (spell.manaCost > 0u && spell.hasEnoughMana && lastWizardMana_ >= spell.manaCost) {
        const unsigned casts = lastWizardMana_ / spell.manaCost;
        statsLine += QStringLiteral(" (%1 %2 available)")
                         .arg(casts)
                         .arg(casts == 1u ? QStringLiteral("cast") : QStringLiteral("casts"));
      }
      if (spell.castTicks > 0u) {
        statsLine += QStringLiteral(" • Cast: %1s")
                         .arg(double(spell.castTicks) / 20.0, 0, 'f', 1);
      }
      if (spell.chargeCount > 1u)
        statsLine += QStringLiteral(" • Charges: %1").arg(spell.chargeCount);
      tip += statsLine;
      if (!spell.targetPrompt.isEmpty()) {
        tip += QStringLiteral("\nTarget: %1").arg(spell.targetPrompt);
      } else if (!spell.requiresTarget) {
        tip += QStringLiteral("\nTarget: Instant / Self");
      } else {
        tip += spell.targetsGround ? QStringLiteral("\nTarget: Ground cell")
                                   : QStringLiteral("\nTarget: Unit");
      }
    }
    if (onCooldown) {
      tip += QStringLiteral("\nCooldown: %1 ticks (%2s) remaining")
                 .arg(spell.cooldownTicks)
                 .arg(double(spell.cooldownTicks) / 20.0, 0, 'f', 1);
    } else if (!spell.hasEnoughMana) {
      if (!spell.isItem && spell.manaCost > lastWizardMana_) {
        tip += QStringLiteral("\nInsufficient mana (need %1 more)")
                   .arg(spell.manaCost - lastWizardMana_);
      } else {
        tip += QStringLiteral("\nInsufficient mana");
      }
    } else if (!spell.ready) {
      tip += QStringLiteral("\nNot ready");
    }
    if (!spell.description.isEmpty())
      tip += QStringLiteral("\n") + spell.description;
    if (!spell.isItem)
      tip += QStringLiteral("\nRight-click to view in Grimoire");
    if (btn->toolTip() != tip)
      btn->setToolTip(tip);

    const QString style =
        spellButtonStyle(spell.alignment, aiming, castable, tutorialTarget, tutorialDimmed,
                         spell.isItem, compact);
    if (btn->styleSheet() != style)
      btn->setStyleSheet(style);
  }
}

bool WizardSpellBar::triggerHotkey(const QString &hotkey) {
  if (!playing_ || hotkey.isEmpty())
    return false;
  for (const auto &spell : lastSpells_) {
    if (!spell.visible || spell.hotkey.compare(hotkey, Qt::CaseInsensitive) != 0)
      continue;
    return triggerSpellId(spell.spellId);
  }
  return false;
}

bool WizardSpellBar::triggerSpellId(unsigned spellId) {
  if (!playing_)
    return false;
  for (const auto &spell : lastSpells_) {
    if (spell.spellId != spellId || !spell.visible)
      continue;
    const bool castable =
        spell.unlocked && spell.ready && spell.cooldownTicks == 0 && spell.hasEnoughMana;
    const bool aiming = lastAimingSpellId_ && *lastAimingSpellId_ == spellId;
    if (!castable && !aiming)
      return false;
    Q_EMIT spellRequested(spellId);
    return true;
  }
  return false;
}

QPushButton *WizardSpellBar::spellButton(unsigned spellId) const {
  return spellButtons_.value(spellId, nullptr);
}

bool WizardSpellBar::eventFilter(QObject *watched, QEvent *event) {
  if (event && event->type() == QEvent::MouseButtonPress) {
    const auto *mouse = static_cast<QMouseEvent *>(event);
    if (mouse->button() == Qt::RightButton) {
      const QVariant idVar = watched ? watched->property("mnmInspectSpellId") : QVariant{};
      if (idVar.isValid()) {
        Q_EMIT spellInspectRequested(idVar.toUInt());
        return true;
      }
    }
  }
  return QWidget::eventFilter(watched, event);
}

} // namespace mnm::hud
