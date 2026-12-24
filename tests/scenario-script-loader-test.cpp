#include "scenario_script.hpp"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace mnm::assets;

void require(bool cond, const char* msg) {
    if (!cond)
        throw std::runtime_error(msg);
}

std::vector<std::uint8_t> toBytes(const std::string& s) {
    return std::vector<std::uint8_t>(s.begin(), s.end());
}

void testAllEventTypesAndContinuations() {
    const std::string sample =
        "; leading comment\n"
        "[EVENT_1]\n"
        "COMMENT = Deploy Redcap\n"
        "Valid = True\n"
        "EventType = DEPLOYMENT\n"
        "DeployedCharacter = Redcap1_1\n"
        "DeploymentType = LOCATION\n"
        "DeployedArmy = Wandering\n"
        "Temporay = True\n"
        "DeploymentLocation = CF50 Redcap1_1\n"
        "CreatureType = 10\n"
        "InitialHealth = 30\n"
        "InitalMana = 50\n"
        "Bloodlust = 5000\n"
        "Artefact1 = 19\n"
        "Artefact2 = 61\n"
        "\n"
        "[EVENT_2]\n"
        "COMMENT = Fireball trap\n"
        "Valid = True\n"
        "EventType = TRAP\n"
        "TimeElapsed = 20\n"
        "TimeLimit = 200\n"
        "PostPause = 10\n"
        "SoundDelay = 4\n"
        "TrapTargetCharacter = Redcap1_1\n"
        "TrapSpell = 71\n"
        "SourceLocation = CF50 Fireball Source\n"
        "TrapTarget = CHARACTER\n"
        "Sound = boom.wav\n"
        "\n"
        "[EVENT_3]\n"
        "Comments = Hermes multiline\n"
        "continuation comment\n"
        "Valid = True\n"
        "EventType = DIALOGUE\n"
        "Complete1 = 1\n"
        "Incomplete1 = 9\n"
        "SpeakingCharacter = Hermes\n"
        "SpeakerStatus = AILIVE_IN_BATTLE\n"
        "DependentCharacterStatus = ALIVE_IN BATTLE\n"
        "SpeechLocation = CF50 Hermes1\n"
        "Hermes Wait = True\n"
        "Speech = First line of dialogue.\n"
        "Second line of dialogue.\n"
        "\n"
        "[EVENT_4]\n"
        "Valid = True\n"
        "EventType = COMMAND\n"
        "CommandCharacter = Redcap1_1\n"
        "DestinationType = LOCATION\n"
        "DestinationLocation = CF52 Bridge\n"
        "Rating = 5\n"
        "\n"
        "[EVENT_5]\n"
        "Valid = True\n"
        "EventType = DIPLOMACY\n"
        "FirstArmy = Cornelius\n"
        "SecondArmy = Wandering\n"
        "Hostile = False\n"
        "\n"
        "[EVENT_6]\n"
        "Valid = True\n"
        "EventType = EXPERIENCE\n"
        "ExperienceCharacter = Cornelius\n"
        "ExperiencePoints = 250\n"
        "ExperienceText = Freed the bridge\n"
        "ExperienceType = CHARACTER\n"
        "\n"
        "[EVENT_7]\n"
        "Valid = True\n"
        "EventType = PORTAL\n"
        "PortalPosition = LOCATION\n"
        "PortalLocation = CF54 PoP\n"
        "PortalCountdown = 100\n"
        "\n"
        "[EVENT_8]\n"
        "Valid = True\n"
        "EventType = FLAG\n"
        "FlagClear = 2\n"
        "SetFlag = 3\n"
        "ClearFlag = 2\n"
        "\n"
        "[EVENT_9]\n"
        "Valid = True\n"
        "EventType = NULL\n"
        "Complete1 = 4\n"
        "AllComplete = True\n";

    const auto decoded = decodeScenarioScript(toBytes(sample));
    require(std::holds_alternative<ScenarioScript>(decoded), "expected valid synthetic script");
    const auto& script = std::get<ScenarioScript>(decoded);
    require(script.events.size() == 9, "expected 9 events");

    const auto& e1 = script.events[0];
    require(e1.id == 1 && e1.type == ScenarioEventType::deployment, "event 1 deployment");
    require(e1.deployment.creatureType == 10, "event 1 creatureType");
    require(e1.deployment.temporary == true, "event 1 Temporay alias");
    require(e1.deployment.initialMana == 50, "event 1 InitalMana alias");
    require(e1.deployment.bloodlust == 5000, "event 1 bloodlust ticks");
    require(e1.deployment.artefacts.size() == 2 && e1.deployment.artefacts[0] == 19 &&
                e1.deployment.artefacts[1] == 61,
            "event 1 artefacts");

    const auto& e2 = script.events[1];
    require(e2.type == ScenarioEventType::trap && e2.trap.trapSpell == 71, "event 2 trap");
    require(e2.timeLimit == 200 && e2.soundDelay == 4, "event 2 TimeLimit & SoundDelay parsed");
    require(e2.trap.sound == std::string("boom.wav"), "event 2 trap sound routing");

    const auto& e3 = script.events[2];
    require(e3.type == ScenarioEventType::dialogue, "event 3 dialogue");
    require(e3.comment == "Hermes multiline\ncontinuation comment", "event 3 multiline comment");
    require(e3.dialogue.speech == std::string("First line of dialogue.\nSecond line of dialogue."),
            "event 3 multiline speech");
    require(e3.dialogue.speakerStatus == std::string("ALIVE_IN_BATTLE"), "speaker status normalized");
    require(e3.conditions.dependentCharacterStatus == std::string("ALIVE_IN_BATTLE"),
            "dependent status normalized");
    require(e3.dialogue.hermesWait == true, "Hermes Wait alias");
    require(e3.completeIds.size() == 1 && e3.completeIds[0] == 1, "event 3 Complete1");
    require(e3.incompleteIds.size() == 1 && e3.incompleteIds[0] == 9, "event 3 Incomplete1");

    require(script.events[3].type == ScenarioEventType::command &&
                script.events[3].command.rating == 5,
            "event 4 command rating routing");
    require(script.events[4].type == ScenarioEventType::diplomacy &&
                script.events[4].diplomacy.hostile == false,
            "event 5 diplomacy");
    require(script.events[5].type == ScenarioEventType::experience &&
                script.events[5].experience.experiencePoints == 250,
            "event 6 experience");
    require(script.events[6].type == ScenarioEventType::portal &&
                script.events[6].portal.portalCountdown == 100,
            "event 7 portal");
    require(script.events[7].type == ScenarioEventType::flag && script.events[7].flag.setFlag == 3 &&
                script.events[7].flag.clearFlag == 2 && script.events[7].conditions.flagClear == 2,
            "event 8 flag with ClearFlag and FlagClear");
    require(script.events[8].type == ScenarioEventType::none && script.events[8].allComplete == true,
            "event 9 NULL");

    // Verify typo diagnostics were emitted (Temporay, InitalMana, Comments, AILIVE_IN_BATTLE,
    // ALIVE_IN BATTLE, Hermes Wait) and zero unrecognized keys!
    std::size_t typoKeys = 0, typoEnums = 0, unrecognized = 0;
    for (const auto& d : script.diagnostics) {
        if (d.code == ScenarioDiagnosticCode::typoKeyAlias)
            ++typoKeys;
        else if (d.code == ScenarioDiagnosticCode::typoEnumAlias)
            ++typoEnums;
        else if (d.code == ScenarioDiagnosticCode::unrecognizedKey)
            ++unrecognized;
    }
    require(typoKeys == 4, "expected 4 typoKeyAlias diagnostics");
    require(typoEnums == 2, "expected 2 typoEnumAlias diagnostics");
    require(unrecognized == 0, "expected 0 unrecognized keys");

    // Dependencies should be completely clean.
    require(validateScenarioDependencies(script).empty(), "expected zero dependency issues");

    // EVT cross-check: supply 4 of the 5 locations (case-insensitive) and verify 1 unresolved.
    EvtAsset evt;
    auto addArea = [&](const char* name) {
        EvtArea a{};
        std::strncpy(reinterpret_cast<char*>(a.nameBytes.data()), name, a.nameBytes.size() - 1);
        evt.areas.push_back(a);
    };
    addArea("cf50 redcap1_1");
    addArea("CF50 Fireball Source");
    addArea("CF50 Hermes1");
    addArea("CF52 Bridge");

    const auto xref = crossCheckScenarioLocations(script, {evt});
    require(xref.totalRefs == 5, "expected 5 location refs");
    require(xref.resolvedRefs == 4, "expected 4 resolved location refs");
    require(xref.unresolved.size() == 1 && xref.unresolved[0].locationName == "CF54 PoP",
            "expected CF54 PoP unresolved");
}

void testShippedAnomaliesAndDependencyIssues() {
    const std::string sample =
        "[EVENT_1]\n"
        "Valid = NULL\n"
        "EventType = False\n"
        "Complete1 = 1\n"
        "Complete2 = 99\n"
        "Range =\n"
        "\n"
        "[EVENT_1]\n"
        "\n"
        "[EVENT_2]\n"
        "Valid = True\n"
        "EventType = UNKNOWN_KIND\n"
        "MysteryKey = 123\n";

    const auto decoded = decodeScenarioScript(toBytes(sample));
    require(std::holds_alternative<ScenarioScript>(decoded), "expected diagnostic parse");
    const auto& script = std::get<ScenarioScript>(decoded);
    require(script.events.size() == 3, "expected 3 event sections");
    require(!script.events[0].valid, "swapped EventType=False sets valid=false");
    require(!script.events[1].valid, "empty section sets valid=false");
    require(script.events[2].type == ScenarioEventType::unknown, "unknown event type");

    const auto hasDiag = [&](ScenarioDiagnosticCode code) {
        return std::any_of(script.diagnostics.begin(), script.diagnostics.end(),
                           [&](const ScenarioDiagnostic& d) { return d.code == code; });
    };
    require(hasDiag(ScenarioDiagnosticCode::swappedValidAndEventType), "expected swapped diag");
    require(hasDiag(ScenarioDiagnosticCode::emptyFieldValue), "expected emptyFieldValue diag");
    require(hasDiag(ScenarioDiagnosticCode::duplicateEventId), "expected duplicateEventId diag");
    require(hasDiag(ScenarioDiagnosticCode::emptyEventSection), "expected emptyEventSection diag");
    require(hasDiag(ScenarioDiagnosticCode::unknownEventType), "expected unknownEventType diag");
    require(hasDiag(ScenarioDiagnosticCode::unrecognizedKey), "expected unrecognizedKey diag");

    const auto depIssues = validateScenarioDependencies(script);
    require(depIssues.size() == 2, "expected 2 dependency issues");
    require(depIssues[0].selfReference && depIssues[0].referencedEventId == 1, "self-ref issue");
    require(!depIssues[1].selfReference && depIssues[1].referencedEventId == 99, "dangling issue");
}

void testStrictRefusals() {
    // NUL byte
    {
        std::vector<std::uint8_t> bytes{'[', 'E', 'V', 'E', 'N', 'T', '_', '1', ']', 0, '\n'};
        const auto res = decodeScenarioScript(bytes);
        require(std::holds_alternative<ScenarioError>(res) &&
                    std::get<ScenarioError>(res).code == ScenarioErrorCode::malformedData,
                "NUL byte must fail");
    }
    // Bad section header
    {
        const auto res = decodeScenarioScript(toBytes("[REGION1]\nValid = True\n"));
        require(std::holds_alternative<ScenarioError>(res) &&
                    std::get<ScenarioError>(res).code == ScenarioErrorCode::malformedData,
                "non-EVENT section must fail");
    }
    // Line outside section
    {
        const auto res = decodeScenarioScript(toBytes("Valid = True\n"));
        require(std::holds_alternative<ScenarioError>(res) &&
                    std::get<ScenarioError>(res).code == ScenarioErrorCode::malformedData,
                "line outside section must fail");
    }
    // Non-continuation line without '='
    {
        const auto res = decodeScenarioScript(toBytes("[EVENT_1]\nValid = True\ngarbage line\n"));
        require(std::holds_alternative<ScenarioError>(res) &&
                    std::get<ScenarioError>(res).code == ScenarioErrorCode::malformedData,
                "non-continuation line without '=' must fail");
    }
    // Event limit
    {
        ScenarioScriptLimits lim;
        lim.events = 1;
        const auto res = decodeScenarioScript(toBytes("[EVENT_1]\nValid=True\n[EVENT_2]\nValid=True\n"), lim);
        require(std::holds_alternative<ScenarioError>(res) &&
                    std::get<ScenarioError>(res).code == ScenarioErrorCode::limitExceeded,
                "event limit must fail");
    }
}

void testRealmCatalogAndMpsClassification() {
    const std::string realmCfg =
        "; Realm sample\n"
        "[REGION1] ; Forest\n"
        "  Name = The Forest of Pain.\n"
        "  Path = Realms\\Celtic\\Forest\n"
        "  SptitePath = Realms\\Celtic\\Forest\n"
        "  SectionPreFix = CFsec\n"
        "  MapSize = (4,4)\n"
        "  WaterLevel = 3\n"
        "  MaxRegionofPower = 2\n"
        "  MaxManaSprites = 4\n"
        "  ManaSpriteRegenRate = 5000\n"
        "  MaxWanderingCreatures = 88\n"
        "  CreatureDeployOffset_10 = -100\n"
        "  ArtefactDeployOffset_19 = +20\n"
        "  Army_0 = Cornelius ,0,X,E,E\n"
        "  Army_1 = Camulos   ,1,E,X,F,\n"
        "  Army_2 = Wandering ,3,E,F,X\n"
        "  WindDirection = NORTHEAST\n";

    const auto decoded = decodeRealmScenarioCatalog(toBytes(realmCfg));
    require(std::holds_alternative<RealmScenarioCatalog>(decoded), "realm catalog valid");
    const auto& cat = std::get<RealmScenarioCatalog>(decoded);
    require(cat.regions.size() == 1, "1 region");
    const auto& r = cat.regions[0];
    require(r.id == 1 && r.name == "The Forest of Pain.", "region name/id");
    require(r.spritePath == "Realms\\Celtic\\Forest", "SptitePath typo handled");
    require(r.columns == 4 && r.rows == 4, "MapSize parsed");
    require(r.waterLevel == 3 && r.maxRegionOfPower == 2 && r.maxWanderingCreatures == 88,
            "numeric fields parsed");
    require(r.armies.size() == 3, "3 armies");
    require(r.armies[0].name == "Cornelius" && r.armies[0].controlCode == 0 &&
                r.armies[0].relations.size() == 3 &&
                r.armies[0].relations[0] == ArmyRelation::self &&
                r.armies[0].relations[1] == ArmyRelation::enemy,
            "army 0 relations");
    require(r.armies[1].relations.size() == 3 && r.armies[1].relations[2] == ArmyRelation::friendly,
            "army 1 trailing comma handled");
    require(r.creatureDeployOffsets.size() == 1 && r.creatureDeployOffsets[0].first == 10 &&
                r.creatureDeployOffsets[0].second == -100,
            "creature deploy offset");
    require(r.artefactDeployOffsets.size() == 1 && r.artefactDeployOffsets[0].first == 19 &&
                r.artefactDeployOffsets[0].second == 20,
            "artefact deploy offset");
    require(cat.diagnostics.size() == 1 &&
                cat.diagnostics[0].code == ScenarioDiagnosticCode::typoKeyAlias,
            "SptitePath diagnostic recorded");

    // MPS classification & summary
    MpsAsset mps;
    mps.placements.push_back({{2, 3, 4}, MpsKind::friendlyWizard, {0, 100, 0, 0, 0, 0}});
    mps.placements.push_back({{8, 9, 4}, MpsKind::creature, {10, 50, 4, 20, 0, 1}});
    mps.placements.push_back({{12, 5, 4}, MpsKind::artifact, {19, 25, 1, 0, 0, 0}});
    mps.placements.push_back({{15, 15, 5}, static_cast<MpsKind>(6), {0, 100, 0, 0, 0, 0}});
    mps.placements.push_back({{1, 1, 1}, static_cast<MpsKind>(99), {7, 8, 9, 10, 0, 0}});

    const auto cCreature = classifyMpsPlacement(mps.placements[1]);
    require(cCreature.semanticKind == MpsSemanticKind::creature &&
                cCreature.creatureSpeciesId == 10 && cCreature.spawnChancePercent == 50 &&
                cCreature.armyOrGroupHint == 4 && cCreature.wanderRadiusHint == 20 &&
                cCreature.flag5 == 1,
            "creature classification");

    const auto cPop = classifyMpsPlacement(mps.placements[3]);
    require(cPop.semanticKind == MpsSemanticKind::placeOfPower &&
                std::string(mpsSemanticKindName(cPop.semanticKind)) == "place_of_power" &&
                cPop.spawnChancePercent == 100,
            "place of power classification");

    const auto summary = summarizeMpsAsset(mps);
    require(summary.totalRecords == 5 && summary.friendlyWizards == 1 && summary.creatures == 1 &&
                summary.artifacts == 1 && summary.placesOfPower == 1 &&
                summary.unknownKindRecords == 1,
            "MPS summary counts");
    require(summary.distinctCreatureIds.size() == 1 && summary.distinctCreatureIds[0] == 10,
            "distinct creature IDs");
    require(summary.distinctArtifactIds.size() == 1 && summary.distinctArtifactIds[0] == 19,
            "distinct artifact IDs");
    require(summary.hasBounds && summary.minPosition[0] == 1 && summary.maxPosition[0] == 15,
            "MPS bounds");
}

void testInstalledCorpus(const std::filesystem::path& installRoot) {
    auto configured = AssetStore::create(installRoot);
    require(std::holds_alternative<AssetStore>(configured), "open installed AssetStore");
    auto store = std::get<AssetStore>(std::move(configured));

    const auto realmsRoot = installRoot / "Realms";
    require(std::filesystem::is_directory(realmsRoot), "Realms directory exists");

    std::vector<EvtAsset> allEvts;
    std::size_t mpsFiles = 0, mpsRecords = 0, mpsPop = 0;
    std::size_t evtFiles = 0, evtAreas = 0;
    std::size_t scriptFiles = 0, totalEvents = 0, unrecognizedKeys = 0;
    std::vector<std::string> scriptPaths;

    for (const auto& entry : std::filesystem::recursive_directory_iterator(realmsRoot)) {
        if (!entry.is_regular_file())
            continue;
        const auto rel = std::filesystem::relative(entry.path(), installRoot).generic_string();
        std::string ext = entry.path().extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(),
                       [](unsigned char c) { return char(std::tolower(c)); });
        std::string fname = entry.path().filename().string();
        std::transform(fname.begin(), fname.end(), fname.begin(),
                       [](unsigned char c) { return char(std::tolower(c)); });

        if (ext == ".mps") {
            ++mpsFiles;
            auto opened = store.open(rel);
            require(std::holds_alternative<std::unique_ptr<AssetFile>>(opened), "open mps");
            auto decoded = loadMps(*std::get<std::unique_ptr<AssetFile>>(opened));
            require(std::holds_alternative<MpsAsset>(decoded), "decode mps");
            const auto summary = summarizeMpsAsset(std::get<MpsAsset>(decoded));
            mpsRecords += summary.totalRecords;
            mpsPop += summary.placesOfPower;
            require(summary.unknownKindRecords == 0, "installed mps has no unknown kinds > 6");
        } else if (ext == ".evt") {
            ++evtFiles;
            auto opened = store.open(rel);
            require(std::holds_alternative<std::unique_ptr<AssetFile>>(opened), "open evt");
            auto decoded = loadEvt(*std::get<std::unique_ptr<AssetFile>>(opened));
            require(std::holds_alternative<EvtAsset>(decoded), "decode evt");
            auto evt = std::get<EvtAsset>(std::move(decoded));
            evtAreas += evt.areas.size();
            allEvts.push_back(std::move(evt));
        } else if (ext == ".cfg" && fname.find("script") != std::string::npos) {
            scriptPaths.push_back(rel);
        }
    }

    require(mpsFiles == 683 && mpsRecords == 9464 && mpsPop == 3301,
            "installed MPS corpus counts");
    require(evtFiles == 685 && evtAreas == 2020, "installed EVT corpus counts");

    std::size_t totalLocRefs = 0, resolvedLocRefs = 0;
    for (const auto& rel : scriptPaths) {
        ++scriptFiles;
        auto opened = store.open(rel);
        require(std::holds_alternative<std::unique_ptr<AssetFile>>(opened), "open script");
        auto decoded = loadScenarioScript(*std::get<std::unique_ptr<AssetFile>>(opened));
        require(std::holds_alternative<ScenarioScript>(decoded), "decode installed script");
        const auto& script = std::get<ScenarioScript>(decoded);
        totalEvents += script.events.size();
        for (const auto& d : script.diagnostics) {
            if (d.code == ScenarioDiagnosticCode::unrecognizedKey)
                ++unrecognizedKeys;
        }
        const auto xref = crossCheckScenarioLocations(script, allEvts);
        totalLocRefs += xref.totalRefs;
        resolvedLocRefs += xref.resolvedRefs;
    }

    require(scriptFiles == 60 && totalEvents == 4055, "installed script corpus counts");
    require(unrecognizedKeys == 0, "every installed script key is recognized");
    // INTENTIONAL NATIVE FIX (RBF-12): remapping MedievalScript14 EVENT_114
    // (MV26 Door Trigger 1 / MV26 Door 1 -> MV26 Door Trigger / MV26 Door)
    // raises resolved EVT location refs from 2612 (v1.000) to 2614.
    require(totalLocRefs == 2624 && resolvedLocRefs == 2614,
            "installed EVT cross-reference counts (native RBF-12 fixed)");

    // Verify RBF-09, RBF-10, RBF-11, RBF-12 on installed scripts in both native
    // default mode and strictPe32V1000Data=true oracle parity mode.
    auto loadInstalledScript = [&](const char* rel, bool strict) {
        auto opened = store.open(rel);
        require(std::holds_alternative<std::unique_ptr<AssetFile>>(opened), "open script");
        auto decoded = loadScenarioScript(*std::get<std::unique_ptr<AssetFile>>(opened), {}, strict);
        require(std::holds_alternative<ScenarioScript>(decoded), "decode script");
        return std::get<ScenarioScript>(std::move(decoded));
    };
    auto findEv = [](const ScenarioScript& s, std::uint32_t id) -> const ScenarioEvent& {
        for (const auto& ev : s.events) {
            if (ev.id == id)
                return ev;
        }
        throw std::runtime_error("missing expected event id");
    };

    // RBF-09: Dinas Emrys MedievalScript16 Lucan -> UndeadLucan (preserving Portrait/SpeakerName)
    {
        const auto fixed = loadInstalledScript("Realms/Medieval/MedievalScript16.CFG", false);
        const auto strict = loadInstalledScript("Realms/Medieval/MedievalScript16.CFG", true);
        require(findEv(fixed, 73).deployment.deployedCharacter == std::string("UndeadLucan") &&
                    findEv(fixed, 73).deployment.deployedArmy == std::string("UndeadLucan") &&
                    findEv(fixed, 74).diplomacy.diplomacyArmy == std::string("UndeadLucan") &&
                    findEv(fixed, 76).dialogue.speakingCharacter == std::string("UndeadLucan") &&
                    findEv(fixed, 76).dialogue.portrait == std::string("Lucan") &&
                    findEv(fixed, 76).dialogue.speakerName == std::string("Lucan") &&
                    findEv(fixed, 113).conditions.dependentCharacter == std::string("UndeadLucan") &&
                    findEv(fixed, 113).dialogue.speakingCharacter == std::string("UndeadLucan") &&
                    findEv(fixed, 120).diplomacy.diplomacyArmy == std::string("UndeadLucan") &&
                    findEv(fixed, 130).dialogue.speakingCharacter == std::string("UndeadLucan") &&
                    findEv(fixed, 134).diplomacy.diplomacyArmy == std::string("UndeadLucan"),
                "RBF-09 native default applies SP1 UndeadLucan rename to MedievalScript16");
        require(findEv(strict, 73).deployment.deployedCharacter == std::string("Lucan") &&
                    findEv(strict, 120).diplomacy.diplomacyArmy == std::string("Lucan"),
                "RBF-09 strictPe32V1000Data preserves unpatched v1.000 Lucan");
    }

    // RBF-10 & RBF-11: Carbonek MedievalScript8 Ariadne Temporary=True, Lucan preserved,
    // Overlord death portal EVENT_84 RangeFromCharacter=0.
    {
        const auto fixed = loadInstalledScript("Realms/Medieval/MedievalScript8.CFG", false);
        const auto strict = loadInstalledScript("Realms/Medieval/MedievalScript8.CFG", true);
        require(findEv(fixed, 1).deployment.temporary == true,
                "RBF-10 MedievalScript8 EVENT_1 Ariadne marked Temporary=True");
        require(!findEv(fixed, 2).deployment.temporary.has_value(),
                "RBF-10 MedievalScript8 EVENT_2 Lucan kept non-temporary for story death");
        require(findEv(fixed, 84).conditions.rangeFromCharacter == std::string("0"),
                "RBF-11 MedievalScript8 EVENT_84 portal RangeFromCharacter=0");
        require(!findEv(strict, 1).deployment.temporary.has_value() &&
                    findEv(strict, 84).conditions.rangeFromCharacter == std::string("10"),
                "RBF-10/11 strictPe32V1000Data preserves v1.000 MedievalScript8");
    }

    // RBF-10: GreekScript11, MedievalScript1/6/9/14/15 Temporary=True + MedievalScript14 EVENT_88 preserved
    {
        const auto g11 = loadInstalledScript("Realms/Greek/GreekScript11.CFG", false);
        require(findEv(g11, 1).deployment.temporary == true &&
                    findEv(g11, 2).deployment.temporary == true,
                "RBF-10 GreekScript11 Lucan & Ariadne Temporary=True");
        const auto m6 = loadInstalledScript("Realms/Medieval/MedievalScript6.CFG", false);
        require(findEv(m6, 1).deployment.temporary == true,
                "RBF-10 MedievalScript6 Ariadne Temporary=True");
        const auto m9 = loadInstalledScript("Realms/Medieval/MedievalScript9.CFG", false);
        require(findEv(m9, 1).deployment.temporary == true &&
                    findEv(m9, 2).deployment.temporary == true &&
                    findEv(m9, 29).deployment.temporary == true,
                "RBF-10 MedievalScript9 Ariadne EVENT_1/2/29 Temporary=True");
    }

    // RBF-10 & RBF-12: Carleon MedievalScript14 Temporary=True + MV26 Door EVT remap
    {
        const auto fixed = loadInstalledScript("Realms/Medieval/MedievalScript14.CFG", false);
        const auto strict = loadInstalledScript("Realms/Medieval/MedievalScript14.CFG", true);
        require(findEv(fixed, 1).deployment.temporary == true &&
                    findEv(fixed, 2).deployment.temporary == true &&
                    findEv(fixed, 5).deployment.temporary == true &&
                    findEv(fixed, 59).deployment.temporary == true &&
                    !findEv(fixed, 88).deployment.temporary.has_value(),
                "RBF-10 MedievalScript14 Ariadne Temporary=True while EVENT_88 kill preserved");
        require(findEv(fixed, 114).conditions.dependentLocation == std::string("MV26 Door Trigger") &&
                    findEv(fixed, 114).trap.trapTargetLocation == std::string("MV26 Door") &&
                    !findEv(fixed, 115).valid,
                "RBF-12 MedievalScript14 EVENT_114 remapped to MV26 Door EVT names & EVENT_115 disabled");
        require(findEv(strict, 114).conditions.dependentLocation == std::string("MV26 Door Trigger 1") &&
                    findEv(strict, 114).trap.trapTargetLocation == std::string("MV26 Door 1") &&
                    findEv(strict, 115).valid,
                "RBF-12 strictPe32V1000Data preserves v1.000 MV26 Door refs");
        const auto strictXref = crossCheckScenarioLocations(strict, allEvts);
        const auto fixedXref = crossCheckScenarioLocations(fixed, allEvts);
        require(fixedXref.resolvedRefs == strictXref.resolvedRefs + 2,
                "RBF-12 fixes 2 unresolved MV26 Door EVT refs in MedievalScript14");
    }

    // RBF-15: GreekScript3 (The Elysian Fields) EVENT_32 chained to Death Portal EVENT_33
    {
        const auto fixed = loadInstalledScript("Realms/Greek/GreekScript3.CFG", false);
        const auto strict = loadInstalledScript("Realms/Greek/GreekScript3.CFG", true);
        const auto& fixedE32 = findEv(fixed, 32);
        const auto& strictE32 = findEv(strict, 32);
        require(fixedE32.completeIds.size() == 1 && fixedE32.completeIds[0] == 33u,
                "RBF-15 GreekScript3 EVENT_32 chained to Death Portal EVENT_33");
        require(strictE32.completeIds.empty(),
                "RBF-15 strictPe32V1000Data preserves unchained GreekScript3 EVENT_32");
    }

    const char* realmCfgs[] = {
        "Realms/Celtic/Celtic.cfg",
        "Realms/Greek/Greek.cfg",
        "Realms/Medieval/Medieval.cfg",
        "Realms/Multiplayer/Multiplayer.cfg",
    };
    std::size_t totalRegions = 0;
    std::size_t totalArmies = 0;
    for (const char* rel : realmCfgs) {
        auto opened = store.open(rel);
        require(std::holds_alternative<std::unique_ptr<AssetFile>>(opened), "open realm cfg");
        auto decoded = loadRealmScenarioCatalog(*std::get<std::unique_ptr<AssetFile>>(opened));
        require(std::holds_alternative<RealmScenarioCatalog>(decoded), "decode realm cfg");
        const auto& cat = std::get<RealmScenarioCatalog>(decoded);
        for (const auto& d : cat.diagnostics)
            require(d.code != ScenarioDiagnosticCode::malformedFieldValue,
                    "installed realm cfg has no malformed field values");
        totalRegions += cat.regions.size();
        for (const auto& r : cat.regions)
            totalArmies += r.armies.size();
    }
    require(totalRegions == 85 && totalArmies == 203, "installed realm catalog counts");

    // RBF-09: Medieval.cfg REGION16 Army_3 Lucan -> UndeadLucan (strictPe32V1000Data preserves Lucan)
    {
        auto openMed = store.open("Realms/Medieval/Medieval.cfg");
        require(std::holds_alternative<std::unique_ptr<AssetFile>>(openMed), "open Medieval.cfg");
        const auto fixedMed = std::get<RealmScenarioCatalog>(
            loadRealmScenarioCatalog(*std::get<std::unique_ptr<AssetFile>>(openMed), {}, false));
        auto openMed2 = store.open("Realms/Medieval/Medieval.cfg");
        const auto strictMed = std::get<RealmScenarioCatalog>(
            loadRealmScenarioCatalog(*std::get<std::unique_ptr<AssetFile>>(openMed2), {}, true));
        auto army3Name = [](const RealmScenarioCatalog& c) -> std::string {
            for (const auto& r : c.regions) {
                if (r.id == 16) {
                    for (const auto& a : r.armies) {
                        if (a.index == 3)
                            return a.name;
                    }
                }
            }
            return {};
        };
        require(army3Name(fixedMed) == "UndeadLucan",
                "RBF-09 Medieval.cfg REGION16 Army_3 normalized to UndeadLucan");
        require(army3Name(strictMed) == "Lucan",
                "RBF-09 strictPe32V1000Data preserves v1.000 Medieval.cfg REGION16 Army_3=Lucan");
    }
}

void testPe32ValidateEvent00560eb0() {
    // G01 (0x00560ecd): empty script exits cleanly with 0 issues.
    ScenarioScript empty{};
    require(validatePe32ScenarioEvents(empty).empty(), "0x00560ecd empty script has 0 issues");

    // Exercise G02..G08 + 0x0055a94f missing-ID gap check in one synthetic script.
    // Note: Chaos.exe parses Valid with case-sensitive strstr("True").
    const std::string badEvt =
        "[EVENT_1]\nValid=True\nEventType=DEPLOYMENT\nDeployedCharacter=Gareth\nDeploymentType=LOCATION\n"
        "[EVENT_2]\nValid=False\nEventType=BOGUS\n" // G02: invalid event skipped
        // Event 3 intentionally omitted -> 0x0055a94f missing-ID gap!
        "[EVENT_4]\nValid=True\nEventType=BOGUS_TYPE\n" // G03: noValidEventType
        "[EVENT_5]\nValid=True\nEventType=COMMAND\nDestinationType=WARPZONE\n" // G04: invalidDestinationType
        "[EVENT_6]\nValid=True\nEventType=DIALOGUE\nDisembodied=True\nScrollType=0\n" // G05: disembodiedScrollTypeNotSet
        "[EVENT_7]\nValid=True\nEventType=DEPLOYMENT\nDeploymentType=CHARACTER\nDeployNextToCharacter=GhostGuy\n" // G06: undeployedCharacterRef
        "[EVENT_8]\nValid=True\nEventType=TRAP\nTrapTarget=4\n" // G07: invalidTrapTarget (3..5 invalid)
        "[EVENT_9]\nValid=True\nEventType=FLAG\nSetFlag=1\nComplete1=2\nComplete2=99\n"; // G08: danglingDependency (2 invalid, 99 missing)

    const auto decoded = decodeScenarioScript(toBytes(badEvt));
    require(std::holds_alternative<ScenarioScript>(decoded), "decode synthetic validation script");
    const auto issues = validatePe32ScenarioEvents(std::get<ScenarioScript>(decoded), true);
    auto hasCode = [&](Pe32EventValidationCode code, std::uint32_t id) {
        for (const auto& is : issues) {
            if (is.code == code && is.eventId == id)
                return true;
        }
        return false;
    };
    require(hasCode(Pe32EventValidationCode::missingEventIdGap, 3u),
            "0x0055a94f missing Event 3 gap detected");
    require(!hasCode(Pe32EventValidationCode::noValidEventType, 2u),
            "0x00560ede invalid Event 2 skipped");
    require(hasCode(Pe32EventValidationCode::noValidEventType, 4u),
            "0x00560f65 unknown EventType flagged");
    require(hasCode(Pe32EventValidationCode::invalidDestinationType, 5u),
            "0x005611c1 invalid COMMAND DestinationType flagged");
    require(hasCode(Pe32EventValidationCode::disembodiedScrollTypeNotSet, 6u),
            "0x00561e29 disembodied dialogue with ScrollType=0 flagged");
    require(hasCode(Pe32EventValidationCode::undeployedCharacterRef, 7u),
            "0x005620e1 undeployed DeployNextToCharacter flagged");
    require(hasCode(Pe32EventValidationCode::invalidTrapTarget, 8u),
            "0x005626c9 invalid TRAP TrapTarget=4 flagged");
    require(hasCode(Pe32EventValidationCode::danglingDependency, 9u),
            "0x005638f2 dangling/invalid Complete dependency flagged");
}

} // namespace

int main(int argc, char** argv) try {
    testAllEventTypesAndContinuations();
    testShippedAnomaliesAndDependencyIssues();
    testStrictRefusals();
    testRealmCatalogAndMpsClassification();
    testPe32ValidateEvent00560eb0();
    if (argc >= 2)
        testInstalledCorpus(argv[1]);
    std::cout << "scenario-script-loader-test: all checks passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "scenario-script-loader-test failed: " << error.what() << '\n';
    return 1;
}
