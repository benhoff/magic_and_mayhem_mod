#include "save_world.hpp"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace mnm::assets;

namespace {

void check(bool ok, const char* why) {
    if (!ok)
        throw std::runtime_error(why);
}

void putWord(Bytes& b, std::size_t off, std::uint32_t v) {
    for (unsigned i = 0; i < 4; ++i)
        b.at(off + i) = static_cast<std::uint8_t>((v >> (8 * i)) & 0xffu);
}

void putSigned(Bytes& b, std::size_t off, std::int32_t v) {
    putWord(b, off, static_cast<std::uint32_t>(v));
}

void putString(Bytes& b, std::size_t off, std::size_t cap, const std::string& s) {
    std::fill(b.begin() + static_cast<std::ptrdiff_t>(off),
              b.begin() + static_cast<std::ptrdiff_t>(off + cap), 0);
    const auto n = std::min(cap, s.size());
    std::memcpy(b.data() + off, s.data(), n);
}

SavedWizard emptyWizard() {
    SavedWizard w;
    w.prefix.assign(0x14a, 0);
    for (unsigned s = 0; s < 25; ++s)
        putWord(w.prefix, 0x8c + s * 4, 0xffffffffu);
    putString(w.prefix, 0x104, 0x46, "noname");
    w.records.assign(1000, 0);
    w.list.assign(30, 0);
    return w;
}

SavedGame baseCampaignSave(const std::string& realmName, std::int32_t wizardCount,
                           std::int32_t lastRegion, const std::string& nextRealm,
                           std::uint32_t difficulty, std::int32_t playerLocation,
                           const std::vector<std::int32_t>& owners) {
    SavedGame s;
    s.version = 20;
    s.accountingValue = 42;
    s.paths.assign(0x200, 0);
    putString(s.paths, 0, 256, "realms\\" + realmName + "\\" + realmName + ".CFG");
    putString(s.paths, 256, 256, realmName);
    for (auto& w : s.wizards)
        w = emptyWizard();

    // Active primary player wizard at slot 0.
    auto& p = s.wizards[0];
    putWord(p.prefix, 0x00, 1); // active
    putWord(p.prefix, 0x04, 1); // kind
    putWord(p.prefix, 0x08, 0); // primary
    putString(p.prefix, 0x0c, 16, "Cornelius");
    putSigned(p.prefix, 0x3c, 50);  // maxMana
    putSigned(p.prefix, 0x40, 200); // maxHealth
    putSigned(p.prefix, 0x44, 15);  // controlLimit
    putSigned(p.prefix, 0x48, 45);  // magicResistance
    putSigned(p.prefix, 0x4c, 45);  // intelligence
    putWord(p.prefix, 0x58, 0);     // experience
    putWord(p.prefix, 0x8c + 0, 1);
    putWord(p.prefix, 0x8c + 4, 3);
    putWord(p.prefix, 0x8c + 8, 4);
    putWord(p.prefix, 0xf0, 1);
    putWord(p.prefix, 0xf4, 1);
    putWord(p.prefix, 0xf8, 1);
    putWord(p.prefix, 0xfc, 1);
    putWord(p.prefix, 0x100, 0);
    p.listHeader = {3, 3};
    p.list[0] = 1;
    p.list[1] = 14;
    p.list[2] = 71;
    p.extension = Bytes(0x57c, 0);
    (*p.extension)[10] = 2;
    (*p.extension)[250] = 4;

    s.realm.raw.assign(0x13dc, 0);
    s.realm.name = realmName;
    s.realm.nextRealm = nextRealm;
    s.realm.playerWizard = 0;
    s.realm.wizardCount = wizardCount;
    s.realm.lastRegion = lastRegion;
    for (std::int32_t i = 0; i < wizardCount; ++i) {
        s.realm.wizardNames[static_cast<std::size_t>(i)] = "<_wizard_name_>";
        s.realm.icons[static_cast<std::size_t>(i)] = i == 0 ? 0 : 3;
        s.realm.eligibility[static_cast<std::size_t>(i)] = 1;
        s.realm.locations[static_cast<std::size_t>(i)] = i == 0 ? playerLocation : i;
        s.realm.requestedLocations[static_cast<std::size_t>(i)] = i == 0 ? playerLocation : i;
        s.realm.flags[static_cast<std::size_t>(i)] = i;
    }
    for (std::size_t i = 0; i < owners.size() && i < 20; ++i)
        s.realm.regionOwners[i] = owners[i];

    // Unpopulated controller: counts=0, all 63+25 slots=-1.
    s.controller.assign(0x16c, 0);
    for (std::size_t i = 0; i < 63 + 25; ++i)
        putSigned(s.controller, 12 + i * 4, -1);

    s.globals.assign(0x18, 0);
    putWord(s.globals, 0x14, difficulty);
    s.scriptState.assign(0x3268, 0);
    s.counters = {100, 200};
    s.worldMarker = 0;
    return s;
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

void refuses(const SavedGame& s, const char* why, const SavedCampaignOptions& opt = {}) {
    const auto res = decodeSavedCampaign(s, opt);
    check(std::holds_alternative<PersistenceError>(res), why);
}

void testHappyPaths() {
    // 1. Fresh Celtic campaign-only save (pre-spellbox controller).
    {
        const auto save = baseCampaignSave("Celtic", 9, 9, "realms\\greek\\greek.cfg", 1, 1,
                                           {1, 2, 3, 4, 5, 6, 7, 8, 8});
        const auto res = decodeSavedCampaign(save);
        check(std::holds_alternative<SavedCampaignProgress>(res), "Celtic campaign decode failed");
        const auto& c = std::get<SavedCampaignProgress>(res);
        check(c.realmName == "Celtic" && c.regionCount == 9 && c.wizardCount == 9, "Celtic realm metadata");
        check(c.difficulty == 1 && c.playerWizardIndex == 0 && c.lastRegion == 9, "Celtic difficulty/player/last");
        check(!c.hasActiveBattle && !c.activeBattleMapPath.has_value(), "Celtic campaign-only worldMarker");
        check(c.playerWizard.name == "Cornelius" && c.playerWizard.maxMana == 50 &&
                  c.playerWizard.maxHealth == 200 && c.playerWizard.controlLimit == 15,
              "Celtic player attributes");
        check(c.playerWizard.talismanCounts == std::array<std::uint32_t, 3>{1, 1, 1}, "Celtic talismans");
        check(c.playerWizard.ingredients == std::vector<std::uint32_t>{1, 3, 4}, "Celtic ingredients");
        check(c.playerWizard.unlockedSpells == std::vector<std::uint32_t>{1, 14, 71}, "Celtic spells");
        check(!c.spellbox.populated && c.spellbox.assignments.empty() && c.spellbox.shelfIngredients.empty(),
              "Celtic pre-spellbox empty controller");
        check(c.playerWizard.hasGrimoire && c.playerWizard.grimoireKnowledge[10] == 2 &&
                  c.playerWizard.grimoireKnowledge[250] == 4,
              "Celtic grimoire knowledge");
    }

    // 2. Mid-campaign Greek active-battle save with populated spellbox, special item, and recipe check.
    {
        auto save = baseCampaignSave("Greek", 13, 14, "realms\\medieval\\medieval.cfg", 2, 8,
                                     {0, 0, 0, 0, 0, 0, 0, 8, 9, 10, 11, 12, 0, 12});
        auto& p = save.wizards[0];
        putSigned(p.prefix, 0x3c, 125);
        putSigned(p.prefix, 0x40, 460);
        putSigned(p.prefix, 0x44, 22);
        putWord(p.prefix, 0x58, 208);
        const std::vector<std::uint32_t> inv = {1, 3, 4, 2, 9, 7, 23, 0, 5, 10, 13};
        for (std::size_t i = 0; i < inv.size(); ++i)
            putWord(p.prefix, 0x8c + i * 4, inv[i]);
        putWord(p.prefix, 0xf0, 3);
        putWord(p.prefix, 0xf4, 3);
        putWord(p.prefix, 0xf8, 2);
        p.listHeader = {8, 8};
        const std::vector<std::uint32_t> spells = {2, 41, 83, 44, 19, 17, 11, 10};
        for (std::size_t i = 0; i < spells.size(); ++i)
            p.list[i] = spells[i];
        p.entries = {{23, 100, 0, 0, 1}, {25, 1, 0, 0, 1}};

        putWord(save.controller, 0, 3);
        putWord(save.controller, 4, 3);
        putWord(save.controller, 8, 2);
        putSigned(save.controller, 12 + 0 * 4, 10);  // Law 0 -> spell 2
        putSigned(save.controller, 12 + 1 * 4, 1);   // Law 1 -> spell 41
        putSigned(save.controller, 12 + 2 * 4, 5);   // Law 2 -> spell 83
        putSigned(save.controller, 12 + 21 * 4, 13); // Neutral 0 -> spell 44
        putSigned(save.controller, 12 + 22 * 4, 4);  // Neutral 1 -> spell 19
        putSigned(save.controller, 12 + 23 * 4, 0);  // Neutral 2 -> spell 17
        putSigned(save.controller, 12 + 42 * 4, 9);  // Chaos 0 -> spell 11
        putSigned(save.controller, 12 + 43 * 4, 3);  // Chaos 1 -> spell 10
        putSigned(save.controller, 12 + 63 * 4 + 0, 2);
        putSigned(save.controller, 12 + 63 * 4 + 4, 7);

        save.worldMarker = 0x17;
        save.worldGlobals = Bytes(24, 0);
        putWord(save.worldGlobals.value(), 0, 14u);         // activeBattleRegionId (0x00656620)
        putWord(save.worldGlobals.value(), 4, 0x13572468u); // activeBattlePrngSeed (0x00656624)
        save.worldTail.assign(264, 0);
        putString(save.worldTail, 0, 256, "Realms\\Greek\\Plains");

        // Populate PE32 globals[4]=gameMode(5), rating counters, and ScriptState (0x3268).
        putWord(save.globals, 0x10, 5u);
        save.counters = {400u, 300u};
        putWord(save.scriptState, 0x00, 1u);   // valid
        putString(save.scriptState, 0x04, 32, "Cornelius");
        putSigned(save.scriptState, 0x24, 3);  // ALIVE_IN_CAMPAIGN
        putSigned(save.scriptState, 0x28, 77); // creatureId
        putWord(save.scriptState, 0x40, 1u);   // valid
        putString(save.scriptState, 0x40 + 0x04, 32, "Lucan");
        putSigned(save.scriptState, 0x40 + 0x24, 5); // DEAD_IN_CAMPAIGN
        putSigned(save.scriptState, 0x40 + 0x28, -1);
        save.scriptState[0x3200 + 4] = 1;  // EVT flag 4
        save.scriptState[0x3200 + 27] = 1; // EVT flag 27
        save.scriptState[0x323c + 0] = 1;  // Celtic region 1
        save.scriptState[0x323c + 8] = 1;  // Greek region 1 (offset +8)
        save.scriptState[0x323c + 15] = 1; // Greek region 8 (offset +8 + 7)
        save.scriptState[0x323c + 20] = 1; // Medieval region 1 (offset +20)

        SavedCampaignOptions opts;
        opts.ingredientRecipes = canonicalRecipes();
        const auto res = decodeSavedCampaign(save, opts);
        check(std::holds_alternative<SavedCampaignProgress>(res), "Greek save decode with recipes failed");
        const auto& c = std::get<SavedCampaignProgress>(res);
        check(c.regionCount == 14 && c.difficulty == 2 && c.gameMode == 5u &&
                  c.playerWizard.experience == 208 && c.ratingMax == 400u && c.ratingEarned == 300u,
              "Greek core fields + PE32 gameMode/rating");
        check(c.playerWizard.ingredients.size() == 10 &&
                  c.playerWizard.otherInventory == std::vector<std::uint32_t>{23},
              "Greek ingredients vs special item");
        check(c.spellbox.populated && c.spellbox.assignments.size() == 8 &&
                  c.spellbox.shelfIngredients == std::vector<std::uint32_t>{2, 7},
              "Greek spellbox slots");
        check(c.hasActiveBattle && c.activeBattleMapPath == "Realms\\Greek\\Plains" &&
                  c.activeBattleRegionId == 14u && c.activeBattlePrngSeed == 0x13572468u,
              "Greek active battle map + regionId + prngSeed");
        check(c.scriptState.populated && c.scriptState.characters.size() == 2 &&
                  c.scriptState.characters[0].name == "Cornelius" &&
                  c.scriptState.characters[0].campaignStatus == 3 &&
                  c.scriptState.characters[0].creatureId == 77 &&
                  c.scriptState.characters[1].name == "Lucan" &&
                  c.scriptState.characters[1].campaignStatus == 5 &&
                  c.scriptState.activeFlags == std::vector<std::uint32_t>{4u, 27u} &&
                  c.scriptState.completedRegionFlags == std::vector<std::uint32_t>{0u, 8u, 15u, 20u},
              "Greek ScriptState characters, EVT flags, and regions44");
        check(pe32RealmRegionFlagOffset("Celtic") == 0u &&
                  pe32RealmRegionFlagOffset("Greek") == 8u &&
                  pe32RealmRegionFlagOffset("Medieval") == 20u,
              "pe32RealmRegionFlagOffset mapping");
        check(c.playerWizard.startObjects.size() == 2, "Greek start objects");
    }

    // 3. Medieval 17-region save with player at location 17.
    {
        const auto save = baseCampaignSave("Medieval", 17, 16, "", 3, 17,
                                           {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 0});
        const auto res = decodeSavedCampaign(save);
        check(std::holds_alternative<SavedCampaignProgress>(res), "Medieval 17-region decode failed");
        const auto& c = std::get<SavedCampaignProgress>(res);
        check(c.regionCount == 17 && c.lastRegion == 16 && c.realmWizards[0].location == 17,
              "Medieval 17-region bounds");
    }

    // 4. Custom realm with requireKnownRealm=false + explicit regionCountOverride.
    {
        const auto save = baseCampaignSave("CustomRealm", 2, 2, "", 0, 1, {0, 1});
        refuses(save, "unknown realm accepted under default requireKnownRealm=true");
        SavedCampaignOptions opt;
        opt.requireKnownRealm = false;
        refuses(save, "unknown realm accepted without regionCountOverride", opt);
        opt.regionCountOverride = 2;
        const auto res = decodeSavedCampaign(save, opt);
        check(std::holds_alternative<SavedCampaignProgress>(res), "custom realm with override failed");
    }
}

void testStrictRefusals() {
    const auto base = baseCampaignSave("Celtic", 9, 9, "realms\\greek\\greek.cfg", 1, 1,
                                       {1, 2, 3, 4, 5, 6, 7, 8, 8});
    auto bad = [&](auto edit, const char* why, const SavedCampaignOptions& opt = {}) {
        auto copy = base;
        edit(copy);
        refuses(copy, why, opt);
    };

    bad([](auto& s) { s.version = 19; }, "wrong save version");
    bad([](auto& s) { s.paths.resize(16); }, "truncated paths block");
    bad([](auto& s) { s.realm.raw.resize(16); }, "truncated realm raw block");
    bad([](auto& s) { s.globals.resize(12); }, "truncated globals block");
    bad([](auto& s) { s.controller.resize(16); }, "truncated controller block");
    bad([](auto& s) { s.worldMarker = 1; }, "unknown worldMarker");
    bad([](auto& s) { putWord(s.globals, 0x14, 4); }, "difficulty > 3");
    bad([](auto& s) { s.realm.name = "Atlantis"; }, "unknown realm name");
    bad([](auto& s) { s.realm.wizardCount = 0; }, "wizardCount == 0");
    bad([](auto& s) { s.realm.wizardCount = 81; }, "wizardCount > 80");
    bad([](auto& s) { s.realm.playerWizard = -1; }, "negative playerWizard");
    bad([](auto& s) { s.realm.playerWizard = 9; }, "playerWizard >= wizardCount");
    bad([](auto& s) { s.realm.lastRegion = 0; }, "lastRegion == 0");
    bad([](auto& s) { s.realm.lastRegion = 10; }, "lastRegion > regionCount");
    bad([](auto& s) { s.realm.regionOwners[0] = -2; }, "regionOwner < -1");
    bad([](auto& s) { s.realm.regionOwners[0] = 9; }, "regionOwner >= wizardCount");
    bad([](auto& s) { putWord(s.wizards[0].prefix, 0x00, 0); }, "inactive player wizard");
    bad([](auto& s) { putWord(s.wizards[0].prefix, 0x08, 1); }, "secondary player wizard");
    bad([](auto& s) { putString(s.wizards[0].prefix, 0x0c, 16, ""); }, "empty player name");
    bad([](auto& s) { s.wizards[0].prefix[0x0c] = 7; }, "non-printable player name");
    {
        auto medievalStarter = base;
        putSigned(medievalStarter.wizards[0].prefix, 0x3c, 325);
        const auto mres = decodeSavedCampaign(medievalStarter);
        check(std::holds_alternative<SavedCampaignProgress>(mres) &&
                  std::get<SavedCampaignProgress>(mres).playerWizard.maxMana == 325,
              "Medieval _startMEDIEVAL.wzd maxMana=325 accepted");
    }
    bad([](auto& s) { putSigned(s.wizards[0].prefix, 0x3c, 1001); }, "player maxMana > 1000");
    bad([](auto& s) { putSigned(s.wizards[0].prefix, 0x40, 801); }, "player maxHealth > 800");
    bad([](auto& s) { putSigned(s.wizards[0].prefix, 0x44, 41); }, "player controlLimit > 40");
    bad([](auto& s) { putSigned(s.wizards[0].prefix, 0x48, 1001); }, "magicResistance > 1000");
    bad([](auto& s) { putSigned(s.wizards[0].prefix, 0x4c, -1); }, "negative intelligence");
    bad([](auto& s) { putWord(s.wizards[0].prefix, 0x58, 1000000001u); }, "experience > 1e9");
    bad([](auto& s) { putWord(s.wizards[0].prefix, 0xf0, 8); }, "talisman count > 7");
    bad([](auto& s) { putWord(s.wizards[0].prefix, 0x8c + 12, 1); }, "duplicate spell ingredient");
    bad([](auto& s) { s.wizards[0].listHeader[1] = 31; }, "unlocked spell count > list capacity");
    bad([](auto& s) { s.wizards[0].list[0] = 104; }, "unlocked spell ID > 103");
    bad([](auto& s) { s.wizards[0].list[1] = 1; }, "duplicate unlocked spell ID");
    bad([](auto& s) { (*s.wizards[0].extension)[5] = 5; }, "grimoire level > 4");
    bad([](auto& s) { s.wizards[0].extension->resize(100); }, "truncated wizard extension");
    bad([](auto& s) { putWord(s.wizards[12].prefix, 0x00, 1); }, "active wizard >= wizardCount");
    bad([](auto& s) { putWord(s.controller, 0, 8); }, "controller talisman count > 7");
    bad([](auto& s) { putSigned(s.controller, 12, 21); }, "controller invalid ingredient ID");
    bad([](auto& s) { putWord(s.controller, 0, 1); putSigned(s.controller, 12 + 4, 1); }, "dangling assignment beyond count");
    bad([](auto& s) {
        putWord(s.controller, 0, 2);
        putSigned(s.controller, 12, 1);
        putSigned(s.controller, 16, 1);
    }, "duplicate ingredient in controller slots");
    bad([](auto& s) {
        putWord(s.controller, 0, 1);
        putSigned(s.controller, 12, 1);
        putSigned(s.controller, 12 + 63 * 4, 1);
    }, "duplicate ingredient across talisman and shelf");
    bad([](auto& s) {
        putWord(s.controller, 0, 2); // player only owns 1 Law talisman
        putSigned(s.controller, 12, 1);
    }, "controller talisman count exceeds player wizard");
    bad([](auto& s) {
        putWord(s.controller, 0, 1);
        putSigned(s.controller, 12, 2); // player only owns {1,3,4}
    }, "controller assigns unowned ingredient");
    bad([](auto& s) {
        putSigned(s.controller, 12 + 63 * 4, 2); // player only owns {1,3,4}
    }, "controller shelf holds unowned ingredient");
    {
        SavedCampaignOptions opt;
        opt.ingredientRecipes = canonicalRecipes();
        bad([](auto& s) {
            putWord(s.controller, 0, 1);
            putSigned(s.controller, 12, 1); // Law+1 = spell 41, not in {1,14,71}
        }, "equipped talisman recipe spell missing from unlockedSpells", opt);
    }
    bad([](auto& s) { s.worldMarker = 0x17; }, "active battle missing worldGlobals");
    bad([](auto& s) { s.worldMarker = 0x17; s.worldGlobals = Bytes(24, 0); s.worldTail.assign(100, 0); },
        "active battle worldTail < 256");
    bad([](auto& s) { s.worldMarker = 0x17; s.worldGlobals = Bytes(24, 0); s.worldTail.assign(256, 0); },
        "active battle empty mapPath");
    bad([](auto& s) { s.worldTail.assign(4, 0); }, "campaign-only save with unexpected worldTail");
    bad([](auto& s) { s.scriptState.resize(16); }, "truncated ScriptState block");
    bad([](auto& s) {
        putWord(s.scriptState, 0, 1u);
        putString(s.scriptState, 0x04, 32, "BadStatus");
        putSigned(s.scriptState, 0x24, 6);
    }, "ScriptState character campaignStatus > 5");
    bad([](auto& s) {
        putWord(s.scriptState, 0, 1u);
        s.scriptState[0x04] = 0x07;
        putSigned(s.scriptState, 0x24, 1);
    }, "ScriptState character non-printable name");
}

void inspectRealSaveFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    check(bool(in), "failed to open real .sav file");
    Bytes raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto packed = decodePackedContainer(raw, {}, ContainerTransform::noCdSave);
    check(std::holds_alternative<PackedContainer>(packed), "real .sav container decode failed");
    const auto saved = decodeSavedGame(std::get<PackedContainer>(packed).decoded);
    check(std::holds_alternative<SavedGame>(saved), "real .sav envelope decode failed");
    SavedCampaignOptions opt;
    opt.ingredientRecipes = canonicalRecipes();
    const auto camp = decodeSavedCampaign(std::get<SavedGame>(saved), opt);
    check(std::holds_alternative<SavedCampaignProgress>(camp), "real .sav semantic decode failed");
    const auto& c = std::get<SavedCampaignProgress>(camp);
    std::cout << "Verified real save: " << path << " realm=" << c.realmName
              << " player=" << c.playerWizard.name << " xp=" << c.playerWizard.experience
              << " spells=" << c.playerWizard.unlockedSpells.size()
              << " ingredients=" << c.playerWizard.ingredients.size() << "\n";
}

} // namespace

int main(int argc, char** argv) try {
    testHappyPaths();
    testStrictRefusals();
    for (int i = 1; i < argc; ++i)
        inspectRealSaveFile(argv[i]);
    std::cout << "Saved campaign semantic reader: happy paths and 40+ strict refusals passed.\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "save-campaign-loader-test: " << e.what() << "\n";
    return 1;
}
