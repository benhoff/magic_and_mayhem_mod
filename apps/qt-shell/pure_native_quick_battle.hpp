#pragma once

#include "../../assets/ui_config_catalog.hpp"
#include "map_selection_widget.hpp"
#include "multiplayer_lobby_widget.hpp"
#include "pure_native_battle_entry.hpp"
#include "single_player_battle_widget.hpp"
#include <QString>
#include <QVector>
#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace mnm::shell {

enum class QuickBattleRealmFilter {
  All = 0,
  Celtic = 1,
  Greek = 2,
  Medieval = 3,
  Legacy = 4,
  Multiplayer = 5,
};

enum class QuickBattleTeamMode {
  FreeForAll = 0,
  TwoTeams = 1,
  PlayerVsAll = 2,
};

enum class QuickBattleRosterPreset {
  MapDefault = 0,
  All23 = 1,
  Classic9 = 2,
  CelticWoodland = 3,
  MythicFlyers = 4,
  UndeadLegion = 5,
  Custom = 6,
};

enum class QuickBattleModMode {
  FullSpellbook = 0,
  ClassicRealm = 1,
  PlacesOfPower = 2,
  LegacyRoster = 3,
  LegacyVeterancy = 4,
  LegacyPower = 5,
  LegacyStandard = 6,
};

struct QuickBattleMapEntry {
  QString id;
  QString displayName;
  bool isRealmBattle = true;
  bool isMultiplayerMap = false;
  std::optional<unsigned> multiplayerRegionId;
  QString realm;
  QString section;
  QuickBattleRealmFilter realmFilter = QuickBattleRealmFilter::All;
  std::optional<QuickBattleModMode> legacyMode;
};

struct PureNativeQuickBattleConfig {
  QuickBattleRealmFilter realmFilter = QuickBattleRealmFilter::All;
  QString mapId;
  QString mapName;
  QuickBattleRosterPreset rosterPreset = QuickBattleRosterPreset::All23;
  QString customSpeciesCsv;
  int difficulty = 1; // 0 = Initiate, 1 = Apprentice, 2 = Adept, 3 = Wizard
  QuickBattleModMode modMode = QuickBattleModMode::FullSpellbook;
  unsigned wizardCount = 2; // 2..8 wizards
  QuickBattleTeamMode teamMode = QuickBattleTeamMode::FreeForAll;
  unsigned startingMana = 150;
  unsigned wizardHealth = 400; // 100..800 HP applied to all wizards (0x6c3770)
  unsigned controlLimit = 12;
  unsigned magicItems = 8;
  unsigned placesOfPower = 4;
  unsigned manaSprites = 5;
  unsigned artefacts = 5;
  unsigned lives = 1;    // 1..20 lives per wizard (0x6c377c)
  unsigned gameTime = 0; // 0..240 minutes (0 = unlimited, 0x00470b14 G05)
  std::array<unsigned, 8> handicaps{0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u}; // 0..50% handicap per wizard (0x6c3750)
  std::array<unsigned, 3> talismans{3u, 3u, 3u}; // Law, Neutral, Chaos
  std::optional<std::array<int, 63>> talismanAssignments;
  std::uint32_t seed = 17;
  bool commander = true;
  SinglePlayerBattleWidget::Setup widgetSetup;
};

bool isLegacyQuickBattleMode(QuickBattleModMode mode);
QString quickBattleRealmFilterName(QuickBattleRealmFilter filter);
QString quickBattleTeamModeName(QuickBattleTeamMode mode);
QString quickBattleRosterPresetName(QuickBattleRosterPreset preset);
QString quickBattleModModeName(QuickBattleModMode mode);
QString quickBattleDifficultyName(int difficulty,
                                  const assets::CfgStringTable *interfaceStrings = nullptr);
std::string legacyScenarioIdForMode(QuickBattleModMode mode);

// Load CFG/QuickBattleSetup.cfg default single-player / multiplayer rulesets.
std::optional<assets::QuickBattleSetupConfig> loadQuickBattleSetupDefaults(
    const std::filesystem::path &assetsRoot);

// Clamp a QuickBattleDefaults block (SP or MP) to the exact PE32 slider bounds
// from 0x004addc0 / 0x004ba850 while preserving unclamped regionIndex.
assets::QuickBattleDefaults clampQuickBattleDefaults(
    const assets::QuickBattleDefaults &raw);

// Load the 12 wizard names from Interface/SinglePlayerBattle/wizardnames.cfg,
// falling back to the built-in names if the file is absent.
QVector<QString> loadQuickBattleWizardNames(const std::filesystem::path &assetsRoot);

// Built-in 8 player colours matching MultiPBattle Screen buttons 800-600.spr indices 0..7.
QVector<QString> quickBattleColourNames();

// Discover playable Quick Battle maps (featured realm maps first, then other installed
// realm sections, then legacy 32x32 modes), deduplicating spellbook:* aliases so each
// physical map appears once while ModMode controls Full Spellbook vs Classic Realm.
std::vector<QuickBattleMapEntry> catalogQuickBattleMaps(const std::filesystem::path &assetsRoot);

// Find a map entry in the catalog (also matches spellbook:* or short section IDs).
std::optional<QuickBattleMapEntry> findQuickBattleMap(
    const std::vector<QuickBattleMapEntry> &maps, const QString &mapId);

// Filter catalog maps for MapSelectionWidget under the requested realm filter.
QVector<MapSelectionWidget::Map> filterQuickBattleMaps(
    const std::vector<QuickBattleMapEntry> &maps, QuickBattleRealmFilter filter);

// Resolve a species roster preset (or custom CSV) into supported species IDs (1..23).
// Returns an empty vector for MapDefault (meaning use scenario/default 9 ground species).
std::optional<std::vector<unsigned>> resolveQuickBattleRoster(
    QuickBattleRosterPreset preset, const QString &customCsv, QString *errorOut = nullptr);

// Construct a valid default skirmish configuration grounded in discovered installed maps
// and optional CFG/QuickBattleSetup.cfg defaults.
PureNativeQuickBattleConfig createDefaultQuickBattleConfig(
    const std::vector<QuickBattleMapEntry> &maps, const QVector<QString> &wizardNames,
    const assets::QuickBattleDefaults *defaults = nullptr);

// Exact Chaos.exe 0x004ba850 (QuickBattleMP::LoadDefaults): construct default
// MultiplayerLobbyWidget::Lobby values & regionIndex map from CFG/QuickBattleSetup.cfg
// [DEFAULTS-MULTIPLAYER] (clamped via clampQuickBattleDefaults).
MultiplayerLobbyWidget::Lobby createDefaultMultiplayerLobby(
    const std::vector<QuickBattleMapEntry> &maps,
    const assets::QuickBattleDefaults *defaults = nullptr);

// Synchronize SinglePlayerBattleWidget rule/player edits into PureNativeQuickBattleConfig.
void syncConfigFromWidgetSetup(PureNativeQuickBattleConfig &config,
                               const SinglePlayerBattleWidget::Setup &setup);

// Synchronize PureNativeQuickBattleConfig fields back into widgetSetup (clamping to widget bounds).
void syncWidgetSetupFromConfig(PureNativeQuickBattleConfig &config);

// Sample Quick Battle magic ingredients using exact PE32 0x005751b0 weighted
// without-replacement sampling (shared by pre-battle Spellbox and embedded spec builder).
std::vector<unsigned> sampleQuickBattleIngredients(const PureNativeQuickBattleConfig &config,
                                                   const std::filesystem::path &assetsRoot,
                                                   bool sp1Balance = false);

// Persist and restore Quick Battle skirmish settings in <saveDir>/quick_battle.json.
// Bounded, symlink-safe, and atomic; corrupt/unreadable files return false and leave
// configOut unchanged.
bool saveQuickBattleConfig(const std::filesystem::path &saveDir,
                           const PureNativeQuickBattleConfig &config,
                           QString *errorOut = nullptr);
bool loadQuickBattleConfig(const std::filesystem::path &saveDir,
                           const std::vector<QuickBattleMapEntry> &maps,
                           const QVector<QString> &wizardNames,
                           PureNativeQuickBattleConfig &configOut,
                           QString *errorOut = nullptr);

// Translate a PureNativeQuickBattleConfig into an executable PureNativeEmbeddedBattleSpec.
bool buildQuickBattleEmbeddedSpec(const PureNativeQuickBattleConfig &config,
                                  const std::vector<QuickBattleMapEntry> &maps,
                                  const std::filesystem::path &assetsRoot,
                                  bool enableAudio,
                                  bool silentAudio,
                                  GlViewport::Scaling scaling,
                                  PureNativeEmbeddedBattleSpec *specOut,
                                  QString *errorOut = nullptr,
                                  bool sp1Balance = false);

} // namespace mnm::shell
