#pragma once

#include "pe32_ai_utility.hpp"
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <vector>

namespace mnm::game {

// PE32 Brain1 group-metric evaluator (0x0040B420), batch combiner (0x0040EBA0),
// ally healing/buffs (41, 74, 85, 42, 78, 84, 83, 82, 55), and enemy debuffs
// (46, 54, 44, 80, 50).

struct Pe32AiFactorSpec {
    std::int32_t signedSlot = 0; // +/- 1..124
    double weight = 0.0;
};

struct Pe32AiGroupEvalContext {
    std::uint32_t undeadSpeciesMask = 0u;
    std::int32_t waCreatureCount = 0;   // slot 113 WA_NCREATURES
    std::int32_t waMana = 0;            // slot 118 WA_MANA (manaFp8 >> 8)
    std::int32_t waMaxMana = 0;         // slot 119 WA_MAXMANA
    std::int32_t waManaGain = 0;        // slot 120 WA_MANA_GAIN
    std::int32_t waWizardDanger = 0;    // slot 122 WA_WIZARD_DANGER
    std::int32_t waWizardHealth = 0;    // slot 123 WA_WIZARD_HEALTH
    std::int32_t waWizardMaxHealth = 0; // slot 124 WA_WIZARD_MAXHEALTH
    std::int32_t manaGainPerPop = 33;   // 0x0040B7C4: 1000 * ManaRecovery / ManaRecoveryDelay
    Pe32AiStrengthModifiers mods{};
};

// Exact 0x0040B420 metric evaluation for any OG/EG/WA slot used by brain1 evaluators.
std::int32_t pe32AiEvalGroupMetric(
    std::size_t slot,
    const std::vector<Pe32AiCreatureMetrics>& ownGroup,
    const std::vector<Pe32AiCreatureMetrics>& enemyGroup,
    const Pe32AiGroupEvalContext& ctx) noexcept;

// Exact 0x0040EBA0 variadic batch combiner folding (signedSlot, weight) pairs
// through pe32AiEvalGroupMetric + pe32AiCombineFactor.
void pe32AiCombineGroupFactors(
    const std::vector<Pe32AiCreatureMetrics>& ownGroup,
    const std::vector<Pe32AiCreatureMetrics>& enemyGroup,
    std::initializer_list<Pe32AiFactorSpec> factors,
    double& totalWeight,
    double& accumulator,
    const Pe32AiSlotTable& table,
    const Pe32AiGroupEvalContext& ctx) noexcept;

// Unified result produced by every PE32 brain1 spell evaluator before/after 0x0040EC70.
struct Pe32AiSpellEvalResult {
    bool admissible = false;
    bool instantMaxScore = false; // Exact PE32 early return 1.0f (e.g. affordable wizard kill)
    double rawScore = 0.0;        // Pre-0x0040EC70 hyperbolic accumulator [-1, 1]
    double totalWeight = 0.0;     // Pre-0x0040EC70 accumulated factor weight
    double finalScore = -1.0;     // Post-0x0040EC70 final score [-1, 1]
};

struct Pe32AiSpellCastCommon {
    std::int32_t manaFp8 = 0;
    std::int32_t castRange = 0;
    std::int32_t spellManaCost = 0;
    std::int32_t castCount = 1;
    double spellPriorP = 1.0;
    // Optional OwnerBrain PRNG (0x006a29d8) draw callback for exact 0x0040ED48
    // +/-0.05 score jitter during live Brain 1 evaluation. Null in unit tests.
    std::uint32_t (*rngNext)(void*) noexcept = nullptr;
    void* rngCtx = nullptr;
};

// Finalizes raw (score, weight) through exact 0x0040EC70 (applyJitter = false),
// honoring instantMaxScore early return when set.
Pe32AiSpellEvalResult pe32AiFinalizeSpellEval(
    bool admissible,
    bool instantMaxScore,
    double rawScore,
    double totalWeight,
    const Pe32AiSpellCastCommon& cast,
    const Pe32AiSlotTable& table) noexcept;

// ---------------------------------------------------------------------------
// 1. Ally Healing & Protection / Buffs (41, 74, 85, 42, 78, 84, 83, 82, 55)
// ---------------------------------------------------------------------------
struct Pe32AiCureInput {
    Pe32AiCreatureMetrics target;
    std::int32_t maxHealth = 1;
    std::int32_t healing = 100;
    std::int32_t recentDamage = 0;
    bool curePriority = false; // Poison / Gorgon / urgent status
    std::vector<Pe32AiCreatureMetrics> threats;
    Pe32AiGroupEvalContext ctx{};
    Pe32AiSpellCastCommon cast{};
};
Pe32AiSpellEvalResult pe32AiScoreCure(
    const Pe32AiCureInput& in, const Pe32AiSlotTable& table) noexcept;

struct Pe32AiAllyBuffInput {
    Pe32AiCreatureMetrics target;
    bool targetIsCaster = false;
    std::int32_t regionalDanger = 0;
    std::vector<Pe32AiCreatureMetrics> threats;
    std::vector<Pe32AiCreatureMetrics> areaAllies;
    std::vector<Pe32AiCreatureMetrics> areaEnemies;
    // Blood Lust (42) optional active-buff decay terms & attack-stance flag:
    double defenseRemainingRatio = 0.0; // [0, 1]
    double secondaryRemainingRatio = 0.0;
    bool attackTaskActive = true;
    Pe32AiGroupEvalContext ctx{};
    Pe32AiSpellCastCommon cast{};
};

Pe32AiSpellEvalResult pe32AiScoreIronSkin(
    const Pe32AiAllyBuffInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreInvisibility(
    const Pe32AiAllyBuffInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreBloodLust(
    const Pe32AiAllyBuffInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreScythianBow(
    const Pe32AiAllyBuffInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreOrnithopter(
    const Pe32AiAllyBuffInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreExcalibur(
    const Pe32AiAllyBuffInput& in, const Pe32AiSlotTable& table) noexcept;

struct Pe32AiHasteInput {
    bool isSelfMoveHaste = false; // owner_campaign_movement_spells.cpp vs group_haste.cpp
    std::int32_t travelDistance = 0;
    std::int32_t bonusCount = 0;  // 0..3 (retreating / distressed / attacking)
    std::vector<Pe32AiCreatureMetrics> targetGroup;
    std::vector<Pe32AiCreatureMetrics> enemyGroup;
    Pe32AiGroupEvalContext ctx{};
    Pe32AiSpellCastCommon cast{};
};
Pe32AiSpellEvalResult pe32AiScoreHaste(
    const Pe32AiHasteInput& in, const Pe32AiSlotTable& table) noexcept;

struct Pe32AiTeleportInput {
    std::optional<Pe32AiCreatureMetrics> caster; // Exact 0x004512a7 direct-threat friendly subject
    std::int32_t casterHealth = 1;
    std::int32_t casterMaxHealth = 1;
    std::int32_t travelDistance = 0;
    std::int32_t departureDanger = 0;
    std::int32_t destinationDanger = 0;
    std::int32_t bonusCount = 0; // retreat / distressed / attack order bonuses
    std::vector<Pe32AiCreatureMetrics> directThreats;
    std::vector<Pe32AiCreatureMetrics> areaAllies;
    std::vector<Pe32AiCreatureMetrics> areaEnemies;
    Pe32AiGroupEvalContext ctx{};
    Pe32AiSpellCastCommon cast{};
};
Pe32AiSpellEvalResult pe32AiScoreTeleport(
    const Pe32AiTeleportInput& in, const Pe32AiSlotTable& table) noexcept;

// ---------------------------------------------------------------------------
// 2. Enemy Control & Debuffs (46, 54, 44, 80, 50)
// ---------------------------------------------------------------------------
struct Pe32AiTargetDebuffInput {
    Pe32AiCreatureMetrics caster;
    Pe32AiCreatureMetrics target;
    std::int32_t distance = 0;
    std::int32_t expectedDamage = 0; // Gorgon damage / drop damage / Subversion benefit
    bool pressured = false;
    bool targetAirborne = false;     // Earthbind (44)
    std::vector<Pe32AiCreatureMetrics> areaAllies;
    std::vector<Pe32AiCreatureMetrics> areaEnemies;
    // Subversion (54) specific:
    double creatureProfileScore = 0.0;
    std::int32_t spellStrength = 10;
    std::int32_t statusBonusValue = 0;
    std::int32_t maxMana = 100;
    Pe32AiGroupEvalContext ctx{};
    Pe32AiSpellCastCommon cast{};
};

Pe32AiSpellEvalResult pe32AiScoreGorgonStare(
    const Pe32AiTargetDebuffInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreSubversion(
    const Pe32AiTargetDebuffInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreEarthbind(
    const Pe32AiTargetDebuffInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreLevitate(
    const Pe32AiTargetDebuffInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreLure(
    const Pe32AiTargetDebuffInput& in, const Pe32AiSlotTable& table) noexcept;

} // namespace mnm::game
