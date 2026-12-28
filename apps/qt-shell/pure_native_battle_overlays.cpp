#include "pure_native_battle.hpp"
#include "../lockstep-net/lockstep_transport.hpp"
#include "../../game/simulation/grimoire_research.hpp"
#include <QApplication>
#include <QComboBox>
#include <QKeyEvent>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPushButton>
#include <QScrollArea>
#include <QShowEvent>
#include <QStyle>
#include <QTimer>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <set>
#include <utility>

using namespace mnm;
using namespace mnm::scene;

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
  if (grimoireOverlay_)
    grimoireOverlay_->setGeometry(rect());
  if (scrollViewer_ && scrollViewer_->modalActive())
    scrollViewer_->setGeometry(rect());
  if (confirmModal_ && confirmModal_->modalActive())
    confirmModal_->setGeometry(rect());
  layoutObserverScoreboard();
}

void PureNativeBattleWindow::keyPressEvent(QKeyEvent *event) {
  if (!options_.campaignEmbedded && !event->isAutoRepeat() &&
      event->modifiers() == Qt::NoModifier && event->key() == Qt::Key_F9) {
    event->accept();
    setFullscreen(!isFullscreenActive());
    return;
  }
  if ((confirmModal_ && confirmModal_->modalActive()) ||
      (preferencesOverlay_ && !preferencesOverlay_->isHidden()) ||
      (miniMenu_ && !miniMenu_->isHidden())) {
    QWidget::keyPressEvent(event);
    return;
  }
  if (grimoireOverlay_ && grimoireOverlay_->isVisible()) {
    if (!event->isAutoRepeat() && event->modifiers() == Qt::NoModifier &&
        (event->key() == Qt::Key_F4 || event->key() == Qt::Key_Escape)) {
      event->accept();
      setGrimoireOverlayVisible(false);
      return;
    }
    QWidget::keyPressEvent(event);
    return;
  }
  if (controlsOverlay_ && controlsOverlay_->isVisible()) {
    if (!event->isAutoRepeat() && event->modifiers() == Qt::NoModifier &&
        (event->key() == Qt::Key_F1 || event->key() == Qt::Key_Escape)) {
      event->accept();
      setControlsOverlayVisible(false);
      return;
    }
    event->accept();
    return;
  }
  if (scrollViewer_ && scrollViewer_->modalActive()) {
    if (event->key() == Qt::Key_Space || event->key() == Qt::Key_Return ||
        event->key() == Qt::Key_Enter || event->key() == Qt::Key_Escape) {
      event->accept();
      closeScrollModal();
      return;
    }
    QWidget::keyPressEvent(event);
    return;
  }
  if (nativeDialogue_ && nativeDialogue_->active &&
      (event->key() == Qt::Key_Space || event->key() == Qt::Key_Return ||
       event->key() == Qt::Key_Enter || event->key() == Qt::Key_Escape ||
       event->key() == Qt::Key_F12)) {
    event->accept();
    clearDialogueCard();
    return;
  }
  if (activeMissionNativeDialogue().has_value()) {
    if (event->key() == Qt::Key_F12) {
      event->accept();
      (void)acknowledgeActiveMissionDialogue(true);
      return;
    }
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter ||
        (event->key() == Qt::Key_Space && !hasActiveTutorialPrompt())) {
      event->accept();
      (void)acknowledgeActiveMissionDialogue(false);
      return;
    }
  }
  const bool modalBlocking =
      (confirmModal_ && confirmModal_->modalActive()) ||
      (scrollViewer_ && scrollViewer_->modalActive()) ||
      (miniMenu_ && !miniMenu_->isHidden()) ||
      (preferencesOverlay_ && !preferencesOverlay_->isHidden()) ||
      (grimoireOverlay_ && grimoireOverlay_->isVisible()) ||
      (controlsOverlay_ && controlsOverlay_->isVisible()) ||
      (mpChatInput_ && mpChatInput_->isVisible());
  if (!event->isAutoRepeat() && !modalBlocking && isVisible()) {
    QWidget *fw = QApplication::focusWidget();
    const bool textInputFocused =
        fw != nullptr && (qobject_cast<QLineEdit *>(fw) != nullptr ||
                          qobject_cast<QComboBox *>(fw) != nullptr);
    if (!textInputFocused && event->modifiers() == Qt::ControlModifier &&
        event->key() == Qt::Key_M) {
      event->accept();
      toggleQuickAudioMute();
      return;
    }
    if (isReplayMode() && !textInputFocused &&
        event->modifiers() == Qt::ShiftModifier) {
      if (event->key() == Qt::Key_Home) {
        event->accept();
        pause();
        seekReplayTo(0u);
        return;
      }
      if (event->key() == Qt::Key_End) {
        event->accept();
        pause();
        seekReplayTo(replay_.finalTick());
        return;
      }
      if (event->key() == Qt::Key_Left && session_ && replay_.player()) {
        event->accept();
        const std::uint32_t hz =
            std::max<std::uint16_t>(1u, replay_.player()->header().tickRateHz);
        const std::uint32_t delta = hz * 5u;
        const std::uint32_t cur = session_->tick();
        seekReplayTo(cur > delta ? cur - delta : 0u);
        return;
      }
      if (event->key() == Qt::Key_Right && session_ && replay_.player()) {
        event->accept();
        const std::uint32_t hz =
            std::max<std::uint16_t>(1u, replay_.player()->header().tickRateHz);
        seekReplayTo(std::min(replay_.finalTick(), session_->tick() + hz * 5u));
        return;
      }
    }
    if (event->modifiers() == Qt::ShiftModifier &&
        (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) &&
        lockstepClient_ && !textInputFocused) {
      event->accept();
      openMultiplayerChatInput(/*teamOnly=*/true);
      return;
    }
    if (event->modifiers() == Qt::NoModifier) {
      if (isReplayMode() && !textInputFocused) {
        switch (event->key()) {
        case Qt::Key_Space:
        case Qt::Key_K:
          event->accept();
          action([this] { togglePlayPause(); });
          return;
        case Qt::Key_Return:
      case Qt::Key_Enter:
        if (lockstepClient_ && !textInputFocused) {
          event->accept();
          openMultiplayerChatInput();
          return;
        }
        break;
      case Qt::Key_Home:
          event->accept();
          pause();
          seekReplayTo(0u);
          return;
        case Qt::Key_End:
          event->accept();
          pause();
          seekReplayTo(replay_.finalTick());
          return;
        case Qt::Key_J:
          if (session_ && replay_.player()) {
            event->accept();
            const std::uint32_t hz =
                std::max<std::uint16_t>(1u, replay_.player()->header().tickRateHz);
            const std::uint32_t delta = hz * 5u;
            const std::uint32_t cur = session_->tick();
            seekReplayTo(cur > delta ? cur - delta : 0u);
            return;
          }
          break;
        case Qt::Key_L:
          if (session_ && replay_.player()) {
            event->accept();
            const std::uint32_t hz =
                std::max<std::uint16_t>(1u, replay_.player()->header().tickRateHz);
            seekReplayTo(std::min(replay_.finalTick(), session_->tick() + hz * 5u));
            return;
          }
          break;
        case Qt::Key_Period:
          event->accept();
          action([this] {
            pause();
            stepSession();
          });
          return;
        case Qt::Key_Comma:
          if (session_ && replay_.player()) {
            event->accept();
            const std::uint32_t hz =
                std::max<std::uint16_t>(1u, replay_.player()->header().tickRateHz);
            const std::uint32_t cur = session_->tick();
            seekReplayTo(cur > hz ? cur - hz : 0u);
            return;
          }
          break;
        case Qt::Key_BracketLeft: {
          event->accept();
          static constexpr std::array<double, 4> kSpeeds{0.5, 1.0, 2.0, 4.0};
          int idx = 1;
          for (int i = 0; i < 4; ++i) {
            if (speedMultiplier_ >= kSpeeds[std::size_t(i)] - 0.05)
              idx = i;
          }
          setSpeed(kSpeeds[std::size_t(std::max(0, idx - 1))]);
          return;
        }
        case Qt::Key_BracketRight: {
          event->accept();
          static constexpr std::array<double, 4> kSpeeds{0.5, 1.0, 2.0, 4.0};
          int idx = 0;
          for (int i = 0; i < 4; ++i) {
            if (speedMultiplier_ >= kSpeeds[std::size_t(i)] - 0.05)
              idx = i;
          }
          setSpeed(kSpeeds[std::size_t(std::min(3, idx + 1))]);
          return;
        }
        default:
          break;
        }
      }
      if (isObserverControlsActive() && !textInputFocused) {
        if (event->key() == Qt::Key_F) {
          event->accept();
          setReplayRevealAllFow(!replayRevealAllFow_);
          return;
        }
        if (event->key() == Qt::Key_V || event->key() == Qt::Key_Tab) {
          event->accept();
          cycleReplayPerspective();
          return;
        }
        if (event->key() == Qt::Key_C) {
          event->accept();
          setReplayFollowCamera(!replayFollowCamera_);
          return;
        }
        if (event->key() == Qt::Key_O) {
          event->accept();
          setObserverScoreboardVisible(!observerScoreboardVisible_);
          return;
        }
        if (event->key() == Qt::Key_0) {
          event->accept();
          setReplayPerspective(std::nullopt, true, false);
          return;
        }
        if (event->key() >= Qt::Key_1 && event->key() <= Qt::Key_8) {
          const int owner = event->key() - Qt::Key_1;
          if (session_) {
            if (const auto st = session_->battle();
                st && owner >= 0 && std::size_t(owner) < st->wizards.size()) {
              event->accept();
              setReplayPerspective(owner, replayRevealAllFow_, true);
              return;
            }
          }
        }
      }
      switch (event->key()) {
      case Qt::Key_F1:
        event->accept();
        setControlsOverlayVisible(!isControlsOverlayVisible());
        return;
      case Qt::Key_F3:
        event->accept();
        setPerformanceHudVisible(!performanceHudVisible_);
        return;
      case Qt::Key_F4:
        event->accept();
        setGrimoireOverlayVisible(!isGrimoireOverlayVisible());
        return;
      case Qt::Key_Return:
      case Qt::Key_Enter:
        if (lockstepClient_ && !textInputFocused) {
          event->accept();
          openMultiplayerChatInput();
          return;
        }
        break;
      case Qt::Key_Home:
        if (!textInputFocused) {
          event->accept();
          focusPlayerWizard();
          return;
        }
        break;
      case Qt::Key_F5:
        event->accept();
        (void)quickSaveCheckpoint();
        return;
      case Qt::Key_F8:
        event->accept();
        (void)quickLoadCheckpoint();
        return;
      case Qt::Key_R:
        if (!textInputFocused) {
          event->accept();
          toggleRoofRemoval();
          return;
        }
        break;
      default:
        break;
      }
    }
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
    layoutControlsOverlay();
    layoutIdleCreaturesOverlay();
    layoutPausedOverlay();
    layoutNetworkOverlay();
    layoutMultiplayerChatUi();
    layoutToastOverlay();
    if (loadingOverlay_ && loadingOverlay_->isVisible()) {
      loadingOverlay_->adjustSize();
      loadingOverlay_->move(
          std::max(0, (viewport_->width() - loadingOverlay_->width()) / 2),
          std::max(0, (viewport_->height() - loadingOverlay_->height()) / 2));
    }
  }
  if (watched == mpChatInput_ && event->type() == QEvent::KeyPress) {
    auto *keyEvent = static_cast<QKeyEvent *>(event);
    if (keyEvent->key() == Qt::Key_Escape) {
      keyEvent->accept();
      closeMultiplayerChatInput();
      return true;
    }
    if (keyEvent->key() == Qt::Key_Tab && !lockstepSpectatorMode_) {
      keyEvent->accept();
      mpChatTeamMode_ = !mpChatTeamMode_;
      refreshMultiplayerChatInputStyle();
      return true;
    }
  }
  if (watched == grimoireOverlay_ && event->type() == QEvent::KeyPress) {
    auto *keyEvent = static_cast<QKeyEvent *>(event);
    if (!keyEvent->isAutoRepeat() && keyEvent->modifiers() == Qt::NoModifier &&
        keyEvent->key() == Qt::Key_F4) {
      keyEvent->accept();
      setGrimoireOverlayVisible(false);
      return true;
    }
  }
  if (watched == viewport_ && event->type() == QEvent::MouseButtonPress) {
    const auto *mouseEvent = static_cast<QMouseEvent *>(event);
    const bool higherModalOpen =
        (confirmModal_ && confirmModal_->modalActive()) ||
        (preferencesOverlay_ && !preferencesOverlay_->isHidden()) ||
        (miniMenu_ && !miniMenu_->isHidden()) ||
        (grimoireOverlay_ && grimoireOverlay_->isVisible()) ||
        (controlsOverlay_ && controlsOverlay_->isVisible()) ||
        (scrollViewer_ && scrollViewer_->modalActive());
    if (!higherModalOpen &&
        (mouseEvent->button() == Qt::LeftButton || mouseEvent->button() == Qt::RightButton)) {
      if (nativeDialogue_ && nativeDialogue_->active && !hasActiveTutorialPrompt()) {
        event->accept();
        clearDialogueCard();
        return true;
      }
      if (activeMissionNativeDialogue().has_value() && !hasActiveTutorialPrompt()) {
        event->accept();
        (void)acknowledgeActiveMissionDialogue(false);
        return true;
      }
    }
  }
  if (watched == viewport_ && event->type() == QEvent::KeyPress) {
    auto *keyEvent = static_cast<QKeyEvent *>(event);
    if (!options_.campaignEmbedded && !keyEvent->isAutoRepeat() &&
        keyEvent->modifiers() == Qt::NoModifier && keyEvent->key() == Qt::Key_F9) {
      keyEvent->accept();
      setFullscreen(!isFullscreenActive());
      return true;
    }
    if ((confirmModal_ && confirmModal_->modalActive()) ||
        (preferencesOverlay_ && !preferencesOverlay_->isHidden()) ||
        (miniMenu_ && !miniMenu_->isHidden())) {
      return QWidget::eventFilter(watched, event);
    }
    if (grimoireOverlay_ && grimoireOverlay_->isVisible()) {
      if (!keyEvent->isAutoRepeat() && keyEvent->modifiers() == Qt::NoModifier &&
          (keyEvent->key() == Qt::Key_F4 || keyEvent->key() == Qt::Key_Escape)) {
        keyEvent->accept();
        setGrimoireOverlayVisible(false);
        return true;
      }
      return true;
    }
    if (controlsOverlay_ && controlsOverlay_->isVisible()) {
      if (!keyEvent->isAutoRepeat() && keyEvent->modifiers() == Qt::NoModifier &&
          (keyEvent->key() == Qt::Key_F1 || keyEvent->key() == Qt::Key_Escape)) {
        keyEvent->accept();
        setControlsOverlayVisible(false);
        return true;
      }
      keyEvent->accept();
      return true;
    }
    if (!keyEvent->isAutoRepeat() && keyEvent->modifiers() == Qt::ControlModifier &&
        keyEvent->key() == Qt::Key_M) {
      keyEvent->accept();
      toggleQuickAudioMute();
      return true;
    }
    if (!keyEvent->isAutoRepeat() && keyEvent->modifiers() == Qt::NoModifier &&
        (keyEvent->key() == Qt::Key_F1 || keyEvent->key() == Qt::Key_F4)) {
      const bool modalBlocking =
          (confirmModal_ && confirmModal_->modalActive()) ||
          (scrollViewer_ && scrollViewer_->modalActive()) ||
          (miniMenu_ && !miniMenu_->isHidden()) ||
          (preferencesOverlay_ && !preferencesOverlay_->isHidden()) ||
          (grimoireOverlay_ && grimoireOverlay_->isVisible()) ||
          (controlsOverlay_ && controlsOverlay_->isVisible());
      if (!modalBlocking) {
        keyEvent->accept();
        if (keyEvent->key() == Qt::Key_F1)
          setControlsOverlayVisible(!isControlsOverlayVisible());
        else
          setGrimoireOverlayVisible(!isGrimoireOverlayVisible());
        return true;
      }
    }
    if (scrollViewer_ && scrollViewer_->modalActive()) {
      if (keyEvent->key() == Qt::Key_Space || keyEvent->key() == Qt::Key_Return ||
          keyEvent->key() == Qt::Key_Enter || keyEvent->key() == Qt::Key_Escape) {
        keyEvent->accept();
        closeScrollModal();
        return true;
      }
      return true;
    }
    if (nativeDialogue_ && nativeDialogue_->active &&
        (keyEvent->key() == Qt::Key_Space || keyEvent->key() == Qt::Key_Return ||
         keyEvent->key() == Qt::Key_Enter || keyEvent->key() == Qt::Key_Escape ||
         keyEvent->key() == Qt::Key_F12)) {
      keyEvent->accept();
      clearDialogueCard();
      return true;
    }
    if (activeMissionNativeDialogue().has_value()) {
      if (keyEvent->key() == Qt::Key_F12) {
        keyEvent->accept();
        (void)acknowledgeActiveMissionDialogue(true);
        return true;
      }
      if (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter ||
          (keyEvent->key() == Qt::Key_Space && !hasActiveTutorialPrompt())) {
        keyEvent->accept();
        (void)acknowledgeActiveMissionDialogue(false);
        return true;
      }
    }
  }
  return QWidget::eventFilter(watched, event);
}

void PureNativeBattleWindow::syncRouterSuspension() {
  if (!router_)
    return;
  const bool tutorialPrompt = hasActiveTutorialPrompt();
  const bool missionDialogueBlocking =
      activeMissionNativeDialogue().has_value() && !tutorialPrompt;
  const bool blocked =
      ((nativeDialogue_ && nativeDialogue_->active) && !tutorialPrompt) ||
      missionDialogueBlocking ||
      (confirmModal_ && confirmModal_->modalActive()) ||
      (scrollViewer_ && scrollViewer_->modalActive()) ||
      (miniMenu_ && !miniMenu_->isHidden()) ||
      (preferencesOverlay_ && !preferencesOverlay_->isHidden()) ||
      (grimoireOverlay_ && grimoireOverlay_->isVisible()) ||
      (controlsOverlay_ && controlsOverlay_->isVisible()) ||
      (mpChatInput_ && mpChatInput_->isVisible());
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
  nativeOptions_.sp1Balance = options.sp1Balance;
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

QString PureNativeBattleWindow::networkHudText() const {
  return networkOverlay_ ? networkOverlay_->text() : QString{};
}

QString PureNativeBattleWindow::multiplayerChatLogText() const {
  return mpChatLogOverlay_ ? mpChatLogOverlay_->text() : QString{};
}

void PureNativeBattleWindow::refreshMultiplayerChatInputStyle() {
  if (!mpChatInput_)
    return;
  const bool team = mpChatTeamMode_ && !lockstepSpectatorMode_;
  mpChatInput_->setPlaceholderText(
      team ? QStringLiteral("[Allies] Team chat (Tab=All, Enter=send, Esc=cancel)...")
           : (lockstepSpectatorMode_
                  ? QStringLiteral("Say (Enter to send, Esc to cancel)...")
                  : QStringLiteral("Say to All (Tab=Allies, /t for team, Enter=send, Esc=cancel)...")));
  mpChatInput_->setStyleSheet(
      team ? QStringLiteral(
                 "QLineEdit#battleMpChatInput {"
                 "  background: rgba(12, 26, 28, 240);"
                 "  color: #d6fff6;"
                 "  border: 1px solid #4af5d0;"
                 "  border-radius: 4px;"
                 "  padding: 4px 8px;"
                 "  font-size: 12px;"
                 "}")
           : QStringLiteral(
                 "QLineEdit#battleMpChatInput {"
                 "  background: rgba(20, 16, 12, 236);"
                 "  color: #fff5d6;"
                 "  border: 1px solid #d4b16a;"
                 "  border-radius: 4px;"
                 "  padding: 4px 8px;"
                 "  font-size: 12px;"
                 "}"));
}

void PureNativeBattleWindow::openMultiplayerChatInput(bool teamOnly) {
  if (!lockstepClient_ || !mpChatInput_ || !viewport_)
    return;
  mpChatTeamMode_ = teamOnly && !lockstepSpectatorMode_;
  refreshMultiplayerChatInputStyle();
  mpChatInput_->clear();
  mpChatInput_->show();
  if (mpChatLogOverlay_ && !mpChatLines_.isEmpty())
    mpChatLogOverlay_->show();
  layoutMultiplayerChatUi();
  mpChatInput_->raise();
  mpChatInput_->setFocus(Qt::ShortcutFocusReason);
  syncRouterSuspension();
}

bool PureNativeBattleWindow::sendMultiplayerChatLine(const QString &rawText, bool teamOnly) {
  if (!lockstepClient_ || !lockstepClient_->isConnected())
    return false;
  QString text = rawText.trimmed();
  if (text.isEmpty())
    return false;
  if (text.compare(QStringLiteral("/mutespec"), Qt::CaseInsensitive) == 0 ||
      text.compare(QStringLiteral("/mutespectators"), Qt::CaseInsensitive) == 0) {
    setSpectatorChatMutedLocally(!mpMuteSpectatorChat_);
    return true;
  }
  bool useTeam = teamOnly && !lockstepSpectatorMode_;
  if (!lockstepSpectatorMode_) {
    if (text.startsWith(QStringLiteral("/team "), Qt::CaseInsensitive)) {
      useTeam = true;
      text = text.mid(6).trimmed();
    } else if (text.startsWith(QStringLiteral("/t "), Qt::CaseInsensitive) ||
               text.startsWith(QStringLiteral("/a "), Qt::CaseInsensitive)) {
      useTeam = true;
      text = text.mid(3).trimmed();
    } else if (text.startsWith(QStringLiteral("/all "), Qt::CaseInsensitive)) {
      useTeam = false;
      text = text.mid(5).trimmed();
    }
  }
  if (text.isEmpty())
    return false;
  return useTeam ? lockstepClient_->sendTeamChatMessage(text.toStdString())
                 : lockstepClient_->sendChatMessage(text.toStdString());
}

bool PureNativeBattleWindow::sendMultiplayerAlliedPing(mnm::hud::CellCoord cell) {
  if (!session_)
    return false;
  if (!lockstepClient_) {
    if (hud_ && hud_->minimap()) {
      hud_->minimap()->addPing(cell, hud::MinimapPingKind::allyAlert, 2800u);
    }
    return true;
  }
  if (lockstepSpectatorMode_) {
    feedback_ = QStringLiteral("Spectator mode is read-only");
    refreshHudOnly();
    return false;
  }
  if (lockstepAwaitingSnapshot_ || lockstepCatchUpTargetFrame_.has_value())
    return false;
  if (mpLastPingTimer_.isValid() && mpLastPingTimer_.elapsed() < 500)
    return false;
  mpLastPingTimer_.restart();
  if (lockstepClient_->sendAlliedMinimapPing(cell.x, cell.y, cell.z)) {
    feedback_ = QStringLiteral("Pinged allies at (%1, %2)").arg(cell.x).arg(cell.y);
    refreshHudOnly();
    return true;
  }
  return false;
}

void PureNativeBattleWindow::closeMultiplayerChatInput() {
  if (!mpChatInput_)
    return;
  const bool wasVisible = mpChatInput_->isVisible();
  mpChatInput_->clear();
  mpChatInput_->hide();
  if (wasVisible) {
    if (viewport_)
      viewport_->setFocus();
    syncRouterSuspension();
    if (mpChatFadeTimer_ && mpChatLogOverlay_ && mpChatLogOverlay_->isVisible())
      mpChatFadeTimer_->start(6000);
  }
}

void PureNativeBattleWindow::setSpectatorChatMutedLocally(bool muted) {
  mpMuteSpectatorChat_ = muted;
  const QString msg = muted ? QStringLiteral("[System]: Spectator chat muted locally")
                            : QStringLiteral("[System]: Spectator chat unmuted");
  feedback_ = msg;
  appendMultiplayerChatLine(msg);
  showViewportToast(msg, 2500);
}

void PureNativeBattleWindow::appendMultiplayerChatLine(const QString &line) {
  if (!mpChatLogOverlay_ || line.trimmed().isEmpty())
    return;
  if (mpMuteSpectatorChat_ &&
      line.trimmed().startsWith(QStringLiteral("[Spectator] "), Qt::CaseInsensitive)) {
    return;
  }
  mpChatLines_.push_back(line.trimmed());
  while (mpChatLines_.size() > 5)
    mpChatLines_.removeFirst();
  mpChatLogOverlay_->setText(mpChatLines_.join(QLatin1Char('\n')));
  mpChatLogOverlay_->show();
  layoutMultiplayerChatUi();
  mpChatLogOverlay_->raise();
  if (mpChatFadeTimer_)
    mpChatFadeTimer_->start(10000);
}

void PureNativeBattleWindow::layoutMultiplayerChatUi() {
  if (!viewport_)
    return;
  const QRect image = viewport_->imageRect().toRect();
  const QRect bounds = image.isEmpty() ? viewport_->rect() : image;
  const int maxW = std::clamp(bounds.width() / 2, 220, 440);
  int bottomY = bounds.bottom() - 12;
  if (mpChatInput_ && mpChatInput_->isVisible()) {
    mpChatInput_->setFixedWidth(maxW);
    mpChatInput_->adjustSize();
    const int h = std::max(26, mpChatInput_->sizeHint().height());
    mpChatInput_->setGeometry(bounds.left() + 10, bottomY - h, maxW, h);
    bottomY -= (h + 6);
  }
  if (mpChatLogOverlay_ && mpChatLogOverlay_->isVisible()) {
    mpChatLogOverlay_->setMaximumWidth(maxW);
    mpChatLogOverlay_->adjustSize();
    const int w = std::min(maxW, std::max(180, mpChatLogOverlay_->width()));
    const int h = mpChatLogOverlay_->heightForWidth(w) > 0 ? mpChatLogOverlay_->heightForWidth(w)
                                                           : mpChatLogOverlay_->height();
    mpChatLogOverlay_->setGeometry(bounds.left() + 10, std::max(bounds.top() + 40, bottomY - h),
                                   w, h);
  }
}

std::optional<std::filesystem::path> PureNativeBattleWindow::writeLockstepDesyncDiagnosticDump(
    std::uint32_t frame, const std::string &diagnostic) const {
  if (!session_)
    return std::nullopt;
  const auto dir = resolvedCheckpointDir();
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  if (ec)
    return std::nullopt;
  const unsigned peerSlot = lockstepClient_ ? unsigned(lockstepClient_->peerSlot()) : 0u;
  const auto path = dir / ("mp-desync-tick-" + std::to_string(frame) + "-slot-" +
                           std::to_string(peerSlot) + ".txt");
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out)
    return std::nullopt;
  const auto &c = session_->committed();
  out << "lockstep_frame=" << frame << "\n";
  out << "sim_tick=" << session_->tick() << "\n";
  out << "peer_slot=" << peerSlot << "\n";
  out << "local_owner=" << session_->localOwner() << "\n";
  out << "diagnostic=" << diagnostic << "\n";
  if (c.native.wizards) {
    out << "wizards_tick=" << c.native.wizards->tick << "\n";
    for (std::size_t wi = 0; wi < c.native.wizards->controllers.size(); ++wi) {
      const unsigned slot = c.native.wizards->controllers[wi].actor;
      out << "wizard[" << wi << "] human=" << (c.world.human[wi] ? 1 : 0);
      if (wi < c.native.wizards->admission.resource.size())
        out << " mana=" << c.native.wizards->admission.resource[wi];
      if (slot < c.world.creatures.size()) {
        const auto &ai = c.world.creatures[slot].ai;
        out << " hp=" << ai.health << " pos=(" << ai.position.x << "," << ai.position.y << ","
            << ai.position.z << ") active=" << (ai.active ? 1 : 0);
      }
      out << "\n";
    }
  }
  unsigned activeCreatures = 0u;
  for (const auto &cr : c.world.creatures) {
    if (cr.ai.active && cr.ai.health > 0)
      ++activeCreatures;
  }
  out << "active_creatures=" << activeCreatures << "\n";
  out.flush();
  return out.good() ? std::optional<std::filesystem::path>(path) : std::nullopt;
}

void PureNativeBattleWindow::refreshNetworkOverlay() {
  if (!networkOverlay_ || !viewport_)
    return;
  if (!lockstepClient_ || options_.smokeTest || options_.benchmarkReport) {
    networkOverlay_->hide();
    return;
  }
  const QString baseProto =
      lockstepClient_->activeDataMode() == mnm::net::LockstepNetMode::Udp ? QStringLiteral("UDP")
                                                                          : QStringLiteral("TCP");
  const QString proto =
      lockstepClient_->isTlsEncrypted() ? (QStringLiteral("TLS+") + baseProto) : baseProto;
  const QString pingStr = lockstepClient_->lastRttMs().has_value()
                              ? QStringLiteral("%1 ms").arg(*lockstepClient_->lastRttMs())
                              : QStringLiteral("--");
  const int delayFrames = lockstepClient_->client().delayFrames();

  if (lockstepDesyncReported_ || lockstepClient_->client().desynced()) {
    networkOverlay_->setStyleSheet(QStringLiteral(
        "QLabel#battleNetworkOverlay {"
        "  background: rgba(64, 14, 14, 232);"
        "  color: #ffd7d7;"
        "  border: 1px solid #ff6b6b;"
        "  border-radius: 4px;"
        "  padding: 3px 9px;"
        "  font-size: 11px;"
        "  font-weight: 700;"
        "}"));
    networkOverlay_->setText(
        QStringLiteral("DESYNC DETECTED  •  Ping: %1  •  Delay: %2t").arg(pingStr).arg(delayFrames));
  } else if (lockstepSpectatorMode_) {
    networkOverlay_->setStyleSheet(QStringLiteral(
        "QLabel#battleNetworkOverlay {"
        "  background: rgba(20, 36, 54, 232);"
        "  color: #c8ecff;"
        "  border: 1px solid #59b4e6;"
        "  border-radius: 4px;"
        "  padding: 3px 9px;"
        "  font-size: 11px;"
        "  font-weight: 700;"
        "}"));
    if (lockstepAwaitingSnapshot_) {
      networkOverlay_->setText(
          QStringLiteral("SPECTATING  •  Downloading battlefield snapshot..."));
    } else if (lockstepCatchUpTargetFrame_.has_value() &&
               lockstepFrame_ < *lockstepCatchUpTargetFrame_) {
      networkOverlay_->setText(QStringLiteral("SPECTATING  •  Catching up (%1 / %2)")
                                   .arg(lockstepFrame_)
                                   .arg(*lockstepCatchUpTargetFrame_));
    } else {
      networkOverlay_->setText(
          QStringLiteral("SPECTATING  •  LIVE (Tick %1)").arg(lockstepFrame_));
    }
  } else if (lockstepAwaitingSnapshot_) {
    networkOverlay_->setStyleSheet(QStringLiteral(
        "QLabel#battleNetworkOverlay {"
        "  background: rgba(20, 36, 54, 232);"
        "  color: #c8ecff;"
        "  border: 1px solid #59b4e6;"
        "  border-radius: 4px;"
        "  padding: 3px 9px;"
        "  font-size: 11px;"
        "  font-weight: 700;"
        "}"));
    networkOverlay_->setText(QStringLiteral("RECONNECTING  •  Downloading battlefield snapshot..."));
  } else if (lockstepCatchUpTargetFrame_.has_value() &&
             lockstepFrame_ < *lockstepCatchUpTargetFrame_) {
    networkOverlay_->setStyleSheet(QStringLiteral(
        "QLabel#battleNetworkOverlay {"
        "  background: rgba(20, 36, 54, 232);"
        "  color: #c8ecff;"
        "  border: 1px solid #59b4e6;"
        "  border-radius: 4px;"
        "  padding: 3px 9px;"
        "  font-size: 11px;"
        "  font-weight: 700;"
        "}"));
    networkOverlay_->setText(QStringLiteral("CATCHING UP  •  Tick %1 / %2")
                                 .arg(lockstepFrame_)
                                 .arg(*lockstepCatchUpTargetFrame_));
  } else if (lockstepStalled_) {
    const qint64 stallMs = std::max<qint64>(0, lockstepStallTimer_.elapsed());
    const std::uint32_t mask = lockstepClient_->waitingPeerMask();
    QStringList waitingNames;
    for (std::uint8_t s = 1u; s <= mnm::game::kPe32LockstepMaxPeers; ++s) {
      if ((mask & (1u << (s - 1u))) != 0u)
        waitingNames.push_back(peerDisplayNameForSlot(s));
    }
    const QString who = waitingNames.isEmpty() ? QStringLiteral("other players")
                                               : waitingNames.join(QStringLiteral(", "));
    if (stallMs >= 150) {
      networkOverlay_->setStyleSheet(QStringLiteral(
          "QLabel#battleNetworkOverlay {"
          "  background: rgba(54, 34, 10, 232);"
          "  color: #ffe28a;"
          "  border: 1px solid #f0b34a;"
          "  border-radius: 4px;"
          "  padding: 3px 9px;"
          "  font-size: 11px;"
          "  font-weight: 700;"
          "}"));
      networkOverlay_->setText(
          QStringLiteral("Waiting for %1 (%2s)  •  Ping: %3")
              .arg(who)
              .arg(QString::number(double(stallMs) / 1000.0, 'f', 1))
              .arg(pingStr));
    } else {
      networkOverlay_->setText(
          QStringLiteral("%1  •  Ping: %2  •  Delay: %3t").arg(proto, pingStr).arg(delayFrames));
    }
  } else {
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
    networkOverlay_->setText(
        QStringLiteral("%1  •  Ping: %2  •  Delay: %3t").arg(proto, pingStr).arg(delayFrames));
  }
  if (networkOverlay_->isHidden())
    networkOverlay_->show();
  layoutNetworkOverlay();
  networkOverlay_->raise();
}

void PureNativeBattleWindow::layoutNetworkOverlay() {
  if (networkOverlay_ && viewport_ && !networkOverlay_->isHidden()) {
    const QRect image = viewport_->imageRect().toRect();
    const QRect bounds = image.isEmpty() ? viewport_->rect() : image;
    networkOverlay_->adjustSize();
    networkOverlay_->move(bounds.left() + 10, bounds.top() + 10);
  }
  layoutObserverScoreboard();
}

void PureNativeBattleWindow::setObserverScoreboardVisible(bool visible) {
  observerScoreboardVisible_ = visible;
  if (replayScoreboardToggle_) {
    updatingReplayObserverUi_ = true;
    replayScoreboardToggle_->setChecked(visible);
    updatingReplayObserverUi_ = false;
  }
  refreshObserverScoreboard();
}

QString PureNativeBattleWindow::observerScoreboardText() const {
  return lastObserverScoreboardText_;
}

void PureNativeBattleWindow::refreshObserverScoreboard() {
  if (!observerScoreboardOverlay_ || !observerScoreboardRowsLayout_)
    return;
  const bool showBoard = isObserverControlsActive() && observerScoreboardVisible_ && session_ &&
                         !options_.smokeTest && !options_.benchmarkReport;
  if (!showBoard) {
    observerScoreboardOverlay_->hide();
    lastObserverScoreboardText_.clear();
    return;
  }
  const auto status = session_->battle();
  if (!status || status->wizards.empty()) {
    observerScoreboardOverlay_->hide();
    lastObserverScoreboardText_.clear();
    return;
  }

  // Count active non-wizard creatures per wizard owner from committed world state.
  std::array<unsigned, 8> creatureCounts{};
  const auto &c = session_->committed();
  std::array<unsigned, 8> wizardActors{};
  wizardActors.fill(0xffffffffu);
  if (c.native.wizards) {
    for (std::size_t i = 0; i < c.native.wizards->controllers.size() && i < 8u; ++i)
      wizardActors[i] = c.native.wizards->controllers[i].actor;
  }
  for (std::size_t ci = 0; ci < c.world.creatures.size(); ++ci) {
    const auto &cr = c.world.creatures[ci];
    if (!cr.ai.active || cr.ai.health == 0)
      continue;
    const int owner = cr.ai.owner;
    if (owner >= 0 && owner < 8 && unsigned(ci) != wizardActors[std::size_t(owner)])
      ++creatureCounts[std::size_t(owner)];
  }

  // Detect whether teams are active (any wizard sharing a team or non-trivial team assignment).
  bool showTeams = false;
  if (status->wizards.size() >= 2u) {
    std::set<unsigned> distinctTeams;
    for (const auto &w : status->wizards)
      distinctTeams.insert(w.team);
    showTeams = distinctTeams.size() < status->wizards.size() || distinctTeams.size() == 2u;
  }

  const std::size_t count = status->wizards.size();
  while (observerScoreboardRows_.size() < count) {
    const int owner = int(observerScoreboardRows_.size());
    auto *btn = new QPushButton(observerScoreboardOverlay_);
    btn->setObjectName(QStringLiteral("observerScoreboardRow%1").arg(owner));
    btn->setFocusPolicy(Qt::NoFocus);
    btn->setCursor(Qt::PointingHandCursor);
    connect(btn, &QPushButton::clicked, this, [this, owner] {
      if (isObserverControlsActive())
        setReplayPerspective(owner, replayRevealAllFow_, true);
    });
    observerScoreboardRowsLayout_->addWidget(btn);
    observerScoreboardRows_.push_back(btn);
  }
  for (std::size_t i = count; i < observerScoreboardRows_.size(); ++i)
    observerScoreboardRows_[i]->hide();

  QStringList lines;
  lines.reserve(int(count));
  for (std::size_t i = 0; i < count; ++i) {
    const auto &w = status->wizards[i];
    const QString name = w.name.empty() ? QStringLiteral("Wizard %1").arg(i + 1u)
                                        : QString::fromStdString(w.name);
    const bool activePov = replayObserverOwner_.has_value() && *replayObserverOwner_ == int(i);
    const QString povTag = activePov ? QStringLiteral("[POV] ") : QStringLiteral("      ");
    const QString teamTag =
        showTeams ? QStringLiteral("[T%1] ").arg(w.team + 1u) : QString();
    const QString aiTag = w.human ? QString() : QStringLiteral(" (AI)");
    const QString stateStr =
        w.alive ? QStringLiteral("HP %1/%2  MP %3  Units %4")
                      .arg(w.health)
                      .arg(std::max(1u, w.maxHealth))
                      .arg(w.mana)
                      .arg(i < creatureCounts.size() ? creatureCounts[i] : 0u)
                : QStringLiteral("DEFEATED");
    const QString rowText = QStringLiteral("%1P%2 %3%4%5  |  %6")
                                .arg(povTag)
                                .arg(i + 1u)
                                .arg(teamTag, name, aiTag, stateStr);
    lines.push_back(rowText.trimmed());
    QPushButton *btn = observerScoreboardRows_[i];
    if (btn->text() != rowText)
      btn->setText(rowText);
    const bool prevActive = btn->property("activePov").toBool();
    const bool prevDefeated = btn->property("defeated").toBool();
    if (prevActive != activePov || prevDefeated != !w.alive) {
      btn->setProperty("activePov", activePov);
      btn->setProperty("defeated", !w.alive);
      btn->style()->unpolish(btn);
      btn->style()->polish(btn);
    }
    btn->show();
  }
  lastObserverScoreboardText_ = lines.join(QLatin1Char('\n'));
  if (observerScoreboardOverlay_->isHidden())
    observerScoreboardOverlay_->show();
  layoutObserverScoreboard();
  observerScoreboardOverlay_->raise();
}

void PureNativeBattleWindow::layoutObserverScoreboard() {
  if (!observerScoreboardOverlay_ || !viewport_ || observerScoreboardOverlay_->isHidden())
    return;
  const QRect image = viewport_->imageRect().toRect();
  const QRect bounds = image.isEmpty() ? viewport_->rect() : image;
  observerScoreboardOverlay_->adjustSize();
  int topY = bounds.top() + 10;
  if (networkOverlay_ && !networkOverlay_->isHidden())
    topY = networkOverlay_->geometry().bottom() + 6;
  observerScoreboardOverlay_->move(bounds.left() + 10, topY);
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
  const QRect image = viewport_->imageRect().toRect();
  const QRect bounds = image.isEmpty() ? viewport_->rect() : image;
  const int margin = 10;
  const int maxW = std::max(180, bounds.width() - margin * 2);
  perfOverlay_->setMaximumWidth(maxW);
  perfOverlay_->adjustSize();
  const int w = std::min(perfOverlay_->width(), maxW);
  if (perfOverlay_->width() != w)
    perfOverlay_->resize(w, perfOverlay_->height());
  const int x = std::max(bounds.left() + margin, bounds.right() - w - margin + 1);
  perfOverlay_->move(x, bounds.top() + margin);
  layoutIdleCreaturesOverlay();
}

void PureNativeBattleWindow::refreshControlsOverlayMode() {
  if (!controlsModeSubtitle_)
    return;
  if (isReplayMode()) {
    controlsModeSubtitle_->setText(
        QStringLiteral("Replay Observer Mode • Space play/pause • F reveal map • V perspective • F1/Esc close"));
  } else {
    controlsModeSubtitle_->setText(
        QStringLiteral("Live Battle Mode • Press F1 or Esc to close"));
  }
}

void PureNativeBattleWindow::layoutControlsOverlay() {
  if (!controlsOverlay_ || !viewport_)
    return;
  if (auto *outer = controlsOverlay_->layout()) {
    const bool tight = viewport_->width() < 760 || viewport_->height() < 460;
    outer->setContentsMargins(tight ? 9 : 14, tight ? 8 : 12, tight ? 9 : 14, tight ? 8 : 12);
    outer->setSpacing(tight ? 5 : 8);
  }
  const QSize hint = controlsOverlay_->sizeHint();
  int desiredW = hint.width();
  int desiredH = hint.height();
  if (auto *scroll = controlsOverlay_->findChild<QScrollArea *>()) {
    if (auto *body = scroll->widget()) {
      const QSize bodyHint = body->sizeHint();
      desiredW = std::max(desiredW, bodyHint.width() + 36);
      desiredH = std::max(desiredH, bodyHint.height() + 74);
    }
  }
  const int margin = viewport_->width() < 760 ? 12 : 24;
  const int maxW = std::max(300, viewport_->width() - margin);
  const int maxH = std::max(200, viewport_->height() - margin);
  const int w = std::min(desiredW, maxW);
  const int h = std::min(desiredH, maxH);
  controlsOverlay_->resize(w, h);
  controlsOverlay_->move(std::max(0, (viewport_->width() - w) / 2),
                         std::max(0, (viewport_->height() - h) / 2));
}

void PureNativeBattleWindow::toggleQuickAudioMute() {
  audioQuickMuted_ = !audioQuickMuted_;
  const bool enabled = !audioQuickMuted_;
  if (audio_)
    audio_->setMuted(audioQuickMuted_);
  if (music_)
    music_->setMuted(audioQuickMuted_);
  if (audioToggle_) {
    QSignalBlocker block(audioToggle_);
    audioToggle_->setChecked(enabled);
    audioToggle_->setText(enabled ? QStringLiteral("SFX On") : QStringLiteral("SFX Off"));
  }
  if (musicToggle_) {
    QSignalBlocker block(musicToggle_);
    musicToggle_->setChecked(enabled);
    musicToggle_->setText(enabled ? QStringLiteral("Music On") : QStringLiteral("Music Off"));
  }
  showViewportToast(audioQuickMuted_ ? QStringLiteral("Audio Muted  (Ctrl+M)")
                                     : QStringLiteral("Audio Unmuted  (Ctrl+M)"));
  Q_EMIT audioQuickMuteToggled(audioQuickMuted_);
}

void PureNativeBattleWindow::showViewportToast(const QString &text, int durationMs) {
  if (!toastOverlay_ || !viewport_)
    return;
  if (text.trimmed().isEmpty()) {
    toastOverlay_->hide();
    if (toastTimer_)
      toastTimer_->stop();
    return;
  }
  toastOverlay_->setText(text);
  toastOverlay_->adjustSize();
  toastOverlay_->show();
  layoutToastOverlay();
  toastOverlay_->raise();
  if (toastTimer_)
    toastTimer_->start(std::max(400, durationMs));
}

void PureNativeBattleWindow::layoutToastOverlay() {
  if (!toastOverlay_ || !viewport_ || toastOverlay_->isHidden())
    return;
  const QRect image = viewport_->imageRect().toRect();
  const QRect bounds = image.isEmpty() ? viewport_->rect() : image;
  toastOverlay_->adjustSize();
  const int x = bounds.left() + std::max(0, (bounds.width() - toastOverlay_->width()) / 2);
  const int y = std::max(bounds.top() + 8, bounds.bottom() - toastOverlay_->height() - 14);
  toastOverlay_->move(x, y);
}

void PureNativeBattleWindow::refreshPausedOverlay() {
  if (!pausedOverlay_ || !viewport_)
    return;
  const bool modalOpen =
      (miniMenu_ && miniMenu_->isVisible()) ||
      (preferencesOverlay_ && preferencesOverlay_->isVisible()) ||
      (grimoireOverlay_ && grimoireOverlay_->isVisible()) ||
      (confirmModal_ && confirmModal_->isVisible()) ||
      (scrollViewer_ && scrollViewer_->isVisible()) ||
      (dialogueCard_ && dialogueCard_->isVisible()) ||
      (controlsOverlay_ && controlsOverlay_->isVisible()) ||
      (loadingOverlay_ && loadingOverlay_->isVisible()) ||
      activeMissionNativeDialogue().has_value();
  const bool lockstepPaused = lockstepClient_ && lockstepClient_->client().paused();
  const bool showPaused =
      session_ && !isReplayMode() && !options_.smokeTest && !options_.benchmarkReport &&
      !modalOpen && (!isBattleRunning() || lockstepPaused) &&
      lastHudSnapshot_.outcome == hud::BattleOutcome::playing;
  if (showPaused) {
    if (lockstepPaused && lockstepPausedBySlot_.has_value()) {
      pausedOverlay_->setText(
          QStringLiteral("PAUSED BY %1  •  Press Space to resume")
              .arg(peerDisplayNameForSlot(*lockstepPausedBySlot_).toUpper()));
    } else {
      pausedOverlay_->setText(QStringLiteral("PAUSED  •  Press Space to resume"));
    }
  }
  if (pausedOverlay_->isVisible() != showPaused)
    pausedOverlay_->setVisible(showPaused);
  if (showPaused) {
    layoutPausedOverlay();
    pausedOverlay_->raise();
  }
}

void PureNativeBattleWindow::layoutPausedOverlay() {
  if (!pausedOverlay_ || !viewport_ || pausedOverlay_->isHidden())
    return;
  const QRect image = viewport_->imageRect().toRect();
  const QRect bounds = image.isEmpty() ? viewport_->rect() : image;
  pausedOverlay_->adjustSize();
  int x = bounds.left() + std::max(0, (bounds.width() - pausedOverlay_->width()) / 2);
  int y = bounds.top() + 12;
  const QRect candidate(x, y, pausedOverlay_->width(), pausedOverlay_->height());
  const bool overlapsRightChrome =
      (grimoireButton_ && grimoireButton_->isVisible() &&
       candidate.intersects(grimoireButton_->geometry().adjusted(-6, -2, 6, 2))) ||
      (idleCreaturesButton_ && idleCreaturesButton_->isVisible() &&
       candidate.intersects(idleCreaturesButton_->geometry().adjusted(-6, -2, 6, 2))) ||
      (perfOverlay_ && perfOverlay_->isVisible() &&
       candidate.intersects(perfOverlay_->geometry().adjusted(-6, -2, 6, 2)));
  if (overlapsRightChrome) {
    int belowY = y;
    if (grimoireButton_ && grimoireButton_->isVisible())
      belowY = std::max(belowY, grimoireButton_->geometry().bottom() + 6);
    if (idleCreaturesButton_ && idleCreaturesButton_->isVisible())
      belowY = std::max(belowY, idleCreaturesButton_->geometry().bottom() + 6);
    if (perfOverlay_ && perfOverlay_->isVisible())
      belowY = std::max(belowY, perfOverlay_->geometry().bottom() + 6);
    y = belowY;
  }
  pausedOverlay_->move(x, y);
}

void PureNativeBattleWindow::resetMatchStats() {
  matchStats_ = {};
  trackedUnitsForStats_.clear();
}

void PureNativeBattleWindow::updateMatchStats() {
  if (!session_ || isReplayMode())
    return;
  matchStats_.elapsedTicks = session_->tick();
  const auto &creatures = session_->committed().world.creatures;
  const auto &gens = session_->committed().generations;
  const auto status = session_->battle();
  const int localOwner = session_->localOwner();
  const auto isOwnerAllied = [&](int owner) -> bool {
    if (owner == localOwner)
      return true;
    if (status && localOwner >= 0 && std::size_t(localOwner) < status->wizards.size() &&
        owner >= 0 && std::size_t(owner) < status->wizards.size()) {
      return status->wizards[std::size_t(owner)].team ==
             status->wizards[std::size_t(localOwner)].team;
    }
    return false;
  };
  if (trackedUnitsForStats_.size() != creatures.size())
    trackedUnitsForStats_.assign(creatures.size(), {});
  std::uint32_t livingFriendly = 0u;
  for (std::size_t slot = 0u; slot < creatures.size(); ++slot) {
    const auto &ai = creatures[slot].ai;
    const std::uint32_t gen = slot < gens.size() ? gens[slot] : 0u;
    const bool aliveNow = ai.active && ai.health > 0;
    const bool alliedNow = isOwnerAllied(ai.owner);
    auto &prev = trackedUnitsForStats_[slot];
    if (prev.alive && (!aliveNow || prev.generation != gen)) {
      if (prev.friendly)
        ++matchStats_.friendlyUnitsLost;
      else
        ++matchStats_.enemiesDefeated;
    }
    prev.alive = aliveNow;
    prev.friendly = alliedNow;
    prev.generation = gen;
    if (aliveNow && ai.owner == localOwner && encounter::isCombatCreature(ai.type))
      ++livingFriendly;
  }
  matchStats_.livingFriendlyCreatures = livingFriendly;
  if (lastAutoSavedReplayPath_.has_value())
    matchStats_.replayPath = lastAutoSavedReplayPath_;
}

PureNativeBattleMatchStats PureNativeBattleWindow::battleMatchStats() const {
  PureNativeBattleMatchStats out = matchStats_;
  if (session_)
    out.elapsedTicks = session_->tick();
  if (lastAutoSavedReplayPath_.has_value())
    out.replayPath = lastAutoSavedReplayPath_;
  return out;
}

void PureNativeBattleWindow::setControlsOverlayVisible(bool visible) {
  if (!controlsOverlay_)
    return;
  if (visible) {
    refreshControlsOverlayMode();
    layoutControlsOverlay();
    controlsOverlay_->show();
    controlsOverlay_->raise();
  } else {
    controlsOverlay_->hide();
    if (viewport_)
      viewport_->setFocus(Qt::OtherFocusReason);
  }
  syncRouterSuspension();
}

bool PureNativeBattleWindow::isControlsOverlayVisible() const {
  return controlsOverlay_ && controlsOverlay_->isVisible();
}

std::optional<GrimoireWidget::Location>
PureNativeBattleWindow::resolveGrimoireLocationForSpell(unsigned spellId) const {
  if (!grimoireOverlay_)
    return std::nullopt;
  std::optional<std::uint16_t> flatIndex;
  if (command_session::isSummonSpell(spellId))
    flatIndex = game::grimoireCreatureIndex(spellId);
  if (!flatIndex)
    flatIndex = game::grimoireSpellIndex(spellId);
  if (!flatIndex)
    return std::nullopt;
  const int chapter = int(*flatIndex / assets::kGrimoireSectionStride);
  const int section = int(*flatIndex % assets::kGrimoireSectionStride);
  const auto &book = grimoireOverlay_->book();
  if (chapter < 0 || chapter >= book.chapters.size())
    return std::nullopt;
  for (const auto &entry : book.chapters[chapter].entries) {
    if (entry.section == section && !entry.levels.isEmpty()) {
      GrimoireWidget::Location loc;
      loc.chapter = chapter;
      loc.section = section;
      loc.level = entry.levels.lastKey();
      loc.page = 0;
      loc.illustration = false;
      return loc;
    }
  }
  return std::nullopt;
}

std::optional<GrimoireWidget::Location> PureNativeBattleWindow::resolveContextGrimoireLocation() const {
  if (!grimoireOverlay_ || !session_)
    return std::nullopt;
  // 1. If a spell is currently armed, jump directly to its creature (for summon spells)
  //    or its spell entry in Chapter 5.
  if (aiming_.has_value()) {
    if (const auto loc = resolveGrimoireLocationForSpell(*aiming_))
      return loc;
  }
  std::optional<std::uint16_t> flatIndex;
  // 2. Otherwise, if a non-wizard creature is selected, jump to that creature's Chapter 4 entry.
  if (!members_.empty()) {
    const auto &creatures = session_->committed().world.creatures;
    for (const auto &sid : members_) {
      if (sid.slot < creatures.size()) {
        const auto type = creatures[sid.slot].ai.type;
        if (type != 0u) {
          flatIndex = game::grimoireCreatureIndex(type);
          if (flatIndex)
            break;
        }
      }
    }
  }
  if (!flatIndex)
    return std::nullopt;
  const int chapter = int(*flatIndex / assets::kGrimoireSectionStride);
  const int section = int(*flatIndex % assets::kGrimoireSectionStride);
  const auto &book = grimoireOverlay_->book();
  if (chapter < 0 || chapter >= book.chapters.size())
    return std::nullopt;
  for (const auto &entry : book.chapters[chapter].entries) {
    if (entry.section == section && !entry.levels.isEmpty()) {
      GrimoireWidget::Location loc;
      loc.chapter = chapter;
      loc.section = section;
      loc.level = entry.levels.lastKey();
      loc.page = 0;
      loc.illustration = false;
      return loc;
    }
  }
  return std::nullopt;
}

void PureNativeBattleWindow::openGrimoireForSpell(unsigned spellId) {
  setGrimoireOverlayVisible(true);
  if (!grimoireOverlay_ || !grimoireOverlay_->isVisible())
    return;
  if (const auto loc = resolveGrimoireLocationForSpell(spellId)) {
    QString navErr;
    (void)grimoireOverlay_->setLocation(*loc, &navErr);
  }
}

void PureNativeBattleWindow::setGrimoireOverlayVisible(bool visible) {
  if (visible) {
    if (controlsOverlay_ && controlsOverlay_->isVisible())
      controlsOverlay_->hide();
    if (!grimoireOverlay_) {
      grimoireOverlay_ = new GrimoireWidget(this);
      grimoireOverlay_->setObjectName(QStringLiteral("battleGrimoireOverlay"));
      grimoireOverlay_->installEventFilter(this);
      QString err;
      if (!grimoireOverlay_->loadAssets(QString::fromStdString(install_.string()), &err)) {
        feedback_ = QStringLiteral("Grimoire unavailable: %1").arg(err);
        grimoireOverlay_->deleteLater();
        grimoireOverlay_ = nullptr;
        refreshHudOnly();
        return;
      }
      connect(grimoireOverlay_, &GrimoireWidget::closed, this, [this] {
        if (audio_)
          audio_->play(mnm::shell::BattleAudioCue::menuClick, -600);
        setGrimoireOverlayVisible(false);
      });
      connect(grimoireOverlay_, &GrimoireWidget::pageChanged, this,
              [this](const GrimoireWidget::Location &) {
                if (audio_)
                  audio_->play(mnm::shell::BattleAudioCue::menuClick, -900);
              });
    }
    if (!grimoireAdapterLoaded_ || grimoireAdapter_.sp1Balance() != nativeOptions_.sp1Balance) {
      QString adapterErr;
      grimoireAdapterLoaded_ =
          grimoireAdapter_.load(install_, &adapterErr, nativeOptions_.sp1Balance);
    }
    if (grimoireAdapterLoaded_)
      grimoireOverlay_->setDynamicStatValues(grimoireAdapter_.dynamicStatValues());
    // In-battle Grimoire is a full tactical reference across campaign, quick battle, and replay.
    grimoireOverlay_->setUnlockedEntries({}, false);
    if (const auto ctxLoc = resolveContextGrimoireLocation()) {
      QString navErr;
      (void)grimoireOverlay_->setLocation(*ctxLoc, &navErr);
    }
    const bool alreadyVisible = grimoireOverlay_->isVisible();
    if (!alreadyVisible)
      resumeAfterGrimoire_ = isBattleRunning();
    pause();
    if (audio_ && !alreadyVisible)
      audio_->play(mnm::shell::BattleAudioCue::menuClick, -600);
    grimoireOverlay_->setGeometry(rect());
    grimoireOverlay_->show();
    grimoireOverlay_->raise();
    grimoireOverlay_->focusFirstControl();
    syncRouterSuspension();
    refreshHudOnly();
    return;
  }

  if (!grimoireOverlay_ || !grimoireOverlay_->isVisible())
    return;
  const bool shouldResume = resumeAfterGrimoire_;
  resumeAfterGrimoire_ = false;
  grimoireOverlay_->hide();
  syncRouterSuspension();
  if (shouldResume && canAutoResumeBattle())
    startRenderLoop();
  if (viewport_)
    viewport_->setFocus(Qt::OtherFocusReason);
  if (session_)
    refreshHudOnly();
}

bool PureNativeBattleWindow::isGrimoireOverlayVisible() const {
  return grimoireOverlay_ && grimoireOverlay_->isVisible();
}

void PureNativeBattleWindow::resetMinimapAlertTracking() {
  prevWizardHealthForPing_.reset();
  prevPopOwnersForPing_.clear();
  prevPopContestedForPing_.clear();
  wizardPingCooldown_.invalidate();
  popPingCooldown_.invalidate();
  if (hud_ && hud_->minimap())
    hud_->minimap()->clearPings();
}

void PureNativeBattleWindow::updateMinimapAlertPings(const hud::HudSnapshot &snap) {
  if (!hud_ || !hud_->minimap() || isReplayMode() || snap.outcome != hud::BattleOutcome::playing)
    return;

  // 1. Local wizard taking damage -> crimson attack alert ping at wizard cell (2.5s cooldown).
  if (snap.wizard.id.has_value()) {
    if (prevWizardHealthForPing_.has_value() && snap.wizard.health < *prevWizardHealthForPing_ &&
        snap.wizard.health > 0u) {
      if (!wizardPingCooldown_.isValid() || wizardPingCooldown_.elapsed() >= 2500) {
        for (const auto &u : snap.units) {
          if (u.id == *snap.wizard.id && u.alive) {
            hud_->minimap()->addPing(u.cell, hud::MinimapPingKind::attackAlert, 2800u);
            wizardPingCooldown_.restart();
            break;
          }
        }
      }
    }
    prevWizardHealthForPing_ = snap.wizard.health;
  } else {
    prevWizardHealthForPing_.reset();
  }

  // 2. Friendly Place of Power becoming contested or captured by an enemy -> gold diamond ping.
  const std::size_t n = snap.placesOfPower.size();
  if (prevPopOwnersForPing_.size() == n && prevPopContestedForPing_.size() == n) {
    for (std::size_t i = 0; i < n; ++i) {
      const auto &site = snap.placesOfPower[i];
      const bool becameContested = !prevPopContestedForPing_[i] && site.contested;
      const bool lostFriendly =
          prevPopOwnersForPing_[i] == hud::Faction::friendly && site.owner != hud::Faction::friendly;
      if ((becameContested || lostFriendly) &&
          (!popPingCooldown_.isValid() || popPingCooldown_.elapsed() >= 2500)) {
        hud_->minimap()->addPing(site.cell, hud::MinimapPingKind::placeOfPowerAlert, 2800u);
        popPingCooldown_.restart();
      }
    }
  }
  prevPopOwnersForPing_.resize(n);
  prevPopContestedForPing_.resize(n);
  for (std::size_t i = 0; i < n; ++i) {
    prevPopOwnersForPing_[i] = snap.placesOfPower[i].owner;
    prevPopContestedForPing_[i] = snap.placesOfPower[i].contested;
  }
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
      (grimoireOverlay_ && grimoireOverlay_->isVisible()) ||
      (confirmModal_ && confirmModal_->isVisible()) ||
      (scrollViewer_ && scrollViewer_->isVisible()) ||
      (dialogueCard_ && dialogueCard_->isVisible()) ||
      (controlsOverlay_ && controlsOverlay_->isVisible());
  const bool showGrimoireBtn = session_ && !modalOpen && !options_.smokeTest &&
                               !options_.benchmarkReport;
  bool grimoireVisChanged = false;
  if (grimoireButton_) {
    if (grimoireButton_->isVisible() != showGrimoireBtn) {
      grimoireButton_->setVisible(showGrimoireBtn);
      grimoireVisChanged = true;
    }
  }
  const bool active =
      session_ && !isReplayMode() && !modalOpen &&
      lastHudSnapshot_.outcome == hud::BattleOutcome::playing;
  if (!active) {
    if (!idleCreaturesButton_->isHidden())
      idleCreaturesButton_->hide();
    if (idleCreatureFeedback_ && !idleCreatureFeedback_->isHidden())
      idleCreatureFeedback_->hide();
    if (grimoireVisChanged)
      layoutIdleCreaturesOverlay();
    refreshPausedOverlay();
    return;
  }
  const unsigned count = lastHudSnapshot_.idleCreatureCount;
  const QString label = QStringLiteral("Idle: %1  (F2)").arg(count);
  const bool wasHidden = idleCreaturesButton_->isHidden();
  const bool textChanged = idleCreaturesButton_->text() != label;
  if (textChanged)
    idleCreaturesButton_->setText(label);
  if (idleCreaturesButton_->isEnabled() != (count > 0u))
    idleCreaturesButton_->setEnabled(count > 0u);
  if (wasHidden)
    idleCreaturesButton_->show();
  if (wasHidden || textChanged || grimoireVisChanged)
    layoutIdleCreaturesOverlay();
  refreshPausedOverlay();
}

void PureNativeBattleWindow::layoutIdleCreaturesOverlay() {
  if (!idleCreaturesButton_ || !viewport_)
    return;
  const QRect image = viewport_->imageRect().toRect();
  const QRect bounds = image.isEmpty() ? viewport_->rect() : image;
  int topY = bounds.top() + 12;
  if (perfOverlay_ && perfOverlay_->isVisible())
    topY = std::max(topY, perfOverlay_->geometry().bottom() + 6);
  const QSize btnHint = idleCreaturesButton_->sizeHint();
  if (idleCreaturesButton_->size() != btnHint)
    idleCreaturesButton_->adjustSize();
  const int btnX = std::max(bounds.left(), bounds.right() - idleCreaturesButton_->width() - 11);
  if (idleCreaturesButton_->pos() != QPoint(btnX, topY))
    idleCreaturesButton_->move(btnX, topY);
  if (grimoireButton_ && grimoireButton_->isVisible()) {
    const QSize grimHint = grimoireButton_->sizeHint();
    if (grimoireButton_->size() != grimHint)
      grimoireButton_->adjustSize();
    const int rightAnchor = idleCreaturesButton_->isVisible()
                                ? (btnX - 6)
                                : (bounds.right() - 11);
    const int grimX = std::max(bounds.left(), rightAnchor - grimoireButton_->width());
    if (grimoireButton_->pos() != QPoint(grimX, topY))
      grimoireButton_->move(grimX, topY);
  }
  if (idleCreatureFeedback_) {
    const bool showFb =
        idleCreaturesButton_->isVisible() && !idleCreatureFeedback_->text().isEmpty();
    if (showFb) {
      const QSize fbHint = idleCreatureFeedback_->sizeHint();
      if (idleCreatureFeedback_->size() != fbHint)
        idleCreatureFeedback_->adjustSize();
      const int fbX =
          std::max(bounds.left(), bounds.right() - idleCreatureFeedback_->width() - 11);
      const QPoint fbPos(fbX, idleCreaturesButton_->geometry().bottom() + 5);
      if (idleCreatureFeedback_->pos() != fbPos)
        idleCreatureFeedback_->move(fbPos);
      if (idleCreatureFeedback_->isHidden()) {
        idleCreatureFeedback_->show();
        idleCreatureFeedback_->raise();
      }
    } else if (!idleCreatureFeedback_->isHidden()) {
      idleCreatureFeedback_->hide();
    }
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
      (scrollViewer_ && scrollViewer_->modalActive()) ||
      (miniMenu_ && !miniMenu_->isHidden()) ||
      (preferencesOverlay_ && !preferencesOverlay_->isHidden()) ||
      (grimoireOverlay_ && !grimoireOverlay_->isHidden()))
    return false;
  return session_->battle() && session_->battle()->result == BattleResult::playing;
}

void PureNativeBattleWindow::openInBattleMenu() {
  if (controlsOverlay_ && controlsOverlay_->isVisible())
    controlsOverlay_->hide();
  if (options_.campaignEmbedded) {
    syncRouterSuspension();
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
  // Ensure manual showDialogueCard() callers omitting panel/canvas still render a
  // visible centered SPEECHBOX_3 card instead of leaving an invisible input-locking modal.
  if (nativeDialogue_->panel.isEmpty()) {
    const int styleId = nativeDialogue_->style > 0u
                            ? std::clamp(int(nativeDialogue_->style), 1, 33)
                            : 3;
    nativeDialogue_->style = static_cast<std::uint32_t>(styleId);
    if (nativeDialogue_->canvas.isEmpty())
      nativeDialogue_->canvas = QSize(800, 600);
    if (dialogueCard_ && dialogueCard_->styleCount() > 0) {
      nativeDialogue_->panel = dialogueCard_->speechBoxDefaultPanel(styleId);
    } else {
      nativeDialogue_->panel = QRect(180, 160, 440, 220);
    }
  } else if (nativeDialogue_->canvas.isEmpty()) {
    nativeDialogue_->canvas = QSize(800, 600);
  }
  if (session_ && !session_->dialogueFocus().active) {
    const bool isHermesCard =
        card.heading.contains(QStringLiteral("Hermes"), Qt::CaseInsensitive) ||
        card.portrait.contains(QStringLiteral("Hermes"), Qt::CaseInsensitive);
    if (isHermesCard)
      session_->showOpeningHermesDialogue();
  }
  syncNativeDialogueOverlay();
  syncRouterSuspension();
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
  if (shouldResume && !isReplayMode() && canAutoResumeBattle()) {
    startRenderLoop();
  }
  if (viewport_ && (!router_ || !router_->isSuspended()))
    viewport_->setFocus();
  refreshHudOnly();
}

void PureNativeBattleWindow::syncAudioListener() {
  if (!audio_ || !session_)
    return;
  const auto &cam = session_->scene().camera();
  const auto dims = session_->committed().world.dimensions;
  mnm::audio::SpatialListener2D listener;
  listener.x = float(cam.column);
  listener.y = float(cam.row);
  listener.orientation = std::uint8_t(cam.view & 3u);
  listener.isometric = true;
  listener.pe32SpatialModel = true;
  listener.mapWidth = float(dims.x);
  listener.mapHeight = float(dims.y);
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

  const std::string speaker = !dlg.action.speakerName.empty()
                                  ? dlg.action.speakerName
                                  : (!dlg.action.speakingCharacter.empty()
                                         ? dlg.action.speakingCharacter
                                         : std::string("Messenger"));
  card.heading = QString::fromStdString(speaker);
  card.portrait = QString::fromStdString(
      !dlg.action.portrait.empty() ? dlg.action.portrait : speaker);
  card.body = QString::fromStdString(dlg.action.speech);

  QSize frameSz = viewport_ ? viewport_->frameSize() : QSize{};
  if (!frameSz.isValid() || frameSz.isEmpty())
    frameSz = QSize(800, 600);

  if (dlg.action.disembodied) {
    // Exact Chaos.exe 0x00566efc..0x00566f0b -> 0x00572f30:
    // Disembodied dialogues use explicit ScrollType (SPEECHBOX_1..9) and fixed BoxPos.
    const int styleId = std::clamp(dlg.action.scrollType.value_or(2), 1, 33);
    card.style = static_cast<std::uint32_t>(styleId);
    card.canvas = QSize(800, 600);
    card.panel = dialogueCard_->speechBoxDefaultPanel(styleId);

    // For SPEECHBOX_4 with a tutorialSpell (e.g. Level 1 EVENT_29 "Select Zombie Spell"),
    // align the baked-in downward parchment arrow (tip at x=175, y=height) cleanly above
    // the highlighted spell button in the bottom HUD bar rather than floating mid-map.
    if (styleId == 4 && dlg.action.tutorialSpell && hud_ && hud_->wizardSpellBar() && viewport_) {
      const QSize boxSz = card.panel.size();
      const QRectF imgRect =
          viewport_->imageRect().isEmpty() ? QRectF(viewport_->rect()) : viewport_->imageRect();
      if (!imgRect.isEmpty() && boxSz.width() > 0 && boxSz.height() > 0) {
        int anchorFrameX = frameSz.width() / 2;
        if (QPushButton *spellBtn =
                hud_->wizardSpellBar()->spellButton(unsigned(*dlg.action.tutorialSpell));
            spellBtn && spellBtn->isVisible()) {
          const QPoint globalTopCenter =
              spellBtn->mapToGlobal(QPoint(spellBtn->width() / 2, 0));
          const QPoint vpPt = viewport_->mapFromGlobal(globalTopCenter);
          const double relX = (double(vpPt.x()) - imgRect.x()) / imgRect.width();
          anchorFrameX = qRound(relX * double(frameSz.width()));
        }
        constexpr int kSpeechBox4ArrowTipX = 175;
        const int maxX = std::max(8, frameSz.width() - boxSz.width() - 8);
        const int dstX = std::clamp(anchorFrameX - kSpeechBox4ArrowTipX, 8, maxX);
        const int dstY = std::max(8, frameSz.height() - boxSz.height() - 4);
        card.canvas = frameSz;
        card.panel = QRect(dstX, dstY, boxSz.width(), boxSz.height());
      }
    }
    return card;
  }

  // Exact Chaos.exe 0x00566efc -> 0x00572f30 -> 0x005736e0:
  // In-world (non-disembodied) dialogues ignore fixed ScrollType and select a dynamic
  // HotSpot speech scroll (SPEECHBOX_10..33) anchored to the projected speaker/location
  // so the bubble sits beside/above the subject with its tail pointing AT the subject
  // instead of covering the speaker or interactive tutorial target.
  std::optional<game::Point> speakerCell;
  const auto &focus = session_->dialogueFocus();
  if (focus.active && focus.eventId == dlg.eventId) {
    speakerCell = focus.speakerCell;
  } else if (const auto *ms = session_->missionSession()) {
    const auto &c = session_->committed();
    const auto dims = c.world.dimensions;
    if (dlg.action.resolvedLocation) {
      const auto arena =
          ms->config().coordTransform.toArena(*dlg.action.resolvedLocation, dims.z);
      speakerCell = game::Point{arena.x, arena.y, arena.z};
    } else if (!dlg.action.speakingCharacter.empty()) {
      if (const auto *act = ms->findActor(dlg.action.speakingCharacter);
          act && act->slot < c.world.creatures.size() && c.world.creatures[act->slot].ai.active) {
        const auto p = c.world.creatures[act->slot].ai.position;
        speakerCell = game::Point{p.x, p.y, p.z};
      }
    }
  }

  std::optional<QPointF> projectedSpeaker;
  if (speakerCell)
    projectedSpeaker = session_->projectCellToScreen(*speakerCell);
  if (projectedSpeaker) {
    const bool isGroundTargetOnly =
        dlg.action.resolvedLocation.has_value() && !focus.isHermes;
    const int headLiftPx = isGroundTargetOnly ? 8 : 24;
    const QPoint anchorPx(qRound(projectedSpeaker->x()),
                          qRound(projectedSpeaker->y()) - headLiftPx);
    const auto placement = dialogueCard_->selectDynamicSpeechBox(
        QRect(0, 0, frameSz.width(), frameSz.height()),
        anchorPx,
        card.heading.size(),
        card.body.size());
    if (placement.anchoredToSpeaker) {
      card.style = static_cast<std::uint32_t>(placement.styleId);
      card.canvas = frameSz;
      card.panel = placement.panel;
      return card;
    }
  }

  // Exact 0x005730eb fallback when no dynamic scroll fits (e.g. body > 220 chars or offscreen):
  // SPEECHBOX_3 (no arrow, centered).
  card.style = 3u;
  card.canvas = QSize(800, 600);
  card.panel = dialogueCard_->speechBoxDefaultPanel(3);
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
    syncRouterSuspension();
    return;
  }
  QRectF imgRect = viewport_->imageRect();
  if (imgRect.isEmpty())
    imgRect = QRectF(viewport_->rect());
  QSize frameSz = viewport_->frameSize();
  if (!frameSz.isValid() || frameSz.isEmpty())
    frameSz = QSize(800, 600);
  dialogueCard_->applyCard(*card, imgRect, frameSz);
  syncRouterSuspension();
}

void PureNativeBattleWindow::requestConfirm(const QString &prompt, const QString &yesLabel,
                                            const QString &noLabel, std::function<void()> onYes) {
  if (!confirmModal_)
    return;
  if (controlsOverlay_ && controlsOverlay_->isVisible())
    controlsOverlay_->hide();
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

void PureNativeBattleWindow::openScrollModal(unsigned scrollId) {
  if (!scrollViewer_)
    return;
  if (controlsOverlay_ && controlsOverlay_->isVisible())
    controlsOverlay_->hide();
  // Exact Chaos.exe 0x004db080 (ScrollViewer::OpenScroll):
  // Resolve scroll text from Text/scrolls.txt (G03..G07), play sound 0x32d (813),
  // lazily allocate 520x364 backdrop surface (G01) + animation (G02), and pause
  // the world (0x46ee20(1)) while modal is displayed.
  const auto resolved = hudAssets_.resolveScroll(scrollId);
  if (!scrollViewer_->modalActive())
    resumeAfterScroll_ = resumeAfterScroll_ || isBattleRunning();
  pause();
  if (router_)
    router_->setSuspended(true);
  if (audio_) {
    audio_->playPe32SoundId(NativeScrollViewerWidget::kOpenSoundId, -350, 50u,
                            mnm::audio::AudioChannel::ui);
  }
  scrollViewer_->openScroll(scrollId,
                            QString::fromStdString(resolved.heading),
                            QString::fromStdString(resolved.body),
                            hudAssets_.scrollBackdrop());
  refreshHudOnly();
}

void PureNativeBattleWindow::closeScrollModal() {
  if (!scrollViewer_ || !scrollViewer_->modalActive())
    return;
  const bool shouldResume = resumeAfterScroll_;
  resumeAfterScroll_ = false;
  scrollViewer_->clearScroll();
  syncRouterSuspension();
  if (shouldResume && canAutoResumeBattle())
    startRenderLoop();
  if (viewport_)
    viewport_->setFocus();
  refreshHudOnly();
}

void PureNativeBattleWindow::syncCollectedScrollEvents() {
  if (!session_)
    return;
  const auto events = encounter::collectedScrollEvents(session_->committed());
  if (events.size() <= lastCollectedScrollCount_)
    return;
  std::optional<unsigned> localScrollId;
  const int localOwner = session_->localOwner();
  for (std::size_t i = lastCollectedScrollCount_; i < events.size(); ++i) {
    if (events[i].owner == localOwner)
      localScrollId = events[i].scrollId;
  }
  lastCollectedScrollCount_ = events.size();
  if (localScrollId && !options_.smokeTest && !options_.benchmarkReport && !isReplayMode()) {
    openScrollModal(*localScrollId);
  }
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

bool PureNativeBattleWindow::stepLockstepTickForTests() {
  if (!session_)
    return false;
  bool stopLoop = false;
  const bool advanced = advanceOneSimulationTick(stopLoop);
  if (advanced)
    display(false);
  return advanced;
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
              if (dims.x <= 0 || dims.y <= 0)
                continue;
              const int cx = ((wp.x + dx) % dims.x + dims.x) % dims.x;
              const int cy = ((wp.y + dy) % dims.y + dims.y) % dims.y;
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
  if (!session_)
    return;
  if (timer_ && timer_->isActive()) {
    session_->rotateCamera(clockwise, false);
    recordMissionTutorialAction("MAP_ROTATED");
    return;
  }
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
    if (replay_.isRecording()) {
      mnm::shell::BattleReplayCommand cmd;
      cmd.kind = mnm::shell::BattleReplayCommandKind::missionInterface;
      cmd.updateSelection = true;
      replay_.recordCommand(session_->tick(), cmd);
    }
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
  std::optional<std::int32_t> selType;
  if (primary.slot < creatures.size()) {
    selType = static_cast<std::int32_t>(creatures[primary.slot].ai.type);
  }
  ms->setSelectedCreatureType(selType);
  std::string matchedName;
  for (const auto &actor : ms->actors()) {
    if (actor.slot == primary.slot && actor.generation == primary.generation) {
      matchedName = actor.name;
      break;
    }
  }
  ms->setSelectedActor(matchedName);
  if (replay_.isRecording()) {
    mnm::shell::BattleReplayCommand cmd;
    cmd.kind = mnm::shell::BattleReplayCommandKind::missionInterface;
    cmd.updateSelection = true;
    cmd.selectedActorName = matchedName;
    cmd.selectedCreatureType = selType;
    replay_.recordCommand(session_->tick(), cmd);
  }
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
  if (!command || !*command)
    return;
  ms->recordTutorialCommand(command);
  // Exact Chaos.exe 0x0056c060 ScriptManager::OnInterfaceCommand(cmd, arg1, arg2):
  // headless mission session evaluates the active TutorialCommand dialogue using
  // the 0x0056c188 per-command argument gate and transiently dispatches idle
  // InterfaceCommand events.
  const std::uint32_t cmdTick = session_->tick();
  if (replay_.isRecording()) {
    mnm::shell::BattleReplayCommand cmd;
    cmd.kind = mnm::shell::BattleReplayCommandKind::missionInterface;
    cmd.tutorialSpellId = spellId;
    cmd.interfaceCommand = command;
    replay_.recordCommand(cmdTick, cmd);
  }
  const auto cmdResult =
      ms->dispatchInterfaceCommand(command, spellId, ms->selectedCreatureType());
  if (cmdResult.dismissedDialogueEventId) {
    const auto mAfter = session_->missionStatus();
    if (mAfter && mAfter->pausedForDialogue && mAfter->pendingDialogue) {
      session_->applyDialogueFocus(*mAfter->pendingDialogue);
    } else {
      session_->clearDialogueFocus(true);
    }
    syncDialogueAnimTimer();
    dialogue_.reset();
    feedback_ = QStringLiteral("Dialogue acknowledged");
    syncDialogueMusicDucking();
    syncRouterSuspension();
    if (resumeAfterDialogue_ && mAfter && !mAfter->pausedForDialogue &&
        mAfter->outcome == encounter::MissionOutcome::inProgress && !testManualClock_) {
      resumeAfterDialogue_ = false;
      if (canAutoResumeBattle())
        startRenderLoop();
    }
    bool stopLoop = false;
    (void)advanceOneSimulationTick(stopLoop);
    display();
    if (viewport_ && (!router_ || !router_->isSuspended()))
      viewport_->setFocus();
  }
}

bool PureNativeBattleWindow::acknowledgeActiveMissionDialogue(bool skipDialogueChain) {
  if (!session_ || !session_->isCampaignMission() || isReplayMode())
    return false;
  const auto m = session_->missionStatus();
  if (!m || !m->pendingDialogue)
    return false;
  const std::uint32_t eventId = m->pendingDialogue->eventId;
  const std::uint32_t cmdTick = session_->tick();
  const auto chain = session_->acknowledgeMissionDialogueAndChain(eventId, skipDialogueChain);
  if (chain.has_value()) {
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
      cmd.skipDialogueChain = skipDialogueChain;
      replay_.recordCommand(cmdTick, cmd);
    }
    dialogue_.reset();
    feedback_ = skipDialogueChain ? QStringLiteral("Dialogue sequence skipped")
                                  : QStringLiteral("Dialogue acknowledged");
    syncDialogueMusicDucking();
    syncRouterSuspension();
    if (resumeAfterDialogue_ && mAfter && !mAfter->pausedForDialogue &&
        mAfter->outcome == encounter::MissionOutcome::inProgress && !testManualClock_) {
      resumeAfterDialogue_ = false;
      if (canAutoResumeBattle())
        startRenderLoop();
    }
    display();
    if (viewport_ && (!router_ || !router_->isSuspended()))
      viewport_->setFocus();
  }
  return chain.has_value();
}
