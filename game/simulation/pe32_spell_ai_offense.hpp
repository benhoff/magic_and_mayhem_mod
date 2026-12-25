#pragma once

#include "pe32_spell_ai_support.hpp"
#include <cstdint>
#include <optional>
#include <vector>

namespace mnm::game {

// PE32 Brain1 offensive bolts/lightning, area/bombardment/terrain/hazards,
// totems (69, 70, 91, 92), sacrifice (79, 60), and Illusion (86) evaluators.

// ---------------------------------------------------------------------------
// 3. Direct Projectiles & Lightning (71, 87, 72, 73)
// ---------------------------------------------------------------------------
struct Pe32AiBoltInput {
    Pe32AiCreatureMetrics caster;
    Pe32AiCreatureMetrics target;
    std::int32_t baseDamage = 0;
    std::int32_t netDamage = 0;       // Chain Lightning / Magic Sphere predicted net damage
    std::int32_t wizardHits = 0;      // Enemy wizards hit
    std::int32_t affordableHits = 0;  // Enemy wizards killable with current mana
    std::int32_t protectionPct = 50;  // IronSkin mitigation %
    bool targetProtected = false;
    bool targetPetrified = false;     // Exact 0x00445085 (+0xa0 == 1) shatter/zero gate
    std::int32_t petrifiedThreshold = 80; // SpellDef[46].Damage (0x006B9577)
    std::vector<Pe32AiCreatureMetrics> contextAllies;
    std::vector<Pe32AiCreatureMetrics> contextEnemies;
    Pe32AiGroupEvalContext ctx{};
    Pe32AiSpellCastCommon cast{};
};

Pe32AiSpellEvalResult pe32AiScoreFireball(
    const Pe32AiBoltInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreChainLightning(
    const Pe32AiBoltInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreLightning(
    const Pe32AiBoltInput& in, const Pe32AiSlotTable& table) noexcept;
// Exact Chaos.exe 0x00444d2a (owner_campaign_lightning.cpp::effectScore):
// scores Lightning (72) against a hostile Totem of Life (69) or Guardian (70).
Pe32AiSpellEvalResult pe32AiScoreLightningTotemEffect(
    bool isTotemOfLife,
    std::int32_t baseDamage,
    const std::vector<Pe32AiCreatureMetrics>& areaAllies,
    const std::vector<Pe32AiCreatureMetrics>& areaEnemies,
    const Pe32AiGroupEvalContext& ctx,
    const Pe32AiSpellCastCommon& cast,
    const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreMagicSphere(
    const Pe32AiBoltInput& in, const Pe32AiSlotTable& table) noexcept;

// ---------------------------------------------------------------------------
// 4. Fire / Bombardment / Area Damage / Terrain / Hazards (58,62/89,34,88,65,81,38,43,76,77,68,75,33,35)
// ---------------------------------------------------------------------------
struct Pe32AiAreaSpellInput {
    Pe32AiCreatureMetrics caster;
    std::optional<Pe32AiCreatureMetrics> primaryTarget;
    std::int32_t netImpact = 0;      // Exact PE32 forecast net damage/benefit
    std::int32_t wizardHits = 0;
    bool affordableWizardKill = false;
    std::int32_t distance = 0;
    bool pressured = false;
    bool knowsCure = false;          // Pestilence (65) +0.1 bonus
    std::int32_t maxMana = 100;
    std::vector<Pe32AiCreatureMetrics> affectedAllies;
    std::vector<Pe32AiCreatureMetrics> affectedEnemies;
    std::vector<Pe32AiCreatureMetrics> contextAllies;
    std::vector<Pe32AiCreatureMetrics> contextEnemies;
    Pe32AiGroupEvalContext ctx{};
    Pe32AiSpellCastCommon cast{};
};

Pe32AiSpellEvalResult pe32AiScoreFire(
    const Pe32AiAreaSpellInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreSuperFireball(
    const Pe32AiAreaSpellInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreBombardment(
    bool isMeteorShower, const Pe32AiAreaSpellInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScorePestilence(
    const Pe32AiAreaSpellInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreJudgement(
    const Pe32AiAreaSpellInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreTerrainSpell(
    bool isBury, const Pe32AiAreaSpellInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreMagicMist(
    const Pe32AiAreaSpellInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreTerror(
    const Pe32AiAreaSpellInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreSloth(
    const Pe32AiAreaSpellInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreTornado(
    const Pe32AiAreaSpellInput& in, const Pe32AiSlotTable& table) noexcept;
Pe32AiSpellEvalResult pe32AiScoreEntangling(
    const Pe32AiAreaSpellInput& in, const Pe32AiSlotTable& table) noexcept;

// ---------------------------------------------------------------------------
// 5. Summoned Effects / Totems (69, 70, 91, 92)
// ---------------------------------------------------------------------------
enum class Pe32AiTotemSpellKind : std::uint8_t {
    totemOfLife = 69,
    guardian = 70,
    totemOfFear = 91,
    lorelei = 92,
};

struct Pe32AiTotemInput {
    Pe32AiTotemSpellKind kind = Pe32AiTotemSpellKind::guardian;
    bool regionalPlacement = true; // true = enemy cluster, false = owned cluster
    std::int32_t casterDanger = 0;
    std::int32_t totemHealingBenefit = 0; // Totem of Life (69) missing-HP/status sum
    std::int32_t maxMana = 100;
    bool overlapLorelei = false;
    bool overlapAlliedGuardian = false;
    bool overlapEnemyGuardian = false;
    bool overlapPestilence = false;
    bool hasFollowupSpell = false; // Lorelei knows 34/58/62/75/88
    bool pressured = false;
    std::vector<Pe32AiCreatureMetrics> affectedAllies;
    std::vector<Pe32AiCreatureMetrics> affectedEnemies;
    Pe32AiGroupEvalContext ctx{};
    Pe32AiSpellCastCommon cast{};
};
Pe32AiSpellEvalResult pe32AiScoreTotemEffect(
    const Pe32AiTotemInput& in, const Pe32AiSlotTable& table) noexcept;

// ---------------------------------------------------------------------------
// 6. Sacrifice & Illusion (79 Lucifer's Farewell, 60 Unsummon, 86 Illusion)
// ---------------------------------------------------------------------------
struct Pe32AiLucifersFarewellInput {
    Pe32AiCreatureMetrics target;
    std::int32_t baseDamage = 50;
    std::int32_t healthScale = 1; // target.health * healthScale added up to cap 150
    std::int32_t ironSkinPct = 50;
    std::vector<Pe32AiCreatureMetrics> collateralEnemies;
    std::vector<Pe32AiCreatureMetrics> collateralAllies;
    std::vector<Pe32AiCreatureMetrics> threats;
    Pe32AiGroupEvalContext ctx{};
    Pe32AiSpellCastCommon cast{};
};
Pe32AiSpellEvalResult pe32AiScoreLucifersFarewell(
    const Pe32AiLucifersFarewellInput& in, const Pe32AiSlotTable& table) noexcept;

struct Pe32AiUnsummonInput {
    std::int32_t maxMana = 100;
    std::int32_t casterDanger = 0;
    std::int32_t targetDistance = 0;
    bool targetHoldingOrIdle = false;
    std::vector<Pe32AiCreatureMetrics> ownedGroup;
    std::vector<Pe32AiCreatureMetrics> enemyGroup;
    Pe32AiGroupEvalContext ctx{};
    Pe32AiSpellCastCommon cast{};
};
Pe32AiSpellEvalResult pe32AiScoreUnsummon(
    const Pe32AiUnsummonInput& in, const Pe32AiSlotTable& table) noexcept;

struct Pe32AiIllusionInput {
    double creatureProfileScore = 0.0; // From 0x0040F1B0
    std::int32_t disenchantHostileCount = 0; // Hostile owners observed with SPELL_43 (0x0045E363)
    std::vector<Pe32AiCreatureMetrics> ownedGroup;
    std::vector<Pe32AiCreatureMetrics> enemyGroup;
    Pe32AiGroupEvalContext ctx{};
    Pe32AiSpellCastCommon cast{};
};
Pe32AiSpellEvalResult pe32AiScoreIllusion(
    const Pe32AiIllusionInput& in, const Pe32AiSlotTable& table) noexcept;

} // namespace mnm::game
