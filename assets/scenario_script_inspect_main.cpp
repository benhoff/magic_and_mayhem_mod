#include "scenario_script.hpp"
#include <QCoreApplication>
#include <QDirIterator>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace mnm::assets;

QJsonObject diagnosticToJson(const ScenarioDiagnostic& d) {
    return QJsonObject{
        {"code", QString::fromLatin1(scenarioDiagnosticCodeName(d.code))},
        {"event_id", qint64(d.eventId)},
        {"line", qint64(d.lineNumber)},
        {"key", QString::fromLatin1(d.key.c_str(), int(d.key.size()))},
        {"detail", QString::fromLatin1(d.detail.c_str(), int(d.detail.size()))},
    };
}

QJsonObject scriptToJson(const ScenarioScript& script) {
    std::map<std::string, int> byType;
    QJsonArray events;
    for (const auto& ev : script.events) {
        const std::string typeName = scenarioEventTypeName(ev.type);
        ++byType[typeName];
        QJsonArray completeIds;
        for (auto id : ev.completeIds)
            completeIds.append(qint64(id));
        QJsonArray incompleteIds;
        for (auto id : ev.incompleteIds)
            incompleteIds.append(qint64(id));
        QJsonObject obj{
            {"id", qint64(ev.id)},
            {"line", qint64(ev.lineNumber)},
            {"valid", ev.valid},
            {"type", QString::fromStdString(typeName)},
            {"field_count", qint64(ev.rawFields.size())},
            {"complete_ids", completeIds},
            {"incomplete_ids", incompleteIds},
        };
        if (!ev.comment.empty())
            obj["comment"] = QString::fromLatin1(ev.comment.c_str(), int(ev.comment.size()));
        if (ev.dialogue.speech)
            obj["speech"] = QString::fromLatin1(ev.dialogue.speech->c_str(), int(ev.dialogue.speech->size()));
        if (ev.deployment.creatureType)
            obj["creature_type"] = *ev.deployment.creatureType;
        if (ev.trap.trapSpell)
            obj["trap_spell"] = *ev.trap.trapSpell;
        events.append(obj);
    }

    QJsonObject typeCounts;
    for (const auto& [name, count] : byType)
        typeCounts[QString::fromStdString(name)] = count;

    QJsonArray diags;
    for (const auto& d : script.diagnostics)
        diags.append(diagnosticToJson(d));

    const auto depIssues = validateScenarioDependencies(script);
    QJsonArray depJson;
    for (const auto& issue : depIssues) {
        depJson.append(QJsonObject{
            {"event_id", qint64(issue.eventId)},
            {"referenced_event_id", qint64(issue.referencedEventId)},
            {"is_incomplete", issue.isIncomplete},
            {"self_reference", issue.selfReference},
        });
    }

    const auto locRefs = collectScenarioLocationRefs(script);
    return QJsonObject{
        {"source_bytes", qint64(script.sourceBytes)},
        {"event_count", qint64(script.events.size())},
        {"event_types", typeCounts},
        {"location_ref_count", qint64(locRefs.size())},
        {"dependency_issues", depJson},
        {"diagnostics", diags},
        {"events", events},
    };
}

QJsonObject realmCatalogToJson(const RealmScenarioCatalog& catalog) {
    QJsonArray regions;
    for (const auto& r : catalog.regions) {
        QJsonArray armies;
        for (const auto& a : r.armies) {
            QString rels;
            for (auto rel : a.relations)
                rels.append(QChar::fromLatin1(armyRelationChar(rel)));
            armies.append(QJsonObject{
                {"index", qint64(a.index)},
                {"name", QString::fromLatin1(a.name.c_str(), int(a.name.size()))},
                {"control_code", a.controlCode},
                {"relations", rels},
            });
        }
        QJsonObject obj{
            {"id", qint64(r.id)},
            {"name", QString::fromLatin1(r.name.c_str(), int(r.name.size()))},
            {"path", QString::fromLatin1(r.path.c_str(), int(r.path.size()))},
            {"sprite_path", QString::fromLatin1(r.spritePath.c_str(), int(r.spritePath.size()))},
            {"section_prefix", QString::fromLatin1(r.sectionPrefix.c_str(), int(r.sectionPrefix.size()))},
            {"columns", r.columns},
            {"rows", r.rows},
            {"armies", armies},
            {"creature_deploy_offset_count", qint64(r.creatureDeployOffsets.size())},
            {"artefact_deploy_offset_count", qint64(r.artefactDeployOffsets.size())},
        };
        if (r.waterLevel)
            obj["water_level"] = *r.waterLevel;
        if (r.maxRegionOfPower)
            obj["max_region_of_power"] = *r.maxRegionOfPower;
        if (r.maxWanderingCreatures)
            obj["max_wandering_creatures"] = *r.maxWanderingCreatures;
        if (r.windDirection)
            obj["wind_direction"] = QString::fromLatin1(r.windDirection->c_str(), int(r.windDirection->size()));
        regions.append(obj);
    }

    QJsonArray diags;
    for (const auto& d : catalog.diagnostics)
        diags.append(diagnosticToJson(d));

    return QJsonObject{
        {"source_bytes", qint64(catalog.sourceBytes)},
        {"region_count", qint64(catalog.regions.size())},
        {"diagnostics", diags},
        {"regions", regions},
    };
}

int runInventory(const std::string& rootPath) {
    auto configured = AssetStore::create(rootPath);
    if (const auto* error = std::get_if<Error>(&configured))
        throw std::runtime_error(error->detail);
    auto store = std::get<AssetStore>(std::move(configured));

    const std::filesystem::path realmsRoot = std::filesystem::path(rootPath) / "Realms";
    if (!std::filesystem::is_directory(realmsRoot))
        throw std::runtime_error("Missing Realms directory under " + rootPath);

    std::vector<std::string> mpsRelPaths;
    std::vector<std::string> evtRelPaths;
    std::vector<std::string> scriptRelPaths;
    std::vector<std::string> realmCfgRelPaths;

    const std::set<std::string> realmCfgNames = {
        "celtic.cfg", "greek.cfg", "medieval.cfg", "multiplayer.cfg"
    };

    for (const auto& entry : std::filesystem::recursive_directory_iterator(realmsRoot)) {
        if (!entry.is_regular_file())
            continue;
        const auto rel = std::filesystem::relative(entry.path(), rootPath).generic_string();
        std::string ext = entry.path().extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(),
                       [](unsigned char c) { return char(std::tolower(c)); });
        std::string fname = entry.path().filename().string();
        std::string fnameLow = fname;
        std::transform(fnameLow.begin(), fnameLow.end(), fnameLow.begin(),
                       [](unsigned char c) { return char(std::tolower(c)); });

        if (ext == ".mps") {
            mpsRelPaths.push_back(rel);
        } else if (ext == ".evt") {
            evtRelPaths.push_back(rel);
        } else if (ext == ".cfg") {
            if (fnameLow.find("script") != std::string::npos)
                scriptRelPaths.push_back(rel);
            else if (realmCfgNames.count(fnameLow) &&
                     entry.path().parent_path().parent_path() == realmsRoot)
                realmCfgRelPaths.push_back(rel);
        }
    }

    std::sort(mpsRelPaths.begin(), mpsRelPaths.end());
    std::sort(evtRelPaths.begin(), evtRelPaths.end());
    std::sort(scriptRelPaths.begin(), scriptRelPaths.end());
    std::sort(realmCfgRelPaths.begin(), realmCfgRelPaths.end());

    // 1. MPS inventory
    std::size_t mpsRecords = 0;
    std::size_t mpsFriendly = 0, mpsEnemy = 0, mpsMp = 0, mpsCreature = 0;
    std::size_t mpsArtifact = 0, mpsPop = 0, mpsUndefined = 0, mpsUnknown = 0;
    std::set<std::int32_t> allCreatureIds;
    std::set<std::int32_t> allArtifactIds;
    for (const auto& rel : mpsRelPaths) {
        auto opened = store.open(rel);
        if (const auto* err = std::get_if<Error>(&opened))
            throw std::runtime_error(rel + ": " + err->detail);
        auto file = std::get<std::unique_ptr<AssetFile>>(std::move(opened));
        auto decoded = loadMps(*file);
        file.reset();
        if (const auto* err = std::get_if<MpsError>(&decoded))
            throw std::runtime_error(rel + ": " + err->detail);
        const auto s = summarizeMpsAsset(std::get<MpsAsset>(decoded));
        mpsRecords += s.totalRecords;
        mpsFriendly += s.friendlyWizards;
        mpsEnemy += s.enemyWizards;
        mpsMp += s.multiplayerWizards;
        mpsCreature += s.creatures;
        mpsArtifact += s.artifacts;
        mpsPop += s.placesOfPower;
        mpsUndefined += s.undefinedRecords;
        mpsUnknown += s.unknownKindRecords;
        allCreatureIds.insert(s.distinctCreatureIds.begin(), s.distinctCreatureIds.end());
        allArtifactIds.insert(s.distinctArtifactIds.begin(), s.distinctArtifactIds.end());
    }

    // 2. EVT inventory
    std::vector<EvtAsset> allEvts;
    allEvts.reserve(evtRelPaths.size());
    std::size_t evtAreas = 0;
    std::set<std::string> uniqueEvtNames;
    for (const auto& rel : evtRelPaths) {
        auto opened = store.open(rel);
        if (const auto* err = std::get_if<Error>(&opened))
            throw std::runtime_error(rel + ": " + err->detail);
        auto file = std::get<std::unique_ptr<AssetFile>>(std::move(opened));
        auto decoded = loadEvt(*file);
        file.reset();
        if (const auto* err = std::get_if<EvtError>(&decoded))
            throw std::runtime_error(rel + ": " + err->detail);
        auto evt = std::get<EvtAsset>(std::move(decoded));
        evtAreas += evt.areas.size();
        for (const auto& area : evt.areas)
            uniqueEvtNames.insert(evtAreaName(area));
        allEvts.push_back(std::move(evt));
    }

    // 3. Script CFG inventory + EVT cross-check
    std::size_t totalEvents = 0;
    std::size_t totalLocRefs = 0;
    std::size_t resolvedLocRefs = 0;
    std::size_t totalDiagnostics = 0;
    std::size_t totalDepIssues = 0;
    std::map<std::string, int> eventTypeCounts;
    std::map<std::string, int> diagCounts;
    QJsonArray unresolvedLocations;

    for (const auto& rel : scriptRelPaths) {
        auto opened = store.open(rel);
        if (const auto* err = std::get_if<Error>(&opened))
            throw std::runtime_error(rel + ": " + err->detail);
        auto file = std::get<std::unique_ptr<AssetFile>>(std::move(opened));
        auto decoded = loadScenarioScript(*file);
        file.reset();
        if (const auto* err = std::get_if<ScenarioError>(&decoded))
            throw std::runtime_error(rel + ": " + err->detail + " (line " +
                                     std::to_string(err->lineNumber) + ")");
        const auto& script = std::get<ScenarioScript>(decoded);
        totalEvents += script.events.size();
        totalDiagnostics += script.diagnostics.size();
        for (const auto& ev : script.events)
            ++eventTypeCounts[scenarioEventTypeName(ev.type)];
        for (const auto& d : script.diagnostics)
            ++diagCounts[scenarioDiagnosticCodeName(d.code)];
        totalDepIssues += validateScenarioDependencies(script).size();
        const auto xref = crossCheckScenarioLocations(script, allEvts);
        totalLocRefs += xref.totalRefs;
        resolvedLocRefs += xref.resolvedRefs;
        for (const auto& miss : xref.unresolved) {
            unresolvedLocations.append(QJsonObject{
                {"script", QString::fromStdString(rel)},
                {"event_id", qint64(miss.eventId)},
                {"field", QString::fromStdString(miss.field)},
                {"location", QString::fromLatin1(miss.locationName.c_str(), int(miss.locationName.size()))},
            });
        }
    }

    // 4. Realm scenario CFG inventory
    std::size_t totalRegions = 0;
    std::size_t totalArmies = 0;
    std::size_t realmDiagnostics = 0;
    for (const auto& rel : realmCfgRelPaths) {
        auto opened = store.open(rel);
        if (const auto* err = std::get_if<Error>(&opened))
            throw std::runtime_error(rel + ": " + err->detail);
        auto file = std::get<std::unique_ptr<AssetFile>>(std::move(opened));
        auto decoded = loadRealmScenarioCatalog(*file);
        file.reset();
        if (const auto* err = std::get_if<ScenarioError>(&decoded))
            throw std::runtime_error(rel + ": " + err->detail);
        const auto& cat = std::get<RealmScenarioCatalog>(decoded);
        totalRegions += cat.regions.size();
        realmDiagnostics += cat.diagnostics.size();
        for (const auto& r : cat.regions)
            totalArmies += r.armies.size();
    }

    QJsonArray creatureIdsJson, artifactIdsJson;
    for (auto id : allCreatureIds)
        creatureIdsJson.append(id);
    for (auto id : allArtifactIds)
        artifactIdsJson.append(id);

    QJsonObject eventTypeJson;
    for (const auto& [k, v] : eventTypeCounts)
        eventTypeJson[QString::fromStdString(k)] = v;

    QJsonObject diagJson;
    for (const auto& [k, v] : diagCounts)
        diagJson[QString::fromStdString(k)] = v;

    const QJsonObject report{
        {"mps", QJsonObject{
            {"file_count", qint64(mpsRelPaths.size())},
            {"record_count", qint64(mpsRecords)},
            {"friendly_wizards", qint64(mpsFriendly)},
            {"enemy_wizards", qint64(mpsEnemy)},
            {"multiplayer_wizards", qint64(mpsMp)},
            {"creatures", qint64(mpsCreature)},
            {"artifacts", qint64(mpsArtifact)},
            {"places_of_power", qint64(mpsPop)},
            {"undefined", qint64(mpsUndefined)},
            {"unknown", qint64(mpsUnknown)},
            {"distinct_creature_ids", creatureIdsJson},
            {"distinct_artifact_count", qint64(allArtifactIds.size())},
        }},
        {"evt", QJsonObject{
            {"file_count", qint64(evtRelPaths.size())},
            {"area_count", qint64(evtAreas)},
            {"unique_name_count", qint64(uniqueEvtNames.size())},
        }},
        {"scripts", QJsonObject{
            {"file_count", qint64(scriptRelPaths.size())},
            {"event_count", qint64(totalEvents)},
            {"event_types", eventTypeJson},
            {"diagnostic_count", qint64(totalDiagnostics)},
            {"diagnostics_by_code", diagJson},
            {"dependency_issue_count", qint64(totalDepIssues)},
            {"location_ref_count", qint64(totalLocRefs)},
            {"resolved_location_ref_count", qint64(resolvedLocRefs)},
            {"unresolved_locations", unresolvedLocations},
        }},
        {"realm_catalogs", QJsonObject{
            {"file_count", qint64(realmCfgRelPaths.size())},
            {"region_count", qint64(totalRegions)},
            {"army_count", qint64(totalArmies)},
            {"diagnostic_count", qint64(realmDiagnostics)},
        }},
    };
    std::cout << QJsonDocument(report).toJson().constData();
    return 0;
}

} // namespace

int main(int argc, char** argv) try {
    QCoreApplication app(argc, argv);
    if (argc < 3) {
        throw std::runtime_error(
            "Usage:\n"
            "  mnm-scenario-inspect script ROOT REL_PATH\n"
            "  mnm-scenario-inspect realm ROOT REL_PATH\n"
            "  mnm-scenario-inspect inventory ROOT");
    }
    const std::string mode = argv[1];
    if (mode == "inventory") {
        if (argc != 3)
            throw std::runtime_error("Usage: mnm-scenario-inspect inventory ROOT");
        return runInventory(argv[2]);
    }
    if (argc != 4)
        throw std::runtime_error("Expected mode, ROOT, and REL_PATH");

    auto configured = AssetStore::create(argv[2]);
    if (const auto* error = std::get_if<Error>(&configured))
        throw std::runtime_error(error->detail);
    auto store = std::get<AssetStore>(std::move(configured));
    auto opened = store.open(argv[3]);
    if (const auto* error = std::get_if<Error>(&opened))
        throw std::runtime_error(error->detail);
    auto file = std::get<std::unique_ptr<AssetFile>>(std::move(opened));

    if (mode == "script") {
        auto decoded = loadScenarioScript(*file);
        file.reset();
        if (const auto* error = std::get_if<ScenarioError>(&decoded)) {
            throw std::runtime_error(error->detail + " at byte " + std::to_string(error->offset) +
                                     " line " + std::to_string(error->lineNumber));
        }
        std::cout << QJsonDocument(scriptToJson(std::get<ScenarioScript>(decoded))).toJson().constData();
        return 0;
    }
    if (mode == "realm") {
        auto decoded = loadRealmScenarioCatalog(*file);
        file.reset();
        if (const auto* error = std::get_if<ScenarioError>(&decoded)) {
            throw std::runtime_error(error->detail + " at byte " + std::to_string(error->offset) +
                                     " line " + std::to_string(error->lineNumber));
        }
        std::cout << QJsonDocument(realmCatalogToJson(std::get<RealmScenarioCatalog>(decoded)))
                         .toJson()
                         .constData();
        return 0;
    }
    throw std::runtime_error("Unknown mode: " + mode);
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 2;
}
