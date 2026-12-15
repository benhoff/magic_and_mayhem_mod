#include "multiplayer_catalog.hpp"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unistd.h>
#include <vector>

namespace {
using namespace mnm::assets;
namespace fs = std::filesystem;

void require(bool cond, const char* msg) {
    if (!cond)
        throw std::runtime_error(msg);
}

std::vector<std::uint8_t> toBytes(const std::string& text) {
    return std::vector<std::uint8_t>(text.begin(), text.end());
}

void writeFile(const fs::path& path, const std::vector<std::uint8_t>& bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    require(out.good(), "open synthetic fixture file for write");
    if (!bytes.empty())
        out.write(reinterpret_cast<const char*>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
    require(out.good(), "write synthetic fixture bytes");
}

void writeText(const fs::path& path, const std::string& text) {
    writeFile(path, toBytes(text));
}

// Build a valid version-1 binary EVT asset containing the given named areas.
std::vector<std::uint8_t> buildSyntheticEvt(const std::vector<std::string>& areaNames) {
    std::vector<std::uint8_t> out;
    auto putU32 = [&](std::uint32_t v) {
        out.push_back(static_cast<std::uint8_t>(v & 0xffu));
        out.push_back(static_cast<std::uint8_t>((v >> 8u) & 0xffu));
        out.push_back(static_cast<std::uint8_t>((v >> 16u) & 0xffu));
        out.push_back(static_cast<std::uint8_t>((v >> 24u) & 0xffu));
    };
    const std::uint32_t count = static_cast<std::uint32_t>(areaNames.size());
    putU32(0x00545645u);       // "EVT\0" signature
    putU32(16u + count * 72u); // headerSizeWord
    putU32(1u);                // version
    putU32(count);             // record count
    for (const auto& name : areaNames) {
        for (int i = 0; i < 6; ++i)
            putU32(static_cast<std::uint32_t>(i));
        std::array<std::uint8_t, 48> buf{};
        const std::size_t n = std::min<std::size_t>(name.size(), 47u);
        std::memcpy(buf.data(), name.data(), n);
        out.insert(out.end(), buf.begin(), buf.end());
    }
    return out;
}

struct TempDirGuard {
    fs::path path;
    explicit TempDirGuard(const char* tag) {
        path = fs::temp_directory_path() /
               (std::string("mnm-mp-catalog-") + tag + "-" + std::to_string(getpid()));
        fs::remove_all(path);
        fs::create_directories(path);
    }
    ~TempDirGuard() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

void testRegionNamesDecoderAndHelpers() {
    const std::string valid = "\xEF\xBB\xBF" "Celtic Forest One (small)\r\n\n  The Arena (small)  \r\n";
    auto ok = decodeRegionNamesList(toBytes(valid));
    require(std::holds_alternative<std::vector<std::string>>(ok), "decode valid names");
    const auto& names = std::get<std::vector<std::string>>(ok);
    require(names.size() == 2 && names[0] == "Celtic Forest One (small)" &&
                names[1] == "The Arena (small)",
            "trimmed BOM/CRLF names mismatch");

    auto empty = decodeRegionNamesList(toBytes("   \r\n\t\n"));
    require(std::holds_alternative<ScenarioError>(empty) &&
                std::get<ScenarioError>(empty).code == ScenarioErrorCode::malformedData,
            "empty names rejected");

    std::vector<std::uint8_t> withNul = toBytes("One\nTwo");
    withNul[3] = 0u;
    auto nulRes = decodeRegionNamesList(withNul);
    require(std::holds_alternative<ScenarioError>(nulRes) &&
                std::get<ScenarioError>(nulRes).code == ScenarioErrorCode::malformedData,
            "NUL byte in names rejected");

    auto tooBig = decodeRegionNamesList(toBytes("Alpha\nBeta"), 4u);
    require(std::holds_alternative<ScenarioError>(tooBig) &&
                std::get<ScenarioError>(tooBig).code == ScenarioErrorCode::limitExceeded,
            "oversized names rejected");

    require(classifySkirmishRealmTheme("Realms\\Celtic\\Forest") == SkirmishRealmTheme::celtic,
            "classify Celtic");
    require(classifySkirmishRealmTheme("/Realms/Greek/Labyrinth/") == SkirmishRealmTheme::greek,
            "classify Greek");
    require(classifySkirmishRealmTheme("Medieval\\Camelot") == SkirmishRealmTheme::medieval,
            "classify Medieval");
    require(classifySkirmishRealmTheme("Other/Zone") == SkirmishRealmTheme::unknown,
            "classify Unknown");
    require(skirmishSectionAssetPath("Realms\\Greek\\Village\\", "GVsec", 2u, "map") ==
                "Realms/Greek/Village/GVsec02.map",
            "section path formatting");
    require(skirmishSectionAssetPath("Realms/Greek/Village", "GVsec", 62u, ".evt") ==
                "Realms/Greek/Village/GVsec62.evt",
            "section path formatting with dot extension");
}

void testSyntheticCatalogEndToEndAndNegativeControls() {
    TempDirGuard tmp("synthetic");
    const fs::path root = tmp.path;

    writeText(
        root / "Realms/Multiplayer/Multiplayer.cfg",
        "[REGION1]\n"
        "  Name = Celtic Forest (small)\n"
        "  Path = Realms\\Celtic\\Forest\n"
        "  SpritePath = Realms\\Celtic\\Forest\n"
        "  SectionPreFix = CFsec\n"
        "  MapSize = (4,4)\n"
        "  Specific = (01,0,0,0)\n"
        "  Random = (10_2)\n"
        "  WaterLevel = 3\n"
        "  MaxRegionofPower = 1\n"
        "  MaxManaSprites = 0\n"
        "  WindDirection = NORTH\n"
        "\n"
        "[REGION2]\n"
        "  Name = The Labyrinth (large)\n"
        "  Path = Realms\\Greek\\Delphi\n"
        "  SpritPath = Realms\\Greek\\Village\n"
        "  SectionPreFix = GVsec\n"
        "  MapSize = (5,5)\n"
        "  Specific = (03,0,1,0)\n"
        "  Random = (10_1)\n"
        "  WaterLevel = 5\n"
        "  MaxRegionofPower = 4\n"
        "  MaxManaSprites = 5\n"
        "  WindDirection = EAST\n");

    writeText(root / "Realms/Multiplayer/MultiplayerregionNames.txt",
              "Celtic Forest One (small)\n"
              "Greek Labyrinth Display (large)\n");

    writeText(
        root / "Realms/Multiplayer/Training.cfg",
        "[REGION1]\n"
        "  Name = Celtic Forest (small)\n"
        "  Path = Realms\\Celtic\\Forest\n"
        "  SpritePath = Realms\\Celtic\\Forest\n"
        "  SectionPreFix = CFsec\n"
        "  MapSize = (4,4)\n"
        "  MaxRegionofPower = 5\n"
        "  MaxManaSprites = 8\n"
        "  ManaSpriteRegenRate = 2000\n");

    writeText(
        root / "Realms/Multiplayer/MultiplayerScript2.CFG",
        "[EVENT_1]\n"
        "COMMENT = Open arena door\n"
        "Valid = True\n"
        "EventType = TRAP\n"
        "NumberOfActions = 1\n"
        "TrapTargetLocation = GV03 Arena Door\n"
        "TrapTarget = LOCATION\n"
        "TerrainEvent = DESTRUCTION\n"
        "\n"
        "[EVENT_2]\n"
        "COMMENT = Raise bridge\n"
        "Valid = True\n"
        "EventType = TRAP\n"
        "NumberOfActions = 1\n"
        "TrapTargetLocation = GV03 Pit Bridge\n"
        "TrapTarget = LOCATION\n"
        "TerrainEvent = CREATION\n"
        "CreatedTerrain = 1334\n");

    // Populate terrain & section assets (including Path vs SpritePath split for REGION2).
    for (const char* dir : {"Realms/Celtic/Forest", "Realms/Greek/Village"}) {
        writeText(root / dir / "Terrain.spr", "spr");
        writeText(root / dir / "Terrain.ttd", "ttd");
        writeText(root / dir / "terrain.ani", "ani");
    }
    writeText(root / "Realms/Celtic/Forest/CFsec01.map", "m");
    writeText(root / "Realms/Celtic/Forest/CFsec01.mps", "p");
    writeText(root / "Realms/Celtic/Forest/CFsec10.map", "m");
    writeText(root / "Realms/Celtic/Forest/CFsec10.mps", "p");
    // REGION2 Specific 03 lives in Path (Delphi), Random 10 lives in SpritePath (Village).
    writeText(root / "Realms/Greek/Delphi/GVsec03.map", "m");
    writeText(root / "Realms/Greek/Delphi/GVsec03.mps", "p");
    writeFile(root / "Realms/Greek/Delphi/GVsec03.evt",
              buildSyntheticEvt({"GV03 Arena Door", "GV03 Pit Bridge"}));
    writeText(root / "Realms/Greek/Village/GVsec10.map", "m");
    writeText(root / "Realms/Greek/Village/GVsec10.mps", "p");

    auto storeRes = AssetStore::create(root);
    require(std::holds_alternative<AssetStore>(storeRes), "create synthetic AssetStore");
    const auto& store = std::get<AssetStore>(storeRes);

    MultiplayerCatalogOptions opts;
    opts.crossCheckEvt = true;
    auto loaded = loadMultiplayerCatalog(store, opts);
    require(std::holds_alternative<MultiplayerCatalog>(loaded), "load synthetic catalog");
    const auto& cat = std::get<MultiplayerCatalog>(loaded);

    require(cat.maps.size() == 2 && cat.trainingRegionCount == 1 && cat.scriptCount == 1 &&
                cat.totalScriptEvents == 2,
            "synthetic catalog counts mismatch");

    const auto* r1 = findSkirmishMapById(cat, 1u);
    require(r1 != nullptr && r1->displayName == "Celtic Forest One (small)" &&
                r1->cfgName == "Celtic Forest (small)" &&
                r1->realmTheme == SkirmishRealmTheme::celtic &&
                r1->sizeClass == SkirmishMapSizeClass::small && r1->hasTerrainAssets &&
                r1->verifiedSectionCount == 2 && r1->missingSectionAssets == 0 &&
                r1->metadata.maxRegionOfPower == 1 && r1->trainingTuning.has_value() &&
                r1->trainingTuning->maxRegionOfPower == 5 &&
                r1->trainingTuning->maxManaSprites == 8 && !r1->script.has_value(),
            "synthetic REGION1 fields mismatch");

    const auto* r2 = findSkirmishMapByName(cat, "greek labyrinth display (large)");
    require(r2 != nullptr && r2->id == 2u && r2->realmTheme == SkirmishRealmTheme::greek &&
                r2->sizeClass == SkirmishMapSizeClass::large &&
                r2->path == "Realms/Greek/Delphi" && r2->spritePath == "Realms/Greek/Village" &&
                r2->hasTerrainAssets && r2->verifiedSectionCount == 2 &&
                r2->missingSectionAssets == 0 && r2->script.has_value(),
            "synthetic REGION2 fields / SpritPath typo / Path+SpritePath fallback mismatch");
    require(r2->script->trapEventCount == 2 && r2->script->destructionEventCount == 1 &&
                r2->script->creationEventCount == 1 && r2->script->targetLocations.size() == 2 &&
                r2->script->evtCrossCheck.has_value() &&
                r2->script->evtCrossCheck->totalRefs == 2 &&
                r2->script->evtCrossCheck->resolvedRefs == 2 &&
                r2->script->evtCrossCheck->unresolved.empty(),
            "synthetic REGION2 script summary and EVT cross-check mismatch");

    require(findSkirmishMapByName(cat, "The Labyrinth (large)") == r2,
            "lookup by cfgName fallback");
    require(filterSkirmishMaps(cat, SkirmishRealmTheme::greek).size() == 1, "filter Greek");
    require(filterSkirmishMaps(cat, std::nullopt, SkirmishMapSizeClass::large).size() == 1,
            "filter large");
    require(filterSkirmishMaps(cat, std::nullopt, std::nullopt, true).size() == 1,
            "filter scriptedOnly");

    // Negative control: corrupt MultiplayerregionNames.txt with NUL byte fails closed.
    writeFile(root / "Realms/Multiplayer/MultiplayerregionNames.txt", {'A', 0u, 'B'});
    auto badNames = loadMultiplayerCatalog(store, opts);
    require(std::holds_alternative<ScenarioError>(badNames),
            "corrupt MultiplayerregionNames.txt must fail closed");

    // Fallback when MultiplayerregionNames.txt is removed: succeeds with diagnostic & cfgName.
    fs::remove(root / "Realms/Multiplayer/MultiplayerregionNames.txt");
    auto noNames = loadMultiplayerCatalog(store, opts);
    require(std::holds_alternative<MultiplayerCatalog>(noNames),
            "missing optional MultiplayerregionNames.txt should fall back to cfgName");
    const auto& noNamesCat = std::get<MultiplayerCatalog>(noNames);
    require(noNamesCat.maps[0].displayName == "Celtic Forest (small)",
            "fallback displayName should match cfgName");

    // Negative control: missing Multiplayer.cfg fails closed.
    fs::remove(root / "Realms/Multiplayer/Multiplayer.cfg");
    auto missingCfg = loadMultiplayerCatalog(store, opts);
    require(std::holds_alternative<ScenarioError>(missingCfg) &&
                std::get<ScenarioError>(missingCfg).code == ScenarioErrorCode::assetInput,
            "missing Multiplayer.cfg must return assetInput error");
}

void testInstalledMultiplayerCatalog(const fs::path& installRoot) {
    auto storeRes = AssetStore::create(installRoot);
    require(std::holds_alternative<AssetStore>(storeRes), "open installed AssetStore");
    const auto& store = std::get<AssetStore>(storeRes);

    MultiplayerCatalogOptions opts;
    opts.loadRegionNames = true;
    opts.loadTraining = true;
    opts.loadScripts = true;
    opts.verifySectionAssets = true;
    opts.crossCheckEvt = true;

    auto loaded = loadMultiplayerCatalog(store, opts);
    if (auto* err = std::get_if<ScenarioError>(&loaded))
        throw std::runtime_error("installed loadMultiplayerCatalog failed: " + err->detail);
    const auto& cat = std::get<MultiplayerCatalog>(loaded);

    require(cat.maps.size() == 45, "expected all 45 installed Multiplayer.cfg regions");
    require(cat.rawRegionNames.size() == 45,
            "expected all 45 installed MultiplayerregionNames.txt display names");
    require(cat.trainingRegionCount == 45, "expected all 45 installed Training.cfg regions");
    require(cat.scriptCount == 23, "expected all 23 installed MultiplayerScript*.CFG files");
    require(cat.totalScriptEvents == 170, "expected 170 total MultiplayerScript events");

    for (const auto& d : cat.diagnostics) {
        require(d.code != ScenarioDiagnosticCode::malformedFieldValue &&
                    d.code != ScenarioDiagnosticCode::unrecognizedKey &&
                    d.code != ScenarioDiagnosticCode::unknownEventType,
                "installed Multiplayer corpus must have zero malformed/unrecognized diagnostics");
    }

    std::size_t totalEvtRefs = 0;
    std::size_t resolvedEvtRefs = 0;
    std::size_t totalTrapEvents = 0;
    std::size_t totalEmptyStubEvents = 0;
    for (std::size_t i = 0; i < cat.maps.size(); ++i) {
        const auto& m = cat.maps[i];
        require(m.id == static_cast<std::uint32_t>(i + 1u), "contiguous region IDs 1..45");
        require(!m.displayName.empty() && !m.cfgName.empty(), "non-empty map names");
        require(m.realmTheme != SkirmishRealmTheme::unknown,
                "every installed skirmish map must classify into Celtic/Greek/Medieval");
        require(m.columns >= 4 && m.columns <= 5 && m.rows >= 4 && m.rows <= 5,
                "expected 4x4 or 5x5 skirmish grid");
        require(m.hasTerrainAssets, "every installed skirmish map must have terrain assets");
        require(m.verifiedSectionCount > 0, "every installed skirmish map must resolve sections");
        require(m.trainingTuning.has_value(), "every installed skirmish map has Training.cfg row");
        if (m.script) {
            require(m.script->trapEventCount > 0,
                    "every installed MultiplayerScript must have at least one TRAP event");
            for (const auto& ev : m.script->script.events) {
                if (ev.type == ScenarioEventType::trap) {
                    ++totalTrapEvents;
                } else {
                    // Shipped 1998 MultiplayerScript10 [EVENT_2] and MultiplayerScript32 [EVENT_4]
                    // contain empty trailing stub sections with no EventType key.
                    require(ev.type == ScenarioEventType::none && ev.rawEventType.empty(),
                            "non-TRAP MultiplayerScript event must be an empty trailing stub");
                    ++totalEmptyStubEvents;
                }
            }
            require(m.script->dependencyIssues.empty(),
                    "installed MultiplayerScript files have no broken event dependencies");
            require(m.script->evtCrossCheck.has_value(), "EVT cross-check present");
            totalEvtRefs += m.script->evtCrossCheck->totalRefs;
            resolvedEvtRefs += m.script->evtCrossCheck->resolvedRefs;
        }
    }
    require(totalTrapEvents == 168 && totalEmptyStubEvents == 2,
            "expected 168 TRAP events and 2 trailing empty stub sections across installed scripts");
    require(totalEvtRefs > 0 && resolvedEvtRefs > 0,
            "expected positive EVT location cross-check hits across MultiplayerScript files");

    // Spot-check notable installed skirmish maps & tuning differences.
    const auto* r1 = findSkirmishMapById(cat, 1u);
    require(r1 && r1->displayName == "Celtic Forest One (small)" &&
                r1->metadata.maxRegionOfPower == 1 && r1->trainingTuning->maxRegionOfPower == 5,
            "REGION1 Multiplayer vs Training tuning mismatch");

    const auto* r11 = findSkirmishMapByName(cat, "Joyous Garde (large)");
    require(r11 && r11->id == 11u && r11->script.has_value() && r11->script->trapEventCount == 4,
            "REGION11 Joyous Garde lookup/script mismatch");

    const auto* r38 = findSkirmishMapById(cat, 38u);
    require(r38 && r38->displayName == "The Labyrinth (large)" &&
                r38->spritePath == "Realms/Greek/Labyrinth" && r38->hasTerrainAssets &&
                r38->script.has_value() && r38->script->trapEventCount == 7,
            "REGION38 The Labyrinth SpritPath handling mismatch");

    const auto* r44 = findSkirmishMapByName(cat, "The Arena (small)");
    require(r44 && r44->id == 44u && r44->sizeClass == SkirmishMapSizeClass::small &&
                r44->script.has_value() && r44->script->trapEventCount == 5 &&
                r44->script->destructionEventCount == 5,
            "REGION44 The Arena script/size mismatch");

    require(filterSkirmishMaps(cat, SkirmishRealmTheme::celtic).size() == 12,
            "expected 12 Celtic skirmish maps");
    require(filterSkirmishMaps(cat, SkirmishRealmTheme::greek).size() == 14,
            "expected 14 Greek skirmish maps");
    require(filterSkirmishMaps(cat, SkirmishRealmTheme::medieval).size() == 19,
            "expected 19 Medieval skirmish maps");
    require(filterSkirmishMaps(cat, std::nullopt, std::nullopt, true).size() == 23,
            "expected 23 scripted skirmish maps");

    std::cout << "installed multiplayer catalog verified: " << cat.maps.size() << " maps, "
              << cat.trainingRegionCount << " training rows, " << cat.scriptCount << " scripts ("
              << cat.totalScriptEvents << " events), EVT refs " << resolvedEvtRefs << "/"
              << totalEvtRefs << "\n";
}

} // namespace

int main(int argc, char** argv) try {
    testRegionNamesDecoderAndHelpers();
    testSyntheticCatalogEndToEndAndNegativeControls();
    if (argc >= 2)
        testInstalledMultiplayerCatalog(argv[1]);
    std::cout << "multiplayer-catalog-test: all checks passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "multiplayer-catalog-test failed: " << error.what() << '\n';
    return 1;
}
