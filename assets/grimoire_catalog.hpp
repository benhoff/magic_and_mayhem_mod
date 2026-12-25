#pragma once
#include "persistence.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace mnm::assets {

constexpr std::uint32_t kGrimoireChapterCount = 8;
constexpr std::uint32_t kGrimoireSectionStride = 124;
constexpr std::uint32_t kGrimoireMaxFlatIndex = 1240; // 10 * 124 in MNMCAMP / .sav
constexpr std::uint32_t kIngredientCount = 21;
constexpr std::uint32_t kPe32MitemTableSlots = 25; // Chaos.exe 0x00574c70 [Item_0..Item_24]
constexpr std::uint32_t kPe32MitemNoSpell = 92;    // Chaos.exe 0x00574dd5 NO_SPELL sentinel (0x5c)

enum class GrimoireDynamicKind {
    manaCost,
    spellRange,
    health,
    hth,
    lrc,
    fireRange,
    magicResist,
    intelligence,
    bravery,
    viewRange,
    weight,
    groundSpeed,
    flyingSpeed,
    unknown,
};

const char* grimoireDynamicKindName(GrimoireDynamicKind kind);

struct GrimoireDynamicField {
    std::string label;
    GrimoireDynamicKind kind = GrimoireDynamicKind::unknown;
    std::uint32_t primaryId = 0;
    std::uint32_t secondaryId = 0;
    std::string rawDirective;
};

struct GrimoireLevelContent {
    std::uint8_t level = 0; // 0..4
    std::vector<std::string> pages;
    std::vector<GrimoireDynamicField> dynamicFields;
};

struct GrimoireSection {
    std::uint8_t chapter = 0;  // 0..7
    std::uint16_t section = 0; // 1..123
    std::uint16_t flatIndex = 0;
    std::uint32_t icon = 0;
    std::string title;
    std::map<std::uint8_t, GrimoireLevelContent> levels;

    std::uint8_t minLevel() const;
    std::uint8_t maxLevel() const;
};

struct GrimoireChapter {
    std::uint8_t index = 0;
    std::uint32_t icon = 0;
    std::string title;
    bool sorted = false;
    std::vector<GrimoireSection> sections;
};

struct GrimoireCatalog {
    std::array<GrimoireChapter, kGrimoireChapterCount> chapters{};

    const GrimoireSection* findSection(std::uint8_t chapter, std::uint16_t section) const;
    const GrimoireSection* findByFlatIndex(std::uint16_t flatIndex) const;
    std::size_t sectionCount() const;
    std::size_t dynamicFieldCount() const;
};

struct GrimoireCatalogLimits {
    std::uint32_t inputBytes = 512 * 1024;
    std::uint32_t maxSections = 512;
    std::uint32_t maxPagesPerLevel = 16;
    std::uint32_t maxDynamicPerLevel = 64;
    std::uint32_t maxPageBytes = 65536;
};

// Decodes Interface/Grimoire/Grimoire.txt (and optional Grimoire.cfg sort flags)
// into an owned, Qt-free GrimoireCatalog preserving all 8 chapters, levels, pages,
// and structured ~D dynamic stat directives.
PersistenceResult<GrimoireCatalog> decodeGrimoireCatalog(
    const Bytes& grimoireTxtBytes,
    const Config* grimoireCfg = nullptr,
    const GrimoireCatalogLimits& limits = {});
PersistenceResult<GrimoireCatalog> loadGrimoireCatalog(
    const AssetStore& store,
    const GrimoireCatalogLimits& limits = {});

struct GrimoireCreatureStats {
    std::int32_t health = 0;
    std::int32_t fireRange = 0;
    std::int32_t viewRange = 0;
    std::int32_t magicResist = 0;
    std::int32_t intelligence = 0;
    std::int32_t weight = 0;
    std::int32_t groundSpeed = 0;
    std::int32_t flyingSpeed = 0;
    std::int32_t bravery = 0;
};

struct GrimoireStatTable {
    std::map<std::uint32_t, std::int32_t> spellManaCost;
    std::map<std::uint32_t, std::int32_t> spellRange;
    std::map<std::uint32_t, GrimoireCreatureStats> creatures;
    std::array<std::array<std::int32_t, 28>, 28> hthMatrix{};
    std::array<std::array<std::int32_t, 28>, 28> lrcMatrix{};
    bool hasHthMatrix = false;
    bool hasLrcMatrix = false;
};

PersistenceResult<GrimoireStatTable> decodeGrimoireStatTable(
    const Config& spellsCfg,
    const Config& creatureCfg,
    const Config& hthCfg);
PersistenceResult<GrimoireStatTable> loadGrimoireStatTable(const AssetStore& store,
                                                           bool sp1Balance = false);

std::optional<std::int32_t> resolveGrimoireDynamicValue(
    const GrimoireStatTable& stats,
    const GrimoireDynamicField& field);

struct IngredientRecipe {
    std::uint32_t ingredientId = 0; // 0..20
    std::string name;
    std::int32_t selectionWeight = 0;
    std::array<std::uint32_t, 3> spells{}; // 0=Law, 1=Neutral, 2=Chaos
};

struct SpellCatalogEntry {
    std::uint32_t spellId = 0;
    std::string name;
    std::string summary;
    std::int32_t manaCost = 0;
    std::int32_t range = 0;
    std::uint32_t alignment = 1; // 0=Law, 1=Neutral, 2=Chaos
    std::int32_t balanceAmount = 0;
    std::int32_t spellBoxSound = -1; // CFG/Encrypted/spells.cfg SpellBoxSound (<9999)
    std::optional<std::uint32_t> summonSpeciesId;
};

struct SpellRecipeCatalog {
    std::array<IngredientRecipe, kIngredientCount> ingredients{};
    // Exact Chaos.exe 0x00574c70 25-slot [Item_0..Item_24] Law/Neutral/Chaos spell table.
    std::array<std::array<std::uint32_t, 3>, kPe32MitemTableSlots> pe32MitemSpellTable{};
    std::map<std::uint32_t, SpellCatalogEntry> spells;

    std::optional<std::uint32_t> spellForRecipe(std::uint32_t ingredientId,
                                                std::uint32_t alignment) const;
    // Returns (ingredientId, alignment) if spellId is produced by a mitems.cfg recipe.
    std::optional<std::pair<std::uint32_t, std::uint32_t>> recipeForSpell(
        std::uint32_t spellId) const;
    const SpellCatalogEntry* findSpell(std::uint32_t spellId) const;
};

PersistenceResult<SpellRecipeCatalog> decodeSpellRecipeCatalog(
    const Config& mitemsCfg,
    const Config& spellsCfg,
    const Config* summariesCfg = nullptr,
    const GrimoireCatalog* grimoire = nullptr);
PersistenceResult<SpellRecipeCatalog> loadSpellRecipeCatalog(
    const AssetStore& store,
    const GrimoireCatalog* grimoire = nullptr,
    bool sp1Balance = false);

// Exact Chaos.exe 0x00574c70 (QuickBattle::LoadMItemsSpellTable):
// Loops 25 slots [Item_0..Item_24]; returns immediately if outTable is null (G02);
// preserves existing slot entry when LawSpell/NeutralSpell/ChaosSpell is absent or empty (G03);
// clamps parsed values <= -1 or >= 92 to NO_SPELL sentinel 92 (G04..G06).
bool pe32LoadMItemsSpellTable(
    const Config& mitemsCfg,
    std::array<std::array<std::uint32_t, 3>, kPe32MitemTableSlots>* outTable);

// Exact 0x0057a8bc (>=2KB #17 G03): parses spells.cfg [SPELL_N] MagicItemsNeeded
// comma-separated list and optional NoRequired count.
struct Pe32SpellMagicItemsNeeded {
    std::vector<std::string> itemTokens;
    std::int32_t noRequired = 0;
};

Pe32SpellMagicItemsNeeded parsePe32SpellMagicItemsNeeded(
    const Config& spellsCfg,
    std::uint32_t spellId);

} // namespace mnm::assets
