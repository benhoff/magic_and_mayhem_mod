#include "grimoire_catalog.hpp"
#include "../game/simulation/grimoire_research.hpp"
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using namespace mnm::assets;
using namespace mnm::game;

void require(bool cond, const char* msg) {
    if (!cond)
        throw std::runtime_error(msg);
}

void testSyntheticGrimoireAndRefusals() {
    std::string text;
    for (int c = 0; c < 8; ++c) {
        text += "~C" + std::to_string(c) + "-000-\"Chapter " + std::to_string(c) + "\"\n";
        text += "~S001-001-\"Entry " + std::to_string(c) + "\"\n";
        text += "~L0\n";
        text += "Intro line 1\n~NL\nIntro line 2\n";
        if (c == 4)
            text += "~D \"Health\" 120x10 160x5 92-56-69 177-133-150 HEALTH 10\n";
        if (c == 5)
            text += "~D \"Mana Cost\" 120x10 160x5 92-56-69 177-133-150 MANA_COST 71\n";
        text += "~[comment ~[nested] ignored]\n";
    }
    Bytes bytes(text.begin(), text.end());
    auto decoded = decodeGrimoireCatalog(bytes);
    require(std::holds_alternative<GrimoireCatalog>(decoded), "synthetic Grimoire decoded");
    const auto& cat = std::get<GrimoireCatalog>(decoded);
    require(cat.sectionCount() == 8u && cat.dynamicFieldCount() == 2u, "8 sections, 2 dynamic fields");
    const auto* ch4 = cat.findSection(4, 1);
    require(ch4 && ch4->levels.at(0).dynamicFields[0].kind == GrimoireDynamicKind::health &&
                ch4->levels.at(0).dynamicFields[0].primaryId == 10u,
            "parsed HEALTH 10 dynamic directive");

    // Refusal controls: NUL byte, unterminated comment, unsupported directive.
    {
        Bytes nulBytes = bytes;
        nulBytes.push_back(0);
        require(std::holds_alternative<PersistenceError>(decodeGrimoireCatalog(nulBytes)),
                "NUL byte rejected");
    }
    {
        std::string bad = text + "~[unterminated";
        require(std::holds_alternative<PersistenceError>(
                    decodeGrimoireCatalog(Bytes(bad.begin(), bad.end()))),
                "unterminated comment rejected");
    }
    {
        std::string bad = text + "~BOGUS\n";
        require(std::holds_alternative<PersistenceError>(
                    decodeGrimoireCatalog(Bytes(bad.begin(), bad.end()))),
                "unsupported ~ directive rejected");
    }

    // Exact 0x0057a8bc (>=2KB #17 G03): MagicItemsNeeded comma tokenization + NoRequired.
    {
        const std::string spText =
            "[SPELL_10]\n"
            "MagicItemsNeeded = Brimstone, Mandrake, NONE\n"
            "NoRequired = 1\n"
            "[SPELL_11]\n"
            "MagicItemsNeeded = Holly, Tincal\n"
            "[SPELL_12]\n"
            "MagicItemsNeeded = NONE\n";
        auto cfgRes = decodeConfig(Bytes(spText.begin(), spText.end()));
        require(std::holds_alternative<Config>(cfgRes), "synthetic spells.cfg decoded");
        const auto& cfg = std::get<Config>(cfgRes);

        const auto p10 = parsePe32SpellMagicItemsNeeded(cfg, 10u);
        require(p10.itemTokens.size() == 2u && p10.itemTokens[0] == "Brimstone" &&
                    p10.itemTokens[1] == "Mandrake" && p10.noRequired == 1,
                "0x0057a8bc parses comma tokens skipping NONE with explicit NoRequired");

        const auto p11 = parsePe32SpellMagicItemsNeeded(cfg, 11u);
        require(p11.itemTokens.size() == 2u && p11.itemTokens[0] == "Holly" &&
                    p11.itemTokens[1] == "Tincal" && p11.noRequired == 2,
                "0x0057a8bc defaults NoRequired to parsed token count when omitted");

        const auto p12 = parsePe32SpellMagicItemsNeeded(cfg, 12u);
        require(p12.itemTokens.empty() && p12.noRequired == 0,
                "0x0057a8bc NONE yields empty itemTokens and 0 required");
    }
}

void testInstalledGrimoireAndSpellRecipes(const std::string& installRoot) {
    auto created = AssetStore::create(installRoot);
    require(std::holds_alternative<AssetStore>(created), "AssetStore created");
    const auto& store = std::get<AssetStore>(created);

    // 1. Load Interface/Grimoire/Grimoire.txt + Grimoire.cfg (8 chapters, 148 sections, 321 ~D lines).
    auto grimRes = loadGrimoireCatalog(store);
    require(std::holds_alternative<GrimoireCatalog>(grimRes), "installed Grimoire.txt decoded");
    const auto& grimoire = std::get<GrimoireCatalog>(grimRes);
    require(grimoire.sectionCount() == 148u, "installed Grimoire has all 148 sections");
    require(grimoire.dynamicFieldCount() == 321u, "installed Grimoire has all 321 dynamic ~D directives");
    require(grimoire.chapters[0].sections.size() == 4u &&
                grimoire.chapters[1].sections.size() == 8u &&
                grimoire.chapters[2].sections.size() == 12u &&
                grimoire.chapters[3].sections.size() == 16u &&
                grimoire.chapters[4].sections.size() == 22u &&
                grimoire.chapters[5].sections.size() == 42u &&
                grimoire.chapters[6].sections.size() == 21u &&
                grimoire.chapters[7].sections.size() == 23u,
            "exact chapter section counts match installed Grimoire.txt");

    // 2. Load spells.cfg + creature.cfg + HTH.cfg and resolve ALL 321/321 ~D dynamic fields!
    auto statRes = loadGrimoireStatTable(store);
    require(std::holds_alternative<GrimoireStatTable>(statRes), "installed GrimoireStatTable loaded");
    const auto& stats = std::get<GrimoireStatTable>(statRes);
    std::size_t resolvedCount = 0;
    for (const auto& ch : grimoire.chapters) {
        for (const auto& sec : ch.sections) {
            for (const auto& [lvl, content] : sec.levels) {
                for (const auto& field : content.dynamicFields) {
                    const auto val = resolveGrimoireDynamicValue(stats, field);
                    require(val.has_value(), "every installed ~D dynamic field resolves cleanly");
                    ++resolvedCount;
                }
            }
        }
    }
    require(resolvedCount == 321u, "all 321/321 Grimoire dynamic fields resolved");

    // Spot-check known installed values: Brownie Health=50, Fireball ManaCost & Range > 0.
    const auto* brownie = grimoire.findSection(4, 1);
    require(brownie != nullptr, "Brownie section present");
    bool checkedBrownieHealth = false;
    for (const auto& f : brownie->levels.at(0).dynamicFields) {
        if (f.kind == GrimoireDynamicKind::health) {
            require(resolveGrimoireDynamicValue(stats, f) == 50, "Brownie Health == 50");
            checkedBrownieHealth = true;
        }
    }
    require(checkedBrownieHealth, "Brownie dynamic health verified");

    // 2b. Verify opt-in SP1 (v1.1) balance overlay vs v1.000 default on installed data.
    auto sp1StatRes = loadGrimoireStatTable(store, /*sp1Balance=*/true);
    require(std::holds_alternative<GrimoireStatTable>(sp1StatRes), "installed SP1 GrimoireStatTable loaded");
    const auto& sp1Stats = std::get<GrimoireStatTable>(sp1StatRes);
    require(stats.spellManaCost.at(69) == 90 && sp1Stats.spellManaCost.at(69) == 45,
            "SP1 balance lowers Totem of Life mana 90 -> 45");
    require(stats.spellManaCost.at(71) == 6 && sp1Stats.spellManaCost.at(71) == 7,
            "SP1 balance adjusts Fireball mana 6 -> 7");
    require(stats.spellRange.at(99) == 16 && sp1Stats.spellRange.at(99) == 12,
            "SP1 balance tightens Fire Attack range 16 -> 12");
    require(stats.creatures.at(3).health == 70 && sp1Stats.creatures.at(3).health == 75 &&
                stats.creatures.at(12).health == 130 && sp1Stats.creatures.at(12).health == 120 &&
                stats.creatures.at(22).health == 125 && sp1Stats.creatures.at(22).health == 170,
            "SP1 balance adjusts Elf (70->75), Vampire (130->120), Eye (125->170) HP");

    // 3. Load mitems.cfg + spells.cfg + Spell Summaries.cfg and verify 100% parity with
    //    canonicalInstalledSpellRecipes() across all 21 ingredients x 3 alignments (63 recipes)!
    auto recRes = loadSpellRecipeCatalog(store, &grimoire);
    require(std::holds_alternative<SpellRecipeCatalog>(recRes), "installed SpellRecipeCatalog loaded");
    const auto& installedRecipes = std::get<SpellRecipeCatalog>(recRes);
    const auto canonical = canonicalInstalledSpellRecipes();
    for (std::uint32_t i = 0; i < kIngredientCount; ++i) {
        require(installedRecipes.ingredients[i].spells == canonical.ingredients[i].spells,
                "installed mitems.cfg spells match canonicalInstalledSpellRecipes()");
        require(installedRecipes.ingredients[i].selectionWeight ==
                    canonical.ingredients[i].selectionWeight,
                "installed mitems.cfg selectionWeight matches canonical table");
    }
    const auto* fireball = installedRecipes.findSpell(71);
    require(fireball && fireball->manaCost == 6 && !fireball->summary.empty(),
            "installed v1.000 Fireball metadata & summary loaded");
    const auto* totemLife = installedRecipes.findSpell(69);
    require(totemLife && totemLife->manaCost == 90,
            "installed v1.000 Totem of Life costs 90 mana");

    auto sp1RecRes = loadSpellRecipeCatalog(store, &grimoire, /*sp1Balance=*/true);
    require(std::holds_alternative<SpellRecipeCatalog>(sp1RecRes),
            "installed SP1 SpellRecipeCatalog loaded");
    const auto& sp1Recipes = std::get<SpellRecipeCatalog>(sp1RecRes);
    const auto* sp1Fireball = sp1Recipes.findSpell(71);
    const auto* sp1TotemLife = sp1Recipes.findSpell(69);
    const auto* sp1Dragon = sp1Recipes.findSpell(18);
    const auto* sp1Griffin = sp1Recipes.findSpell(4);
    const auto* sp1FireAttack = sp1Recipes.findSpell(99);
    require(sp1Fireball && sp1Fireball->manaCost == 7 &&
                sp1TotemLife && sp1TotemLife->manaCost == 45 &&
                sp1Dragon && sp1Dragon->manaCost == 186 &&
                sp1Griffin && sp1Griffin->manaCost == 112 &&
                sp1FireAttack && sp1FireAttack->range == 12,
            "loadSpellRecipeCatalog(sp1Balance=true) must apply SP1 spell balance");

    // 4. Verify GrimoireKnowledgeBook summary against real 148-section catalog across a live
    //    CampaignProgression flow (starter -> battle sightings -> Spell Research -> MNMCAMP v6).
    auto prog = CampaignProgression::startNew();
    const auto startBook = GrimoireKnowledgeBook::fromEntries(prog.spellbook().grimoire);
    const auto startSummary = startBook.summarizeAgainstCatalog(grimoire);
    require(startSummary.size() == 8u, "8 chapter progress entries");
    require(startSummary[0].visibleSections == 4u && startSummary[0].totalSections == 4u,
            "all 4 Introduction entries visible at start");
    require(startSummary[1].visibleSections == 1u && startSummary[1].totalSections == 8u,
            "only Celtic R1 visible in Avalon at start");
    require(startSummary[6].visibleSections == 3u && startSummary[6].totalSections == 21u,
            "3 starter ingredients visible in Magic Items at start");

    // Conquer Celtic R1 (+50 XP, Tincal ingredient 2), research Iron Skin (74) using REAL installed mana costs!
    (void)prog.settleMission({0, 1, 1, true, 1, 50, {2}, {}, 0});
    const auto res = researchSpell(prog, 74, installedRecipes);
    require(res.researched, "researched Iron Skin with real installed SpellRecipeCatalog");

    const auto afterBook = GrimoireKnowledgeBook::fromEntries(prog.spellbook().grimoire);
    const auto afterSummary = afterBook.summarizeAgainstCatalog(grimoire);
    require(afterSummary[1].visibleSections == 3u, "Celtic R1+R2+R3 now visible in Avalon");
    require(afterSummary[6].visibleSections == 4u, "Tincal now visible in Magic Items (4/21)");
    require(afterSummary[5].visibleSections > startSummary[5].visibleSections,
            "researched Iron Skin increased visible Spells count");
}

} // namespace

int main(int argc, char** argv) try {
    testSyntheticGrimoireAndRefusals();
    if (argc >= 2)
        testInstalledGrimoireAndSpellRecipes(argv[1]);
    // Exact Chaos.exe 0x00574c70 (QuickBattle::LoadMItemsSpellTable):
    // G02 null table, G03 missing/empty key preservation, G04..G06 <=-1/>=92 -> 92 clamp, G07 25 slots [Item_0..Item_24].
    {
        const std::string mitemsRaw =
            "[Item_0]\nLawSpell=41\nNeutralSpell=-1\nChaosSpell=99\n"
            "[Item_1]\nLawSpell=\nNeutralSpell=74\n"
            "[Item_24]\nLawSpell=55\nNeutralSpell=92\nChaosSpell=83\n";
        const Bytes mitemsBytes(reinterpret_cast<const std::uint8_t*>(mitemsRaw.data()),
                                reinterpret_cast<const std::uint8_t*>(mitemsRaw.data() + mitemsRaw.size()));
        auto cfgRes = decodeConfig(mitemsBytes);
        require(std::holds_alternative<Config>(cfgRes), "synthetic mitems.cfg decoded");
        const auto& cfg = std::get<Config>(cfgRes);

        // G02: null output pointer succeeds cleanly without dereferencing.
        require(pe32LoadMItemsSpellTable(cfg, nullptr), "pe32LoadMItemsSpellTable null table guard");

        std::array<std::array<std::uint32_t, 3>, kPe32MitemTableSlots> tbl{};
        for (auto& row : tbl)
            row = {77u, 78u, 79u};
        require(pe32LoadMItemsSpellTable(cfg, &tbl), "pe32LoadMItemsSpellTable 25-slot load");
        // Slot 0: valid 41, negative -1 -> 92, >=92 (99) -> 92.
        require(tbl[0][0] == 41u && tbl[0][1] == 92u && tbl[0][2] == 92u,
                "slot 0 clamps <=-1 and >=92 to NO_SPELL sentinel 92");
        // Slot 1: empty LawSpell & missing ChaosSpell preserve prior entries 77 / 79; NeutralSpell=74 applied.
        require(tbl[1][0] == 77u && tbl[1][1] == 74u && tbl[1][2] == 79u,
                "slot 1 preserves existing values on empty/missing keys");
        // Slot 24: 25th slot [Item_24] parsed (G07), 92 clamped to 92.
        require(tbl[24][0] == 55u && tbl[24][1] == 92u && tbl[24][2] == 83u,
                "slot 24 [Item_24] parsed across full 25-slot PE32 loop");
    }

    std::cout << "grimoire-catalog-test: all checks passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "grimoire-catalog-test failed: " << error.what() << '\n';
    return 1;
}
