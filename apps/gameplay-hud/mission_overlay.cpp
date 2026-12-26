#include "mission_overlay.hpp"
#include <QButtonGroup>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QResizeEvent>
#include <QVBoxLayout>
#include <cmath>

namespace mnm::hud {
namespace {

QString formatTicksAsClock(std::uint32_t ticks) {
  // 20 Hz simulation cadence (50 ms/tick).
  const std::uint32_t totalSeconds = ticks / 20u;
  const std::uint32_t mins = totalSeconds / 60u;
  const std::uint32_t secs = totalSeconds % 60u;
  return QStringLiteral("%1:%2 (%3t)")
      .arg(mins, 2, 10, QLatin1Char('0'))
      .arg(secs, 2, 10, QLatin1Char('0'))
      .arg(ticks);
}

QString formatTicksAsShortClock(std::uint32_t ticks) {
  // 20 Hz simulation cadence (50 ms/tick), rounded up to whole seconds for countdown readability.
  const std::uint32_t totalSeconds = (ticks + 19u) / 20u;
  const std::uint32_t mins = totalSeconds / 60u;
  const std::uint32_t secs = totalSeconds % 60u;
  return QStringLiteral("%1:%2")
      .arg(mins, 2, 10, QLatin1Char('0'))
      .arg(secs, 2, 10, QLatin1Char('0'));
}

QString alertStyle(AlertSeverity severity) {
  switch (severity) {
  case AlertSeverity::victory:
    return QStringLiteral("background:#153022; color:#a4f5c4; border:1px solid #48b878; "
                          "border-radius:3px; padding:1px 8px; font-weight:700;");
  case AlertSeverity::defeat:
  case AlertSeverity::critical:
    return QStringLiteral("background:#33161a; color:#ff9e94; border:1px solid #c94e5a; "
                          "border-radius:3px; padding:1px 8px; font-weight:700;");
  case AlertSeverity::warning:
    return QStringLiteral("background:#332814; color:#ffdf8c; border:1px solid #c79a42; "
                          "border-radius:3px; padding:1px 8px; font-weight:600;");
  case AlertSeverity::info:
  default:
    return QStringLiteral("background:#141d2b; color:#d7e1ef; border:1px solid #35455e; "
                          "border-radius:3px; padding:1px 8px;");
  }
}

} // namespace

DialogueCardWidget::DialogueCardWidget(QWidget *parent) : QWidget(parent) {
  setObjectName(QStringLiteral("hudDialogueCard"));
  setAccessibleName(QStringLiteral("Mission dialogue card"));
  setStyleSheet(QStringLiteral(
      "QWidget#hudDialogueCard { background:rgba(16, 20, 30, 238); "
      "border:2px solid #c8a45c; border-radius:6px; }"));

  auto *row = new QHBoxLayout(this);
  row->setContentsMargins(10, 8, 10, 8);
  row->setSpacing(10);

  portraitLabel_ = new QLabel;
  portraitLabel_->setObjectName(QStringLiteral("hudDialoguePortrait"));
  portraitLabel_->setFixedSize(56, 56);
  portraitLabel_->setAlignment(Qt::AlignCenter);
  portraitLabel_->setStyleSheet(QStringLiteral(
      "background:#111622; color:#ffe086; border:1px solid #8a6f3d; border-radius:4px; "
      "font-weight:700; font-size:15px;"));
  row->addWidget(portraitLabel_);

  auto *textCol = new QVBoxLayout;
  textCol->setSpacing(3);

  speakerLabel_ = new QLabel;
  speakerLabel_->setObjectName(QStringLiteral("hudDialogueSpeaker"));
  speakerLabel_->setStyleSheet(QStringLiteral("color:#ffe086; font-weight:700; font-size:13px;"));
  textCol->addWidget(speakerLabel_);

  bodyLabel_ = new QLabel;
  bodyLabel_->setObjectName(QStringLiteral("hudDialogueBody"));
  bodyLabel_->setWordWrap(true);
  bodyLabel_->setStyleSheet(QStringLiteral("color:#f2ead8; font-size:12px;"));
  textCol->addWidget(bodyLabel_);

  row->addLayout(textCol, 1);

  skipButton_ = new QPushButton(QStringLiteral("Skip"));
  skipButton_->setObjectName(QStringLiteral("hudDialogueSkip"));
  skipButton_->setFocusPolicy(Qt::NoFocus);
  skipButton_->setStyleSheet(QStringLiteral(
      "QPushButton { background:#27354c; color:#fff4cf; border:1px solid #c8a45c; "
      "border-radius:4px; padding:5px 12px; font-weight:700; }"
      "QPushButton:hover { background:#354a69; }"));
  connect(skipButton_, &QPushButton::clicked, this, [this] { triggerSkip(); });
  row->addWidget(skipButton_, 0, Qt::AlignBottom);

  hide();
}

void DialogueCardWidget::applyDialogue(const std::optional<HudDialogueCard> &card) {
  current_ = card;
  if (!card) {
    hide();
    return;
  }
  speakerLabel_->setText(card->speaker.isEmpty() ? QStringLiteral("Messenger") : card->speaker);
  bodyLabel_->setText(card->text);
  if (!card->portrait.isNull()) {
    portraitLabel_->setText(QString());
    portraitLabel_->setPixmap(QPixmap::fromImage(
        card->portrait.scaled(54, 54, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation)));
  } else {
    portraitLabel_->setPixmap(QPixmap());
    portraitLabel_->setText(speakerLabel_->text().left(2).toUpper());
  }
  skipButton_->setVisible(card->canSkip);
  skipButton_->setEnabled(card->canSkip);
  show();
  raise();
}

bool DialogueCardWidget::triggerSkip() {
  if (!current_ || !current_->canSkip)
    return false;
  const auto card = *current_;
  Q_EMIT skipRequested(card.sequence, card.conversation, card.page);
  return true;
}

OutcomeBannerWidget::OutcomeBannerWidget(QWidget *parent) : QWidget(parent) {
  setObjectName(QStringLiteral("hudOutcomeBanner"));
  setAccessibleName(QStringLiteral("Battle outcome banner"));

  auto *col = new QVBoxLayout(this);
  col->setContentsMargins(20, 14, 20, 14);
  col->setSpacing(8);

  titleLabel_ = new QLabel;
  titleLabel_->setObjectName(QStringLiteral("hudOutcomeTitle"));
  titleLabel_->setAlignment(Qt::AlignCenter);
  col->addWidget(titleLabel_);

  detailLabel_ = new QLabel;
  detailLabel_->setObjectName(QStringLiteral("hudOutcomeDetail"));
  detailLabel_->setAlignment(Qt::AlignCenter);
  detailLabel_->setWordWrap(true);
  detailLabel_->setStyleSheet(QStringLiteral("color:#e9e1cc; font-size:13px;"));
  col->addWidget(detailLabel_);

  auto *actions = new QHBoxLayout;
  actions->setSpacing(8);
  actions->addStretch();

  auto makeAction = [&](const char *text, const char *objName, auto handler) {
    auto *btn = new QPushButton(QString::fromLatin1(text));
    btn->setObjectName(QString::fromLatin1(objName));
    btn->setFocusPolicy(Qt::NoFocus);
    btn->setStyleSheet(QStringLiteral(
        "QPushButton { background:#24344c; color:#fff5d4; border:1px solid #c8a45c; "
        "border-radius:4px; padding:5px 14px; font-weight:700; }"
        "QPushButton:hover { background:#324869; }"));
    connect(btn, &QPushButton::clicked, this, handler);
    actions->addWidget(btn);
    return btn;
  };

  continueButton_ =
      makeAction("Continue", "hudOutcomeContinue", [this] { Q_EMIT continueRequested(); });
  restartButton_ =
      makeAction("Restart Battle", "hudOutcomeRestart", [this] { Q_EMIT restartRequested(); });
  loadButton_ = makeAction("Load Save", "hudOutcomeLoad", [this] { Q_EMIT loadRequested(); });
  actions->addStretch();
  col->addLayout(actions);

  hide();
}

void OutcomeBannerWidget::applyOutcome(BattleOutcome outcome,
                                       const QString &title,
                                       const QString &detail) {
  if (outcome == BattleOutcome::playing) {
    hide();
    return;
  }
  const bool victory = outcome == BattleOutcome::victory;
  setStyleSheet(victory ? QStringLiteral(
                              "QWidget#hudOutcomeBanner { background:rgba(16, 36, 26, 240); "
                              "border:2px solid #5bd48a; border-radius:8px; }")
                        : QStringLiteral(
                              "QWidget#hudOutcomeBanner { background:rgba(42, 16, 20, 240); "
                              "border:2px solid #e05a65; border-radius:8px; }"));
  titleLabel_->setText(title.isEmpty() ? (victory ? QStringLiteral("VICTORY") : QStringLiteral("DEFEAT"))
                                       : title);
  titleLabel_->setStyleSheet(
      QStringLiteral("color:%1; font-size:20px; font-weight:800; letter-spacing:1px;")
          .arg(victory ? QStringLiteral("#8ef2b8") : QStringLiteral("#ff8a82")));
  detailLabel_->setText(
      detail.isEmpty() ? (victory ? QStringLiteral("The enemy wizard has fallen.")
                                  : QStringLiteral("Your wizard has fallen."))
                       : detail);
  show();
  raise();
}

MissionOverlay::MissionOverlay(QWidget *parent) : QWidget(parent) {
  setObjectName(QStringLiteral("hudMissionOverlay"));
  setAccessibleName(QStringLiteral("Mission controls and status bar"));
  setAttribute(Qt::WA_StyledBackground, true);
  setStyleSheet(QStringLiteral(
      "QWidget#hudMissionOverlay { background:#0d121b; }"
      "QWidget#hudMissionOverlay QPushButton { background:#1a2433; color:#efe6cf; "
      "border:1px solid #4a5a72; border-radius:3px; padding:2px 4px; font-size:11px; font-weight:600; }"
      "QWidget#hudMissionOverlay QPushButton:checked { background:#2a405c; color:#fff4cf; "
      "border:1px solid #ffe086; }"
      "QWidget#hudMissionOverlay QPushButton:hover { background:#25354b; }"
      "QWidget#hudMissionOverlay QPushButton:disabled { background:#141a24; color:#646e7d; "
      "border:1px solid #2b3340; }"));

  auto *root = new QVBoxLayout(this);
  root->setContentsMargins(4, 2, 4, 2);
  root->setSpacing(2);

  auto *topRow = new QHBoxLayout;
  topRow->setSpacing(3);

  leadingLayout_ = new QHBoxLayout;
  leadingLayout_->setContentsMargins(0, 0, 0, 0);
  leadingLayout_->setSpacing(3);
  topRow->addLayout(leadingLayout_);

  auto makeButton = [&](const char *text, const char *objName, auto handler, bool checkable = false) {
    auto *btn = new QPushButton(QString::fromLatin1(text));
    btn->setObjectName(QString::fromLatin1(objName));
    btn->setFocusPolicy(Qt::NoFocus);
    btn->setCheckable(checkable);
    connect(btn, &QPushButton::clicked, this, handler);
    topRow->addWidget(btn);
    return btn;
  };

  restartButton_ = makeButton("Restart", "Restart", [this] { Q_EMIT restartRequested(); });
  playButton_ = makeButton("Play", "Play", [this] { Q_EMIT playPauseToggled(); });
  stepButton_ = makeButton("Step", "Step", [this] { Q_EMIT stepRequested(); });

  speedGroup_ = new QButtonGroup(this);
  speedGroup_->setExclusive(true);
  speedHalf_ = makeButton("0.5x", "hudSpeedHalf", [this] { Q_EMIT speedChanged(0.5); }, true);
  speedNormal_ = makeButton("1x", "hudSpeedNormal", [this] { Q_EMIT speedChanged(1.0); }, true);
  speedFast_ = makeButton("2x", "hudSpeedFast", [this] { Q_EMIT speedChanged(2.0); }, true);
  for (auto *b : {speedHalf_, speedNormal_, speedFast_})
    speedGroup_->addButton(b);
  speedNormal_->setChecked(true);

  saveButton_ = makeButton("Save", "Save", [this] { Q_EMIT saveRequested(); });
  loadButton_ = makeButton("Load", "Load", [this] { Q_EMIT loadRequested(); });

  pauseBadge_ = new QLabel(QStringLiteral("PAUSED"));
  pauseBadge_->setObjectName(QStringLiteral("hudPauseBadge"));
  pauseBadge_->setStyleSheet(QStringLiteral(
      "background:#3a2c14; color:#ffe086; border:1px solid #c8a45c; border-radius:3px; "
      "padding:2px 6px; font-size:11px; font-weight:700;"));
  topRow->addWidget(pauseBadge_);

  topRow->addStretch();

  summaryLabel_ = new QLabel;
  summaryLabel_->setObjectName(QStringLiteral("summary"));
  summaryLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  summaryLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  summaryLabel_->setMinimumWidth(0);
  // Do NOT set Qt::WA_OpaquePaintEvent on a stylesheet QLabel: Qt skips erasing
  // its backing store on resize, leaving raw uninitialized pixels behind the text.
  summaryLabel_->setStyleSheet(
      QStringLiteral("background:#0d121b; color:#e9e2ce; font-weight:600; font-size:12px;"));
  topRow->addWidget(summaryLabel_, 1);

  root->addLayout(topRow);

  // Objectives card (compact single-row strip, shown whenever objectives or timer are supplied).
  objectivesCard_ = new QWidget;
  objectivesCard_->setObjectName(QStringLiteral("hudObjectivesCard"));
  objectivesCard_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  objectivesCard_->setStyleSheet(QStringLiteral(
      "QWidget#hudObjectivesCard { background:#131b29; border:1px solid #48566d; border-radius:4px; }"));
  objectivesLayout_ = new QHBoxLayout(objectivesCard_);
  objectivesLayout_->setContentsMargins(6, 2, 6, 2);
  objectivesLayout_->setSpacing(10);

  timerLabel_ = new QLabel;
  timerLabel_->setObjectName(QStringLiteral("hudMissionTimer"));
  timerLabel_->setStyleSheet(QStringLiteral("color:#9ad4ff; font-size:11px; font-weight:700;"));
  objectivesLayout_->addWidget(timerLabel_);
  objectivesCard_->hide();
  root->addWidget(objectivesCard_);

  // Alert / feedback strip (fixed height + ignored horizontal policy so feedback text
  // changes never shift the viewport or push the window wider).
  feedbackLabel_ = new QLabel;
  feedbackLabel_->setObjectName(QStringLiteral("feedback"));
  feedbackLabel_->setTextFormat(Qt::PlainText);
  feedbackLabel_->setFixedHeight(22);
  feedbackLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  feedbackLabel_->setStyleSheet(alertStyle(AlertSeverity::info));
  root->addWidget(feedbackLabel_);
}

void MissionOverlay::resizeEvent(QResizeEvent *event) {
  QWidget::resizeEvent(event);
  updateSummaryElision();
  updateObjectiveElision();
}

void MissionOverlay::updateSummaryElision() {
  if (!summaryLabel_ || fullSummaryText_.isEmpty())
    return;
  const int avail = summaryLabel_->width() - 4;
  if (avail <= 0) {
    if (isVisible() && width() > 0 && width() < 760) {
      if (!summaryLabel_->text().isEmpty())
        summaryLabel_->setText(QString());
      return;
    }
    if (summaryLabel_->text() != fullSummaryText_)
      summaryLabel_->setText(fullSummaryText_);
    return;
  }
  if (avail < 20) {
    if (!summaryLabel_->text().isEmpty())
      summaryLabel_->setText(QString());
    return;
  }
  const QFontMetrics fm(summaryLabel_->font());
  QString chosen = fullSummaryText_;
  if (fm.horizontalAdvance(chosen) > avail) {
    chosen = compactSummaryText_;
    if (fm.horizontalAdvance(chosen) > avail) {
      const QString tiny = QStringLiteral("T%1").arg(lastSummaryTick_);
      chosen = (fm.horizontalAdvance(tiny) <= avail)
                   ? tiny
                   : fm.elidedText(tiny, Qt::ElideRight, avail);
    }
  }
  if (summaryLabel_->text() != chosen)
    summaryLabel_->setText(chosen);
}

void MissionOverlay::applySnapshot(const HudSnapshot &snapshot) {
  const bool playing = snapshot.outcome == BattleOutcome::playing;
  if (playButton_->isEnabled() != playing)
    playButton_->setEnabled(playing);
  const QString playText = snapshot.paused ? QStringLiteral("Play") : QStringLiteral("Pause");
  if (playButton_->text() != playText)
    playButton_->setText(playText);
  const bool stepEnabled = playing && snapshot.paused;
  if (stepButton_->isEnabled() != stepEnabled)
    stepButton_->setEnabled(stepEnabled);

  QString badgeText;
  QString badgeStyle;
  if (!playing) {
    badgeText = snapshot.outcome == BattleOutcome::victory ? QStringLiteral("VICTORY")
                                                           : QStringLiteral("DEFEAT");
    badgeStyle =
        snapshot.outcome == BattleOutcome::victory
            ? QStringLiteral("background:#153322; color:#8ef2b8; border:1px solid #5bd48a; "
                             "border-radius:3px; padding:2px 6px; font-size:11px; font-weight:700;")
            : QStringLiteral("background:#38161a; color:#ff8a82; border:1px solid #e05a65; "
                             "border-radius:3px; padding:2px 6px; font-size:11px; font-weight:700;");
  } else if (snapshot.paused) {
    badgeText = QStringLiteral("PAUSED");
    badgeStyle = QStringLiteral(
        "background:#3a2c14; color:#ffe086; border:1px solid #c8a45c; border-radius:3px; "
        "padding:2px 6px; font-size:11px; font-weight:700;");
  } else {
    badgeText = QStringLiteral("LIVE %1x").arg(snapshot.speedMultiplier, 0, 'g', 2);
    badgeStyle = QStringLiteral(
        "background:#163024; color:#7ce8a6; border:1px solid #48b878; border-radius:3px; "
        "padding:2px 6px; font-size:11px; font-weight:700;");
  }
  if (pauseBadge_->text() != badgeText)
    pauseBadge_->setText(badgeText);
  if (pauseBadge_->styleSheet() != badgeStyle)
    pauseBadge_->setStyleSheet(badgeStyle);

  const bool halfChecked = std::abs(snapshot.speedMultiplier - 0.5) < 0.1;
  const bool normalChecked = std::abs(snapshot.speedMultiplier - 1.0) < 0.1;
  const bool fastChecked = snapshot.speedMultiplier >= 1.5;
  if (speedHalf_->isChecked() != halfChecked)
    speedHalf_->setChecked(halfChecked);
  if (speedNormal_->isChecked() != normalChecked)
    speedNormal_->setChecked(normalChecked);
  if (speedFast_->isChecked() != fastChecked)
    speedFast_->setChecked(fastChecked);

  // Avoid dirtying the top-right summary label 20 times/sec purely for the live
  // tick counter: when combined with bottom-left minimap updates, Qt's software
  // backing store expands its upload bounding rect across the full window.
  // Always refresh immediately when vitals/pause/outcome change or when paused,
  // and refresh the live tick counter at ~1 Hz (every 20 ticks).
  unsigned livingRivals = 0u;
  unsigned totalRivals = 0u;
  for (const auto &r : snapshot.wizard.rivals) {
    if (r.faction == Faction::enemy) {
      ++totalRivals;
      if (r.alive && r.health > 0u)
        ++livingRivals;
    }
  }
  const unsigned livesVal = snapshot.wizard.remainingLives.value_or(0u);
  const unsigned maxLivesVal = snapshot.wizard.maxLives.value_or(0u);

  const bool vitalsChanged =
      !hasSummaryState_ ||
      lastSummaryHealth_ != snapshot.wizard.health ||
      lastSummaryMana_ != snapshot.wizard.mana ||
      lastSummaryMaxMana_ != snapshot.wizard.maxMana ||
      lastSummaryEnemyHealth_ != snapshot.wizard.enemyWizardHealth ||
      lastSummaryEnemyMaxHealth_ != snapshot.wizard.enemyWizardMaxHealth ||
      lastSummaryLivingRivals_ != livingRivals ||
      lastSummaryTotalRivals_ != totalRivals ||
      lastSummaryLives_ != livesVal ||
      lastSummaryMaxLives_ != maxLivesVal ||
      lastSummaryPaused_ != snapshot.paused ||
      lastSummaryOutcome_ != snapshot.outcome;
  const bool tickDue =
      snapshot.paused || !playing ||
      snapshot.tick < lastSummaryTick_ ||
      (snapshot.tick - lastSummaryTick_) >= 20u;
  if (vitalsChanged || tickDue) {
    const bool showEnemy =
        snapshot.wizard.enemyWizardMaxHealth > 0u || snapshot.wizard.enemyWizardHealth > 0u;
    const bool showLives = maxLivesVal > 1u;
    QString full = QStringLiteral("Tick %1  •  Wizard %2 HP  •  Mana %3/%4")
                       .arg(snapshot.tick)
                       .arg(snapshot.wizard.health)
                       .arg(snapshot.wizard.mana)
                       .arg(snapshot.wizard.maxMana);
    QString compact = QStringLiteral("T%1 • HP %2 • M %3/%4")
                          .arg(snapshot.tick)
                          .arg(snapshot.wizard.health)
                          .arg(snapshot.wizard.mana)
                          .arg(snapshot.wizard.maxMana);
    if (showLives) {
      full += QStringLiteral("  •  Lives %1").arg(livesVal);
      compact += QStringLiteral(" • L%1").arg(livesVal);
    }
    if (totalRivals > 1u) {
      full += QStringLiteral("  •  Rivals %1/%2").arg(livingRivals).arg(totalRivals);
      compact += QStringLiteral(" • R %1/%2").arg(livingRivals).arg(totalRivals);
    } else if (showEnemy) {
      full += QStringLiteral("  •  Enemy %1 HP").arg(snapshot.wizard.enemyWizardHealth);
      compact += QStringLiteral(" • E %1").arg(snapshot.wizard.enemyWizardHealth);
    }
    fullSummaryText_ = std::move(full);
    compactSummaryText_ = std::move(compact);
    summaryLabel_->setToolTip(fullSummaryText_);
    updateSummaryElision();
    hasSummaryState_ = true;
    lastSummaryTick_ = snapshot.tick;
    lastSummaryHealth_ = snapshot.wizard.health;
    lastSummaryMana_ = snapshot.wizard.mana;
    lastSummaryMaxMana_ = snapshot.wizard.maxMana;
    lastSummaryEnemyHealth_ = snapshot.wizard.enemyWizardHealth;
    lastSummaryEnemyMaxHealth_ = snapshot.wizard.enemyWizardMaxHealth;
    lastSummaryLivingRivals_ = livingRivals;
    lastSummaryTotalRivals_ = totalRivals;
    lastSummaryLives_ = livesVal;
    lastSummaryMaxLives_ = maxLivesVal;
    lastSummaryPaused_ = snapshot.paused;
    lastSummaryOutcome_ = snapshot.outcome;
  }

  rebuildObjectives(snapshot.objectives, snapshot.missionTimerTicks, snapshot.missionTimerLabel);

  if (snapshot.activeAlert && !snapshot.activeAlert->text.isEmpty()) {
    const QString fStyle = alertStyle(snapshot.activeAlert->severity);
    if (feedbackLabel_->styleSheet() != fStyle)
      feedbackLabel_->setStyleSheet(fStyle);
    if (feedbackLabel_->text() != snapshot.activeAlert->text)
      feedbackLabel_->setText(snapshot.activeAlert->text);
  } else {
    const AlertSeverity sev = snapshot.outcome == BattleOutcome::victory ? AlertSeverity::victory
                              : snapshot.outcome == BattleOutcome::defeat ? AlertSeverity::defeat
                                                                          : AlertSeverity::info;
    const QString fStyle = alertStyle(sev);
    if (feedbackLabel_->styleSheet() != fStyle)
      feedbackLabel_->setStyleSheet(fStyle);
    if (feedbackLabel_->text() != snapshot.feedbackMessage)
      feedbackLabel_->setText(snapshot.feedbackMessage);
  }
}

void MissionOverlay::updateObjectiveElision() {
  if (objectiveLabels_.empty() || objectiveLabels_.size() != objectiveFullTexts_.size())
    return;
  const int cardW = objectivesCard_ ? objectivesCard_->width() : 0;
  if (cardW <= 80) {
    for (std::size_t i = 0; i < objectiveLabels_.size(); ++i) {
      if (objectiveLabels_[i]->text() != objectiveFullTexts_[i])
        objectiveLabels_[i]->setText(objectiveFullTexts_[i]);
    }
    return;
  }
  const int n = int(objectiveLabels_.size());
  const int timerUsed =
      (timerLabel_ && !timerLabel_->isHidden()) ? (timerLabel_->sizeHint().width() + 10) : 0;
  const int availW = std::max(40, cardW - 14 - timerUsed - std::max(0, n - 1) * 10);

  std::vector<int> naturalW(std::size_t(n), 0);
  int totalNatural = 0;
  for (int i = 0; i < n; ++i) {
    QFont f = objectiveLabels_[std::size_t(i)]->font();
    f.setPixelSize(11);
    const QFontMetrics fm(f);
    naturalW[std::size_t(i)] = fm.horizontalAdvance(objectiveFullTexts_[std::size_t(i)]) + 6;
    totalNatural += naturalW[std::size_t(i)];
  }
  if (totalNatural <= availW) {
    for (int i = 0; i < n; ++i) {
      if (objectiveLabels_[std::size_t(i)]->text() != objectiveFullTexts_[std::size_t(i)])
        objectiveLabels_[std::size_t(i)]->setText(objectiveFullTexts_[std::size_t(i)]);
    }
    return;
  }

  // Water-filling width budget: keep short objectives intact and elide only the
  // longest overflowing objectives cleanly with a trailing ellipsis.
  std::vector<int> budgets(std::size_t(n), 0);
  std::vector<bool> fixed(std::size_t(n), false);
  int remainingW = availW;
  int remainingCount = n;
  for (int pass = 0; pass < n && remainingCount > 0; ++pass) {
    const int fair = std::max(24, remainingW / remainingCount);
    bool lockedAny = false;
    for (int i = 0; i < n; ++i) {
      if (!fixed[std::size_t(i)] && naturalW[std::size_t(i)] <= fair) {
        budgets[std::size_t(i)] = naturalW[std::size_t(i)];
        fixed[std::size_t(i)] = true;
        remainingW -= naturalW[std::size_t(i)];
        --remainingCount;
        lockedAny = true;
      }
    }
    if (!lockedAny)
      break;
  }
  if (remainingCount > 0) {
    const int share = std::max(24, remainingW / remainingCount);
    for (int i = 0; i < n; ++i) {
      if (!fixed[std::size_t(i)])
        budgets[std::size_t(i)] = share;
    }
  }

  for (int i = 0; i < n; ++i) {
    auto *lbl = objectiveLabels_[std::size_t(i)];
    const QString &full = objectiveFullTexts_[std::size_t(i)];
    QFont f = lbl->font();
    f.setPixelSize(11);
    const QFontMetrics fm(f);
    const QString shown =
        budgets[std::size_t(i)] >= naturalW[std::size_t(i)]
            ? full
            : fm.elidedText(full, Qt::ElideRight, std::max(18, budgets[std::size_t(i)] - 4));
    if (lbl->text() != shown)
      lbl->setText(shown);
  }
}

void MissionOverlay::rebuildObjectives(const std::vector<HudObjective> &objectives,
                                       std::optional<std::uint32_t> missionTimerTicks,
                                       const QString &missionTimerLabel) {
  const bool visible = !objectives.empty() || missionTimerTicks.has_value();
  objectivesCard_->setVisible(visible);
  if (!visible)
    return;

  if (missionTimerTicks) {
    const QString text =
        missionTimerLabel.isEmpty()
            ? QStringLiteral("Mission Timer: %1").arg(formatTicksAsClock(*missionTimerTicks))
            : QStringLiteral("%1: %2")
                  .arg(missionTimerLabel, formatTicksAsShortClock(*missionTimerTicks));
    if (timerLabel_->text() != text)
      timerLabel_->setText(text);
    timerLabel_->setToolTip(
        QStringLiteral("%1: %2")
            .arg(missionTimerLabel.isEmpty() ? QStringLiteral("Mission Timer") : missionTimerLabel,
                 formatTicksAsClock(*missionTimerTicks)));
    if (timerLabel_->isHidden())
      timerLabel_->show();
  } else if (!timerLabel_->isHidden()) {
    timerLabel_->hide();
  }

  std::vector<QString> keys;
  keys.reserve(objectives.size());
  for (const auto &obj : objectives) {
    keys.push_back(QStringLiteral("%1|%2|%3|%4|%5")
                       .arg(obj.id, obj.text)
                       .arg(obj.completed ? 1 : 0)
                       .arg(obj.failed ? 1 : 0)
                       .arg(obj.remainingTicks.value_or(0)));
  }
  if (keys == lastObjectiveKeys_) {
    updateObjectiveElision();
    return;
  }
  lastObjectiveKeys_ = std::move(keys);
  objectiveLabels_.clear();
  objectiveFullTexts_.clear();

  // Remove old objective rows (index 0 is timerLabel_).
  while (objectivesLayout_->count() > 1) {
    auto *item = objectivesLayout_->takeAt(1);
    if (auto *w = item->widget()) {
      w->hide();
      w->setParent(nullptr);
      w->deleteLater();
    }
    delete item;
  }

  for (const auto &obj : objectives) {
    const QString marker = obj.completed ? QStringLiteral("✓")
                           : obj.failed  ? QStringLiteral("✗")
                                         : QStringLiteral("◆");
    QString line = QStringLiteral("%1  %2").arg(marker, obj.text);
    if (obj.remainingTicks)
      line += QStringLiteral("  [%1]").arg(formatTicksAsClock(*obj.remainingTicks));
    auto *row = new QLabel(line);
    row->setObjectName(QStringLiteral("objective_%1").arg(obj.id));
    row->setToolTip(line);
    row->setMinimumWidth(0);
    row->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
    const QString color = obj.completed ? QStringLiteral("#7ce8a6")
                          : obj.failed  ? QStringLiteral("#ff8a82")
                          : obj.primary ? QStringLiteral("#f2e6c8")
                                        : QStringLiteral("#b4c2d4");
    row->setStyleSheet(QStringLiteral("color:%1; font-size:11px; font-weight:%2;")
                           .arg(color, obj.primary ? QStringLiteral("600") : QStringLiteral("400")));
    objectivesLayout_->addWidget(row);
    objectiveLabels_.push_back(row);
    objectiveFullTexts_.push_back(std::move(line));
  }
  objectivesLayout_->addStretch();
  updateObjectiveElision();
}

} // namespace mnm::hud
