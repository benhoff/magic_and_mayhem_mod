#include "pure_native_battle_internal.hpp"
#include <QApplication>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpressionValidator>
#include <QShortcut>
#include <QSlider>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <utility>

using namespace mnm;
using namespace mnm::scene;
using namespace mnm::shell::battle_detail;

std::optional<mnm::encounter::BattleMode> parseNativeBattleMode(const QString &name) {
  const auto lower = name.trimmed().toLower();
  if (lower == QStringLiteral("standard"))
    return encounter::BattleMode::standard;
  if (lower == QStringLiteral("power") || lower == QStringLiteral("mana"))
    return encounter::BattleMode::power;
  if (lower == QStringLiteral("veterancy"))
    return encounter::BattleMode::veterancy;
  if (lower == QStringLiteral("roster"))
    return encounter::BattleMode::roster;
  return std::nullopt;
}

QString nativeBattleModeName(mnm::encounter::BattleMode mode) {
  switch (mode) {
  case encounter::BattleMode::standard:
    return QStringLiteral("standard");
  case encounter::BattleMode::power:
    return QStringLiteral("power");
  case encounter::BattleMode::veterancy:
    return QStringLiteral("veterancy");
  case encounter::BattleMode::roster:
    return QStringLiteral("roster");
  }
  return QStringLiteral("roster");
}

PureNativeBattleWindow::PureNativeBattleWindow(PureNativeBattleOptions options, QWidget *parent)
    : QWidget(parent),
      options_(std::move(options)),
      install_(options_.assetsRoot),
      mode_(options_.mode),
      commanderEnabled_(options_.commander),
      timer_(new QTimer(this)),
      initTimer_(new QTimer(this)),
      benchmarkTimer_(new QTimer(this)),
      dialogueAnimTimer_(new QTimer(this)),
      statusPulseTimer_(new QTimer(this)),
      idleFeedbackTimer_(new QTimer(this)) {
  statusClock_.start();
  statusPulseTimer_->setInterval(33);
  connect(statusPulseTimer_, &QTimer::timeout, this, [this] {
    const qint64 now = statusClock_.elapsed();
    bool pulsing = false;
    for (const auto &entry : statusOverlayState_.startedMs) {
      if (now - entry.second < 650) {
        pulsing = true;
        break;
      }
    }
    if (viewport_)
      viewport_->update();
    if (!pulsing)
      statusPulseTimer_->stop();
  });
  idleFeedbackTimer_->setSingleShot(true);
  idleFeedbackTimer_->setInterval(2500);
  connect(idleFeedbackTimer_, &QTimer::timeout, this, [this] {
    if (idleCreatureFeedback_) {
      idleCreatureFeedback_->clear();
      idleCreatureFeedback_->hide();
    }
  });
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);

  viewport_ = new GlViewport(this);
  viewport_->setObjectName(QStringLiteral("battlefield"));
  viewport_->setScaling(options_.scaling);
  viewport_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  viewport_->setMinimumSize(320, 200);
  viewport_->frameOverlay = [this](QPainter &painter) {
    if (!session_)
      return;
    if (statusOverlayState_.sessionNonce != frameNonce_) {
      statusOverlayState_.sessionNonce = frameNonce_;
      statusOverlayState_.startedMs.clear();
    }
    statusOverlayState_.nowMs = statusClock_.elapsed();
    statusOverlayState_.cursorScenePos.reset();
    if (viewport_->underMouse()) {
      const QPoint localCursor = viewport_->mapFromGlobal(QCursor::pos());
      if (const auto scenePt = toScenePoint(localCursor))
        statusOverlayState_.cursorScenePos = QPointF(*scenePt);
    }
    paintEncounterOverlays(painter, *session_, members_, mode_, viewport_->imageRect(),
                           creatureTitlesVisible_, &statusOverlayState_);
    if (statusOverlayState_.anyPulsing) {
      if (statusPulseTimer_ && !statusPulseTimer_->isActive())
        statusPulseTimer_->start();
    } else if (statusPulseTimer_ && statusPulseTimer_->isActive()) {
      statusPulseTimer_->stop();
    }
  };

  perfOverlay_ = new QLabel(viewport_);
  perfOverlay_->setObjectName(QStringLiteral("battlePerformanceHud"));
  perfOverlay_->setAttribute(Qt::WA_TransparentForMouseEvents, true);
  perfOverlay_->setTextFormat(Qt::PlainText);
  perfOverlay_->setStyleSheet(QStringLiteral(
      "QLabel#battlePerformanceHud {"
      "  background: rgba(16, 20, 28, 205);"
      "  color: #f3e6c2;"
      "  border: 1px solid rgba(196, 164, 102, 165);"
      "  border-radius: 4px;"
      "  padding: 4px 8px;"
      "  font-family: monospace;"
      "  font-size: 11px;"
      "}"));
  perfOverlay_->hide();

  idleCreaturesButton_ = new QPushButton(QStringLiteral("Idle: 0  (F2)"), viewport_);
  idleCreaturesButton_->setObjectName(QStringLiteral("findIdleCreature"));
  idleCreaturesButton_->setFocusPolicy(Qt::NoFocus);
  idleCreaturesButton_->setCursor(Qt::PointingHandCursor);
  idleCreaturesButton_->setAccessibleName(QStringLiteral("Find next idle creature"));
  idleCreaturesButton_->setToolTip(QStringLiteral(
      "Select and center on the next idle creature (F2 / Tab).\n"
      "Creatures following, guarding or producing mana are excluded."));
  idleCreaturesButton_->setStyleSheet(QStringLiteral(
      "QPushButton {"
      "  color: #fff5d6;"
      "  background: #30251a;"
      "  border: 1px solid #ad915c;"
      "  border-radius: 3px;"
      "  padding: 5px 9px;"
      "}"
      "QPushButton:hover { background: #59442b; }"
      "QPushButton:disabled { color: #b8aa91; }"));
  idleCreaturesButton_->hide();
  connect(idleCreaturesButton_, &QPushButton::clicked, this, [this] {
    action([this] { handleCycleIdleCreature(); });
    if (viewport_)
      viewport_->setFocus(Qt::OtherFocusReason);
  });

  idleCreatureFeedback_ = new QLabel(viewport_);
  idleCreatureFeedback_->setObjectName(QStringLiteral("idleCreatureFeedback"));
  idleCreatureFeedback_->setTextFormat(Qt::PlainText);
  idleCreatureFeedback_->setAttribute(Qt::WA_TransparentForMouseEvents, true);
  idleCreatureFeedback_->setStyleSheet(QStringLiteral(
      "QLabel {"
      "  color: #fff5d6;"
      "  background: rgba(18, 14, 10, 220);"
      "  padding: 3px 6px;"
      "  border-radius: 3px;"
      "}"));
  idleCreatureFeedback_->hide();

  loadingOverlay_ = new QLabel(QStringLiteral("Loading battlefield..."), viewport_);
  loadingOverlay_->setObjectName(QStringLiteral("battleLoadingOverlay"));
  loadingOverlay_->setAttribute(Qt::WA_TransparentForMouseEvents, true);
  loadingOverlay_->setAlignment(Qt::AlignCenter);
  loadingOverlay_->setStyleSheet(QStringLiteral(
      "QLabel#battleLoadingOverlay {"
      "  background: rgba(12, 16, 24, 215);"
      "  color: #f3e4bc;"
      "  border: 1px solid rgba(196, 164, 102, 180);"
      "  border-radius: 6px;"
      "  padding: 10px 20px;"
      "  font-size: 14px;"
      "  font-weight: 700;"
      "}"));
  loadingOverlay_->adjustSize();
  loadingOverlay_->show();

  hud_ = new hud::GameplayHudWidget(viewport_, this);
  layout->addWidget(hud_, 1);

  // Pure-native MNMREP01 replay transport bar (visible only in Replay Viewer mode).
  replayBar_ = new QWidget(this);
  replayBar_->setObjectName(QStringLiteral("replayBar"));
  replayBar_->setStyleSheet(QStringLiteral(
      "QWidget#replayBar { background:#181410; border-top:1px solid #594b34; }"
      "QWidget#replayBar QLabel { color:#e8dec8; font-weight:600; }"
      "QWidget#replayBar QPushButton { background:#2d251b; color:#f2e7cf; "
      "  border:1px solid #6b5a3e; padding:3px 10px; border-radius:3px; }"
      "QWidget#replayBar QPushButton:hover { background:#3c3123; }"));
  auto *replayLayout = new QHBoxLayout(replayBar_);
  replayLayout->setContentsMargins(10, 6, 10, 6);
  replayLayout->setSpacing(8);

  replayPlayPause_ = new QPushButton(QStringLiteral("Play"), replayBar_);
  replayPlayPause_->setObjectName(QStringLiteral("replayPlayPause"));
  replayPlayPause_->setFocusPolicy(Qt::NoFocus);
  connect(replayPlayPause_, &QPushButton::clicked, this,
          [this] { action([this] { togglePlayPause(); }); });
  replayLayout->addWidget(replayPlayPause_);

  replayStepButton_ = new QPushButton(QStringLiteral("Step +1"), replayBar_);
  replayStepButton_->setObjectName(QStringLiteral("replayStepButton"));
  replayStepButton_->setFocusPolicy(Qt::NoFocus);
  connect(replayStepButton_, &QPushButton::clicked, this, [this] {
    action([this] {
      pause();
      stepSession();
    });
  });
  replayLayout->addWidget(replayStepButton_);

  replayRestartButton_ = new QPushButton(QStringLiteral("Restart"), replayBar_);
  replayRestartButton_->setObjectName(QStringLiteral("replayRestartButton"));
  replayRestartButton_->setFocusPolicy(Qt::NoFocus);
  connect(replayRestartButton_, &QPushButton::clicked, this, [this] {
    pause();
    seekReplayTo(0u);
  });
  replayLayout->addWidget(replayRestartButton_);

  replayScrubber_ = new QSlider(Qt::Horizontal, replayBar_);
  replayScrubber_->setObjectName(QStringLiteral("replayScrubber"));
  replayScrubber_->setFocusPolicy(Qt::NoFocus);
  replayScrubber_->setRange(0, 0);
  connect(replayScrubber_, &QSlider::sliderPressed, this, [this] { pause(); });
  connect(replayScrubber_, &QSlider::sliderReleased, this, [this] {
    if (!updatingReplayScrubber_ && isReplayMode())
      seekReplayTo(std::uint32_t(std::max(0, replayScrubber_->value())));
  });
  connect(replayScrubber_, &QSlider::valueChanged, this, [this](int val) {
    if (!updatingReplayScrubber_ && isReplayMode() && !replayScrubber_->isSliderDown())
      seekReplayTo(std::uint32_t(std::max(0, val)));
  });
  replayLayout->addWidget(replayScrubber_, 1);

  replayTickLabel_ = new QLabel(QStringLiteral("Tick 0 / 0 (0:00 / 0:00)"), replayBar_);
  replayTickLabel_->setObjectName(QStringLiteral("replayTickLabel"));
  replayLayout->addWidget(replayTickLabel_);

  replaySpeedCombo_ = new QComboBox(replayBar_);
  replaySpeedCombo_->setObjectName(QStringLiteral("replaySpeedCombo"));
  replaySpeedCombo_->setFocusPolicy(Qt::ClickFocus);
  replaySpeedCombo_->addItem(QStringLiteral("0.5x"), 0.5);
  replaySpeedCombo_->addItem(QStringLiteral("1x"), 1.0);
  replaySpeedCombo_->addItem(QStringLiteral("2x"), 2.0);
  replaySpeedCombo_->addItem(QStringLiteral("4x"), 4.0);
  replaySpeedCombo_->setCurrentIndex(1);
  connect(replaySpeedCombo_, qOverload<int>(&QComboBox::activated), this, [this](int idx) {
    if (idx >= 0)
      setSpeed(replaySpeedCombo_->itemData(idx).toDouble());
  });
  replayLayout->addWidget(replaySpeedCombo_);

  replayVerifyLabel_ = new QLabel(QStringLiteral("Replay"), replayBar_);
  replayVerifyLabel_->setObjectName(QStringLiteral("replayVerifyLabel"));
  replayLayout->addWidget(replayVerifyLabel_);

  replayLoadButton_ = new QPushButton(QStringLiteral("Open Replay..."), replayBar_);
  replayLoadButton_->setObjectName(QStringLiteral("replayLoadButton"));
  replayLoadButton_->setFocusPolicy(Qt::NoFocus);
  connect(replayLoadButton_, &QPushButton::clicked, this, [this] { promptLoadReplay(); });
  replayLayout->addWidget(replayLoadButton_);

  replayBar_->setVisible(false);
  layout->addWidget(replayBar_);

  const QString installQt = QString::fromStdString(install_.string());
  hudAssets_.load(installQt);

  dialogueCard_ = new NativeDialogueCardWidget(viewport_);
  dialogueCard_->loadAssets(installQt);
  viewport_->installEventFilter(this);
  connect(dialogueCard_, &NativeDialogueCardWidget::advanceRequested, this,
          [this](std::uint32_t) {
            if (nativeDialogue_ && nativeDialogue_->active) {
              clearDialogueCard();
              return;
            }
            (void)acknowledgeActiveMissionDialogue();
          });
  connect(dialogueCard_, &NativeDialogueCardWidget::skipRequested, this,
          [this] {
            if (nativeDialogue_ && nativeDialogue_->active) {
              clearDialogueCard();
              return;
            }
            (void)acknowledgeActiveMissionDialogue();
          });

  confirmModal_ = new NativeConfirmModal(this);
  confirmModal_->loadAssets(installQt);
  connect(confirmModal_, &NativeConfirmModal::answerRequested, this,
          [this](std::uint32_t answer, std::uint32_t seq) {
            if (seq != confirmModalSeq_)
              return;
            auto cb = std::move(pendingConfirmYes_);
            pendingConfirmYes_ = {};
            const bool shouldResume = resumeAfterConfirm_;
            resumeAfterConfirm_ = false;
            confirmModal_->clearModal();
            syncRouterSuspension();
            if (answer == 0u && cb) {
              cb();
            } else if (shouldResume && canAutoResumeBattle()) {
              startRenderLoop();
              if (viewport_)
                viewport_->setFocus();
              refreshHudOnly();
            }
          });

  if (options_.initialPreferences)
    preferences_ = *options_.initialPreferences;
  if (options_.initialNativeOptions) {
    nativeOptions_ = *options_.initialNativeOptions;
  } else {
    nativeOptions_.scaling =
        PreferencesWidget::Scaling(std::clamp(int(options_.scaling), 0, 2));
    nativeOptions_.fullscreen = options_.fullscreen;
  }
  creatureTitlesVisible_ = options_.creatureTitlesVisible;

  // Realm/scenario picker, legacy mode selector, Seed, New battle, and Audio toggle.
  auto *leading = hud_->missionOverlay()->leadingControlsLayout();

  scenarios_ = mnm::shell::discoverPureNativeScenarios(install_);
  if (options_.realmScenario && !options_.realmScenario->empty()) {
    activeScenario_ = mnm::shell::findPureNativeScenario(scenarios_, *options_.realmScenario);
    if (!activeScenario_) {
      throw std::invalid_argument("Unknown or unavailable realm scenario: " +
                                  *options_.realmScenario);
    }
    if (!activeScenario_->isRealmBattle)
      mode_ = activeScenario_->legacyMode;
  }

  auto *realmLabel = new QLabel(QStringLiteral("Realm"));
  realmLabel->setStyleSheet(QStringLiteral("color:#cfc6b0; font-weight:600;"));
  leading->addWidget(realmLabel);

  scenarioCombo_ = new QComboBox;
  scenarioCombo_->setObjectName(QStringLiteral("scenarioSelector"));
  scenarioCombo_->setFocusPolicy(Qt::ClickFocus);
  scenarioCombo_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  scenarioCombo_->setMinimumContentsLength(6);
  scenarioCombo_->setMaximumWidth(260);
  scenarioCombo_->setToolTip(QStringLiteral("Choose an installed realm battle or legacy 32x32 mode."));
  for (const auto &sc : scenarios_)
    scenarioCombo_->addItem(QString::fromStdString(sc.displayName),
                            QString::fromStdString(sc.id));
  connect(scenarioCombo_, qOverload<int>(&QComboBox::activated), this, [this](int idx) {
    if (idx < 0 || std::size_t(idx) >= scenarios_.size())
      return;
    action([this, idx] {
      options_.mission.enabled = false;
      activeScenario_ = scenarios_[std::size_t(idx)];
      if (!activeScenario_->isRealmBattle)
        mode_ = activeScenario_->legacyMode;
      bool ok = false;
      const auto value = seed_->text().toUInt(&ok);
      start({}, ok ? value : options_.seed);
    });
  });
  leading->addWidget(scenarioCombo_);

  auto *modeLabel = new QLabel(QStringLiteral("Mode"));
  modeLabel->setStyleSheet(QStringLiteral("color:#cfc6b0; font-weight:600;"));
  leading->addWidget(modeLabel);

  modeCombo_ = new QComboBox;
  modeCombo_->setObjectName(QStringLiteral("modeSelector"));
  modeCombo_->setFocusPolicy(Qt::ClickFocus);
  modeCombo_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  modeCombo_->setMinimumContentsLength(5);
  modeCombo_->addItems({QStringLiteral("Standard"), QStringLiteral("Power"),
                        QStringLiteral("Veterancy"), QStringLiteral("Roster")});
  modeCombo_->setCurrentIndex(modeComboIndex(mode_));
  connect(modeCombo_, qOverload<int>(&QComboBox::activated), this, [this](int idx) {
    action([this, idx] {
      options_.mission.enabled = false;
      activeScenario_.reset();
      mode_ = modeFromComboIndex(idx);
      bool ok = false;
      const auto value = seed_->text().toUInt(&ok);
      start({}, ok ? value : options_.seed);
    });
  });
  leading->addWidget(modeCombo_);

  auto *seedLabel = new QLabel(QStringLiteral("Seed"));
  seedLabel->setStyleSheet(QStringLiteral("color:#cfc6b0; font-weight:600;"));
  leading->addWidget(seedLabel);

  seed_ = new QLineEdit(QString::number(options_.seed));
  seed_->setObjectName(QStringLiteral("seed"));
  seed_->setFocusPolicy(Qt::ClickFocus);
  seed_->setAccessibleName(QStringLiteral("New battle seed"));
  seed_->setValidator(new QRegularExpressionValidator(QRegularExpression("[0-9]{1,10}"), seed_));
  seed_->setFixedWidth(seed_->fontMetrics().horizontalAdvance(QStringLiteral("0000000000")) + 20);
  seed_->setToolTip(QStringLiteral("New battle uses this seed. Restart repeats the current battle."));
  leading->addWidget(seed_);

  auto *newBattle = new QPushButton(QStringLiteral("New battle"));
  newBattle->setObjectName(QStringLiteral("New battle"));
  newBattle->setFocusPolicy(Qt::NoFocus);
  connect(newBattle, &QPushButton::clicked, this, [this] {
    action([this] {
      bool ok = false;
      const auto value = seed_->text().toUInt(&ok);
      if (!ok)
        throw std::invalid_argument("Enter a seed from 0 to 4294967295");
      start({}, value);
    });
  });
  leading->addWidget(newBattle);

  // Hide sandbox-only scenario/mode/seed controls in campaign missions and embedded
  // campaign battles so the top bar fits cleanly at 800x600 and 1280x720.
  if (options_.campaignEmbedded || options_.mission.enabled) {
    realmLabel->hide();
    scenarioCombo_->hide();
    modeLabel->hide();
    modeCombo_->hide();
    seedLabel->hide();
    seed_->hide();
    newBattle->hide();
  }

  audioToggle_ = new QPushButton(options_.enableAudio ? QStringLiteral("SFX On")
                                                      : QStringLiteral("SFX Off"));
  audioToggle_->setObjectName(QStringLiteral("audioToggle"));
  audioToggle_->setCheckable(true);
  audioToggle_->setChecked(options_.enableAudio);
  audioToggle_->setFocusPolicy(Qt::NoFocus);
  audioToggle_->setToolTip(QStringLiteral("Toggle pure-native WAV sound effects."));
  connect(audioToggle_, &QPushButton::toggled, this, [this](bool enabled) {
    if (audio_)
      audio_->setMuted(!enabled);
    audioToggle_->setText(enabled ? QStringLiteral("SFX On") : QStringLiteral("SFX Off"));
  });
  leading->addWidget(audioToggle_);

  if (!options_.campaignEmbedded) {
    musicToggle_ = new QPushButton(options_.enableAudio ? QStringLiteral("Music On")
                                                        : QStringLiteral("Music Off"));
    musicToggle_->setObjectName(QStringLiteral("musicToggle"));
    musicToggle_->setCheckable(true);
    musicToggle_->setChecked(options_.enableAudio);
    musicToggle_->setFocusPolicy(Qt::NoFocus);
    musicToggle_->setToolTip(QStringLiteral("Toggle pure-native realm background music."));
    connect(musicToggle_, &QPushButton::toggled, this, [this](bool enabled) {
      if (music_)
        music_->setMuted(!enabled);
      musicToggle_->setText(enabled ? QStringLiteral("Music On") : QStringLiteral("Music Off"));
    });
    leading->addWidget(musicToggle_);
  }

  saveReplayButton_ = new QPushButton(QStringLiteral("Save Replay"));
  saveReplayButton_->setObjectName(QStringLiteral("saveReplayButton"));
  saveReplayButton_->setFocusPolicy(Qt::NoFocus);
  saveReplayButton_->setToolTip(QStringLiteral("Save deterministic MNMREP01 battle replay (.mnr)."));
  connect(saveReplayButton_, &QPushButton::clicked, this, [this] { promptSaveReplay(); });
  leading->addWidget(saveReplayButton_);

  auto *menuButton = new QPushButton(QStringLiteral("Menu"));
  menuButton->setObjectName(QStringLiteral("battleMenuButton"));
  menuButton->setFocusPolicy(Qt::NoFocus);
  menuButton->setToolTip(QStringLiteral("Open battle menu (Escape)."));
  connect(menuButton, &QPushButton::clicked, this, [this] { openInBattleMenu(); });
  leading->addWidget(menuButton);

  if (options_.campaignEmbedded) {
    const QString label = options_.exitButtonText.isEmpty() ? QStringLiteral("Return to Realm")
                                                            : options_.exitButtonText;
    auto *retreatButton = new QPushButton(label);
    retreatButton->setObjectName(QStringLiteral("returnToRealm"));
    retreatButton->setFocusPolicy(Qt::NoFocus);
    retreatButton->setToolTip(QStringLiteral("Leave this battle and return to the pure-native shell."));
    connect(retreatButton, &QPushButton::clicked, this, [this] {
      Q_EMIT exitBattleRequested();
    });
    leading->addWidget(retreatButton);
  }

  if (options_.enableAudio) {
    const bool preferSilent =
        options_.silentAudio || options_.smokeTest || options_.benchmarkReport.has_value();
    audio_ = std::make_unique<mnm::shell::PureNativeBattleAudio>(this);
    audio_->setMasterVolume(preferences_.soundLevel);
    audio_->start(install_, preferSilent);
    if (!options_.campaignEmbedded) {
      music_ = std::make_unique<mnm::shell::PureNativeMusicHost>(this);
      music_->setMasterVolumeAttenuation(preferences_.musicLevel);
      music_->start(install_, {}, preferSilent);
    }
  }
  applyPreferences(preferences_, creatureTitlesVisible_);
  applyNativeOptions(nativeOptions_);
  syncScenarioControls();

  fullscreenShortcut_ = new QShortcut(QKeySequence(Qt::Key_F9), this);
  fullscreenShortcut_->setContext(Qt::ApplicationShortcut);
  connect(fullscreenShortcut_, &QShortcut::activated, this, [this] {
    setFullscreen(!isFullscreenActive());
  });

  performanceHudShortcut_ = new QShortcut(QKeySequence(Qt::Key_F3), this);
  performanceHudShortcut_->setContext(Qt::WidgetWithChildrenShortcut);
  connect(performanceHudShortcut_, &QShortcut::activated, this, [this] {
    setPerformanceHudVisible(!performanceHudVisible_);
  });

  centerWizardShortcut_ = new QShortcut(QKeySequence(Qt::Key_Home), this);
  centerWizardShortcut_->setContext(Qt::WidgetWithChildrenShortcut);
  connect(centerWizardShortcut_, &QShortcut::activated, this, [this] {
    focusPlayerWizard();
  });

  quickSaveShortcut_ = new QShortcut(QKeySequence(Qt::Key_F5), this);
  quickSaveShortcut_->setContext(Qt::WidgetWithChildrenShortcut);
  connect(quickSaveShortcut_, &QShortcut::activated, this, [this] { (void)quickSaveCheckpoint(); });

  quickLoadShortcut_ = new QShortcut(QKeySequence(Qt::Key_F8), this);
  quickLoadShortcut_->setContext(Qt::WidgetWithChildrenShortcut);
  connect(quickLoadShortcut_, &QShortcut::activated, this, [this] { (void)quickLoadCheckpoint(); });

  roofRemovalShortcut_ = new QShortcut(QKeySequence(Qt::Key_R), this);
  roofRemovalShortcut_->setContext(Qt::WidgetWithChildrenShortcut);
  connect(roofRemovalShortcut_, &QShortcut::activated, this, [this] { toggleRoofRemoval(); });

  // Direct native Qt cursor & input router mapped through GlViewport::imagePoint.
  router_ = new hud::NativeInputRouter(viewport_, this, this);
  router_->loadCursorsFromDirectory(install_ / "Cursors");
  if (hudAssets_.animatedCursorCount() > 0) {
    auto cset = router_->cursorSet();
    static constexpr std::pair<hud::CursorKind, std::uint32_t> kCatalogCursors[] = {
        {hud::CursorKind::attack, 0u},        {hud::CursorKind::move, 1u},
        {hud::CursorKind::noFire, 3u},        {hud::CursorKind::select, 4u},
        {hud::CursorKind::cast, 5u},          {hud::CursorKind::scrollUp, 6u},
        {hud::CursorKind::scrollRight, 7u},   {hud::CursorKind::scrollDown, 8u},
        {hud::CursorKind::scrollLeft, 9u},    {hud::CursorKind::scrollUpLeft, 10u},
        {hud::CursorKind::scrollUpRight, 11u},{hud::CursorKind::scrollDownLeft, 12u},
        {hud::CursorKind::scrollDownRight, 13u}, {hud::CursorKind::dragBox, 14u},
        {hud::CursorKind::invalidTarget, 15u},{hud::CursorKind::normal, 16u},
        {hud::CursorKind::pickupObject, 17u}, {hud::CursorKind::openChest, 18u},
        {hud::CursorKind::noMana, 19u},       {hud::CursorKind::guard, 21u},
        {hud::CursorKind::patrol, 1u},
    };
    for (const auto &[kind, id] : kCatalogCursors) {
      auto frames = hudAssets_.cursorFrames(id);
      if (!frames.empty())
        cset.setAnimatedCursor(kind, std::move(frames), hudAssets_.cursorDelayTicks(id));
    }
    router_->setCursorSet(std::move(cset));
  }

  hud::ViewportPickAdapter pickAdapter;
  pickAdapter.pickActor = [this](QPoint widgetPos) -> std::optional<hud::UnitId> {
    if (!session_)
      return std::nullopt;
    const auto scenePos = toScenePoint(widgetPos);
    if (!scenePos)
      return std::nullopt;
    auto hit = session_->pickActor(scenePos->x(), scenePos->y());
    if (!hit && !session_->pickPortal(scenePos->x(), scenePos->y()) &&
        !session_->pickDoor(scenePos->x(), scenePos->y()) &&
        !session_->pickWorldObject(scenePos->x(), scenePos->y())) {
      hit = session_->pickActorPe32(scenePos->x(), scenePos->y());
    }
    return hit ? std::optional{toHudUnitId(*hit)} : std::nullopt;
  };
  pickAdapter.pickGround = [this](QPoint widgetPos) -> std::optional<hud::CellCoord> {
    if (!session_)
      return std::nullopt;
    const auto scenePos = toScenePoint(widgetPos);
    if (!scenePos)
      return std::nullopt;
    const auto ground = session_->pickGround(scenePos->x(), scenePos->y());
    return ground ? std::optional{hud::CellCoord{ground->x, ground->y, ground->z}} : std::nullopt;
  };
  pickAdapter.pickBoxActors = [this](QRect widgetBounds) -> std::vector<hud::UnitId> {
    return pickBoxFriendly(widgetBounds);
  };
  pickAdapter.isFriendly = [this](hud::UnitId id) -> bool {
    if (!session_)
      return false;
    const auto sid = fromHudUnitId(id);
    if (!session_->selectable(sid))
      return false;
    return session_->committed().world.creatures.at(sid.slot).ai.owner == 0;
  };
  pickAdapter.isEnemy = [this](hud::UnitId id) -> bool {
    if (!session_)
      return false;
    const auto sid = fromHudUnitId(id);
    if (!session_->selectable(sid))
      return false;
    return session_->committed().world.creatures.at(sid.slot).ai.owner != 0;
  };
  pickAdapter.hasOrderableSelection = [this]() -> bool {
    const auto sel = selection();
    return session_ && sel && session_->selectable(*sel) &&
           session_->committed().world.creatures.at(sel->slot).ai.owner == 0;
  };
  pickAdapter.isPlaying = [this]() -> bool {
    return session_ && session_->battle() && session_->battle()->result == BattleResult::playing;
  };
  pickAdapter.isCommanderEnabled = [this]() -> bool { return commanderEnabled_; };
  pickAdapter.aimingSpellId = [this]() -> std::optional<unsigned> { return aiming_; };
  pickAdapter.hasManaForSpell = [this](unsigned spell) -> bool {
    if (!session_)
      return false;
    const auto status = session_->battle();
    if (!status || status->result != BattleResult::playing)
      return false;
    for (const auto &sp : status->learnedSpells) {
      if (sp.spellId == spell)
        return status->mana >= sp.cost;
    }
    for (const auto &sp : status->summonSpells) {
      if (sp.spellId == spell)
        return status->mana >= sp.cost;
    }
    const auto &committed = session_->committed();
    if (committed.native.wizards && spell < committed.native.wizards->admission.spells.size())
      return status->mana >= committed.native.wizards->admission.spells[spell].cost;
    return true;
  };
  pickAdapter.isAimValid = [this](unsigned spell, QPoint widgetPos) -> bool {
    if (!session_)
      return false;
    const auto status = session_->battle();
    if (!status || status->result != BattleResult::playing) {
      session_->setHoveredGroundTarget(std::nullopt);
      return false;
    }
    const auto scenePos = toScenePoint(widgetPos);
    if (!scenePos) {
      session_->setHoveredGroundTarget(std::nullopt);
      return false;
    }
    const bool groundOrSummon =
        command_session::spellTargetsGround(spell) || command_session::isSummonSpell(spell);
    if (!groundOrSummon) {
      session_->setHoveredGroundTarget(std::nullopt);
      return true;
    }
    const auto cell = session_->pickGround(scenePos->x(), scenePos->y());
    if (!cell) {
      session_->setHoveredGroundTarget(std::nullopt);
      return false;
    }
    const auto &committed = session_->committed();
    if (status->wizard.slot >= committed.world.creatures.size()) {
      session_->setHoveredGroundTarget(std::nullopt);
      return false;
    }
    const auto wizPos = committed.world.creatures[status->wizard.slot].ai.position;
    const unsigned range = [&]() {
      if (committed.native.wizards && spell < committed.native.wizards->spells.size() &&
          committed.native.wizards->spells[spell].range > 0) {
        return unsigned(committed.native.wizards->spells[spell].range);
      }
      return command_session::isSummonSpell(spell) ? 7u : 15u;
    }();
    bool valid = false;
    if (command_session::isSummonSpell(spell)) {
      const auto dims = committed.world.dimensions;
      int dx = std::abs(wizPos.x - cell->x);
      int dy = std::abs(wizPos.y - cell->y);
      const int dz = std::abs(wizPos.z - cell->z);
      if (dims.x > 0 && dx > dims.x / 2)
        dx = dims.x - dx;
      if (dims.y > 0 && dy > dims.y / 2)
        dy = dims.y - dy;
      const std::int64_t fdx = std::int64_t(dx) * 32;
      const std::int64_t fdy = std::int64_t(dy) * 32;
      const std::int64_t fdz = std::int64_t(dz) * 16;
      const std::int64_t fr = std::int64_t(range) * 32;
      valid = (fdx * fdx + fdy * fdy + fdz * fdz <= fr * fr);
    } else {
      const unsigned dist = unsigned(mnm::reconstruction::combat::creatureDistance(
          wizPos, {cell->x, cell->y, cell->z}, committed.world.dimensions));
      valid = (dist <= range);
    }
    session_->setHoveredGroundTarget(valid ? std::optional<mnm::game::Point>(*cell) : std::nullopt);
    return valid;
  };
  pickAdapter.activeDirective = [this]() -> hud::CommanderDirective { return directive_; };
  pickAdapter.resolveContextCursor = [this](QPoint widgetPos) -> std::optional<hud::CursorKind> {
    if (!session_) {
      lastHoverHint_ = {};
      return std::nullopt;
    }
    const auto scenePos = toScenePoint(widgetPos);
    if (!scenePos) {
      lastHoverHint_ = {};
      return std::nullopt;
    }
    const auto sel = selection();
    const bool hasFriendly = sel && friendlySelectable(*sel);
    lastHoverHint_ = resolveEncounterHoverHint(*session_, scenePos->x(), scenePos->y(), hasFriendly);
    if (lastHoverHint_.cursor != hud::CursorKind::normal)
      return lastHoverHint_.cursor;
    return std::nullopt;
  };
  router_->setPickAdapter(std::move(pickAdapter));

  // Connect NativeInputRouter semantic signals.
  connect(router_, &hud::NativeInputRouter::actorClickRequested, this,
          [this](QPoint pos, bool shift) { action([&] { handleActorClick(pos, shift); }); });
  connect(router_, &hud::NativeInputRouter::actorDoubleClickRequested, this,
          [this](QPoint pos) { action([&] { handleActorDoubleClick(pos); }); });
  connect(router_, &hud::NativeInputRouter::boxSelectionRequested, this,
          [this](std::vector<hud::UnitId> picked) {
            action([&] {
              cancel();
              members_.clear();
              for (const auto &uid : picked)
                members_.push_back(fromHudUnitId(uid));
              syncMissionSelectionToTutorial();
              if (!members_.empty()) {
                recordMissionTutorialAction("DRAG_SELECTION");
                recordMissionTutorialAction("CREATURE_SELECTED");
              }
            });
          });
  connect(router_, &hud::NativeInputRouter::orderClickRequested, this,
          [this](QPoint pos, bool queued) { action([&] { handleOrderClick(pos, queued); }); });
  connect(router_, &hud::NativeInputRouter::aimClickRequested, this,
          [this](unsigned spell, QPoint pos) { action([&] { handleAimClick(spell, pos); }); });
  connect(router_, &hud::NativeInputRouter::directiveClickRequested, this,
          [this](hud::CommanderDirective directive, QPoint pos) {
            action([&] { handleDirectiveClick(directive, pos); });
          });
  connect(router_, &hud::NativeInputRouter::hoverChanged, this,
          [this](std::optional<hud::UnitId> unit, QPoint pos) {
            hovered_ = unit ? std::optional{fromHudUnitId(*unit)} : std::nullopt;
            hoverPos_ = pos;
            refreshHudOnly(!(timer_ && timer_->isActive()));
          });
  connect(router_, &hud::NativeInputRouter::cameraPanRequested, this,
          [this](int dx, int dy) {
            if (!session_)
              return;
            if (timer_ && timer_->isActive()) {
              session_->pan(dx, dy, false);
              return;
            }
            action([&] { session_->pan(dx, dy); });
          });
  connect(router_, &hud::NativeInputRouter::cameraRotateRequested, this,
          [this](bool clockwise) { rotateCamera(clockwise); });
  connect(router_, &hud::NativeInputRouter::spellHotkeyRequested, this,
          [this](const QString &hotkey) { hud_->triggerSpellHotkey(hotkey); });
  connect(router_, &hud::NativeInputRouter::directiveHotkeyRequested, this,
          [this](hud::CommanderDirective directive) {
            action([&] {
              if (directive == hud::CommanderDirective::stop) {
                if (session_->stopGroup(members_))
                  feedback_ = QStringLiteral("Stopped selected units");
                else
                  feedback_ = QStringLiteral("Select one of your blue units first");
              } else {
                cancel();
                directive_ = directive;
                feedback_ = directive == hud::CommanderDirective::guard
                                ? QStringLiteral("Guard • Click another blue unit to protect")
                                : QStringLiteral("Patrol • Click ground for the turnaround point");
              }
            });
          });
  connect(router_, &hud::NativeInputRouter::toggleCommanderRequested, this,
          [this] { setCommander(!commanderEnabled_); });
  connect(router_, &hud::NativeInputRouter::controlGroupAssignRequested, this,
          &PureNativeBattleWindow::assignControlGroup);
  connect(router_, &hud::NativeInputRouter::controlGroupRecallRequested, this,
          &PureNativeBattleWindow::recallControlGroup);
  connect(router_, &hud::NativeInputRouter::cycleIdleCreatureRequested, this,
          &PureNativeBattleWindow::cycleIdleCreature);
  connect(router_, &hud::NativeInputRouter::spaceActionRequested, this, [this] {
    if (nativeDialogue_ && nativeDialogue_->active) {
      clearDialogueCard();
      return;
    }
    if (activeMissionNativeDialogue().has_value()) {
      (void)acknowledgeActiveMissionDialogue();
      return;
    }
    if (hud_->triggerDialogueSkip())
      return;
    action([this] { togglePlayPause(); });
  });
  connect(router_, &hud::NativeInputRouter::cancelRequested, this, [this] {
    if (nativeDialogue_ && nativeDialogue_->active) {
      clearDialogueCard();
      return;
    }
    if (aiming_.has_value() || directive_ != hud::CommanderDirective::none) {
      cancel();
      refreshHudOnly();
      return;
    }
    if (!options_.smokeTest && !options_.benchmarkReport) {
      openInBattleMenu();
      return;
    }
    cancel();
    refreshHudOnly();
  });

  // Connect GameplayHudWidget semantic signals.
  connect(hud_, &hud::GameplayHudWidget::playPauseToggled, this,
          [this] { action([this] { togglePlayPause(); }); });
  connect(hud_, &hud::GameplayHudWidget::stepRequested, this,
          [this] { action([this] { stepSession(); }); });
  connect(hud_, &hud::GameplayHudWidget::speedChanged, this,
          [this](double mult) { action([&] { setSpeed(mult); }); });
  connect(hud_, &hud::GameplayHudWidget::restartRequested, this, [this] {
    if (!session_)
      return;
    if (isReplayMode()) {
      pause();
      seekReplayTo(0u);
      return;
    }
    const auto status = session_->battle();
    const bool inProgress = status && status->result == BattleResult::playing &&
                            session_->tick() > 0 && !options_.smokeTest &&
                            !options_.benchmarkReport;
    if (inProgress) {
      const QString yesLbl = confirmModal_ ? confirmModal_->defaultYesLabel() : QStringLiteral("Yes");
      const QString noLbl = confirmModal_ ? confirmModal_->defaultNoLabel() : QStringLiteral("No");
      requestConfirm(QStringLiteral("Restart this battle from tick 0?"), yesLbl,
                     noLbl, [this] {
                       action([this] { start({}, session_->committed().seed); });
                     });
      return;
    }
    action([this] { start({}, session_->committed().seed); });
  });
  connect(hud_, &hud::GameplayHudWidget::saveRequested, this, [this] {
    if (isReplayMode()) {
      feedback_ = QStringLiteral("Replay Viewer is read-only");
      refreshHudOnly();
      return;
    }
    action([this] { file(true); });
  });
  connect(hud_, &hud::GameplayHudWidget::loadRequested, this, [this] {
    if (isReplayMode()) {
      promptLoadReplay();
      return;
    }
    action([this] { file(false); });
  });
  connect(hud_, &hud::GameplayHudWidget::outcomeContinueRequested, this, [this] {
    if (options_.campaignEmbedded && session_) {
      pause();
      const auto status = session_->battle();
      const bool won = status && status->result == BattleResult::victory;
      const std::uint32_t ticks = std::uint32_t(session_->tick());
      Q_EMIT battleOutcomeContinued(won, ticks);
      return;
    }
    feedback_ = QStringLiteral("Battle complete • Use Restart or Load to play again");
    refreshHudOnly();
  });
  connect(hud_, &hud::GameplayHudWidget::dialogueSkipRequested, this,
          [this](std::uint32_t sequence, std::uint32_t, std::uint32_t) {
            if (isReplayMode())
              return;
            if (session_ && session_->isCampaignMission()) {
              action([this, sequence] {
                const std::uint32_t cmdTick = session_->tick();
                if (session_->acknowledgeMissionDialogue(sequence)) {
                  if (replay_.isRecording()) {
                    mnm::shell::BattleReplayCommand cmd;
                    cmd.kind = mnm::shell::BattleReplayCommandKind::ackDialogue;
                    cmd.dialogueEventId = sequence;
                    replay_.recordCommand(cmdTick, cmd);
                  }
                  dialogue_.reset();
                  feedback_ = QStringLiteral("Dialogue acknowledged");
                  const auto m = session_->missionStatus();
                  if (m && m->pausedForDialogue && m->pendingDialogue) {
                    session_->applyDialogueFocus(*m->pendingDialogue);
                  } else {
                    session_->clearDialogueFocus(true);
                  }
                  if (resumeAfterDialogue_ && m && !m->pausedForDialogue &&
                      m->outcome == encounter::MissionOutcome::inProgress) {
                    resumeAfterDialogue_ = false;
                    startRenderLoop();
                  }
                  syncDialogueAnimTimer();
                }
              });
              return;
            }
            dialogue_.reset();
            refreshHudOnly();
          });
  connect(hud_, &hud::GameplayHudWidget::cameraMoveToCellRequested, this,
          [this](hud::CellCoord cell) {
            if (!session_)
              return;
            if (timer_ && timer_->isActive()) {
              session_->centerCameraOnCell({cell.x, cell.y, cell.z}, false);
              return;
            }
            action([&] { session_->centerCameraOnCell({cell.x, cell.y, cell.z}); });
          });
  connect(hud_, &hud::GameplayHudWidget::minimapOrderRequested, this,
          [this](hud::CellCoord cell, bool queued) {
            action([&] { handleMinimapOrder(cell, queued); });
          });
  connect(hud_, &hud::GameplayHudWidget::spellCastRequested, this,
          [this](unsigned spellId) { action([&] { choose(spellId); }); });
  connect(hud_, &hud::GameplayHudWidget::focusWizardRequested, this, [this] {
    action([this] {
      const auto status = session_->battle();
      if (!status || !session_->selectable(status->wizard))
        return;
      cancel();
      members_ = {status->wizard};
      const auto pos = session_->committed().world.creatures.at(status->wizard.slot).ai.position;
      session_->centerCameraOnCell({pos.x, pos.y, pos.z});
    });
  });
  connect(hud_, &hud::GameplayHudWidget::selectAllRequested, this,
          [this] { action([this] { selectGroup({}); }); });
  connect(hud_, &hud::GameplayHudWidget::controlGroupSelected, this,
          &PureNativeBattleWindow::recallControlGroup);
  connect(hud_, &hud::GameplayHudWidget::cycleIdleCreatureRequested, this,
          &PureNativeBattleWindow::cycleIdleCreature);
  connect(hud_, &hud::GameplayHudWidget::rosterUnitClicked, this,
          [this](hud::UnitId uid, bool toggle) {
            action([&] {
              const auto sid = fromHudUnitId(uid);
              if (!session_->selectable(sid))
                return;
              cancel();
              if (toggle) {
                const auto it = std::find(members_.begin(), members_.end(), sid);
                if (it != members_.end())
                  members_.erase(it);
                else if (friendlyCreature(sid))
                  members_.push_back(sid);
              } else {
                members_ = {sid};
              }
            });
          });
  connect(hud_, &hud::GameplayHudWidget::formationSelected, this,
          [this](hud::Formation f) { action([&] { formation_ = f; }); });
  connect(hud_, &hud::GameplayHudWidget::stanceSelected, this,
          [this](hud::Stance s) { action([&] { stance_ = s; }); });
  connect(hud_, &hud::GameplayHudWidget::directiveSelected, this,
          [this](hud::CommanderDirective directive) {
            if (isReplayMode()) {
              feedback_ = QStringLiteral("Replay Viewer is read-only");
              refreshHudOnly();
              return;
            }
            action([&] {
              if (directive == hud::CommanderDirective::stop) {
                const std::uint32_t cmdTick = session_->tick();
                if (session_->stopGroup(members_)) {
                  if (replay_.isRecording()) {
                    mnm::shell::BattleReplayCommand cmd;
                    cmd.kind = mnm::shell::BattleReplayCommandKind::stopGroup;
                    cmd.members = members_;
                    replay_.recordCommand(cmdTick, cmd);
                  }
                  feedback_ = QStringLiteral("Stopped selected units");
                } else {
                  feedback_ = QStringLiteral("Select one of your blue units first");
                }
              } else {
                cancel();
                directive_ = directive;
                feedback_ = directive == hud::CommanderDirective::guard
                                ? QStringLiteral("Guard • Click another blue unit to protect")
                                : QStringLiteral("Patrol • Click ground for the turnaround point");
              }
            });
          });

  timer_->setTimerType(Qt::PreciseTimer);
  const double initialRequestedHz =
      options_.targetRenderHz > 0.0
          ? options_.targetRenderHz
          : (nativeOptions_.frameRateLimit > 0 ? double(nativeOptions_.frameRateLimit) : 0.0);
  frameClock_.setTargetRenderHz(resolveTargetRenderHz(this, initialRequestedHz));
  connect(timer_, &QTimer::timeout, this, [this] { tickPresentationFrame(); });
  connect(viewport_, &GlViewport::frameSwapped, this, [this] {
    if (benchmarkStarted_ && !benchmarkDone_)
      ++benchmarkSwaps_;
    if (!session_)
      ensureSessionInitialized(false);
  });

  connect(initTimer_, &QTimer::timeout, this, [this] {
    if (session_) {
      initTimer_->stop();
      return;
    }
    ++initAttempts_;
    ensureSessionInitialized(initAttempts_ >= 25);
  });

  connect(benchmarkTimer_, &QTimer::timeout, this, [this] { stepBenchmarkTick(); });

  dialogueAnimTimer_->setTimerType(Qt::PreciseTimer);
  connect(dialogueAnimTimer_, &QTimer::timeout, this, [this] {
    if (!session_ || !session_->isHermesInFlight() || timer_->isActive() || isReplayMode()) {
      dialogueAnimTimer_->stop();
      return;
    }
    session_->stepDialogueVisualsOnly();
    presentFrameOnly();
    if (!session_->isHermesInFlight())
      dialogueAnimTimer_->stop();
  });

  resize(1280, 920);
  setWindowTitle(QStringLiteral("Magic & Mayhem • Pure Native Battle"));

  if (viewport_->ready())
    ensureSessionInitialized(false);
}

PureNativeBattleWindow::~PureNativeBattleWindow() {
  timer_->stop();
  initTimer_->stop();
  benchmarkTimer_->stop();
  dialogueAnimTimer_->stop();
  if (viewport_) {
    viewport_->frameOverlay = {};
    viewport_->setGpuFrame({});
  }
  if (music_)
    music_->stop();
  if (audio_)
    audio_->stop();
  session_.reset();
}
