#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace mnm::game {

// Pure-native static PE32 Empirical AI Utility Fusion (CFG/Encrypted/ai.cfg,
// 0x00407F60..0x0040EE61) and Creature/Species Profile Scorer (0x0040F1B0,
// 0x0044220F, 0x005244F0, 0x0040E2D0, 0x0040E460, 0x00520620).

// ===========================================================================
// PE32 Empirical AI Utility Fusion (CFG/Encrypted/ai.cfg, 0x00407F60..0x0040EE61)
// ===========================================================================
inline constexpr std::size_t kPe32AiSlotCount = 130u;
inline constexpr std::int32_t kPe32AiSpellCastMaxRange = 200; // 0xC8

inline constexpr std::int32_t kPe32AiSlotScManaRemaining = 125;
inline constexpr std::int32_t kPe32AiSlotScManaDelay = 126;
inline constexpr std::int32_t kPe32AiSlotScSpellCost = 127;
inline constexpr std::int32_t kPe32AiSlotScRangeUsed = 128;
inline constexpr std::int32_t kPe32AiSlotScDHealth = 129;
inline constexpr std::int32_t kPe32AiSlotScChance = 130;

// 1-based [1..130] center/spread arrays mirroring Chaos.exe BSS globals
// g_aiCenter (0x005F8260 + 4*slot) and g_aiSpread (0x005F87F0 + 4*slot).
struct Pe32AiSlotTable {
    std::array<float, kPe32AiSlotCount + 1u> center{};
    std::array<float, kPe32AiSlotCount + 1u> spread{};
    std::array<bool, kPe32AiSlotCount + 1u> populated{};

    void setSlot(std::size_t slot, float c, float s) noexcept;
    bool hasSlot(std::size_t slot) const noexcept;
};

std::optional<std::size_t> pe32AiSlotForKey(std::string_view key) noexcept;
Pe32AiSlotTable pe32CanonicalAiSlotTable() noexcept;

double pe32AiNormalizeFactor(std::int32_t value,
                             float center,
                             float spread,
                             bool invert = false) noexcept;

double pe32AiNormalizeContinuous(double value,
                                 double center,
                                 double spread,
                                 bool invert = false) noexcept;

double pe32AiScaleOddsTanh(double val, double exponent) noexcept;

void pe32AiCombineNormalized(double norm,
                             double weight,
                             double& totalWeight,
                             double& accumulator) noexcept;

void pe32AiCombineFactor(std::int32_t signedSlot,
                         std::int32_t value,
                         double weight,
                         double& totalWeight,
                         double& accumulator,
                         const Pe32AiSlotTable& table) noexcept;

double pe32AiBayesPriorTransform(double score, double priorP) noexcept;

struct Pe32AiSpellCastInput {
    std::int32_t manaFp8 = 0;
    std::int32_t castRange = 0;
    std::int32_t spellManaCost = 0;
    std::int32_t castCount = 1;
    double spellPriorP = 1.0;
    std::uint32_t rngRaw = 50u; // 50 yields 0.000 deterministic jitter
    double initialTotalWeight = 1.0;
    double initialScore = 0.0;
    bool applyJitter = true;
};

double pe32AiScoreSpellCast(const Pe32AiSpellCastInput& input,
                            const Pe32AiSlotTable& table) noexcept;

double pe32AiApplyPersonalityBias(double score, std::int32_t preferencePct) noexcept;

// ===========================================================================
// PE32 Creature/Species Profile Scorer (0x0040F1B0, 0x0044220F, 0x005244F0)
// ===========================================================================
inline constexpr std::uint32_t kPe32AiSpeciesHellHound = 8u;
inline constexpr std::uint32_t kPe32AiSpeciesChampOfLaw = 20u;
inline constexpr std::int32_t kPe32AiSpecialLrcRating = 10;

struct Pe32AiCreatureMetrics {
    std::uint32_t species = 0u;
    std::int32_t health = 0;          // +0xE4
    std::int32_t maxSpeed = 0;        // CreatureDef+0x589 (before haste/slow 0x520620)
    std::int32_t magicResist = 0;     // +0x84
    std::int32_t intelligence = 0;    // +0x88
    std::int32_t bravery = 0;         // CreatureDef+0x5C5
    bool isUndead = false;            // +0xF8
    bool canFly = false;              // +0x104
    bool isWizard = false;            // 0x411E50
    bool stunnedOrBlocked = false;    // +0x7C (halves OG strength contributions)
    bool isIllusion = false;          // +0x7C illusion flag
    bool onPowerPoint = false;        // +0xFC producing mana on Place of Power
    bool ironSkin = false;            // +0x90
    bool bloodlust = false;           // +0x94
    bool hasted = false;              // +0x778 > 0 (0x520620 doubles speed)
    bool slowed = false;              // +0x77C > 0 (0x520620 halves speed)
    std::int32_t giantPct = 0;        // +0x8ED
    std::int32_t rank = 0;            // +0x124 (0=common, 1=Lord, 2=King)
    bool hasExcalibur = false;        // +0x7CD == 1
    bool hasScythianBow = false;      // +0x7CD == 2
    std::array<std::int32_t, 28> hthRow{}; // CreatureDef+0x1A0 (HTH_Matrix[species][0..27])
    std::array<std::int32_t, 28> lrcRow{}; // CreatureDef+0x280 (LRC_Matrix[species][0..27])
};

struct Pe32AiStrengthModifiers {
    std::int32_t lordBonusPct = 50;   // [0x5E1910] (chaos.cfg LordDamageBonus)
    std::int32_t kingBonusPct = 100;  // [0x5E1914] (chaos.cfg KingDamageBonus)
    std::int32_t ironSkinPct = 50;    // [0x6BE2DE] (IronSkin mitigation %)
    std::int32_t excaliburBonus = 0;  // [0x6BFD88]
    std::int32_t scythianBowBonus = 0; // [0x6C27C7]
};

struct Pe32AiEnemySpellCounters {
    bool gooeyBlob = false;    // SPELL_33 -> +18 (w=1.0)
    bool tangleVine = false;   // SPELL_35 -> +18 (w=1.0)
    bool bury = false;         // SPELL_38 -> if undead: -16 (w=2.0), +8 (w=1.0)
    bool earthbind = false;    // SPELL_44 -> -18 (w=1.0)
    bool gorgonStare = false;  // SPELL_46 -> +8 (w=1.0)
    bool subversion = false;   // SPELL_54 -> +8 (w=4.0)
    bool judgement = false;    // SPELL_81 -> +8 (w=4.0)
    bool lure = false;         // SPELL_50 -> +13 (w=1.0)
    bool terror = false;       // SPELL_76 -> +27 (w=1.0)
    bool magicMist = false;    // SPELL_77 -> +13 (w=1.0)
    bool totemOfFear = false;  // SPELL_91 -> +27 (w=1.0)
    bool lorelei = false;      // SPELL_92 -> +13 (w=1.0)
    bool pestilence = false;   // SPELL_65 -> +16 (w=1.0)
};

std::int32_t pe32AiEffectiveSpeed(const Pe32AiCreatureMetrics& creature) noexcept;

std::int32_t pe32AiSpecificHthVs(const Pe32AiCreatureMetrics& attacker,
                                 std::uint32_t targetSpecies,
                                 bool targetIsUndead,
                                 bool targetIronSkin,
                                 const Pe32AiStrengthModifiers& mods = {}) noexcept;

std::int32_t pe32AiSpecificLrcVs(const Pe32AiCreatureMetrics& attacker,
                                 std::uint32_t targetSpecies,
                                 bool targetIsUndead,
                                 bool targetIronSkin,
                                 const Pe32AiStrengthModifiers& mods = {}) noexcept;

std::int32_t pe32AiGeneralHthStrength(const Pe32AiCreatureMetrics& creature,
                                      std::uint32_t undeadSpeciesMask,
                                      bool applyStunHalf = false,
                                      const Pe32AiStrengthModifiers& mods = {}) noexcept;

std::int32_t pe32AiGeneralLrcStrength(const Pe32AiCreatureMetrics& creature,
                                      std::uint32_t undeadSpeciesMask,
                                      bool applyStunHalf = false,
                                      const Pe32AiStrengthModifiers& mods = {}) noexcept;

double pe32AiComputeSummonBaseScore(const std::vector<Pe32AiCreatureMetrics>& friendlyGroup,
                                    const std::vector<Pe32AiCreatureMetrics>& enemyGroup,
                                    std::uint32_t undeadSpeciesMask,
                                    const Pe32AiSlotTable& table,
                                    const Pe32AiStrengthModifiers& mods = {}) noexcept;

struct Pe32AiCreatureProfileInput {
    Pe32AiCreatureMetrics candidate;
    std::vector<Pe32AiCreatureMetrics> friendlyGroup;
    std::vector<Pe32AiCreatureMetrics> enemyGroup;
    std::vector<Pe32AiCreatureMetrics> threatGroup;
    std::int32_t casterDanger = 0; // 0x00523240(caster, 0)
    double baseScore = 0.0;        // arg5 ([esi+0x251] from 0x0044220F in Kind 15)
    std::uint32_t undeadSpeciesMask = 0u;
    std::vector<Pe32AiEnemySpellCounters> hostileEnemySpells;
    Pe32AiStrengthModifiers mods{};
};

struct Pe32AiCreatureProfileBreakdown {
    double utilityScore = 0.0; // Role 1: scout / fast utility (esp+0x20)
    double meleeScore = 0.0;   // Role 2: fast striker / low-danger counter (esp+0x1C)
    double tankScore = -1.0;   // Role 3: high-danger tank (-1.0 for species 8) (esp+0x18)
    double finalScore = 0.0;   // max(utility, melee, tank) + enemy spell counters (w=50)
};

Pe32AiCreatureProfileBreakdown pe32AiScoreCreatureProfile(
    const Pe32AiCreatureProfileInput& input,
    const Pe32AiSlotTable& table) noexcept;

} // namespace mnm::game
