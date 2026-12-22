#include "pure_native_battle.hpp"
#include "pure_native_battle_entry.hpp"
#include <QApplication>
#include <QComboBox>
#include <QCoreApplication>
#include <QCursor>
#include <QFileDialog>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpressionValidator>
#include <QSaveFile>
#include <QScreen>
#include <QShortcut>
#include <QShowEvent>
#include <QSlider>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <numeric>
#include <stdexcept>
#include <utility>

namespace {
using namespace mnm;
using namespace mnm::scene;

QString describeOrder(const EncounterOrderTarget &order) {
  if (const auto *actor = std::get_if<SceneIdentity>(&order))
    return QStringLiteral("Attack #%1").arg(actor->slot);
  const auto p = std::get<game::Point>(order);
  return QStringLiteral("Move (%1, %2)").arg(p.x).arg(p.y);
}

QString formatReplayDuration(std::uint32_t tick, std::uint16_t hz) {
  const std::uint32_t safeHz = hz > 0 ? hz : 20u;
  const std::uint32_t totalSec = tick / safeHz;
  const std::uint32_t mins = totalSec / 60u;
  const std::uint32_t secs = totalSec % 60u;
  return QStringLiteral("%1:%2").arg(mins).arg(secs, 2, 10, QLatin1Char('0'));
}

game::ReplayOutcome toReplayOutcome(BattleResult result) {
  switch (result) {
  case BattleResult::victory:
    return game::ReplayOutcome::victory;
  case BattleResult::defeat:
    return game::ReplayOutcome::defeat;
  case BattleResult::playing:
    break;
  }
  return game::ReplayOutcome::inProgress;
}

QString sanitizeReplayStem(const std::string &raw) {
  QString out;
  for (char c : raw) {
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
        c == '_') {
      out.append(QLatin1Char(c));
    } else if (c == '/' || c == ':' || c == ' ') {
      out.append(QLatin1Char('_'));
    }
  }
  return out.isEmpty() ? QStringLiteral("battle") : out;
}

double resolveTargetRenderHz(const QWidget *widget, double requestedHz) {
  if (std::isfinite(requestedHz) && requestedHz > 0.0)
    return std::clamp(requestedHz, 20.0, 240.0);
  const QScreen *scr = widget ? widget->screen() : nullptr;
  if (!scr)
    scr = QGuiApplication::primaryScreen();
  if (scr) {
    const double refresh = scr->refreshRate();
    if (std::isfinite(refresh) && refresh >= 30.0)
      return std::clamp(std::round(refresh), 30.0, 120.0);
  }
  return 60.0;
}

int renderTimerIntervalMs(double renderHz) {
  const double clamped = std::clamp(renderHz, 20.0, 240.0);
  return std::max(4, int(std::floor(1000.0 / clamped)));
}

QJsonObject summarizeSeries(std::vector<double> values) {
  QJsonObject obj;
  obj["count"] = qint64(values.size());
  if (values.empty())
    return obj;
  std::sort(values.begin(), values.end());
  const auto percentile = [&](double p) {
    const double idx = p * double(values.size() - 1);
    const std::size_t lo = std::size_t(std::floor(idx));
    const std::size_t hi = std::min(values.size() - 1, lo + 1);
    const double frac = idx - double(lo);
    return values[lo] * (1.0 - frac) + values[hi] * frac;
  };
  const double sum = std::accumulate(values.begin(), values.end(), 0.0);
  obj["min"] = values.front();
  obj["median"] = percentile(0.5);
  obj["p95"] = percentile(0.95);
  obj["max"] = values.back();
  obj["mean"] = sum / double(values.size());
  return obj;
}

int modeComboIndex(encounter::BattleMode mode) {
  switch (mode) {
  case encounter::BattleMode::standard:
    return 0;
  case encounter::BattleMode::power:
    return 1;
  case encounter::BattleMode::veterancy:
    return 2;
  case encounter::BattleMode::roster:
    return 3;
  }
  return 3;
}

encounter::BattleMode modeFromComboIndex(int index) {
  switch (index) {
  case 0:
    return encounter::BattleMode::standard;
  case 1:
    return encounter::BattleMode::power;
  case 2:
    return encounter::BattleMode::veterancy;
  case 3:
  default:
    return encounter::BattleMode::roster;
  }
}

} // namespace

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
            refreshHudOnly();
          });
  connect(router_, &hud::NativeInputRouter::cameraPanRequested, this,
          [this](int dx, int dy) { action([&] { session_->pan(dx, dy); }); });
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

void PureNativeBattleWindow::startRenderLoop() {
  if (!timer_)
    return;
  dialogueAnimTimer_->stop();
  frameClock_.setSpeedMultiplier(speedMultiplier_);
  frameClock_.reset();
  frameWallClock_.restart();
  timer_->start(renderTimerIntervalMs(frameClock_.targetRenderHz()));
}

void PureNativeBattleWindow::setTargetRenderHz(double hz) {
  frameClock_.setTargetRenderHz(resolveTargetRenderHz(this, hz));
  if (timer_ && timer_->isActive())
    timer_->start(renderTimerIntervalMs(frameClock_.targetRenderHz()));
  refreshPerformanceHud();
}

void PureNativeBattleWindow::presentFrameOnly() {
  if (!session_ || !viewport_)
    return;
  if (gpuDirect_) {
    auto gpu = session_->presentGpu();
    viewport_->setGpuFrame(std::move(gpu), ++frameSerial_, ++frameGeneration_, frameNonce_);
  } else {
    viewport_->setFrame(session_->present(), ++frameGeneration_, frameNonce_);
  }
  ++presentedRenderFrames_;
}

bool PureNativeBattleWindow::advanceOneSimulationTick(bool &stopLoop) {
  if (!session_)
    return false;
  if (replay_.isPlayback()) {
    if (replay_.atEnd()) {
      pause();
      refreshReplayBar();
      stopLoop = true;
      return false;
    }
    const auto before = lastAudioSnapshot_;
    replay_.applyScheduledInputs(*session_, session_->tick());
    const bool advanced = session_->stepSimulationOnly();
    replay_.verifyPlaybackState(*session_);
    const auto status = session_->battle();
    const auto vis = session_->minimapVisibility();
    const auto prof = session_->encounterProfile();
    const auto after = mnm::shell::captureBattleAudioSnapshot(
        session_->committed(), status, &vis,
        prof ? &prof->native.terrain : nullptr, prof ? prof->waterLevel : 0u);
    lastAudioSnapshot_ = after;
    syncAudioListener();
    syncTerrainAmbient();
    syncDialogueMusicDucking();
    if (audio_)
      audio_->observeTransition(before, after);
    if (replay_.atEnd()) {
      pause();
      stopLoop = true;
      if (replay_.lastDesync()) {
        feedback_ = QStringLiteral("Replay complete • Desync detected at tick %1")
                        .arg(replay_.lastDesync()->tick);
      } else if (replay_.finalHashVerified()) {
        feedback_ = QStringLiteral("Replay complete • Final state hash verified");
      } else {
        feedback_ = QStringLiteral("Replay complete");
      }
    }
    refreshReplayBar();
    return advanced;
  }

  if (awaitingDeathFinale_) {
    if (session_->hasActiveDeathEffects()) {
      session_->stepDeathEffectsOnly();
      return true;
    }
    awaitingDeathFinale_ = false;
    stopLoop = true;
    return true;
  }

  const auto before = lastAudioSnapshot_;
  const bool advanced = session_->stepSimulationOnly();
  if (advanced && replay_.isRecording())
    replay_.onRecordedTickAdvanced(*session_);
  const auto status = session_->battle();
  const auto vis = session_->minimapVisibility();
  const auto prof = session_->encounterProfile();
  const auto after = mnm::shell::captureBattleAudioSnapshot(
      session_->committed(), status, &vis,
      prof ? &prof->native.terrain : nullptr, prof ? prof->waterLevel : 0u);
  lastAudioSnapshot_ = after;
  if (const auto m = session_->missionStatus()) {
    if (m->rewardHistory.size() > lastMissionRewardCount_) {
      const bool physicalPickupTriggered =
          after.itemsCollected > before.itemsCollected ||
          after.worldObjectsActive < before.worldObjectsActive;
      for (std::size_t i = lastMissionRewardCount_; i < m->rewardHistory.size(); ++i) {
        const auto &rew = m->rewardHistory[i];
        if (!m->pausedForDialogue && !rew.label.empty())
          feedback_ = QString::fromStdString(rew.label);
        if (audio_) {
          switch (rew.kind) {
          case encounter::MissionRewardKind::portalOpened:
            audio_->play(mnm::shell::BattleAudioCue::portalOpen, -400);
            break;
          case encounter::MissionRewardKind::portalExited:
            audio_->play(mnm::shell::BattleAudioCue::victory, -350);
            break;
          case encounter::MissionRewardKind::ingredient:
          case encounter::MissionRewardKind::experience:
            if (!physicalPickupTriggered)
              audio_->play(mnm::shell::BattleAudioCue::itemPickup, -500);
            break;
          }
        }
      }
      lastMissionRewardCount_ = m->rewardHistory.size();
    }
    syncMissionDoorEvents();
    if (m->pausedForDialogue) {
      if (timer_->isActive()) {
        resumeAfterDialogue_ = true;
        pause();
      }
      stopLoop = true;
      if (m->pendingDialogue) {
        session_->applyDialogueFocus(*m->pendingDialogue);
      }
      syncDialogueAnimTimer();
      if (m->pendingDialogue && !m->pendingDialogue->action.speakerName.empty()) {
        feedback_ = QStringLiteral("%1 speaks • Click Skip or press Space to continue")
                        .arg(QString::fromStdString(m->pendingDialogue->action.speakerName));
      } else {
        feedback_ = QStringLiteral("Mission dialogue active • Click Skip or press Space");
      }
    } else if (after.interruptions > before.interruptions) {
      feedback_ = QStringLiteral("Cast interrupted!");
    }
  } else if (after.interruptions > before.interruptions) {
    feedback_ = QStringLiteral("Cast interrupted!");
  }
  syncAudioListener();
  syncTerrainAmbient();
  syncDialogueMusicDucking();
  if (audio_) {
    audio_->observeTransition(before, after);
    const auto pulses = session_->totalPowerSiteAmbientPulses();
    if (pulses > lastPowerSiteAmbientPulses_) {
      lastPowerSiteAmbientPulses_ = pulses;
      if (const auto cell = session_->lastPowerSiteAmbientCell()) {
        mnm::audio::SpatialEmitter2D em;
        em.x = float(cell->x);
        em.y = float(cell->y);
        em.baseAttenuation = -600;
        audio_->playSoundIdAt(1029, em, mnm::audio::AudioChannel::spells, 0u);
      }
    }
  }
  if (before.result == BattleResult::playing && after.result != BattleResult::playing) {
    maybeAutoSaveReplay(after.result);
    if (music_) {
      if (after.result == BattleResult::victory)
        music_->enterVictory(120);
      else
        music_->enterDefeat(120);
    }
    if (session_->hasActiveDeathEffects()) {
      awaitingDeathFinale_ = true;
    } else {
      stopLoop = true;
    }
  }
  return advanced;
}

void PureNativeBattleWindow::tickPresentationFrame() {
  if (!session_)
    return;
  try {
    const double elapsedMs =
        frameWallClock_.isValid()
            ? double(frameWallClock_.nsecsElapsed()) / 1e6
            : frameClock_.renderIntervalMs();
    frameWallClock_.restart();

    const auto adv = frameClock_.advance(elapsedMs, false);
    recordPresentedFrame(elapsedMs);
    unsigned executedSimSteps = 0;
    bool stopLoop = false;
    for (unsigned s = 0; s < adv.simSteps && !stopLoop; ++s) {
      if (advanceOneSimulationTick(stopLoop))
        ++executedSimSteps;
    }

    if (stopLoop) {
      frameClock_.reset();
      session_->renderInterpolated(1.0);
      display();
      return;
    }

    session_->renderInterpolated(adv.interpolationAlpha);
    if (executedSimSteps > 0u) {
      display();
    } else {
      presentFrameOnly();
    }
  } catch (const std::exception &error) {
    pause();
    feedback_ = QString::fromUtf8(error.what());
    refreshHudOnly();
  }
}

void PureNativeBattleWindow::stepSession() {
  if (!session_)
    return;
  if (replay_.isPlayback()) {
    if (replay_.atEnd()) {
      pause();
      refreshReplayBar();
      return;
    }
    const auto before = lastAudioSnapshot_;
    replay_.applyScheduledInputs(*session_, session_->tick());
    session_->step();
    replay_.verifyPlaybackState(*session_);
    const auto status = session_->battle();
    const auto vis = session_->minimapVisibility();
    const auto prof = session_->encounterProfile();
    const auto after = mnm::shell::captureBattleAudioSnapshot(
        session_->committed(), status, &vis,
        prof ? &prof->native.terrain : nullptr, prof ? prof->waterLevel : 0u);
    lastAudioSnapshot_ = after;
    syncAudioListener();
    syncTerrainAmbient();
    syncDialogueMusicDucking();
    if (audio_)
      audio_->observeTransition(before, after);
    if (replay_.atEnd()) {
      pause();
      if (replay_.lastDesync()) {
        feedback_ = QStringLiteral("Replay complete • Desync detected at tick %1")
                        .arg(replay_.lastDesync()->tick);
      } else if (replay_.finalHashVerified()) {
        feedback_ = QStringLiteral("Replay complete • Final state hash verified");
      } else {
        feedback_ = QStringLiteral("Replay complete");
      }
    }
    refreshReplayBar();
    return;
  }

  if (awaitingDeathFinale_) {
    if (session_->hasActiveDeathEffects()) {
      session_->stepDeathEffectsOnly();
      session_->renderInterpolated(1.0);
    } else {
      awaitingDeathFinale_ = false;
    }
    return;
  }

  const auto before = lastAudioSnapshot_;
  session_->step();
  if (replay_.isRecording())
    replay_.onRecordedTickAdvanced(*session_);
  const auto status = session_->battle();
  const auto vis = session_->minimapVisibility();
  const auto prof = session_->encounterProfile();
  const auto after = mnm::shell::captureBattleAudioSnapshot(
      session_->committed(), status, &vis,
      prof ? &prof->native.terrain : nullptr, prof ? prof->waterLevel : 0u);
  lastAudioSnapshot_ = after;
  if (const auto m = session_->missionStatus()) {
    if (m->rewardHistory.size() > lastMissionRewardCount_) {
      const bool physicalPickupTriggered =
          after.itemsCollected > before.itemsCollected ||
          after.worldObjectsActive < before.worldObjectsActive;
      for (std::size_t i = lastMissionRewardCount_; i < m->rewardHistory.size(); ++i) {
        const auto &rew = m->rewardHistory[i];
        if (!m->pausedForDialogue && !rew.label.empty())
          feedback_ = QString::fromStdString(rew.label);
        if (audio_) {
          switch (rew.kind) {
          case encounter::MissionRewardKind::portalOpened:
            audio_->play(mnm::shell::BattleAudioCue::portalOpen, -400);
            break;
          case encounter::MissionRewardKind::portalExited:
            audio_->play(mnm::shell::BattleAudioCue::victory, -350);
            break;
          case encounter::MissionRewardKind::ingredient:
          case encounter::MissionRewardKind::experience:
            if (!physicalPickupTriggered)
              audio_->play(mnm::shell::BattleAudioCue::itemPickup, -500);
            break;
          }
        }
      }
      lastMissionRewardCount_ = m->rewardHistory.size();
    }
    syncMissionDoorEvents();
    if (m->pausedForDialogue) {
      if (timer_->isActive()) {
        resumeAfterDialogue_ = true;
        pause();
      }
      if (m->pendingDialogue) {
        session_->applyDialogueFocus(*m->pendingDialogue);
      }
      syncDialogueAnimTimer();
      if (m->pendingDialogue && !m->pendingDialogue->action.speakerName.empty()) {
        feedback_ = QStringLiteral("%1 speaks • Click Skip or press Space to continue")
                        .arg(QString::fromStdString(m->pendingDialogue->action.speakerName));
      } else {
        feedback_ = QStringLiteral("Mission dialogue active • Click Skip or press Space");
      }
    } else if (after.interruptions > before.interruptions) {
      feedback_ = QStringLiteral("Cast interrupted!");
    }
  } else if (after.interruptions > before.interruptions) {
    feedback_ = QStringLiteral("Cast interrupted!");
  }
  syncAudioListener();
  syncTerrainAmbient();
  syncDialogueMusicDucking();
  if (audio_) {
    audio_->observeTransition(before, after);
    const auto pulses = session_->totalPowerSiteAmbientPulses();
    if (pulses > lastPowerSiteAmbientPulses_) {
      lastPowerSiteAmbientPulses_ = pulses;
      if (const auto cell = session_->lastPowerSiteAmbientCell()) {
        mnm::audio::SpatialEmitter2D em;
        em.x = float(cell->x);
        em.y = float(cell->y);
        em.baseAttenuation = -600;
        audio_->playSoundIdAt(1029, em, mnm::audio::AudioChannel::spells, 0u);
      }
    }
  }
  if (before.result == BattleResult::playing && after.result != BattleResult::playing) {
    maybeAutoSaveReplay(after.result);
    if (music_) {
      if (after.result == BattleResult::victory)
        music_->enterVictory(120);
      else
        music_->enterDefeat(120);
    }
    if (session_->hasActiveDeathEffects())
      awaitingDeathFinale_ = true;
  }
}

void PureNativeBattleWindow::syncScenarioControls() {
  if (!scenarioCombo_)
    return;
  QString wantedId;
  if (activeScenario_) {
    wantedId = QString::fromStdString(activeScenario_->id);
  } else {
    wantedId = QStringLiteral("legacy:%1").arg(nativeBattleModeName(mode_));
  }
  const int found = scenarioCombo_->findData(wantedId);
  if (found >= 0)
    scenarioCombo_->setCurrentIndex(found);
}

bool PureNativeBattleWindow::selectScenarioById(const QString &scenarioId) {
  const auto matched =
      mnm::shell::findPureNativeScenario(scenarios_, scenarioId.toStdString());
  if (!matched)
    return false;
  options_.mission.enabled = false;
  activeScenario_ = *matched;
  if (!activeScenario_->isRealmBattle)
    mode_ = activeScenario_->legacyMode;
  if (session_) {
    action([this] {
      bool ok = false;
      const auto value = seed_->text().toUInt(&ok);
      start({}, ok ? value : options_.seed);
    });
  } else {
    syncScenarioControls();
  }
  return true;
}

void PureNativeBattleWindow::showEvent(QShowEvent *event) {
  QWidget::showEvent(event);
  if (!session_ && !initTimer_->isActive())
    initTimer_->start(16);
  if (viewport_)
    viewport_->setFocus();
  syncNativeDialogueOverlay();
}

void PureNativeBattleWindow::resizeEvent(QResizeEvent *event) {
  QWidget::resizeEvent(event);
  if (miniMenu_)
    miniMenu_->setGeometry(rect());
  if (preferencesOverlay_)
    preferencesOverlay_->setGeometry(rect());
}

void PureNativeBattleWindow::keyPressEvent(QKeyEvent *event) {
  if (nativeDialogue_ && nativeDialogue_->active &&
      (event->key() == Qt::Key_Space || event->key() == Qt::Key_Return ||
       event->key() == Qt::Key_Enter || event->key() == Qt::Key_Escape)) {
    event->accept();
    clearDialogueCard();
    return;
  }
  QWidget::keyPressEvent(event);
}

bool PureNativeBattleWindow::eventFilter(QObject *watched, QEvent *event) {
  if (watched == viewport_ &&
      !statusOverlayState_.startedMs.empty() &&
      (event->type() == QEvent::MouseMove || event->type() == QEvent::Leave)) {
    viewport_->update();
  }
  if (watched == viewport_ && event->type() == QEvent::Resize) {
    syncNativeDialogueOverlay();
    layoutPerformanceHud();
    layoutIdleCreaturesOverlay();
    if (loadingOverlay_ && loadingOverlay_->isVisible()) {
      loadingOverlay_->adjustSize();
      loadingOverlay_->move(
          std::max(0, (viewport_->width() - loadingOverlay_->width()) / 2),
          std::max(0, (viewport_->height() - loadingOverlay_->height()) / 2));
    }
  }
  if (watched == viewport_ && event->type() == QEvent::KeyPress &&
      nativeDialogue_ && nativeDialogue_->active) {
    auto *keyEvent = static_cast<QKeyEvent *>(event);
    if (keyEvent->key() == Qt::Key_Space || keyEvent->key() == Qt::Key_Return ||
        keyEvent->key() == Qt::Key_Enter || keyEvent->key() == Qt::Key_Escape) {
      keyEvent->accept();
      clearDialogueCard();
      return true;
    }
  }
  return QWidget::eventFilter(watched, event);
}

void PureNativeBattleWindow::syncRouterSuspension() {
  if (!router_)
    return;
  const bool blocked =
      ((nativeDialogue_ && nativeDialogue_->active) && !hasActiveTutorialPrompt()) ||
      (confirmModal_ && confirmModal_->modalActive()) ||
      (miniMenu_ && !miniMenu_->isHidden()) ||
      (preferencesOverlay_ && !preferencesOverlay_->isHidden());
  router_->setSuspended(blocked);
  refreshIdleCreaturesOverlay();
}

void PureNativeBattleWindow::applyPreferences(const PreferencesWidget::Settings &settings,
                                              bool creatureTitles) {
  preferences_ = settings;
  creatureTitlesVisible_ = creatureTitles;
  if (audio_)
    audio_->setMasterVolume(preferences_.soundLevel);
  if (music_)
    music_->setMasterVolumeAttenuation(preferences_.musicLevel);
  const double speed = preferences_.gameSpeed == PreferencesWidget::Speed::Fast   ? 1.5
                       : preferences_.gameSpeed == PreferencesWidget::Speed::Slow ? 0.75
                                                                                  : 1.0;
  setSpeed(speed);
  if (viewport_)
    viewport_->update();
  if (session_)
    refreshHudOnly();
}

void PureNativeBattleWindow::applyNativeOptions(const PreferencesWidget::NativeOptions &options) {
  nativeOptions_.scaling = options.scaling;
  nativeOptions_.fullscreen = options.fullscreen;
  nativeOptions_.difficulty = std::clamp(options.difficulty, 0, 3);
  nativeOptions_.uiLevel = std::clamp(options.uiLevel, -5000, 0);
  nativeOptions_.spellsLevel = std::clamp(options.spellsLevel, -5000, 0);
  nativeOptions_.creaturesLevel = std::clamp(options.creaturesLevel, -5000, 0);
  nativeOptions_.ambientLevel = std::clamp(options.ambientLevel, -5000, 0);
  nativeOptions_.frameRateLimit =
      (options.frameRateLimit == 30 || options.frameRateLimit == 60 ||
       options.frameRateLimit == 120)
          ? options.frameRateLimit
          : 0;
  nativeOptions_.edgeScrolling = options.edgeScrolling;
  nativeOptions_.showPerformanceHud = options.showPerformanceHud;
  setTargetRenderHz(nativeOptions_.frameRateLimit > 0 ? double(nativeOptions_.frameRateLimit) : 0.0);
  setViewportScaling(GlViewport::Scaling(std::clamp(int(nativeOptions_.scaling), 0, 2)));
  if (router_)
    router_->setEdgeScrollingEnabled(nativeOptions_.edgeScrolling);
  if (performanceHudVisible_ != nativeOptions_.showPerformanceHud)
    setPerformanceHudVisible(nativeOptions_.showPerformanceHud);
  if (!options_.campaignEmbedded)
    setFullscreen(nativeOptions_.fullscreen);
  if (audio_) {
    audio_->setChannelVolume(mnm::audio::AudioChannel::ui, nativeOptions_.uiLevel);
    audio_->setChannelVolume(mnm::audio::AudioChannel::spells, nativeOptions_.spellsLevel);
    audio_->setChannelVolume(mnm::audio::AudioChannel::creatures, nativeOptions_.creaturesLevel);
    audio_->setChannelVolume(mnm::audio::AudioChannel::ambient, nativeOptions_.ambientLevel);
  }
}

bool PureNativeBattleWindow::focusPlayerWizard() {
  if (!session_)
    return false;
  const auto status = session_->battle();
  if (!status)
    return false;
  const auto &creatures = session_->committed().world.creatures;
  if (status->wizard.slot >= creatures.size())
    return false;
  const auto &ai = creatures[status->wizard.slot].ai;
  if (!ai.active)
    return false;
  centerCameraOnCell({ai.position.x, ai.position.y, ai.position.z});
  return true;
}

bool PureNativeBattleWindow::isFullscreenActive() const {
  const QWidget *topWin = (options_.campaignEmbedded && window()) ? window() : this;
  return topWin->isFullScreen() || nativeOptions_.fullscreen;
}

void PureNativeBattleWindow::setFullscreen(bool enabled) {
  options_.fullscreen = enabled;
  nativeOptions_.fullscreen = enabled;
  QWidget *topWin = (options_.campaignEmbedded && window()) ? window() : this;
  if (topWin->isVisible()) {
    if (enabled && !topWin->isFullScreen())
      topWin->showFullScreen();
    else if (!enabled && topWin->isFullScreen())
      topWin->showNormal();
  } else {
    if (enabled)
      topWin->setWindowState(topWin->windowState() | Qt::WindowFullScreen);
    else
      topWin->setWindowState(topWin->windowState() & ~Qt::WindowFullScreen);
  }
  Q_EMIT fullscreenToggled(enabled);
}

void PureNativeBattleWindow::setPerformanceHudVisible(bool visible) {
  performanceHudVisible_ = visible;
  nativeOptions_.showPerformanceHud = visible;
  if (perfOverlay_) {
    perfOverlay_->setVisible(visible);
    if (visible) {
      perfDisplayTimer_.invalidate();
      refreshPerformanceHud();
      perfOverlay_->raise();
    }
  }
  layoutIdleCreaturesOverlay();
  Q_EMIT performanceHudToggled(visible);
}

QString PureNativeBattleWindow::performanceHudText() const {
  return perfOverlay_ ? perfOverlay_->text() : QString{};
}

void PureNativeBattleWindow::recordPresentedFrame(double frameMs) {
  if (frameMs > 0.0 && frameMs < 10000.0) {
    perfFrameMs_[perfFrameCursor_] = frameMs;
    perfFrameCursor_ = (perfFrameCursor_ + 1u) % perfFrameMs_.size();
    if (perfFrameCount_ < perfFrameMs_.size())
      ++perfFrameCount_;
  }
  if (!performanceHudVisible_)
    return;
  if (!perfDisplayTimer_.isValid() || perfDisplayTimer_.elapsed() >= 150) {
    perfDisplayTimer_.restart();
    refreshPerformanceHud();
  }
}

void PureNativeBattleWindow::refreshPerformanceHud() {
  if (!perfOverlay_ || !performanceHudVisible_)
    return;
  double fps = 0.0;
  double p50Ms = 0.0;
  double p95Ms = 0.0;
  if (perfFrameCount_ > 0u) {
    std::vector<double> sorted(perfFrameMs_.begin(),
                               perfFrameMs_.begin() + std::ptrdiff_t(perfFrameCount_));
    double sum = 0.0;
    for (double v : sorted)
      sum += v;
    const double meanMs = sum / double(sorted.size());
    fps = meanMs > 0.01 ? (1000.0 / meanMs) : 0.0;
    std::sort(sorted.begin(), sorted.end());
    p50Ms = sorted[sorted.size() / 2u];
    const std::size_t idx95 = std::min(sorted.size() - 1u, (sorted.size() * 95u) / 100u);
    p95Ms = sorted[idx95];
  }
  const QString capLabel =
      nativeOptions_.frameRateLimit > 0
          ? QStringLiteral("%1Hz cap").arg(nativeOptions_.frameRateLimit)
          : QStringLiteral("VSync (%1Hz)").arg(int(std::lround(frameClock_.targetRenderHz())));
  const std::uint32_t tick = session_ ? session_->tick() : 0u;
  const std::uint64_t readbacks = session_ ? session_->renderStats().rgbaReadbacks : 0u;
  const QString modeTag = gpuDirect_ ? QStringLiteral("GPU (%1 rb)").arg(qulonglong(readbacks))
                                     : QStringLiteral("CPU");
  perfOverlay_->setText(
      QStringLiteral("FPS %1  |  %2/%3 ms (p50/p95)  |  Sim 20Hz t%4 (%5x)  |  %6  |  %7")
          .arg(fps, 0, 'f', 1)
          .arg(p50Ms, 0, 'f', 1)
          .arg(p95Ms, 0, 'f', 1)
          .arg(tick)
          .arg(speedMultiplier_, 0, 'f', 2)
          .arg(capLabel, modeTag));
  layoutPerformanceHud();
}

void PureNativeBattleWindow::layoutPerformanceHud() {
  if (!perfOverlay_ || !viewport_)
    return;
  perfOverlay_->adjustSize();
  const int margin = 10;
  const int x = std::max(margin, viewport_->width() - perfOverlay_->width() - margin);
  perfOverlay_->move(x, margin);
  layoutIdleCreaturesOverlay();
}

void PureNativeBattleWindow::showIdleCreatureFeedback(const QString &text) {
  if (!idleCreatureFeedback_)
    return;
  idleCreatureFeedback_->setText(text);
  if (text.isEmpty()) {
    idleCreatureFeedback_->hide();
    if (idleFeedbackTimer_)
      idleFeedbackTimer_->stop();
  } else {
    if (idleFeedbackTimer_)
      idleFeedbackTimer_->start();
  }
  layoutIdleCreaturesOverlay();
}

void PureNativeBattleWindow::refreshIdleCreaturesOverlay() {
  if (!idleCreaturesButton_ || !viewport_)
    return;
  const bool modalOpen =
      (miniMenu_ && miniMenu_->isVisible()) ||
      (preferencesOverlay_ && preferencesOverlay_->isVisible()) ||
      (confirmModal_ && confirmModal_->isVisible()) ||
      (dialogueCard_ && dialogueCard_->isVisible());
  const bool active =
      session_ && !isReplayMode() && !modalOpen &&
      lastHudSnapshot_.outcome == hud::BattleOutcome::playing;
  if (!active) {
    idleCreaturesButton_->hide();
    if (idleCreatureFeedback_)
      idleCreatureFeedback_->hide();
    return;
  }
  const unsigned count = lastHudSnapshot_.idleCreatureCount;
  idleCreaturesButton_->setText(QStringLiteral("Idle: %1  (F2)").arg(count));
  idleCreaturesButton_->setEnabled(count > 0u);
  idleCreaturesButton_->show();
  layoutIdleCreaturesOverlay();
}

void PureNativeBattleWindow::layoutIdleCreaturesOverlay() {
  if (!idleCreaturesButton_ || !viewport_)
    return;
  const QRect image = viewport_->imageRect().toRect();
  const QRect bounds = image.isEmpty() ? viewport_->rect() : image;
  int topY = bounds.top() + 12;
  if (perfOverlay_ && perfOverlay_->isVisible())
    topY = std::max(topY, perfOverlay_->geometry().bottom() + 6);
  idleCreaturesButton_->adjustSize();
  const int btnX = std::max(bounds.left(), bounds.right() - idleCreaturesButton_->width() - 11);
  idleCreaturesButton_->move(btnX, topY);
  if (idleCreaturesButton_->isVisible())
    idleCreaturesButton_->raise();
  if (idleCreatureFeedback_) {
    idleCreatureFeedback_->adjustSize();
    const int fbX =
        std::max(bounds.left(), bounds.right() - idleCreatureFeedback_->width() - 11);
    idleCreatureFeedback_->move(fbX, idleCreaturesButton_->geometry().bottom() + 5);
    const bool showFb =
        idleCreaturesButton_->isVisible() && !idleCreatureFeedback_->text().isEmpty();
    idleCreatureFeedback_->setVisible(showFb);
    if (showFb)
      idleCreatureFeedback_->raise();
  }
}

void PureNativeBattleWindow::previewAudioLevel(int channel, int value) {
  if (channel == 0) {
    if (music_)
      music_->setMasterVolumeAttenuation(value);
  } else if (channel == 1) {
    if (audio_)
      audio_->setMasterVolume(value);
  }
}

void PureNativeBattleWindow::previewChannelAudioLevel(int channel, int value) {
  if (!audio_ || channel < 0 || channel > 3)
    return;
  audio_->setChannelVolume(mnm::audio::AudioChannel(std::uint8_t(channel)),
                           std::clamp(value, -5000, 0));
}

bool PureNativeBattleWindow::canAutoResumeBattle() const {
  if (!session_ || options_.smokeTest || options_.benchmarkReport)
    return false;
  if (isReplayMode())
    return !replay_.atEnd();
  if (nativeDialogue_ && nativeDialogue_->active)
    return false;
  if (const auto m = session_->missionStatus(); m && m->pausedForDialogue)
    return false;
  if ((confirmModal_ && confirmModal_->modalActive()) ||
      (miniMenu_ && !miniMenu_->isHidden()) ||
      (preferencesOverlay_ && !preferencesOverlay_->isHidden()))
    return false;
  return session_->battle() && session_->battle()->result == BattleResult::playing;
}

void PureNativeBattleWindow::openInBattleMenu() {
  if (options_.campaignEmbedded) {
    Q_EMIT menuRequested();
    return;
  }
  const bool menuAlreadyOpen =
      (miniMenu_ && !miniMenu_->isHidden()) ||
      (preferencesOverlay_ && !preferencesOverlay_->isHidden());
  if (!menuAlreadyOpen)
    resumeAfterMenu_ = isBattleRunning();
  pause();
  refreshHudOnly();
  const bool isCampaignMission = options_.mission.enabled;
  const auto desiredMenuMode =
      isCampaignMission ? MiniMenuWidget::Mode::Campaign : MiniMenuWidget::Mode::Battle;
  if (!miniMenu_) {
    miniMenu_ = new MiniMenuWidget(this);
    miniMenu_->loadAssets(QString::fromStdString(install_.string()));
    connect(miniMenu_, &MiniMenuWidget::actionRequested, this,
            [this](MiniMenuWidget::Action act) {
              if (audio_)
                audio_->play(mnm::shell::BattleAudioCue::menuClick, -600);
              switch (act) {
              case MiniMenuWidget::Action::Cancel:
                closeInBattleMenu();
                break;
              case MiniMenuWidget::Action::SaveGame: {
                const bool wasRunning = resumeAfterMenu_;
                closeInBattleMenuInternal(false);
                action([this] { file(true); });
                if (wasRunning && canAutoResumeBattle()) {
                  startRenderLoop();
                  if (viewport_)
                    viewport_->setFocus();
                  refreshHudOnly();
                }
                break;
              }
              case MiniMenuWidget::Action::LoadGame: {
                const bool wasRunning = resumeAfterMenu_;
                closeInBattleMenuInternal(false);
                action([this] { file(false); });
                if (wasRunning && !isBattleRunning() && canAutoResumeBattle()) {
                  startRenderLoop();
                  if (viewport_)
                    viewport_->setFocus();
                  refreshHudOnly();
                }
                break;
              }
              case MiniMenuWidget::Action::Preferences:
                openStandalonePreferences();
                break;
              case MiniMenuWidget::Action::RestartLevel: {
                const bool wasRunning = resumeAfterMenu_;
                closeInBattleMenuInternal(false);
                resumeAfterConfirm_ = wasRunning;
                requestConfirm(QStringLiteral("Restart this battle from tick 0?"),
                               QStringLiteral("Yes"), QStringLiteral("No"), [this] {
                                 action([this] { start({}, session_->committed().seed); });
                               });
                break;
              }
              case MiniMenuWidget::Action::QuitBattle:
              case MiniMenuWidget::Action::QuitGame:
                requestConfirm(QStringLiteral("Are you sure you want to quit?"),
                               QStringLiteral("Yes"), QStringLiteral("No"), [this] {
                                 closeInBattleMenuInternal(false);
                                 close();
                               });
                break;
              }
            });
  }
  miniMenu_->setMode(desiredMenuMode);
  miniMenu_->setRestartAvailable(isCampaignMission, isCampaignMission);
  if (audio_ && !menuAlreadyOpen)
    audio_->play(mnm::shell::BattleAudioCue::menuClick, -600);
  miniMenu_->setGeometry(rect());
  miniMenu_->show();
  miniMenu_->raise();
  miniMenu_->focusFirstAction();
  syncRouterSuspension();
}

void PureNativeBattleWindow::openStandalonePreferences() {
  if (!preferencesOverlay_) {
    preferencesOverlay_ = new PreferencesWidget(this);
    preferencesOverlay_->setNativeOptionsVisible(true);
    preferencesOverlay_->loadAssets(QString::fromStdString(install_.string()));
    connect(preferencesOverlay_, &PreferencesWidget::audioLevelChanged, this,
            [this](int ch, int value) { previewAudioLevel(ch, value); });
    connect(preferencesOverlay_, &PreferencesWidget::channelLevelChanged, this,
            [this](int ch, int value) { previewChannelAudioLevel(ch, value); });
    connect(preferencesOverlay_, &PreferencesWidget::nativeOptionsApplied, this,
            [this](const PreferencesWidget::NativeOptions &opts) { applyNativeOptions(opts); });
    connect(preferencesOverlay_, &PreferencesWidget::settingsApplied, this,
            [this](const PreferencesWidget::Settings &settings) {
              if (audio_)
                audio_->play(mnm::shell::BattleAudioCue::menuClick, -600);
              const bool titles = preferencesOverlay_->creatureTitlesVisible();
              preferencesOverlay_->hide();
              applyPreferences(settings, titles);
              if (miniMenu_) {
                miniMenu_->setGeometry(rect());
                miniMenu_->show();
                miniMenu_->raise();
                miniMenu_->focusFirstAction();
              }
              syncRouterSuspension();
            });
    connect(preferencesOverlay_, &PreferencesWidget::cancelled, this, [this] {
      if (audio_)
        audio_->play(mnm::shell::BattleAudioCue::menuClick, -600);
      preferencesOverlay_->hide();
      applyPreferences(preferences_, creatureTitlesVisible_);
      applyNativeOptions(nativeOptions_);
      if (miniMenu_) {
        miniMenu_->setGeometry(rect());
        miniMenu_->show();
        miniMenu_->raise();
        miniMenu_->focusFirstAction();
      }
      syncRouterSuspension();
    });
  }
  preferencesOverlay_->setSettings(preferences_);
  preferencesOverlay_->setCreatureTitlesVisible(creatureTitlesVisible_);
  preferencesOverlay_->setNativeOptions(nativeOptions_);
  if (miniMenu_)
    miniMenu_->hide();
  preferencesOverlay_->setGeometry(rect());
  preferencesOverlay_->show();
  preferencesOverlay_->raise();
  preferencesOverlay_->focusFirstControl();
  syncRouterSuspension();
}

void PureNativeBattleWindow::closeInBattleMenuInternal(bool allowResume) {
  const bool shouldResume = resumeAfterMenu_;
  resumeAfterMenu_ = false;
  if (preferencesOverlay_)
    preferencesOverlay_->hide();
  if (miniMenu_)
    miniMenu_->hide();
  syncRouterSuspension();
  if (allowResume && shouldResume && canAutoResumeBattle())
    startRenderLoop();
  if (viewport_)
    viewport_->setFocus();
  if (session_)
    refreshHudOnly();
}

void PureNativeBattleWindow::closeInBattleMenu() {
  closeInBattleMenuInternal(true);
}

void PureNativeBattleWindow::showDialogueCard(const HudDialogueCardSnapshot &card) {
  if (!card.active) {
    clearDialogueCard();
    return;
  }
  if (isBattleRunning())
    resumeAfterDialogue_ = true;
  pause();
  nativeDialogue_ = card;
  if (nativeDialogue_->eventId == 0u)
    nativeDialogue_->eventId = 1u;
  if (session_ && !session_->dialogueFocus().active) {
    const bool isHermesCard =
        card.heading.contains(QStringLiteral("Hermes"), Qt::CaseInsensitive) ||
        card.portrait.contains(QStringLiteral("Hermes"), Qt::CaseInsensitive);
    if (isHermesCard)
      session_->showOpeningHermesDialogue();
  }
  if (router_)
    router_->setSuspended(true);
  syncNativeDialogueOverlay();
  syncDialogueMusicDucking();
  syncDialogueAnimTimer();
  refreshHudOnly();
}

void PureNativeBattleWindow::clearDialogueCard() {
  if (!nativeDialogue_ && (!dialogueCard_ || dialogueCard_->isHidden()))
    return;
  const bool shouldResume = resumeAfterDialogue_;
  resumeAfterDialogue_ = false;
  nativeDialogue_.reset();
  if (dialogueCard_)
    dialogueCard_->clearCard();
  syncRouterSuspension();
  syncDialogueMusicDucking();
  const bool missionPaused =
      session_ && session_->missionStatus() && session_->missionStatus()->pausedForDialogue;
  if (session_ && !missionPaused) {
    session_->clearDialogueFocus(true);
    syncDialogueAnimTimer();
  }
  const bool overlayBlocking =
      (confirmModal_ && confirmModal_->modalActive()) ||
      (miniMenu_ && !miniMenu_->isHidden()) ||
      (preferencesOverlay_ && !preferencesOverlay_->isHidden());
  if (shouldResume && session_ && !isReplayMode() && !options_.smokeTest &&
      !options_.benchmarkReport && !missionPaused && !overlayBlocking &&
      session_->battle() && session_->battle()->result == BattleResult::playing) {
    startRenderLoop();
  }
  if (viewport_)
    viewport_->setFocus();
  refreshHudOnly();
}

void PureNativeBattleWindow::syncAudioListener() {
  if (!audio_ || !session_)
    return;
  const auto &cam = session_->scene().camera();
  mnm::audio::SpatialListener2D listener;
  listener.x = float(cam.column);
  listener.y = float(cam.row);
  listener.orientation = std::uint8_t(cam.view & 3u);
  listener.isometric = true;
  listener.pe32SpatialModel = true;
  audio_->setListener(listener);
}

void PureNativeBattleWindow::syncTerrainAmbient() {
  if (!audio_ || !session_)
    return;
  audio_->updateTerrainAmbient(mnm::shell::sampleTerrainAmbient(*session_));
}

void PureNativeBattleWindow::syncDialogueMusicDucking() {
  const bool missionDlg =
      session_ && session_->missionStatus() && session_->missionStatus()->pausedForDialogue;
  const bool active = (nativeDialogue_ && nativeDialogue_->active) || missionDlg;
  if (active == dialogueDucked_)
    return;
  dialogueDucked_ = active;
  if (music_)
    music_->setDucked(active);
  Q_EMIT dialogueActiveChanged(active);
}

void PureNativeBattleWindow::syncDialogueAnimTimer() {
  if (!dialogueAnimTimer_)
    return;
  const bool shouldRun = session_ && session_->isHermesInFlight() &&
                         (!timer_ || !timer_->isActive()) &&
                         !isReplayMode() && !testManualClock_;
  if (shouldRun) {
    if (!dialogueAnimTimer_->isActive())
      dialogueAnimTimer_->start(50);
  } else {
    dialogueAnimTimer_->stop();
  }
}

bool PureNativeBattleWindow::hasActiveTutorialPrompt() const {
  if (!session_ || !session_->isCampaignMission())
    return false;
  const auto m = session_->missionStatus();
  return m && m->pausedForDialogue && m->pendingDialogue &&
         !m->pendingDialogue->action.tutorialCommand.empty();
}

std::optional<HudDialogueCardSnapshot> PureNativeBattleWindow::activeMissionNativeDialogue() const {
  if (!session_ || !session_->isCampaignMission() || !dialogueCard_ ||
      dialogueCard_->styleCount() <= 0)
    return std::nullopt;
  const auto m = session_->missionStatus();
  if (!m || !m->pausedForDialogue || !m->pendingDialogue)
    return std::nullopt;
  const auto &dlg = *m->pendingDialogue;
  HudDialogueCardSnapshot card;
  card.active = true;
  card.eventId = dlg.eventId;
  const int styleId = std::clamp(dlg.action.scrollType.value_or(6), 1, 33);
  card.style = static_cast<std::uint32_t>(styleId);
  card.canvas = QSize(800, 600);
  card.panel = dialogueCard_->speechBoxDefaultPanel(styleId);
  const std::string speaker = !dlg.action.speakerName.empty()
                                  ? dlg.action.speakerName
                                  : (!dlg.action.speakingCharacter.empty()
                                         ? dlg.action.speakingCharacter
                                         : std::string("Messenger"));
  card.heading = QString::fromStdString(speaker);
  card.portrait = QString::fromStdString(
      !dlg.action.portrait.empty() ? dlg.action.portrait : speaker);
  card.body = QString::fromStdString(dlg.action.speech);
  return card;
}

void PureNativeBattleWindow::syncNativeDialogueOverlay() {
  if (!dialogueCard_ || !viewport_)
    return;
  std::optional<HudDialogueCardSnapshot> card;
  if (nativeDialogue_ && nativeDialogue_->active) {
    card = *nativeDialogue_;
  } else {
    card = activeMissionNativeDialogue();
  }
  if (!card || !card->active) {
    dialogueCard_->clearCard();
    return;
  }
  QRectF imgRect = viewport_->imageRect();
  if (imgRect.isEmpty())
    imgRect = QRectF(viewport_->rect());
  QSize frameSz = viewport_->frameSize();
  if (!frameSz.isValid() || frameSz.isEmpty())
    frameSz = QSize(800, 600);
  dialogueCard_->applyCard(*card, imgRect, frameSz);
}

void PureNativeBattleWindow::requestConfirm(const QString &prompt, const QString &yesLabel,
                                            const QString &noLabel, std::function<void()> onYes) {
  if (!confirmModal_)
    return;
  if (!confirmModal_->modalActive())
    resumeAfterConfirm_ = resumeAfterConfirm_ || isBattleRunning();
  pause();
  refreshHudOnly();
  if (router_)
    router_->setSuspended(true);
  pendingConfirmYes_ = std::move(onYes);
  HudConfirmModalSnapshot modal;
  modal.active = true;
  modal.sequence = ++confirmModalSeq_;
  modal.buttonCount = noLabel.isEmpty() ? 1u : 2u;
  modal.prompt = prompt;
  modal.button0 = yesLabel.isEmpty() ? QStringLiteral("Yes") : yesLabel;
  modal.button1 = noLabel;
  confirmModal_->applyModal(modal);
}

void PureNativeBattleWindow::initializeForTests() {
  testManualClock_ = true;
  if (!session_)
    ensureSessionInitialized(true);
}

void PureNativeBattleWindow::stepSimulationTicksForTests(int ticks) {
  if (!session_ || ticks <= 0)
    return;
  for (int i = 0; i < ticks; ++i)
    stepSession();
  display();
}

void PureNativeBattleWindow::triggerSpellForTests(unsigned spell) {
  action([&] {
    choose(spell);
    if (aiming_ == spell && command_session::isSummonSpell(spell) && session_) {
      const auto &c = session_->committed();
      if (!c.world.creatures.empty()) {
        const auto wp = c.world.creatures[0].ai.position;
        const auto dims = c.world.dimensions;
        bool placed = false;
        for (int r = 1; r <= 4 && !placed; ++r) {
          for (int dy = -r; dy <= r && !placed; ++dy) {
            for (int dx = -r; dx <= r && !placed; ++dx) {
              if (std::max(std::abs(dx), std::abs(dy)) != r)
                continue;
              const int cx = wp.x + dx;
              const int cy = wp.y + dy;
              if (cx < 1 || cx >= dims.x - 1 || cy < 1 || cy >= dims.y - 1)
                continue;
              if (const auto sp = session_->projectCellToScreen({cx, cy, wp.z})) {
                if (const auto wpt = toWidgetPoint(*sp)) {
                  placed = handleAimClick(spell, *wpt);
                }
              }
            }
          }
        }
      }
    }
  });
}

void PureNativeBattleWindow::toggleRoofRemoval() {
  if (!session_)
    return;
  roofRemovalActive_ = !roofRemovalActive_;
  session_->setManualRoofRemoval(roofRemovalActive_);
  feedback_ = roofRemovalActive_ ? QStringLiteral("Roofs hidden (R to restore)")
                                 : QStringLiteral("Roofs shown");
  recordMissionTutorialAction("ROOF_REMOVAL");
  display();
}

void PureNativeBattleWindow::rotateCamera(bool clockwise) {
  action([&] {
    session_->rotateCamera(clockwise);
    recordMissionTutorialAction("MAP_ROTATED");
  });
}

void PureNativeBattleWindow::syncMissionSelectionToTutorial() {
  if (!session_)
    return;
  auto *ms = session_->missionSession();
  if (!ms)
    return;
  if (members_.empty()) {
    ms->setSelectedActor({});
    ms->setSelectedCreatureType(std::nullopt);
    return;
  }
  SceneIdentity primary = members_.front();
  for (const auto &sid : members_) {
    if (friendlyCreature(sid)) {
      primary = sid;
      break;
    }
  }
  const auto &creatures = session_->committed().world.creatures;
  if (primary.slot < creatures.size()) {
    ms->setSelectedCreatureType(static_cast<std::int32_t>(creatures[primary.slot].ai.type));
  } else {
    ms->setSelectedCreatureType(std::nullopt);
  }
  std::string matchedName;
  for (const auto &actor : ms->actors()) {
    if (actor.slot == primary.slot && actor.generation == primary.generation) {
      matchedName = actor.name;
      break;
    }
  }
  ms->setSelectedActor(matchedName);
}

void PureNativeBattleWindow::recordMissionTutorialAction(
    const char *command, std::optional<std::int32_t> spellId) {
  if (!session_)
    return;
  auto *ms = session_->missionSession();
  if (!ms)
    return;
  if (spellId.has_value())
    ms->setSelectedTutorialSpell(*spellId);
  if (command && *command) {
    ms->recordInterfaceCommand(command);
    ms->recordTutorialCommand(command);
  }
  // Authentic Chaos.exe Tutorial Island behavior: performing the exact requested
  // TutorialCommand (e.g. SPELL_SELECTED 14, SPELL_CAST 14, CREATURE_SELECTED 14)
  // immediately clears the prompt scroll and advances the tutorial chain without
  // requiring a separate Skip click.
  const auto m = session_->missionStatus();
  if (command && *command && m && m->pausedForDialogue && m->pendingDialogue &&
      !m->pendingDialogue->action.tutorialCommand.empty()) {
    const auto &act = m->pendingDialogue->action;
    const bool cmdMatch =
        QString::fromUtf8(command).compare(QString::fromStdString(act.tutorialCommand),
                                           Qt::CaseInsensitive) == 0;
    const bool spellMatch =
        !act.tutorialSpell.has_value() ||
        (spellId.has_value() && *spellId == *act.tutorialSpell) ||
        (ms->selectedTutorialSpell().has_value() &&
         *ms->selectedTutorialSpell() == *act.tutorialSpell);
    const bool selectedMatch =
        !act.tutorialSelected.has_value() ||
        (ms->selectedCreatureType().has_value() &&
         *ms->selectedCreatureType() == *act.tutorialSelected);
    if (cmdMatch && spellMatch && selectedMatch) {
      if (acknowledgeActiveMissionDialogue()) {
        bool stopLoop = false;
        (void)advanceOneSimulationTick(stopLoop);
        display();
      }
    }
  }
}

bool PureNativeBattleWindow::acknowledgeActiveMissionDialogue() {
  if (!session_ || !session_->isCampaignMission() || isReplayMode())
    return false;
  const auto m = session_->missionStatus();
  if (!m || !m->pendingDialogue)
    return false;
  const std::uint32_t eventId = m->pendingDialogue->eventId;
  const std::uint32_t cmdTick = session_->tick();
  const bool ok = session_->acknowledgeMissionDialogue(eventId);
  if (ok) {
    const auto mAfter = session_->missionStatus();
    if (mAfter && mAfter->pausedForDialogue && mAfter->pendingDialogue) {
      session_->applyDialogueFocus(*mAfter->pendingDialogue);
    } else {
      session_->clearDialogueFocus(true);
    }
    syncDialogueAnimTimer();
    if (replay_.isRecording()) {
      mnm::shell::BattleReplayCommand cmd;
      cmd.kind = mnm::shell::BattleReplayCommandKind::ackDialogue;
      cmd.dialogueEventId = eventId;
      replay_.recordCommand(cmdTick, cmd);
    }
    dialogue_.reset();
    feedback_ = QStringLiteral("Dialogue acknowledged");
    syncDialogueMusicDucking();
    if (resumeAfterDialogue_ && mAfter && !mAfter->pausedForDialogue &&
        mAfter->outcome == encounter::MissionOutcome::inProgress && !testManualClock_) {
      resumeAfterDialogue_ = false;
      startRenderLoop();
    }
    display();
  }
  return ok;
}

bool PureNativeBattleWindow::saveMissionCheckpointTo(const std::filesystem::path &path) {
  if (!session_ || !session_->isCampaignMission())
    return false;
  const auto res = session_->saveMissionCheckpoint(path);
  return res.durable;
}

bool PureNativeBattleWindow::loadMissionCheckpointFrom(const std::filesystem::path &path) {
  if (!options_.mission.enabled)
    return false;
  const auto meta = game::inspectSaveFile(path);
  if (!meta.valid || meta.format != game::SaveFormatKind::missionCheckpoint) {
    feedback_ = QStringLiteral("Invalid mission checkpoint: %1")
                    .arg(QString::fromStdString(meta.errorDetail));
    refreshHudOnly();
    return false;
  }
  start(path, 0);
  display();
  return session_ && session_->isCampaignMission();
}

std::filesystem::path PureNativeBattleWindow::resolvedCheckpointDir() const {
  if (options_.checkpointDir && !options_.checkpointDir->empty())
    return *options_.checkpointDir;
  return std::filesystem::path("working/pure-native-saves/checkpoints");
}

std::vector<mnm::game::SaveEntryMetadata> PureNativeBattleWindow::availableCheckpoints() const {
  const auto dir = resolvedCheckpointDir();
  std::error_code ec;
  if (!std::filesystem::is_directory(dir, ec))
    return {};
  game::SaveScanOptions scanOpts;
  scanOpts.formatFilter = {
      game::SaveFormatKind::missionCheckpoint,
      game::SaveFormatKind::realmBattleSnapshot,
      game::SaveFormatKind::skirmishSnapshot,
      game::SaveFormatKind::wizardEncounterSnapshot,
      game::SaveFormatKind::worldSnapshot,
  };
  scanOpts.validOnly = true;
  scanOpts.includeUnknownFiles = false;
  scanOpts.sortOrder = game::SaveSortOrder::modifiedDescending;
  try {
    return game::scanSaveDirectory(dir, scanOpts).entries;
  } catch (const std::exception &) {
    return {};
  }
}

bool PureNativeBattleWindow::quickSaveCheckpoint(QString *error) {
  if (error)
    error->clear();
  if (!session_) {
    if (error)
      *error = QStringLiteral("No active battle session");
    return false;
  }
  if (isReplayMode()) {
    feedback_ = QStringLiteral("Replay Viewer is read-only");
    if (error)
      *error = feedback_;
    refreshHudOnly();
    return false;
  }
  const auto dir = resolvedCheckpointDir();
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  if (ec) {
    const QString msg = QStringLiteral("Cannot create checkpoint directory: %1")
                            .arg(QString::fromStdString(ec.message()));
    feedback_ = msg;
    if (error)
      *error = msg;
    refreshHudOnly();
    return false;
  }
  const bool isMission = session_->isCampaignMission();
  const auto path = dir / (isMission ? "quicksave.mis" : "quicksave.mnw");
  const auto res = isMission ? session_->saveMissionCheckpoint(path)
                             : game::writeSnapshot(path, session_->world().state(), true);
  if (!res.durable) {
    const QString msg = QStringLiteral("Quick-save failed: %1")
                            .arg(QString::fromStdString(res.detail));
    feedback_ = msg;
    if (error)
      *error = msg;
    refreshHudOnly();
    return false;
  }
  const auto verified = game::inspectSaveFile(path);
  if (!verified.valid) {
    const QString msg = QStringLiteral("Quick-save verification failed: %1")
                            .arg(QString::fromStdString(verified.errorDetail));
    feedback_ = msg;
    if (error)
      *error = msg;
    refreshHudOnly();
    return false;
  }
  lastQuickSavePath_ = path;
  feedback_ = QStringLiteral("Quick-saved tick %1 (%2)")
                  .arg(session_->tick())
                  .arg(QString::fromUtf8(game::saveFormatName(verified.format).data(),
                                         int(game::saveFormatName(verified.format).size())));
  Q_EMIT checkpointSaved(QString::fromStdString(path.string()));
  refreshHudOnly();
  return true;
}

bool PureNativeBattleWindow::quickLoadCheckpoint(QString *error) {
  if (error)
    error->clear();
  if (!session_) {
    if (error)
      *error = QStringLiteral("No active battle session");
    return false;
  }
  if (isReplayMode()) {
    feedback_ = QStringLiteral("Replay Viewer is read-only");
    if (error)
      *error = feedback_;
    refreshHudOnly();
    return false;
  }
  std::optional<std::filesystem::path> target;
  if (lastQuickSavePath_) {
    const auto meta = game::inspectSaveFile(*lastQuickSavePath_);
    if (meta.valid)
      target = *lastQuickSavePath_;
  }
  if (!target) {
    const auto checkpoints = availableCheckpoints();
    const bool wantMission = session_->isCampaignMission();
    for (const auto &entry : checkpoints) {
      if (wantMission && entry.format == game::SaveFormatKind::missionCheckpoint) {
        target = entry.path;
        break;
      }
      if (!wantMission && entry.format != game::SaveFormatKind::missionCheckpoint) {
        target = entry.path;
        break;
      }
    }
    if (!target && !checkpoints.empty())
      target = checkpoints.front().path;
  }
  if (!target) {
    feedback_ = QStringLiteral("No valid quick-save checkpoint found");
    if (error)
      *error = feedback_;
    refreshHudOnly();
    return false;
  }
  try {
    start(*target, 0);
    display();
    lastQuickSavePath_ = *target;
    return true;
  } catch (const std::exception &e) {
    const QString msg = QStringLiteral("Quick-load failed: %1").arg(QString::fromUtf8(e.what()));
    feedback_ = msg;
    if (error)
      *error = msg;
    refreshHudOnly();
    return false;
  }
}

void PureNativeBattleWindow::ensureSessionInitialized(bool allowFallback) {
  if (session_)
    return;
  const bool rasterMode = mnm::render::GlBlitter::isolatedRecoveryEnabled();
  const bool glReady = !rasterMode && viewport_->ready() && viewport_->context() != nullptr;
  if (!glReady && !rasterMode && !allowFallback)
    return;
  initTimer_->stop();
  try {
    if (options_.replayPath && !options_.replayPath->empty()) {
      QString err;
      if (!loadReplayFrom(*options_.replayPath, &err))
        throw std::runtime_error(err.toStdString());
    } else {
      start(options_.checkpoint, options_.seed);
      display();
    }
    if (options_.smokeTest && !options_.benchmarkReport) {
      QTimer::singleShot(150, qApp, &QCoreApplication::quit);
    } else if (options_.benchmarkReport) {
      QTimer::singleShot(50, this, [this] { beginBenchmarkIfConfigured(); });
    }
  } catch (const std::exception &error) {
    feedback_ = QString::fromUtf8(error.what());
    std::fprintf(stderr, "Pure-native battle initialization failed: %s\n", error.what());
    if (options_.benchmarkReport)
      finishBenchmark(false, feedback_);
    else if (options_.smokeTest)
      QCoreApplication::exit(9);
  }
}

std::optional<QPoint> PureNativeBattleWindow::toScenePoint(const QPoint &widgetPos) const {
  if (!viewport_ || !session_)
    return std::nullopt;
  QPoint scenePt;
  if (!viewport_->imagePoint(QPointF(widgetPos), scenePt, false))
    return std::nullopt;
  return scenePt;
}

std::optional<QPoint> PureNativeBattleWindow::toWidgetPoint(const QPointF &scenePos) const {
  if (!viewport_ || !session_)
    return std::nullopt;
  const QRectF imgRect = viewport_->imageRect();
  const auto &vp = session_->viewport();
  const double sceneW = double(vp.right - vp.left);
  const double sceneH = double(vp.bottom - vp.top);
  if (imgRect.isEmpty() || sceneW <= 0.0 || sceneH <= 0.0)
    return std::nullopt;
  const double nx = (scenePos.x() - double(vp.left)) / sceneW;
  const double ny = (scenePos.y() - double(vp.top)) / sceneH;
  if (nx < 0.0 || nx > 1.0 || ny < 0.0 || ny > 1.0)
    return std::nullopt;
  return QPoint(int(std::lround(imgRect.left() + nx * imgRect.width())),
                int(std::lround(imgRect.top() + ny * imgRect.height())));
}

PureNativeMissionOutcomeCarryover PureNativeBattleWindow::missionOutcomeCarryover() const {
  PureNativeMissionOutcomeCarryover out;
  if (!session_)
    return out;
  const auto m = session_->missionStatus();
  if (!m)
    return out;
  out.isMission = true;
  out.exitedViaPortal = m->exitedViaPortal;
  out.scriptedExperience = m->totalExperience;
  out.awardedIngredients.assign(m->awardedIngredients.begin(), m->awardedIngredients.end());
  out.gainedItems.assign(m->gainedItems.begin(), m->gainedItems.end());
  return out;
}

unsigned PureNativeBattleWindow::spawnWorldObject(command_session::NativeWorldObject object) {
  if (!session_)
    return 0u;
  const unsigned id = session_->spawnWorldObject(std::move(object));
  const auto vis = session_->minimapVisibility();
  const auto prof = session_->encounterProfile();
  lastAudioSnapshot_ = mnm::shell::captureBattleAudioSnapshot(
      session_->committed(), session_->battle(), &vis,
      prof ? &prof->native.terrain : nullptr, prof ? prof->waterLevel : 0u);
  display();
  return id;
}

std::uint32_t PureNativeBattleWindow::spawnDoor(mnm::game::DoorInstance spec) {
  if (!session_ || !session_->isCampaignMission())
    return 0u;
  const std::uint32_t id = session_->spawnDoor(std::move(spec));
  display();
  return id;
}

void PureNativeBattleWindow::grantMissionItem(std::int32_t objectId) {
  if (!session_ || !session_->missionSession())
    return;
  session_->missionSession()->grantItem(objectId);
  refreshHudOnly();
}

void PureNativeBattleWindow::centerCameraOnCell(mnm::game::Point cell) {
  if (!session_)
    return;
  session_->centerCameraOnCell(cell);
  display();
}

QRect PureNativeBattleWindow::toSceneRect(const QRect &widgetRect) const {
  if (!viewport_ || !session_)
    return {};
  const QRectF imgRect = viewport_->imageRect();
  if (imgRect.isEmpty())
    return {};
  const QRectF clipped = QRectF(widgetRect.normalized()).intersected(imgRect);
  if (clipped.isEmpty())
    return {};
  QPoint tl, br;
  if (!viewport_->imagePoint(clipped.topLeft(), tl, true) ||
      !viewport_->imagePoint(clipped.bottomRight(), br, true))
    return {};
  const auto &vp = session_->viewport();
  const QRect sceneBounds(vp.left, vp.top, vp.right - vp.left, vp.bottom - vp.top);
  return QRect(tl, br).normalized().intersected(sceneBounds);
}

void PureNativeBattleWindow::pause() {
  timer_->stop();
  syncDialogueAnimTimer();
  refreshReplayBar();
}

void PureNativeBattleWindow::togglePlayPause() {
  if (!session_)
    return;
  if (isReplayMode()) {
    if (timer_->isActive()) {
      pause();
    } else {
      if (replay_.atEnd())
        seekReplayTo(0u);
      startRenderLoop();
      refreshReplayBar();
    }
    return;
  }
  if (const auto m = session_->missionStatus(); m && m->pausedForDialogue) {
    pause();
    feedback_ = QStringLiteral("Acknowledge mission dialogue first (Skip / Space)");
    return;
  }
  if (timer_->isActive()) {
    pause();
  } else if (session_->battle() && session_->battle()->result == BattleResult::playing) {
    startRenderLoop();
  }
}

void PureNativeBattleWindow::setSpeed(double multiplier) {
  speedMultiplier_ = std::clamp(multiplier, 0.25, 4.0);
  frameClock_.setSpeedMultiplier(speedMultiplier_);
  refreshReplayBar();
}

void PureNativeBattleWindow::start(std::optional<std::filesystem::path> checkpoint,
                                   std::uint32_t seed) {
  pause();
  statusOverlayState_.startedMs.clear();
  statusOverlayState_.anyPulsing = false;
  if (statusPulseTimer_)
    statusPulseTimer_->stop();
  showIdleCreatureFeedback({});
  const bool rasterMode = mnm::render::GlBlitter::isolatedRecoveryEnabled();
  const bool useSharedGl = !rasterMode && viewport_->ready() && viewport_->context() != nullptr;
  QOpenGLContext *shareContext = useSharedGl ? viewport_->context() : nullptr;

  auto buildRequest = [&]() {
    auto req = mnm::shell::buildRealmBattleRequest(*activeScenario_, options_.summonRoster);
    if (options_.multiplayerRegionId) {
      req.realm = "Multiplayer";
      req.section.clear();
      req.regionId = *options_.multiplayerRegionId;
    }
    if (req.regionId.has_value())
      req.regionSeed = seed;
    if (options_.wizards.size() >= 2u && options_.wizards.size() <= 8u) {
      req.wizards.clear();
      req.wizards.reserve(options_.wizards.size());
      for (const auto &ws : options_.wizards) {
        encounter::WizardSlotSpec spec;
        spec.wizardPath = ws.wizardPath;
        spec.team = ws.team;
        spec.human = ws.human;
        spec.useAuthenticSpellbook = ws.useAuthenticSpellbook;
        req.wizards.push_back(std::move(spec));
      }
    }
    if (options_.spellbox.enabled) {
      req.enableFullSpellbook = true;
      req.enableStrategicAI = true;
      req.poolCapacity = std::max(req.poolCapacity, 20u);
      req.startingMana = std::max(1u, options_.spellbox.startingMana);
      req.defaultCastWindup = options_.spellbox.defaultCastWindup;
      req.talismans = options_.spellbox.talismans;
      req.grantIngredients = options_.spellbox.grantIngredients;
      req.extraSpells = options_.spellbox.extraSpells;
      req.playerTalismanAssignments = options_.spellbox.talismanAssignments;
      req.playerControlLimit = options_.spellbox.controlLimit;
      req.playerMaxHealth = options_.spellbox.maxHealth;
    }
    if (options_.fullSpellbookOverride)
      req.enableFullSpellbook = *options_.fullSpellbookOverride;
    if (options_.strategicAiOverride)
      req.enableStrategicAI = *options_.strategicAiOverride;
    if (options_.powerPointsOnlyOverride)
      req.powerPointsOnly = *options_.powerPointsOnlyOverride;
    else if (options_.mission.enabled)
      req.powerPointsOnly = true;
    if (options_.poolCapacityOverride)
      req.poolCapacity = std::max(4u, *options_.poolCapacityOverride);
    if (options_.startingManaOverride)
      req.startingMana = std::clamp(*options_.startingManaOverride, 50u, 10000u);
    const unsigned wizardCount =
        !req.wizards.empty() ? unsigned(req.wizards.size()) : 2u;
    if (req.initialGuards.empty() && !req.summonRoster.empty()) {
      std::vector<unsigned> guardable;
      guardable.reserve(req.summonRoster.size());
      for (unsigned sp : req.summonRoster)
        if (sp != 22u)
          guardable.push_back(sp);
      if (!guardable.empty()) {
        if (wizardCount <= 2u) {
          req.initialGuards = {{guardable.front(), 0u}, {guardable.back(), 1u}};
        } else {
          req.initialGuards.reserve(wizardCount);
          for (unsigned w = 0u; w < wizardCount; ++w)
            req.initialGuards.push_back({guardable[w % guardable.size()], w});
        }
      }
    }
    const unsigned minCap = wizardCount + unsigned(req.initialGuards.size()) + 1u;
    req.poolCapacity = std::clamp(std::max(req.poolCapacity, minCap), 4u, 32u);
    return req;
  };

  auto buildMissionOptions = [&](std::uint32_t missionSeed) {
    encounter::InstalledMissionLoadOptions mopts;
    mopts.realm = options_.mission.realm.empty() ? std::string("Celtic") : options_.mission.realm;
    mopts.regionId = options_.mission.regionId;
    mopts.difficulty = options_.mission.difficulty;
    mopts.seed = missionSeed;
    mopts.autoCompleteDialogue = false;
    mopts.startEnemyWizardDormant = true;
    mopts.poolCapacity = 32u;
    if (options_.spellbox.enabled) {
      mopts.startingMana = std::max(1u, options_.spellbox.startingMana);
      mopts.defaultCastWindup = options_.spellbox.defaultCastWindup;
      mopts.talismans = options_.spellbox.talismans;
      mopts.grantIngredients = options_.spellbox.grantIngredients;
      mopts.extraSpells = options_.spellbox.extraSpells;
      mopts.playerTalismanAssignments = options_.spellbox.talismanAssignments;
      mopts.playerControlLimit = options_.spellbox.controlLimit;
      mopts.playerMaxHealth = options_.spellbox.maxHealth;
    }
    return mopts;
  };

  std::unique_ptr<EncounterScene> next;
  QString missionFallbackNote;
  if (options_.mission.enabled) {
    const auto mopts = buildMissionOptions(seed);
    if (checkpoint && encounter::isMissionCheckpointFile(*checkpoint)) {
      next = EncounterScene::openMissionUnique(install_, mopts, *checkpoint, shareContext);
    } else if (!checkpoint) {
      try {
        next = EncounterScene::createMissionUnique(install_, mopts, shareContext);
      } catch (const std::exception &e) {
        missionFallbackNote =
            QStringLiteral("Mission script fallback (%1) • Playing realm skirmish")
                .arg(QString::fromUtf8(e.what()));
      }
    }
  }

  if (!next) {
    game::State initialState =
        checkpoint ? game::readSnapshot(*checkpoint)
                   : (activeScenario_ && activeScenario_->isRealmBattle)
                         ? encounter::newRealmBattle(install_, buildRequest(), seed)
                         : encounter::newBattle(install_, mode_, seed);
    next = std::make_unique<EncounterScene>(install_, std::move(initialState), shareContext);
  }
  const auto status = next->battle();
  if (!status)
    throw std::invalid_argument("Load a human versus AI battle save");
  mode_ = encounter::battleMode(next->world().state().campaign);
  if (!status->realmLabel.empty()) {
    if (!activeScenario_ || !activeScenario_->isRealmBattle ||
        (activeScenario_->realm + "/" + activeScenario_->section) != status->realmLabel) {
      if (status->spellbookEnabled) {
        for (const auto &sc : scenarios_) {
          if (sc.isRealmBattle && sc.fullSpellbook &&
              (sc.realm + "/" + sc.section) == status->realmLabel) {
            activeScenario_ = sc;
            break;
          }
        }
      }
      if (!activeScenario_ ||
          (activeScenario_->realm + "/" + activeScenario_->section) != status->realmLabel) {
        if (auto matched = mnm::shell::findPureNativeScenario(scenarios_, status->realmLabel))
          activeScenario_ = *matched;
      }
    }
  } else {
    activeScenario_.reset();
  }
  if (modeCombo_)
    modeCombo_->setCurrentIndex(modeComboIndex(mode_));
  syncScenarioControls();

  const auto missionInfo = next->missionStatus();
  const QString titleSuffix =
      missionInfo
          ? QStringLiteral("%1 • Campaign Mission")
                .arg(QString::fromStdString(missionInfo->regionName))
          : !status->realmLabel.empty()
                ? QStringLiteral("%1 • Realm battle").arg(QString::fromStdString(status->realmLabel))
                : mode_ == encounter::BattleMode::roster
                      ? QStringLiteral("Celtic Plains • Multi-species roster")
                      : mode_ == encounter::BattleMode::veterancy
                            ? QStringLiteral("Celtic Plains • Creature veterancy")
                            : mode_ == encounter::BattleMode::power
                                  ? QStringLiteral("Celtic Plains • Place of Power")
                                  : QStringLiteral("Celtic Plains • Wizard battle");
  setWindowTitle(QStringLiteral("Magic & Mayhem (Pure Native) — %1").arg(titleSuffix));

  // Release any previous GPU frame lease before destroying the previous GlBlitter.
  viewport_->setGpuFrame({});
  if (audio_)
    audio_->clearLoops();
  session_ = std::move(next);
  gpuDirect_ = useSharedGl;
  syncAudioListener();
  syncTerrainAmbient();
  const auto vis = session_->minimapVisibility();
  const auto prof = session_->encounterProfile();
  lastAudioSnapshot_ = mnm::shell::captureBattleAudioSnapshot(
      session_->committed(), session_->battle(), &vis,
      prof ? &prof->native.terrain : nullptr, prof ? prof->waterLevel : 0u);
  if (music_) {
    const std::string musicLabel =
        !status->realmLabel.empty() ? status->realmLabel : std::string("Celtic/Plains");
    music_->enterBattleForLabel(musicLabel, 150);
  }

  seed_->setText(QString::number(session_->committed().seed));
  seed_->clearFocus();
  members_ = {status->wizard};
  controlGroups_.clearAll();
  activeControlGroup_.reset();
  lastHudSnapshot_ = {};
  lastHoverHint_ = {};
  lastMissionRewardCount_ = missionInfo ? missionInfo->rewardHistory.size() : 0u;
  lastMissionDoorEventCount_ = missionInfo ? missionInfo->doorEventHistory.size() : 0u;
  hovered_.reset();
  dialogue_.reset();
  nativeDialogue_.reset();
  if (dialogueCard_)
    dialogueCard_->clearCard();
  if (confirmModal_) {
    pendingConfirmYes_ = {};
    confirmModal_->clearModal();
  }
  if (router_)
    router_->setSuspended(false);
  resumeAfterDialogue_ = false;
  resumeAfterMenu_ = false;
  resumeAfterConfirm_ = false;
  awaitingDeathFinale_ = false;
  cancel();
  if (!checkpoint && options_.openingDialogue && options_.openingDialogue->active &&
      !options_.smokeTest && !options_.benchmarkReport) {
    nativeDialogue_ = *options_.openingDialogue;
    options_.openingDialogue.reset();
    if (nativeDialogue_->eventId == 0u)
      nativeDialogue_->eventId = 1u;
    resumeAfterDialogue_ = !isReplayMode();
    if (router_)
      router_->setSuspended(true);
  }
  syncDialogueMusicDucking();
  if (missionInfo) {
    feedback_ = checkpoint
                    ? QStringLiteral("Mission checkpoint resumed (%1, tick %2)")
                          .arg(QString::fromStdString(missionInfo->regionName))
                          .arg(session_->tick())
                    : QStringLiteral("%1 • Scripted campaign mission active")
                          .arg(QString::fromStdString(missionInfo->regionName));
  } else if (!missionFallbackNote.isEmpty()) {
    feedback_ = missionFallbackNote;
  } else {
    feedback_ = checkpoint
                    ? QStringLiteral("Battle loaded (pure native)")
                    : QStringLiteral("Pure native • Defeat the red wizard. Protect your blue wizard.");
  }

  replay_.reset();
  lastAutoSavedReplayPath_.reset();
  if (!options_.smokeTest && !options_.benchmarkReport)
    beginReplayRecording();
  refreshReplayBar();

  // Live interactive battles should begin running immediately unless paused for an
  // active dialogue card, modal overlay, replay playback, or deterministic test harness.
  const bool hasDialoguePause =
      (nativeDialogue_ && nativeDialogue_->active) ||
      (missionInfo && missionInfo->pausedForDialogue);
  const bool overlayBlocking =
      (confirmModal_ && confirmModal_->modalActive()) ||
      (miniMenu_ && !miniMenu_->isHidden()) ||
      (preferencesOverlay_ && !preferencesOverlay_->isHidden());
  if (!testManualClock_ && !options_.smokeTest && !options_.benchmarkReport &&
      !isReplayMode() && !hasDialoguePause && !overlayBlocking &&
      status->result == BattleResult::playing) {
    startRenderLoop();
  }
  if (viewport_)
    viewport_->setFocus();
}

void PureNativeBattleWindow::action(const std::function<void()> &run) {
  if (!session_)
    return;
  try {
    run();
    display();
  } catch (const std::exception &error) {
    pause();
    feedback_ = QString::fromUtf8(error.what());
    refreshHudOnly();
  }
}

void PureNativeBattleWindow::file(bool save) {
  if (!session_)
    return;
  const bool wasRunning = isBattleRunning();
  pause();
  router_->setSuspended(true);
  QFileDialog dialog(this, save ? QStringLiteral("Save battle") : QStringLiteral("Load battle"));
  dialog.setOption(QFileDialog::DontUseNativeDialog);
  dialog.setAcceptMode(save ? QFileDialog::AcceptSave : QFileDialog::AcceptOpen);
  dialog.setFileMode(save ? QFileDialog::AnyFile : QFileDialog::ExistingFile);
  const bool isMission = session_->isCampaignMission();
  dialog.setNameFilter(
      QStringLiteral("Native battle & mission checkpoints (*.mnw *.mis);;All files (*)"));
  dialog.setDefaultSuffix(isMission ? QStringLiteral("mis") : QStringLiteral("mnw"));
  std::error_code ec;
  const auto ckDir = resolvedCheckpointDir();
  if (std::filesystem::is_directory(ckDir, ec))
    dialog.setDirectory(QString::fromStdString(ckDir.string()));
  const int accepted = dialog.exec();
  router_->setSuspended(false);
  if (!accepted) {
    if (wasRunning && canAutoResumeBattle()) {
      startRenderLoop();
      if (viewport_)
        viewport_->setFocus();
      refreshHudOnly();
    }
    return;
  }
  const auto path = std::filesystem::path(dialog.selectedFiles().first().toStdString());
  if (!save) {
    const auto meta = game::inspectSaveFile(path);
    const bool loadable =
        meta.valid && (meta.format == game::SaveFormatKind::missionCheckpoint ||
                       meta.format == game::SaveFormatKind::realmBattleSnapshot ||
                       meta.format == game::SaveFormatKind::skirmishSnapshot ||
                       meta.format == game::SaveFormatKind::wizardEncounterSnapshot ||
                       meta.format == game::SaveFormatKind::worldSnapshot);
    if (!loadable) {
      feedback_ = QStringLiteral("Invalid battle checkpoint: %1")
                      .arg(QString::fromStdString(
                          meta.errorDetail.empty()
                              ? std::string("unsupported save format")
                              : meta.errorDetail));
      refreshHudOnly();
      return;
    }
    start(path, 0);
    lastQuickSavePath_ = path;
    return;
  }
  const auto result = isMission ? session_->saveMissionCheckpoint(path)
                                : game::writeSnapshot(path, session_->world().state(), true);
  if (result.durable) {
    lastQuickSavePath_ = path;
    Q_EMIT checkpointSaved(QString::fromStdString(path.string()));
  }
  feedback_ = result.durable ? QStringLiteral("Saved tick %1").arg(session_->tick())
                             : QString::fromStdString(result.detail);
}

void PureNativeBattleWindow::choose(unsigned spell) {
  if (!session_)
    return;
  if (isReplayMode()) {
    feedback_ = QStringLiteral("Replay Viewer is read-only");
    return;
  }
  const auto status = *session_->battle();
  const auto wizard = status.wizard;
  members_ = {wizard};
  if (aiming_ && *aiming_ == spell) {
    if (audio_)
      audio_->play(mnm::shell::BattleAudioCue::spellClick, -700);
    cancel();
    return;
  }
  cancel();
  aiming_ = spell;
  if (audio_)
    audio_->play(mnm::shell::BattleAudioCue::spellClick, -700);
  if (auto *ms = session_->missionSession()) {
    if (command_session::isSummonSpell(spell))
      ms->setSelectedCreatureType(static_cast<std::int32_t>(spell));
  }
  recordMissionTutorialAction("SPELL_SELECTED", static_cast<std::int32_t>(spell));
  if (router_)
    router_->syncCursor();
  if (audio_)
    audio_->playSystem(mnm::audio::SystemSoundCue::spellClick, -500);
  if (command_session::isSummonSpell(spell)) {
    feedback_ = QStringLiteral("Summon %1 • Right-click ground to place (Left-click or Esc to cancel)")
                    .arg(QString::fromLatin1(encounter::creatureName(spell)));
  } else {
    const QString sname = QString::fromLatin1(spellName(spell));
    if (command_session::spellTargetsGround(spell)) {
      feedback_ = QStringLiteral("%1 • Right-click ground target (Left-click or Esc to cancel)")
                      .arg(sname);
    } else if (spell == 41) {
      feedback_ = QStringLiteral("Cure • Right-click an injured ally (Left-click or Esc to cancel)");
    } else if (spell == 42) {
      feedback_ =
          QStringLiteral("Blood Lust • Right-click a friendly creature (Left-click or Esc to cancel)");
    } else {
      bool hostile = true;
      for (const auto &entry : status.learnedSpells) {
        if (entry.spellId == spell) {
          hostile = entry.hostile;
          break;
        }
      }
      feedback_ = hostile
                      ? QStringLiteral("%1 • Right-click an enemy (Left-click or Esc to cancel)")
                            .arg(sname)
                      : QStringLiteral("%1 • Right-click a friendly unit (Left-click or Esc to cancel)")
                            .arg(sname);
    }
  }
}

void PureNativeBattleWindow::cancel() {
  aiming_.reset();
  directive_ = hud::CommanderDirective::none;
  if (session_)
    session_->setHoveredGroundTarget(std::nullopt);
  if (router_) {
    router_->resetTransientState();
    router_->syncCursor();
  }
  feedback_.clear();
}

void PureNativeBattleWindow::setCommander(bool enabled) {
  cancel();
  commanderEnabled_ = enabled;
  if (!enabled && members_.size() > 1)
    members_.resize(1);
  if (session_)
    display();
}

bool PureNativeBattleWindow::friendlySelectable(SceneIdentity id) const {
  if (!session_ || !session_->selectable(id))
    return false;
  return session_->committed().world.creatures.at(id.slot).ai.owner == 0;
}

bool PureNativeBattleWindow::friendlyCreature(SceneIdentity id) const {
  if (!friendlySelectable(id))
    return false;
  const auto &a = session_->committed().world.creatures.at(id.slot).ai;
  return encounter::isCombatCreature(a.type);
}

void PureNativeBattleWindow::assignControlGroup(int group, bool append) {
  action([&] { handleControlGroupAssign(group, append); });
}

void PureNativeBattleWindow::recallControlGroup(int group, bool focusCamera) {
  action([&] { handleControlGroupRecall(group, focusCamera); });
}

void PureNativeBattleWindow::cycleIdleCreature() {
  action([this] { handleCycleIdleCreature(); });
}

void PureNativeBattleWindow::handleControlGroupAssign(int group, bool append) {
  if (!session_ || group < 1 || group > hud::ControlGroupManager::kGroupCount)
    return;
  const auto status = session_->battle();
  if (!status || status->result != BattleResult::playing)
    return;

  std::vector<hud::UnitId> eligible;
  eligible.reserve(members_.size());
  for (const auto &sid : members_) {
    if (friendlySelectable(sid))
      eligible.push_back(toHudUnitId(sid));
  }
  if (eligible.empty()) {
    feedback_ = QStringLiteral("Select friendly units to assign to group %1").arg(group);
    return;
  }

  if (append)
    controlGroups_.append(group, eligible);
  else
    controlGroups_.assign(group, eligible);

  std::size_t liveCount = 0;
  for (const auto &uid : controlGroups_.recall(group, nullptr)) {
    if (friendlySelectable(fromHudUnitId(uid)))
      ++liveCount;
  }
  activeControlGroup_ = group;
  if (audio_)
    audio_->play(mnm::shell::BattleAudioCue::orderClick, -900);
  feedback_ = liveCount == 1
                  ? QStringLiteral("Group %1: 1 unit").arg(group)
                  : QStringLiteral("Group %1: %2 units").arg(group).arg(liveCount);
}

void PureNativeBattleWindow::handleControlGroupRecall(int group, bool focusCamera) {
  if (!session_ || group < 1 || group > hud::ControlGroupManager::kGroupCount)
    return;
  const auto status = session_->battle();
  if (!status || status->result != BattleResult::playing)
    return;

  std::vector<SceneIdentity> recalled;
  std::vector<hud::UnitId> recalledIds;
  for (const auto &uid : controlGroups_.recall(group, nullptr)) {
    const auto sid = fromHudUnitId(uid);
    if (friendlySelectable(sid)) {
      recalled.push_back(sid);
      recalledIds.push_back(uid);
    }
  }
  if (recalled.empty()) {
    feedback_ = QStringLiteral("Group %1 is empty").arg(group);
    return;
  }

  cancel();
  if (!commanderEnabled_ && recalled.size() > 1) {
    recalled.resize(1);
    recalledIds.resize(1);
  }
  members_ = std::move(recalled);
  activeControlGroup_ = group;
  syncMissionSelectionToTutorial();
  if (!members_.empty())
    recordMissionTutorialAction("CREATURE_SELECTED");

  if (focusCamera) {
    std::optional<hud::CellCoord> target =
        hud::ControlGroupManager::centroidOf(recalledIds, lastHudSnapshot_);
    if (!target) {
      const auto pos = session_->committed().world.creatures.at(members_.front().slot).ai.position;
      target = hud::CellCoord{pos.x, pos.y, pos.z};
    }
    session_->centerCameraOnCell({target->x, target->y, target->z});
    feedback_ = QStringLiteral("Centered on group %1 (%2)").arg(group).arg(members_.size());
  } else {
    feedback_ = members_.size() == 1
                    ? QStringLiteral("Group %1 selected (1 unit)").arg(group)
                    : QStringLiteral("Group %1 selected (%2 units)").arg(group).arg(members_.size());
  }
}

void PureNativeBattleWindow::handleCycleIdleCreature() {
  if (!session_)
    return;
  const auto status = session_->battle();
  if (!status || status->result != BattleResult::playing)
    return;

  if (lastHudSnapshot_.units.empty())
    refreshHudOnly();

  hud::HudSnapshot localSnap = lastHudSnapshot_;
  for (auto &u : localSnap.units) {
    if (!friendlyCreature(fromHudUnitId(u.id)))
      u.selectable = false;
  }

  std::vector<hud::UnitId> currentSelection;
  currentSelection.reserve(members_.size());
  for (const auto &sid : members_)
    currentSelection.push_back(toHudUnitId(sid));

  const auto nextIdle = controlGroups_.cycleIdleCreature(localSnap, currentSelection);
  if (!nextIdle) {
    feedback_ = QStringLiteral("No idle creatures");
    showIdleCreatureFeedback(QStringLiteral("No idle creatures"));
    return;
  }

  const auto sid = fromHudUnitId(*nextIdle);
  if (!friendlyCreature(sid)) {
    feedback_ = QStringLiteral("No idle creatures");
    showIdleCreatureFeedback(QStringLiteral("No idle creatures"));
    return;
  }

  cancel();
  members_ = {sid};
  activeControlGroup_.reset();
  syncMissionSelectionToTutorial();
  recordMissionTutorialAction("CREATURE_SELECTED");
  const auto pos = session_->committed().world.creatures.at(sid.slot).ai.position;
  session_->centerCameraOnCell({pos.x, pos.y, pos.z});

  QString unitName = QStringLiteral("Creature");
  for (const auto &u : lastHudSnapshot_.units) {
    if (u.id == *nextIdle && !u.name.isEmpty()) {
      unitName = u.name;
      break;
    }
  }
  feedback_ = QStringLiteral("Idle %1 #%2").arg(unitName).arg(sid.slot);
  showIdleCreatureFeedback(QStringLiteral("%1 selected").arg(unitName));
}

std::optional<int>
PureNativeBattleWindow::resolveActiveControlGroup(const hud::HudSnapshot &snapshot) {
  if (members_.empty()) {
    activeControlGroup_.reset();
    return std::nullopt;
  }

  std::vector<hud::UnitId> selectedIds;
  selectedIds.reserve(members_.size());
  for (const auto &sid : members_)
    selectedIds.push_back(toHudUnitId(sid));

  auto matchesGroup = [&](int g) {
    const auto groupUnits = controlGroups_.recall(g, &snapshot);
    if (groupUnits.empty() || groupUnits.size() != selectedIds.size())
      return false;
    for (const auto &uid : selectedIds) {
      if (std::find(groupUnits.begin(), groupUnits.end(), uid) == groupUnits.end())
        return false;
    }
    return true;
  };

  if (activeControlGroup_ && matchesGroup(*activeControlGroup_))
    return activeControlGroup_;

  for (int g = 1; g <= hud::ControlGroupManager::kGroupCount; ++g) {
    if (matchesGroup(g)) {
      activeControlGroup_ = g;
      return activeControlGroup_;
    }
  }
  activeControlGroup_.reset();
  return std::nullopt;
}

std::vector<hud::UnitId> PureNativeBattleWindow::pickBoxFriendly(const QRect &widgetBounds) const {
  std::vector<hud::UnitId> result;
  if (!session_)
    return result;
  const QRect area = toSceneRect(widgetBounds);
  if (area.isEmpty())
    return result;
  for (const auto &entry : session_->frame().queue) {
    const auto &id = entry.actor;
    if (!id || !entry.draw.visible || !friendlyCreature(*id))
      continue;
    const auto uid = toHudUnitId(*id);
    if (std::find(result.begin(), result.end(), uid) != result.end())
      continue;
    const auto &art = session_->scene().resources().resident(entry.draw.resource);
    const auto &f = std::get<assets::Sprite>(art.image).frames.at(entry.draw.frame);
    const int left = entry.draw.anchorX - f.originX;
    const auto exposed = [&](const auto &run) {
      const int y = entry.draw.anchorY - f.originY + int(run.row);
      if (y < area.top() || y > area.bottom())
        return false;
      for (int x = std::max(left + int(run.left), area.left());
           x < left + int(run.right) && x <= area.right(); ++x)
        if (session_->pickActor(x, y) == id)
          return true;
      return false;
    };
    if (std::any_of(f.opaqueRuns.begin(), f.opaqueRuns.end(), exposed))
      result.push_back(uid);
  }
  return result;
}

void PureNativeBattleWindow::selectGroup(std::optional<QRect> widgetBounds) {
  if (!session_)
    return;
  cancel();
  members_.clear();
  if (!widgetBounds) {
    const auto &state = session_->committed();
    for (unsigned slot = 0; slot < state.world.creatures.size(); ++slot) {
      const SceneIdentity id{game::Family::creature, slot, state.generations.at(slot)};
      if (friendlyCreature(id))
        members_.push_back(id);
    }
    syncMissionSelectionToTutorial();
    if (!members_.empty())
      recordMissionTutorialAction("CREATURE_SELECTED");
    return;
  }
  for (const auto &uid : pickBoxFriendly(*widgetBounds))
    members_.push_back(fromHudUnitId(uid));
  syncMissionSelectionToTutorial();
  if (!members_.empty()) {
    recordMissionTutorialAction("DRAG_SELECTION");
    recordMissionTutorialAction("CREATURE_SELECTED");
  }
}

void PureNativeBattleWindow::handleActorClick(const QPoint &widgetPos, bool shiftToggle) {
  const auto status = *session_->battle();
  if (status.result != BattleResult::playing)
    return;
  const auto scenePos = toScenePoint(widgetPos);
  if (!scenePos)
    return;
  auto hit = session_->pickActor(scenePos->x(), scenePos->y());
  if (!hit && !session_->pickPortal(scenePos->x(), scenePos->y()) &&
      !session_->pickDoor(scenePos->x(), scenePos->y()) &&
      !session_->pickWorldObject(scenePos->x(), scenePos->y())) {
    hit = session_->pickActorPe32(scenePos->x(), scenePos->y());
  }
  const auto selected = selection();
  if (shiftToggle && commanderEnabled_) {
    if (!hit || !friendlyCreature(*hit))
      return;
    if (selected && !friendlyCreature(*selected))
      members_.clear();
    const auto it = std::find(members_.begin(), members_.end(), *hit);
    if (it == members_.end())
      members_.push_back(*hit);
    else
      members_.erase(it);
  } else {
    members_.clear();
    if (hit)
      members_.push_back(*hit);
  }
  syncMissionSelectionToTutorial();
  if (!members_.empty())
    recordMissionTutorialAction("CREATURE_SELECTED");
  feedback_.clear();
}

void PureNativeBattleWindow::handleOrderClick(const QPoint &widgetPos, bool queued) {
  if (isReplayMode()) {
    feedback_ = QStringLiteral("Replay Viewer is read-only");
    return;
  }
  const auto status = *session_->battle();
  if (status.result != BattleResult::playing)
    return;
  const auto scenePos = toScenePoint(widgetPos);
  if (!scenePos)
    return;
  const auto selected = selection();
  const auto directive = std::exchange(directive_, hud::CommanderDirective::none);
  aiming_.reset();
  if (!selected || !session_->selectable(*selected) ||
      session_->committed().world.creatures.at(selected->slot).ai.owner != 0) {
    feedback_ = QStringLiteral("Select one of your blue units first");
    return;
  }
  const std::uint32_t cmdTick = session_->tick();
  const auto portalTarget =
      directive == hud::CommanderDirective::none ? session_->pickPortal(scenePos->x(), scenePos->y())
                                                 : std::nullopt;
  const auto doorTarget =
      (!portalTarget && directive == hud::CommanderDirective::none)
          ? session_->pickDoor(scenePos->x(), scenePos->y())
          : std::nullopt;
  const auto objectTarget =
      (!portalTarget && !doorTarget && directive == hud::CommanderDirective::none)
          ? session_->pickWorldObject(scenePos->x(), scenePos->y())
          : std::nullopt;
  const std::size_t doorEventsBefore =
      (session_->missionSession() != nullptr)
          ? session_->missionSession()->doorEventHistory().size()
          : 0u;
  const auto order = session_->requestGroup(members_, scenePos->x(), scenePos->y(),
                                            toEncounterFormation(formation_),
                                            toEncounterDirective(directive), queued);
  if (!order) {
    feedback_ = QStringLiteral("Order unavailable here");
  } else {
    syncMissionSelectionToTutorial();
    if (std::holds_alternative<SceneIdentity>(*order)) {
      if (directive != hud::CommanderDirective::guard)
        recordMissionTutorialAction("ATTACK_ORDER");
    } else {
      recordMissionTutorialAction("MOVEMENT_ORDER");
      const auto &creatures = session_->committed().world.creatures;
      for (const auto &sid : members_) {
        if (sid.slot < creatures.size() && creatures[sid.slot].ai.flying != 0) {
          recordMissionTutorialAction("FLYING_ORDER");
          break;
        }
      }
    }
    if (replay_.isRecording()) {
      mnm::shell::BattleReplayCommand cmd;
      cmd.members = members_;
      cmd.queued = queued;
      if (const auto *tgt = std::get_if<SceneIdentity>(&*order)) {
        cmd.kind = mnm::shell::BattleReplayCommandKind::targetGroup;
        cmd.target = *tgt;
        cmd.guard = (directive == hud::CommanderDirective::guard);
      } else {
        cmd.kind = mnm::shell::BattleReplayCommandKind::moveGroup;
        cmd.cell = std::get<game::Point>(*order);
        cmd.formation = toEncounterFormation(formation_);
        cmd.patrol = (directive == hud::CommanderDirective::patrol);
      }
      replay_.recordCommand(cmdTick, cmd);
    }
    const bool immediateDoorEvent =
        (session_->missionSession() != nullptr) &&
        session_->missionSession()->doorEventHistory().size() > doorEventsBefore;
    if (immediateDoorEvent) {
      syncMissionDoorEvents();
    } else {
      if (audio_)
        audio_->play(mnm::shell::BattleAudioCue::orderClick, -800);
      if (directive == hud::CommanderDirective::guard) {
        feedback_ = QStringLiteral("Guarding #%1").arg(std::get<SceneIdentity>(*order).slot);
      } else if (directive == hud::CommanderDirective::patrol) {
        feedback_ = QStringLiteral("Patrol ordered");
      } else if (portalTarget) {
        feedback_ = portalTarget->locationName.empty()
                        ? QStringLiteral("Entering open mission portal")
                        : QStringLiteral("Entering portal (%1)")
                              .arg(QString::fromStdString(portalTarget->locationName));
      } else if (doorTarget) {
        const QString doorLabel = doorTarget->name.empty()
                                      ? QStringLiteral("Gate")
                                      : QString::fromStdString(doorTarget->name);
        if (doorTarget->state == mnm::game::DoorState::open ||
            doorTarget->state == mnm::game::DoorState::opening) {
          feedback_ = QStringLiteral("Closing %1").arg(doorLabel);
        } else if (doorTarget->lockMode == mnm::game::DoorLockMode::scriptSealed) {
          feedback_ = QStringLiteral("%1 is sealed by magic").arg(doorLabel);
        } else if (doorTarget->lockMode == mnm::game::DoorLockMode::keyObject) {
          feedback_ = QStringLiteral("Unlocking %1").arg(doorLabel);
        } else {
          feedback_ = QStringLiteral("Opening %1").arg(doorLabel);
        }
      } else if (objectTarget) {
        const QString objLabel = QString::fromStdString(objectTarget->label);
        if (objectTarget->destructible)
          feedback_ = QStringLiteral("Attacking %1").arg(objLabel);
        else if (objectTarget->category == command_session::NativeWorldObjectKind::chest)
          feedback_ = QStringLiteral("Opening %1").arg(objLabel);
        else
          feedback_ = QStringLiteral("Collecting %1").arg(objLabel);
      } else {
        feedback_ = (queued ? QStringLiteral("Queued ") : QStringLiteral("Ordered ")) +
                    describeOrder(*order);
      }
    }
  }
}

void PureNativeBattleWindow::syncMissionDoorEvents() {
  if (!session_ || !session_->missionSession())
    return;
  const auto *ms = session_->missionSession();
  const auto &history = ms->doorEventHistory();
  if (history.size() <= lastMissionDoorEventCount_)
    return;
  const bool pausedDlg = ms->pausedForDialogue();
  for (std::size_t i = lastMissionDoorEventCount_; i < history.size(); ++i) {
    const auto &ev = history[i];
    const auto *door = ms->doors().findDoor(ev.doorId);
    const QString label = (door && !door->name.empty())
                              ? QString::fromStdString(door->name)
                              : QStringLiteral("Gate");
    switch (ev.kind) {
    case mnm::game::DoorEventKind::unlocked:
      if (!pausedDlg) {
        const QString msg = hudAssets_.messageText(0u);
        feedback_ = msg.isEmpty() ? QStringLiteral("Unlocked %1").arg(label)
                                  : QStringLiteral("Unlocked %1 • %2").arg(label, msg);
      }
      if (audio_)
        audio_->play(mnm::shell::BattleAudioCue::itemPickup, -450);
      break;
    case mnm::game::DoorEventKind::opening:
    case mnm::game::DoorEventKind::opened:
      if (!pausedDlg)
        feedback_ = QStringLiteral("Opened %1").arg(label);
      if (audio_ && ev.kind == mnm::game::DoorEventKind::opening)
        audio_->play(mnm::shell::BattleAudioCue::bury, -450);
      break;
    case mnm::game::DoorEventKind::closing:
    case mnm::game::DoorEventKind::closed:
      if (!pausedDlg)
        feedback_ = QStringLiteral("Closed %1").arg(label);
      if (audio_ && ev.kind == mnm::game::DoorEventKind::closing)
        audio_->play(mnm::shell::BattleAudioCue::bury, -500);
      break;
    case mnm::game::DoorEventKind::destroyed:
      if (!pausedDlg)
        feedback_ = QStringLiteral("%1 opened").arg(label);
      if (audio_)
        audio_->play(mnm::shell::BattleAudioCue::bury, -400);
      break;
    case mnm::game::DoorEventKind::sealed:
      if (!pausedDlg)
        feedback_ = QStringLiteral("%1 sealed").arg(label);
      if (audio_)
        audio_->play(mnm::shell::BattleAudioCue::bury, -450);
      break;
    case mnm::game::DoorEventKind::blockedMissingKey:
      if (!pausedDlg) {
        const QString lockedMsg = hudAssets_.messageText(1u);
        const QString lockedPrefix =
            lockedMsg.isEmpty() ? QStringLiteral("locked") : lockedMsg;
        feedback_ = ev.objectId
                        ? QStringLiteral("%1: %2 (requires key #%3)")
                              .arg(label, lockedPrefix)
                              .arg(*ev.objectId)
                        : QStringLiteral("%1: %2 — key required").arg(label, lockedPrefix);
      }
      if (audio_)
        audio_->play(mnm::shell::BattleAudioCue::castFail, -450);
      break;
    case mnm::game::DoorEventKind::blockedScriptSealed:
      if (!pausedDlg)
        feedback_ = QStringLiteral("%1 is sealed by magic").arg(label);
      if (audio_)
        audio_->play(mnm::shell::BattleAudioCue::castFail, -450);
      break;
    case mnm::game::DoorEventKind::closeDeferredOccupant:
      if (!pausedDlg)
        feedback_ = QStringLiteral("%1 blocked by unit").arg(label);
      break;
    case mnm::game::DoorEventKind::keyConsumed:
      break;
    }
  }
  lastMissionDoorEventCount_ = history.size();
}

bool PureNativeBattleWindow::handleAimClick(unsigned spell, const QPoint &widgetPos) {
  if (isReplayMode()) {
    aiming_.reset();
    feedback_ = QStringLiteral("Replay Viewer is read-only");
    return false;
  }
  const auto status = *session_->battle();
  if (status.result != BattleResult::playing) {
    aiming_.reset();
    if (session_)
      session_->setHoveredGroundTarget(std::nullopt);
    return false;
  }
  const bool summoning = command_session::isSummonSpell(spell);
  const bool groundSpell = command_session::spellTargetsGround(spell) || summoning;
  if (!groundSpell && session_)
    session_->setHoveredGroundTarget(std::nullopt);
  const auto scenePos = toScenePoint(widgetPos);
  if (!scenePos)
    return false;
  const std::uint32_t cmdTick = session_->tick();
  std::optional<game::Point> groundCell;
  std::optional<SceneIdentity> hitActor;
  try {
    if (groundSpell) {
      groundCell = session_->pickGround(scenePos->x(), scenePos->y());
      if (!groundCell) {
        throw std::invalid_argument(
            summoning ? "Right-click valid terrain within range to summon"
                      : "Right-click valid terrain to cast this spell");
      }
      session_->castAtCell(status.wizard, spell, *groundCell);
    } else {
      hitActor = session_->pickActor(scenePos->x(), scenePos->y());
      if (!hitActor)
        hitActor = session_->pickActorPe32(scenePos->x(), scenePos->y());
      session_->cast(status.wizard, spell, hitActor);
    }
  } catch (const std::invalid_argument &error) {
    const QString msg = QString::fromUtf8(error.what());
    feedback_ = msg;
    const bool liveWizard =
        session_ && session_->battle() && session_->battle()->result == BattleResult::playing &&
        !msg.contains(QStringLiteral("Select your living wizard"));
    if (liveWizard)
      aiming_ = spell;
    else
      aiming_.reset();
    if (audio_)
      audio_->play(mnm::shell::BattleAudioCue::castFail, -500);
    return false;
  }
  // Classic Magic & Mayhem controls (Chaos.exe 0x004fdad0, mode 2):
  // keep the armed spell active after casting for consecutive casts until cancelled.
  aiming_ = spell;
  if (session_) {
    if (groundSpell && groundCell)
      session_->setHoveredGroundTarget(groundCell);
    else if (!groundSpell)
      session_->setHoveredGroundTarget(std::nullopt);
  }
  recordMissionTutorialAction("SPELL_CAST", static_cast<std::int32_t>(spell));
  if (replay_.isRecording()) {
    mnm::shell::BattleReplayCommand cmd;
    cmd.wizard = status.wizard;
    cmd.spellId = spell;
    if (groundSpell && groundCell) {
      cmd.kind = mnm::shell::BattleReplayCommandKind::castAtCell;
      cmd.cell = *groundCell;
    } else {
      cmd.kind = mnm::shell::BattleReplayCommandKind::castSpell;
      cmd.target = hitActor;
    }
    replay_.recordCommand(cmdTick, cmd);
  }
  const auto after = session_->battle();
  const auto vis = session_->minimapVisibility();
  const auto beforeCastSnap = lastAudioSnapshot_;
  const auto prof = session_->encounterProfile();
  lastAudioSnapshot_ = mnm::shell::captureBattleAudioSnapshot(
      session_->committed(), after, &vis,
      prof ? &prof->native.terrain : nullptr, prof ? prof->waterLevel : 0u);
  if (audio_) {
    const auto playedBefore = audio_->playedCount();
    const bool channeling = after && after->pendingCast && after->pendingCast->spellId == spell;
    if (!channeling)
      audio_->observeTransition(beforeCastSnap, lastAudioSnapshot_);
    if (audio_->playedCount() == playedBefore) {
      mnm::audio::SpatialEmitter2D em;
      em.baseAttenuation = -400;
      bool hasPos = false;
      if (const auto ground = session_->pickGround(scenePos->x(), scenePos->y())) {
        em.x = float(ground->x);
        em.y = float(ground->y);
        hasPos = true;
      } else if (status.wizard.slot < session_->committed().world.creatures.size()) {
        const auto wp = session_->committed().world.creatures[status.wizard.slot].ai.position;
        em.x = float(wp.x);
        em.y = float(wp.y);
        hasPos = true;
      }
      bool played = false;
      if (channeling) {
        played = audio_->playPe32SpellCast(
            spell, hasPos ? std::optional<mnm::audio::SpatialEmitter2D>(em) : std::nullopt,
            !hasPos);
      }
      if (!played) {
        played = hasPos ? audio_->playSpellAt(spell, mnm::audio::SpellSoundPhase::cast, em)
                        : audio_->playSpell(spell, mnm::audio::SpellSoundPhase::cast, -400);
      }
      if (!played) {
        played = audio_->playPe32SpellCast(
            spell, hasPos ? std::optional<mnm::audio::SpatialEmitter2D>(em) : std::nullopt,
            !hasPos);
      }
      if (!played)
        audio_->play(mnm::shell::audioCueForSpell(spell), -400);
      audio_->syncLoops(lastAudioSnapshot_.activeLoopEmitters);
    }
  }
  const QString sname = summoning
                            ? QStringLiteral("Summon %1")
                                  .arg(QString::fromLatin1(encounter::creatureName(spell)))
                            : QString::fromLatin1(spellName(spell));
  if (after && after->pendingCast && after->pendingCast->spellId == spell) {
    feedback_ = QStringLiteral("Channeling %1 (%2t)...")
                    .arg(sname)
                    .arg(after->pendingCast->remainingTicks);
  } else if (summoning) {
    feedback_ = QStringLiteral("%1 summoned")
                    .arg(QString::fromLatin1(encounter::creatureName(spell)));
  } else {
    feedback_ = QStringLiteral("%1 cast").arg(sname);
  }
  return true;
}

void PureNativeBattleWindow::handleDirectiveClick(hud::CommanderDirective directive,
                                                  const QPoint &widgetPos) {
  if (isReplayMode()) {
    directive_ = hud::CommanderDirective::none;
    feedback_ = QStringLiteral("Replay Viewer is read-only");
    return;
  }
  const auto status = *session_->battle();
  if (status.result != BattleResult::playing)
    return;
  directive_ = hud::CommanderDirective::none;
  aiming_.reset();
  if (session_)
    session_->setHoveredGroundTarget(std::nullopt);
  const auto scenePos = toScenePoint(widgetPos);
  if (!scenePos)
    return;
  const auto selected = selection();
  if (!selected || !session_->selectable(*selected) ||
      session_->committed().world.creatures.at(selected->slot).ai.owner != 0) {
    feedback_ = QStringLiteral("Select one of your blue units first");
    return;
  }
  const std::uint32_t cmdTick = session_->tick();
  const auto order = session_->requestGroup(members_, scenePos->x(), scenePos->y(),
                                            toEncounterFormation(formation_),
                                            toEncounterDirective(directive), false);
  if (!order) {
    feedback_ = QStringLiteral("Order unavailable here");
  } else {
    syncMissionSelectionToTutorial();
    if (std::holds_alternative<SceneIdentity>(*order)) {
      if (directive != hud::CommanderDirective::guard)
        recordMissionTutorialAction("ATTACK_ORDER");
    } else {
      recordMissionTutorialAction("MOVEMENT_ORDER");
      const auto &creatures = session_->committed().world.creatures;
      for (const auto &sid : members_) {
        if (sid.slot < creatures.size() && creatures[sid.slot].ai.flying != 0) {
          recordMissionTutorialAction("FLYING_ORDER");
          break;
        }
      }
    }
    if (replay_.isRecording()) {
      mnm::shell::BattleReplayCommand cmd;
      cmd.members = members_;
      cmd.queued = false;
      if (const auto *tgt = std::get_if<SceneIdentity>(&*order)) {
        cmd.kind = mnm::shell::BattleReplayCommandKind::targetGroup;
        cmd.target = *tgt;
        cmd.guard = (directive == hud::CommanderDirective::guard);
      } else {
        cmd.kind = mnm::shell::BattleReplayCommandKind::moveGroup;
        cmd.cell = std::get<game::Point>(*order);
        cmd.formation = toEncounterFormation(formation_);
        cmd.patrol = (directive == hud::CommanderDirective::patrol);
      }
      replay_.recordCommand(cmdTick, cmd);
    }
    if (directive == hud::CommanderDirective::guard)
      feedback_ = QStringLiteral("Guarding #%1").arg(std::get<SceneIdentity>(*order).slot);
    else if (directive == hud::CommanderDirective::patrol)
      feedback_ = QStringLiteral("Patrol ordered");
    else
      feedback_ = QStringLiteral("Ordered ") + describeOrder(*order);
  }
}

void PureNativeBattleWindow::handleMinimapOrder(hud::CellCoord cell, bool queued) {
  if (isReplayMode()) {
    feedback_ = QStringLiteral("Replay Viewer is read-only");
    return;
  }
  const auto status = *session_->battle();
  if (status.result != BattleResult::playing)
    return;
  const auto selected = selection();
  const auto directive = std::exchange(directive_, hud::CommanderDirective::none);
  aiming_.reset();
  if (!selected || !session_->selectable(*selected) ||
      session_->committed().world.creatures.at(selected->slot).ai.owner != 0) {
    feedback_ = QStringLiteral("Select one of your blue units first");
    return;
  }
  const std::uint32_t cmdTick = session_->tick();
  const auto ordered = session_->requestGroupAtCell(
      members_, {cell.x, cell.y, cell.z}, toEncounterFormation(formation_),
      toEncounterDirective(directive), queued);
  if (!ordered) {
    feedback_ = QStringLiteral("Order unavailable here");
  } else {
    syncMissionSelectionToTutorial();
    recordMissionTutorialAction("MOVEMENT_ORDER");
    const auto &creatures = session_->committed().world.creatures;
    for (const auto &sid : members_) {
      if (sid.slot < creatures.size() && creatures[sid.slot].ai.flying != 0) {
        recordMissionTutorialAction("FLYING_ORDER");
        break;
      }
    }
    if (replay_.isRecording()) {
      mnm::shell::BattleReplayCommand cmd;
      cmd.kind = mnm::shell::BattleReplayCommandKind::moveGroup;
      cmd.members = members_;
      cmd.cell = *ordered;
      cmd.formation = toEncounterFormation(formation_);
      cmd.queued = queued;
      cmd.patrol = (directive == hud::CommanderDirective::patrol);
      replay_.recordCommand(cmdTick, cmd);
    }
    if (directive == hud::CommanderDirective::patrol) {
      feedback_ = QStringLiteral("Patrol ordered");
    } else {
      feedback_ = QStringLiteral("%1 Move (%2, %3)")
                      .arg(queued ? QStringLiteral("Queued") : QStringLiteral("Ordered"))
                      .arg(ordered->x)
                      .arg(ordered->y);
    }
  }
}

void PureNativeBattleWindow::refreshHudOnly() {
  if (!session_)
    return;
  EncounterHudViewState state;
  state.revision = ++hudRevision_;
  state.mode = mode_;
  state.paused = !timer_->isActive();
  state.speedMultiplier = speedMultiplier_;
  state.commanderEnabled = commanderEnabled_;
  state.formation = formation_;
  state.stance = stance_;
  state.directive = directive_;
  state.aimingSpellId = aiming_;
  state.selection = members_;
  state.hoveredUnit = hovered_;
  state.hoverScreenPos = hoverPos_;
  state.feedbackMessage = feedback_;
  if (!(nativeDialogue_ && nativeDialogue_->active))
    state.dialogue = dialogue_;
  auto snap = buildEncounterHudSnapshot(*session_, state);
  controlGroups_.prune(snap);
  snap.controlGroupCounts = controlGroups_.groupCounts(&snap);
  unsigned localIdle = 0;
  for (const auto &uid : hud::ControlGroupManager::idleFriendlyCreatures(snap)) {
    if (friendlyCreature(fromHudUnitId(uid)))
      ++localIdle;
  }
  snap.idleCreatureCount = localIdle;
  snap.activeControlGroup = resolveActiveControlGroup(snap);
  if (hudAssets_.loaded()) {
    const QImage wizPortrait = hudAssets_.wizardPortrait(0u);
    if (!wizPortrait.isNull())
      snap.wizard.portrait = wizPortrait;
    if (snap.wizard.name.isEmpty()) {
      const QString wizTitle = hudAssets_.tooltipName(5u);
      if (!wizTitle.isEmpty())
        snap.wizard.name = wizTitle;
    }
    if (snap.outcome == hud::BattleOutcome::defeat) {
      const QString defeatMsg = hudAssets_.battleDefeatMessage(0u, snap.wizard.name);
      if (!defeatMsg.isEmpty()) {
        snap.outcomeDetail =
            QStringLiteral("%1 (tick %2)").arg(defeatMsg).arg(session_->tick());
      }
    }
    for (auto &u : snap.units) {
      if (u.portrait.isNull()) {
        const std::uint32_t ownerIdx = (u.faction == hud::Faction::friendly) ? 0u : 1u;
        u.portrait = hudAssets_.creaturePortrait(u.type, ownerIdx);
      }
    }
    if (snap.hoveredUnit && snap.hoveredUnit->portrait.isNull()) {
      const std::uint32_t ownerIdx =
          (snap.hoveredUnit->faction == hud::Faction::friendly) ? 0u : 1u;
      snap.hoveredUnit->portrait = hudAssets_.creaturePortrait(snap.hoveredUnit->type, ownerIdx);
    }
    for (auto &sp : snap.wizard.spells) {
      if (sp.icon.isNull())
        sp.icon = hudAssets_.icon(sp.spellId + 2u);
      const QString summary = hudAssets_.spellSummary(sp.spellId);
      if (!summary.isEmpty())
        sp.description = summary;
    }
  }
  if (awaitingDeathFinale_) {
    snap.outcome = hud::BattleOutcome::playing;
    snap.outcomeDetail.clear();
  }
  // When authentic parchment NativeDialogueCardWidget handles the active mission dialogue,
  // suppress the duplicate dark Qt DialogueCardWidget box underneath.
  if (activeMissionNativeDialogue().has_value()) {
    snap.dialogue.reset();
  }
  lastHudSnapshot_ = snap;
  hud_->applySnapshot(snap);
  syncNativeDialogueOverlay();
  refreshIdleCreaturesOverlay();
}

void PureNativeBattleWindow::display() {
  if (!session_)
    return;
  if (loadingOverlay_)
    loadingOverlay_->hide();
  const auto status = *session_->battle();
  const bool playing = status.result == BattleResult::playing;
  if (!playing && awaitingDeathFinale_) {
    cancel();
  } else if (!playing) {
    pause();
    cancel();
    if (const auto m = session_->missionStatus();
        m && status.result == BattleResult::victory && m->exitedViaPortal) {
      feedback_ = QStringLiteral("Mission Complete • Exited through the portal");
    } else if (const auto m = session_->missionStatus();
               m && status.result == BattleResult::victory) {
      feedback_ =
          QStringLiteral("Mission Complete • %1").arg(QString::fromStdString(m->regionName));
    } else if (status.result == BattleResult::victory) {
      feedback_ = QStringLiteral("Victory • The enemy wizard has fallen");
    } else {
      const QString defeatMsg = hudAssets_.battleDefeatMessage(0u);
      const QString deathMsg = hudAssets_.messageText(5u);
      feedback_ = !defeatMsg.isEmpty()
                      ? QStringLiteral("Defeat • %1").arg(defeatMsg)
                      : (!deathMsg.isEmpty() ? QStringLiteral("Defeat • %1").arg(deathMsg)
                                             : QStringLiteral("Defeat • Your wizard has fallen"));
    }
  }

  members_.erase(std::remove_if(members_.begin(), members_.end(),
                                [this](auto id) { return !session_->selectable(id); }),
                 members_.end());
  if (hovered_ && !session_->selectable(*hovered_))
    hovered_.reset();

  if (gpuDirect_) {
    auto gpu = session_->presentGpu();
    viewport_->setGpuFrame(std::move(gpu), ++frameSerial_, ++frameGeneration_, frameNonce_);
  } else {
    viewport_->setFrame(session_->present(), ++frameGeneration_, frameNonce_);
  }
  ++presentedRenderFrames_;

  syncAudioListener();
  syncTerrainAmbient();
  refreshHudOnly();
  if (router_ && aiming_.has_value())
    router_->syncCursor();
  if (router_)
    router_->refreshCursor();
}

void PureNativeBattleWindow::beginReplayRecording() {
  if (!session_)
    return;
  const auto status = session_->battle();
  std::string scenarioId;
  std::string modeName;
  std::map<std::string, std::string> meta;
  if (const auto m = session_->missionStatus()) {
    scenarioId = m->realm + "/Region" + std::to_string(m->regionId);
    modeName = "mission";
    meta["mission_realm"] = m->realm;
    meta["mission_region_id"] = std::to_string(m->regionId);
    meta["mission_difficulty"] = std::to_string(m->difficulty);
    meta["region_name"] = m->regionName;
  } else if (status && !status->realmLabel.empty()) {
    scenarioId = status->realmLabel;
    modeName = status->spellbookEnabled ? "spellbook" : "realm";
  } else {
    scenarioId = "Celtic/Plains";
    modeName = nativeBattleModeName(mode_).toStdString();
  }
  const std::uint32_t seed = session_->committed().seed;
  replay_.beginRecording(*session_, std::move(scenarioId), std::move(modeName), seed, 1u,
                         std::move(meta));
}

void PureNativeBattleWindow::maybeAutoSaveReplay(BattleResult result) {
  if (!session_ || !replay_.isRecording() || replay_.recordingAutoSaved() ||
      !options_.autoSaveReplayDir || options_.autoSaveReplayDir->empty()) {
    return;
  }
  std::error_code ec;
  std::filesystem::create_directories(*options_.autoSaveReplayDir, ec);
  if (ec)
    return;
  const auto status = session_->battle();
  const std::string label = (status && !status->realmLabel.empty())
                                ? status->realmLabel
                                : nativeBattleModeName(mode_).toStdString();
  const QString stem = sanitizeReplayStem(label);
  const auto now = std::chrono::system_clock::now();
  const auto epoch =
      std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count();
  const QString fname = QStringLiteral("%1-%2-s%3.mnr")
                            .arg(stem)
                            .arg(qint64(epoch))
                            .arg(session_->committed().seed);
  const auto outPath = *options_.autoSaveReplayDir / fname.toStdString();
  try {
    const auto commit = replay_.saveRecordingTo(outPath, *session_, toReplayOutcome(result), true);
    if (commit.durable) {
      replay_.markRecordingAutoSaved();
      lastAutoSavedReplayPath_ = outPath;
      Q_EMIT replaySaved(QString::fromStdString(outPath.string()));
    }
  } catch (const std::exception &) {
    // Non-fatal: keep gameplay outcome flow intact if replay disk write fails.
  }
}

std::unique_ptr<EncounterScene> PureNativeBattleWindow::restoreSceneFromReplayBytes(
    const game::Bytes &snapshotBytes) {
  const bool rasterMode = mnm::render::GlBlitter::isolatedRecoveryEnabled();
  const bool useSharedGl = !rasterMode && viewport_->ready() && viewport_->context() != nullptr;
  QOpenGLContext *shareContext = useSharedGl ? viewport_->context() : nullptr;

  if (replay_.player() && mnm::shell::isMissionReplay(replay_.player()->replay())) {
    encounter::InstalledMissionLoadOptions mopts;
    const auto &hdr = replay_.player()->header();
    mopts.realm = hdr.metadata.count("mission_realm") ? hdr.metadata.at("mission_realm")
                                                      : std::string("Celtic");
    mopts.regionId = hdr.metadata.count("mission_region_id")
                         ? std::stoi(hdr.metadata.at("mission_region_id"))
                         : 1;
    mopts.difficulty = hdr.metadata.count("mission_difficulty")
                           ? std::stoi(hdr.metadata.at("mission_difficulty"))
                           : 1;
    mopts.seed = hdr.seed;
    mopts.autoCompleteDialogue = false;
    mopts.startEnemyWizardDormant = true;
    mopts.poolCapacity = 32u;
    return EncounterScene::openMissionFromBytes(install_, mopts, snapshotBytes, shareContext);
  }
  game::State decoded = game::decodeSnapshot(snapshotBytes);
  return std::make_unique<EncounterScene>(install_, std::move(decoded), shareContext);
}

bool PureNativeBattleWindow::saveReplayTo(const std::filesystem::path &path, QString *error) {
  if (!session_ || !replay_.isRecording()) {
    if (error)
      *error = QStringLiteral("No active battle recording to save");
    return false;
  }
  try {
    const auto status = session_->battle();
    const BattleResult res = status ? status->result : BattleResult::playing;
    const auto commit = replay_.saveRecordingTo(path, *session_, toReplayOutcome(res), true);
    if (!commit.durable) {
      if (error)
        *error = QString::fromStdString(commit.detail);
      return false;
    }
    feedback_ = QStringLiteral("Saved replay (%1 ticks, %2 cmds)")
                    .arg(session_->tick())
                    .arg(replay_.recordedInputCount());
    Q_EMIT replaySaved(QString::fromStdString(path.string()));
    refreshHudOnly();
    return true;
  } catch (const std::exception &e) {
    if (error)
      *error = QString::fromUtf8(e.what());
    feedback_ = QStringLiteral("Replay save failed: %1").arg(QString::fromUtf8(e.what()));
    refreshHudOnly();
    return false;
  }
}

bool PureNativeBattleWindow::loadReplayFrom(const std::filesystem::path &path, QString *error) {
  pause();
  try {
    mnm::shell::BattleReplayController nextReplay;
    nextReplay.loadPlaybackFile(path);
    const auto &hdr = nextReplay.player()->header();

    const bool rasterMode = mnm::render::GlBlitter::isolatedRecoveryEnabled();
    const bool useSharedGl = !rasterMode && viewport_->ready() && viewport_->context() != nullptr;
    QOpenGLContext *shareContext = useSharedGl ? viewport_->context() : nullptr;

    std::unique_ptr<EncounterScene> nextScene;
    if (mnm::shell::isMissionReplay(nextReplay.player()->replay())) {
      encounter::InstalledMissionLoadOptions mopts;
      mopts.realm = hdr.metadata.count("mission_realm") ? hdr.metadata.at("mission_realm")
                                                        : std::string("Celtic");
      mopts.regionId = hdr.metadata.count("mission_region_id")
                           ? std::stoi(hdr.metadata.at("mission_region_id"))
                           : 1;
      mopts.difficulty = hdr.metadata.count("mission_difficulty")
                             ? std::stoi(hdr.metadata.at("mission_difficulty"))
                             : 1;
      mopts.seed = hdr.seed;
      mopts.autoCompleteDialogue = false;
      mopts.startEnemyWizardDormant = true;
      mopts.poolCapacity = 32u;
      nextScene =
          EncounterScene::openMissionFromBytes(install_, mopts, hdr.initialSnapshot, shareContext);
    } else {
      game::State decoded = game::decodeSnapshot(hdr.initialSnapshot);
      nextScene = std::make_unique<EncounterScene>(install_, std::move(decoded), shareContext);
    }

    const auto status = nextScene->battle();
    if (!status)
      throw std::invalid_argument("Replay does not contain a valid battle state");

    viewport_->setGpuFrame({});
    if (audio_)
      audio_->clearLoops();
    session_ = std::move(nextScene);
    gpuDirect_ = useSharedGl;
    replay_ = std::move(nextReplay);
    replay_.verifyPlaybackState(*session_);

    mode_ = encounter::battleMode(session_->world().state().campaign);
    if (modeCombo_)
      modeCombo_->setCurrentIndex(modeComboIndex(mode_));
    if (seed_)
      seed_->setText(QString::number(hdr.seed));
    members_ = {status->wizard};
    hovered_.reset();
    dialogue_.reset();
    nativeDialogue_.reset();
    if (dialogueCard_)
      dialogueCard_->clearCard();
    cancel();
    syncAudioListener();
    syncTerrainAmbient();
    const auto vis = session_->minimapVisibility();
    const auto prof = session_->encounterProfile();
    lastAudioSnapshot_ = mnm::shell::captureBattleAudioSnapshot(
        session_->committed(), status, &vis,
        prof ? &prof->native.terrain : nullptr, prof ? prof->waterLevel : 0u);
    if (music_) {
      const std::string musicLabel =
          !status->realmLabel.empty() ? status->realmLabel : std::string("Celtic/Plains");
      music_->enterBattleForLabel(musicLabel, 150);
    }
    syncDialogueMusicDucking();

    setWindowTitle(QStringLiteral("Magic & Mayhem (Pure Native Replay) — %1")
                       .arg(QString::fromStdString(hdr.scenarioId)));
    feedback_ = QStringLiteral("Replay loaded • %1 ticks (%2 cmds, free camera enabled)")
                    .arg(replay_.finalTick())
                    .arg(replay_.player()->replay().inputs.size());
    refreshReplayBar();
    display();
    return true;
  } catch (const std::exception &e) {
    if (error)
      *error = QString::fromUtf8(e.what());
    feedback_ = QStringLiteral("Replay load failed: %1").arg(QString::fromUtf8(e.what()));
    refreshHudOnly();
    return false;
  }
}

bool PureNativeBattleWindow::seekReplayTo(std::uint32_t targetTick) {
  if (!session_ || !replay_.isPlayback())
    return false;
  pause();
  try {
    const auto savedCamera = session_->scene().camera();
    const bool hadGpuFrame = gpuDirect_;
    auto restored = replay_.seekToTick(
        targetTick, session_.get(), [this, hadGpuFrame](const game::Bytes &snap) {
          if (hadGpuFrame)
            viewport_->setGpuFrame({});
          return restoreSceneFromReplayBytes(snap);
        });
    if (restored) {
      if (audio_)
        audio_->clearLoops();
      session_ = std::move(restored);
      session_->setCamera(savedCamera);
    }
    syncAudioListener();
    syncTerrainAmbient();
    const auto status = session_->battle();
    const auto vis = session_->minimapVisibility();
    const auto prof = session_->encounterProfile();
    lastAudioSnapshot_ = mnm::shell::captureBattleAudioSnapshot(
        session_->committed(), status, &vis,
        prof ? &prof->native.terrain : nullptr, prof ? prof->waterLevel : 0u);
    if (audio_)
      audio_->syncLoops(lastAudioSnapshot_.activeLoopEmitters);
    feedback_ = QStringLiteral("Seeked to tick %1 / %2")
                    .arg(session_->tick())
                    .arg(replay_.finalTick());
    refreshReplayBar();
    display();
    return true;
  } catch (const std::exception &e) {
    feedback_ = QStringLiteral("Replay seek failed: %1").arg(QString::fromUtf8(e.what()));
    refreshHudOnly();
    return false;
  }
}

void PureNativeBattleWindow::promptSaveReplay() {
  if (!session_ || !replay_.isRecording())
    return;
  pause();
  router_->setSuspended(true);
  QFileDialog dialog(this, QStringLiteral("Save Battle Replay"));
  dialog.setOption(QFileDialog::DontUseNativeDialog);
  dialog.setAcceptMode(QFileDialog::AcceptSave);
  dialog.setFileMode(QFileDialog::AnyFile);
  dialog.setNameFilter(QStringLiteral("Native battle replay (*.mnr)"));
  dialog.setDefaultSuffix(QStringLiteral("mnr"));
  const int accepted = dialog.exec();
  router_->setSuspended(false);
  if (!accepted)
    return;
  saveReplayTo(dialog.selectedFiles().first().toStdString());
}

void PureNativeBattleWindow::promptLoadReplay() {
  pause();
  router_->setSuspended(true);
  QFileDialog dialog(this, QStringLiteral("Open Battle Replay"));
  dialog.setOption(QFileDialog::DontUseNativeDialog);
  dialog.setAcceptMode(QFileDialog::AcceptOpen);
  dialog.setFileMode(QFileDialog::ExistingFile);
  dialog.setNameFilter(QStringLiteral("Native battle replay (*.mnr)"));
  const int accepted = dialog.exec();
  router_->setSuspended(false);
  if (!accepted)
    return;
  loadReplayFrom(dialog.selectedFiles().first().toStdString());
}

void PureNativeBattleWindow::refreshReplayBar() {
  const bool inReplay = replay_.isPlayback();
  if (replayBar_)
    replayBar_->setVisible(inReplay);
  if (saveReplayButton_)
    saveReplayButton_->setVisible(!inReplay && !options_.smokeTest && !options_.benchmarkReport);
  if (!inReplay || !replay_.player())
    return;
  const std::uint32_t cur = session_ ? session_->tick() : replay_.currentTick();
  const std::uint32_t fin = replay_.finalTick();
  const std::uint16_t hz = replay_.player()->header().tickRateHz;
  if (replayPlayPause_)
    replayPlayPause_->setText(timer_->isActive() ? QStringLiteral("Pause") : QStringLiteral("Play"));
  if (replayScrubber_) {
    updatingReplayScrubber_ = true;
    replayScrubber_->setRange(0, int(fin));
    if (!replayScrubber_->isSliderDown())
      replayScrubber_->setValue(int(std::min(cur, fin)));
    updatingReplayScrubber_ = false;
  }
  if (replayTickLabel_) {
    replayTickLabel_->setText(QStringLiteral("Tick %1 / %2 (%3 / %4)")
                                  .arg(cur)
                                  .arg(fin)
                                  .arg(formatReplayDuration(cur, hz))
                                  .arg(formatReplayDuration(fin, hz)));
  }
  if (replayVerifyLabel_) {
    if (const auto &d = replay_.lastDesync()) {
      replayVerifyLabel_->setText(QStringLiteral("Desync @ t%1").arg(d->tick));
      replayVerifyLabel_->setStyleSheet(QStringLiteral("color:#ff7b72; font-weight:700;"));
    } else if (replay_.finalHashVerified()) {
      replayVerifyLabel_->setText(
          QStringLiteral("Verified (%1 ck)").arg(replay_.verifiedCheckpointCount()));
      replayVerifyLabel_->setStyleSheet(QStringLiteral("color:#7ee787; font-weight:700;"));
    } else if (replay_.verifiedCheckpointCount() > 0) {
      replayVerifyLabel_->setText(
          QStringLiteral("Synced (%1 ck)").arg(replay_.verifiedCheckpointCount()));
      replayVerifyLabel_->setStyleSheet(QStringLiteral("color:#a5d6ff; font-weight:600;"));
    } else {
      replayVerifyLabel_->setText(QStringLiteral("Replay"));
      replayVerifyLabel_->setStyleSheet(QStringLiteral("color:#e8dec8; font-weight:600;"));
    }
  }
}

void PureNativeBattleWindow::beginBenchmarkIfConfigured() {
  if (!options_.benchmarkReport || benchmarkStarted_ || !session_)
    return;
  benchmarkStarted_ = true;
  benchmarkSamples_.clear();
  benchmarkSamples_.reserve(options_.benchmarkTicks);
  benchmarkSwaps_ = 0;

  // Verify live interactive controls (spell cast, camera rotate, group order)
  // before entering the steady-state tick + GPU present benchmark loop.
  try {
    const auto statusBefore = session_->battle();
    if (!statusBefore || statusBefore->result != BattleResult::playing)
      throw std::runtime_error("Initial battle state is not playing");
    const unsigned manaBefore = statusBefore->mana;
    unsigned benchSpell = 17u; // Prefer Summon Crocodile when learned
    bool hasBenchSpell = false;
    for (const auto &sp : statusBefore->summonSpells) {
      if (sp.spellId == 17u && sp.cost <= manaBefore) {
        benchSpell = 17u;
        hasBenchSpell = true;
        break;
      }
    }
    if (!hasBenchSpell) {
      for (const auto &sp : statusBefore->summonSpells) {
        if (sp.cost <= manaBefore) {
          benchSpell = sp.spellId;
          hasBenchSpell = true;
          break;
        }
      }
    }
    if (!hasBenchSpell)
      throw std::runtime_error("No affordable summon spell available for benchmark control check");
    session_->cast(statusBefore->wizard, benchSpell);
    auto statusAfterCast = session_->battle();
    if (statusAfterCast && statusAfterCast->pendingCast) {
      const unsigned windupTicks = statusAfterCast->pendingCast->remainingTicks + 1u;
      for (unsigned wt = 0u; wt < windupTicks; ++wt)
        session_->stepSimulationOnly();
      statusAfterCast = session_->battle();
    }
    if (!statusAfterCast || statusAfterCast->mana >= manaBefore)
      throw std::runtime_error("Benchmark summon spell did not deduct mana");

    const unsigned viewBefore = session_->scene().camera().view & 3u;
    session_->rotateCamera(true);
    if ((session_->scene().camera().view & 3u) != ((viewBefore + 1u) & 3u))
      throw std::runtime_error("Camera clockwise rotation failed");
    session_->rotateCamera(false);
    if ((session_->scene().camera().view & 3u) != viewBefore)
      throw std::runtime_error("Camera counter-clockwise rotation failed");

    selectGroup(std::nullopt);
    if (members_.empty())
      throw std::runtime_error("Select-all returned no friendly creatures");
    const auto &cBench = session_->committed();
    bool ordered = false;
    if (!cBench.world.creatures.empty()) {
      const auto wp = cBench.world.creatures[0].ai.position;
      const auto dims = cBench.world.dimensions;
      for (int r = 1; r <= 4 && !ordered; ++r) {
        for (int dy = -r; dy <= r && !ordered; ++dy) {
          for (int dx = -r; dx <= r && !ordered; ++dx) {
            if (std::max(std::abs(dx), std::abs(dy)) != r)
              continue;
            const int tx = wp.x + dx;
            const int ty = wp.y + dy;
            if (tx < 1 || tx >= dims.x - 1 || ty < 1 || ty >= dims.y - 1)
              continue;
            for (int dz : {0, 1, -1}) {
              const int tz = wp.z + dz;
              if (tz < 0 || tz >= dims.z)
                continue;
              if (session_->requestGroupAtCell(members_, {tx, ty, tz}, encounter::Formation::line,
                                               encounter::Directive::automatic, false)) {
                ordered = true;
                break;
              }
            }
          }
        }
      }
    }
    if (!ordered)
      ordered = static_cast<bool>(session_->requestGroupAtCell(
          members_, {5, 2, 3}, encounter::Formation::line, encounter::Directive::automatic, false));
    if (!ordered)
      throw std::runtime_error("Group move order failed");

    display();
    benchmarkControlsOk_ = true;
  } catch (const std::exception &error) {
    benchmarkControlsOk_ = false;
    benchmarkControlError_ = QString::fromUtf8(error.what());
    finishBenchmark(false, benchmarkControlError_);
    return;
  }

  benchmarkWallClock_.start();
  benchmarkTimer_->start(0);
}

void PureNativeBattleWindow::stepBenchmarkTick() {
  if (benchmarkDone_ || !session_)
    return;
  if (benchmarkSamples_.size() >= options_.benchmarkTicks ||
      (session_->battle() && session_->battle()->result != BattleResult::playing)) {
    benchmarkTimer_->stop();
    // Allow final frame paint/swap to settle before writing report.
    QTimer::singleShot(100, this, [this] { finishBenchmark(true); });
    return;
  }

  const auto tickStart = std::chrono::steady_clock::now();
  session_->step();
  const auto timing = session_->lastStepTiming();

  const auto presentStart = std::chrono::steady_clock::now();
  if (gpuDirect_) {
    auto gpu = session_->presentGpu();
    viewport_->setGpuFrame(std::move(gpu), ++frameSerial_, ++frameGeneration_, frameNonce_);
  } else {
    viewport_->setFrame(session_->present(), ++frameGeneration_, frameNonce_);
  }
  ++presentedRenderFrames_;
  const double presentMs =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - presentStart)
          .count();

  const auto hudStart = std::chrono::steady_clock::now();
  syncAudioListener();
  refreshHudOnly();
  if (router_)
    router_->refreshCursor();
  const double hudMs =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - hudStart)
          .count();

  const double totalTickMs =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tickStart)
          .count();

  benchmarkSamples_.push_back({timing.tick, timing.simulationMs, timing.prepareMs, timing.renderMs,
                               timing.totalMs, presentMs, hudMs, totalTickMs});
}

void PureNativeBattleWindow::finishBenchmark(bool ok, const QString &errorMessage) {
  if (benchmarkDone_)
    return;
  benchmarkDone_ = true;
  benchmarkTimer_->stop();

  std::vector<double> simMs, prepMs, renMs, sceneMs, presMs, hudMs, totMs;
  simMs.reserve(benchmarkSamples_.size());
  prepMs.reserve(benchmarkSamples_.size());
  renMs.reserve(benchmarkSamples_.size());
  sceneMs.reserve(benchmarkSamples_.size());
  presMs.reserve(benchmarkSamples_.size());
  hudMs.reserve(benchmarkSamples_.size());
  totMs.reserve(benchmarkSamples_.size());
  for (const auto &s : benchmarkSamples_) {
    simMs.push_back(s.simulationMs);
    prepMs.push_back(s.prepareMs);
    renMs.push_back(s.renderMs);
    sceneMs.push_back(s.sceneTotalMs);
    presMs.push_back(s.presentMs);
    hudMs.push_back(s.hudMs);
    totMs.push_back(s.totalTickMs);
  }

  QJsonObject report;
  report["schema"] = 1;
  report["mode"] = nativeBattleModeName(mode_);
  report["seed"] = qint64(options_.seed);
  report["ok"] = ok;
  if (!errorMessage.isEmpty())
    report["error"] = errorMessage;
  report["controls_verified"] = benchmarkControlsOk_;
  report["wine_processes_spawned"] = 0;
  report["gpu_direct"] = gpuDirect_;
  report["viewport_width"] = viewport_ ? viewport_->width() : 0;
  report["viewport_height"] = viewport_ ? viewport_->height() : 0;
  report["benchmark_swaps"] = qint64(benchmarkSwaps_);
  report["wall_ms"] = benchmarkWallClock_.isValid() ? qint64(benchmarkWallClock_.elapsed()) : 0;

  if (session_) {
    const auto &vp = session_->viewport();
    const auto stats = session_->renderStats();
    const auto drv = session_->driver();
    report["scene_width"] = vp.right - vp.left;
    report["scene_height"] = vp.bottom - vp.top;
    report["final_tick"] = qint64(session_->tick());
    report["driver"] = QJsonObject{
        {"vendor", QString::fromStdString(drv.vendor)},
        {"renderer", QString::fromStdString(drv.renderer)},
        {"version", QString::fromStdString(drv.version)},
    };
    report["render_stats"] = QJsonObject{
        {"gpu_presentations", qint64(stats.gpuPresentations)},
        {"rgba_readbacks", qint64(stats.rgbaReadbacks)},
        {"native_readbacks", qint64(stats.nativeReadbacks)},
        {"draw_calls", qint64(stats.drawCalls)},
        {"draw_instances", qint64(stats.drawInstances)},
        {"uploads", qint64(stats.uploads)},
        {"palette_updates", qint64(stats.paletteUpdates)},
    };
    if (gpuDirect_ && stats.rgbaReadbacks != 0) {
      report["ok"] = false;
      report["error"] = QStringLiteral("Unexpected CPU rgbaReadbacks in GPU-direct mode");
      ok = false;
    }
  }

  report["timings_ms"] = QJsonObject{
      {"simulation", summarizeSeries(std::move(simMs))},
      {"prepare", summarizeSeries(std::move(prepMs))},
      {"render", summarizeSeries(std::move(renMs))},
      {"scene_total", summarizeSeries(std::move(sceneMs))},
      {"present", summarizeSeries(std::move(presMs))},
      {"hud", summarizeSeries(std::move(hudMs))},
      {"total_tick", summarizeSeries(std::move(totMs))},
  };

  if (options_.benchmarkReport) {
    QSaveFile out(QString::fromStdString(options_.benchmarkReport->string()));
    if (out.open(QIODevice::WriteOnly)) {
      out.write(QJsonDocument(report).toJson(QJsonDocument::Indented));
      if (!out.commit()) {
        std::fprintf(stderr, "Failed to commit benchmark report\n");
        ok = false;
      }
    } else {
      std::fprintf(stderr, "Failed to open benchmark report for write\n");
      ok = false;
    }
  }
  QCoreApplication::exit(ok ? 0 : 1);
}

QWidget *createEmbeddedPureNativeBattle(PureNativeEmbeddedBattleSpec spec, QWidget *parent) {
  PureNativeBattleOptions opts;
  opts.assetsRoot = std::move(spec.assetsRoot);
  opts.mode = encounter::BattleMode::roster;
  opts.commander = spec.commander;
  opts.realmScenario = std::move(spec.realmScenario);
  opts.multiplayerRegionId = spec.multiplayerRegionId;
  opts.wizards = std::move(spec.wizards);
  opts.summonRoster = std::move(spec.summonRoster);
  opts.spellbox = std::move(spec.spellbox);
  opts.mission = std::move(spec.mission);
  opts.startingManaOverride = spec.startingManaOverride;
  opts.poolCapacityOverride = spec.poolCapacityOverride;
  opts.fullSpellbookOverride = spec.fullSpellbookOverride;
  opts.strategicAiOverride = spec.strategicAiOverride;
  opts.powerPointsOnlyOverride = spec.powerPointsOnlyOverride;
  opts.exitButtonText = std::move(spec.exitButtonText);
  opts.seed = spec.seed;
  opts.enableAudio = spec.enableAudio;
  opts.silentAudio = spec.silentAudio;
  opts.scaling = spec.scaling;
  opts.campaignEmbedded = true;
  opts.openingDialogue = std::move(spec.openingDialogue);
  opts.initialPreferences = spec.initialPreferences;
  opts.initialNativeOptions = spec.initialNativeOptions;
  opts.creatureTitlesVisible = spec.creatureTitlesVisible;
  opts.checkpoint = std::move(spec.checkpoint);
  opts.checkpointDir = std::move(spec.checkpointDir);
  opts.replayPath = std::move(spec.replayPath);
  opts.autoSaveReplayDir = std::move(spec.autoSaveReplayDir);

  auto *window = new PureNativeBattleWindow(std::move(opts), parent);
  if (spec.onOutcomeContinued) {
    QObject::connect(window, &PureNativeBattleWindow::battleOutcomeContinued, window,
                     [cb = std::move(spec.onOutcomeContinued)](bool victory,
                                                               std::uint32_t ticksElapsed) {
                       cb(victory, ticksElapsed);
                     });
  }
  if (spec.onExitRequested) {
    QObject::connect(window, &PureNativeBattleWindow::exitBattleRequested, window,
                     [cb = std::move(spec.onExitRequested)] { cb(); });
  }
  if (spec.onMenuRequested) {
    QObject::connect(window, &PureNativeBattleWindow::menuRequested, window,
                     [cb = std::move(spec.onMenuRequested)] { cb(); });
  }
  if (spec.onDialogueActiveChanged) {
    QObject::connect(window, &PureNativeBattleWindow::dialogueActiveChanged, window,
                     [cb = std::move(spec.onDialogueActiveChanged)](bool active) { cb(active); });
  }
  if (spec.onReplaySaved) {
    QObject::connect(window, &PureNativeBattleWindow::replaySaved, window,
                     [cb = std::move(spec.onReplaySaved)](const QString &p) {
                       cb(std::filesystem::path(p.toStdString()));
                     });
  }
  if (spec.onCheckpointSaved) {
    QObject::connect(window, &PureNativeBattleWindow::checkpointSaved, window,
                     [cb = std::move(spec.onCheckpointSaved)](const QString &p) {
                       cb(std::filesystem::path(p.toStdString()));
                     });
  }
  if (spec.onFullscreenToggled) {
    QObject::connect(window, &PureNativeBattleWindow::fullscreenToggled, window,
                     [cb = std::move(spec.onFullscreenToggled)](bool fs) { cb(fs); });
  }
  if (spec.onPerformanceHudToggled) {
    QObject::connect(window, &PureNativeBattleWindow::performanceHudToggled, window,
                     [cb = std::move(spec.onPerformanceHudToggled)](bool vis) { cb(vis); });
  }
  return window;
}

void initializeEmbeddedPureNativeBattleForTests(QWidget *battleWidget) {
  if (auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget))
    w->initializeForTests();
}

bool isEmbeddedPureNativeBattleReady(const QWidget *battleWidget) {
  const auto *w = qobject_cast<const PureNativeBattleWindow *>(battleWidget);
  return w && w->isSessionReady();
}

void PureNativeBattleWindow::pauseBattle() {
  pause();
  refreshHudOnly();
}

void PureNativeBattleWindow::resumeBattle() {
  if (!session_)
    return;
  if (canAutoResumeBattle()) {
    startRenderLoop();
    if (viewport_)
      viewport_->setFocus();
    refreshHudOnly();
  }
}

bool PureNativeBattleWindow::isBattleRunning() const { return timer_ && timer_->isActive(); }

void PureNativeBattleWindow::setInputSuspended(bool suspended) {
  if (router_)
    router_->setSuspended(suspended);
}

void PureNativeBattleWindow::setViewportScaling(GlViewport::Scaling scaling) {
  options_.scaling = scaling;
  if (viewport_)
    viewport_->setScaling(scaling);
}

void applyEmbeddedPureNativeBattlePreferences(QWidget *battleWidget,
                                              const PreferencesWidget::Settings &settings,
                                              bool creatureTitles) {
  if (auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget))
    w->applyPreferences(settings, creatureTitles);
}

void applyEmbeddedPureNativeBattleNativeOptions(QWidget *battleWidget,
                                                const PreferencesWidget::NativeOptions &options) {
  if (auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget))
    w->applyNativeOptions(options);
}

void previewEmbeddedPureNativeBattleAudio(QWidget *battleWidget, int channel, int value) {
  if (auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget))
    w->previewAudioLevel(channel, value);
}

void previewEmbeddedPureNativeBattleChannelAudio(QWidget *battleWidget, int channel, int value) {
  if (auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget))
    w->previewChannelAudioLevel(channel, value);
}

EmbeddedPureNativeBattleSummary inspectEmbeddedPureNativeBattleForTests(const QWidget *battleWidget) {
  EmbeddedPureNativeBattleSummary out;
  const auto *w = qobject_cast<const PureNativeBattleWindow *>(battleWidget);
  if (!w || !w->isSessionReady() || !w->session())
    return out;
  out.ready = true;
  out.seed = w->session()->committed().seed;
  if (const auto status = w->session()->battle()) {
    out.realmLabel = status->realmLabel;
    out.mana = status->mana;
    out.spellbookEnabled = status->spellbookEnabled;
    out.powerBattle = status->power.has_value();
    out.summonSpells.reserve(status->summonSpells.size());
    for (const auto &entry : status->summonSpells)
      out.summonSpells.push_back(entry.spellId);
    out.wizardCount = unsigned(status->wizards.size());
    out.survivingFactions = status->survivingFactions;
    out.wizardTeams.reserve(status->wizards.size());
    for (const auto &ws : status->wizards)
      out.wizardTeams.push_back(ws.team);
  }
  return out;
}

EmbeddedPureNativeTutorialSnapshot inspectEmbeddedPureNativeBattleTutorialForTests(
    const QWidget *battleWidget) {
  EmbeddedPureNativeTutorialSnapshot out;
  const auto *w = qobject_cast<const PureNativeBattleWindow *>(battleWidget);
  if (!w || !w->isSessionReady() || !w->session())
    return out;
  out.roofRemovalActive = w->isRoofRemovalActive();
  const auto *ms = w->session()->missionSession();
  if (!ms)
    return out;
  out.isMission = true;
  out.pausedForDialogue = ms->pausedForDialogue();
  if (const auto dlg = ms->pendingDialogue()) {
    out.pendingDialogueEventId = dlg->eventId;
    out.pendingDialogueSpeaker = QString::fromStdString(
        !dlg->action.speakerName.empty() ? dlg->action.speakerName : dlg->action.speakingCharacter);
    out.pendingDialogueText = QString::fromStdString(dlg->action.speech);
  }
  const auto view = ms->buildWorldView();
  out.observedInterfaceCommands.assign(view.observedInterfaceCommands.begin(),
                                       view.observedInterfaceCommands.end());
  out.observedTutorialCommands.assign(view.observedTutorialCommands.begin(),
                                      view.observedTutorialCommands.end());
  out.selectedTutorialSpell = view.selectedTutorialSpell;
  out.selectedCreatureType = view.selectedCreatureType;
  return out;
}

void stepEmbeddedPureNativeBattleForTests(QWidget *battleWidget, int ticks) {
  if (auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget))
    w->stepSimulationTicksForTests(ticks);
}

bool acknowledgeEmbeddedPureNativeBattleDialogueForTests(QWidget *battleWidget) {
  auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget);
  return w && w->acknowledgeActiveMissionDialogue();
}

void triggerEmbeddedPureNativeBattleSpellForTests(QWidget *battleWidget, unsigned spellId) {
  if (auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget))
    w->triggerSpellForTests(spellId);
}

void toggleEmbeddedPureNativeBattleRoofRemovalForTests(QWidget *battleWidget) {
  if (auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget))
    w->toggleRoofRemoval();
}

void rotateEmbeddedPureNativeBattleCameraForTests(QWidget *battleWidget, bool clockwise) {
  if (auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget))
    w->rotateCamera(clockwise);
}

PureNativeMissionOutcomeCarryover inspectEmbeddedPureNativeBattleCarryover(
    const QWidget *battleWidget) {
  const auto *w = qobject_cast<const PureNativeBattleWindow *>(battleWidget);
  return w ? w->missionOutcomeCarryover() : PureNativeMissionOutcomeCarryover{};
}

void setEmbeddedPureNativeBattleScaling(QWidget *battleWidget, GlViewport::Scaling scaling) {
  if (auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget))
    w->setViewportScaling(scaling);
}

GlViewport::Scaling embeddedPureNativeBattleScaling(const QWidget *battleWidget) {
  const auto *w = qobject_cast<const PureNativeBattleWindow *>(battleWidget);
  return w ? w->viewport().scaling() : GlViewport::Scaling::Sharp;
}

void pauseEmbeddedPureNativeBattle(QWidget *battleWidget) {
  if (auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget))
    w->pauseBattle();
}

void resumeEmbeddedPureNativeBattle(QWidget *battleWidget) {
  if (auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget))
    w->resumeBattle();
}

bool isEmbeddedPureNativeBattleRunning(const QWidget *battleWidget) {
  const auto *w = qobject_cast<const PureNativeBattleWindow *>(battleWidget);
  return w && w->isBattleRunning();
}

void setEmbeddedPureNativeBattleInputSuspended(QWidget *battleWidget, bool suspended) {
  if (auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget))
    w->setInputSuspended(suspended);
}

bool saveEmbeddedPureNativeBattleReplay(QWidget *battleWidget, const std::filesystem::path &path) {
  auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget);
  return w && w->saveReplayTo(path);
}

bool isEmbeddedPureNativeBattleReplayMode(const QWidget *battleWidget) {
  const auto *w = qobject_cast<const PureNativeBattleWindow *>(battleWidget);
  return w && w->isReplayMode();
}

bool seekEmbeddedPureNativeBattleReplay(QWidget *battleWidget, std::uint32_t targetTick) {
  auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget);
  return w && w->seekReplayTo(targetTick);
}

bool quickSaveEmbeddedPureNativeBattle(QWidget *battleWidget, QString *error) {
  auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget);
  return w && w->quickSaveCheckpoint(error);
}

bool quickLoadEmbeddedPureNativeBattle(QWidget *battleWidget, QString *error) {
  auto *w = qobject_cast<PureNativeBattleWindow *>(battleWidget);
  return w && w->quickLoadCheckpoint(error);
}

std::optional<std::filesystem::path> lastEmbeddedPureNativeBattleQuickSave(
    const QWidget *battleWidget) {
  const auto *w = qobject_cast<const PureNativeBattleWindow *>(battleWidget);
  return w ? w->lastQuickSavePath() : std::nullopt;
}

int runPureNativeBattle(QApplication &app, const QString &modeName, const QString &assetsRoot,
                        std::uint32_t seed, const QString &checkpoint, bool commander,
                        bool fullscreen, GlViewport::Scaling scaling,
                        const QString &benchmarkReport, unsigned benchmarkTicks, bool smokeTest,
                        const QString &realmScenario, const QString &speciesCsv,
                        bool enableAudio) {
  PureNativeBattleOptions battleOpts;
  battleOpts.assetsRoot = assetsRoot.toStdString();
  battleOpts.seed = seed;
  battleOpts.commander = commander;
  battleOpts.enableAudio = enableAudio;
  battleOpts.fullscreen = fullscreen;
  battleOpts.scaling = scaling;
  battleOpts.benchmarkTicks = benchmarkTicks;
  battleOpts.smokeTest = smokeTest;
  if (!checkpoint.isEmpty())
    battleOpts.checkpoint = checkpoint.toStdString();
  if (!benchmarkReport.isEmpty())
    battleOpts.benchmarkReport = benchmarkReport.toStdString();

  const auto lowerMode = modeName.trimmed().toLower();
  if (lowerMode == QStringLiteral("mission")) {
    battleOpts.mode = encounter::BattleMode::roster;
    battleOpts.commander = true;
    battleOpts.mission.enabled = true;
    battleOpts.mission.realm = "Celtic";
    battleOpts.mission.regionId = 1;
    battleOpts.mission.difficulty = 1;
    if (!realmScenario.isEmpty()) {
      const auto parts = realmScenario.split(QLatin1Char(':'), Qt::SkipEmptyParts);
      int offset = (!parts.isEmpty() && parts[0].compare(QStringLiteral("mission"), Qt::CaseInsensitive) == 0) ? 1 : 0;
      if (offset < parts.size())
        battleOpts.mission.realm = parts[offset].toStdString();
      if (offset + 1 < parts.size()) {
        bool ok = false;
        const int rid = parts[offset + 1].toInt(&ok);
        if (ok && rid >= 1)
          battleOpts.mission.regionId = rid;
      }
      if (offset + 2 < parts.size()) {
        bool ok = false;
        const int diff = parts[offset + 2].toInt(&ok);
        if (ok && diff >= 0 && diff <= 3)
          battleOpts.mission.difficulty = diff;
      }
    }
  } else if (lowerMode == QStringLiteral("spellbook")) {
    battleOpts.mode = encounter::BattleMode::roster;
    battleOpts.commander = true;
    battleOpts.realmScenario =
        realmScenario.isEmpty() ? std::string("spellbook:CFsec01")
                                : realmScenario.toStdString();
  } else if (lowerMode == QStringLiteral("realm") || !realmScenario.isEmpty()) {
    battleOpts.mode = encounter::BattleMode::roster;
    battleOpts.commander = true;
    battleOpts.realmScenario =
        realmScenario.isEmpty() ? std::string("Celtic/Forest/CFsec01")
                                : realmScenario.toStdString();
  } else {
    const auto mode = parseNativeBattleMode(modeName);
    if (!mode) {
      std::fputs("--native-battle must be spellbook, realm, standard, power, veterancy, or roster\n", stderr);
      return 2;
    }
    battleOpts.mode = *mode;
  }
  if (!speciesCsv.isEmpty()) {
    const auto parsed = mnm::shell::parseBattleSpeciesCsv(speciesCsv.toStdString());
    if (!parsed) {
      std::fputs("--battle-species must be 'all', 'all23', or comma-separated species IDs (1..23)\n",
                 stderr);
      return 2;
    }
    battleOpts.summonRoster = *parsed;
  }

  try {
    PureNativeBattleWindow window(std::move(battleOpts));
    if (fullscreen)
      window.showFullScreen();
    else
      window.show();
    return app.exec();
  } catch (const std::exception &error) {
    std::fprintf(stderr, "Pure-native battle error: %s\n", error.what());
    return 2;
  }
}

int runPureNativeReplay(QApplication &app, const QString &replayFile, const QString &assetsRoot,
                        bool fullscreen, GlViewport::Scaling scaling, bool smokeTest,
                        bool enableAudio) {
  if (replayFile.trimmed().isEmpty()) {
    std::fputs("--native-replay requires a .mnr replay file path\n", stderr);
    return 2;
  }
  PureNativeBattleOptions battleOpts;
  battleOpts.assetsRoot = assetsRoot.toStdString();
  battleOpts.mode = encounter::BattleMode::roster;
  battleOpts.commander = true;
  battleOpts.enableAudio = enableAudio;
  battleOpts.fullscreen = fullscreen;
  battleOpts.scaling = scaling;
  battleOpts.smokeTest = smokeTest;
  battleOpts.replayPath = replayFile.toStdString();
  try {
    PureNativeBattleWindow window(std::move(battleOpts));
    if (fullscreen)
      window.showFullScreen();
    else
      window.show();
    return app.exec();
  } catch (const std::exception &error) {
    std::fprintf(stderr, "Pure-native replay error: %s\n", error.what());
    return 2;
  }
}
