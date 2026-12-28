#include "pure_native_battle_internal.hpp"
#include "menu_fonts.hpp"
#include "../lockstep-net/lockstep_transport.hpp"
#include <QApplication>
#include <QComboBox>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpressionValidator>
#include <QScrollArea>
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
      idleFeedbackTimer_(new QTimer(this)),
      toastTimer_(new QTimer(this)) {
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);

  setupViewportAndOverlays(layout);
  setupReplayBar(layout);
  setupDialogueAndModals();
  setupMissionToolbarAndAudio();
  setupShortcuts();
  setupInputRouter();
  setupHudConnections();
  setupFrameTimers();

  resize(1280, 920);
  setWindowTitle(QStringLiteral("Magic & Mayhem • Pure Native Battle"));

  if (viewport_->ready())
    ensureSessionInitialized(false);
}

void PureNativeBattleWindow::setupViewportAndOverlays(QVBoxLayout *layout) {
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
  toastTimer_->setSingleShot(true);
  toastTimer_->setInterval(2200);
  connect(toastTimer_, &QTimer::timeout, this, [this] {
    if (toastOverlay_) {
      toastOverlay_->clear();
      toastOverlay_->hide();
    }
  });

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
                           creatureTitlesVisible_, &statusOverlayState_,
                           options_.wizardColourIndices.empty() ? nullptr
                                                                : &options_.wizardColourIndices);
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

  grimoireButton_ = new QPushButton(QStringLiteral("Grimoire (F4)"), viewport_);
  grimoireButton_->setObjectName(QStringLiteral("openBattleGrimoire"));
  grimoireButton_->setFocusPolicy(Qt::NoFocus);
  grimoireButton_->setCursor(Qt::PointingHandCursor);
  grimoireButton_->setAccessibleName(QStringLiteral("Open in-battle Grimoire"));
  grimoireButton_->setToolTip(QStringLiteral(
      "Open the Grimoire to inspect creature stats and spell details (F4).\n"
      "Automatically jumps to your selected unit or armed spell."));
  grimoireButton_->setStyleSheet(QStringLiteral(
      "QPushButton {"
      "  color: #f6e6bc;"
      "  background: #2b2117;"
      "  border: 1px solid #ad915c;"
      "  border-radius: 3px;"
      "  padding: 5px 9px;"
      "  font-weight: 600;"
      "}"
      "QPushButton:hover { background: #523e28; border-color: #ffd86b; }"));
  grimoireButton_->hide();
  connect(grimoireButton_, &QPushButton::clicked, this,
          [this] { setGrimoireOverlayVisible(!isGrimoireOverlayVisible()); });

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

  pausedOverlay_ = new QLabel(QStringLiteral("PAUSED  •  Press Space to resume"), viewport_);
  pausedOverlay_->setObjectName(QStringLiteral("battlePausedOverlay"));
  pausedOverlay_->setTextFormat(Qt::PlainText);
  pausedOverlay_->setAttribute(Qt::WA_TransparentForMouseEvents, true);
  pausedOverlay_->setAlignment(Qt::AlignCenter);
  pausedOverlay_->setStyleSheet(QStringLiteral(
      "QLabel#battlePausedOverlay {"
      "  background: rgba(24, 18, 12, 224);"
      "  color: #ffe086;"
      "  border: 1px solid #c4a466;"
      "  border-radius: 5px;"
      "  padding: 4px 14px;"
      "  font-size: 12px;"
      "  font-weight: 700;"
      "  letter-spacing: 0.4px;"
      "}"));
  pausedOverlay_->hide();

  networkOverlay_ = new QLabel(viewport_);
  networkOverlay_->setObjectName(QStringLiteral("battleNetworkOverlay"));
  networkOverlay_->setTextFormat(Qt::PlainText);
  networkOverlay_->setAttribute(Qt::WA_TransparentForMouseEvents, true);
  networkOverlay_->setStyleSheet(QStringLiteral(
      "QLabel#battleNetworkOverlay {"
      "  background: rgba(16, 20, 28, 218);"
      "  color: #e8dec4;"
      "  border: 1px solid rgba(196, 164, 102, 180);"
      "  border-radius: 4px;"
      "  padding: 3px 9px;"
      "  font-size: 11px;"
      "  font-weight: 600;"
      "}"));
  networkOverlay_->hide();

  observerScoreboardOverlay_ = new QFrame(viewport_);
  observerScoreboardOverlay_->setObjectName(QStringLiteral("battleObserverScoreboard"));
  observerScoreboardOverlay_->setStyleSheet(QStringLiteral(
      "QFrame#battleObserverScoreboard {"
      "  background: rgba(16, 18, 24, 218);"
      "  border: 1px solid rgba(196, 164, 102, 185);"
      "  border-radius: 5px;"
      "}"
      "QFrame#battleObserverScoreboard QLabel#observerScoreboardHeader {"
      "  color: #f4d68c;"
      "  font-size: 11px;"
      "  font-weight: 700;"
      "  padding-bottom: 2px;"
      "}"
      "QFrame#battleObserverScoreboard QPushButton {"
      "  background: transparent;"
      "  color: #eee4cc;"
      "  border: 1px solid transparent;"
      "  border-radius: 3px;"
      "  text-align: left;"
      "  padding: 2px 6px;"
      "  font-size: 11px;"
      "  font-family: monospace;"
      "}"
      "QFrame#battleObserverScoreboard QPushButton:hover {"
      "  background: rgba(84, 64, 34, 190);"
      "  border-color: #c9a96e;"
      "}"
      "QFrame#battleObserverScoreboard QPushButton[activePov=\"true\"] {"
      "  background: rgba(76, 60, 30, 225);"
      "  color: #fff6d2;"
      "  border-color: #ffd859;"
      "  font-weight: 700;"
      "}"
      "QFrame#battleObserverScoreboard QPushButton[defeated=\"true\"] {"
      "  color: #9b8e7b;"
      "}"));
  auto *obsLayout = new QVBoxLayout(observerScoreboardOverlay_);
  obsLayout->setContentsMargins(7, 6, 7, 6);
  obsLayout->setSpacing(2);
  auto *obsHeader = new QLabel(
      QStringLiteral("Observer Scoreboard (1-8: POV • 0: All • F: Map • O: Toggle)"),
      observerScoreboardOverlay_);
  obsHeader->setObjectName(QStringLiteral("observerScoreboardHeader"));
  obsLayout->addWidget(obsHeader);
  observerScoreboardRowsLayout_ = new QVBoxLayout;
  observerScoreboardRowsLayout_->setContentsMargins(0, 0, 0, 0);
  observerScoreboardRowsLayout_->setSpacing(2);
  obsLayout->addLayout(observerScoreboardRowsLayout_);
  observerScoreboardOverlay_->hide();

  mpChatLogOverlay_ = new QLabel(viewport_);
  mpChatLogOverlay_->setObjectName(QStringLiteral("battleMpChatLog"));
  mpChatLogOverlay_->setTextFormat(Qt::PlainText);
  mpChatLogOverlay_->setAttribute(Qt::WA_TransparentForMouseEvents, true);
  mpChatLogOverlay_->setWordWrap(true);
  mpChatLogOverlay_->setStyleSheet(QStringLiteral(
      "QLabel#battleMpChatLog {"
      "  background: rgba(14, 16, 22, 188);"
      "  color: #f3e8ce;"
      "  border: 1px solid rgba(196, 164, 102, 130);"
      "  border-radius: 4px;"
      "  padding: 4px 8px;"
      "  font-size: 11px;"
      "}"));
  mpChatLogOverlay_->hide();

  mpChatInput_ = new QLineEdit(viewport_);
  mpChatInput_->setObjectName(QStringLiteral("battleMpChatInput"));
  mpChatInput_->setPlaceholderText(QStringLiteral("Say (Enter to send, Esc to cancel)..."));
  mpChatInput_->setMaxLength(200);
  mpChatInput_->setStyleSheet(QStringLiteral(
      "QLineEdit#battleMpChatInput {"
      "  background: rgba(20, 16, 12, 236);"
      "  color: #fff5d6;"
      "  border: 1px solid #d4b16a;"
      "  border-radius: 4px;"
      "  padding: 4px 8px;"
      "  font-size: 12px;"
      "}"));
  mpChatInput_->installEventFilter(this);
  mpChatInput_->hide();
  connect(mpChatInput_, &QLineEdit::returnPressed, this, [this] {
    const QString text = mpChatInput_->text().trimmed();
    const bool teamMode = mpChatTeamMode_;
    closeMultiplayerChatInput();
    if (!text.isEmpty()) {
      (void)sendMultiplayerChatLine(text, teamMode);
    }
  });

  mpChatFadeTimer_ = new QTimer(this);
  mpChatFadeTimer_->setSingleShot(true);
  connect(mpChatFadeTimer_, &QTimer::timeout, this, [this] {
    if (mpChatLogOverlay_ && (!mpChatInput_ || mpChatInput_->isHidden()))
      mpChatLogOverlay_->hide();
  });

  toastOverlay_ = new QLabel(viewport_);
  toastOverlay_->setObjectName(QStringLiteral("battleToastOverlay"));
  toastOverlay_->setTextFormat(Qt::PlainText);
  toastOverlay_->setAttribute(Qt::WA_TransparentForMouseEvents, true);
  toastOverlay_->setAlignment(Qt::AlignCenter);
  toastOverlay_->setStyleSheet(QStringLiteral(
      "QLabel#battleToastOverlay {"
      "  background: rgba(16, 20, 28, 226);"
      "  color: #f6e7c1;"
      "  border: 1px solid rgba(196, 164, 102, 200);"
      "  border-radius: 4px;"
      "  padding: 4px 12px;"
      "  font-size: 11px;"
      "  font-weight: 600;"
      "}"));
  toastOverlay_->hide();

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

  setupControlsOverlay();

  hud_ = new hud::GameplayHudWidget(viewport_, this);
  layout->addWidget(hud_, 1);
}

void PureNativeBattleWindow::setupControlsOverlay() {
  controlsOverlay_ = new QFrame(viewport_);
  controlsOverlay_->setObjectName(QStringLiteral("battleControlsOverlay"));
  controlsOverlay_->setFrameShape(QFrame::StyledPanel);
  controlsOverlay_->setStyleSheet(QStringLiteral(
      "QFrame#battleControlsOverlay {"
      "  background: rgba(20, 16, 11, 236);"
      "  border: 2px solid #c4a466;"
      "  border-radius: 6px;"
      "}"
      "QFrame#battleControlsOverlay QLabel#battleControlsTitle {"
      "  color: #f6e6bc; font-size: 15px; font-weight: 700;"
      "}"
      "QFrame#battleControlsOverlay QLabel#battleControlsModeSubtitle {"
      "  color: #cbb68a; font-size: 11px; font-weight: 600;"
      "}"
      "QFrame#battleControlsOverlay QLabel[class=\"sectionHeader\"] {"
      "  color: #ffd86b; font-size: 12px; font-weight: 700; padding-top: 2px;"
      "}"
      "QFrame#battleControlsOverlay QLabel[class=\"keyBadge\"] {"
      "  color: #fff6dc; background: #2c2318; border: 1px solid #7d6640;"
      "  border-radius: 3px; padding: 1px 5px; font-family: monospace; font-size: 11px; font-weight: 700;"
      "}"
      "QFrame#battleControlsOverlay QLabel[class=\"keyDesc\"] {"
      "  color: #e6dbc2; font-size: 11px;"
      "}"
      "QFrame#battleControlsOverlay QPushButton#battleControlsClose {"
      "  background: #33271a; color: #fff5d6; border: 1px solid #ad915c;"
      "  border-radius: 3px; padding: 4px 12px; font-size: 11px; font-weight: 700;"
      "}"
      "QFrame#battleControlsOverlay QPushButton#battleControlsClose:hover {"
      "  background: #523e28; border-color: #ffd86b;"
      "}"));

  auto *outer = new QVBoxLayout(controlsOverlay_);
  outer->setContentsMargins(14, 12, 14, 12);
  outer->setSpacing(8);

  auto *headerRow = new QHBoxLayout;
  headerRow->setSpacing(8);
  auto *titleCol = new QVBoxLayout;
  titleCol->setSpacing(1);
  auto *titleLbl = new QLabel(QStringLiteral("Controls & Hotkeys"), controlsOverlay_);
  titleLbl->setObjectName(QStringLiteral("battleControlsTitle"));
  controlsModeSubtitle_ = new QLabel(
      QStringLiteral("Live Battle Mode • Press F1 or Esc to close"), controlsOverlay_);
  controlsModeSubtitle_->setObjectName(QStringLiteral("battleControlsModeSubtitle"));
  titleCol->addWidget(titleLbl);
  titleCol->addWidget(controlsModeSubtitle_);
  headerRow->addLayout(titleCol, 1);

  controlsCloseButton_ = new QPushButton(QStringLiteral("Close (F1)"), controlsOverlay_);
  controlsCloseButton_->setObjectName(QStringLiteral("battleControlsClose"));
  controlsCloseButton_->setFocusPolicy(Qt::NoFocus);
  controlsCloseButton_->setCursor(Qt::PointingHandCursor);
  connect(controlsCloseButton_, &QPushButton::clicked, this,
          [this] { setControlsOverlayVisible(false); });
  headerRow->addWidget(controlsCloseButton_, 0, Qt::AlignTop);
  outer->addLayout(headerRow);

  auto *cols = new QHBoxLayout;
  cols->setSpacing(18);

  auto addSection = [&](QGridLayout *grid, int &row, const QString &heading,
                        const std::vector<std::pair<QString, QString>> &items) {
    auto *hdr = new QLabel(heading, controlsOverlay_);
    hdr->setProperty("class", QStringLiteral("sectionHeader"));
    grid->addWidget(hdr, row++, 0, 1, 2);
    for (const auto &[keyText, descText] : items) {
      auto *k = new QLabel(keyText, controlsOverlay_);
      k->setProperty("class", QStringLiteral("keyBadge"));
      k->setAlignment(Qt::AlignCenter);
      auto *d = new QLabel(descText, controlsOverlay_);
      d->setProperty("class", QStringLiteral("keyDesc"));
      grid->addWidget(k, row, 0, Qt::AlignLeft | Qt::AlignVCenter);
      grid->addWidget(d, row, 1, Qt::AlignLeft | Qt::AlignVCenter);
      ++row;
    }
  };

  auto *leftGrid = new QGridLayout;
  leftGrid->setHorizontalSpacing(8);
  leftGrid->setVerticalSpacing(4);
  int lrow = 0;
  addSection(leftGrid, lrow, QStringLiteral("Battle & Units"), {
      {QStringLiteral("L-Click / Drag"), QStringLiteral("Select unit / box-select army")},
      {QStringLiteral("Double-Click"), QStringLiteral("Select nearby units of same species")},
      {QStringLiteral("R-Click"), QStringLiteral("Move, attack, or cast armed spell")},
      {QStringLiteral("Shift + R-Click"), QStringLiteral("Queue waypoint or attack order")},
      {QStringLiteral("1 – 9"), QStringLiteral("Cast spell or summon slot")},
      {QStringLiteral("Ctrl / Alt + 1–9"), QStringLiteral("Assign / recall control group")},
      {QStringLiteral("S / G / P"), QStringLiteral("Stop / Guard / Patrol selected units")},
      {QStringLiteral("F2 / Tab"), QStringLiteral("Cycle next idle creature")},
  });
  addSection(leftGrid, lrow, QStringLiteral("Camera & View"), {
      {QStringLiteral("WASD / Arrows"), QStringLiteral("Pan battlefield camera")},
      {QStringLiteral("Q / E"), QStringLiteral("Rotate camera 90°")},
      {QStringLiteral("Home"), QStringLiteral("Center on wizard")},
      {QStringLiteral("R"), QStringLiteral("Toggle roof removal")},
  });
  leftGrid->setColumnStretch(1, 1);
  leftGrid->setRowStretch(lrow, 1);

  auto *rightGrid = new QGridLayout;
  rightGrid->setHorizontalSpacing(8);
  rightGrid->setVerticalSpacing(4);
  int rrow = 0;
  addSection(rightGrid, rrow, QStringLiteral("Session & System"), {
      {QStringLiteral("F1"), QStringLiteral("Toggle this Controls & Hotkeys overlay")},
      {QStringLiteral("F3"), QStringLiteral("Toggle Performance HUD (FPS / ms)")},
      {QStringLiteral("F4"), QStringLiteral("Open Grimoire (creature & spell reference)")},
      {QStringLiteral("F5 / F8"), QStringLiteral("Quick-Save / Quick-Load checkpoint")},
      {QStringLiteral("F9"), QStringLiteral("Toggle Fullscreen")},
      {QStringLiteral("Ctrl + M"), QStringLiteral("Mute / unmute audio (SFX & Music)")},
      {QStringLiteral("F12"), QStringLiteral("Skip active dialogue sequence")},
      {QStringLiteral("Esc"), QStringLiteral("Cancel aim / open Pause Menu")},
  });
  addSection(rightGrid, rrow, QStringLiteral("Spectator & Replay Observer"), {
      {QStringLiteral("Space"), QStringLiteral("Play / Pause replay playback")},
      {QStringLiteral(".  /  ,"), QStringLiteral("Step +1 tick / Jump back 1s")},
      {QStringLiteral("[  /  ]"), QStringLiteral("Playback speed (0.5x – 4x)")},
      {QStringLiteral("Tab / V"), QStringLiteral("Cycle wizard perspective (All / P1..PN)")},
      {QStringLiteral("1–8  /  0"), QStringLiteral("Jump to Wizard 1..8 POV / Observer All")},
      {QStringLiteral("F"), QStringLiteral("Toggle Reveal-All Fog of War")},
      {QStringLiteral("C"), QStringLiteral("Toggle Follow Wizard camera")},
      {QStringLiteral("O"), QStringLiteral("Toggle live Observer Scoreboard HUD")},
      {QStringLiteral("Shift + Home"), QStringLiteral("Restart replay from tick 0")},
  });
  rightGrid->setColumnStretch(1, 1);
  rightGrid->setRowStretch(rrow, 1);

  cols->addLayout(leftGrid, 1);
  cols->addLayout(rightGrid, 1);

  auto *bodyHost = new QWidget(controlsOverlay_);
  bodyHost->setStyleSheet(QStringLiteral("background: transparent;"));
  bodyHost->setLayout(cols);

  auto *bodyScroll = new QScrollArea(controlsOverlay_);
  bodyScroll->setFrameShape(QFrame::NoFrame);
  bodyScroll->setWidgetResizable(true);
  bodyScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  bodyScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  bodyScroll->setStyleSheet(QStringLiteral(
      "QScrollArea { background: transparent; }"
      "QScrollBar:vertical { width: 6px; background: rgba(20, 16, 11, 160); border: none; }"
      "QScrollBar::handle:vertical { background: #8f7446; border-radius: 3px; min-height: 20px; }"
      "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0px; }"));
  bodyScroll->setWidget(bodyHost);
  outer->addWidget(bodyScroll, 1);
  controlsOverlay_->hide();
}

void PureNativeBattleWindow::setupReplayBar(QVBoxLayout *layout) {
  // Pure-native MNMREP01 replay transport & observer bar (visible only in Replay Viewer mode).
  replayBar_ = new QWidget(this);
  replayBar_->setObjectName(QStringLiteral("replayBar"));
  replayBar_->setStyleSheet(QStringLiteral(
      "QWidget#replayBar { background:#181410; border-top:1px solid #594b34; }"
      "QWidget#replayBar QLabel { color:#e8dec8; font-weight:600; font-size:11px; }"
      "QWidget#replayBar QPushButton { background:#2d251b; color:#f2e7cf; "
      "  border:1px solid #6b5a3e; padding:3px 7px; border-radius:3px; font-size:11px; font-weight:600; }"
      "QWidget#replayBar QPushButton:hover { background:#3c3123; border-color:#c9a96e; }"
      "QWidget#replayBar QPushButton:checked { background:#4c3c22; color:#fff8dc; border-color:#ffd859; }"
      "QWidget#replayBar QPushButton:disabled { color:#7a6f5c; background:#211b14; }"
      "QWidget#replayBar QComboBox { background:#261e15; color:#f2e7cf; "
      "  border:1px solid #6b5a3e; padding:2px 6px; border-radius:3px; font-size:11px; }"));
  auto *replayLayout = new QHBoxLayout(replayBar_);
  replayLayout->setContentsMargins(8, 5, 8, 5);
  replayLayout->setSpacing(6);

  replayPlayPause_ = new QPushButton(QStringLiteral("Play"), replayBar_);
  replayPlayPause_->setObjectName(QStringLiteral("replayPlayPause"));
  replayPlayPause_->setFocusPolicy(Qt::NoFocus);
  replayPlayPause_->setToolTip(QStringLiteral("Play or pause replay playback (Space / K)"));
  connect(replayPlayPause_, &QPushButton::clicked, this,
          [this] { action([this] { togglePlayPause(); }); });
  replayLayout->addWidget(replayPlayPause_);

  replayStepBackButton_ = new QPushButton(QStringLiteral("-5s"), replayBar_);
  replayStepBackButton_->setObjectName(QStringLiteral("replayStepBackButton"));
  replayStepBackButton_->setFocusPolicy(Qt::NoFocus);
  replayStepBackButton_->setToolTip(QStringLiteral("Jump backward 5 seconds (J / Shift+Left; Comma: -1s)"));
  connect(replayStepBackButton_, &QPushButton::clicked, this, [this] {
    if (!session_ || !isReplayMode() || !replay_.player())
      return;
    const std::uint32_t hz = std::max<std::uint16_t>(1u, replay_.player()->header().tickRateHz);
    const std::uint32_t delta = hz * 5u;
    const std::uint32_t cur = session_->tick();
    seekReplayTo(cur > delta ? cur - delta : 0u);
  });
  replayLayout->addWidget(replayStepBackButton_);

  replayStepButton_ = new QPushButton(QStringLiteral("+1"), replayBar_);
  replayStepButton_->setObjectName(QStringLiteral("replayStepButton"));
  replayStepButton_->setFocusPolicy(Qt::NoFocus);
  replayStepButton_->setToolTip(QStringLiteral("Advance replay by 1 simulation tick (Period)"));
  connect(replayStepButton_, &QPushButton::clicked, this, [this] {
    action([this] {
      pause();
      stepSession();
    });
  });
  replayLayout->addWidget(replayStepButton_);

  replayStepForwardButton_ = new QPushButton(QStringLiteral("+5s"), replayBar_);
  replayStepForwardButton_->setObjectName(QStringLiteral("replayStepForwardButton"));
  replayStepForwardButton_->setFocusPolicy(Qt::NoFocus);
  replayStepForwardButton_->setToolTip(QStringLiteral("Jump forward 5 seconds (L / Shift+Right)"));
  connect(replayStepForwardButton_, &QPushButton::clicked, this, [this] {
    if (!session_ || !isReplayMode() || !replay_.player())
      return;
    const std::uint32_t hz = std::max<std::uint16_t>(1u, replay_.player()->header().tickRateHz);
    const std::uint32_t target =
        std::min(replay_.finalTick(), session_->tick() + hz * 5u);
    seekReplayTo(target);
  });
  replayLayout->addWidget(replayStepForwardButton_);

  replayRestartButton_ = new QPushButton(QStringLiteral("Restart"), replayBar_);
  replayRestartButton_->setObjectName(QStringLiteral("replayRestartButton"));
  replayRestartButton_->setFocusPolicy(Qt::NoFocus);
  replayRestartButton_->setToolTip(QStringLiteral("Restart replay from tick 0 (Home; End jumps to finish)"));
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
  replaySpeedCombo_->setToolTip(QStringLiteral("Replay playback speed ([ slower / ] faster)"));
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

  replayPerspectiveCombo_ = new QComboBox(replayBar_);
  replayPerspectiveCombo_->setObjectName(QStringLiteral("replayPerspectiveCombo"));
  replayPerspectiveCombo_->setFocusPolicy(Qt::ClickFocus);
  replayPerspectiveCombo_->setToolTip(
      QStringLiteral("Switch wizard perspective or Observer All-Map view (Tab / V / 0-8)"));
  replayPerspectiveCombo_->setMinimumContentsLength(10);
  replayPerspectiveCombo_->addItem(QStringLiteral("Observer (All)"), -1);
  connect(replayPerspectiveCombo_, qOverload<int>(&QComboBox::activated), this, [this](int idx) {
    if (updatingReplayObserverUi_ || idx < 0 || !isObserverControlsActive())
      return;
    const int owner = replayPerspectiveCombo_->itemData(idx).toInt();
    if (owner < 0) {
      setReplayPerspective(std::nullopt, true, false);
    } else {
      setReplayPerspective(owner, false, true);
    }
  });
  replayLayout->addWidget(replayPerspectiveCombo_);

  replayFowToggle_ = new QPushButton(QStringLiteral("Reveal Map"), replayBar_);
  replayFowToggle_->setObjectName(QStringLiteral("replayFowToggle"));
  replayFowToggle_->setCheckable(true);
  replayFowToggle_->setFocusPolicy(Qt::NoFocus);
  replayFowToggle_->setToolTip(
      QStringLiteral("Reveal full map & all units through Fog of War (F)"));
  connect(replayFowToggle_, &QPushButton::toggled, this, [this](bool checked) {
    if (!updatingReplayObserverUi_ && isObserverControlsActive())
      setReplayRevealAllFow(checked);
  });
  replayLayout->addWidget(replayFowToggle_);

  replayFollowToggle_ = new QPushButton(QStringLiteral("Follow"), replayBar_);
  replayFollowToggle_->setObjectName(QStringLiteral("replayFollowToggle"));
  replayFollowToggle_->setCheckable(true);
  replayFollowToggle_->setFocusPolicy(Qt::NoFocus);
  replayFollowToggle_->setToolTip(
      QStringLiteral("Follow the observed wizard with the camera (C)"));
  connect(replayFollowToggle_, &QPushButton::toggled, this, [this](bool checked) {
    if (!updatingReplayObserverUi_ && isObserverControlsActive())
      setReplayFollowCamera(checked);
  });
  replayLayout->addWidget(replayFollowToggle_);

  replayScoreboardToggle_ = new QPushButton(QStringLiteral("Scores"), replayBar_);
  replayScoreboardToggle_->setObjectName(QStringLiteral("replayScoreboardToggle"));
  replayScoreboardToggle_->setCheckable(true);
  replayScoreboardToggle_->setChecked(true);
  replayScoreboardToggle_->setFocusPolicy(Qt::NoFocus);
  replayScoreboardToggle_->setToolTip(
      QStringLiteral("Toggle live wizard scoreboard & POV switcher (O)"));
  connect(replayScoreboardToggle_, &QPushButton::toggled, this, [this](bool checked) {
    if (!updatingReplayObserverUi_ && isObserverControlsActive())
      setObserverScoreboardVisible(checked);
  });
  replayLayout->addWidget(replayScoreboardToggle_);

  replayVerifyLabel_ = new QLabel(QStringLiteral("Replay"), replayBar_);
  replayVerifyLabel_->setObjectName(QStringLiteral("replayVerifyLabel"));
  replayLayout->addWidget(replayVerifyLabel_);

  replayLoadButton_ = new QPushButton(QStringLiteral("Open..."), replayBar_);
  replayLoadButton_->setObjectName(QStringLiteral("replayLoadButton"));
  replayLoadButton_->setFocusPolicy(Qt::NoFocus);
  replayLoadButton_->setToolTip(QStringLiteral("Open another MNMREP01 replay file"));
  connect(replayLoadButton_, &QPushButton::clicked, this, [this] { promptLoadReplay(); });
  replayLayout->addWidget(replayLoadButton_);

  replayBar_->setVisible(false);
  layout->addWidget(replayBar_);
}

void PureNativeBattleWindow::setupDialogueAndModals() {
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
            (void)acknowledgeActiveMissionDialogue(false);
          });
  connect(dialogueCard_, &NativeDialogueCardWidget::skipRequested, this,
          [this] {
            if (nativeDialogue_ && nativeDialogue_->active) {
              clearDialogueCard();
              return;
            }
            (void)acknowledgeActiveMissionDialogue(true);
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

  scrollViewer_ = new NativeScrollViewerWidget(this);
  try {
    mnm::ui::installMenuFonts(scrollViewer_, mnm::ui::loadMenuFonts(installQt));
  } catch (...) {
  }
  connect(scrollViewer_, &NativeScrollViewerWidget::dismissed, this,
          [this](std::uint32_t) {
            const bool shouldResume = resumeAfterScroll_;
            resumeAfterScroll_ = false;
            syncRouterSuspension();
            if (shouldResume && canAutoResumeBattle()) {
              startRenderLoop();
            }
            if (viewport_)
              viewport_->setFocus();
            refreshHudOnly();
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
}

void PureNativeBattleWindow::setupMissionToolbarAndAudio() {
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
}

void PureNativeBattleWindow::setupShortcuts() {
  // F3, F5, F8, F9, Home, and R are handled directly via keyPressEvent()/eventFilter()
  // rather than QShortcut so they still work reliably on Wayland/Xwayland right after
  // screen transitions or dialogue dismissal even before the viewport has been clicked.
}

void PureNativeBattleWindow::setupFrameTimers() {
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
}

PureNativeBattleWindow::~PureNativeBattleWindow() {
  timer_->stop();
  initTimer_->stop();
  benchmarkTimer_->stop();
  dialogueAnimTimer_->stop();
  if (lockstepClient_ && lockstepClient_->isConnected()) {
    lockstepClient_->sendDisconnect(session_ ? session_->tick() : 0u);
  }
  lockstepClient_ = nullptr;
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
