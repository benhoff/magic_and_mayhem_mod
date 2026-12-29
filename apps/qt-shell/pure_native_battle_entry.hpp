#pragma once

#include "gl_viewport.hpp"
#include "native_overlay_types.hpp"
#include "preferences_widget.hpp"
#include <QString>
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

class QApplication;
class QObject;
class QWidget;

struct PureNativeMissionSpec {
  bool enabled = false;
  std::string realm;
  std::int32_t regionId = 1;
  std::int32_t difficulty = 1;
  std::set<std::int32_t> completedRegions{};
  std::set<std::string> deadCampaignCharacters{};
  std::set<std::int32_t> initialCampaignFlags{};
};

struct PureNativeSpellboxLoadout {
  bool enabled = false;
  unsigned startingMana = 50;
  unsigned maxHealth = 0; // 0 = use .wzd MaxHealth default
  unsigned controlLimit = 15;
  unsigned defaultCastWindup = 4;
  std::array<unsigned, 3> talismans{1u, 1u, 1u};
  std::vector<unsigned> grantIngredients;
  std::vector<unsigned> extraSpells;
  std::optional<std::array<int, 63>> talismanAssignments;
};

namespace mnm::net {
class QtLockstepPeerClient;
} // namespace mnm::net

struct PureNativeWizardSlot {
  std::string wizardPath;
  unsigned team = 0;
  bool human = false;
  bool useAuthenticSpellbook = false;
  std::optional<std::array<int, 63>> talismanAssignments;
};

struct PureNativeEmbeddedBattleSpec {
  std::filesystem::path assetsRoot;
  std::string realmScenario;
  std::optional<unsigned> multiplayerRegionId;
  std::vector<PureNativeWizardSlot> wizards;
  std::vector<std::string> wizardDisplayNames;
  std::vector<int> wizardPortraitIndices;
  std::vector<int> wizardColourIndices;
  std::vector<unsigned> summonRoster;
  PureNativeSpellboxLoadout spellbox;
  PureNativeMissionSpec mission;
  std::uint32_t seed = 17;
  bool commander = true;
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
  bool enableAudio = true;
  bool silentAudio = false;
  GlViewport::Scaling scaling = GlViewport::Scaling::Sharp;
  std::optional<HudDialogueCardSnapshot> openingDialogue;
  std::optional<PreferencesWidget::Settings> initialPreferences;
  std::optional<PreferencesWidget::NativeOptions> initialNativeOptions;
  bool creatureTitlesVisible = true;
  std::optional<std::filesystem::path> checkpoint;
  std::optional<std::filesystem::path> checkpointDir;
  std::optional<std::filesystem::path> replayPath;
  std::optional<std::filesystem::path> autoSaveReplayDir;
  std::function<void(bool victory, std::uint32_t ticksElapsed)> onOutcomeContinued;
  std::function<void()> onExitRequested;
  std::function<void()> onMenuRequested;
  std::function<void(bool active)> onDialogueActiveChanged;
  std::function<void(const std::filesystem::path &path)> onReplaySaved;
  std::function<void(const std::filesystem::path &path)> onCheckpointSaved;
  std::function<void(bool fullscreen)> onFullscreenToggled;
  std::function<void(bool visible)> onPerformanceHudToggled;
  std::function<void(bool muted)> onAudioMuteToggled;
};

struct PureNativeQuickBattleWizardScore {
  unsigned kills = 0u;
  unsigned deaths = 0u;
  unsigned remainingLives = 0u;
  unsigned handicapPct = 0u;
  std::int32_t score = 0;
  bool alive = false;
};

struct PureNativeBattleMatchStats {
  std::uint32_t elapsedTicks = 0u;
  std::uint32_t spellsCast = 0u;
  std::uint32_t creaturesSummoned = 0u;
  std::uint32_t enemiesDefeated = 0u;
  std::uint32_t friendlyUnitsLost = 0u;
  std::uint32_t livingFriendlyCreatures = 0u;
  std::optional<std::filesystem::path> replayPath;
};

struct PureNativeMissionOutcomeCarryover {
  bool isMission = false;
  bool exitedViaPortal = false;
  std::int64_t scriptedExperience = 0;
  std::int64_t maxScriptedExperience = 0;
  std::vector<std::uint32_t> awardedIngredients;
  std::vector<std::int32_t> gainedItems;
  std::set<std::string> permanentlyDeadCharacters;
  std::set<std::int32_t> activeScriptFlags;
  std::vector<std::uint32_t> observedSpecies;
  std::vector<std::uint32_t> observedSpells;
  std::vector<std::uint32_t> observedArtifacts;
};

struct EmbeddedPureNativeBattleSummary {
  bool ready = false;
  std::string realmLabel;
  std::uint32_t seed = 0;
  unsigned mana = 0;
  unsigned maxMana = 0;
  bool spellbookEnabled = false;
  bool powerBattle = false;
  std::vector<unsigned> summonSpells;
  unsigned wizardCount = 0;
  unsigned survivingFactions = 0;
  std::vector<unsigned> wizardTeams;
  std::vector<std::string> wizardNames;
  bool isMission = false;
  std::int32_t missionDifficulty = 0;
  std::size_t activeWorldObjects = 0;
  std::size_t openPortals = 0;
  std::size_t completedEvents = 0;
  std::size_t totalInventoryItems = 0;
  std::uint64_t scenarioTick = 0;
  std::size_t creaturePoolSize = 0;
  unsigned playerMaxHealth = 0;
  unsigned playerControlLimit = 0;
  std::array<unsigned, 3> playerTalismans{0u, 0u, 0u};
  std::vector<unsigned> playerOwnedIngredients;
  std::set<std::int32_t> completedRegions;
};

struct EmbeddedPureNativeTutorialSnapshot {
  bool isMission = false;
  bool pausedForDialogue = false;
  bool roofRemovalActive = false;
  std::uint32_t pendingDialogueEventId = 0;
  QString pendingDialogueSpeaker;
  QString pendingDialogueText;
  std::vector<std::string> observedInterfaceCommands;
  std::vector<std::string> observedTutorialCommands;
  std::optional<std::int32_t> selectedTutorialSpell;
  std::optional<std::int32_t> selectedCreatureType;
};

struct SavedReplaySummary {
  std::filesystem::path path;
  std::string filename;
  std::string scenarioId;
  std::string mode;
  std::uint32_t seed = 0;
  std::uint8_t playerCount = 1;
  std::uint16_t tickRateHz = 20;
  std::uint32_t finalTick = 0;
  std::size_t inputCount = 0;
  std::size_t checkpointCount = 0;
  std::uint32_t outcome = 0; // 0=inProgress, 1=victory, 2=defeat, 3=draw
  std::string recordedUtc;
  std::uint64_t fileSizeBytes = 0;
  std::string playersSummary;
};

std::vector<SavedReplaySummary> scanSavedBattleReplays(const std::filesystem::path &replaysDir);

QWidget *createEmbeddedPureNativeBattle(PureNativeEmbeddedBattleSpec spec, QWidget *parent = nullptr);
void initializeEmbeddedPureNativeBattleForTests(QWidget *battleWidget);
bool isEmbeddedPureNativeBattleReady(const QWidget *battleWidget);
void applyEmbeddedPureNativeBattlePreferences(QWidget *battleWidget,
                                              const PreferencesWidget::Settings &settings,
                                              bool creatureTitles = true);
void applyEmbeddedPureNativeBattleNativeOptions(QWidget *battleWidget,
                                                const PreferencesWidget::NativeOptions &nativeOpts);
void previewEmbeddedPureNativeBattleAudio(QWidget *battleWidget, int channel, int value);
void previewEmbeddedPureNativeBattleChannelAudio(QWidget *battleWidget, int channel, int value);
EmbeddedPureNativeBattleSummary inspectEmbeddedPureNativeBattleForTests(const QWidget *battleWidget);
EmbeddedPureNativeTutorialSnapshot inspectEmbeddedPureNativeBattleTutorialForTests(
    const QWidget *battleWidget);
void stepEmbeddedPureNativeBattleForTests(QWidget *battleWidget, int ticks);
bool stepEmbeddedPureNativeBattleLockstepTickForTests(QWidget *battleWidget);
bool isEmbeddedPureNativeBattleSpectatorMode(const QWidget *battleWidget);
std::uint32_t embeddedPureNativeBattleTick(const QWidget *battleWidget);
QString embeddedPureNativeBattleNetworkHudText(const QWidget *battleWidget);
QString embeddedPureNativeBattleChatLogText(const QWidget *battleWidget);
void cycleEmbeddedPureNativeBattlePerspectiveForTests(QWidget *battleWidget);
void setEmbeddedPureNativeBattlePerspectiveForTests(QWidget *battleWidget,
                                                    std::optional<int> owner,
                                                    bool revealAllFow);
std::optional<int> embeddedPureNativeBattleObserverOwner(const QWidget *battleWidget);
bool embeddedPureNativeBattleRevealAllFow(const QWidget *battleWidget);
QString embeddedPureNativeBattleObserverScoreboardText(const QWidget *battleWidget);
void setEmbeddedPureNativeBattleObserverScoreboardVisibleForTests(QWidget *battleWidget,
                                                                  bool visible);
std::size_t embeddedPureNativeBattleMinimapPingCount(const QWidget *battleWidget);
bool triggerEmbeddedPureNativeBattleAllyPingForTests(QWidget *battleWidget, int x, int y, int z);
bool sendEmbeddedPureNativeBattleChatForTests(QWidget *battleWidget, const QString &text,
                                              bool teamOnly);
std::size_t embeddedPureNativeBattleRecordedReplayInputCount(const QWidget *battleWidget);
bool isEmbeddedPureNativeBattleReplayFinalHashVerified(const QWidget *battleWidget);
bool acknowledgeEmbeddedPureNativeBattleDialogueForTests(QWidget *battleWidget);
void triggerEmbeddedPureNativeBattleSpellForTests(QWidget *battleWidget, unsigned spellId);
void toggleEmbeddedPureNativeBattleRoofRemovalForTests(QWidget *battleWidget);
void rotateEmbeddedPureNativeBattleCameraForTests(QWidget *battleWidget, bool clockwise);
PureNativeMissionOutcomeCarryover inspectEmbeddedPureNativeBattleCarryover(
    const QWidget *battleWidget);
std::vector<PureNativeQuickBattleWizardScore> inspectEmbeddedPureNativeBattleQuickBattleScores(
    const QWidget *battleWidget);
PureNativeBattleMatchStats inspectEmbeddedPureNativeBattleMatchStats(
    const QWidget *battleWidget);
void setEmbeddedPureNativeBattleScaling(QWidget *battleWidget, GlViewport::Scaling scaling);
GlViewport::Scaling embeddedPureNativeBattleScaling(const QWidget *battleWidget);
void pauseEmbeddedPureNativeBattle(QWidget *battleWidget);
void resumeEmbeddedPureNativeBattle(QWidget *battleWidget);
bool isEmbeddedPureNativeBattleRunning(const QWidget *battleWidget);
void setEmbeddedPureNativeBattleInputSuspended(QWidget *battleWidget, bool suspended);
bool saveEmbeddedPureNativeBattleReplay(QWidget *battleWidget, const std::filesystem::path &path);
bool isEmbeddedPureNativeBattleReplayMode(const QWidget *battleWidget);
bool seekEmbeddedPureNativeBattleReplay(QWidget *battleWidget, std::uint32_t targetTick);
bool quickSaveEmbeddedPureNativeBattle(QWidget *battleWidget, QString *error = nullptr);
bool quickLoadEmbeddedPureNativeBattle(QWidget *battleWidget, QString *error = nullptr);
std::optional<std::filesystem::path> lastEmbeddedPureNativeBattleQuickSave(
    const QWidget *battleWidget);

int runPureNativeBattle(QApplication &app, const QString &modeName, const QString &assetsRoot,
                        std::uint32_t seed, const QString &checkpoint, bool commander,
                        bool fullscreen, GlViewport::Scaling scaling,
                        const QString &benchmarkReport, unsigned benchmarkTicks, bool smokeTest,
                        const QString &realmScenario = {}, const QString &speciesCsv = {},
                        bool enableAudio = true);

int runPureNativeReplay(QApplication &app, const QString &replayFile, const QString &assetsRoot,
                        bool fullscreen, GlViewport::Scaling scaling, bool smokeTest,
                        bool enableAudio = true);

// Opaque UI SFX adapter backed by PureNativeBattleAudio inside mnm-pure-native-battle,
// keeping mnm-pure-native-campaign decoupled from battle/scene-session private headers.
class PureNativeUiAudio {
public:
  explicit PureNativeUiAudio(QObject *parent = nullptr);
  ~PureNativeUiAudio();
  PureNativeUiAudio(const PureNativeUiAudio &) = delete;
  PureNativeUiAudio &operator=(const PureNativeUiAudio &) = delete;

  bool start(const std::filesystem::path &assetsRoot, bool preferSilent = false);
  void stop();
  void setMasterVolume(std::int32_t attenuation);
  void setUiChannelVolume(std::int32_t attenuation);
  bool playClick();
  bool playRegionSelect();
  bool playInterfaceEnter();
  bool playPageTurn();
  bool playBlocked();
  bool playSpellBoxCue(unsigned spellId, std::int32_t spellBoxSound = -1);
  bool running() const;
  std::uint64_t playedCount() const;
  std::vector<std::int32_t> recentPlayedSoundIds() const;
  void clearPlayedHistory();
  void advanceClockForTests(std::uint64_t deltaMs);

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
