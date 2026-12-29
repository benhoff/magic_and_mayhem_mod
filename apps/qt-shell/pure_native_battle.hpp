#pragma once

#include "gl_viewport.hpp"
#include "grimoire_widget.hpp"
#include "live_hud_assets.hpp"
#include "mini_menu_widget.hpp"
#include "native_confirm_modal.hpp"
#include "native_dialogue_card.hpp"
#include "native_scroll_viewer.hpp"
#include "preferences_widget.hpp"
#include "pure_native_battle_audio.hpp"
#include "pure_native_battle_entry.hpp"
#include "pure_native_battle_replay.hpp"
#include "pure_native_grimoire_adapter.hpp"
#include "pure_native_music_host.hpp"
#include "pure_native_scenarios.hpp"
#include "../../game/persistence/save_library.hpp"
#include "../../game/simulation/pe32_ai_session_rules.hpp"
#include "../gameplay-hud/control_groups.hpp"
#include "../gameplay-hud/gameplay_hud.hpp"
#include "../gameplay-hud/native_input_router.hpp"
#include "../native-encounter/encounter_combat_api.hpp"
#include "../native-encounter/encounter_profile.hpp"
#include "../scene-session/encounter_hud_adapter.hpp"
#include "../scene-session/encounter_scene.hpp"
#include "../../renderer/scenes/frame_clock.hpp"
#include <QElapsedTimer>
#include <QPoint>
#include <QPointer>
#include <QRect>
#include <QString>
#include <QWidget>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

class QComboBox;
class QFrame;
class QLabel;
class QLineEdit;
class QPushButton;
class QSlider;
class QTimer;
class QVBoxLayout;

namespace mnm::game {
struct Pe32LockstepEvent;
} // namespace mnm::game

struct PureNativeBattleOptions {
  std::filesystem::path assetsRoot;
  mnm::encounter::BattleMode mode = mnm::encounter::BattleMode::roster;
  std::uint32_t seed = 17;
  std::optional<std::filesystem::path> checkpoint;
  std::optional<std::string> realmScenario;
  std::optional<unsigned> multiplayerRegionId;
  std::vector<PureNativeWizardSlot> wizards;
  std::vector<std::string> wizardDisplayNames;
  std::vector<int> wizardPortraitIndices;
  std::vector<int> wizardColourIndices;
  std::vector<unsigned> summonRoster;
  bool commander = false;
  bool enableAudio = true;
  bool silentAudio = false;
  bool fullscreen = false;
  GlViewport::Scaling scaling = GlViewport::Scaling::Sharp;
  std::optional<std::filesystem::path> benchmarkReport;
  unsigned benchmarkTicks = 120;
  bool smokeTest = false;
  bool campaignEmbedded = false;
  PureNativeSpellboxLoadout spellbox;
  std::optional<HudDialogueCardSnapshot> openingDialogue;
  PureNativeMissionSpec mission;
  std::optional<PreferencesWidget::Settings> initialPreferences;
  std::optional<PreferencesWidget::NativeOptions> initialNativeOptions;
  bool creatureTitlesVisible = true;
  std::optional<unsigned> startingManaOverride;
  std::optional<unsigned> poolCapacityOverride;
  std::optional<bool> fullSpellbookOverride;
  std::optional<bool> strategicAiOverride;
  std::optional<bool> powerPointsOnlyOverride;
  std::optional<unsigned> quickBattlePlacesOfPower;
  std::optional<unsigned> quickBattleManaSprites;
  std::optional<unsigned> quickBattleArtefacts;
  std::optional<unsigned> quickBattleHealth;
  std::optional<unsigned> quickBattleControlLimit;
  std::optional<unsigned> quickBattleLives;
  std::optional<unsigned> quickBattleGameTime;
  std::optional<std::array<unsigned, 8>> quickBattleHandicaps;
  bool quickBattleNoInitialGuards = false;
  bool pe32DualOwnerBrain = false;
  int localOwner = 0;
  mnm::net::QtLockstepPeerClient *lockstepClient = nullptr;
  bool awaitingReconnectSnapshot = false;
  bool spectatorMode = false;
  QString exitButtonText;
  std::optional<std::filesystem::path> replayPath;
  std::optional<std::filesystem::path> autoSaveReplayDir;
  std::optional<std::filesystem::path> checkpointDir;
  double targetRenderHz = 0.0; // 0 = auto-detect display refresh (clamped [30, 120] Hz, fallback 60 Hz)
};

std::optional<mnm::encounter::BattleMode> parseNativeBattleMode(const QString &name);
QString nativeBattleModeName(mnm::encounter::BattleMode mode);

// Direct pure-native playable battle window inside mnm-qt-shell:
// EncounterScene -> SceneSession -> zero-readback GPU GlViewport + GameplayHudWidget.
// Runs without Wine, Chaos.exe, or any PE32 bridge DLLs.
class PureNativeBattleWindow final : public QWidget {
  Q_OBJECT

public:
  explicit PureNativeBattleWindow(PureNativeBattleOptions options, QWidget *parent = nullptr);
  ~PureNativeBattleWindow() override;

  bool isSessionReady() const { return bool(session_); }
  bool isSpectatorMode() const { return lockstepSpectatorMode_; }
  bool isGpuDirect() const { return gpuDirect_; }
  const mnm::scene::EncounterScene *session() const { return session_.get(); }
  GlViewport &viewport() { return *viewport_; }
  const GlViewport &viewport() const { return *viewport_; }
  const mnm::hud::GameplayHudWidget &hud() const { return *hud_; }
  const mnm::hud::NativeInputRouter &inputRouter() const { return *router_; }
  const mnm::hud::ControlGroupManager &controlGroups() const { return controlGroups_; }
  const mnm::hud::HudSnapshot &lastHudSnapshot() const { return lastHudSnapshot_; }
  const mnm::scene::EncounterHoverHint &lastHoverHint() const { return lastHoverHint_; }
  PureNativeMissionOutcomeCarryover missionOutcomeCarryover() const;
  std::vector<PureNativeQuickBattleWizardScore> quickBattleWizardScores() const;
  unsigned spawnWorldObject(mnm::command_session::NativeWorldObject object);
  std::uint32_t spawnDoor(mnm::game::DoorInstance spec);
  void grantMissionItem(std::int32_t objectId);
  void centerCameraOnCell(mnm::game::Point cell);
  bool focusPlayerWizard();
  void setFullscreen(bool enabled);
  bool isFullscreenActive() const;
  void setPerformanceHudVisible(bool visible);
  bool isPerformanceHudVisible() const { return performanceHudVisible_; }
  QString performanceHudText() const;
  QString networkHudText() const;
  QString multiplayerChatLogText() const;
  void openMultiplayerChatInput(bool teamOnly = false);
  bool sendMultiplayerChatLine(const QString &rawText, bool teamOnly = false);
  bool sendMultiplayerAlliedPing(mnm::hud::CellCoord cell);
  void setSpectatorChatMutedLocally(bool muted);
  bool isSpectatorChatMutedLocally() const { return mpMuteSpectatorChat_; }
  void appendMultiplayerChatLine(const QString &line);
  std::size_t recordedReplayInputCount() const { return replay_.recordedInputCount(); }
  bool isReplayFinalHashVerified() const { return replay_.finalHashVerified(); }
  bool creatureTitlesVisible() const { return creatureTitlesVisible_; }
  const std::vector<mnm::scene::SceneIdentity> &members() const { return members_; }
  const std::vector<mnm::shell::PureNativeScenario> &scenarios() const { return scenarios_; }
  const std::optional<mnm::shell::PureNativeScenario> &activeScenario() const {
    return activeScenario_;
  }
  const mnm::shell::PureNativeBattleAudio *battleAudio() const { return audio_.get(); }
  const mnm::shell::PureNativeMusicHost *battleMusic() const { return music_.get(); }
  const LiveHudAssets &hudAssets() const { return hudAssets_; }
  NativeDialogueCardWidget *dialogueCardWidget() const { return dialogueCard_; }
  NativeConfirmModal *confirmModalWidget() const { return confirmModal_; }
  NativeScrollViewerWidget *scrollViewerWidget() const { return scrollViewer_; }
  MiniMenuWidget *miniMenuWidget() const { return miniMenu_; }
  PreferencesWidget *preferencesWidget() const { return preferencesOverlay_; }
  const PreferencesWidget::Settings &preferences() const { return preferences_; }
  const PreferencesWidget::NativeOptions &nativeOptions() const { return nativeOptions_; }
  void applyPreferences(const PreferencesWidget::Settings &settings, bool creatureTitles = true);
  void applyNativeOptions(const PreferencesWidget::NativeOptions &options);
  void previewAudioLevel(int channel, int value);
  void previewChannelAudioLevel(int channel, int value);
  void openInBattleMenu();
  void closeInBattleMenu();
  void showDialogueCard(const HudDialogueCardSnapshot &card);
  void clearDialogueCard();
  void openScrollModal(unsigned scrollId);
  void closeScrollModal();
  void requestConfirm(const QString &prompt, const QString &yesLabel, const QString &noLabel,
                      std::function<void()> onYes);
  bool selectScenarioById(const QString &scenarioId);
  std::optional<mnm::scene::SceneIdentity> selection() const {
    return members_.empty() ? std::nullopt : std::optional{members_.front()};
  }

  std::optional<QPoint> toScenePoint(const QPoint &widgetPos) const;
  std::optional<QPoint> toWidgetPoint(const QPointF &scenePos) const;
  QRect toSceneRect(const QRect &widgetRect) const;

  void setCommander(bool enabled);
  void assignControlGroup(int group, bool append = false);
  void recallControlGroup(int group, bool focusCamera = false);
  void cycleIdleCreature();
  bool isRoofRemovalActive() const { return roofRemovalActive_; }
  void toggleRoofRemoval();
  void setControlsOverlayVisible(bool visible);
  bool isControlsOverlayVisible() const;
  void setGrimoireOverlayVisible(bool visible);
  void openGrimoireForSpell(unsigned spellId);
  bool isGrimoireOverlayVisible() const;
  GrimoireWidget *grimoireOverlay() const { return grimoireOverlay_; }
  void toggleQuickAudioMute();
  bool isAudioQuickMuted() const { return audioQuickMuted_; }
  void showViewportToast(const QString &text, int durationMs = 2200);
  PureNativeBattleMatchStats battleMatchStats() const;
  void rotateCamera(bool clockwise);
  void initializeForTests();
  void stepSimulationTicksForTests(int ticks);
  bool stepLockstepTickForTests();
  void triggerSpellForTests(unsigned spell);
  bool acknowledgeActiveMissionDialogue(bool skipDialogueChain = false);
  bool saveMissionCheckpointTo(const std::filesystem::path &path);
  bool loadMissionCheckpointFrom(const std::filesystem::path &path);
  bool quickSaveCheckpoint(QString *error = nullptr);
  bool quickLoadCheckpoint(QString *error = nullptr);
  std::filesystem::path resolvedCheckpointDir() const;
  const std::optional<std::filesystem::path> &lastQuickSavePath() const {
    return lastQuickSavePath_;
  }
  std::vector<mnm::game::SaveEntryMetadata> availableCheckpoints() const;
  void pauseBattle();
  void resumeBattle();
  bool isBattleRunning() const;
  void setInputSuspended(bool suspended);
  void setViewportScaling(GlViewport::Scaling scaling);
  double targetRenderHz() const { return frameClock_.targetRenderHz(); }
  void setTargetRenderHz(double hz);
  double currentInterpolationAlpha() const {
    return session_ ? session_->lastInterpolationAlpha() : frameClock_.lastAlpha();
  }
  std::uint64_t presentedRenderFrames() const { return presentedRenderFrames_; }
  std::uint64_t clockSimSteps() const { return frameClock_.totalSimSteps(); }

  // MNMREP01 Battle Replay recording & viewer API.
  bool isReplayMode() const { return replay_.isPlayback(); }
  const mnm::shell::BattleReplayController &replayController() const { return replay_; }
  mnm::shell::BattleReplayController &replayController() { return replay_; }
  bool saveReplayTo(const std::filesystem::path &path, QString *error = nullptr);
  bool loadReplayFrom(const std::filesystem::path &path, QString *error = nullptr);
  bool seekReplayTo(std::uint32_t targetTick);
  void setReplayPerspective(std::optional<int> owner, bool revealAllFow, bool centerCamera = true);
  void setReplayRevealAllFow(bool revealAll);
  void setReplayFollowCamera(bool follow);
  void cycleReplayPerspective();
  void setObserverScoreboardVisible(bool visible);
  bool isObserverScoreboardVisible() const { return observerScoreboardVisible_; }
  QString observerScoreboardText() const;
  bool replayRevealAllFow() const { return replayRevealAllFow_; }
  bool replayFollowCamera() const { return replayFollowCamera_; }
  std::optional<int> replayObserverOwner() const { return replayObserverOwner_; }
  const std::optional<std::filesystem::path> &lastAutoSavedReplayPath() const {
    return lastAutoSavedReplayPath_;
  }

Q_SIGNALS:
  void battleOutcomeContinued(bool victory, std::uint32_t ticksElapsed);
  void exitBattleRequested();
  void menuRequested();
  void dialogueActiveChanged(bool active);
  void replaySaved(const QString &path);
  void checkpointSaved(const QString &path);
  void fullscreenToggled(bool enabled);
  void performanceHudToggled(bool visible);
  void audioQuickMuteToggled(bool muted);

protected:
  void showEvent(QShowEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  struct BenchmarkSample {
    std::uint32_t tick = 0;
    double simulationMs = 0.0;
    double prepareMs = 0.0;
    double renderMs = 0.0;
    double sceneTotalMs = 0.0;
    double presentMs = 0.0;
    double hudMs = 0.0;
    double totalTickMs = 0.0;
  };

  void setupViewportAndOverlays(QVBoxLayout *layout);
  void setupControlsOverlay();
  void setupReplayBar(QVBoxLayout *layout);
  void setupDialogueAndModals();
  void setupMissionToolbarAndAudio();
  void setupShortcuts();
  void setupInputRouter();
  void setupHudConnections();
  void setupFrameTimers();
  void ensureSessionInitialized(bool allowFallback);
  void startRenderLoop();
  void tickPresentationFrame();
  bool advanceOneSimulationTick(bool &stopLoop);
  void applyLockstepEvent(const mnm::game::Pe32LockstepEvent &ev);
  bool isObserverControlsActive() const { return replay_.isPlayback() || lockstepSpectatorMode_; }
  std::uint32_t lockstepFrame() const { return lockstepFrame_; }
  void applyLockstepFrameEvents(const std::vector<mnm::game::Pe32LockstepEvent> &events);
  void applyLockstepReconnectSnapshot(std::uint32_t snapshotFrame,
                                      const QByteArray &rawSnapshotBytes,
                                      bool paused);
  bool localWizardWonTimeLimit() const;
  QString peerDisplayNameForSlot(std::uint8_t slot) const;
  void refreshNetworkOverlay();
  void layoutNetworkOverlay();
  void layoutMultiplayerChatUi();
  void refreshMultiplayerChatInputStyle();
  void closeMultiplayerChatInput();
  std::optional<std::filesystem::path> writeLockstepDesyncDiagnosticDump(
      std::uint32_t frame, const std::string &diagnostic) const;
  void queueLockstepGroupOrder(const std::vector<mnm::scene::SceneIdentity> &units,
                               mnm::hud::CommanderDirective directive,
                               std::optional<mnm::scene::SceneIdentity> targetActor,
                               std::optional<mnm::game::Point> groundCell,
                               std::optional<std::uint32_t> doorId,
                               std::optional<unsigned> worldObjectId, bool queued);
  void queueLockstepStopOrder(const std::vector<mnm::scene::SceneIdentity> &units);
  void presentFrameOnly();
  void stepSession();
  void syncScenarioControls();
  mnm::encounter::RealmBattleRequest buildStartRealmBattleRequest(std::uint32_t seed) const;
  mnm::encounter::InstalledMissionLoadOptions buildStartMissionLoadOptions(
      std::uint32_t missionSeed) const;
  std::unique_ptr<mnm::scene::EncounterScene> openOrCreateBattleScene(
      const std::optional<std::filesystem::path> &checkpoint,
      std::uint32_t seed, QOpenGLContext *shareContext,
      QString &missionFallbackNote);
  void syncScenarioAndWindowChrome(
      const mnm::scene::BattleStatus &status,
      const std::optional<mnm::scene::EncounterMissionStatus> &missionInfo);
  void bindAudioAndResetSessionUi(
      const std::optional<std::filesystem::path> &checkpoint,
      const mnm::scene::BattleStatus &status,
      const std::optional<mnm::scene::EncounterMissionStatus> &missionInfo,
      const QString &missionFallbackNote);
  void startReplayAndLoopIfReady(
      const mnm::scene::BattleStatus &status,
      const std::optional<mnm::scene::EncounterMissionStatus> &missionInfo);
  void start(std::optional<std::filesystem::path> checkpoint, std::uint32_t seed);
  void pause();
  void togglePlayPause();
  void setSpeed(double multiplier);
  void display(bool refreshAudio = true);
  void syncMissionDoorEvents();
  void syncMissionPortalEvents();
  void syncCollectedScrollEvents();
  void refreshHudOnly(bool applyWidgetsNow = true);
  void applyPendingHudWidgets();
  void syncNativeDialogueOverlay();
  std::optional<HudDialogueCardSnapshot> activeMissionNativeDialogue() const;
  bool hasActiveTutorialPrompt() const;
  void recordPresentedFrame(double frameMs);
  void refreshPerformanceHud();
  void layoutPerformanceHud();
  void refreshObserverScoreboard();
  void layoutObserverScoreboard();
  void layoutControlsOverlay();
  void refreshControlsOverlayMode();
  void refreshPausedOverlay();
  void layoutPausedOverlay();
  void layoutToastOverlay();
  void resetMatchStats();
  void updateMatchStats();
  std::optional<GrimoireWidget::Location> resolveGrimoireLocationForSpell(unsigned spellId) const;
  std::optional<GrimoireWidget::Location> resolveContextGrimoireLocation() const;
  void updateMinimapAlertPings(const mnm::hud::HudSnapshot &snap);
  void resetMinimapAlertTracking();
  void refreshIdleCreaturesOverlay();
  void layoutIdleCreaturesOverlay();
  void showIdleCreatureFeedback(const QString &text);
  void syncAudioListener();
  void syncTerrainAmbient();
  void syncDialogueMusicDucking();
  void syncDialogueAnimTimer();
  void openStandalonePreferences();
  void closeInBattleMenuInternal(bool allowResume);
  bool canAutoResumeBattle() const;
  void syncRouterSuspension();
  void action(const std::function<void()> &run);
  bool friendlySelectable(mnm::scene::SceneIdentity id) const;
  bool friendlyCreature(mnm::scene::SceneIdentity id) const;
  void handleControlGroupAssign(int group, bool append);
  void handleControlGroupRecall(int group, bool focusCamera);
  void handleCycleIdleCreature();
  std::optional<int> resolveActiveControlGroup(const mnm::hud::HudSnapshot &snapshot);
  std::vector<mnm::hud::UnitId> pickBoxFriendly(const QRect &widgetBounds) const;
  void selectGroup(std::optional<QRect> widgetBounds);
  void updateHoveredGroundTarget(std::optional<mnm::game::Point> cell,
                                 bool presentWhenPaused = true);
  void cancel(bool presentWhenPaused = true);
  void handleActorClick(const QPoint &widgetPos, bool shiftToggle);
  void handleActorDoubleClick(const QPoint &widgetPos);
  void handleOrderClick(const QPoint &widgetPos, bool queued);
  bool handleAimClick(unsigned spell, const QPoint &widgetPos);
  void handleDirectiveClick(mnm::hud::CommanderDirective directive, const QPoint &widgetPos);
  void handleMinimapOrder(mnm::hud::CellCoord cell, bool queued);
  void choose(unsigned spell);
  void syncMissionSelectionToTutorial();
  void recordMissionTutorialAction(const char *command,
                                   std::optional<std::int32_t> spellId = std::nullopt);
  void file(bool save);
  void promptSaveReplay();
  void promptLoadReplay();
  void beginReplayRecording();
  void maybeAutoSaveReplay(mnm::scene::BattleResult result);
  std::unique_ptr<mnm::scene::EncounterScene> restoreSceneFromReplayBytes(
      const mnm::game::Bytes &snapshotBytes);
  void refreshReplayBar();
  void populateReplayPerspectiveCombo();
  void applyReplayObserverSettings(bool centerCamera);
  void followObservedWizardIfEnabled(bool immediateRedraw);
  void beginBenchmarkIfConfigured();
  void stepBenchmarkTick();
  void finishBenchmark(bool ok, const QString &errorMessage = {});

  PureNativeBattleOptions options_;
  std::filesystem::path install_;
  mnm::encounter::BattleMode mode_;
  std::vector<mnm::shell::PureNativeScenario> scenarios_;
  std::optional<mnm::shell::PureNativeScenario> activeScenario_;
  std::unique_ptr<mnm::shell::PureNativeBattleAudio> audio_;
  std::unique_ptr<mnm::shell::PureNativeMusicHost> music_;
  mnm::shell::BattleAudioSnapshot lastAudioSnapshot_;
  std::unique_ptr<mnm::scene::EncounterScene> session_;
  std::vector<mnm::scene::SceneIdentity> members_;
  mnm::hud::ControlGroupManager controlGroups_;
  mnm::hud::HudSnapshot lastHudSnapshot_;
  mnm::scene::EncounterHoverHint lastHoverHint_;
  std::size_t lastMissionRewardCount_ = 0;
  std::size_t lastMissionDoorEventCount_ = 0;
  std::size_t lastCollectedScrollCount_ = 0;
  struct TrackedPortalAudioState {
    bool open = true;
    bool playedEnter = false;
    bool playedVanish = false;
  };
  std::vector<TrackedPortalAudioState> trackedPortalAudio_;
  std::optional<int> activeControlGroup_;
  mnm::hud::Formation formation_ = mnm::hud::Formation::line;
  mnm::hud::Stance stance_ = mnm::hud::Stance::aggressive;
  mnm::hud::CommanderDirective directive_ = mnm::hud::CommanderDirective::none;
  std::optional<unsigned> aiming_;
  std::optional<mnm::scene::SceneIdentity> hovered_;
  std::optional<mnm::game::Point> lastHoveredGroundTarget_;
  QPoint hoverPos_;
  QString feedback_;
  std::optional<QString> runtimeError_;
  std::optional<mnm::hud::HudDialogueCard> dialogue_;
  std::optional<HudDialogueCardSnapshot> nativeDialogue_;
  LiveHudAssets hudAssets_;
  NativeDialogueCardWidget *dialogueCard_ = nullptr;
  NativeConfirmModal *confirmModal_ = nullptr;
  NativeScrollViewerWidget *scrollViewer_ = nullptr;
  MiniMenuWidget *miniMenu_ = nullptr;
  PreferencesWidget *preferencesOverlay_ = nullptr;
  GrimoireWidget *grimoireOverlay_ = nullptr;
  mnm::shell::PureNativeGrimoireAdapter grimoireAdapter_;
  bool grimoireAdapterLoaded_ = false;
  bool resumeAfterGrimoire_ = false;
  PreferencesWidget::Settings preferences_;
  PreferencesWidget::NativeOptions nativeOptions_;
  bool creatureTitlesVisible_ = true;
  bool dialogueDucked_ = false;
  std::uint32_t confirmModalSeq_ = 0;
  std::function<void()> pendingConfirmYes_;
  bool resumeAfterDialogue_ = false;
  bool resumeAfterMenu_ = false;
  bool resumeAfterConfirm_ = false;
  bool resumeAfterScroll_ = false;
  bool awaitingDeathFinale_ = false;
  bool testManualClock_ = false;
  bool commanderEnabled_ = false;
  double speedMultiplier_ = 1.0;
  mnm::render::FixedStepRenderClock frameClock_;
  QElapsedTimer frameWallClock_;
  std::uint64_t presentedRenderFrames_ = 0;
  std::uint64_t hudRevision_ = 0;
  std::uint64_t frameSerial_ = 0;
  std::uint64_t frameGeneration_ = 0;
  std::uint64_t frameNonce_ = 1;
  bool gpuDirect_ = false;
  bool pendingHudWidgetApply_ = false;
  bool startingSession_ = false;
  int initAttempts_ = 0;

  GlViewport *viewport_ = nullptr;
  mnm::hud::GameplayHudWidget *hud_ = nullptr;
  mnm::hud::NativeInputRouter *router_ = nullptr;
  QTimer *timer_ = nullptr;
  QTimer *initTimer_ = nullptr;
  QTimer *benchmarkTimer_ = nullptr;
  QTimer *dialogueAnimTimer_ = nullptr;
  QTimer *statusPulseTimer_ = nullptr;
  QTimer *idleFeedbackTimer_ = nullptr;
  QTimer *toastTimer_ = nullptr;
  QTimer *mpChatFadeTimer_ = nullptr;
  QElapsedTimer statusClock_;
  mnm::scene::NativeStatusOverlayState statusOverlayState_;
  QPushButton *idleCreaturesButton_ = nullptr;
  QPushButton *grimoireButton_ = nullptr;
  QLabel *idleCreatureFeedback_ = nullptr;
  QLabel *pausedOverlay_ = nullptr;
  QLabel *networkOverlay_ = nullptr;
  QLabel *mpChatLogOverlay_ = nullptr;
  QLineEdit *mpChatInput_ = nullptr;
  QStringList mpChatLines_;
  bool mpChatTeamMode_ = false;
  bool mpMuteSpectatorChat_ = false;
  QElapsedTimer mpLastPingTimer_;
  QLabel *toastOverlay_ = nullptr;
  bool audioQuickMuted_ = false;
  struct TrackedMatchUnit {
    bool alive = false;
    bool friendly = false;
    std::uint32_t generation = 0u;
  };
  std::vector<TrackedMatchUnit> trackedUnitsForStats_;
  PureNativeBattleMatchStats matchStats_{};
  QLineEdit *seed_ = nullptr;
  QComboBox *modeCombo_ = nullptr;
  QComboBox *scenarioCombo_ = nullptr;
  QPushButton *audioToggle_ = nullptr;
  QPushButton *musicToggle_ = nullptr;
  QPushButton *saveReplayButton_ = nullptr;
  QWidget *replayBar_ = nullptr;
  QPushButton *replayPlayPause_ = nullptr;
  QPushButton *replayStepBackButton_ = nullptr;
  QPushButton *replayStepButton_ = nullptr;
  QPushButton *replayStepForwardButton_ = nullptr;
  QPushButton *replayRestartButton_ = nullptr;
  QSlider *replayScrubber_ = nullptr;
  QLabel *replayTickLabel_ = nullptr;
  QComboBox *replaySpeedCombo_ = nullptr;
  QComboBox *replayPerspectiveCombo_ = nullptr;
  QPushButton *replayFowToggle_ = nullptr;
  QPushButton *replayFollowToggle_ = nullptr;
  QPushButton *replayScoreboardToggle_ = nullptr;
  QFrame *observerScoreboardOverlay_ = nullptr;
  QVBoxLayout *observerScoreboardRowsLayout_ = nullptr;
  std::vector<QPushButton *> observerScoreboardRows_;
  bool observerScoreboardVisible_ = true;
  QString lastObserverScoreboardText_;
  QLabel *replayVerifyLabel_ = nullptr;
  QPushButton *replayLoadButton_ = nullptr;
  bool updatingReplayScrubber_ = false;
  bool updatingReplayObserverUi_ = false;
  std::optional<int> replayObserverOwner_;
  bool replayRevealAllFow_ = false;
  bool replayFollowCamera_ = false;
  mnm::shell::BattleReplayController replay_;
  std::optional<std::filesystem::path> lastAutoSavedReplayPath_;
  std::optional<std::filesystem::path> lastQuickSavePath_;
  bool roofRemovalActive_ = false;
  QLabel *perfOverlay_ = nullptr;
  QFrame *controlsOverlay_ = nullptr;
  QLabel *controlsModeSubtitle_ = nullptr;
  QPushButton *controlsCloseButton_ = nullptr;
  std::optional<unsigned> prevWizardHealthForPing_;
  std::vector<mnm::hud::Faction> prevPopOwnersForPing_;
  std::vector<bool> prevPopContestedForPing_;
  QElapsedTimer wizardPingCooldown_;
  QElapsedTimer popPingCooldown_;
  mnm::game::Pe32BattleTimeLimitState battleTimeLimit_{};
  QLabel *loadingOverlay_ = nullptr;
  std::uint64_t lastPowerSiteAmbientPulses_ = 0u;
  std::uint64_t lastPowerSiteChargeActivations_ = 0u;
  bool performanceHudVisible_ = false;
  std::array<double, 60> perfFrameMs_{};
  std::size_t perfFrameCount_ = 0;
  std::size_t perfFrameCursor_ = 0;
  QElapsedTimer perfDisplayTimer_;

  QPointer<mnm::net::QtLockstepPeerClient> lockstepClient_;
  std::uint32_t lockstepFrame_ = 0u;
  std::optional<std::uint32_t> lockstepLastSentFrame_;
  QElapsedTimer lockstepStallTimer_;
  bool lockstepStalled_ = false;
  bool lockstepDesyncReported_ = false;
  bool lockstepAwaitingSnapshot_ = false;
  bool lockstepSpectatorMode_ = false;
  std::optional<std::uint32_t> lockstepCatchUpTargetFrame_;
  std::optional<std::uint8_t> lockstepPausedBySlot_;

  bool benchmarkStarted_ = false;
  bool benchmarkDone_ = false;
  bool benchmarkControlsOk_ = false;
  QString benchmarkControlError_;
  std::uint64_t benchmarkSwaps_ = 0;
  QElapsedTimer benchmarkWallClock_;
  std::vector<BenchmarkSample> benchmarkSamples_;
};
