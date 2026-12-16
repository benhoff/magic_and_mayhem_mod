#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace mnm::game {

// Exact static PE32 progression, difficulty, rating, Character Screen upgrade,
// wizard level, creature rank booster, and death mana refund formulas recovered
// from No-CD Chaos.exe (SHA-256 40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168).
// See research/runtime/pe32-difficulty-research-upgrade-formulas.md.
//
// Note: These rules implement exact static PE32 disassembly formulas in pure native C++17
// without Wine/Qt/PE32 hooks. Live runtime equivalence claims remain separate verification gates.

// Exact C / x86 idiv signed 32-bit integer division truncating toward zero.
// Throws std::invalid_argument on denominator == 0.
std::int32_t pe32DivTrunc(std::int32_t numerator, std::int32_t denominator);

// 7 contiguous int32_t[4] arrays loaded from CFG/Encrypted/chaos.cfg [DIFFICULTY]
// at 0x004e7622..0x004e7c50 (0x006e1fac..0x006e2018).
struct Pe32DifficultyTable {
    std::array<std::int32_t, 4> healthModify{-5, 0, 25, 55};
    std::array<std::int32_t, 4> manaModify{-25, 0, 25, 50};
    std::array<std::int32_t, 4> controlModify{-25, 0, 10, 20};
    std::array<std::int32_t, 4> magicResistModify{-20, 0, 25, 50};
    std::array<std::int32_t, 4> intelligenceModify{-20, 0, 25, 50};
    std::array<std::int32_t, 4> combatModify{-50, 0, 50, 100};
    std::array<std::int32_t, 4> aiRandomness{60, 15, 0, 0};
};

// Canonical table matching installed working/game-nocd/CFG/Encrypted/chaos.cfg.
Pe32DifficultyTable canonicalPe32DifficultyTable();

// Parses [DIFFICULTY] keys from decoded chaos.cfg INI text, falling back to
// canonical defaults for any omitted key.
Pe32DifficultyTable parsePe32DifficultyTableFromChaosCfg(std::string_view iniText);

// The 6 wizard fields modified at 0x005929ae..0x00592b33 (+0x40, +0x3c, +0x44, +0x48, +0x4c, +0x50).
struct Pe32WizardStats {
    std::int32_t health = 200;
    std::int32_t mana = 50;
    std::int32_t controlLimit = 15;
    std::int32_t magicResist = 45;
    std::int32_t intelligence = 45;
    std::int32_t combatRating = 0;

    bool operator==(const Pe32WizardStats& other) const {
        return health == other.health && mana == other.mana &&
               controlLimit == other.controlLimit && magicResist == other.magicResist &&
               intelligence == other.intelligence && combatRating == other.combatRating;
    }
    bool operator!=(const Pe32WizardStats& other) const { return !(*this == other); }
};

// Exact 0x005929ae..0x00592b33 single-stat scaling formula:
//   if wizardDifficultyModifier == 0 || gameMode != 0: return baseStat
//   effPct = trunc((tablePct * wizardDifficultyModifier) / 100)
//   delta  = trunc((baseStat * effPct) / 100)
//   return baseStat + delta
// Typical installed .wzd DifficultyModifier values:
//   0 = player/fixed wizard, +100 = enemy AI wizard, -50 = allied AI wizard (24 installed files).
std::int32_t applyPe32DifficultyStat(std::int32_t baseStat,
                                     std::int32_t tablePct,
                                     std::int32_t wizardDifficultyModifier,
                                     std::int32_t gameMode = 0);

Pe32WizardStats applyPe32DifficultyStats(
    const Pe32WizardStats& base,
    std::uint32_t difficulty,
    std::int32_t wizardDifficultyModifier,
    std::int32_t gameMode = 0,
    const Pe32DifficultyTable& table = canonicalPe32DifficultyTable());

// Exact 0x00423a21..0x00423a5c AIRandomness lookup and roll:
//   ((rawPrngValue & 0x7fffffff) % 100) < table.aiRandomness[difficulty]
std::int32_t pe32AiRandomnessPct(
    std::uint32_t difficulty,
    const Pe32DifficultyTable& table = canonicalPe32DifficultyTable());

bool pe32ShouldUseRandomAiDecision(
    std::uint32_t rawPrngValue,
    std::uint32_t difficulty,
    const Pe32DifficultyTable& table = canonicalPe32DifficultyTable());

// Exact scenario script inclusive difficulty gate (0x0046bd10..0x0046bd8f, 0x00565606, 0x0056c741).
// minDifficulty == -1 or maxDifficulty == -1 means unbounded on that side.
bool pe32ScenarioDifficultyAllows(std::uint32_t difficulty,
                                  std::int32_t minDifficulty,
                                  std::int32_t maxDifficulty);

// Exact Campaign Rating accumulator & 4-tier formatter (0x00474571..0x0047459a, 0x00474b60..0x00474c56).
// Globals 0x006e2034 (ratingMax) and 0x006e2038 (ratingEarned):
//   On victory:
//     ratingMax    += 4 * maxRegionXp
//     ratingEarned += (difficulty + 1) * earnedMissionXp
//   Formatter:
//     quarter = ratingMax / 4
//     tier 0 (Initiate):   score <= quarter     -> (score * 100) / quarter
//     tier 1 (Apprentice): score <= 2 * quarter -> (score * 100) / (2 * quarter)
//     tier 2 (Adept):      score <= 3 * quarter -> (score * 100) / (3 * quarter)
//     tier 3 (Wizard):     score >  3 * quarter -> (score * 100) / ratingMax
struct Pe32CampaignRatingSummary {
    std::uint32_t tierIndex = 0; // 0=Initiate, 1=Apprentice, 2=Adept, 3=Wizard
    const char* tierName = "Initiate";
    std::int32_t percent = 0;
    std::string formattedLabel = "Rating: Initiate (0%)";
};

struct Pe32CampaignRating {
    std::int32_t ratingMax = 0;    // 0x006e2034
    std::int32_t ratingEarned = 0; // 0x006e2038

    void reset() {
        ratingMax = 0;
        ratingEarned = 0;
    }

    void recordVictory(std::int32_t maxRegionXp,
                       std::int32_t earnedMissionXp,
                       std::uint32_t difficulty);

    Pe32CampaignRatingSummary evaluate() const;

    bool operator==(const Pe32CampaignRating& other) const {
        return ratingMax == other.ratingMax && ratingEarned == other.ratingEarned;
    }
    bool operator!=(const Pe32CampaignRating& other) const { return !(*this == other); }
};

// Exact Character Screen upgrade curve (0x004b5d10 + Interface/CharacterScreen/screen (Character Screen).cfg).
// Note: Magic Resistance and Intelligence are NOT purchasable on the original Character Screen.
enum class Pe32CharacterStat {
    mana,
    health,
    controlLimit,
    talismanLaw,
    talismanNeutral,
    talismanChaos,
};

struct Pe32CharacterUpgradeSpec {
    std::int32_t minimum = 0;
    std::int32_t maximum = 0;
    std::int32_t increment = 1;
    double initial = 0.0;
    double linear = 0.0;
    double exponential = 1.0;
};

Pe32CharacterUpgradeSpec canonicalPe32CharacterUpgradeSpec(Pe32CharacterStat stat);

// Exact 0x004b5d10 formula:
//   index = pe32DivTrunc(currentValue, spec.increment) + (isIncrease ? 1 : 0)
//   price = trunc(spec.initial + pow(double(index) * spec.linear, spec.exponential))
std::int32_t pe32CharacterUpgradePrice(std::int32_t currentValue,
                                       const Pe32CharacterUpgradeSpec& spec,
                                       bool isIncrease = true);

// Exact [MANA_SYSTEM] & [WIZARD_LEVEL] runtime constants from CFG/Encrypted/chaos.cfg
// (0x004e59c0..0x004e5fe5, clamped to [1, 100] for scalar fields).
// Note: HealthReduction (0x005e190c), DamagePoints (0x005e1918), and MPUpgradeLevel (0x006e000c)
// are write-only in Chaos.exe with zero runtime readers and are omitted from active rules.
struct Pe32ManaSystemRules {
    std::int32_t manaGeneration = 20;    // 0x005e1900 (% of cast cost refunded on creature death)
    std::int32_t manaRecoveryDelay = 30; // 0x005e1904 (frames between mana recovery ticks)
    std::int32_t manaRecovery = 1;       // 0x005e1908 (base mana recovered per tick)
    std::int32_t lordBooster = 50;       // 0x005e1910 (+% stat bonus at rank 1 Lord)
    std::int32_t kingBooster = 100;      // 0x005e1914 (+% stat bonus at rank 2 King)
    std::array<std::int32_t, 5> spUpgradeLevels{4, 8, 14, 20, 28}; // 0x006c4764..0x006c4774
};

Pe32ManaSystemRules canonicalPe32ManaSystemRules();
Pe32ManaSystemRules parsePe32ManaSystemRulesFromChaosCfg(std::string_view iniText);

// Exact 0x00593a90..0x00593aff Wizard Level progression from regions conquered (Levels 1..6).
std::uint32_t pe32WizardLevelForRegions(
    std::size_t regionsConquered,
    const Pe32ManaSystemRules& rules = canonicalPe32ManaSystemRules());

// Exact 0x00507661..0x005076a8 Lord (rank == 1) / King (rank == 2) creature stat booster:
//   stat + (stat * booster) / 100 (for non-negative stats; rank 0 returns baseStat unchanged).
std::int32_t pe32ApplyCreatureRankBooster(
    std::int32_t baseStat,
    std::uint32_t creatureRank,
    const Pe32ManaSystemRules& rules = canonicalPe32ManaSystemRules());

// Exact 0x0050799f..0x005079b7 creature death mana refund:
//   ((castingCost * manaGeneration) / 100) << 8 in 24.8 fixed-point mana units.
std::int32_t pe32DeathManaRefundWhole(
    std::int32_t castingCost,
    const Pe32ManaSystemRules& rules = canonicalPe32ManaSystemRules());

std::int32_t pe32DeathManaRefundFp8(
    std::int32_t castingCost,
    const Pe32ManaSystemRules& rules = canonicalPe32ManaSystemRules());

} // namespace mnm::game
