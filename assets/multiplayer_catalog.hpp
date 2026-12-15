#pragma once

#include "asset_file.hpp"
#include "evt.hpp"
#include "region_recipe.hpp"
#include "scenario_script.hpp"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mnm::assets {

enum class SkirmishRealmTheme {
    unknown = 0,
    celtic,
    greek,
    medieval,
};

const char* skirmishRealmThemeName(SkirmishRealmTheme theme);
SkirmishRealmTheme classifySkirmishRealmTheme(std::string_view realmPath);

enum class SkirmishMapSizeClass {
    small = 0,
    large,
};

const char* skirmishMapSizeClassName(SkirmishMapSizeClass sizeClass);

// Optional per-region tuning values parsed from Realms/Multiplayer/Training.cfg.
struct SkirmishTuningOverrides {
    std::optional<std::int32_t> waterLevel;
    std::optional<std::int32_t> minWaterLevel;
    std::optional<std::int32_t> maxWaterLevel;
    std::optional<std::int32_t> avLandHeight;
    std::optional<std::int32_t> maxRegionOfPower;
    std::optional<std::int32_t> maxManaSprites;
    std::optional<std::int32_t> manaSpriteRegenRate;
    std::optional<std::int32_t> maxWanderingCreatures;
    std::optional<std::int32_t> numFlagLevels;
    std::optional<std::int32_t> startLevel;
    std::optional<std::string> windDirection;
};

// Parsed MultiplayerScript<id>.CFG summary bound to a skirmish region.
struct SkirmishScriptSummary {
    std::string assetPath;
    ScenarioScript script;
    std::size_t trapEventCount = 0;
    std::size_t destructionEventCount = 0;
    std::size_t creationEventCount = 0;
    std::vector<std::string> targetLocations;
    std::vector<ScenarioDependencyIssue> dependencyIssues;
    std::optional<ScenarioEvtCrossCheck> evtCrossCheck;
};

// Unified offline Quick Battle / skirmish map record combining Multiplayer.cfg
// recipes + metadata, MultiplayerregionNames.txt display names, Training.cfg
// tuning, optional MultiplayerScript<id>.CFG trap scripts, and asset presence.
struct SkirmishMapEntry {
    std::uint32_t id = 0;
    std::string displayName;
    std::string cfgName;
    SkirmishRealmTheme realmTheme = SkirmishRealmTheme::unknown;
    std::string path;
    std::string spritePath;
    std::string sectionPrefix;
    std::int32_t columns = 0;
    std::int32_t rows = 0;
    SkirmishMapSizeClass sizeClass = SkirmishMapSizeClass::small;
    RegionRecipe recipe;
    RealmScenarioRegion metadata;
    std::optional<SkirmishTuningOverrides> trainingTuning;
    std::optional<SkirmishScriptSummary> script;
    bool hasTerrainAssets = false;
    std::size_t verifiedSectionCount = 0;
    std::size_t missingSectionAssets = 0;
};

struct MultiplayerCatalog {
    std::vector<SkirmishMapEntry> maps;
    std::vector<std::string> rawRegionNames;
    std::size_t trainingRegionCount = 0;
    std::size_t scriptCount = 0;
    std::size_t totalScriptEvents = 0;
    std::vector<ScenarioDiagnostic> diagnostics;
};

struct MultiplayerCatalogOptions {
    bool loadRegionNames = true;
    bool loadTraining = true;
    bool loadScripts = true;
    bool verifySectionAssets = true;
    bool crossCheckEvt = false;
    std::size_t maxRegionNamesBytes = 256u * 1024u;
    ScenarioScriptLimits scriptLimits{};
    PersistenceLimits recipeLimits{};
    EvtLimits evtLimits{};
};

// Decode Realms/Multiplayer/MultiplayerregionNames.txt (one map display name per line).
// Rejects NUL bytes, oversized payloads, and empty name lists.
ScenarioResult<std::vector<std::string>> decodeRegionNamesList(
    const std::vector<std::uint8_t>& bytes,
    std::size_t maxBytes = 256u * 1024u);

// Build normalized relative section asset path (e.g. "Realms/Greek/Village/GVsec62.map").
std::string skirmishSectionAssetPath(
    std::string_view baseDir,
    std::string_view sectionPrefix,
    std::uint32_t section,
    std::string_view extension);

// Load the complete installed offline Quick Battle / skirmish map & script catalog
// from Realms/Multiplayer/{Multiplayer.cfg, MultiplayerregionNames.txt, Training.cfg,
// MultiplayerScript*.CFG}. Read-only and Qt-free.
ScenarioResult<MultiplayerCatalog> loadMultiplayerCatalog(
    const AssetStore& store,
    const MultiplayerCatalogOptions& options = {});

// Lookup and filtering helpers for Quick Battle map pickers and offline tooling.
const SkirmishMapEntry* findSkirmishMapById(
    const MultiplayerCatalog& catalog,
    std::uint32_t regionId);

const SkirmishMapEntry* findSkirmishMapByName(
    const MultiplayerCatalog& catalog,
    std::string_view name);

std::vector<const SkirmishMapEntry*> filterSkirmishMaps(
    const MultiplayerCatalog& catalog,
    std::optional<SkirmishRealmTheme> theme = std::nullopt,
    std::optional<SkirmishMapSizeClass> sizeClass = std::nullopt,
    bool scriptedOnly = false);

} // namespace mnm::assets
