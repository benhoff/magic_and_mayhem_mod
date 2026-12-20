#pragma once

#include "hud_snapshot.hpp"
#include <QMap>
#include <QWidget>
#include <optional>
#include <vector>

class QHBoxLayout;
class QLabel;
class QProgressBar;
class QPushButton;
class QScrollArea;

namespace mnm::hud {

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

Q_SIGNALS:
  void spellRequested(unsigned spellId);
  void targetingCancelled();
  void focusWizardRequested();

private:
  void rebuildTalismans(const std::vector<HudTalismanSlot> &talismans);
  void syncSpells(const std::vector<HudSpellSlot> &spells,
                  bool playing,
                  std::optional<unsigned> aimingSpellId);

  QPushButton *wizardFocusButton_ = nullptr;
  QProgressBar *healthBar_ = nullptr;
  QLabel *healthValue_ = nullptr;
  QProgressBar *manaBar_ = nullptr;
  QLabel *manaValue_ = nullptr;
  QLabel *enemyHealthLabel_ = nullptr;
  QLabel *controlLimitLabel_ = nullptr;
  QLabel *alignmentLabel_ = nullptr;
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
  std::vector<QString> lastTalismanKeys_;
  std::optional<unsigned> lastAimingSpellId_;
  bool playing_ = true;
};

} // namespace mnm::hud
