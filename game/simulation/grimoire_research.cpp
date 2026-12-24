#include "grimoire_research.hpp"
#include <algorithm>
#include <array>
#include <set>
#include <utility>

namespace mnm::game {
namespace {

std::optional<std::pair<std::uint32_t, std::uint32_t>> findRecipeForSpell(
    const assets::SpellRecipeCatalog& recipes,
    std::uint32_t spellId) {
    for (std::uint32_t ing = 0; ing < assets::kIngredientCount; ++ing) {
        for (std::uint32_t al = 0; al < 3u; ++al) {
            if (recipes.ingredients[ing].spells[al] == spellId)
                return std::make_pair(ing, al);
        }
    }
    return std::nullopt;
}

bool containsU32(const std::vector<std::uint32_t>& vec, std::uint32_t val) {
    return std::find(vec.begin(), vec.end(), val) != vec.end();
}

} // namespace

std::optional<std::uint16_t> grimoireFlatIndex(std::uint8_t chapter, std::uint16_t section) {
    if (chapter >= assets::kGrimoireChapterCount || section == 0 ||
        section >= assets::kGrimoireSectionStride) {
        return std::nullopt;
    }
    const std::uint32_t idx =
        static_cast<std::uint32_t>(chapter) * assets::kGrimoireSectionStride + section;
    if (idx >= assets::kGrimoireMaxFlatIndex)
        return std::nullopt;
    return static_cast<std::uint16_t>(idx);
}

std::optional<std::uint16_t> grimoireRegionIndex(std::uint32_t realmIndex,
                                                 std::uint32_t localRegionId) {
    if (!globalCampaignRegionId(realmIndex, localRegionId).has_value())
        return std::nullopt;
    return grimoireFlatIndex(static_cast<std::uint8_t>(realmIndex + 1u),
                             static_cast<std::uint16_t>(localRegionId));
}

std::optional<std::uint16_t> grimoireCreatureIndex(std::uint32_t speciesId) {
    if (speciesId == 0u || speciesId > 23u)
        return std::nullopt;
    // In Interface/Grimoire/Grimoire.txt, Spying Eye (22) lives in Chapter 5 (Spells) S022.
    if (speciesId == 22u)
        return grimoireFlatIndex(5u, 22u);
    return grimoireFlatIndex(4u, static_cast<std::uint16_t>(speciesId));
}

std::optional<std::uint16_t> grimoireSpellIndex(std::uint32_t spellId) {
    if (spellId == 0u || spellId > 103u)
        return std::nullopt;
    if (spellId == 22u)
        return grimoireFlatIndex(5u, 22u);
    if (spellId <= 23u)
        return grimoireFlatIndex(5u, 1u); // Creature Summon
    return grimoireFlatIndex(5u, static_cast<std::uint16_t>(spellId));
}

std::optional<std::uint16_t> grimoireIngredientIndex(std::uint32_t ingredientId) {
    if (ingredientId >= assets::kIngredientCount)
        return std::nullopt;
    return grimoireFlatIndex(6u, static_cast<std::uint16_t>(ingredientId + 1u));
}

std::optional<std::uint16_t> grimoireArtifactIndex(std::uint32_t artifactId) {
    if (artifactId == 0u || artifactId >= assets::kGrimoireSectionStride)
        return std::nullopt;
    return grimoireFlatIndex(7u, static_cast<std::uint16_t>(artifactId));
}

assets::SpellRecipeCatalog canonicalInstalledSpellRecipes() {
    struct RawItem {
        const char* name;
        std::int32_t weight;
        std::uint32_t law;
        std::uint32_t neutral;
        std::uint32_t chaos;
    };
    // Exact 21 x 3 table from installed CFG/Encrypted/mitems.cfg.
    static constexpr std::array<RawItem, assets::kIngredientCount> kItems{{
        {"Alectorius",          100,  6, 17,  8},
        {"Brimstone",           150, 41, 71, 52},
        {"Tincal",               50, 74, 73, 46},
        {"Mandrake",            200,  1, 15, 10},
        {"Holly",               150,  3, 19, 14},
        {"Laurel",               50, 83, 34, 35},
        {"Phosphorus",           50, 54, 82, 79},
        {"Hemlock",              50, 69, 72, 65},
        {"Belladonna",           50, 68, 80, 75},
        {"Clover",              100,  7, 16, 11},
        {"Galactides",          100,  2, 22, 13},
        {"Bloodstone",          100,  4, 21,  9},
        {"Blue Zircon",          50, 43, 85, 86},
        {"Valerian",             50, 50, 44, 42},
        {"Salamanders Feather",  50, 84, 88, 58},
        {"Calundronius",         50, 92, 70, 91},
        {"Silver",               40, 81, 55, 62},
        {"Mistletoe",            50, 78, 87, 33},
        {"Iron",                 50, 38, 77, 76},
        {"Sardonyx",            100,  5, 60, 12},
        {"Diamond",             100, 20, 18, 23},
    }};

    assets::SpellRecipeCatalog cat;
    for (std::uint32_t i = 0; i < assets::kIngredientCount; ++i) {
        // Exact 0x00574f50 SelectionWeight clamp [0, 100] (clamped sum = 1,490).
        cat.ingredients[i] = {i, kItems[i].name,
                              pe32ClampMitemSelectionWeight(kItems[i].weight),
                              {kItems[i].law, kItems[i].neutral, kItems[i].chaos}};
        for (std::uint32_t al = 0; al < 3u; ++al) {
            const std::uint32_t sp = cat.ingredients[i].spells[al];
            assets::SpellCatalogEntry entry;
            entry.spellId = sp;
            entry.name = "Spell " + std::to_string(sp);
            entry.manaCost = 20;
            entry.alignment = al;
            if (sp >= 1u && sp <= 23u)
                entry.summonSpeciesId = sp;
            cat.spells.emplace(sp, std::move(entry));
        }
    }
    return cat;
}

std::vector<std::uint32_t> resolveEquippedRecipeSpells(
    const CampaignSpellbookState& spellbook,
    const assets::SpellRecipeCatalog& recipes) {
    std::set<std::uint32_t> active;
    for (const auto& slot : spellbook.equippedTalismans) {
        if (slot.ingredient >= assets::kIngredientCount || slot.alignment >= 3u)
            continue;
        const std::uint32_t sp = recipes.ingredients[slot.ingredient].spells[slot.alignment];
        if (sp >= 1u && sp <= 103u)
            active.insert(sp);
    }
    return std::vector<std::uint32_t>(active.begin(), active.end());
}

GrimoireKnowledgeBook GrimoireKnowledgeBook::fromEntries(
    const std::vector<CampaignGrimoireEntry>& entries) {
    GrimoireKnowledgeBook book;
    for (const auto& e : entries)
        (void)book.unlockFlat(e.index, e.level);
    return book;
}

std::uint8_t GrimoireKnowledgeBook::levelOf(std::uint16_t flatIndex) const {
    if (flatIndex >= assets::kGrimoireMaxFlatIndex)
        return 0u;
    const auto it = std::lower_bound(
        entries_.begin(), entries_.end(), flatIndex,
        [](const CampaignGrimoireEntry& e, std::uint16_t idx) { return e.index < idx; });
    if (it != entries_.end() && it->index == flatIndex)
        return it->level;
    return 0u;
}

std::uint8_t GrimoireKnowledgeBook::levelOf(std::uint8_t chapter, std::uint16_t section) const {
    const auto idx = grimoireFlatIndex(chapter, section);
    return idx ? levelOf(*idx) : 0u;
}

bool GrimoireKnowledgeBook::isVisible(std::uint8_t chapter,
                                      std::uint16_t section,
                                      std::uint8_t requiredLevel) const {
    if (requiredLevel == 0u)
        return true;
    return levelOf(chapter, section) >= requiredLevel;
}

bool GrimoireKnowledgeBook::unlockFlat(std::uint16_t flatIndex, std::uint8_t minLevel) {
    if (flatIndex >= assets::kGrimoireMaxFlatIndex || minLevel == 0u)
        return false;
    const std::uint8_t clamped = std::min<std::uint8_t>(minLevel, 4u);
    auto it = std::lower_bound(
        entries_.begin(), entries_.end(), flatIndex,
        [](const CampaignGrimoireEntry& e, std::uint16_t idx) { return e.index < idx; });
    if (it != entries_.end() && it->index == flatIndex) {
        if (it->level >= clamped)
            return false;
        it->level = clamped;
        return true;
    }
    entries_.insert(it, CampaignGrimoireEntry{flatIndex, clamped});
    return true;
}

bool GrimoireKnowledgeBook::unlock(std::uint8_t chapter,
                                   std::uint16_t section,
                                   std::uint8_t minLevel) {
    const auto idx = grimoireFlatIndex(chapter, section);
    return idx ? unlockFlat(*idx, minLevel) : false;
}

bool GrimoireKnowledgeBook::discoverRegion(std::uint32_t realmIndex,
                                           std::uint32_t localRegionId,
                                           std::uint8_t level) {
    const auto idx = grimoireRegionIndex(realmIndex, localRegionId);
    return idx ? unlockFlat(*idx, level) : false;
}

bool GrimoireKnowledgeBook::observeCreature(std::uint32_t speciesId, std::uint8_t level) {
    const auto idx = grimoireCreatureIndex(speciesId);
    return idx ? unlockFlat(*idx, level) : false;
}

bool GrimoireKnowledgeBook::observeSpell(std::uint32_t spellId, std::uint8_t level) {
    bool changed = false;
    if (const auto spIdx = grimoireSpellIndex(spellId))
        changed = unlockFlat(*spIdx, level) || changed;
    if (spellId >= 1u && spellId <= 23u && spellId != 22u) {
        if (const auto crIdx = grimoireCreatureIndex(spellId))
            changed = unlockFlat(*crIdx, level) || changed;
    }
    return changed;
}

bool GrimoireKnowledgeBook::acquireIngredient(std::uint32_t ingredientId, std::uint8_t level) {
    const auto idx = grimoireIngredientIndex(ingredientId);
    return idx ? unlockFlat(*idx, level) : false;
}

bool GrimoireKnowledgeBook::acquireArtifact(std::uint32_t artifactId, std::uint8_t level) {
    const auto idx = grimoireArtifactIndex(artifactId);
    return idx ? unlockFlat(*idx, level) : false;
}

std::vector<GrimoireChapterProgress> GrimoireKnowledgeBook::summarizeAgainstCatalog(
    const assets::GrimoireCatalog& catalog) const {
    std::vector<GrimoireChapterProgress> summary;
    summary.reserve(assets::kGrimoireChapterCount);
    for (std::uint8_t ch = 0; ch < assets::kGrimoireChapterCount; ++ch) {
        const auto& chapter = catalog.chapters[ch];
        GrimoireChapterProgress p;
        p.chapter = ch;
        p.title = chapter.title;
        p.totalSections = chapter.sections.size();
        for (const auto& sec : chapter.sections) {
            const std::uint8_t minLvl = sec.levels.empty() ? 0u : sec.levels.begin()->first;
            if (isVisible(ch, sec.section, minLvl))
                ++p.visibleSections;
        }
        summary.push_back(std::move(p));
    }
    return summary;
}

std::uint64_t nativeSpellResearchXpCost(std::uint32_t spellId,
                                        const assets::SpellRecipeCatalog& recipes) {
    std::int32_t mana = 20;
    if (const auto it = recipes.spells.find(spellId); it != recipes.spells.end() && it->second.manaCost > 0)
        mana = it->second.manaCost;
    // Deterministic native policy: clamp to [10, 60] and round up to a 5-XP step.
    const std::int32_t clamped = std::clamp(mana, 10, 60);
    return static_cast<std::uint64_t>(((clamped + 4) / 5) * 5);
}

std::vector<SpellResearchCandidate> listSpellResearchCandidates(
    const CampaignProgression& progression,
    const assets::SpellRecipeCatalog& recipes,
    SpellDiscoveryMode mode) {
    const auto& sb = progression.spellbook();
    std::vector<SpellResearchCandidate> out;
    out.reserve(assets::kIngredientCount * 3u);

    for (std::uint32_t ing = 0; ing < assets::kIngredientCount; ++ing) {
        const auto& rec = recipes.ingredients[ing];
        const bool ownsIng = containsU32(sb.ownedIngredients, ing);
        for (std::uint32_t al = 0; al < 3u; ++al) {
            const std::uint32_t sp = rec.spells[al];
            if (sp == 0u || sp > 103u)
                continue;
            SpellResearchCandidate cand;
            cand.spellId = sp;
            cand.ingredientId = ing;
            cand.ingredientName = rec.name;
            cand.alignment = al;
            if (const auto it = recipes.spells.find(sp); it != recipes.spells.end()) {
                cand.name = it->second.name;
                cand.summary = it->second.summary;
                cand.manaCost = it->second.manaCost;
            } else {
                cand.name = "Spell " + std::to_string(sp);
            }
            cand.xpCost = (mode == SpellDiscoveryMode::pe32FreePortmanteau)
                              ? 0u
                              : nativeSpellResearchXpCost(sp, recipes);
            cand.alreadyLearned = containsU32(sb.unlockedSpells, sp);
            cand.hasIngredient = ownsIng;
            cand.hasTalisman = sb.talismanCounts[al] > 0u;
            cand.hasExperience = progression.experience() >= cand.xpCost;
            cand.canResearch =
                !cand.alreadyLearned && cand.hasIngredient && cand.hasTalisman && cand.hasExperience;
            out.push_back(std::move(cand));
        }
    }
    return out;
}

bool canResearchSpell(const CampaignProgression& progression,
                      std::uint32_t spellId,
                      const assets::SpellRecipeCatalog& recipes,
                      SpellDiscoveryMode mode) {
    const auto recOpt = findRecipeForSpell(recipes, spellId);
    if (!recOpt)
        return false;
    const auto [ing, al] = *recOpt;
    const auto& sb = progression.spellbook();
    if (containsU32(sb.unlockedSpells, spellId))
        return false;
    if (!containsU32(sb.ownedIngredients, ing))
        return false;
    if (sb.talismanCounts[al] == 0u)
        return false;
    if (mode == SpellDiscoveryMode::pe32FreePortmanteau)
        return true;
    return progression.experience() >= nativeSpellResearchXpCost(spellId, recipes);
}

SpellResearchReceipt researchSpell(CampaignProgression& progression,
                                   std::uint32_t spellId,
                                   const assets::SpellRecipeCatalog& recipes,
                                   SpellDiscoveryMode mode) {
    SpellResearchReceipt receipt;
    receipt.spellId = spellId;
    if (!canResearchSpell(progression, spellId, recipes, mode))
        return receipt;

    const auto recOpt = findRecipeForSpell(recipes, spellId);
    const std::uint64_t cost = (mode == SpellDiscoveryMode::pe32FreePortmanteau)
                                   ? 0u
                                   : nativeSpellResearchXpCost(spellId, recipes);
    const auto beforeEntries = progression.spellbook().grimoire;

    if (!progression.unlockSpell(spellId, cost))
        return receipt;
    if (recOpt) {
        if (const auto ingIdx = grimoireIngredientIndex(recOpt->first))
            (void)progression.unlockGrimoireFlat(*ingIdx, 1u);
    }

    receipt.researched = true;
    receipt.xpSpent = cost;
    for (const auto& after : progression.spellbook().grimoire) {
        const auto prevIt = std::lower_bound(
            beforeEntries.begin(), beforeEntries.end(), after.index,
            [](const CampaignGrimoireEntry& e, std::uint16_t idx) { return e.index < idx; });
        if (prevIt == beforeEntries.end() || prevIt->index != after.index ||
            prevIt->level < after.level) {
            receipt.unlockedGrimoireIndices.push_back(after.index);
        }
    }
    return receipt;
}

SpellResearchReceipt discoverPortmanteauSpell(CampaignProgression& progression,
                                              std::uint32_t ingredientId,
                                              std::uint32_t alignment,
                                              const assets::SpellRecipeCatalog& recipes) {
    SpellResearchReceipt receipt;
    if (ingredientId >= assets::kIngredientCount || alignment >= 3u)
        return receipt;
    const std::uint32_t spellId = recipes.ingredients[ingredientId].spells[alignment];
    if (spellId == 0u || spellId > 103u)
        return receipt;
    return researchSpell(progression, spellId, recipes, SpellDiscoveryMode::pe32FreePortmanteau);
}

std::vector<std::uint32_t> syncEquippedTalismanRecipes(
    CampaignProgression& progression,
    const assets::SpellRecipeCatalog& recipes) {
    std::vector<std::uint32_t> newlyUnlocked;
    const auto activeSpells = resolveEquippedRecipeSpells(progression.spellbook(), recipes);
    for (std::uint32_t sp : activeSpells) {
        if (progression.unlockSpell(sp, 0u))
            newlyUnlocked.push_back(sp);
    }
    return newlyUnlocked;
}

} // namespace mnm::game
