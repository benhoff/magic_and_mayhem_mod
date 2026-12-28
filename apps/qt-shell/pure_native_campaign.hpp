#pragma once

#include "../../assets/ui_config_catalog.hpp"
#include "battle_result_widget.hpp"
#include "character_screen_widget.hpp"
#include "grimoire_widget.hpp"
#include "load_game_widget.hpp"
#include "main_menu_widget.hpp"
#include "map_selection_widget.hpp"
#include "mini_menu_widget.hpp"
#include "multiplayer_game_selection_widget.hpp"
#include "multiplayer_lobby_widget.hpp"
#include "multiplayer_setup_widget.hpp"
#include "native_confirm_modal.hpp"
#include "native_dialogue_card.hpp"
#include "preferences_widget.hpp"
#include "quick_battle_menu_widget.hpp"
#include "pure_native_battle_entry.hpp"
#include "pure_native_campaign_state.hpp"
#include "pure_native_fmv_widget.hpp"
#include "pure_native_grimoire_adapter.hpp"
#include "pure_native_music_host.hpp"
#include "pure_native_quick_battle.hpp"
#include "quick_battle_result_widget.hpp"
#include "realm_viewer_assets.hpp"
#include "realm_viewer_widget.hpp"
#include "region_entry_widget.hpp"
#include "save_game_widget.hpp"
#include "single_player_battle_widget.hpp"
#include "spell_research_widget.hpp"
#include "spellbox_widget.hpp"
#include <QMainWindow>
#include <QPointer>
#include <QStackedWidget>
#include <QString>
#include <QVector>
#include <filesystem>
#include <functional>
#include <optional>
#include <vector>

namespace mnm::net {
struct LanDiscoveredGame;
class QtLanDiscoveryBroadcaster;
class QtLanDiscoveryBrowser;
class QtLockstepHostServer;
class QtLockstepPeerClient;
class QtNatPortMapper;
class QtRelayGuestBridge;
class QtRelayHostBridge;
} // namespace mnm::net

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;

struct PureNativeCampaignOptions {
  std::filesystem::path assetsRoot;
  std::filesystem::path saveDir;
  bool enableAudio = true;
  bool silentAudio = false;
  bool fullscreen = false;
  bool fullscreenExplicit = false;
  GlViewport::Scaling scaling = GlViewport::Scaling::Sharp;
  bool scalingExplicit = false;
  bool smokeTest = false;
  bool enableCutscenes = false;
  bool startTutorial = false;
};

// Pure-native campaign shell orchestrating existing installed-artwork Qt screens
// (MainMenu -> RealmViewer -> RegionEntry -> PureNativeBattleWindow -> BattleResult,
// and MainMenu -> QuickBattleSetup / MapSelection -> PureNativeBattleWindow -> QuickBattleResult)
// with Character/Spellbox/Grimoire progression and atomic JSON save/load.
// Runs without Wine, Chaos.exe, or intro videos.
class PureNativeCampaignWindow final : public QMainWindow {
  Q_OBJECT

public:
  enum class Screen {
    MainMenu,
    RealmViewer,
    RegionEntry,
    Battle,
    BattleResult,
    Character,
    Spellbox,
    Grimoire,
    SpellResearch,
    SaveGame,
    LoadGame,
    Preferences,
    MiniMenu,
    QuickBattleMenu,
    QuickBattleSetup,
    QuickBattleMapSelection,
    QuickBattleSpellbox,
    QuickBattleResult,
    MultiplayerSetup,
    MultiplayerLobby,
    Cutscene,
    Replays,
    SaveLibrary,
  };
  Q_ENUM(Screen)

  explicit PureNativeCampaignWindow(PureNativeCampaignOptions options, QWidget *parent = nullptr);
  ~PureNativeCampaignWindow() override;

  bool loadAssets(QString *error = nullptr);

  Screen currentScreen() const { return screen_; }
  const mnm::shell::PureNativeCampaignState &state() const { return state_; }
  const std::array<std::vector<mnm::shell::CampaignRegionRecord>, 3> &regions() const {
    return regions_;
  }
  const mnm::shell::PureNativeQuickBattleConfig &quickBattleConfig() const {
    return quickBattleConfig_;
  }
  const std::vector<mnm::shell::QuickBattleMapEntry> &quickBattleMaps() const {
    return quickBattleMaps_;
  }
  QWidget *battleWindow() const { return battle_; }
  const mnm::shell::PureNativeMusicHost *campaignMusic() const { return music_.get(); }
  MainMenuWidget *mainMenuWidget() const { return mainMenu_; }
  RealmViewerWidget *realmViewerWidget() const { return realmViewer_; }
  RegionEntryWidget *regionEntryWidget() const { return regionEntry_; }
  CharacterScreenWidget *characterScreenWidget() const { return characterScreen_; }
  SpellboxWidget *spellboxWidget() const { return spellbox_; }
  GrimoireWidget *grimoireWidget() const { return grimoire_; }
  SpellResearchWidget *spellResearchWidget() const { return spellResearch_; }
  mnm::shell::PureNativeFmvWidget *fmvWidget() const { return fmvWidget_; }
  const mnm::shell::PureNativeGrimoireAdapter &grimoireAdapter() const {
    return grimoireAdapter_;
  }
  const mnm::assets::UiConfigBundle *uiConfig() const {
    return uiConfig_ ? &*uiConfig_ : nullptr;
  }
  BattleResultWidget *battleResultWidget() const { return battleResult_; }
  SaveGameWidget *saveGameWidget() const { return saveGame_; }
  LoadGameWidget *loadGameWidget() const { return loadGame_; }
  PreferencesWidget *preferencesWidget() const { return preferencesWidget_; }
  MiniMenuWidget *miniMenuWidget() const { return miniMenu_; }
  NativeConfirmModal *confirmModalWidget() const { return confirmModal_; }
  NativeDialogueCardWidget *realmTutorialCardWidget() const { return realmTutorialCard_; }
  PureNativeUiAudio *campaignUiAudio() const { return uiAudio_.get(); }
  bool startRealmMapTutorial();
  bool isRealmMapTutorialActive() const {
    return realmTutorialCard_ != nullptr && realmTutorialCard_->activeEventId() != 0u;
  }
  const PreferencesWidget::Settings &preferences() const { return preferences_; }
  const PreferencesWidget::NativeOptions &nativeOptions() const { return nativeOptions_; }
  const PureNativeCampaignOptions &options() const { return options_; }
  bool creatureTitlesVisible() const { return creatureTitlesVisible_; }
  SinglePlayerBattleWidget *quickBattleSetupWidget() const { return quickBattleSetup_; }
  MapSelectionWidget *quickBattleMapSelectionWidget() const { return quickBattleMapSelection_; }
  QuickBattleResultWidget *quickBattleResultWidget() const { return quickBattleResult_; }
  MultiplayerSetupWidget *multiplayerCreateSetupWidget() const { return mpCreateSetup_; }
  MultiplayerSetupWidget *multiplayerJoinSetupWidget() const { return mpJoinSetup_; }
  MultiplayerLobbyWidget *multiplayerHostLobbyWidget() const { return mpHostLobby_; }
  MultiplayerLobbyWidget *multiplayerJoinLobbyWidget() const { return mpJoinLobby_; }
  MultiplayerGameSelectionWidget *multiplayerGameBrowserWidget() const { return mpGameBrowser_; }
  std::uint16_t multiplayerHostPort() const;
  const QString &multiplayerRelayRoomCode() const { return mpRelayRoomCode_; }
  bool isMultiplayerSpectator() const { return mpSpectatorMode_; }
  void setMultiplayerLanDiscoveryPortForTests(std::uint16_t port) { mpLanDiscoveryPort_ = port; }

  // Semantic transition entry points (also drive deterministic integration tests).
  void showMainMenu();
  bool startNewCampaign(QString *error = nullptr);
  bool launchTutorial(QString *error = nullptr);
  bool tutorialActive() const { return tutorialActive_; }
  bool openRealmViewer(QString *error = nullptr);
  bool openRegionEntry(const QString &regionId, QString *error = nullptr);
  bool launchRegionBattle(const QString &regionId, int difficulty, QString *error = nullptr);
  bool openQuickBattleMenu(QString *error = nullptr);
  bool openMultiplayerCreate(QString *error = nullptr);
  bool openMultiplayerJoin(QString *error = nullptr);
  bool openMultiplayerLanBrowser(QString *error = nullptr);
  bool openMultiplayerSpellbox(QString *error = nullptr);
  void returnToMultiplayerLobby();
  bool openQuickBattleSetup(QString *error = nullptr);
  bool openQuickBattleMapSelection(QString *error = nullptr);
  bool openQuickBattleSpellbox(QString *error = nullptr);
  bool launchQuickBattle(QString *error = nullptr);
  bool launchQuickBattle(const mnm::shell::PureNativeQuickBattleConfig &config,
                         QString *error = nullptr);
  bool openCharacterScreen(QString *error = nullptr);
  bool openSpellbox(QString *error = nullptr);
  bool openGrimoire(QString *error = nullptr);
  bool openSpellResearch(QString *error = nullptr);
  void setSpellDiscoveryMode(mnm::game::SpellDiscoveryMode mode);
  mnm::game::SpellDiscoveryMode spellDiscoveryMode() const { return state_.spellDiscoveryMode; }
  const mnm::game::Pe32ManaSystemRules &pe32ManaRules() const { return pe32ManaRules_; }
  bool openSaveGame(QString *error = nullptr);
  bool openLoadGame(QString *error = nullptr);
  bool openPreferences(QString *error = nullptr);
  bool openMiniMenu(QString *error = nullptr);
  bool openReplayBrowser(QString *error = nullptr);
  bool openSaveLibrary(QString *error = nullptr);
  bool watchReplay(const std::filesystem::path &path, QString *error = nullptr);
  bool resumeCheckpoint(const std::filesystem::path &path, QString *error = nullptr);
  bool renameSaveLibraryItem(std::size_t itemIndex, const QString &newName,
                             QString *error = nullptr);
  bool exportSaveLibraryItem(std::size_t itemIndex, const std::filesystem::path &destPath,
                             bool overwrite = true, QString *error = nullptr);
  bool deleteSaveLibraryItem(std::size_t itemIndex, QString *error = nullptr);
  std::filesystem::path autosavesDir() const { return options_.saveDir / "autosaves"; }
  std::filesystem::path checkpointsDir() const { return options_.saveDir / "checkpoints"; }
  std::filesystem::path replaysDir() const { return options_.saveDir / "replays"; }
  const std::vector<SavedReplaySummary> &savedReplays() const { return savedReplays_; }
  const mnm::shell::UnifiedSaveLibraryReport &saveLibraryReport() const {
    return saveLibraryReport_;
  }
  const std::optional<std::filesystem::path> &lastSavedReplayPath() const {
    return lastSavedReplayPath_;
  }
  const std::optional<std::filesystem::path> &lastSavedCheckpointPath() const {
    return lastSavedCheckpointPath_;
  }
  QListWidget *replayBrowserListWidget() const { return replayBrowserList_; }
  QString replayBrowserDetailText() const;
  QListWidget *saveLibraryListWidget() const { return saveLibraryList_; }
  bool playCutsceneSequence(const QStringList &relativePaths,
                            const QString &title,
                            std::function<void()> onFinished);
  bool playIntroCutscene(std::function<void()> onFinished = {});
  bool playRealmCutscene(int realmIndex, std::function<void()> onFinished = {});
  void skipActiveCutscene();
  bool retryLastBattle(QString *error = nullptr);
  void resumeActiveBattle();
  void toggleFullscreen();
  void setCampaignMusicMuted(bool muted);
  bool importOriginalSave(const std::filesystem::path &savPath,
                          bool allowStripActiveBattle = false,
                          QString *error = nullptr);
  bool importOriginalSaveAndResumeBattle(const std::filesystem::path &savPath,
                                         QString *error = nullptr);
  void finishActiveBattle(
      bool victory, std::uint32_t ticksElapsed,
      std::optional<mnm::shell::CampaignMissionLoot> missionLootOverride = std::nullopt);

protected:
  void resizeEvent(QResizeEvent *event) override;
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  enum class UiSfx { Click, RegionSelect, InterfaceEnter, PageTurn, Blocked };
  void playUiSfx(UiSfx cue);
  void showRealmTutorialCardAt(int index);
  void dismissRealmTutorial(bool markSeen);
  const mnm::shell::CampaignRegionRecord *findRegion(const QString &regionId) const;
  RealmViewerWidget::Campaign buildRealmViewerModel() const;
  CharacterScreenWidget::Character buildCharacterModel() const;
  SpellboxWidget::Inventory buildSpellboxModel() const;
  SpellboxWidget::Inventory buildQuickBattleSpellboxModel() const;
  void ensureSpellboxWidget();
  void handleSpellboxPreviewOrAssign(const SpellboxWidget::Preview &preview);
  void refreshRealmViewerModel();
  void updateRealmViewerTitleAndStatus();
  void syncQuickBattleControlsFromConfig();
  void populateQuickBattleMapList(mnm::shell::QuickBattleRealmFilter filter,
                                  QString *error = nullptr);
  void updateQuickBattleStatusMessage();
  void showQuickBattleResult(bool victory, std::uint32_t ticksElapsed);
  void ensureMultiplayerLobbyBar();
  void syncMultiplayerAiSlots();
  void refreshMultiplayerLobbyBadges();
  void scheduleMultiplayerLobbySync();
  void refreshMultiplayerLanBeacon();
  void teardownMultiplayerSession();
  void broadcastMultiplayerLobbyState(const QString &kind);
  void sendMultiplayerRejoinStateToPeer(std::uint8_t peerSlot);
  void sendMultiplayerSpectateStateToSpectator(std::uint8_t spectatorId);
  void broadcastMultiplayerLoadout(int slot);
  void applyMultiplayerLobbyControl(const QString &jsonText);
  void startMultiplayerJoinConnection(const QString &guestName, bool spectate);
  void launchMultiplayerBattleFromLobby(bool awaitingReconnectSnapshot = false,
                                        bool spectatorMode = false);
  void teardownActiveBattle();
  void refreshReplayBrowserList();
  void applyReplayBrowserFilter();
  void refreshSaveLibraryList();
  void applySaveLibraryFilter();
  void updateSaveLibrarySelectionUi();
  void openSelectedSaveLibraryItem();
  void stopActiveCutscene();
  void returnFromAuxiliary();
  void setActiveScreen(Screen screen, QWidget *widget, const QString &title);
  void updateStatusChrome();
  void requestConfirm(const QString &prompt, const QString &yesLabel, const QString &noLabel,
                      std::function<void()> onYes, std::function<void()> onNo = {});
  void confirmLeaveActiveBattle(const QString &prompt, std::function<void()> onYes);
  void performSaveCampaign(const QString &targetName);
  void browseAndImportOriginalSave();
  void loadSavedPreferences();
  void savePreferences() const;
  void applyCurrentPreferences();

  PureNativeCampaignOptions options_;
  QString assetsRootQt_;
  std::array<std::vector<mnm::shell::CampaignRegionRecord>, 3> regions_;
  mnm::game::Pe32ManaSystemRules pe32ManaRules_ = mnm::game::canonicalPe32ManaSystemRules();
  mnm::shell::PureNativeCampaignState state_;
  std::vector<mnm::shell::QuickBattleMapEntry> quickBattleMaps_;
  QVector<QString> quickBattleWizardNames_;
  mnm::shell::PureNativeQuickBattleConfig quickBattleConfig_;
  QString lastRealmQuickBattleMapId_;
  std::optional<mnm::shell::CampaignRegionRecord> activeBattleRegion_;
  int activeBattleDifficulty_ = 0;
  bool quickBattleActive_ = false;
  bool multiplayerActive_ = false;
  bool mpIsHost_ = false;
  bool mpSpectatorMode_ = false;
  bool mpSelectingMap_ = false;
  bool mpGuestReady_ = false;
  std::uint16_t mpLanDiscoveryPort_ = 27961u;
  int mpLocalSlot_ = 0;
  std::array<bool, 8> mpHumanSlots_{false, false, false, false, false, false, false, false};
  std::set<std::uint8_t> mpReadyPeers_;
  int mpAiFillerCount_ = 0;
  mnm::shell::QuickBattleTeamMode mpTeamMode_ = mnm::shell::QuickBattleTeamMode::FreeForAll;
  std::array<int, 8> mpSlotTeams_{0, 1, 0, 1, 0, 1, 0, 1};
  std::array<std::optional<std::array<int, 63>>, 8> mpWizardLoadouts_{};
  std::uint32_t mpBattleSeed_ = 2026u;
  std::int32_t mpDelayFrames_ = 3;
  QString mpHandshakeMismatchReason_;
  bool spellboxQuickBattleMode_ = false;
  bool spellboxMultiplayerMode_ = false;
  int mpSpellboxRemainingSec_ = 0;
  bool tutorialActive_ = false;
  bool battleWasRunningBeforeMenu_ = false;
  Screen screen_ = Screen::MainMenu;
  Screen auxiliaryReturnScreen_ = Screen::RealmViewer;
  std::filesystem::path pendingImportSavPath_;

  QStackedWidget *stack_ = nullptr;
  MainMenuWidget *mainMenu_ = nullptr;
  RealmViewerWidget *realmViewer_ = nullptr;
  RegionEntryWidget *regionEntry_ = nullptr;
  BattleResultWidget *battleResult_ = nullptr;
  CharacterScreenWidget *characterScreen_ = nullptr;
  SpellboxWidget *spellbox_ = nullptr;
  GrimoireWidget *grimoire_ = nullptr;
  SpellResearchWidget *spellResearch_ = nullptr;
  mnm::shell::PureNativeFmvWidget *fmvWidget_ = nullptr;
  SaveGameWidget *saveGame_ = nullptr;
  LoadGameWidget *loadGame_ = nullptr;
  PreferencesWidget *preferencesWidget_ = nullptr;
  MiniMenuWidget *miniMenu_ = nullptr;
  QuickBattleMenuWidget *quickBattleMenu_ = nullptr;
  QWidget *mpCreateContainer_ = nullptr;
  MultiplayerSetupWidget *mpCreateSetup_ = nullptr;
  QComboBox *mpCreateBindCombo_ = nullptr;
  QSpinBox *mpCreatePortSpin_ = nullptr;
  QCheckBox *mpCreateUpnpCheck_ = nullptr;
  QLineEdit *mpCreateRelayEdit_ = nullptr;
  QLineEdit *mpCreatePasswordEdit_ = nullptr;
  QWidget *mpJoinContainer_ = nullptr;
  MultiplayerSetupWidget *mpJoinSetup_ = nullptr;
  QLineEdit *mpJoinHostEdit_ = nullptr;
  QSpinBox *mpJoinPortSpin_ = nullptr;
  QLineEdit *mpJoinRoomCodeEdit_ = nullptr;
  QLineEdit *mpJoinPasswordEdit_ = nullptr;
  QPushButton *mpJoinSpectateButton_ = nullptr;
  MultiplayerLobbyWidget *mpHostLobby_ = nullptr;
  MultiplayerLobbyWidget *mpJoinLobby_ = nullptr;
  MultiplayerGameSelectionWidget *mpGameBrowser_ = nullptr;
  QVector<mnm::net::LanDiscoveredGame> mpDiscoveredGames_;
  std::unique_ptr<mnm::net::QtLanDiscoveryBroadcaster> mpLanBroadcaster_;
  std::unique_ptr<mnm::net::QtLanDiscoveryBrowser> mpLanBrowser_;
  std::unique_ptr<mnm::net::QtNatPortMapper> mpNatMapper_;
  std::unique_ptr<mnm::net::QtRelayHostBridge> mpRelayHostBridge_;
  std::unique_ptr<mnm::net::QtRelayGuestBridge> mpRelayGuestBridge_;
  QString mpRelayRoomCode_;
  QWidget *mpLobbyBar_ = nullptr;
  QLabel *mpLobbyAiLabel_ = nullptr;
  QSpinBox *mpLobbyAiSpin_ = nullptr;
  QLabel *mpLobbyTeamLabel_ = nullptr;
  QComboBox *mpLobbyTeamCombo_ = nullptr;
  QCheckBox *mpLobbyMuteSpecCheck_ = nullptr;
  QPushButton *mpLobbySpellboxButton_ = nullptr;
  QTimer *mpSpellboxCountdownTimer_ = nullptr;
  QTimer *mpSyncDebounceTimer_ = nullptr;
  QTimer *mpGuestPrefDebounceTimer_ = nullptr;
  std::unique_ptr<mnm::net::QtLockstepHostServer> mpHostServer_;
  std::unique_ptr<mnm::net::QtLockstepPeerClient> mpPeerClient_;
  MultiplayerLobbyWidget::Lobby mpStartLobby_;
  QWidget *quickBattleSetupContainer_ = nullptr;
  SinglePlayerBattleWidget *quickBattleSetup_ = nullptr;
  QComboBox *quickBattleRealmCombo_ = nullptr;
  QComboBox *quickBattleRosterCombo_ = nullptr;
  QLineEdit *quickBattleCustomSpeciesEdit_ = nullptr;
  QComboBox *quickBattleDifficultyCombo_ = nullptr;
  QComboBox *quickBattleModeCombo_ = nullptr;
  QSpinBox *quickBattleWizardsSpin_ = nullptr;
  QComboBox *quickBattleTeamModeCombo_ = nullptr;
  QSpinBox *quickBattleManaSpin_ = nullptr;
  QSpinBox *quickBattleSeedSpin_ = nullptr;
  QCheckBox *quickBattleCommanderCheck_ = nullptr;
  QPushButton *quickBattleSpellboxButton_ = nullptr;
  QWidget *quickBattleMapContainer_ = nullptr;
  QComboBox *quickBattleMapRealmCombo_ = nullptr;
  MapSelectionWidget *quickBattleMapSelection_ = nullptr;
  QuickBattleResultWidget *quickBattleResult_ = nullptr;
  QPointer<QWidget> battle_;
  std::unique_ptr<mnm::shell::PureNativeMusicHost> music_;
  std::unique_ptr<PureNativeUiAudio> uiAudio_;
  QVector<mnm::ui::RealmTutorialDialog> realmTutorialDialogs_;
  NativeDialogueCardWidget *realmTutorialCard_ = nullptr;
  int realmTutorialIndex_ = -1;
  mnm::shell::PureNativeGrimoireAdapter grimoireAdapter_;
  std::optional<mnm::assets::UiConfigBundle> uiConfig_;
  std::function<void()> pendingCutsceneFinished_;
  bool musicWasMutedBeforeCutscene_ = false;
  std::optional<int> pendingRealmCutscene_;
  std::optional<QString> lastBattleRegionId_;
  int lastBattleDifficulty_ = 0;
  QPushButton *quickSaveButton_ = nullptr;
  QPushButton *tutorialButton_ = nullptr;
  QPushButton *saveLibraryButton_ = nullptr;
  QPushButton *replaysButton_ = nullptr;
  QPushButton *musicToggleButton_ = nullptr;
  QWidget *replayBrowserPage_ = nullptr;
  QLineEdit *replayBrowserFilterEdit_ = nullptr;
  QComboBox *replayBrowserTypeCombo_ = nullptr;
  QComboBox *replayBrowserOutcomeCombo_ = nullptr;
  QListWidget *replayBrowserList_ = nullptr;
  QLabel *replayBrowserStatus_ = nullptr;
  QLabel *replayBrowserDetail_ = nullptr;
  QPushButton *replayBrowserWatchButton_ = nullptr;
  QPushButton *replayBrowserDeleteButton_ = nullptr;
  QWidget *saveLibraryPage_ = nullptr;
  QLineEdit *saveLibrarySearchEdit_ = nullptr;
  QComboBox *saveLibraryFilterCombo_ = nullptr;
  QListWidget *saveLibraryList_ = nullptr;
  QLabel *saveLibraryStatus_ = nullptr;
  QLabel *saveLibraryDetail_ = nullptr;
  QLineEdit *saveLibraryRenameEdit_ = nullptr;
  QPushButton *saveLibraryOpenButton_ = nullptr;
  QPushButton *saveLibraryImportSavButton_ = nullptr;
  QPushButton *saveLibraryRenameButton_ = nullptr;
  QPushButton *saveLibraryExportButton_ = nullptr;
  QPushButton *saveLibraryDeleteButton_ = nullptr;
  mnm::shell::UnifiedSaveLibraryReport saveLibraryReport_;
  std::vector<std::size_t> saveLibraryVisibleIndices_;
  std::vector<SavedReplaySummary> savedReplays_;
  std::optional<std::filesystem::path> lastSavedReplayPath_;
  std::optional<std::filesystem::path> lastResultReplayPath_;
  std::optional<std::filesystem::path> lastSavedCheckpointPath_;
  bool replayViewerActive_ = false;
  NativeConfirmModal *confirmModal_ = nullptr;
  std::uint32_t confirmModalSeq_ = 0;
  std::function<void()> pendingConfirmYes_;
  std::function<void()> pendingConfirmNo_;
  PreferencesWidget::Settings preferences_;
  PreferencesWidget::NativeOptions nativeOptions_;
  bool creatureTitlesVisible_ = true;
};
