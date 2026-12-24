#include "persistence/campaign_import.hpp"
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <unistd.h>

using namespace mnm::game;
namespace assets = mnm::assets;

namespace {

void check(bool ok, const char* why) {
    if (!ok)
        throw std::runtime_error(why);
}

template <class F>
void refuses(F f, const char* why) {
    bool failed = false;
    try {
        f();
    } catch (const std::invalid_argument&) {
        failed = true;
    }
    check(failed, why);
}

std::array<std::array<std::uint32_t, 3>, 21> canonicalRecipes() {
    return {{
        {6, 17, 8},   {41, 71, 52}, {74, 73, 46}, {1, 15, 10},  {3, 19, 14},
        {83, 34, 35}, {54, 82, 79}, {69, 72, 65}, {68, 80, 75}, {7, 16, 11},
        {2, 22, 13},  {4, 21, 9},   {43, 85, 86}, {50, 44, 42}, {84, 88, 58},
        {92, 70, 91}, {81, 55, 62}, {78, 87, 33}, {38, 77, 76}, {5, 60, 12},
        {20, 18, 23},
    }};
}

assets::SavedCampaignProgress greekFixture(bool activeBattle) {
    assets::SavedCampaignProgress s;
    s.realmName = "Greek";
    s.nextRealmPath = "realms\\medieval\\medieval.cfg";
    s.realmConfigPath = "realms\\Greek\\Greek.CFG";
    s.realmShortName = "greek";
    s.difficulty = 2;
    s.playerWizardIndex = 0;
    s.wizardCount = 13;
    s.lastRegion = 14;
    s.regionCount = 14;
    for (std::uint32_t i = 0; i < 13; ++i) {
        s.realmWizards.push_back({
            i,
            "<_wizard_name_>",
            i == 0 ? 1 : 5,
            (i == 0 || i >= 8) ? 1 : 0,
            i == 0 ? 8 : static_cast<std::int32_t>(i),
            i == 0 ? 8 : static_cast<std::int32_t>(i),
            i == 0 ? 0 : static_cast<std::int32_t>(i + 8),
        });
    }
    s.regionOwners = {0, 0, 0, 0, 0, 0, 0, 8, 9, 10, 11, 12, 0, 12};

    auto& p = s.playerWizard;
    p.slot = 0;
    p.active = true;
    p.kind = 1;
    p.secondary = false;
    p.name = "Cornelius";
    p.animationFile = "noname";
    p.maxMana = 125;
    p.maxHealth = 460;
    p.controlLimit = 22;
    p.magicResistance = 45;
    p.intelligence = 45;
    p.experience = 208;
    p.talismanCounts = {3, 3, 2};
    p.realmRank = 4;
    p.realmStep = 15;
    p.ingredients = {1, 3, 4, 2, 9, 7, 0, 5, 10, 13};
    p.otherInventory = {23};
    p.unlockedSpells = {2, 41, 83, 44, 19, 17, 11, 10};
    p.hasGrimoire = true;
    p.grimoireKnowledge.assign(1240, 0);
    p.grimoireKnowledge[12] = 1;
    p.grimoireKnowledge[400] = 4;
    s.activeWizards = {p};

    s.spellbox.populated = true;
    s.spellbox.talismanCounts = {3, 3, 2};
    s.spellbox.assignments = {
        {0, 0, 10}, {0, 1, 1}, {0, 2, 5},
        {1, 0, 13}, {1, 1, 4}, {1, 2, 0},
        {2, 0, 9},  {2, 1, 3},
    };
    s.spellbox.shelfIngredients = {2, 7};

    s.gameMode = 5u;
    s.globals = {0u, 0u, 0u, 0u, 5u, 2u};
    s.ratingMax = 400u;
    s.ratingEarned = 300u;
    s.counters = {400u, 300u};
    s.scriptState.populated = true;
    s.scriptState.characters = {{0u, "Cornelius", 3, 77}, {1u, "Lucan", 5, -1}};
    s.scriptState.activeFlags = {4u, 27u};
    // Global region flags: Celtic 1 (0), Greek 1 (8), Greek 8 (15 -> marks rival-owned region 8 complete),
    // Medieval 1 (20).
    s.scriptState.completedRegionFlags = {0u, 8u, 15u, 20u};

    s.hasActiveBattle = activeBattle;
    if (activeBattle) {
        s.activeBattleMapPath = "Realms\\Greek\\Plains";
        s.activeBattleRegionId = 14u;
        s.activeBattlePrngSeed = 0x13572468u;
    }
    return s;
}

void testCampaignImportAndRoundtrip() {
    // 1. Campaign-only Greek import with custom catalogs and recipe verification.
    {
        const auto saved = greekFixture(false);
        CampaignImportOptions opt;
        opt.identity = {"s7-greek-import", "nocd-v20"};
        opt.ingredientRecipes = canonicalRecipes();
        opt.spellNames = std::map<std::uint32_t, std::string>{{41, "Cure"}, {83, "Excalibur"}};

        const auto imported = importOriginalCampaign(saved, opt);
        check(!imported.hadActiveBattle && !imported.activeBattleMapPath.has_value() &&
                  !imported.activeBattleRegionId.has_value() && !imported.activeBattlePrngSeed.has_value(),
              "no active battle");
        check(imported.gameMode == 5u && imported.ratingMax == 400u && imported.ratingEarned == 300u,
              "PE32 gameMode & rating counters propagated");
        check(imported.scriptFlags == std::vector<std::uint32_t>{4u, 27u} &&
                  imported.completedGlobalRegionFlags == std::vector<std::uint32_t>{0u, 8u, 15u, 20u} &&
                  imported.scriptCharacters.size() == 2 &&
                  imported.scriptCharacters[0].name == "Cornelius",
              "PE32 ScriptState roster & flags propagated");
        // Region 8 (index 7) is rival-owned (owner=8) but marked complete in ScriptState regions44[8 + 7 = 15],
        // so controlledRegions counts 8 player-owned + 1 ScriptState-completed = 9.
        check(imported.controlledRegions == 9 && imported.totalRegions == 14, "Greek controlled regions");
        check(imported.grimoireEntries == 2 && imported.activeWizardRecords == 1, "Greek grimoire/active counts");

        const auto& st = imported.state;
        check(st.difficulty == 2 && st.player == "Cornelius" && st.realm == "Greek" && st.region == "region-08",
              "native CampaignState core fields");
        check(st.wizards.size() == 13 && st.realms.size() == 1 && st.realms[0].regions.size() == 14,
              "native wizard/region counts");
        check(st.wizards[0].experience == 208, "player experience");
        check(st.wizards[0].attributes == std::array<std::int32_t, 6>{125, 460, 22, 3, 3, 2},
              "player 6 attributes");
        check(st.wizards[0].spells.size() == 8 && st.wizards[0].spells[1] == "Cure" &&
                  st.wizards[0].spells[2] == "Excalibur" && st.wizards[0].spells[0] == "spell-002",
              "player spell names");
        check(st.wizards[0].inventory.size() == 11 && st.wizards[0].inventory.back() == "item-23",
              "player inventory + special item");
        check(st.realms[0].regions[0].completed && st.realms[0].regions[0].owner == "Cornelius",
              "region 1 owned/completed");
        check(st.realms[0].regions[7].completed && st.realms[0].regions[7].owner == "wizard-08",
              "region 8 completed via ScriptState regions44[15] while rival-owned");
        check(!st.realms[0].regions[8].completed && st.realms[0].regions[8].owner == "wizard-09",
              "region 9 incomplete and owned by rival");
        check(st.spellbook.has_value(), "S7 spellbook populated");
        const auto& sb = *st.spellbook;
        check(sb.talismanCounts == std::array<std::uint32_t, 3>{3, 3, 2}, "spellbook talismanCounts");
        check(sb.equippedTalismans.size() == 8 && sb.shelfIngredients == std::vector<std::uint32_t>{2, 7},
              "spellbook equipped + shelf");
        check(sb.ownedIngredients.size() == 10 && sb.otherInventory == std::vector<std::uint32_t>{23},
              "spellbook ingredients + special");
        check(sb.unlockedSpells == std::vector<std::uint32_t>{2, 41, 83, 44, 19, 17, 11, 10},
              "spellbook unlocked spells");
        check(sb.magicResistance == 45 && sb.intelligence == 45 && sb.realmRank == 4 && sb.realmStep == 15,
              "spellbook stats/rank");
        check(sb.nextRealm == "realms\\medieval\\medieval.cfg" && sb.lastRegion == 14 &&
                  sb.playerLocation == 8 && sb.playerRequestedLocation == 8,
              "spellbook navigation");
        check(sb.grimoire.size() == 2 && sb.grimoire[0].index == 12 && sb.grimoire[0].level == 1 &&
                  sb.grimoire[1].index == 400 && sb.grimoire[1].level == 4,
              "spellbook sparse grimoire");

        // Exact MNMCAMP v7 roundtrip (carrying PE32 ratingMax/ratingEarned) + truncation refusal at every byte offset!
        check(st.pe32Rating.has_value() && st.pe32Rating->ratingMax == 400 && st.pe32Rating->ratingEarned == 300,
              "imported CampaignState carries PE32 rating");
        const auto encoded = encodeCampaign(st);
        check(encoded.size() > 12 && encoded[8] == 7, "MNMCAMP version 7 emitted when PE32 rating is present");
        const auto decoded = decodeCampaign(encoded);
        check(decoded.pe32Rating.has_value() && decoded.pe32Rating->ratingMax == 400 &&
                  decoded.pe32Rating->ratingEarned == 300,
              "MNMCAMP v7 decoded PE32 rating matches");
        check(encodeCampaign(decoded) == encoded, "MNMCAMP v7 exact roundtrip");
        for (std::size_t n = 0; n < encoded.size(); ++n) {
            refuses([&] { (void)decodeCampaign(Bytes(encoded.begin(), encoded.begin() + static_cast<std::ptrdiff_t>(n))); },
                    "truncated v7 campaign accepted");
        }
        auto trailing = encoded;
        trailing.push_back(0);
        refuses([&] { (void)decodeCampaign(trailing); }, "trailing v7 byte accepted");
        auto badVersion = encoded;
        badVersion[8] = 8;
        refuses([&] { (void)decodeCampaign(badVersion); }, "unsupported version 8 accepted");

        // Backward-compatible MNMCAMP v6 decode when pe32Rating is absent.
        auto v6State = st;
        v6State.pe32Rating.reset();
        const auto v6Encoded = encodeCampaign(v6State);
        check(v6Encoded.size() > 12 && v6Encoded[8] == 6, "MNMCAMP version 6 emitted when pe32Rating absent");
        const auto v6Decoded = decodeCampaign(v6Encoded);
        check(!v6Decoded.pe32Rating.has_value() && encodeCampaign(v6Decoded) == v6Encoded,
              "MNMCAMP v6 backward-compatible roundtrip");

        // Full CampaignCheckpoint POSIX file roundtrip.
        auto checkpoint = importOriginalCampaignCheckpoint(saved, opt);
        const auto wire = encodeCampaignSnapshot(checkpoint, opt.identity);
        check(encodeCampaignSnapshot(decodeCampaignSnapshot(wire, opt.identity), opt.identity) == wire,
              "CampaignCheckpoint snapshot roundtrip");
        const auto tempPath = std::filesystem::temp_directory_path() /
                              ("mnm-campaign-import-test-" + std::to_string(getpid()) + ".snap");
        std::filesystem::remove(tempPath);
        check(writeCampaignSnapshot(tempPath, checkpoint, opt.identity, false).durable,
              "writeCampaignSnapshot durable");
        const auto reloaded = readCampaignSnapshot(tempPath, opt.identity);
        std::filesystem::remove(tempPath);
        check(encodeCampaignSnapshot(reloaded, opt.identity) == wire, "POSIX read/write checkpoint roundtrip");
    }

    // 2. Active-battle policies: refuse (default), stripActiveBattle, recordMetadata.
    {
        const auto active = greekFixture(true);
        refuses([&] { (void)importOriginalCampaign(active); }, "active battle accepted under default refuse");

        CampaignImportOptions stripOpt;
        stripOpt.activeBattlePolicy = ActiveBattleImportPolicy::stripActiveBattle;
        const auto stripped = importOriginalCampaign(active, stripOpt);
        check(stripped.hadActiveBattle && stripped.activeBattleMapPath == "Realms\\Greek\\Plains" &&
                  stripped.activeBattleRegionId == 14u && stripped.activeBattlePrngSeed == 0x13572468u,
              "stripActiveBattle reports battle metadata including regionId and prngSeed");
        check(!stripped.state.battle.has_value(), "stripActiveBattle clears battle");

        CampaignImportOptions metaOpt;
        metaOpt.activeBattlePolicy = ActiveBattleImportPolicy::recordMetadata;
        const auto meta = importOriginalCampaign(active, metaOpt);
        check(meta.state.battle.has_value(), "recordMetadata populates battle");
        check(meta.state.battle->map == "Realms/Greek/Plains" && meta.state.battle->attempt == 1 &&
                  meta.state.battle->participants == std::vector<std::string>{"Cornelius", "wizard-08"},
              "recordMetadata normalizes map and participants");
        const auto cp = importOriginalCampaignCheckpoint(active, metaOpt);
        check(cp.world.map == "Realms/Greek/Plains", "checkpoint binds world.map to battle.map");
    }

    // 3. Version 6 with graph + mission v2 + spellbook combined.
    {
        auto saved = greekFixture(true);
        CampaignImportOptions opt;
        opt.activeBattlePolicy = ActiveBattleImportPolicy::recordMetadata;
        auto st = importOriginalCampaign(saved, opt).state;
        st.graph = CampaignGraphProgress{{0, 1}, {2}};
        MissionProgress m;
        m.version = 2;
        m.groups = {{{1, 1}}};
        m.objectives = {{true, 10}, {false, 5}};
        st.mission = m;
        const auto enc = encodeCampaign(st);
        check(enc[8] == 7 && encodeCampaign(decodeCampaign(enc)) == enc,
              "v7 with graph+mission+spellbook+pe32Rating roundtrip");
    }

    // 4. Medieval 17-region import with player at location 17.
    {
        assets::SavedCampaignProgress med;
        med.realmName = "Medieval";
        med.difficulty = 3;
        med.playerWizardIndex = 0;
        med.wizardCount = 17;
        med.lastRegion = 16;
        med.regionCount = 17;
        for (std::uint32_t i = 0; i < 17; ++i)
            med.realmWizards.push_back({i, "<_wizard_name_>", 2, 1, i == 0 ? 17 : static_cast<std::int32_t>(i),
                                        i == 0 ? 17 : static_cast<std::int32_t>(i), static_cast<std::int32_t>(i)});
        med.regionOwners = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 0};
        med.playerWizard.slot = 0;
        med.playerWizard.active = true;
        med.playerWizard.name = "Cornelius";
        med.playerWizard.maxMana = 325;
        med.playerWizard.maxHealth = 800;
        med.playerWizard.controlLimit = 40;
        med.playerWizard.talismanCounts = {7, 7, 7};
        med.activeWizards = {med.playerWizard};
        const auto res = importOriginalCampaign(med);
        check(res.state.region == "region-17" && res.controlledRegions == 1 && res.totalRegions == 17,
              "Medieval 17-region import");
        check(!res.state.pe32Rating.has_value() && encodeCampaign(res.state)[8] == 6,
              "zero-rating import remains backward-compatible MNMCAMP v6");
    }
}

void testStrictRefusals() {
    const auto base = greekFixture(false);
    auto badImport = [&](auto edit, const char* why, CampaignImportOptions opt = {}) {
        auto copy = base;
        edit(copy);
        refuses([&] { (void)importOriginalCampaign(copy, opt); }, why);
    };

    {
        CampaignImportOptions emptyId;
        emptyId.identity.id = "";
        badImport([](auto&) {}, "empty identity.id", emptyId);
    }
    badImport([](auto& s) { s.realmName = ""; }, "empty realmName");
    badImport([](auto& s) { s.difficulty = 4; }, "difficulty > 3");
    badImport([](auto& s) { s.wizardCount = 0; }, "wizardCount == 0");
    badImport([](auto& s) { s.playerWizardIndex = 13; }, "playerWizardIndex >= wizardCount");
    badImport([](auto& s) { s.regionCount = 0; }, "regionCount == 0");
    badImport([](auto& s) { s.regionCount = 21; }, "regionCount > 20");
    badImport([](auto& s) { s.realmWizards.pop_back(); }, "realmWizards size mismatch");
    badImport([](auto& s) { s.regionOwners.pop_back(); }, "regionOwners size mismatch");
    badImport([](auto& s) { s.lastRegion = 15; }, "lastRegion > regionCount");
    badImport([](auto& s) { s.playerWizard.slot = 1; }, "playerWizard slot mismatch");
    badImport([](auto& s) { s.playerWizard.active = false; }, "inactive playerWizard");
    badImport([](auto& s) { s.playerWizard.secondary = true; }, "secondary playerWizard");
    badImport([](auto& s) { s.playerWizard.maxMana = 1001; }, "player maxMana > 1000");
    badImport([](auto& s) { s.playerWizard.maxHealth = 801; }, "player maxHealth > 800");
    badImport([](auto& s) { s.playerWizard.controlLimit = 41; }, "player controlLimit > 40");
    badImport([](auto& s) { s.playerWizard.talismanCounts[0] = 8; }, "talisman count > 7");
    badImport([](auto& s) { s.playerWizard.ingredients.push_back(1); }, "duplicate ingredient");
    badImport([](auto& s) { s.playerWizard.otherInventory.push_back(5); }, "otherInventory holds ingredient ID");
    badImport([](auto& s) { s.playerWizard.unlockedSpells.push_back(41); }, "duplicate unlocked spell");
    badImport([](auto& s) { s.playerWizard.unlockedSpells.push_back(104); }, "spell ID > 103");
    badImport([](auto& s) { s.playerWizard.grimoireKnowledge.resize(100); }, "grimoire size != 1240");
    badImport([](auto& s) { s.playerWizard.grimoireKnowledge[0] = 5; }, "grimoire level > 4");
    badImport([](auto& s) { s.realmWizards[0].location = 0; }, "player location == 0");
    badImport([](auto& s) { s.realmWizards[0].location = 15; }, "player location > regionCount");
    badImport([](auto& s) { s.regionOwners[0] = 13; }, "regionOwner >= wizardCount");
    badImport([](auto& s) { s.spellbox.talismanCounts[0] = 4; }, "spellbox count > player count");
    badImport([](auto& s) { s.spellbox.assignments[0].ingredientId = 20; }, "unowned equipped ingredient");
    badImport([](auto& s) { s.spellbox.shelfIngredients.push_back(10); }, "shelf duplicates equipped ingredient");
    {
        CampaignImportOptions opt;
        opt.ingredientRecipes = canonicalRecipes();
        badImport([](auto& s) { s.playerWizard.unlockedSpells.erase(s.playerWizard.unlockedSpells.begin()); },
                  "recipe spell missing from unlockedSpells", opt);
    }
    {
        CampaignImportOptions opt;
        opt.regionNames = std::vector<std::string>{"only-one"};
        badImport([](auto&) {}, "regionNames length mismatch", opt);
    }

    // Direct CampaignState v6 spellbook invariant refusals.
    const auto validState = importOriginalCampaign(base).state;
    auto badState = [&](auto edit, const char* why) {
        auto copy = validState;
        edit(copy);
        refuses([&] { (void)encodeCampaign(copy); }, why);
    };
    badState([](auto& st) { st.wizards[0].attributes[3] = 2; }, "attributes[3] != spellbook talismanCounts[0]");
    badState([](auto& st) { st.spellbook->talismanCounts[0] = 8; st.wizards[0].attributes[3] = 8; }, "talismanCounts > 7");
    badState([](auto& st) { st.spellbook->equippedTalismans.push_back({0, 0, 2}); }, "duplicate equipped talisman slot");
    badState([](auto& st) { st.spellbook->equippedTalismans[0].slot = 3; }, "equipped slot >= talismanCounts");
    badState([](auto& st) { st.spellbook->shelfIngredients.push_back(19); }, "unowned shelf ingredient");
    badState([](auto& st) { st.spellbook->otherInventory.push_back(3); }, "otherInventory < 21");
    badState([](auto& st) { st.spellbook->unlockedSpells.push_back(41); }, "duplicate spellbook spell");
    badState([](auto& st) { st.spellbook->grimoire.push_back({100, 1}); }, "non-ascending grimoire index");
    badState([](auto& st) { st.spellbook->grimoire.push_back({1240, 1}); }, "grimoire index >= 1240");
    badState([](auto& st) { st.spellbook->grimoire[0].level = 0; }, "grimoire level == 0");
    badState([](auto& st) { st.spellbook->magicResistance = -1; }, "negative magicResistance");
    badState([](auto& st) { st.spellbook->lastRegion = 0; }, "spellbook lastRegion == 0");
    badState([](auto& st) { st.spellbook->playerLocation = 21; }, "spellbook playerLocation > 20");
}

} // namespace

int main() try {
    testCampaignImportAndRoundtrip();
    testStrictRefusals();
    std::cout << "Native S7 campaign importer & MNMCAMP v6 persistence passed.\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "native-campaign-import-test: " << e.what() << "\n";
    return 1;
}
