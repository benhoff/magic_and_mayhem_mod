#include "simulation/grimoire_research.hpp"
#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace mnm::game;

void require(bool cond, const char* msg) {
    if (!cond)
        throw std::runtime_error(msg);
}

void testFlatIndexMappingAndMonotonicBook() {
    require(grimoireFlatIndex(0, 1) == 1u, "Ch0 S001 -> 1");
    require(grimoireFlatIndex(1, 1) == 125u, "Celtic R1 -> 125");
    require(grimoireRegionIndex(0, 8) == 1u * 124u + 8u, "Celtic R8 -> Ch1 S008");
    require(grimoireRegionIndex(1, 12) == 2u * 124u + 12u, "Greek R12 -> Ch2 S012");
    require(grimoireRegionIndex(2, 16) == 3u * 124u + 16u, "Medieval R16 -> Ch3 S016");
    require(!grimoireRegionIndex(0, 9).has_value(), "Celtic 9 ship not playable Grimoire region");

    require(grimoireCreatureIndex(10) == 4u * 124u + 10u, "Redcap -> Ch4 S010");
    require(grimoireCreatureIndex(22) == 5u * 124u + 22u, "Spying Eye -> Ch5 S022");
    require(grimoireSpellIndex(71) == 5u * 124u + 71u, "Fireball -> Ch5 S071");
    require(grimoireSpellIndex(17) == 5u * 124u + 1u, "Summon Croc -> Ch5 S001 Creature Summon");
    require(grimoireIngredientIndex(0) == 6u * 124u + 1u, "Alectorius (0) -> Ch6 S001");
    require(grimoireIngredientIndex(20) == 6u * 124u + 21u, "Diamond (20) -> Ch6 S021");
    require(grimoireArtifactIndex(120) == 7u * 124u + 120u, "The Grail -> Ch7 S120");
    require(!grimoireFlatIndex(8, 1).has_value(), "chapter 8 out of range");
    require(!grimoireFlatIndex(0, 0).has_value(), "section 0 is virtual contents");

    GrimoireKnowledgeBook book;
    require(book.isVisible(0, 1, 0), "level 0 always visible");
    require(!book.isVisible(4, 17, 1), "level 1 Crocodile hidden before observation");
    require(book.observeCreature(17, 1), "first Crocodile observation unlocks level 1");
    require(!book.observeCreature(17, 1), "duplicate level 1 observation is idempotent");
    require(book.observeCreature(17, 3), "higher level 3 upgrades monotonically");
    require(!book.observeCreature(17, 2), "lower level 2 never downgrades");
    require(book.levelOf(4, 17) == 3u, "level remained 3");
    require(book.observeSpell(17, 1), "Summon Croc unlocks Ch5 S001 too");
    require(book.levelOf(5, 1) == 1u, "Creature Summon unlocked");
    require(book.acquireIngredient(2, 1) && book.levelOf(6, 3) == 1u, "Tincal (2) -> Ch6 S003");
    require(book.acquireArtifact(120, 1) && book.levelOf(7, 120) == 1u, "Grail -> Ch7 S120");

    // Verify strictly ascending indices for MNMCAMP v6 compatibility.
    for (std::size_t i = 1; i < book.entries().size(); ++i) {
        require(book.entries()[i].index > book.entries()[i - 1].index,
                "Grimoire entries strictly ascending");
        require(book.entries()[i].level >= 1 && book.entries()[i].level <= 4,
                "Grimoire levels in 1..4");
    }
}

void testCampaignGrimoireProgressionAndSpellResearch() {
    const auto recipes = canonicalInstalledSpellRecipes();
    auto prog = CampaignProgression::startNew();

    // Starter campaign seeds Ch1 S001 (Forest of Pain), starter ingredients {1,3,4} -> Ch6 S002/004/005,
    // and starter spells {1,14,71} -> Ch4 S001/014 + Ch5 S001/071.
    require(prog.grimoireLevel(*grimoireRegionIndex(0, 1)) == 1u, "Celtic R1 seeded");
    require(prog.grimoireLevel(*grimoireRegionIndex(0, 2)) == 0u, "Celtic R2 not yet discovered");
    require(prog.grimoireLevel(*grimoireIngredientIndex(1)) == 1u, "Brimstone seeded in Ch6");
    require(prog.grimoireLevel(*grimoireIngredientIndex(3)) == 1u, "Mandrake seeded in Ch6");
    require(prog.grimoireLevel(*grimoireIngredientIndex(4)) == 1u, "Holly seeded in Ch6");
    require(prog.grimoireLevel(*grimoireCreatureIndex(1)) == 1u, "Brownie seeded in Ch4");
    require(prog.grimoireLevel(*grimoireSpellIndex(71)) == 1u, "Fireball seeded in Ch5");

    // Equip Brimstone (1) on Law (0) -> Cure (41); Mandrake (3) on Chaos (2) -> Redcap (10);
    // Holly (4) on Neutral (1) -> Faun (19).
    require(prog.equipIngredient(0, 0, 1), "equip Brimstone Law");
    require(prog.equipIngredient(2, 0, 3), "equip Mandrake Chaos");
    require(prog.equipIngredient(1, 0, 4), "equip Holly Neutral");
    const auto activeSpells = resolveEquippedRecipeSpells(prog.spellbook(), recipes);
    require(activeSpells == std::vector<std::uint32_t>({10, 19, 41}),
            "equipped talismans resolve to Redcap(10), Faun(19), Cure(41)");

    // Syncing equipped talismans discovers those recipe spells & their Grimoire entries!
    const auto synced = syncEquippedTalismanRecipes(prog, recipes);
    require(synced == std::vector<std::uint32_t>({10, 19, 41}), "synced 3 equipped recipe spells");
    require(prog.grimoireLevel(*grimoireSpellIndex(41)) == 1u, "Cure unlocked in Grimoire");
    require(prog.grimoireLevel(*grimoireCreatureIndex(19)) == 1u, "Faun unlocked in Grimoire");

    // Victory in Celtic Region 1 (+50 XP, Tincal ingredient 2, Grail artifact 120):
    // unlocks Celtic R1 + adjacent Celtic R2 & R3, Tincal (Ch6 S003), and Grail (Ch7 S120).
    const auto win1 = prog.settleMission({0, 1, 1, true, 501, 50, {2, 120}, {}, +1});
    require(win1.applied && win1.firstClear, "Celtic R1 conquered");
    require(prog.grimoireLevel(*grimoireRegionIndex(0, 2)) == 1u, "adjacent Celtic R2 unlocked");
    require(prog.grimoireLevel(*grimoireRegionIndex(0, 3)) == 1u, "adjacent Celtic R3 unlocked");
    require(prog.grimoireLevel(*grimoireRegionIndex(0, 4)) == 0u, "non-adjacent Celtic R4 still locked");
    require(prog.grimoireLevel(*grimoireIngredientIndex(2)) == 1u, "Tincal unlocked in Ch6");
    require(prog.grimoireLevel(*grimoireArtifactIndex(120)) == 1u, "Grail unlocked in Ch7");

    // Battle sightings feed directly into persistent Grimoire entries (including Spying Eye 22 -> Ch5 S022).
    const auto seenCount = prog.recordBattleObservations({17, 22}, {72}, {27});
    require(seenCount == 4u, "observed Crocodile, Spying Eye, Lightning, Syrinx Pipes");
    require(prog.grimoireLevel(*grimoireCreatureIndex(17)) == 1u, "Crocodile sighted");
    require(prog.grimoireLevel(*grimoireCreatureIndex(22)) == 1u, "Spying Eye sighted in Ch5 S022");
    require(prog.grimoireLevel(*grimoireSpellIndex(72)) == 1u, "Lightning sighted");
    require(prog.grimoireLevel(*grimoireArtifactIndex(27)) == 1u, "Syrinx Pipes sighted");

    // Spell Research: Tincal (ingredient 2) produces Iron Skin (74, Law), Magic Sphere (73, Neutral),
    // Gorgon Stare (46, Chaos). Player owns Tincal, has 1/1/1 talismans, and 50 XP!
    const auto candidates = listSpellResearchCandidates(prog, recipes);
    require(candidates.size() == 63u, "all 63 mitems.cfg recipes enumerated");
    require(canResearchSpell(prog, 74, recipes), "Iron Skin (Tincal+Law) researchable");
    require(!canResearchSpell(prog, 6, recipes), "Phoenix (unowned Alectorius) refused");
    require(!canResearchSpell(prog, 71, recipes), "already-learned Fireball refused");

    const auto xpBefore = prog.experience();
    const auto res = researchSpell(prog, 74, recipes);
    require(res.researched && res.spellId == 74u && res.xpSpent > 0u, "researched Iron Skin");
    require(prog.experience() == xpBefore - res.xpSpent, "XP deducted atomically");
    require(prog.grimoireLevel(*grimoireSpellIndex(74)) == 1u, "Iron Skin unlocked in Grimoire Ch5");
    require(!canResearchSpell(prog, 74, recipes), "cannot research Iron Skin twice");

    // Refusal when XP is too low: spend remaining XP on Gorgon Stare (46) then attempt Magic Sphere (73).
    const auto res2 = researchSpell(prog, 46, recipes);
    require(res2.researched, "researched Gorgon Stare");
    require(prog.experience() < nativeSpellResearchXpCost(73, recipes), "remaining XP below cost");
    require(!canResearchSpell(prog, 73, recipes), "insufficient XP refuses Magic Sphere");
    require(!researchSpell(prog, 73, recipes).researched, "researchSpell refuses when XP insufficient");

    // Cold MNMCAMP v6 roundtrip preserves ALL Grimoire entries and researched spells byte-identically!
    const auto bytes = prog.exportBytes();
    const auto restored = CampaignProgression::importBytes(bytes);
    require(restored.spellbook().grimoire.size() == prog.spellbook().grimoire.size(),
            "MNMCAMP v6 preserved Grimoire entry count");
    require(restored.grimoireLevel(*grimoireSpellIndex(74)) == 1u &&
                restored.grimoireLevel(*grimoireArtifactIndex(120)) == 1u &&
                restored.grimoireLevel(*grimoireRegionIndex(0, 2)) == 1u,
            "MNMCAMP v6 preserved all researched spells, artifacts, and region knowledge");
    require(restored.exportBytes() == bytes, "MNMCAMP v6 re-encodes byte-identically");
}

} // namespace

int main() try {
    testFlatIndexMappingAndMonotonicBook();
    testCampaignGrimoireProgressionAndSpellResearch();
    std::cout << "grimoire-research-test: all checks passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "grimoire-research-test failed: " << error.what() << '\n';
    return 1;
}
