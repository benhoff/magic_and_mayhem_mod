#pragma once

#include "hud_snapshot.hpp"
#include <QWidget>
#include <optional>
#include <vector>

class QButtonGroup;
class QHBoxLayout;
class QLabel;
class QPushButton;
class QVBoxLayout;

namespace mnm::hud {

// In-world mission dialogue card overlay with speaker portrait, text, and Skip button.
class DialogueCardWidget final : public QWidget {
  Q_OBJECT

public:
  explicit DialogueCardWidget(QWidget *parent = nullptr);

  void applyDialogue(const std::optional<HudDialogueCard> &card);
  bool hasActiveDialogue() const { return current_.has_value(); }
  bool triggerSkip();

Q_SIGNALS:
  void skipRequested(std::uint32_t sequence, std::uint32_t conversation, std::uint32_t page);

private:
  std::optional<HudDialogueCard> current_;
  QLabel *portraitLabel_ = nullptr;
  QLabel *speakerLabel_ = nullptr;
  QLabel *bodyLabel_ = nullptr;
  QPushButton *skipButton_ = nullptr;
};

// Victory / Defeat banner overlay with semantic handoff actions.
class OutcomeBannerWidget final : public QWidget {
  Q_OBJECT

public:
  explicit OutcomeBannerWidget(QWidget *parent = nullptr);

  void applyOutcome(BattleOutcome outcome, const QString &title, const QString &detail);

Q_SIGNALS:
  void continueRequested();
  void restartRequested();
  void loadRequested();

private:
  QLabel *titleLabel_ = nullptr;
  QLabel *detailLabel_ = nullptr;
  QPushButton *continueButton_ = nullptr;
  QPushButton *restartButton_ = nullptr;
  QPushButton *loadButton_ = nullptr;
};

// Top HUD bar + Objectives/Timer panel + Alert/Feedback readout.
class MissionOverlay final : public QWidget {
  Q_OBJECT

public:
  explicit MissionOverlay(QWidget *parent = nullptr);

  void applySnapshot(const HudSnapshot &snapshot);

  QPushButton *playButton() const { return playButton_; }
  QPushButton *stepButton() const { return stepButton_; }
  QLabel *summaryLabel() const { return summaryLabel_; }
  QLabel *feedbackLabel() const { return feedbackLabel_; }
  QLabel *pauseBadge() const { return pauseBadge_; }
  QWidget *objectivesCard() const { return objectivesCard_; }

  // Allow host apps (e.g. BattleViewer) to embed extra leading controls like Seed / New battle.
  QHBoxLayout *leadingControlsLayout() const { return leadingLayout_; }

Q_SIGNALS:
  void playPauseToggled();
  void stepRequested();
  void speedChanged(double multiplier);
  void restartRequested();
  void saveRequested();
  void loadRequested();

protected:
  void resizeEvent(QResizeEvent *event) override;

private:
  void updateSummaryElision();
  void updateObjectiveElision();
  void rebuildObjectives(const std::vector<HudObjective> &objectives,
                         std::optional<std::uint32_t> missionTimerTicks,
                         const QString &missionTimerLabel);

  QHBoxLayout *leadingLayout_ = nullptr;
  QPushButton *restartButton_ = nullptr;
  QPushButton *playButton_ = nullptr;
  QPushButton *stepButton_ = nullptr;
  QButtonGroup *speedGroup_ = nullptr;
  QPushButton *speedHalf_ = nullptr;
  QPushButton *speedNormal_ = nullptr;
  QPushButton *speedFast_ = nullptr;
  QPushButton *saveButton_ = nullptr;
  QPushButton *loadButton_ = nullptr;
  QLabel *pauseBadge_ = nullptr;
  QLabel *summaryLabel_ = nullptr;
  QLabel *feedbackLabel_ = nullptr;

  QWidget *objectivesCard_ = nullptr;
  QHBoxLayout *objectivesLayout_ = nullptr;
  QLabel *timerLabel_ = nullptr;
  std::vector<QString> lastObjectiveKeys_;
  std::vector<QLabel *> objectiveLabels_;
  std::vector<QString> objectiveFullTexts_;

  bool hasSummaryState_ = false;
  std::uint32_t lastSummaryTick_ = 0;
  unsigned lastSummaryHealth_ = 0;
  unsigned lastSummaryMana_ = 0;
  unsigned lastSummaryMaxMana_ = 0;
  unsigned lastSummaryEnemyHealth_ = 0;
  unsigned lastSummaryEnemyMaxHealth_ = 0;
  unsigned lastSummaryLivingRivals_ = 0;
  unsigned lastSummaryTotalRivals_ = 0;
  unsigned lastSummaryLives_ = 0;
  unsigned lastSummaryMaxLives_ = 0;
  bool lastSummaryPaused_ = false;
  BattleOutcome lastSummaryOutcome_ = BattleOutcome::playing;
  QString fullSummaryText_;
  QString compactSummaryText_;
};

} // namespace mnm::hud
