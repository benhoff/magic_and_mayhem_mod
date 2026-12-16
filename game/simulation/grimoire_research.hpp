#pragma once
#include "../../assets/grimoire_catalog.hpp"
#include "campaign_progression.hpp"
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace mnm::game {

// Exact Grimoire flat index helpers (chapter * 124 + section, 0..1239) matching
// Interface/Grimoire/Grimoire.txt and MNMCAMP v6 CampaignGrimoireEntry::index.
std::optional<std::uint16_t> grimoireFlatIndex(std::uint8_t chapter, std::uint16_t section);
std::optional<std::uint16_t> grimoireRegionIndex(std::uint32_t realmIndex,
                                                 std::uint32_t localRegionId);
// Species 1..21 & 23 map to Chapter 4 (Creatures); species 22 (Spying Eye) maps to Chapter 5 S022.
std::optional<std::uint16_t> grimoireCreatureIndex(std::uint32_t speciesId);
// Summon spells 1..21 & 23 map to Chapter 5 S001 (Creature Summon); other spells map to Ch 5 S<id>.
std::optional<std::uint16_t> grimoireSpellIndex(std::uint32_t spellId);
// Magic ingredients 0..20 map to Chapter 6 S001..S021 (ingredientId + 1).
std::optional<std::uint16_t> grimoireIngredientIndex(std::uint32_t ingredientId);
// Artifacts 1..122 map to Chapter 7 S<artifactId>.
std::optional<std::uint16_t> grimoireArtifactIndex(std::uint32_t artifactId);

// Canonical built-in 21-ingredient x 3-alignment recipe catalog matching installed
// CFG/Encrypted/mitems.cfg so headless game/ tests require no installed media.
assets::SpellRecipeCatalog canonicalInstalledSpellRecipes();

// Resolves all castable spell IDs produced by currently equipped (alignment, ingredient)
// talisman assignments in a CampaignSpellbookState.
std::vector<std::uint32_t> resolveEquippedRecipeSpells(
    const CampaignSpellbookState& spellbook,
    const assets::SpellRecipeCatalog& recipes);

struct GrimoireChapterProgress {
    std::uint8_t chapter = 0;
    std::string title;
    std::size_t visibleSections = 0;
    std::size_t totalSections = 0;
};

// Monotonic Grimoire knowledge ledger backed directly by strictly-ascending
// MNMCAMP v6 CampaignGrimoireEntry records (index < 1240, level 1..4).
class GrimoireKnowledgeBook {
public:
    GrimoireKnowledgeBook() = default;
    static GrimoireKnowledgeBook fromEntries(const std::vector<CampaignGrimoireEntry>& entries);

    std::uint8_t levelOf(std::uint16_t flatIndex) const;
    std::uint8_t levelOf(std::uint8_t chapter, std::uint16_t section) const;
    bool isVisible(std::uint8_t chapter, std::uint16_t section, std::uint8_t requiredLevel) const;

    // Monotonically raises entry level (clamped to 1..4); returns true if increased.
    bool unlockFlat(std::uint16_t flatIndex, std::uint8_t minLevel = 1);
    bool unlock(std::uint8_t chapter, std::uint16_t section, std::uint8_t minLevel = 1);

    bool discoverRegion(std::uint32_t realmIndex,
                        std::uint32_t localRegionId,
                        std::uint8_t level = 1);
    bool observeCreature(std::uint32_t speciesId, std::uint8_t level = 1);
    bool observeSpell(std::uint32_t spellId, std::uint8_t level = 1);
    bool acquireIngredient(std::uint32_t ingredientId, std::uint8_t level = 1);
    bool acquireArtifact(std::uint32_t artifactId, std::uint8_t level = 1);

    std::size_t unlockedCount() const { return entries_.size(); }
    const std::vector<CampaignGrimoireEntry>& entries() const { return entries_; }

    std::vector<GrimoireChapterProgress> summarizeAgainstCatalog(
        const assets::GrimoireCatalog& catalog) const;

private:
    std::vector<CampaignGrimoireEntry> entries_;
};

// Explicit native Spell Research policy built on installed mitems.cfg / spells.cfg recipes.
// Research XP costs are a deterministic native policy, separate from unrecovered PE32 costs.
struct SpellResearchCandidate {
    std::uint32_t spellId = 0;
    std::string name;
    std::string summary;
    std::uint32_t ingredientId = 0;
    std::string ingredientName;
    std::uint32_t alignment = 1; // 0=Law, 1=Neutral, 2=Chaos
    std::int32_t manaCost = 0;
    std::uint64_t xpCost = 0;
    bool alreadyLearned = false;
    bool hasIngredient = false;
    bool hasTalisman = false;
    bool hasExperience = false;
    bool canResearch = false;
};

struct SpellResearchReceipt {
    bool researched = false;
    std::uint32_t spellId = 0;
    std::uint64_t xpSpent = 0;
    std::vector<std::uint16_t> unlockedGrimoireIndices;
};

enum class SpellDiscoveryMode : std::uint8_t {
    nativeXpResearch = 0,     // Explicit native XP-cost Spell Research policy
    pe32FreePortmanteau = 1,  // Original SpellBox.CPP free (0 XP) ingredient-in-talisman discovery
};

std::uint64_t nativeSpellResearchXpCost(std::uint32_t spellId,
                                        const assets::SpellRecipeCatalog& recipes);

std::vector<SpellResearchCandidate> listSpellResearchCandidates(
    const CampaignProgression& progression,
    const assets::SpellRecipeCatalog& recipes,
    SpellDiscoveryMode mode = SpellDiscoveryMode::nativeXpResearch);

bool canResearchSpell(const CampaignProgression& progression,
                      std::uint32_t spellId,
                      const assets::SpellRecipeCatalog& recipes,
                      SpellDiscoveryMode mode = SpellDiscoveryMode::nativeXpResearch);

SpellResearchReceipt researchSpell(CampaignProgression& progression,
                                   std::uint32_t spellId,
                                   const assets::SpellRecipeCatalog& recipes,
                                   SpellDiscoveryMode mode = SpellDiscoveryMode::nativeXpResearch);

// Direct original Portmanteau discovery (SpellBox.CPP): free (0 XP) unlock of the spell
// produced by (ingredientId, alignment) when both the ingredient and alignment talisman are owned.
SpellResearchReceipt discoverPortmanteauSpell(CampaignProgression& progression,
                                              std::uint32_t ingredientId,
                                              std::uint32_t alignment,
                                              const assets::SpellRecipeCatalog& recipes);

// Unlocks spells & Grimoire entries corresponding to all currently equipped
// (alignment, ingredient) talisman slots in CampaignProgression.
std::vector<std::uint32_t> syncEquippedTalismanRecipes(
    CampaignProgression& progression,
    const assets::SpellRecipeCatalog& recipes);

} // namespace mnm::game
