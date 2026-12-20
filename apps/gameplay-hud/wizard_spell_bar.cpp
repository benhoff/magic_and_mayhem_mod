#include "wizard_spell_bar.hpp"
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QPixmap>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>
#include <algorithm>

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

QString spellButtonStyle(SpellAlignment alignment, bool aiming, bool castable) {
  const QString accent = alignmentColorHex(alignment);
  if (aiming) {
    return QStringLiteral(
               "QPushButton { background:#2a3a52; color:#fff6d6; border:2px solid #ffe086; "
               "border-radius:4px; padding:4px 8px; font-weight:700; }")
        ;
  }
  if (!castable) {
    return QStringLiteral(
               "QPushButton { background:#181e28; color:#6d7686; border:1px solid #303949; "
               "border-radius:4px; padding:4px 8px; }");
  }
  return QStringLiteral(
             "QPushButton { background:#1b2636; color:#efe6cf; border:1px solid %1; "
             "border-radius:4px; padding:4px 8px; font-weight:600; }"
             "QPushButton:hover { background:#25354c; border:1px solid #ffe086; }")
      .arg(accent);
}

} // namespace

WizardSpellBar::WizardSpellBar(QWidget *parent) : QWidget(parent) {
  setObjectName(QStringLiteral("hudWizardSpellBar"));
  setAccessibleName(QStringLiteral("Wizard and spell bar"));

  auto *root = new QVBoxLayout(this);
  root->setContentsMargins(4, 2, 4, 2);
  root->setSpacing(2);

  // Top row: Wizard HP, Mana, Control Limit, Enemy Wizard HP, and Place-of-Power status.
  auto *vitals = new QHBoxLayout;
  vitals->setSpacing(4);

  wizardFocusButton_ = new QPushButton(QStringLiteral("Wizard"));
  wizardFocusButton_->setObjectName(QStringLiteral("hudFocusWizard"));
  wizardFocusButton_->setFocusPolicy(Qt::NoFocus);
  wizardFocusButton_->setToolTip(QStringLiteral("Select and focus your wizard"));
  wizardFocusButton_->setStyleSheet(QStringLiteral(
      "QPushButton { background:#1c2c40; color:#89dcff; border:1px solid #4fcaff; "
      "border-radius:3px; padding:1px 6px; font-weight:700; }"
      "QPushButton:hover { background:#27405c; }"));
  connect(wizardFocusButton_, &QPushButton::clicked, this,
          [this] { Q_EMIT focusWizardRequested(); });
  vitals->addWidget(wizardFocusButton_);

  healthBar_ = new QProgressBar;
  healthBar_->setObjectName(QStringLiteral("hudWizardHpBar"));
  healthBar_->setTextVisible(false);
  healthBar_->setFixedSize(48, 10);
  healthBar_->setStyleSheet(QStringLiteral(
      "QProgressBar { background:#10151f; border:1px solid #4d3c28; border-radius:2px; }"
      "QProgressBar::chunk { background:#38c172; }"));
  vitals->addWidget(healthBar_);

  healthValue_ = new QLabel(QStringLiteral("0 / 0 HP"));
  healthValue_->setObjectName(QStringLiteral("hudWizardHp"));
  healthValue_->setStyleSheet(QStringLiteral("color:#d9f5e3; font-weight:600;"));
  vitals->addWidget(healthValue_);

  manaBar_ = new QProgressBar;
  manaBar_->setObjectName(QStringLiteral("hudWizardManaBar"));
  manaBar_->setTextVisible(false);
  manaBar_->setFixedSize(48, 10);
  manaBar_->setStyleSheet(QStringLiteral(
      "QProgressBar { background:#10151f; border:1px solid #354c6b; border-radius:2px; }"
      "QProgressBar::chunk { background:#49a8ff; }"));
  vitals->addWidget(manaBar_);

  manaValue_ = new QLabel(QStringLiteral("0 / 0 Mana"));
  manaValue_->setObjectName(QStringLiteral("hudWizardMana"));
  manaValue_->setStyleSheet(QStringLiteral("color:#9ad4ff; font-weight:600;"));
  vitals->addWidget(manaValue_);

  controlLimitLabel_ = new QLabel;
  controlLimitLabel_->setObjectName(QStringLiteral("hudControlLimit"));
  controlLimitLabel_->setStyleSheet(QStringLiteral(
      "background:#18212f; color:#e9d8a6; border:1px solid #594b32; border-radius:3px; "
      "padding:1px 5px; font-weight:600;"));
  vitals->addWidget(controlLimitLabel_);

  alignmentLabel_ = new QLabel;
  alignmentLabel_->setObjectName(QStringLiteral("hudAlignmentBalance"));
  alignmentLabel_->hide();
  vitals->addWidget(alignmentLabel_);

  enemyHealthLabel_ = new QLabel;
  enemyHealthLabel_->setObjectName(QStringLiteral("hudEnemyWizardHp"));
  enemyHealthLabel_->setStyleSheet(QStringLiteral(
      "background:#2a171c; color:#ff968a; border:1px solid #6b3038; border-radius:3px; "
      "padding:1px 5px; font-weight:600;"));
  vitals->addWidget(enemyHealthLabel_);

  // Equipped talismans strip inside a zero-min-width scroll area so 800px windows never widen.
  auto *talismanScroll = new QScrollArea;
  talismanScroll->setObjectName(QStringLiteral("hudTalismansScroll"));
  talismanScroll->setFrameShape(QFrame::NoFrame);
  talismanScroll->setWidgetResizable(true);
  talismanScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  talismanScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  talismanScroll->setStyleSheet(QStringLiteral("QScrollArea { background:transparent; }"));
  talismanScroll->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  talismanScroll->setMinimumWidth(0);
  talismanScroll->setFixedHeight(20);

  talismanContainer_ = new QWidget;
  talismanContainer_->setObjectName(QStringLiteral("hudTalismans"));
  talismanContainer_->setStyleSheet(QStringLiteral("background:transparent;"));
  talismanLayout_ = new QHBoxLayout(talismanContainer_);
  talismanLayout_->setContentsMargins(0, 0, 0, 0);
  talismanLayout_->setSpacing(3);
  talismanLayout_->addStretch();
  talismanScroll->setWidget(talismanContainer_);
  vitals->addWidget(talismanScroll, 1);

  root->addLayout(vitals);

  // Interruptible cast windup indicator row.
  // Retain its reserved vertical space when hidden so starting/finishing a cast
  // never resizes the bottom HUD dock or shifts the game viewport/window.
  windupContainer_ = new QWidget;
  windupContainer_->setObjectName(QStringLiteral("hudCastWindup"));
  windupContainer_->setFixedHeight(16);
  {
    QSizePolicy sp = windupContainer_->sizePolicy();
    sp.setRetainSizeWhenHidden(true);
    windupContainer_->setSizePolicy(sp);
  }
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
  windupContainer_->hide();
  root->addWidget(windupContainer_);

  // Place of Power / Mana regeneration indicator row.
  manaSourceLabel_ = new QLabel;
  manaSourceLabel_->setObjectName(QStringLiteral("manaSource"));
  manaSourceLabel_->setAlignment(Qt::AlignCenter);
  manaSourceLabel_->setFixedHeight(20);
  {
    QSizePolicy sp(QSizePolicy::Ignored, QSizePolicy::Fixed);
    sp.setRetainSizeWhenHidden(true);
    manaSourceLabel_->setSizePolicy(sp);
  }
  manaSourceLabel_->hide();
  root->addWidget(manaSourceLabel_);

  // Spell bar row inside a compact horizontal scroll area for full S5+S6 spellbooks.
  spellScroll_ = new QScrollArea;
  spellScroll_->setObjectName(QStringLiteral("hudSpellScroll"));
  spellScroll_->setFrameShape(QFrame::NoFrame);
  spellScroll_->setWidgetResizable(true);
  spellScroll_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  spellScroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  spellScroll_->setStyleSheet(QStringLiteral(
      "QScrollArea { background:transparent; }"
      "QScrollBar:horizontal { height:6px; background:#10151f; border:none; }"
      "QScrollBar::handle:horizontal { background:#45556e; border-radius:3px; min-width:24px; }"
      "QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width:0px; }"));
  spellContainer_ = new QWidget;
  spellContainer_->setObjectName(QStringLiteral("hudSpellRow"));
  spellContainer_->setStyleSheet(QStringLiteral("background:transparent;"));
  spellLayout_ = new QHBoxLayout(spellContainer_);
  spellLayout_->setContentsMargins(0, 0, 0, 0);
  spellLayout_->setSpacing(4);
  spellLayout_->addStretch();
  spellScroll_->setWidget(spellContainer_);
  spellScroll_->setFixedHeight(34);
  root->addWidget(spellScroll_);
}

void WizardSpellBar::applySnapshot(const HudWizardSnapshot &wizard,
                                   const std::vector<HudPlaceOfPower> &placesOfPower,
                                   BattleOutcome outcome,
                                   std::optional<unsigned> aimingSpellId) {
  playing_ = outcome == BattleOutcome::playing;

  if (!wizard.name.isEmpty())
    wizardFocusButton_->setText(wizard.name);

  const int maxHp = std::max(1u, wizard.maxHealth);
  healthBar_->setRange(0, maxHp);
  healthBar_->setValue(int(std::min(wizard.health, wizard.maxHealth)));
  healthValue_->setText(QStringLiteral("%1 / %2 HP").arg(wizard.health).arg(wizard.maxHealth));

  const int maxMana = std::max(1u, wizard.maxMana);
  manaBar_->setRange(0, maxMana);
  manaBar_->setValue(int(std::min(wizard.mana, wizard.maxMana)));
  QString manaText = QStringLiteral("%1 / %2 Mana").arg(wizard.mana).arg(wizard.maxMana);
  if (wizard.manaRegenPerPulse > 0 && wizard.manaPulsePeriod > 0) {
    manaText += QStringLiteral(" (+%1/%2t)").arg(wizard.manaRegenPerPulse).arg(wizard.manaPulsePeriod);
  }
  manaValue_->setText(manaText);

  if (wizard.controlLimit > 0) {
    controlLimitLabel_->setVisible(true);
    controlLimitLabel_->setText(
        QStringLiteral("Units %1 / %2").arg(wizard.controlledCreatures).arg(wizard.controlLimit));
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
                              "border-radius:3px; padding:2px 6px; font-weight:700;")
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

  if (wizard.pendingCast) {
    const auto &pc = *wizard.pendingCast;
    const unsigned total = std::max(1u, pc.totalTicks);
    const unsigned done = total > pc.remainingTicks ? total - pc.remainingTicks : 0u;
    windupBar_->setRange(0, int(total));
    windupBar_->setValue(int(std::min(done, total)));
    windupLabel_->setText(QStringLiteral("Channeling %1 (%2 / %3t)")
                              .arg(pc.spellName)
                              .arg(pc.remainingTicks)
                              .arg(total));
    windupContainer_->setVisible(true);
  } else {
    windupContainer_->setVisible(false);
  }

  if (!wizard.portrait.isNull()) {
    wizardFocusButton_->setIcon(QIcon(QPixmap::fromImage(
        wizard.portrait.scaled(20, 20, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation))));
    wizardFocusButton_->setIconSize(QSize(20, 20));
  } else {
    wizardFocusButton_->setIcon(QIcon());
  }
  if (!wizard.name.isEmpty()) {
    wizardFocusButton_->setText(wizard.name);
  } else {
    wizardFocusButton_->setText(QStringLiteral("Wizard"));
  }

  if (!wizard.rivals.empty()) {
    QStringList parts;
    for (std::size_t i = 0; i < wizard.rivals.size(); ++i) {
      const auto &r = wizard.rivals[i];
      const QString tag = r.name.isEmpty() ? QStringLiteral("Enemy %1").arg(i + 1) : r.name;
      if (!r.alive || r.health == 0) {
        parts.push_back(QStringLiteral("%1: Fallen").arg(tag));
      } else {
        parts.push_back(QStringLiteral("%1: %2/%3").arg(tag).arg(r.health).arg(r.maxHealth));
      }
    }
    enemyHealthLabel_->setVisible(true);
    enemyHealthLabel_->setText(parts.join(QStringLiteral("  •  ")));
  } else if (wizard.enemyWizardMaxHealth > 0 || wizard.enemyWizardHealth > 0) {
    enemyHealthLabel_->setVisible(true);
    enemyHealthLabel_->setText(QStringLiteral("Enemy %1 HP").arg(wizard.enemyWizardHealth));
  } else {
    enemyHealthLabel_->setVisible(false);
  }

  // Place of Power / Mana-regen indicator.
  if (!placesOfPower.empty()) {
    const auto &site = placesOfPower.front();
    const bool blue = site.owner == Faction::friendly && !site.contested;
    const bool red = site.owner == Faction::enemy && !site.contested;
    const QColor tint(site.contested ? "#ffda82" : blue ? "#78dafa" : red ? "#ff8e75" : "#ffda82");
    const QString holder = site.contested
                               ? QStringLiteral("Contested")
                           : blue && site.holder
                               ? QStringLiteral("Yours • #%1").arg(site.holder->slot)
                           : blue
                               ? QStringLiteral("Yours")
                           : red && site.holder
                               ? QStringLiteral("Enemy • #%1").arg(site.holder->slot)
                           : red
                               ? QStringLiteral("Enemy")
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
        QStringLiteral("background:#132433; color:%1; font-weight:600; padding:4px 8px; "
                       "border:1px solid #355068; border-radius:3px;")
            .arg(tint.name());
    if (manaSourceLabel_->styleSheet() != style)
      manaSourceLabel_->setStyleSheet(style);
    manaSourceLabel_->setText(
        QStringLiteral("◆   Place of Power (%1, %2)     •     %3     •     %4")
            .arg(site.cell.x)
            .arg(site.cell.y)
            .arg(holder, income));
    manaSourceLabel_->setVisible(true);
  } else if (wizard.manaRegenPerPulse > 0 && wizard.manaPulsePeriod > 0) {
    manaSourceLabel_->setStyleSheet(QStringLiteral(
        "background:#132433; color:#78dafa; font-weight:600; padding:3px 8px; "
        "border:1px solid #2b475f; border-radius:3px;"));
    manaSourceLabel_->setText(QStringLiteral("Mana regeneration: +%1 every %2 ticks • Next in %3")
                                  .arg(wizard.manaRegenPerPulse)
                                  .arg(wizard.manaPulsePeriod)
                                  .arg(wizard.nextManaPulse));
    manaSourceLabel_->setVisible(true);
  } else {
    manaSourceLabel_->setVisible(false);
  }

  rebuildTalismans(wizard.talismans);
  syncSpells(wizard.spells, playing_, aimingSpellId);
}

void WizardSpellBar::rebuildTalismans(const std::vector<HudTalismanSlot> &talismans) {
  std::vector<QString> keys;
  keys.reserve(talismans.size());
  for (const auto &t : talismans) {
    keys.push_back(QStringLiteral("%1|%2|%3|%4")
                       .arg(t.id, t.name, t.ingredientName)
                       .arg(int(t.alignment)));
  }
  if (keys == lastTalismanKeys_)
    return;
  lastTalismanKeys_ = std::move(keys);

  while (talismanLayout_->count() > 0) {
    auto *item = talismanLayout_->takeAt(0);
    if (auto *w = item->widget())
      w->deleteLater();
    delete item;
  }

  talismanLayout_->addStretch();
  talismanContainer_->setVisible(!talismans.empty());
  for (const auto &t : talismans) {
    auto *badge = new QLabel(
        t.ingredientName.isEmpty()
            ? QStringLiteral("[%1] %2").arg(alignmentTag(t.alignment), t.name)
            : QStringLiteral("[%1] %2").arg(alignmentTag(t.alignment), t.ingredientName));
    badge->setObjectName(QStringLiteral("talisman_%1").arg(t.id));
    badge->setToolTip(QStringLiteral("%1 (%2)").arg(t.name, alignmentTag(t.alignment)));
    badge->setStyleSheet(
        QStringLiteral("background:#151d2b; color:%1; border:1px solid %1; "
                       "border-radius:3px; padding:1px 4px; font-size:10px; font-weight:600;")
            .arg(alignmentColorHex(t.alignment)));
    talismanLayout_->addWidget(badge);
  }
}

void WizardSpellBar::syncSpells(const std::vector<HudSpellSlot> &spells,
                                bool playing,
                                std::optional<unsigned> aimingSpellId) {
  bool structureChanged = spells.size() != lastSpells_.size();
  if (!structureChanged) {
    for (std::size_t i = 0; i < spells.size(); ++i) {
      if (spells[i].spellId != lastSpells_[i].spellId || spells[i].name != lastSpells_[i].name ||
          spells[i].isItem != lastSpells_[i].isItem) {
        structureChanged = true;
        break;
      }
    }
  }

  if (structureChanged) {
    spellButtons_.clear();
    while (spellLayout_->count() > 0) {
      auto *item = spellLayout_->takeAt(0);
      if (auto *w = item->widget())
        w->deleteLater();
      delete item;
    }
    for (const auto &spell : spells) {
      auto *btn = new QPushButton(spell.name);
      btn->setObjectName(spell.name);
      btn->setFocusPolicy(Qt::NoFocus);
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
    btn->setVisible(spell.visible);
    const bool onCooldown = spell.cooldownTicks > 0;
    const bool castable = playing && spell.unlocked && spell.ready && !onCooldown && spell.hasEnoughMana;
    const bool aiming = aimingSpellId && *aimingSpellId == spell.spellId;

    if (!spell.icon.isNull()) {
      const qint64 prevKey = btn->property("mnmIconKey").toLongLong();
      if (prevKey != spell.icon.cacheKey()) {
        btn->setIcon(QIcon(QPixmap::fromImage(spell.icon)));
        btn->setIconSize(QSize(24, 24));
        btn->setProperty("mnmIconKey", spell.icon.cacheKey());
      }
    } else if (!btn->icon().isNull()) {
      btn->setIcon(QIcon());
      btn->setProperty("mnmIconKey", 0);
    }

    QString label = spell.name;
    if (!spell.hotkey.isEmpty())
      label = QStringLiteral("[%1] %2").arg(spell.hotkey, label);
    if (spell.isItem) {
      if (spell.chargeCount > 1u)
        label += QStringLiteral("  ×%1").arg(spell.chargeCount);
    } else {
      label += QStringLiteral("  ·  %1").arg(spell.manaCost);
      if (spell.chargeCount > 1u)
        label += QStringLiteral("  ×%1").arg(spell.chargeCount);
    }
    if (onCooldown)
      label += QStringLiteral("  (%1t)").arg(spell.cooldownTicks);
    btn->setText(label);
    btn->setEnabled(castable || (playing && aiming));

    QString tip = spell.name;
    if (!spell.talismanName.isEmpty())
      tip += QStringLiteral(" (%1)").arg(spell.talismanName);
    if (spell.isItem) {
      tip += spell.chargeCount > 1u
                 ? QStringLiteral("\nItem (×%1)").arg(spell.chargeCount)
                 : QStringLiteral("\nItem");
    } else {
      tip += QStringLiteral("\nCost: %1 mana").arg(spell.manaCost);
      if (spell.chargeCount > 1u)
        tip += QStringLiteral(" • Charges: %1").arg(spell.chargeCount);
    }
    if (onCooldown)
      tip += QStringLiteral("\nCooldown: %1 ticks remaining").arg(spell.cooldownTicks);
    else if (!spell.hasEnoughMana)
      tip += QStringLiteral("\nInsufficient mana");
    else if (!spell.ready)
      tip += QStringLiteral("\nNot ready");
    if (!spell.description.isEmpty())
      tip += QStringLiteral("\n") + spell.description;
    btn->setToolTip(tip);

    const QString style = spellButtonStyle(spell.alignment, aiming, castable);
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

} // namespace mnm::hud
