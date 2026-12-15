#pragma once

#include "gl_viewport.hpp"
#include "native_overlay_types.hpp"
#include "preferences_widget.hpp"
#include <QString>
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

class QApplication;
class QWidget;

struct PureNativeMissionSpec {
  bool enabled = false;
  std::string realm;
  std::int32_t regionId = 1;
  std::int32_t difficulty = 1;
};

struct PureNativeSpellboxLoadout {
  bool enabled = false;
  unsigned startingMana = 150;
  unsigned controlLimit = 10;
  unsigned defaultCastWindup = 4;
  std::array<unsigned, 3> talismans{1u, 1u, 1u};
  std::vector<unsigned> grantIngredients;
  std::vector<unsigned> extraSpells;
  std::optional<std::array<int, 63>> talismanAssignments;
};

struct PureNativeWizardSlot {
  std::string wizardPath;
  unsigned team = 0;
  bool human = false;
  bool useAuthenticSpellbook = false;
};

struct PureNativeEmbeddedBattleSpec {
  std::filesystem::path assetsRoot;
  std::string realmScenario;
  std::optional<unsigned> multiplayerRegionId;
  std::vector<PureNativeWizardSlot> wizards;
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
  QString exitButtonText;
  bool enableAudio = true;
  bool silentAudio = false;
  GlViewport::Scaling scaling = GlViewport::Scaling::Sharp;
  std::optional<HudDialogueCardSnapshot> openingDialogue;
  std::optional<PreferencesWidget::Settings> initialPreferences;
  bool creatureTitlesVisible = true;
  std::function<void(bool victory, std::uint32_t ticksElapsed)> onOutcomeContinued;
  std::function<void()> onExitRequested;
  std::function<void()> onMenuRequested;
  std::function<void(bool active)> onDialogueActiveChanged;
};

struct EmbeddedPureNativeBattleSummary {
  bool ready = false;
  std::string realmLabel;
  std::uint32_t seed = 0;
  unsigned mana = 0;
  bool spellbookEnabled = false;
  bool powerBattle = false;
  std::vector<unsigned> summonSpells;
  unsigned wizardCount = 0;
  unsigned survivingFactions = 0;
  std::vector<unsigned> wizardTeams;
};

QWidget *createEmbeddedPureNativeBattle(PureNativeEmbeddedBattleSpec spec, QWidget *parent = nullptr);
void initializeEmbeddedPureNativeBattleForTests(QWidget *battleWidget);
bool isEmbeddedPureNativeBattleReady(const QWidget *battleWidget);
void applyEmbeddedPureNativeBattlePreferences(QWidget *battleWidget,
                                              const PreferencesWidget::Settings &settings,
                                              bool creatureTitles = true);
void previewEmbeddedPureNativeBattleAudio(QWidget *battleWidget, int channel, int value);
EmbeddedPureNativeBattleSummary inspectEmbeddedPureNativeBattleForTests(const QWidget *battleWidget);
void setEmbeddedPureNativeBattleScaling(QWidget *battleWidget, GlViewport::Scaling scaling);
GlViewport::Scaling embeddedPureNativeBattleScaling(const QWidget *battleWidget);
void pauseEmbeddedPureNativeBattle(QWidget *battleWidget);
void resumeEmbeddedPureNativeBattle(QWidget *battleWidget);
bool isEmbeddedPureNativeBattleRunning(const QWidget *battleWidget);
void setEmbeddedPureNativeBattleInputSuspended(QWidget *battleWidget, bool suspended);

int runPureNativeBattle(QApplication &app, const QString &modeName, const QString &assetsRoot,
                        std::uint32_t seed, const QString &checkpoint, bool commander,
                        bool fullscreen, GlViewport::Scaling scaling,
                        const QString &benchmarkReport, unsigned benchmarkTicks, bool smokeTest,
                        const QString &realmScenario = {}, const QString &speciesCsv = {},
                        bool enableAudio = true);
