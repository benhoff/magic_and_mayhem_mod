#pragma once

#include "hud_snapshot.hpp"
#include <QMap>
#include <QProgressBar>
#include <QWidget>
#include <optional>
#include <vector>

class QHBoxLayout;
class QLabel;
class QMouseEvent;
class QPaintEvent;
class QPushButton;
class QScrollArea;
class QStackedWidget;

namespace mnm::hud {

// Compact horizontal mana progress bar that highlights spell cost vs. post-cast
// remaining mana when a spell is armed (matching Chaos.exe's 3-zone mana gauge).
class ManaPreviewBar final : public QProgressBar {
  Q_OBJECT

public:
  explicit ManaPreviewBar(QWidget *parent = nullptr);

  void setManaPreview(unsigned mana, unsigned maxMana, unsigned cost);

  unsigned currentMana() const { return mana_; }
  unsigned maxMana() const { return maxMana_; }
  unsigned previewCost() const { return previewCost_; }

protected:
  void paintEvent(QPaintEvent *event) override;

private:
  unsigned mana_ = 0;
  unsigned maxMana_ = 1;
  unsigned previewCost_ = 0;
};

// Authentic bottom-right radial Mana Ring + Wizard Portrait widget.
// Renders the 128-slice Sprites/ManaYellow + ManaDullYellow + manablack ring
// (from HudWizardSnapshot::manaOrb) around the wizard portrait, with a crisp
// 3-zone radial QPainter fallback when authentic SPR slices are unavailable.
// Clicking the orb focuses the player's wizard.
class ManaOrbWidget final : public QWidget {
  Q_OBJECT

public:
  explicit ManaOrbWidget(QWidget *parent = nullptr);

  void applySnapshot(const HudWizardSnapshot &wizard,
                     std::optional<unsigned> aimingSpellId);

  unsigned mana() const { return mana_; }
  unsigned maxMana() const { return maxMana_; }
  unsigned previewCost() const { return previewCost_; }
  unsigned remainingAfterCast() const {
    return mana_ >= previewCost_ ? (mana_ - previewCost_) : 0u;
  }
  bool hasEnoughMana() const { return previewCost_ == 0u || mana_ >= previewCost_; }
  bool usingAuthenticOrb() const { return !manaOrb_.isNull(); }

Q_SIGNALS:
  void focusWizardRequested();

protected:
  void paintEvent(QPaintEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;

private:
  QImage portrait_;
  QImage manaOrb_;
  QString armedSpellName_;
  unsigned mana_ = 0;
  unsigned maxMana_ = 1;
  unsigned previewCost_ = 0;
};

// Wizard & Spell/Talisman bar:
// - Wizard HP, enemy wizard HP, mana bar, mana-regen / Place-of-Power control indicator
// - Control limit readout (controlled / limit)
// - Equipped talismans strip (Law / Neutral / Chaos)
// - Castable spell buttons with cooldown/readiness/mana gating, hotkey badges,
//   and click-to-cast / aiming highlight.
class WizardSpellBar final : public QWidget {
  Q_OBJECT

public:
  explicit WizardSpellBar(QWidget *parent = nullptr);

  void applySnapshot(const HudWizardSnapshot &wizard,
                     const std::vector<HudPlaceOfPower> &placesOfPower,
                     BattleOutcome outcome,
                     std::optional<unsigned> aimingSpellId);

  // Trigger a cast by hotkey string (e.g. "1".."9") or spell ID. Returns true if matched.
  bool triggerHotkey(const QString &hotkey);
  bool triggerSpellId(unsigned spellId);

  QPushButton *spellButton(unsigned spellId) const;
  QLabel *manaSourceLabel() const { return manaSourceLabel_; }
  QSize sizeHint() const override;

Q_SIGNALS:
  void spellRequested(unsigned spellId);
  void spellInspectRequested(unsigned spellId);
  void targetingCancelled();
  void focusWizardRequested();

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;

private:
  enum class TalismanDisplayMode { full, compact, ultraCompact };

  void updateManaSourceElision();
  void updateRivalsAndTalismansLayout();
  void rebuildTalismans(const std::vector<HudTalismanSlot> &talismans);
  void syncSpells(const std::vector<HudSpellSlot> &spells,
                  bool playing,
                  std::optional<unsigned> aimingSpellId,
                  std::optional<unsigned> tutorialHighlightSpellId = std::nullopt);

  QPushButton *wizardFocusButton_ = nullptr;
  QProgressBar *healthBar_ = nullptr;
  QLabel *healthValue_ = nullptr;
  ManaPreviewBar *manaBar_ = nullptr;
  QLabel *manaValue_ = nullptr;
  QWidget *rivalsTalismansRow_ = nullptr;
  QLabel *enemyHealthLabel_ = nullptr;
  QLabel *controlLimitLabel_ = nullptr;
  QLabel *alignmentLabel_ = nullptr;
  QStackedWidget *statusStack_ = nullptr;
  QWidget *statusEmptyPage_ = nullptr;
  QWidget *windupContainer_ = nullptr;
  QLabel *windupLabel_ = nullptr;
  QProgressBar *windupBar_ = nullptr;
  QLabel *manaSourceLabel_ = nullptr;
  QWidget *talismanContainer_ = nullptr;
  QHBoxLayout *talismanLayout_ = nullptr;
  QScrollArea *spellScroll_ = nullptr;
  QWidget *spellContainer_ = nullptr;
  QHBoxLayout *spellLayout_ = nullptr;

  QMap<unsigned, QPushButton *> spellButtons_;
  std::vector<HudSpellSlot> lastSpells_;
  std::vector<HudTalismanSlot> lastTalismans_;
  std::vector<QString> lastTalismanKeys_;
  std::optional<unsigned> lastAimingSpellId_;
  qint64 lastWizardIconKey_ = -1;
  QString lastManaSourceKey_;
  QString manaSourceFullText_;
  QString manaSourceCompactText_;
  QString enemyFullText_;
  QString enemyCompactText_;
  bool hasEnemyReadout_ = false;
  TalismanDisplayMode talismanMode_ = TalismanDisplayMode::full;
  int talismanMaxChipTextWidth_ = 0;
  unsigned lastManaPulseBucket_ = ~0u;
  unsigned lastWizardMana_ = 0u;
  bool compactSpells_ = false;
  bool compactVitals_ = false;
  bool playing_ = true;
};

} // namespace mnm::hud
