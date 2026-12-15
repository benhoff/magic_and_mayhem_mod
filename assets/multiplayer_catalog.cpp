#include "multiplayer_catalog.hpp"
#include <algorithm>
#include <cctype>
#include <iomanip>
#include <map>
#include <set>
#include <sstream>

namespace mnm::assets {
namespace {

std::string lowerAscii(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (char ch : text)
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    return out;
}

std::string trimAscii(std::string_view text) {
    const std::size_t first = text.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos)
        return {};
    const std::size_t last = text.find_last_not_of(" \t\r\n");
    return std::string(text.substr(first, last - first + 1u));
}

std::string normalizeAssetPath(std::string_view raw) {
    std::string out = trimAscii(raw);
    for (char& ch : out) {
        if (ch == '\\')
            ch = '/';
    }
    while (!out.empty() && out.front() == '/')
        out.erase(out.begin());
    while (!out.empty() && out.back() == '/')
        out.pop_back();
    return out;
}

ScenarioError fromPersistenceError(const PersistenceError& err, std::string_view context) {
    ScenarioError out;
    switch (err.code) {
    case PersistenceErrorCode::limitExceeded:
        out.code = ScenarioErrorCode::limitExceeded;
        break;
    case PersistenceErrorCode::assetInput:
        out.code = ScenarioErrorCode::assetInput;
        break;
    case PersistenceErrorCode::malformedData:
    case PersistenceErrorCode::unsupportedVersion:
    case PersistenceErrorCode::unsupportedMode:
    case PersistenceErrorCode::checksumMismatch:
        out.code = ScenarioErrorCode::malformedData;
        break;
    }
    out.offset = err.offset;
    out.detail = std::string(context) + ": " + err.detail;
    out.input = err.input;
    return out;
}

bool assetExists(const AssetStore& store, std::string_view path) {
    auto opened = store.open(path);
    return std::holds_alternative<std::unique_ptr<AssetFile>>(opened);
}

std::optional<std::vector<std::uint8_t>> readOptionalAsset(
    const AssetStore& store,
    std::string_view path,
    std::int64_t limit,
    ScenarioError* errorOut) {
    auto opened = store.open(path);
    if (auto* err = std::get_if<Error>(&opened)) {
        if (err->code == ErrorCode::notFound)
            return std::nullopt;
        if (errorOut) {
            errorOut->code = ScenarioErrorCode::assetInput;
            errorOut->detail = "Failed to open '" + std::string(path) + "': " + err->detail;
            errorOut->input = *err;
        }
        return std::nullopt;
    }
    auto& filePtr = std::get<std::unique_ptr<AssetFile>>(opened);
    auto bytes = readWhole(*filePtr, limit);
    if (auto* err = std::get_if<Error>(&bytes)) {
        if (errorOut) {
            errorOut->code = (err->code == ErrorCode::limitExceeded)
                                 ? ScenarioErrorCode::limitExceeded
                                 : ScenarioErrorCode::assetInput;
            errorOut->detail = "Failed to read '" + std::string(path) + "': " + err->detail;
            errorOut->input = *err;
        }
        return std::nullopt;
    }
    return std::get<std::vector<std::uint8_t>>(std::move(bytes));
}

SkirmishTuningOverrides extractTuning(const RealmScenarioRegion& reg) {
    SkirmishTuningOverrides out;
    out.waterLevel = reg.waterLevel;
    out.minWaterLevel = reg.minWaterLevel;
    out.maxWaterLevel = reg.maxWaterLevel;
    out.avLandHeight = reg.avLandHeight;
    out.maxRegionOfPower = reg.maxRegionOfPower;
    out.maxManaSprites = reg.maxManaSprites;
    out.manaSpriteRegenRate = reg.manaSpriteRegenRate;
    out.maxWanderingCreatures = reg.maxWanderingCreatures;
    out.numFlagLevels = reg.numFlagLevels;
    out.startLevel = reg.startLevel;
    out.windDirection = reg.windDirection;
    return out;
}

std::set<std::uint32_t> collectUniqueSections(const RegionRecipe& recipe) {
    std::set<std::uint32_t> sections;
    for (const auto& spec : recipe.specific)
        sections.insert(spec.section);
    for (const auto& rnd : recipe.random)
        sections.insert(rnd.section);
    return sections;
}

std::optional<std::string> resolveSectionPath(
    const AssetStore& store,
    const SkirmishMapEntry& entry,
    std::uint32_t section,
    std::string_view extension) {
    const std::string primary =
        skirmishSectionAssetPath(entry.path, entry.sectionPrefix, section, extension);
    if (assetExists(store, primary))
        return primary;
    if (!entry.spritePath.empty() && lowerAscii(entry.spritePath) != lowerAscii(entry.path)) {
        const std::string fallback =
            skirmishSectionAssetPath(entry.spritePath, entry.sectionPrefix, section, extension);
        if (assetExists(store, fallback))
            return fallback;
    }
    return std::nullopt;
}

} // namespace

const char* skirmishRealmThemeName(SkirmishRealmTheme theme) {
    switch (theme) {
    case SkirmishRealmTheme::celtic:
        return "Celtic";
    case SkirmishRealmTheme::greek:
        return "Greek";
    case SkirmishRealmTheme::medieval:
        return "Medieval";
    case SkirmishRealmTheme::unknown:
    default:
        return "Unknown";
    }
}

SkirmishRealmTheme classifySkirmishRealmTheme(std::string_view realmPath) {
    const std::string norm = lowerAscii(normalizeAssetPath(realmPath));
    std::string_view rest = norm;
    if (rest.rfind("realms/", 0) == 0)
        rest.remove_prefix(7u);
    if (rest.rfind("celtic/", 0) == 0 || rest == "celtic")
        return SkirmishRealmTheme::celtic;
    if (rest.rfind("greek/", 0) == 0 || rest == "greek")
        return SkirmishRealmTheme::greek;
    if (rest.rfind("medieval/", 0) == 0 || rest == "medieval")
        return SkirmishRealmTheme::medieval;
    return SkirmishRealmTheme::unknown;
}

const char* skirmishMapSizeClassName(SkirmishMapSizeClass sizeClass) {
    switch (sizeClass) {
    case SkirmishMapSizeClass::small:
        return "small";
    case SkirmishMapSizeClass::large:
        return "large";
    }
    return "small";
}

ScenarioResult<std::vector<std::string>> decodeRegionNamesList(
    const std::vector<std::uint8_t>& bytes,
    std::size_t maxBytes) {
    if (bytes.size() > maxBytes) {
        return ScenarioError{
            ScenarioErrorCode::limitExceeded,
            bytes.size(),
            0,
            "Region names file exceeds byte limit",
            std::nullopt,
        };
    }
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        if (bytes[i] == 0u) {
            return ScenarioError{
                ScenarioErrorCode::malformedData,
                i,
                0,
                "Unexpected NUL byte in MultiplayerregionNames.txt",
                std::nullopt,
            };
        }
    }

    std::vector<std::string> names;
    std::istringstream stream(std::string(bytes.begin(), bytes.end()));
    std::string line;
    while (std::getline(stream, line)) {
        // Strip optional UTF-8 BOM on the very first line.
        if (names.empty() && line.size() >= 3u &&
            static_cast<unsigned char>(line[0]) == 0xEFu &&
            static_cast<unsigned char>(line[1]) == 0xBBu &&
            static_cast<unsigned char>(line[2]) == 0xBFu) {
            line.erase(0, 3u);
        }
        const std::string cleaned = trimAscii(line);
        if (!cleaned.empty())
            names.push_back(cleaned);
    }
    if (names.empty()) {
        return ScenarioError{
            ScenarioErrorCode::malformedData,
            0,
            0,
            "MultiplayerregionNames.txt contains no map names",
            std::nullopt,
        };
    }
    return names;
}

std::string skirmishSectionAssetPath(
    std::string_view baseDir,
    std::string_view sectionPrefix,
    std::uint32_t section,
    std::string_view extension) {
    const std::string dir = normalizeAssetPath(baseDir);
    std::ostringstream out;
    if (!dir.empty())
        out << dir << '/';
    out << sectionPrefix << std::setfill('0') << std::setw(2) << section;
    if (!extension.empty()) {
        if (extension.front() != '.')
            out << '.';
        out << extension;
    }
    return out.str();
}

ScenarioResult<MultiplayerCatalog> loadMultiplayerCatalog(
    const AssetStore& store,
    const MultiplayerCatalogOptions& options) {
    // 1. Load mandatory Realms/Multiplayer/Multiplayer.cfg.
    constexpr const char* kMultiplayerCfg = "Realms/Multiplayer/Multiplayer.cfg";
    ScenarioError ioErr{};
    const auto cfgBytes = readOptionalAsset(
        store, kMultiplayerCfg, static_cast<std::int64_t>(options.scriptLimits.inputBytes), &ioErr);
    if (!cfgBytes) {
        if (!ioErr.detail.empty())
            return ioErr;
        return ScenarioError{
            ScenarioErrorCode::assetInput,
            0,
            0,
            "Missing required Realms/Multiplayer/Multiplayer.cfg",
            std::nullopt,
        };
    }

    auto recipesRes = decodeRegionRecipes(*cfgBytes, options.recipeLimits);
    if (auto* err = std::get_if<PersistenceError>(&recipesRes))
        return fromPersistenceError(*err, kMultiplayerCfg);
    auto recipes = std::get<std::vector<RegionRecipe>>(std::move(recipesRes));

    auto metaRes = decodeRealmScenarioCatalog(*cfgBytes, options.scriptLimits);
    if (auto* err = std::get_if<ScenarioError>(&metaRes))
        return *err;
    auto metaCatalog = std::get<RealmScenarioCatalog>(std::move(metaRes));

    std::map<std::uint32_t, RealmScenarioRegion> metaById;
    for (auto& reg : metaCatalog.regions)
        metaById.emplace(reg.id, std::move(reg));

    MultiplayerCatalog catalog;
    catalog.diagnostics.insert(
        catalog.diagnostics.end(),
        metaCatalog.diagnostics.begin(),
        metaCatalog.diagnostics.end());

    // 2. Load optional/installed Realms/Multiplayer/MultiplayerregionNames.txt.
    if (options.loadRegionNames) {
        constexpr const char* kNamesPath = "Realms/Multiplayer/MultiplayerregionNames.txt";
        ScenarioError namesIoErr{};
        const auto namesBytes = readOptionalAsset(
            store, kNamesPath, static_cast<std::int64_t>(options.maxRegionNamesBytes), &namesIoErr);
        if (!namesBytes) {
            if (!namesIoErr.detail.empty())
                return namesIoErr;
            catalog.diagnostics.push_back(ScenarioDiagnostic{
                ScenarioDiagnosticCode::emptyFieldValue,
                0,
                0,
                "MultiplayerregionNames.txt",
                "Optional MultiplayerregionNames.txt not found; falling back to CFG Name fields",
            });
        } else {
            auto namesRes = decodeRegionNamesList(*namesBytes, options.maxRegionNamesBytes);
            if (auto* err = std::get_if<ScenarioError>(&namesRes))
                return *err;
            catalog.rawRegionNames = std::get<std::vector<std::string>>(std::move(namesRes));
            if (catalog.rawRegionNames.size() != recipes.size()) {
                catalog.diagnostics.push_back(ScenarioDiagnostic{
                    ScenarioDiagnosticCode::malformedFieldValue,
                    0,
                    0,
                    "MultiplayerregionNames.txt",
                    "Region display name count (" + std::to_string(catalog.rawRegionNames.size()) +
                        ") differs from Multiplayer.cfg region count (" +
                        std::to_string(recipes.size()) + ")",
                });
            }
        }
    }

    // 3. Load optional Realms/Multiplayer/Training.cfg tuning overrides.
    std::map<std::uint32_t, SkirmishTuningOverrides> trainingById;
    if (options.loadTraining) {
        constexpr const char* kTrainingPath = "Realms/Multiplayer/Training.cfg";
        ScenarioError trainIoErr{};
        const auto trainBytes = readOptionalAsset(
            store, kTrainingPath, static_cast<std::int64_t>(options.scriptLimits.inputBytes),
            &trainIoErr);
        if (!trainBytes) {
            if (!trainIoErr.detail.empty())
                return trainIoErr;
        } else {
            auto trainRes = decodeRealmScenarioCatalog(*trainBytes, options.scriptLimits);
            if (auto* err = std::get_if<ScenarioError>(&trainRes))
                return *err;
            auto trainCatalog = std::get<RealmScenarioCatalog>(std::move(trainRes));
            catalog.trainingRegionCount = trainCatalog.regions.size();
            catalog.diagnostics.insert(
                catalog.diagnostics.end(),
                trainCatalog.diagnostics.begin(),
                trainCatalog.diagnostics.end());
            for (const auto& reg : trainCatalog.regions)
                trainingById.emplace(reg.id, extractTuning(reg));
        }
    }

    // 4. Assemble unified SkirmishMapEntry records in ascending region ID order.
    std::sort(recipes.begin(), recipes.end(),
              [](const RegionRecipe& a, const RegionRecipe& b) { return a.id < b.id; });

    catalog.maps.reserve(recipes.size());
    for (auto& recipe : recipes) {
        SkirmishMapEntry entry;
        entry.id = recipe.id;
        entry.cfgName = recipe.name;
        if (entry.id >= 1u && entry.id <= catalog.rawRegionNames.size())
            entry.displayName = catalog.rawRegionNames[entry.id - 1u];
        else
            entry.displayName = entry.cfgName;

        entry.path = normalizeAssetPath(recipe.path);
        entry.sectionPrefix = recipe.prefix;
        entry.columns = static_cast<std::int32_t>(recipe.columns);
        entry.rows = static_cast<std::int32_t>(recipe.rows);
        entry.sizeClass = (entry.columns * entry.rows <= 16) ? SkirmishMapSizeClass::small
                                                             : SkirmishMapSizeClass::large;
        entry.realmTheme = classifySkirmishRealmTheme(entry.path);

        if (const auto metaIt = metaById.find(entry.id); metaIt != metaById.end()) {
            entry.metadata = metaIt->second;
            // Prefer scenario_script's SpritePath (handles the REGION38 'SpritPath' typo).
            if (!entry.metadata.spritePath.empty())
                entry.spritePath = normalizeAssetPath(entry.metadata.spritePath);
        }
        if (entry.spritePath.empty())
            entry.spritePath = normalizeAssetPath(recipe.spritePath);
        if (entry.spritePath.empty())
            entry.spritePath = entry.path;

        entry.recipe = std::move(recipe);

        if (const auto trainIt = trainingById.find(entry.id); trainIt != trainingById.end())
            entry.trainingTuning = trainIt->second;

        // 5. Verify terrain & referenced section assets when requested.
        const auto uniqueSections = collectUniqueSections(entry.recipe);
        if (options.verifySectionAssets) {
            const std::string terrainDir = entry.spritePath.empty() ? entry.path : entry.spritePath;
            entry.hasTerrainAssets =
                assetExists(store, terrainDir + "/Terrain.spr") &&
                assetExists(store, terrainDir + "/Terrain.ttd") &&
                assetExists(store, terrainDir + "/terrain.ani");

            for (std::uint32_t sec : uniqueSections) {
                const bool hasMap = resolveSectionPath(store, entry, sec, "map").has_value();
                const bool hasMps = resolveSectionPath(store, entry, sec, "mps").has_value();
                if (hasMap && hasMps)
                    ++entry.verifiedSectionCount;
                else
                    ++entry.missingSectionAssets;
            }
        }

        // 6. Load matching Realms/Multiplayer/MultiplayerScript<id>.CFG if present.
        if (options.loadScripts) {
            const std::string scriptPath =
                "Realms/Multiplayer/MultiplayerScript" + std::to_string(entry.id) + ".CFG";
            ScenarioError scriptIoErr{};
            const auto scriptBytes = readOptionalAsset(
                store, scriptPath, static_cast<std::int64_t>(options.scriptLimits.inputBytes),
                &scriptIoErr);
            if (!scriptBytes) {
                if (!scriptIoErr.detail.empty())
                    return scriptIoErr;
            } else {
                auto scriptRes = decodeScenarioScript(*scriptBytes, options.scriptLimits);
                if (auto* err = std::get_if<ScenarioError>(&scriptRes))
                    return *err;
                auto script = std::get<ScenarioScript>(std::move(scriptRes));

                SkirmishScriptSummary summary;
                summary.assetPath = scriptPath;
                summary.dependencyIssues = validateScenarioDependencies(script);

                std::set<std::string> locations;
                for (const auto& ev : script.events) {
                    if (ev.type == ScenarioEventType::trap) {
                        ++summary.trapEventCount;
                        if (ev.trap.terrainEvent) {
                            const std::string kind = lowerAscii(*ev.trap.terrainEvent);
                            if (kind == "destruction")
                                ++summary.destructionEventCount;
                            else if (kind == "creation")
                                ++summary.creationEventCount;
                        }
                    }
                }
                for (const auto& ref : collectScenarioLocationRefs(script)) {
                    if (!ref.locationName.empty())
                        locations.insert(ref.locationName);
                }
                summary.targetLocations.assign(locations.begin(), locations.end());

                if (options.crossCheckEvt) {
                    std::vector<EvtAsset> evtAssets;
                    for (std::uint32_t sec : uniqueSections) {
                        const auto evtPath = resolveSectionPath(store, entry, sec, "evt");
                        if (!evtPath)
                            continue;
                        auto opened = store.open(*evtPath);
                        if (auto* filePtr = std::get_if<std::unique_ptr<AssetFile>>(&opened)) {
                            auto loadedEvt = loadEvt(**filePtr, options.evtLimits);
                            if (auto* evt = std::get_if<EvtAsset>(&loadedEvt))
                                evtAssets.push_back(std::move(*evt));
                        }
                    }
                    summary.evtCrossCheck = crossCheckScenarioLocations(script, evtAssets);
                }

                catalog.diagnostics.insert(
                    catalog.diagnostics.end(),
                    script.diagnostics.begin(),
                    script.diagnostics.end());
                catalog.totalScriptEvents += script.events.size();
                ++catalog.scriptCount;
                summary.script = std::move(script);
                entry.script = std::move(summary);
            }
        }

        catalog.maps.push_back(std::move(entry));
    }

    return catalog;
}

const SkirmishMapEntry* findSkirmishMapById(
    const MultiplayerCatalog& catalog,
    std::uint32_t regionId) {
    for (const auto& entry : catalog.maps) {
        if (entry.id == regionId)
            return &entry;
    }
    return nullptr;
}

const SkirmishMapEntry* findSkirmishMapByName(
    const MultiplayerCatalog& catalog,
    std::string_view name) {
    const std::string needle = lowerAscii(trimAscii(name));
    if (needle.empty())
        return nullptr;
    for (const auto& entry : catalog.maps) {
        if (lowerAscii(entry.displayName) == needle || lowerAscii(entry.cfgName) == needle)
            return &entry;
    }
    return nullptr;
}

std::vector<const SkirmishMapEntry*> filterSkirmishMaps(
    const MultiplayerCatalog& catalog,
    std::optional<SkirmishRealmTheme> theme,
    std::optional<SkirmishMapSizeClass> sizeClass,
    bool scriptedOnly) {
    std::vector<const SkirmishMapEntry*> out;
    for (const auto& entry : catalog.maps) {
        if (theme && entry.realmTheme != *theme)
            continue;
        if (sizeClass && entry.sizeClass != *sizeClass)
            continue;
        if (scriptedOnly && !entry.script.has_value())
            continue;
        out.push_back(&entry);
    }
    return out;
}

} // namespace mnm::assets
