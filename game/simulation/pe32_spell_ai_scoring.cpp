#include "pe32_spell_ai_scoring.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <queue>
#include <unordered_map>

namespace mnm::game {
namespace {

std::int32_t meanSpecificHthPairs(const std::vector<Pe32AiCreatureMetrics>& attackers,
                                  const std::vector<Pe32AiCreatureMetrics>& targets,
                                  bool applyAttackerStunHalf,
                                  const Pe32AiStrengthModifiers& mods) noexcept {
    if (attackers.empty() || targets.empty())
        return 0;
    std::int64_t total = 0;
    std::int64_t count = 0;
    for (const auto& a : attackers) {
        std::int64_t sum = 0;
        for (const auto& t : targets) {
            sum += pe32AiSpecificHthVs(a, t.species, t.isUndead, t.ironSkin, mods);
            ++count;
        }
        if (applyAttackerStunHalf && a.stunnedOrBlocked)
            sum /= 2;
        total += sum;
    }
    return count > 0 ? static_cast<std::int32_t>(total / count) : 0;
}

std::int32_t meanSpecificLrcPairs(const std::vector<Pe32AiCreatureMetrics>& attackers,
                                  const std::vector<Pe32AiCreatureMetrics>& targets,
                                  bool applyAttackerStunHalf,
                                  const Pe32AiStrengthModifiers& mods) noexcept {
    if (attackers.empty() || targets.empty())
        return 0;
    std::int64_t total = 0;
    std::int64_t count = 0;
    for (const auto& a : attackers) {
        std::int64_t sum = 0;
        for (const auto& t : targets) {
            sum += pe32AiSpecificLrcVs(a, t.species, t.isUndead, t.ironSkin, mods);
            ++count;
        }
        if (applyAttackerStunHalf && a.stunnedOrBlocked)
            sum /= 2;
        total += sum;
    }
    return count > 0 ? static_cast<std::int32_t>(total / count) : 0;
}

std::int32_t meanGenHth(const std::vector<Pe32AiCreatureMetrics>& group,
                        std::uint32_t undeadMask,
                        bool applyStunHalf,
                        const Pe32AiStrengthModifiers& mods) noexcept {
    if (group.empty())
        return 0;
    std::int64_t sum = 0;
    for (const auto& c : group)
        sum += pe32AiGeneralHthStrength(c, undeadMask, applyStunHalf, mods);
    return static_cast<std::int32_t>(sum / static_cast<std::int64_t>(group.size()));
}

std::int32_t meanGenLrc(const std::vector<Pe32AiCreatureMetrics>& group,
                        std::uint32_t undeadMask,
                        bool applyStunHalf,
                        const Pe32AiStrengthModifiers& mods) noexcept {
    if (group.empty())
        return 0;
    std::int64_t sum = 0;
    for (const auto& c : group)
        sum += pe32AiGeneralLrcStrength(c, undeadMask, applyStunHalf, mods);
    return static_cast<std::int32_t>(sum / static_cast<std::int64_t>(group.size()));
}

template <typename Getter>
std::int32_t meanInt(const std::vector<Pe32AiCreatureMetrics>& group, Getter fn) noexcept {
    if (group.empty())
        return 0;
    std::int64_t sum = 0;
    for (const auto& c : group)
        sum += fn(c);
    return static_cast<std::int32_t>(sum / static_cast<std::int64_t>(group.size()));
}

std::int32_t sumManaGain(const std::vector<Pe32AiCreatureMetrics>& group,
                         std::int32_t perPop) noexcept {
    std::int64_t sum = 0;
    for (const auto& c : group) {
        if (c.onPowerPoint)
            sum += perPop;
    }
    return static_cast<std::int32_t>(sum);
}

std::vector<Pe32AiCreatureMetrics> singleton(const Pe32AiCreatureMetrics& c) {
    return std::vector<Pe32AiCreatureMetrics>{c};
}

} // namespace

std::int32_t pe32AiEvalGroupMetric(
    std::size_t slot,
    const std::vector<Pe32AiCreatureMetrics>& ownGroup,
    const std::vector<Pe32AiCreatureMetrics>& enemyGroup,
    const Pe32AiGroupEvalContext& ctx) noexcept {
    switch (slot) {
    // Own-group metrics (1..58)
    case 1u:
        return static_cast<std::int32_t>(ownGroup.size());
    case 2u:
        return meanInt(ownGroup, [](const auto& c) { return c.health; });
    case 3u:
        return meanInt(ownGroup, [](const auto& c) { return pe32AiEffectiveSpeed(c); });
    case 4u:
        return meanGenHth(ownGroup, ctx.undeadSpeciesMask, true, ctx.mods);
    case 5u:
        return meanGenLrc(ownGroup, ctx.undeadSpeciesMask, true, ctx.mods);
    case 6u:
        return meanSpecificHthPairs(ownGroup, enemyGroup, true, ctx.mods);
    case 7u:
        return meanSpecificLrcPairs(ownGroup, enemyGroup, true, ctx.mods);
    case 8u:
        return meanInt(ownGroup, [](const auto& c) { return c.magicResist; });
    case 12u:
        return sumManaGain(ownGroup, ctx.manaGainPerPop);
    case 13u:
        return meanInt(ownGroup, [](const auto& c) { return c.intelligence; });
    case 16u: {
        std::int32_t n = 0;
        for (const auto& c : ownGroup)
            if (c.isUndead) ++n;
        return n;
    }
    case 18u: {
        std::int32_t n = 0;
        for (const auto& c : ownGroup)
            if (c.canFly) ++n;
        return n;
    }
    case 20u: {
        std::int32_t n = 0;
        for (const auto& c : ownGroup)
            if (c.isWizard && !c.isIllusion) ++n;
        return n;
    }
    case 27u:
        return meanInt(ownGroup, [](const auto& c) { return c.bravery; });
    case 32u: // 0x0040BBD3 OG_PERCENT_FLIERS
        return meanInt(ownGroup, [](const auto& c) { return c.canFly ? 100 : 0; });
    case 33u: // 0x0040BBEC OG_PERCENT_UNDEAD
        return meanInt(ownGroup, [](const auto& c) { return c.isUndead ? 100 : 0; });
    case 36u: { // 0x0040BCF1 OG_WIZARD_IN_GROUP (excludes own illusions [+0x7C != 0])
        for (const auto& c : ownGroup)
            if (c.isWizard && !c.isIllusion) return 1;
        return 0;
    }
    case 56u: { // 0x0040C6B1 OG_NILLUSIONS
        std::int32_t n = 0;
        for (const auto& c : ownGroup)
            if (c.isIllusion) ++n;
        return n;
    }
    case 57u: {
        if (ownGroup.empty())
            return 0;
        std::int64_t sum = 0;
        for (const auto& c : ownGroup)
            if (c.isIllusion) sum += 100;
        return static_cast<std::int32_t>(sum / static_cast<std::int64_t>(ownGroup.size()));
    }

    // Enemy-group metrics (59..112)
    case 59u:
        return static_cast<std::int32_t>(enemyGroup.size());
    case 60u:
        return meanInt(enemyGroup, [](const auto& c) { return c.health; });
    case 61u:
        return meanInt(enemyGroup, [](const auto& c) { return pe32AiEffectiveSpeed(c); });
    case 62u:
        return meanGenHth(enemyGroup, ctx.undeadSpeciesMask, false, ctx.mods);
    case 63u:
        return meanGenLrc(enemyGroup, ctx.undeadSpeciesMask, false, ctx.mods);
    case 64u:
        return meanSpecificHthPairs(enemyGroup, ownGroup, false, ctx.mods);
    case 65u:
        return meanSpecificLrcPairs(enemyGroup, ownGroup, false, ctx.mods);
    case 66u:
        return meanInt(enemyGroup, [](const auto& c) { return c.magicResist; });
    case 70u:
        return sumManaGain(enemyGroup, ctx.manaGainPerPop);
    case 71u:
        return meanInt(enemyGroup, [](const auto& c) { return c.intelligence; });
    case 74u: {
        std::int32_t n = 0;
        for (const auto& c : enemyGroup)
            if (c.isUndead) ++n;
        return n;
    }
    case 76u: {
        std::int32_t n = 0;
        for (const auto& c : enemyGroup)
            if (c.canFly) ++n;
        return n;
    }
    case 78u: {
        // Exact 0x0040CC5F EG_NWIZARDS: unlike OG_NWIZARDS (0x0040B8B2), does NOT
        // filter out +0x7C illusions because the AI cannot distinguish enemy wizard illusions.
        std::int32_t n = 0;
        for (const auto& c : enemyGroup)
            if (c.isWizard) ++n;
        return n;
    }
    case 85u:
        return meanInt(enemyGroup, [](const auto& c) { return c.bravery; });
    case 90u: // 0x0040CF39 EG_PERCENT_FLIERS
        return meanInt(enemyGroup, [](const auto& c) { return c.canFly ? 100 : 0; });
    case 91u: // 0x0040CF4B EG_PERCENT_UNDEAD
        return meanInt(enemyGroup, [](const auto& c) { return c.isUndead ? 100 : 0; });
    case 94u: { // 0x0040D053 EG_WIZARD_IN_GROUP (includes enemy illusions)
        for (const auto& c : enemyGroup)
            if (c.isWizard) return 1;
        return 0;
    }

    // Wizard-army metrics (113..124)
    case 113u:
        return ctx.waCreatureCount;
    case 118u: // 0x0040DC23 WA_MANA
        return ctx.waMana;
    case 119u: // 0x0040DC5B WA_MAXMANA
        return ctx.waMaxMana;
    case 120u:
        return ctx.waManaGain;
    case 122u: // 0x0040DD9F WA_WIZARD_DANGER
        return ctx.waWizardDanger;
    case 123u:
        return ctx.waWizardHealth;
    case 124u: // 0x0040DCC5 WA_WIZARD_MAXHEALTH
        return ctx.waWizardMaxHealth;

    default:
        return 0;
    }
}

void pe32AiCombineGroupFactors(
    const std::vector<Pe32AiCreatureMetrics>& ownGroup,
    const std::vector<Pe32AiCreatureMetrics>& enemyGroup,
    std::initializer_list<Pe32AiFactorSpec> factors,
    double& totalWeight,
    double& accumulator,
    const Pe32AiSlotTable& table,
    const Pe32AiGroupEvalContext& ctx) noexcept {
    for (const auto& f : factors) {
        if (f.signedSlot == 0 || f.weight <= 0.0)
            continue;
        const std::size_t slot = static_cast<std::size_t>(
            f.signedSlot < 0 ? -f.signedSlot : f.signedSlot);
        const std::int32_t val = pe32AiEvalGroupMetric(slot, ownGroup, enemyGroup, ctx);
        pe32AiCombineFactor(f.signedSlot, val, f.weight, totalWeight, accumulator, table);
    }
}

Pe32AiSpellEvalResult pe32AiFinalizeSpellEval(
    bool admissible,
    bool instantMaxScore,
    double rawScore,
    double totalWeight,
    const Pe32AiSpellCastCommon& cast,
    const Pe32AiSlotTable& table) noexcept {
    Pe32AiSpellEvalResult res{};
    res.admissible = admissible;
    res.instantMaxScore = instantMaxScore;
    res.rawScore = std::clamp(rawScore, -1.0, 1.0);
    res.totalWeight = totalWeight;
    if (!admissible) {
        res.finalScore = -1.0;
        return res;
    }
    if (instantMaxScore) {
        res.finalScore = 1.0;
        return res;
    }
    Pe32AiSpellCastInput sc;
    sc.manaFp8 = cast.manaFp8;
    sc.castRange = cast.castRange;
    sc.spellManaCost = cast.spellManaCost;
    sc.castCount = cast.castCount;
    sc.spellPriorP = cast.spellPriorP;
    sc.initialTotalWeight = totalWeight > 0.0 ? totalWeight : 1.0;
    sc.initialScore = res.rawScore;
    sc.applyJitter = false;
    res.finalScore = pe32AiScoreSpellCast(sc, table);
    return res;
}

// ===========================================================================
// 1. Ally Healing & Protection / Buffs
// ===========================================================================
Pe32AiSpellEvalResult pe32AiScoreCure(
    const Pe32AiCureInput& in, const Pe32AiSlotTable& table) noexcept {
    const std::int32_t maxHp = std::max<std::int32_t>(1, in.maxHealth);
    const std::int32_t missing = std::max<std::int32_t>(0, maxHp - in.target.health);
    const std::int32_t danger = in.target.health - (in.recentDamage / 2);
    const bool urgent = danger < (maxHp / 2);
    // Exact Chaos.exe 0x0044630d (owner_campaign_wizard.cpp:136):
    // curePriority (+50) boosts healVal below; it does NOT bypass urgent || missing >= healing.
    if (!urgent && missing < in.healing)
        return pe32AiFinalizeSpellEval(false, false, -1.0, 0.0, in.cast, table);

    double w = 0.0;
    double acc = 0.0;
    if (urgent && in.target.isWizard) {
        w = 1.0;
        acc = 1.0;
    } else if (!in.threats.empty()) {
        pe32AiCombineGroupFactors(
            singleton(in.target), in.threats,
            {{12, 1.0}, {6, 1.0}, {7, 1.0}, {-64, 1.0}, {-65, 1.0}},
            w, acc, table, in.ctx);
    }
    const std::int32_t healVal =
        std::min(missing, std::max<std::int32_t>(0, in.healing)) +
        std::max<std::int32_t>(0, in.recentDamage) +
        (in.curePriority ? 50 : 0);
    pe32AiCombineFactor(kPe32AiSlotScDHealth, healVal, 1.0, w, acc, table);
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

Pe32AiSpellEvalResult pe32AiScoreIronSkin(
    const Pe32AiAllyBuffInput& in, const Pe32AiSlotTable& table) noexcept {
    if (in.areaEnemies.empty())
        return pe32AiFinalizeSpellEval(false, false, -1.0, 0.0, in.cast, table);
    double w = 0.0;
    double acc = 0.0;
    // Exact Chaos.exe 0x0044f5dd..0x0044f704 (owner_campaign_ally_effect.cpp:42-49):
    // only the {1.0, 2.0} wizard seed is gated on !threats.empty(); the 8 target features
    // run unconditionally even when threats is empty.
    if (!in.threats.empty() && in.target.isWizard) {
        acc = 1.0;
        w = 2.0;
    }
    pe32AiCombineGroupFactors(
        singleton(in.target), in.threats,
        {{12, 2.0}, {2, 2.0}, {6, 2.0}, {7, 2.0},
         {-59, 2.0}, {-60, 2.0}, {64, 2.0}, {65, 2.0}},
        w, acc, table, in.ctx);
    pe32AiCombineGroupFactors(
        in.areaAllies, in.areaEnemies,
        {{-1, 1.0}, {-2, 1.0}, {-6, 1.0}, {-7, 1.0},
         {59, 1.0}, {60, 1.0}, {64, 1.0}, {65, 1.0}},
        w, acc, table, in.ctx);
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

Pe32AiSpellEvalResult pe32AiScoreInvisibility(
    const Pe32AiAllyBuffInput& in, const Pe32AiSlotTable& table) noexcept {
    double w = 0.0;
    double acc = 0.0;
    if (in.targetIsCaster) {
        acc = 0.5;
        w = 2.0;
    }
    pe32AiCombineFactor(55, in.regionalDanger, 2.0, w, acc, table);
    // Exact Chaos.exe 0x0045b8e0..0x0045bacf (owner_campaign_ally_effect.cpp:63-74):
    // target features {2:5,6:2,7:2} run unconditionally; area fold runs whenever threats is empty.
    pe32AiCombineGroupFactors(
        singleton(in.target), in.threats,
        {{2, 5.0}, {6, 2.0}, {7, 2.0}},
        w, acc, table, in.ctx);
    if (in.threats.empty()) {
        pe32AiCombineGroupFactors(
            in.areaAllies, in.areaEnemies,
            {{-12, 1.0}, {-1, 1.0}, {2, 2.0}, {7, 1.0},
             {70, 1.0}, {59, 2.0}, {60, 2.0}, {64, 1.0}, {65, 2.0}},
            w, acc, table, in.ctx);
    }
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

Pe32AiSpellEvalResult pe32AiScoreBloodLust(
    const Pe32AiAllyBuffInput& in, const Pe32AiSlotTable& table) noexcept {
    double w = 4.0;
    double acc = 0.0;
    if (!in.threats.empty()) {
        acc = std::clamp((in.defenseRemainingRatio * 0.5 - 0.25) +
                             in.secondaryRemainingRatio * 0.5,
                         -1.0, 1.0);
        pe32AiCombineGroupFactors(
            singleton(in.target), in.threats,
            {{12, 2.0}, {6, 1.0}, {70, 2.0}, {-59, 1.0}, {60, 2.0}, {64, 2.0}},
            w, acc, table, in.ctx);
    } else {
        acc = in.attackTaskActive ? 0.6 : -0.6;
    }
    if (!in.target.isWizard) {
        pe32AiCombineGroupFactors(
            singleton(in.target), in.areaEnemies,
            {{2, 2.0}, {4, 2.0}, {-5, 1.0}, {113, 1.0}},
            w, acc, table, in.ctx);
    }
    pe32AiCombineFactor(55, in.regionalDanger, 2.0, w, acc, table);
    if (!in.areaEnemies.empty()) {
        pe32AiCombineGroupFactors(
            in.areaAllies, in.areaEnemies,
            {{-1, 1.0}, {-2, 1.0}, {-6, 1.0}, {-7, 1.0}, {70, 1.0},
             {59, 1.0}, {60, 1.0}, {64, 1.0}, {65, 1.0}},
            w, acc, table, in.ctx);
    }
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

Pe32AiSpellEvalResult pe32AiScoreScythianBow(
    const Pe32AiAllyBuffInput& in, const Pe32AiSlotTable& table) noexcept {
    double w = 0.0;
    double acc = 0.0;
    if (!in.threats.empty()) {
        if (in.target.isWizard) {
            acc = 1.0;
            w = 2.0;
        }
        pe32AiCombineGroupFactors(
            singleton(in.target), in.threats,
            {{12, 1.0}, {2, 1.0}, {6, 1.0}, {-7, 1.0},
             {70, 1.0}, {-59, 1.0}, {60, 1.0}, {-64, 1.0}},
            w, acc, table, in.ctx);
    }
    if (!in.areaEnemies.empty()) {
        pe32AiCombineGroupFactors(
            in.areaAllies, in.areaEnemies,
            {{-1, 1.0}, {2, 2.0}, {6, 1.0}, {-7, 1.0},
             {70, 2.0}, {-59, 1.0}, {60, 2.0}},
            w, acc, table, in.ctx);
    }
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

Pe32AiSpellEvalResult pe32AiScoreOrnithopter(
    const Pe32AiAllyBuffInput& in, const Pe32AiSlotTable& table) noexcept {
    double w = 0.0;
    double acc = 0.0;
    if (in.targetIsCaster) {
        acc = 0.5;
        w = 2.0;
    }
    if (!in.threats.empty()) {
        pe32AiCombineGroupFactors(
            singleton(in.target), in.threats,
            {{-12, 1.0}, {2, 8.0}, {-6, 1.0}, {7, 2.0},
             {60, 1.0}, {-65, 1.0}, {64, 1.0}},
            w, acc, table, in.ctx);
    }
    if (!in.areaEnemies.empty()) {
        pe32AiCombineGroupFactors(
            in.areaAllies, in.areaEnemies,
            {{12, 1.0}, {-1, 1.0}, {2, 2.0}, {7, 1.0}, {70, 1.0},
             {59, 2.0}, {60, 2.0}, {64, 1.0}, {-65, 2.0}},
            w, acc, table, in.ctx);
    }
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

Pe32AiSpellEvalResult pe32AiScoreExcalibur(
    const Pe32AiAllyBuffInput& in, const Pe32AiSlotTable& table) noexcept {
    double w = 0.0;
    double acc = 0.0;
    if (!in.threats.empty()) {
        if (in.target.isWizard) {
            acc = 1.0;
            w = 2.0;
        }
        pe32AiCombineGroupFactors(
            singleton(in.target), in.threats,
            {{12, 2.0}, {2, 2.0}, {7, 1.0}, {-6, 1.0},
             {70, 2.0}, {-59, 1.0}, {60, 2.0}, {64, 2.0}},
            w, acc, table, in.ctx);
    }
    if (!in.areaEnemies.empty()) {
        pe32AiCombineGroupFactors(
            in.areaAllies, in.areaEnemies,
            {{-1, 1.0}, {2, 1.0}, {-6, 1.0}, {7, 1.0},
             {70, 1.0}, {-59, 1.0}, {60, 1.0}, {64, 1.0}},
            w, acc, table, in.ctx);
    }
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

Pe32AiSpellEvalResult pe32AiScoreHaste(
    const Pe32AiHasteInput& in, const Pe32AiSlotTable& table) noexcept {
    double w = 0.0;
    double acc = 0.0;
    if (in.isSelfMoveHaste) {
        // Exact Chaos.exe 0x0045d6b9 / 0x0045d6d5 (owner_campaign_movement_spells.cpp:142-151):
        // reject non-positive excess travel distance, and fold nearby combat factors
        // only when enemyGroup is non-empty.
        if (in.travelDistance <= 0)
            return pe32AiFinalizeSpellEval(false, false, -1.0, 0.0, in.cast, table);
        const std::int32_t b = std::clamp<std::int32_t>(in.bonusCount, 0, 2);
        acc = -0.25 + 0.25 * static_cast<double>(b);
        w = 1.0 + static_cast<double>(b);
        if (!in.enemyGroup.empty()) {
            pe32AiCombineGroupFactors(
                in.targetGroup, in.enemyGroup,
                {{-1, 1.0}, {-123, 1.0}, {-6, 1.0}, {-7, 2.0},
                 {59, 1.0}, {60, 1.0}, {64, 1.0}, {65, 2.0}},
                w, acc, table, in.ctx);
        }
        pe32AiCombineFactor(kPe32AiSlotScRangeUsed, in.travelDistance / 4, 1.0, w, acc, table);
    } else {
        pe32AiCombineFactor(kPe32AiSlotScRangeUsed, in.travelDistance, 4.0, w, acc, table);
        pe32AiCombineGroupFactors(
            in.targetGroup, in.enemyGroup,
            {{2, 2.5}, {4, 2.0}, {5, 2.0}, {8, 1.0}, {13, 1.0}, {61, 2.0}},
            w, acc, table, in.ctx);
    }
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

Pe32AiSpellEvalResult pe32AiScoreTeleport(
    const Pe32AiTeleportInput& in, const Pe32AiSlotTable& table) noexcept {
    // Exact Chaos.exe 0x004516b5 (owner_campaign_teleport.cpp:81):
    // reject short moves (distance_metric(2*dx, 2*dy, dz) <= 4).
    if (in.travelDistance <= 4)
        return pe32AiFinalizeSpellEval(false, false, -1.0, 0.0, in.cast, table);
    double w = 1.0;
    double acc = -0.25;
    if (!in.directThreats.empty()) {
        const double maxHp = static_cast<double>(std::max<std::int32_t>(1, in.casterMaxHealth));
        acc = std::clamp(1.0 - static_cast<double>(in.casterHealth) / maxHp, -1.0, 1.0);
        // Exact 0x004512a7: friendly subject for direct-threat fold is {caster}.
        const auto threatSelf = in.caster ? singleton(*in.caster) : in.areaAllies;
        pe32AiCombineGroupFactors(
            threatSelf, in.directThreats,
            {{59, 1.0}, {60, 1.0}, {65, 1.0}, {64, 2.0}},
            w, acc, table, in.ctx);
    }
    const std::int32_t b = std::clamp<std::int32_t>(in.bonusCount, 0, 3);
    acc = std::clamp(acc + 0.25 * static_cast<double>(b), -1.0, 1.0);
    w += static_cast<double>(b);
    // Exact 0x00451544 (owner_campaign_teleport.cpp:74): fold area features iff allies > 0.
    if (!in.areaAllies.empty()) {
        pe32AiCombineGroupFactors(
            in.areaAllies, in.areaEnemies,
            {{-1, 1.0}, {-123, 1.0}, {-6, 1.0}, {-7, 2.0},
             {59, 1.0}, {60, 1.0}, {64, 1.0}, {65, 2.0}},
            w, acc, table, in.ctx);
    }
    pe32AiCombineFactor(55, in.departureDanger, 2.0, w, acc, table);
    pe32AiCombineFactor(-55, in.destinationDanger, 2.0, w, acc, table);
    pe32AiCombineFactor(kPe32AiSlotScRangeUsed, in.travelDistance / 4, 1.0, w, acc, table);
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

// ===========================================================================
// 2. Enemy Control & Debuffs (46, 54, 44, 80, 50)
// ===========================================================================
Pe32AiSpellEvalResult pe32AiScoreGorgonStare(
    const Pe32AiTargetDebuffInput& in, const Pe32AiSlotTable& table) noexcept {
    double w = 0.0;
    double acc = 0.0;
    const auto casterVec = singleton(in.caster);
    const auto targetVec = singleton(in.target);
    pe32AiCombineFactor(kPe32AiSlotScDHealth, in.expectedDamage, 1.0, w, acc, table);
    pe32AiCombineGroupFactors(
        casterVec, targetVec,
        {{-66, 1.0}, {60, 2.0}, {64, 3.0}, {65, 3.0}},
        w, acc, table, in.ctx);
    if (!in.areaEnemies.empty()) {
        pe32AiCombineGroupFactors(
            casterVec, in.areaEnemies,
            {{-59, 1.0}, {60, 1.0}, {64, 1.0}, {65, 1.0}},
            w, acc, table, in.ctx);
    }
    pe32AiCombineFactor(-kPe32AiSlotScRangeUsed, in.distance, 1.0, w, acc, table);
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

Pe32AiSpellEvalResult pe32AiScoreSubversion(
    const Pe32AiTargetDebuffInput& in, const Pe32AiSlotTable& table) noexcept {
    const std::int32_t str = std::max<std::int32_t>(1, in.spellStrength);
    const std::int32_t mr = std::max<std::int32_t>(0, in.target.magicResist);
    const std::int32_t chance = (str * 100) / (str + mr);
    const std::int32_t benefit =
        (in.target.health * chance) / 100 + in.statusBonusValue;

    double w = 20.0;
    double acc = std::clamp(in.creatureProfileScore, -1.0, 1.0);
    pe32AiCombineFactor(kPe32AiSlotScDHealth, benefit, 5.0, w, acc, table);
    const auto casterVec = singleton(in.caster);
    const auto targetVec = singleton(in.target);
    pe32AiCombineGroupFactors(
        casterVec, targetVec,
        {{-6, 1.0}, {-7, 1.0}, {64, 1.0}, {65, 1.0}, {-66, 11.0}, {70, 2.0}},
        w, acc, table, in.ctx);
    if (!in.areaAllies.empty() && !in.areaEnemies.empty()) {
        pe32AiCombineGroupFactors(
            in.areaAllies, in.areaEnemies,
            {{-1, 0.5}, {-2, 0.5}, {-6, 0.5}, {-7, 0.5},
             {59, 0.5}, {60, 0.5}, {64, 0.5}, {65, 0.5}},
            w, acc, table, in.ctx);
    } else if (!in.areaEnemies.empty()) {
        // Exact Chaos.exe 0x0044b75f: factor slot is -59 (0xffffffc5), matching portable owner_campaign_control_spells.cpp.
        pe32AiCombineGroupFactors(
            casterVec, in.areaEnemies,
            {{-59, 0.5}, {60, 0.5}, {64, 0.5}, {65, 0.5}},
            w, acc, table, in.ctx);
    }
    pe32AiCombineFactor(kPe32AiSlotScRangeUsed, in.distance, 1.0, w, acc, table);
    pe32AiCombineFactor(kPe32AiSlotScChance, chance, 3.0, w, acc, table);
    const std::int32_t manaWhole = in.cast.manaFp8 >> 8;
    if (in.maxMana > 0 && manaWhole * 2 < in.maxMana) {
        pe32AiCombineFactor(kPe32AiSlotScManaRemaining, manaWhole, w * 0.125, w, acc, table);
    }
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

Pe32AiSpellEvalResult pe32AiScoreEarthbind(
    const Pe32AiTargetDebuffInput& in, const Pe32AiSlotTable& table) noexcept {
    double w = 0.0;
    double acc = 0.0;
    if (in.targetAirborne && in.expectedDamage > 0) {
        pe32AiCombineFactor(kPe32AiSlotScDHealth, in.expectedDamage, 1.0, w, acc, table);
    }
    const auto casterVec = singleton(in.caster);
    const auto targetVec = singleton(in.target);
    pe32AiCombineGroupFactors(
        casterVec, targetVec,
        {{-66, 1.0}, {60, 1.0}, {64, 1.0}, {65, 2.0}},
        w, acc, table, in.ctx);
    if (!in.areaEnemies.empty()) {
        pe32AiCombineGroupFactors(
            casterVec, in.areaEnemies,
            {{-59, 1.0}, {60, 1.0}, {64, 1.0}, {65, 1.0}},
            w, acc, table, in.ctx);
        if (in.target.isWizard) {
            pe32AiCombineGroupFactors(
                casterVec, in.areaEnemies,
                {{59, 1.0}, {60, 1.0}, {62, 1.0}, {63, 1.0}},
                w, acc, table, in.ctx);
        }
    }
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

Pe32AiSpellEvalResult pe32AiScoreLevitate(
    const Pe32AiTargetDebuffInput& in, const Pe32AiSlotTable& table) noexcept {
    double w = 0.0;
    double acc = 0.0;
    const std::int32_t cappedDrop =
        std::min(std::max<std::int32_t>(0, in.expectedDamage),
                 std::max<std::int32_t>(0, in.target.health * 2));
    pe32AiCombineFactor(kPe32AiSlotScDHealth, cappedDrop, 1.0, w, acc, table);
    const auto casterVec = singleton(in.caster);
    const auto targetVec = singleton(in.target);
    pe32AiCombineGroupFactors(
        casterVec, targetVec,
        {{64, 4.0}, {-65, 6.0}, {60, 1.0}, {-66, 5.0}, {70, 2.0}},
        w, acc, table, in.ctx);
    // Exact Chaos.exe 0x0044cbc4 / 0x0044cc67 (owner_campaign_elevation.cpp:78-87):
    // only fold area features when nearby non-levitating opponents exist, falling back
    // to {caster} when no radius-5 owned allies are present.
    if (!in.areaEnemies.empty()) {
        const auto& subject = in.areaAllies.empty() ? casterVec : in.areaAllies;
        pe32AiCombineGroupFactors(
            subject, in.areaEnemies,
            {{-1, 3.0}, {-2, 2.0}, {-6, 2.0}, {59, 2.0}, {60, 1.0}, {64, 1.0}},
            w, acc, table, in.ctx);
    }
    if (in.pressured)
        acc = std::clamp(acc + 0.1, -1.0, 1.0);
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

Pe32AiSpellEvalResult pe32AiScoreLure(
    const Pe32AiTargetDebuffInput& in, const Pe32AiSlotTable& table) noexcept {
    if (in.areaEnemies.empty())
        return pe32AiFinalizeSpellEval(false, false, -1.0, 0.0, in.cast, table);
    double w = 0.0;
    double acc = 0.0;
    const auto casterVec = singleton(in.caster);
    const auto targetVec = singleton(in.target);
    pe32AiCombineGroupFactors(
        casterVec, targetVec,
        {{64, 3.0}, {60, 3.0}, {-71, 2.0}, {70, 2.0}, {78, 2.0}},
        w, acc, table, in.ctx);
    if (!in.areaAllies.empty()) {
        pe32AiCombineGroupFactors(
            in.areaAllies, in.areaEnemies,
            {{-1, 6.0}, {-2, 2.0}, {-4, 2.0}, {13, 1.0},
             {59, 5.0}, {60, 2.0}, {-71, 1.0}, {62, 2.0}},
            w, acc, table, in.ctx);
    } else {
        pe32AiCombineGroupFactors(
            casterVec, in.areaEnemies,
            {{59, 5.0}, {60, 2.0}, {62, 2.0}, {-71, 1.0}},
            w, acc, table, in.ctx);
    }
    if (in.pressured)
        acc = std::clamp(acc + 0.1, -1.0, 1.0);
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

// ===========================================================================
// 3. Direct Projectiles & Lightning (71, 87, 72, 73)
// ===========================================================================
Pe32AiSpellEvalResult pe32AiScoreFireball(
    const Pe32AiBoltInput& in, const Pe32AiSlotTable& table) noexcept {
    const std::int32_t dmg = std::max<std::int32_t>(1, in.baseDamage);
    const std::int32_t hit = std::min(dmg, std::max<std::int32_t>(0, in.target.health * 2));
    double w = 0.0;
    double acc = 0.0;
    pe32AiCombineFactor(kPe32AiSlotScDHealth, hit, 2.0, w, acc, table);
    const auto casterVec = singleton(in.caster);
    const auto targetVec = singleton(in.target);
    pe32AiCombineGroupFactors(
        casterVec, targetVec,
        {{-6, 1.0}, {-7, 1.0}, {64, 1.0}, {65, 2.0}, {70, 1.0}},
        w, acc, table, in.ctx);
    if (!in.contextAllies.empty()) {
        pe32AiCombineGroupFactors(
            in.contextAllies, in.contextEnemies,
            {{-1, 1.0}, {-2, 1.0}, {-6, 1.0}, {-7, 1.0},
             {59, 1.0}, {60, 1.0}, {64, 1.0}, {65, 1.0}},
            w, acc, table, in.ctx);
    } else {
        // Exact Chaos.exe 0x004432ed -> 0x00443339 (owner_campaign_bolts.cpp:116).
        pe32AiCombineGroupFactors(
            casterVec, in.contextEnemies,
            {{-59, 1.0}, {60, 1.0}, {64, 1.0}, {65, 1.0}},
            w, acc, table, in.ctx);
    }
    if (in.target.isWizard) {
        const std::int32_t shotsNeeded = std::max<std::int32_t>(0, in.target.health) / dmg;
        if ((in.cast.manaFp8 >> 8) >= shotsNeeded * in.cast.spellManaCost &&
            in.cast.spellManaCost > 0) {
            return pe32AiFinalizeSpellEval(true, true, 1.0, w, in.cast, table);
        }
        acc = std::clamp(acc + 0.25, -1.0, 1.0);
    }
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

Pe32AiSpellEvalResult pe32AiScoreChainLightning(
    const Pe32AiBoltInput& in, const Pe32AiSlotTable& table) noexcept {
    if (in.netDamage <= 0)
        return pe32AiFinalizeSpellEval(false, false, -1.0, 0.0, in.cast, table);
    double w = static_cast<double>(in.affordableHits + in.wizardHits);
    double acc = std::min(1.0, static_cast<double>(in.affordableHits) +
                                   static_cast<double>(in.wizardHits) * 0.2);
    pe32AiCombineFactor(kPe32AiSlotScDHealth, in.netDamage, 5.0, w, acc, table);
    const auto casterVec = singleton(in.caster);
    const auto targetVec = singleton(in.target);
    pe32AiCombineGroupFactors(
        casterVec, targetVec,
        {{-123, 1.0}, {-6, 1.0}, {-7, 1.0}, {64, 1.0}, {65, 1.0}, {70, 1.0}},
        w, acc, table, in.ctx);
    if (!in.contextAllies.empty()) {
        pe32AiCombineGroupFactors(
            in.contextAllies, in.contextEnemies,
            {{-1, 1.0}, {-2, 1.0}, {-6, 1.0}, {-7, 1.0},
             {59, 1.0}, {60, 1.0}, {64, 1.0}, {65, 1.0}},
            w, acc, table, in.ctx);
    } else if (!in.contextEnemies.empty()) {
        pe32AiCombineGroupFactors(
            casterVec, in.contextEnemies,
            {{59, 1.0}, {60, 1.0}, {64, 1.0}, {65, 1.0}},
            w, acc, table, in.ctx);
    }
    if (in.target.isWizard && !in.contextEnemies.empty()) {
        pe32AiCombineGroupFactors(
            casterVec, in.contextEnemies,
            {{59, 1.0}, {60, 1.0}, {62, 1.0}, {63, 1.0}},
            w, acc, table, in.ctx);
    }
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

Pe32AiSpellEvalResult pe32AiScoreLightning(
    const Pe32AiBoltInput& in, const Pe32AiSlotTable& table) noexcept {
    std::int32_t amount = std::max<std::int32_t>(1, in.baseDamage);
    if (in.targetProtected || in.target.ironSkin) {
        const std::int32_t keep = std::max<std::int32_t>(0, 100 - in.protectionPct);
        amount = (amount * keep) / 100;
    }
    // Exact Chaos.exe 0x00445085 (owner_campaign_lightning.cpp:32-36):
    // petrified target (+0xa0 == 1) takes 0 if below shatter threshold or wizard,
    // else lethal exact health.
    if (in.targetPetrified) {
        amount = (amount < in.petrifiedThreshold || in.target.isWizard)
                     ? 0
                     : std::max<std::int32_t>(0, in.target.health);
    }
    const std::int32_t hit =
        std::min(amount, std::max<std::int32_t>(0, in.target.health * 2));
    if (in.target.isWizard && hit >= in.target.health && in.target.health > 0)
        return pe32AiFinalizeSpellEval(true, true, 1.0, 1.0, in.cast, table);

    double w = 0.0;
    double acc = 0.0;
    pe32AiCombineFactor(kPe32AiSlotScDHealth, hit, 5.0, w, acc, table);
    const auto casterVec = singleton(in.caster);
    const auto targetVec = singleton(in.target);
    pe32AiCombineGroupFactors(
        casterVec, targetVec,
        {{-123, 1.0}, {-6, 1.0}, {-7, 1.0}, {60, 1.0}, {64, 1.0}, {65, 1.0}, {70, 1.0}},
        w, acc, table, in.ctx);
    if (!in.contextAllies.empty()) {
        pe32AiCombineGroupFactors(
            in.contextAllies, in.contextEnemies,
            {{-1, 1.0}, {-2, 1.0}, {-6, 1.0}, {-7, 1.0},
             {59, 1.0}, {60, 1.0}, {64, 1.0}, {65, 1.0}},
            w, acc, table, in.ctx);
    } else if (!in.contextEnemies.empty()) {
        pe32AiCombineGroupFactors(
            casterVec, in.contextEnemies,
            {{59, 1.0}, {60, 1.0}, {64, 1.0}, {65, 1.0}},
            w, acc, table, in.ctx);
    }
    if (in.target.isWizard) {
        const std::int32_t base = std::max<std::int32_t>(1, in.baseDamage);
        if ((std::max<std::int32_t>(0, in.target.health) / base) * in.cast.spellManaCost <=
                (in.cast.manaFp8 >> 8) &&
            in.cast.spellManaCost > 0) {
            return pe32AiFinalizeSpellEval(true, true, 1.0, w, in.cast, table);
        }
        acc = std::clamp(acc + 0.25, -1.0, 1.0);
    }
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

Pe32AiSpellEvalResult pe32AiScoreLightningTotemEffect(
    bool isTotemOfLife,
    std::int32_t baseDamage,
    const std::vector<Pe32AiCreatureMetrics>& areaAllies,
    const std::vector<Pe32AiCreatureMetrics>& areaEnemies,
    const Pe32AiGroupEvalContext& ctx,
    const Pe32AiSpellCastCommon& cast,
    const Pe32AiSlotTable& table) noexcept {
    // Exact Chaos.exe 0x00444d2a (owner_campaign_lightning.cpp:12-26 effectScore):
    double w = 0.0;
    double acc = 0.0;
    const std::int32_t weightedDmg = (std::max<std::int32_t>(0, baseDamage) * 3) / 2;
    pe32AiCombineFactor(kPe32AiSlotScDHealth, weightedDmg, 7.0, w, acc, table);
    if (isTotemOfLife) {
        pe32AiCombineGroupFactors(
            areaAllies, areaEnemies,
            {{-1, 1.0}, {-2, 1.0}, {-6, 1.0}, {-7, 1.0}, {12, 2.0},
             {59, 2.0}, {60, 2.0}, {64, 2.0}, {65, 2.0}, {70, 2.0}},
            w, acc, table, ctx);
    } else {
        pe32AiCombineGroupFactors(
            areaAllies, areaEnemies,
            {{1, 2.0}, {2, 2.0}, {6, 2.0}, {7, 2.0}, {12, 2.0},
             {-59, 1.0}, {-60, 1.0}, {-64, 1.0}, {-65, 1.0}, {70, 2.0}},
            w, acc, table, ctx);
    }
    return pe32AiFinalizeSpellEval(true, false, acc, w, cast, table);
}

Pe32AiSpellEvalResult pe32AiScoreMagicSphere(
    const Pe32AiBoltInput& in, const Pe32AiSlotTable& table) noexcept {
    const std::int32_t dmg = in.netDamage != 0 ? in.netDamage : in.baseDamage;
    if (dmg <= 0)
        return pe32AiFinalizeSpellEval(false, false, -1.0, 0.0, in.cast, table);
    double w = 0.0;
    double acc = 0.0;
    pe32AiCombineFactor(kPe32AiSlotScDHealth, dmg, 5.0, w, acc, table);
    const auto casterVec = singleton(in.caster);
    const auto targetVec = singleton(in.target);
    pe32AiCombineGroupFactors(
        casterVec, targetVec,
        {{-6, 1.0}, {-7, 1.0}, {64, 1.0}, {65, 1.0}, {70, 1.0}},
        w, acc, table, in.ctx);
    if (!in.contextAllies.empty()) {
        pe32AiCombineGroupFactors(
            in.contextAllies, in.contextEnemies,
            {{-1, 1.0}, {-2, 1.0}, {-6, 1.0}, {-7, 1.0},
             {59, 1.0}, {60, 1.0}, {64, 1.0}, {65, 1.0}},
            w, acc, table, in.ctx);
    } else {
        // Exact Chaos.exe 0x004432ed -> 0x00443339 (owner_campaign_bolts.cpp:116).
        pe32AiCombineGroupFactors(
            casterVec, in.contextEnemies,
            {{-59, 1.0}, {60, 1.0}, {64, 1.0}, {65, 1.0}},
            w, acc, table, in.ctx);
    }
    acc = std::clamp(acc + static_cast<double>(in.wizardHits) * 0.125, -1.0, 1.0);
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

// ===========================================================================
// 4. Fire, Bombardment, Area Damage, Terrain, Hazards
// ===========================================================================
Pe32AiSpellEvalResult pe32AiScoreFire(
    const Pe32AiAreaSpellInput& in, const Pe32AiSlotTable& table) noexcept {
    if (in.netImpact <= 0)
        return pe32AiFinalizeSpellEval(false, false, -1.0, 0.0, in.cast, table);
    if (in.affordableWizardKill)
        return pe32AiFinalizeSpellEval(true, true, 1.0, 1.0, in.cast, table);
    double w = static_cast<double>(in.wizardHits);
    double acc = std::clamp(static_cast<double>(in.wizardHits) * 0.2, -1.0, 1.0);
    pe32AiCombineFactor(kPe32AiSlotScDHealth, in.netImpact, 4.0, w, acc, table);
    const auto casterVec = singleton(in.caster);
    if (in.primaryTarget) {
        pe32AiCombineGroupFactors(
            casterVec, singleton(*in.primaryTarget),
            {{-6, 0.5}, {-7, 0.5}, {-61, 0.5}, {64, 0.5}, {65, 0.5}, {60, 1.0}, {70, 3.0}},
            w, acc, table, in.ctx);
    }
    if (!in.contextAllies.empty()) {
        pe32AiCombineGroupFactors(
            in.contextAllies, in.contextEnemies,
            {{-1, 0.5}, {-2, 0.5}, {-6, 0.5}, {-7, 0.5},
             {-61, 0.5}, {59, 0.5}, {60, 0.5}, {64, 0.5}, {65, 0.5}},
            w, acc, table, in.ctx);
    } else if (!in.contextEnemies.empty()) {
        pe32AiCombineGroupFactors(
            casterVec, in.contextEnemies,
            {{-61, 0.5}, {59, 0.5}, {60, 0.5}, {64, 0.5}, {65, 0.5}},
            w, acc, table, in.ctx);
    }
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

Pe32AiSpellEvalResult pe32AiScoreSuperFireball(
    const Pe32AiAreaSpellInput& in, const Pe32AiSlotTable& table) noexcept {
    if (in.netImpact <= 0)
        return pe32AiFinalizeSpellEval(false, false, -1.0, 0.0, in.cast, table);
    double w = 0.0;
    double acc = 0.0;
    pe32AiCombineFactor(kPe32AiSlotScDHealth, in.netImpact, 5.0, w, acc, table);
    const auto casterVec = singleton(in.caster);
    if (in.primaryTarget) {
        pe32AiCombineGroupFactors(
            casterVec, singleton(*in.primaryTarget),
            {{-6, 0.5}, {-7, 0.5}, {64, 0.5}, {65, 0.5}, {60, 1.0}, {-66, 1.0}, {70, 3.0}},
            w, acc, table, in.ctx);
    }
    if (!in.contextAllies.empty()) {
        pe32AiCombineGroupFactors(
            in.contextAllies, in.contextEnemies,
            {{-1, 0.5}, {-2, 0.5}, {-6, 0.5}, {-7, 0.5},
             {59, 0.5}, {60, 0.5}, {64, 0.5}, {65, 0.5}},
            w, acc, table, in.ctx);
    } else if (!in.contextEnemies.empty()) {
        pe32AiCombineGroupFactors(
            casterVec, in.contextEnemies,
            {{59, 0.5}, {60, 0.5}, {64, 0.5}, {65, 0.5}},
            w, acc, table, in.ctx);
    }
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

Pe32AiSpellEvalResult pe32AiScoreBombardment(
    bool isMeteorShower,
    const Pe32AiAreaSpellInput& in,
    const Pe32AiSlotTable& table) noexcept {
    if (in.affectedEnemies.empty() && in.netImpact <= 0)
        return pe32AiFinalizeSpellEval(false, false, -1.0, 0.0, in.cast, table);
    double w = 0.0;
    double acc = 0.0;
    pe32AiCombineFactor(kPe32AiSlotScDHealth, in.netImpact + 20,
                        isMeteorShower ? 3.0 : 5.0, w, acc, table);
    if (!in.affectedAllies.empty()) {
        if (isMeteorShower) {
            pe32AiCombineGroupFactors(
                in.affectedAllies, in.affectedEnemies,
                {{-20, 3.0}, {-1, 3.0}, {-2, 1.0}, {-6, 1.0}, {-7, 1.0}, {-12, 3.0},
                 {3, 1.0}, {78, 3.0}, {59, 3.0}, {60, 1.0}, {64, 1.0}, {65, 1.0},
                 {70, 3.0}, {-61, 1.0}},
                w, acc, table, in.ctx);
        } else {
            pe32AiCombineGroupFactors(
                in.affectedAllies, in.affectedEnemies,
                {{-20, 3.0}, {-1, 3.0}, {-2, 1.0}, {-6, 1.0}, {-7, 1.0}, {-12, 3.0},
                 {78, 3.0}, {59, 3.0}, {60, 1.0}, {64, 1.0}, {65, 1.0}, {70, 3.0}},
                w, acc, table, in.ctx);
        }
    } else {
        const auto casterVec = singleton(in.caster);
        if (isMeteorShower) {
            pe32AiCombineGroupFactors(
                casterVec, in.affectedEnemies,
                {{78, 3.0}, {59, 3.0}, {60, 1.0}, {62, 1.0}, {63, 1.0},
                 {70, 3.0}, {-61, 2.0}},
                w, acc, table, in.ctx);
        } else {
            pe32AiCombineGroupFactors(
                casterVec, in.affectedEnemies,
                {{78, 3.0}, {59, 3.0}, {60, 1.0}, {62, 1.0}, {63, 1.0}, {70, 3.0}},
                w, acc, table, in.ctx);
        }
    }
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

Pe32AiSpellEvalResult pe32AiScorePestilence(
    const Pe32AiAreaSpellInput& in, const Pe32AiSlotTable& table) noexcept {
    if (in.affectedEnemies.empty())
        return pe32AiFinalizeSpellEval(false, false, -1.0, 0.0, in.cast, table);
    double w = 0.0;
    double acc = 0.0;
    if (!in.affectedAllies.empty()) {
        pe32AiCombineGroupFactors(
            in.affectedAllies, in.affectedEnemies,
            {{-1, 6.0}, {-2, 2.0}, {-6, 2.0}, {-7, 2.0}, {-13, 2.0}, {-12, 4.0},
             {59, 4.0}, {60, 1.0}, {64, 1.0}, {65, 1.0}, {71, 1.0}, {70, 6.0}},
            w, acc, table, in.ctx);
    } else {
        pe32AiCombineGroupFactors(
            singleton(in.caster), in.affectedEnemies,
            {{59, 4.0}, {60, 1.0}, {62, 1.0}, {63, 1.0}, {70, 6.0}, {71, 1.0}},
            w, acc, table, in.ctx);
    }
    const std::int32_t manaWhole = in.cast.manaFp8 >> 8;
    if (in.maxMana > 0 && manaWhole * 2 < in.maxMana) {
        pe32AiCombineFactor(kPe32AiSlotScManaRemaining, manaWhole, w * 0.125, w, acc, table);
    }
    if (in.knowsCure)
        acc = std::clamp(acc + 0.1, -1.0, 1.0);
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

Pe32AiSpellEvalResult pe32AiScoreJudgement(
    const Pe32AiAreaSpellInput& in, const Pe32AiSlotTable& table) noexcept {
    if (in.affectedEnemies.empty() || in.netImpact <= 0)
        return pe32AiFinalizeSpellEval(false, false, -1.0, 0.0, in.cast, table);
    double w = 0.0;
    double acc = 0.0;
    pe32AiCombineFactor(kPe32AiSlotScDHealth, in.netImpact, 5.0, w, acc, table);
    const auto casterVec = singleton(in.caster);
    pe32AiCombineGroupFactors(
        casterVec, in.affectedEnemies,
        {{-6, 0.5}, {-7, 0.5}, {64, 0.5}, {65, 0.5}, {60, 1.0}, {-66, 1.0},
         {59, 5.0}, {70, 3.0}},
        w, acc, table, in.ctx);
    if (!in.contextAllies.empty()) {
        pe32AiCombineGroupFactors(
            in.contextAllies, in.contextEnemies,
            {{-1, 0.5}, {-2, 0.5}, {-6, 0.5}, {-7, 0.5},
             {59, 0.5}, {60, 0.5}, {64, 0.5}, {65, 0.5}},
            w, acc, table, in.ctx);
    } else if (!in.contextEnemies.empty()) {
        pe32AiCombineGroupFactors(
            casterVec, in.contextEnemies,
            {{59, 0.5}, {60, 0.5}, {64, 0.5}, {65, 0.5}},
            w, acc, table, in.ctx);
    }
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

Pe32AiSpellEvalResult pe32AiScoreTerrainSpell(
    bool isBury, const Pe32AiAreaSpellInput& in, const Pe32AiSlotTable& table) noexcept {
    if (!isBury && in.netImpact <= 0)
        return pe32AiFinalizeSpellEval(false, false, -1.0, 0.0, in.cast, table);
    double w = 0.0;
    double acc = 0.0;
    pe32AiCombineFactor(kPe32AiSlotScDHealth, in.netImpact, 5.0, w, acc, table);
    const auto casterVec = singleton(in.caster);
    if (in.primaryTarget) {
        pe32AiCombineGroupFactors(
            casterVec, singleton(*in.primaryTarget),
            {{-6, 0.5}, {-7, 0.5}, {64, 0.5}, {65, 0.5}, {60, 1.0}, {-66, 1.0}, {70, 3.0}},
            w, acc, table, in.ctx);
    }
    if (!in.contextAllies.empty()) {
        pe32AiCombineGroupFactors(
            in.contextAllies, in.contextEnemies,
            {{-1, 0.5}, {-2, 0.5}, {-6, 0.5}, {-7, 0.5},
             {59, 0.5}, {60, 0.5}, {64, 0.5}, {65, 0.5}},
            w, acc, table, in.ctx);
    } else if (!in.contextEnemies.empty()) {
        pe32AiCombineGroupFactors(
            casterVec, in.contextEnemies,
            {{59, 0.5}, {60, 0.5}, {64, 0.5}, {65, 0.5}},
            w, acc, table, in.ctx);
    }
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

Pe32AiSpellEvalResult pe32AiScoreMagicMist(
    const Pe32AiAreaSpellInput& in, const Pe32AiSlotTable& table) noexcept {
    if (in.affectedEnemies.empty())
        return pe32AiFinalizeSpellEval(false, false, -1.0, 0.0, in.cast, table);
    double w = 0.0;
    double acc = 0.0;
    if (!in.affectedAllies.empty()) {
        pe32AiCombineGroupFactors(
            in.affectedAllies, in.affectedEnemies,
            {{-1, 8.0}, {-2, 2.0}, {-4, 2.0}, {-5, 1.0}, {-12, 6.0}, {13, 5.0},
             {59, 7.0}, {60, 2.0}, {62, 2.0}, {63, 1.0}, {70, 5.0}, {-71, 4.0}},
            w, acc, table, in.ctx);
    } else {
        pe32AiCombineGroupFactors(
            singleton(in.caster), in.affectedEnemies,
            {{59, 7.0}, {60, 2.0}, {62, 2.0}, {63, 1.0}, {70, 5.0}, {-71, 5.0}},
            w, acc, table, in.ctx);
    }
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

Pe32AiSpellEvalResult pe32AiScoreTerror(
    const Pe32AiAreaSpellInput& in, const Pe32AiSlotTable& table) noexcept {
    if (in.affectedEnemies.empty())
        return pe32AiFinalizeSpellEval(false, false, -1.0, 0.0, in.cast, table);
    double w = 0.0;
    double acc = 0.0;
    pe32AiCombineGroupFactors(
        in.contextAllies, in.affectedEnemies,
        {{59, 7.0}, {60, 2.0}, {64, 2.0}, {65, 1.0}, {70, 5.0},
         {-85, 5.0}, {-1, 5.0}, {-6, 2.0}, {-7, 1.0}},
        w, acc, table, in.ctx);
    pe32AiCombineFactor(-kPe32AiSlotScRangeUsed, in.distance, 2.0, w, acc, table);
    if (in.pressured)
        acc = std::clamp(acc + 0.1, -1.0, 1.0);
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

Pe32AiSpellEvalResult pe32AiScoreSloth(
    const Pe32AiAreaSpellInput& in, const Pe32AiSlotTable& table) noexcept {
    if (in.affectedEnemies.empty())
        return pe32AiFinalizeSpellEval(false, false, -1.0, 0.0, in.cast, table);
    double w = 0.0;
    double acc = 0.0;
    pe32AiCombineGroupFactors(
        in.affectedAllies, in.affectedEnemies,
        {{-1, 5.0}, {-2, 1.0}, {-4, 4.0}, {-5, 4.0}, {-12, 4.0},
         {59, 5.0}, {60, 1.0}, {62, 3.0}, {63, 3.0}, {70, 3.0}},
        w, acc, table, in.ctx);
    if (!in.contextAllies.empty()) {
        pe32AiCombineGroupFactors(
            in.contextAllies, in.contextEnemies,
            {{-1, 0.5}, {-2, 0.5}, {-6, 0.5}, {-7, 0.5},
             {59, 0.5}, {60, 0.5}, {64, 0.5}, {65, 0.5}},
            w, acc, table, in.ctx);
    } else if (!in.contextEnemies.empty()) {
        pe32AiCombineGroupFactors(
            singleton(in.caster), in.contextEnemies,
            {{59, 0.5}, {60, 0.5}, {64, 0.5}, {65, 0.5}},
            w, acc, table, in.ctx);
    }
    pe32AiCombineFactor(-kPe32AiSlotScRangeUsed, in.distance, 1.0, w, acc, table);
    if (in.pressured)
        acc = std::clamp(acc + 0.1, -1.0, 1.0);
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

Pe32AiSpellEvalResult pe32AiScoreTornado(
    const Pe32AiAreaSpellInput& in, const Pe32AiSlotTable& table) noexcept {
    if (in.affectedEnemies.empty())
        return pe32AiFinalizeSpellEval(false, false, -1.0, 0.0, in.cast, table);
    std::int32_t benefit = in.netImpact;
    if (benefit == 0) {
        // Exact owner_campaign_ground_effects.cpp:52..65 tornadoImpact fallback:
        std::int32_t sum = 0;
        for (const auto& e : in.affectedEnemies)
            sum += e.canFly ? e.health : 20;
        for (const auto& a : in.affectedAllies)
            sum -= a.canFly ? (a.health * 4) / 3 : 26;
        benefit = sum * 2;
    }
    if (benefit <= 0)
        return pe32AiFinalizeSpellEval(false, false, -1.0, 0.0, in.cast, table);

    double w = 0.0;
    double acc = 0.0;
    pe32AiCombineFactor(kPe32AiSlotScDHealth, benefit, 3.0, w, acc, table);
    pe32AiCombineGroupFactors(
        in.affectedAllies, in.affectedEnemies,
        {{-1, 3.0}, {-2, 1.0}, {-4, 2.0}, {-5, 2.0}, {-70, 5.0},
         {59, 2.0}, {60, 1.0}, {62, 2.0}, {63, 2.0}, {70, 4.0}},
        w, acc, table, in.ctx);
    if (!in.contextAllies.empty()) {
        pe32AiCombineGroupFactors(
            in.contextAllies, in.contextEnemies,
            {{-1, 0.5}, {-2, 0.5}, {-6, 0.5}, {-7, 0.5},
             {59, 0.5}, {60, 0.5}, {64, 0.5}, {65, 0.5}},
            w, acc, table, in.ctx);
    } else if (!in.contextEnemies.empty()) {
        pe32AiCombineGroupFactors(
            singleton(in.caster), in.contextEnemies,
            {{59, 0.5}, {60, 0.5}, {64, 0.5}, {65, 0.5}},
            w, acc, table, in.ctx);
    }
    pe32AiCombineFactor(kPe32AiSlotScRangeUsed, in.distance, 2.0, w, acc, table);
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

Pe32AiSpellEvalResult pe32AiScoreEntangling(
    const Pe32AiAreaSpellInput& in, const Pe32AiSlotTable& table) noexcept {
    if (in.affectedEnemies.empty())
        return pe32AiFinalizeSpellEval(false, false, -1.0, 0.0, in.cast, table);
    double w = 0.0;
    double acc = 0.0;
    const auto casterVec = singleton(in.caster);
    pe32AiCombineGroupFactors(
        casterVec, in.affectedEnemies,
        {{-2, 1.0}, {-6, 1.0}, {-7, 1.0}, {60, 1.0}, {64, 1.0}, {65, 1.0}},
        w, acc, table, in.ctx);
    if (!in.contextEnemies.empty()) {
        pe32AiCombineGroupFactors(
            casterVec, in.contextEnemies,
            {{-2, 1.0}, {-6, 1.0}, {-7, 1.0}, {59, 1.0}, {60, 1.0}, {64, 1.0}, {65, 1.0}},
            w, acc, table, in.ctx);
    }
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

// ===========================================================================
// 5. Summoned Effects / Totems (69, 70, 91, 92)
// ===========================================================================
Pe32AiSpellEvalResult pe32AiScoreTotemEffect(
    const Pe32AiTotemInput& in, const Pe32AiSlotTable& table) noexcept {
    if (in.kind == Pe32AiTotemSpellKind::lorelei &&
        (in.affectedEnemies.empty() || in.overlapEnemyGuardian)) {
        return pe32AiFinalizeSpellEval(false, false, -1.0, 0.0, in.cast, table);
    }
    if (in.affectedAllies.empty() && in.affectedEnemies.empty())
        return pe32AiFinalizeSpellEval(false, false, -1.0, 0.0, in.cast, table);

    double w = 0.0;
    double acc = 0.0;
    switch (in.kind) {
    case Pe32AiTotemSpellKind::guardian:
        if (in.regionalPlacement) {
            pe32AiCombineGroupFactors(
                in.affectedAllies, in.affectedEnemies,
                {{1, 1.0}, {6, 1.0}, {7, 1.0}, {59, 3.0}, {64, 2.0}, {65, 2.0}, {70, 12.0}},
                w, acc, table, in.ctx);
        } else {
            pe32AiCombineGroupFactors(
                in.affectedAllies, in.affectedEnemies,
                {{1, 1.0}, {6, 1.0}, {7, 1.0}, {12, 12.0}, {59, 3.0}, {64, 2.0}, {65, 2.0}},
                w, acc, table, in.ctx);
        }
        if (in.overlapLorelei)
            acc += 0.1;
        break;
    case Pe32AiTotemSpellKind::totemOfLife:
        pe32AiCombineGroupFactors(
            in.affectedAllies, in.affectedEnemies,
            {{1, 4.0}, {6, 2.0}, {7, 2.0}, {12, 12.0}, {59, 1.0}, {64, 1.0}, {65, 1.0}},
            w, acc, table, in.ctx);
        if (in.overlapLorelei)
            acc -= 0.1;
        if (in.overlapAlliedGuardian)
            acc += 0.1;
        if (in.overlapEnemyGuardian)
            acc -= 0.2;
        if (in.overlapPestilence)
            acc += 0.1;
        pe32AiCombineFactor(-55, in.casterDanger, 2.0, w, acc, table);
        pe32AiCombineFactor(kPe32AiSlotScDHealth, in.totemHealingBenefit, 2.0, w, acc, table);
        break;
    case Pe32AiTotemSpellKind::totemOfFear:
        if (in.regionalPlacement) {
            pe32AiCombineGroupFactors(
                in.affectedAllies, in.affectedEnemies,
                {{1, 1.0}, {-6, 1.0}, {7, 2.0}, {12, 10.0}, {59, 2.0},
                 {64, 1.0}, {65, 1.0}, {85, 3.0}, {70, 9.0}},
                w, acc, table, in.ctx);
        } else {
            pe32AiCombineGroupFactors(
                in.affectedAllies, in.affectedEnemies,
                {{1, 1.0}, {-6, 1.0}, {7, 1.0}, {12, 10.0}, {59, 1.0},
                 {64, 1.0}, {-65, 2.0}, {85, 3.0}, {70, 9.0}},
                w, acc, table, in.ctx);
        }
        if (in.pressured)
            acc += 0.1;
        break;
    case Pe32AiTotemSpellKind::lorelei:
        pe32AiCombineGroupFactors(
            in.affectedAllies, in.affectedEnemies,
            {{-1, 3.0}, {-6, 1.0}, {7, 2.0}, {12, 5.0}, {59, 4.0},
             {64, 1.0}, {65, 1.0}, {71, 3.0}, {70, 8.0}},
            w, acc, table, in.ctx);
        if (in.hasFollowupSpell)
            acc += 0.1;
        if (in.overlapAlliedGuardian)
            acc += 0.1;
        if (in.overlapPestilence)
            acc += 0.05;
        if (in.pressured)
            acc += 0.1;
        break;
    }
    const std::int32_t manaWhole = in.cast.manaFp8 >> 8;
    if (in.maxMana > 0 && manaWhole * 2 < in.maxMana) {
        pe32AiCombineFactor(kPe32AiSlotScManaRemaining, manaWhole, w * 0.1, w, acc, table);
    }
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

// ===========================================================================
// 6. Sacrifice & Illusion (79 Lucifer's Farewell, 60 Unsummon, 86 Illusion)
// ===========================================================================
Pe32AiSpellEvalResult pe32AiScoreLucifersFarewell(
    const Pe32AiLucifersFarewellInput& in, const Pe32AiSlotTable& table) noexcept {
    // Exact owner_campaign_enchant.cpp blast damage forecast:
    const std::int32_t rawBlast =
        std::min<std::int32_t>(150, in.baseDamage + in.target.health * in.healthScale);
    auto mitigated = [&](const Pe32AiCreatureMetrics& c) -> std::int32_t {
        std::int32_t d = rawBlast;
        if (c.ironSkin) {
            const std::int32_t keep = std::max<std::int32_t>(0, 100 - in.ironSkinPct);
            d = (d * keep) / 100;
        }
        return std::min(d, std::max<std::int32_t>(0, c.health));
    };
    std::int32_t net = -in.target.health;
    for (const auto& e : in.collateralEnemies) {
        const std::int32_t d = mitigated(e);
        const bool doubleVal = (d >= e.health && e.health > 0) || e.isWizard;
        net += doubleVal ? d * 2 : d;
    }
    for (const auto& a : in.collateralAllies) {
        const std::int32_t d = mitigated(a);
        const bool doubleVal = (d >= a.health && a.health > 0) || a.isWizard;
        net -= doubleVal ? d * 2 : d;
    }
    if (net <= 0)
        return pe32AiFinalizeSpellEval(false, false, -1.0, 0.0, in.cast, table);

    double w = 0.0;
    double acc = 0.0;
    pe32AiCombineGroupFactors(
        singleton(in.target), in.threats.empty() ? in.collateralEnemies : in.threats,
        {{-1, 1.0}, {59, 1.0}, {2, 1.0}, {60, 1.0}, {-6, 1.0}, {-7, 1.0},
         {64, 1.0}, {65, 1.0}, {70, 1.0}, {-12, 1.0}},
        w, acc, table, in.ctx);
    pe32AiCombineFactor(kPe32AiSlotScDHealth, net, 1.0, w, acc, table);
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

Pe32AiSpellEvalResult pe32AiScoreUnsummon(
    const Pe32AiUnsummonInput& in, const Pe32AiSlotTable& table) noexcept {
    const std::int32_t halfMax = in.maxMana / 2;
    if (halfMax <= 0)
        return pe32AiFinalizeSpellEval(false, false, -1.0, 0.0, in.cast, table);
    const double deficit = 1.0 - static_cast<double>(in.cast.manaFp8 >> 8) / static_cast<double>(halfMax);
    double acc = deficit + deficit - 1.0;
    if (!(acc > -1.0))
        return pe32AiFinalizeSpellEval(false, false, -1.0, 0.0, in.cast, table);

    double w = 8.0;
    pe32AiCombineGroupFactors(
        in.ownedGroup, in.enemyGroup,
        {{-120, 1.0}, {113, 2.0}},
        w, acc, table, in.ctx);
    pe32AiCombineFactor(55, in.casterDanger, 2.0, w, acc, table);
    w += w;
    if (in.targetHoldingOrIdle)
        acc = std::min(1.0, acc + 0.1);
    pe32AiCombineFactor(kPe32AiSlotScRangeUsed, in.targetDistance / 4, 1.0, w, acc, table);
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

Pe32AiSpellEvalResult pe32AiScoreIllusion(
    const Pe32AiIllusionInput& in, const Pe32AiSlotTable& table) noexcept {
    double w = 25.0;
    double acc = std::clamp(in.creatureProfileScore, -1.0, 1.0);
    pe32AiCombineGroupFactors(
        in.ownedGroup, in.enemyGroup,
        {{-57, 5.0}, {-71, 10.0}},
        w, acc, table, in.ctx);
    // Exact Chaos.exe 0x0045E363..0x0045E385 (owner_campaign_actor_utility.cpp:81-86):
    // subtract 0.33 (clamped at -1.0) for each hostile owner observed with SPELL_43 Disenchant.
    for (std::int32_t i = 0; i < in.disenchantHostileCount; ++i) {
        acc = std::max(-1.0, acc - 0.33);
    }
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

// ===========================================================================
// 7. PE32 Brain1 Bounded Dijkstra Stand-Search (0x0042ED60)
// ===========================================================================
namespace {

std::int32_t wrapStandCoord(std::int32_t v, std::int32_t extent) noexcept {
    if (extent <= 0)
        return v;
    std::int32_t r = v % extent;
    return r < 0 ? r + extent : r;
}

std::int32_t wrappedStandDelta(std::int32_t a, std::int32_t b,
                               std::int32_t extent, bool wrap) noexcept {
    std::int32_t d = a - b;
    if (wrap && extent > 0) {
        if (d > extent / 2)
            d -= extent;
        else if (d < -(extent / 2))
            d += extent;
    }
    return d;
}

std::uint64_t packStandCellKey(Pe32AiGridCell c) noexcept {
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(c.x) & 0xFFFFFu) << 40u) |
           (static_cast<std::uint64_t>(static_cast<std::uint32_t>(c.y) & 0xFFFFFu) << 20u) |
           static_cast<std::uint64_t>(static_cast<std::uint32_t>(c.z) & 0xFFFFFu);
}

} // namespace

static std::vector<Pe32AiGridCell> reconstructStandPath(
    const Pe32AiStandSearchState& state) {
    std::vector<Pe32AiGridCell> path;
    if (!state.hasBest)
        return path;
    std::uint64_t cur = state.bestKey;
    for (std::size_t guard = 0; guard < 4096u; ++guard) {
        const auto it = state.records.find(cur);
        if (it == state.records.end())
            break;
        path.push_back(it->second.cell);
        if (cur == state.startKey || !it->second.hasPredecessor)
            break;
        cur = it->second.predecessor;
    }
    std::reverse(path.begin(), path.end());
    return path;
}

static void populateCompletedStandResult(
    const Pe32AiStandSearchState& state,
    std::int32_t sliceExpanded,
    Pe32AiStandSearchResult& res) {
    res.expanded = sliceExpanded;
    if (!state.hasBest)
        return;
    const std::int32_t speed = std::max<std::int32_t>(1, state.motionSpeed);
    res.found = true;
    res.stand = state.bestCell;
    res.travelCost = state.bestCost;
    res.travelTicks = state.bestCost > 0
        ? std::max<std::int32_t>(
              1, static_cast<std::int32_t>(
                     (static_cast<std::int64_t>(state.bestCost) * 461) / speed))
        : 0;
    res.path = reconstructStandPath(state);
}

Pe32AiStandSearchResult pe32AiAdvanceSpellCastStand(
    Pe32AiStandSearchState& state,
    const Pe32AiStandSearchInput& in,
    std::int32_t& budget,
    const Pe32AiStandCanCastFn& canCastFrom,
    const Pe32AiStandNeighborsFn& expandNeighbors,
    const Pe32AiStandRandomFn& nextRandom) {
    Pe32AiStandSearchResult res{};
    if (!canCastFrom)
        return res;

    // Exact 0x0042ED70 (G01): initialize fresh state when !state.initialized;
    // otherwise resume existing open set, records, and bestCost across ticks.
    if (!state.initialized) {
        state.reset();
        if (in.mapWidth <= 0 || in.mapHeight <= 0 || in.mapDepth <= 0)
            return res;
        Pe32AiGridCell start = in.start;
        if (in.wrapXY) {
            start.x = wrapStandCoord(start.x, in.mapWidth);
            start.y = wrapStandCoord(start.y, in.mapHeight);
        } else if (start.x < 0 || start.x >= in.mapWidth ||
                   start.y < 0 || start.y >= in.mapHeight) {
            return res;
        }
        if (start.z < 0 || start.z >= in.mapDepth)
            return res;

        state.start = start;
        state.startKey = packStandCellKey(start);
        state.mapWidth = in.mapWidth;
        state.mapHeight = in.mapHeight;
        state.mapDepth = in.mapDepth;
        state.maxRadiusTiles = in.maxRadiusTiles;
        state.motionSpeed = std::max<std::int32_t>(1, in.motionSpeed);
        state.wrapXY = in.wrapXY;
        state.records.reserve(static_cast<std::size_t>(
            std::min<std::int32_t>(std::max<std::int32_t>(in.maxExpansions, 16) * 4, 512)));

        Pe32AiStandNodeRecord startRec{};
        startRec.cost = 0;
        startRec.cell = start;
        startRec.predecessor = state.startKey;
        startRec.hasPredecessor = false;
        state.records[state.startKey] = startRec;
        state.open.push({0, state.nextSeq++, state.startKey, start});

        // Exact 0x0042EE59 (G02): start-cell castability fast path (bestCost = 0).
        if (canCastFrom(start)) {
            state.bestCost = 0;
            state.bestKey = state.startKey;
            state.bestCell = start;
            state.hasBest = true;
        }
        state.initialized = true;
    }

    if (!expandNeighbors || state.maxRadiusTiles <= 0) {
        populateCompletedStandResult(state, state.totalExpanded == 0 ? 1 : 0, res);
        state.initialized = false;
        return res;
    }

    std::vector<Pe32AiStandNeighbor> neighbors;
    neighbors.reserve(24u);
    std::int32_t sliceExpanded = 0;

    // Exact 0x0042EE8C (G03): loop while !open.empty() && open.top().cost < bestCost.
    while (!state.open.empty()) {
        // Discard stale heap entries whose cost was superseded by a stricter relaxation.
        const auto& peek = state.open.top();
        const auto recIt = state.records.find(peek.key);
        if (recIt == state.records.end() || peek.cost > recIt->second.cost) {
            state.open.pop();
            continue;
        }
        if (peek.cost >= state.bestCost)
            break;

        // Exact 0x0042EF50 (G04): if budget <= 0 before or right after expansion,
        // pause WITHOUT popping the current open-top node (0x0042F1B4).
        if (budget <= 0) {
            res.paused = true;
            res.expanded = sliceExpanded;
            return res;
        }

        const Pe32AiStandOpenNode cur = state.open.top();
        neighbors.clear();
        expandNeighbors(cur.cell, neighbors);
        --budget;
        ++sliceExpanded;
        ++state.totalExpanded;
        if (budget <= 0) {
            res.paused = true;
            res.expanded = sliceExpanded;
            return res;
        }
        state.open.pop();

        auto relaxNeighbor = [&](const Pe32AiStandNeighbor& nb) {
            Pe32AiGridCell next = nb.cell;
            if (state.wrapXY) {
                next.x = wrapStandCoord(next.x, state.mapWidth);
                next.y = wrapStandCoord(next.y, state.mapHeight);
            } else if (next.x < 0 || next.x >= state.mapWidth ||
                       next.y < 0 || next.y >= state.mapHeight) {
                return;
            }
            if (next.z < 0 || next.z >= state.mapDepth)
                return;
            const std::int32_t dx = std::abs(
                wrappedStandDelta(next.x, state.start.x, state.mapWidth, state.wrapXY));
            const std::int32_t dy = std::abs(
                wrappedStandDelta(next.y, state.start.y, state.mapHeight, state.wrapXY));
            const std::int32_t dz = std::abs(next.z - state.start.z);
            if (std::max(dx, dy) > state.maxRadiusTiles || dz > state.maxRadiusTiles)
                return;

            const std::int32_t edge = nb.stepCost > 0 ? nb.stepCost : 10;
            const std::int32_t nextCost = cur.cost + edge;
            const std::uint64_t nextKey = packStandCellKey(next);
            auto& rec = state.records[nextKey];
            // Exact 0x0042F01B (G06): strict < Dijkstra relaxation with predecessor.
            if (nextCost < rec.cost) {
                rec.cost = nextCost;
                rec.cell = next;
                rec.predecessor = cur.key;
                rec.hasPredecessor = true;
                state.open.push({nextCost, state.nextSeq++, nextKey, next});
                // Exact 0x0042F077 (G07): evaluate castability at relaxation time.
                if (nextCost < state.bestCost && canCastFrom(next)) {
                    state.bestCost = nextCost;
                    state.bestKey = nextKey;
                    state.bestCell = next;
                    state.hasBest = true;
                }
            }
        };

        // Exact 0x0042EF77 (G05): R250 swap-pop neighbor shuffle when RNG is supplied.
        if (nextRandom) {
            while (!neighbors.empty()) {
                const std::size_t n = neighbors.size();
                const std::size_t pick =
                    static_cast<std::size_t>((nextRandom() & 0x7fffffffu) % n);
                const Pe32AiStandNeighbor nb = neighbors[pick];
                if (pick + 1u != n)
                    neighbors[pick] = neighbors.back();
                neighbors.pop_back();
                relaxNeighbor(nb);
            }
        } else {
            for (const auto& nb : neighbors)
                relaxNeighbor(nb);
        }
    }

    // Completed (open exhausted or open.top().cost >= bestCost): reconstruct path & reset init flag.
    populateCompletedStandResult(state, sliceExpanded > 0 ? sliceExpanded : (state.totalExpanded == 0 ? 1 : 0), res);
    state.initialized = false;
    return res;
}

Pe32AiStandSearchResult pe32AiFindSpellCastStand(
    const Pe32AiStandSearchInput& in,
    const Pe32AiStandCanCastFn& canCastFrom,
    const Pe32AiStandNeighborsFn& expandNeighbors,
    const Pe32AiStandRandomFn& nextRandom) {
    if (in.maxExpansions <= 0)
        return {};
    Pe32AiStandSearchState state;
    // Allow up to in.maxExpansions full node pops in single-shot mode.
    std::int32_t budget = in.maxExpansions + 1;
    auto res = pe32AiAdvanceSpellCastStand(
        state, in, budget, canCastFrom, expandNeighbors, nextRandom);
    if (res.paused && state.hasBest) {
        // Single-shot callers still receive the best castable stand found within budget.
        res.paused = false;
        populateCompletedStandResult(state, res.expanded, res);
    }
    return res;
}

double pe32AiScoreManaReserve(const Pe32AiManaReserveInput& in) noexcept {
    if (in.maximumMana <= 0)
        return -1.0;
    const std::int64_t totalMana =
        static_cast<std::int64_t>(std::max<std::int32_t>(0, in.manaFp8) >> 8) +
        static_cast<std::int64_t>(std::max<std::int32_t>(0, in.manaSpritesReserve));
    const std::int32_t reservePct = static_cast<std::int32_t>(
        (totalMana * 100) / std::max<std::int32_t>(1, in.maximumMana));
    const std::int32_t capped = std::min<std::int32_t>(reservePct, 100);
    const std::int32_t deficit = 100 - capped;
    const std::int32_t production =
        std::max<std::int32_t>(0, in.activeProducers) *
        std::max<std::int32_t>(0, in.producerRate) * 5;
    double value =
        (static_cast<double>(deficit) + static_cast<double>(production * 3)) * 0.005 - 0.1;
    if (in.pressured) {
        value -= 0.7;
    } else if (in.summonLimit > 0) {
        const std::int32_t threshold =
            (std::max<std::int32_t>(0, in.summonCount) * 40) / in.summonLimit + 10;
        if (reservePct > threshold)
            value -= 0.2;
    }
    const double ratio =
        static_cast<double>(std::max<std::int32_t>(0, in.dangerTotal)) /
        static_cast<double>(std::max<std::int32_t>(0, in.deductionTotal) + 1);
    for (const double th : {0.5, 1.0, 2.0}) {
        if (ratio > th)
            value -= 0.1;
    }
    if (ratio > 4.0)
        value -= 0.2;
    return std::clamp(value, -1.0, 1.0);
}

namespace {

// Exact 27-entry 3D neighbor offset table at 0x005E1780 (used by 0x00412FC0).
constexpr std::array<Pe32AiGridCell, 27> kPe32TotemNeighborOffsets27{{
    {0, 0, 0},    {0, -1, 0},   {1, -1, 0},   {1, 0, 0},    {1, 1, 0},
    {0, 1, 0},    {-1, 1, 0},   {-1, 0, 0},   {-1, -1, 0},  {0, 0, -1},
    {0, -1, -1},  {1, -1, -1},  {1, 0, -1},   {1, 1, -1},   {0, 1, -1},
    {-1, 1, -1},  {-1, 0, -1},  {-1, -1, -1}, {0, 0, 1},    {0, -1, 1},
    {1, -1, 1},   {1, 0, 1},    {1, 1, 1},    {0, 1, 1},    {-1, 1, 1},
    {-1, 0, 1},   {-1, -1, 1},
}};

std::int32_t wrapCoordAi(std::int32_t v, std::int32_t span) noexcept {
    if (span <= 0)
        return 0;
    std::int32_t r = v % span;
    return r < 0 ? r + span : r;
}

std::int32_t torusSignedDeltaAi(std::int32_t from, std::int32_t to,
                                std::int32_t span, bool wrapToroidal) noexcept {
    std::int32_t d = to - from;
    if (wrapToroidal && span > 0) {
        if (d > span / 2)
            d -= span;
        else if (d < -(span / 2))
            d += span;
    }
    return d;
}

} // namespace

std::int32_t pe32AiTotemHazardHeadroom(std::uint32_t spellId) noexcept {
    switch (spellId) {
    case 65u: // Pestilence (0x41)
    case 70u: // Guardian (0x46)
    case 92u: // Lorelei (0x5c)
        return 7;
    case 69u: // Totem of Life (0x45)
    case 91u: // Totem of Fear (0x5b)
        return 6;
    default:
        return 0;
    }
}

Pe32AiTotemCellResult pe32AiFindTotemHazardCell(
    Pe32AiGridCell casterCell,
    Pe32AiGridCell targetCell,
    std::uint32_t spellId,
    Pe32AiGridCell mapDims,
    bool wrapToroidal,
    const Pe32AiTotemCellProbe& probeCell) {
    Pe32AiTotemCellResult out;
    if (!probeCell || mapDims.x <= 0 || mapDims.y <= 0 || mapDims.z <= 1)
        return out;

    // Step 1 (0x00412fc0..0x00413067): step target 1 tile toward caster with toroidal sign.
    const std::int32_t dx = torusSignedDeltaAi(targetCell.x, casterCell.x, mapDims.x, wrapToroidal);
    const std::int32_t dy = torusSignedDeltaAi(targetCell.y, casterCell.y, mapDims.y, wrapToroidal);
    auto stepCoord = [&](std::int32_t base, std::int32_t delta, std::int32_t span) -> std::int32_t {
        std::int32_t stepped = base + (delta > 0 ? 1 : (delta < 0 ? -1 : 0));
        return wrapToroidal ? wrapCoordAi(stepped, span) : std::clamp<std::int32_t>(stepped, 0, span - 1);
    };
    const Pe32AiGridCell anchor{
        stepCoord(targetCell.x, dx, mapDims.x),
        stepCoord(targetCell.y, dy, mapDims.y),
        targetCell.z,
    };

    // Step 2 (0x00413067..0x00413094): required vertical headroom H (6 or 7).
    const std::int32_t headroom = pe32AiTotemHazardHeadroom(spellId);

    // Step 3 (0x00413094..0x004132a2): probe i=0..26 using 0x005E1780 offsets.
    for (std::size_t idx = 0; idx < kPe32TotemNeighborOffsets27.size(); ++idx) {
        std::int32_t cx = anchor.x;
        std::int32_t cy = anchor.y;
        std::int32_t cz = anchor.z;
        if (idx > 0u) {
            const auto off = kPe32TotemNeighborOffsets27[idx];
            cx += off.x;
            cy += off.y;
            cz += off.z;
            if (wrapToroidal) {
                cx = wrapCoordAi(cx, mapDims.x);
                cy = wrapCoordAi(cy, mapDims.y);
            } else if (cx < 0 || cx >= mapDims.x || cy < 0 || cy >= mapDims.y) {
                continue;
            }
        }
        if (cz <= 0 || cz >= mapDims.z)
            continue;

        std::int32_t placeZ = cz;
        auto cell = probeCell(cx, cy, placeZ);
        if ((cell.flagsB0 & kPe32AiTotemPlaceableFlag) == 0u)
            continue;

        // 0x00413160..0x004131d6: if standing on a non-air full solid block (cls94 == 0x10),
        // step up 1 layer and reject if the cell above is also a non-air full solid block.
        if (cell.tileId != 0u && cell.classification94 == 0x10) {
            if (placeZ + 1 >= mapDims.z)
                continue;
            ++placeZ;
            cell = probeCell(cx, cy, placeZ);
            if (cell.tileId != 0u && cell.classification94 == 0x10)
                continue;
        }

        // 0x004131d8..0x00413201: air cell cannot float over air.
        if (cell.tileId == 0u && placeZ - 1 >= 0) {
            const auto below = probeCell(cx, cy, placeZ - 1);
            if (below.tileId == 0u)
                continue;
        }

        // 0x00413203..0x00413212: empty creature and artifact/item slots.
        if (cell.creatureOccupant != 0xffffu || cell.itemOccupant != 0xffffu)
            continue;

        // 0x00413214..0x00413251: H clear air layers strictly above placeZ.
        bool headroomOk = true;
        for (std::int32_t h = 1; h <= headroom; ++h) {
            const std::int32_t hz = placeZ + h;
            if (hz >= mapDims.z) {
                headroomOk = false;
                break;
            }
            const auto above = probeCell(cx, cy, hz);
            if (above.tileId != 0u || above.creatureOccupant != 0xffffu ||
                above.itemOccupant != 0xffffu) {
                headroomOk = false;
                break;
            }
        }
        if (!headroomOk)
            continue;

        out.found = true;
        out.baseCell = {cx, cy, placeZ};
        out.topZ = placeZ + std::max<std::int32_t>(0, headroom - 1);
        out.offsetIndex = static_cast<std::uint32_t>(idx);
        return out;
    }

    return out;
}

bool pe32AiWithinTileDistance3D(Pe32AiGridCell a,
                                Pe32AiGridCell b,
                                std::int32_t rangeTiles,
                                std::int32_t mapWidth,
                                std::int32_t mapHeight,
                                bool wrapToroidal) noexcept {
    if (rangeTiles < 0)
        return false;
    const std::int64_t dx =
        static_cast<std::int64_t>(torusSignedDeltaAi(a.x, b.x, mapWidth, wrapToroidal)) * 32;
    const std::int64_t dy =
        static_cast<std::int64_t>(torusSignedDeltaAi(a.y, b.y, mapHeight, wrapToroidal)) * 32;
    const std::int64_t dz = static_cast<std::int64_t>(b.z - a.z) * 16;
    const std::uint64_t distSqTiles = static_cast<std::uint64_t>(dx * dx + dy * dy + dz * dz) >> 10;
    const std::uint64_t maxSq =
        static_cast<std::uint64_t>(rangeTiles) * static_cast<std::uint64_t>(rangeTiles);
    return distSqTiles <= maxSq;
}

Pe32AiObsGroupFilter pe32AiObsFilterForLure(bool wantAllies) noexcept {
    Pe32AiObsGroupFilter f;
    f.wantAllies = wantAllies;
    // Exact Chaos.exe 0x00411e70: ally collector checks visible[owner] != 0 AND cand.owner == owner.
    f.strictOwnedOnly = wantAllies;
    f.requireVisibleWhenStrictOwned = wantAllies;
    f.excludeWizards = true;
    f.excludeTargetSelf = true;
    f.excludeBehavior6 = true;
    f.excludeFlag784 = true;
    f.excludeFlag798 = true;
    f.requireLos = true;
    f.useCandidateViewRangeLos = true;
    f.distanceZMode = Pe32AiObsZMode::baseZ;
    return f;
}

Pe32AiObsGroupFilter pe32AiObsFilterForMagicMist(bool wantAllies) noexcept {
    Pe32AiObsGroupFilter f;
    f.wantAllies = wantAllies;
    // Exact Chaos.exe 0x004121c0: ally collector checks visible[owner] != 0 AND cand.owner == owner.
    f.strictOwnedOnly = wantAllies;
    f.requireVisibleWhenStrictOwned = wantAllies;
    f.excludeWizards = true;
    f.requireLos = true;
    f.elevateAimLosZ = true;
    f.distanceZMode = Pe32AiObsZMode::baseZ;
    return f;
}

Pe32AiObsGroupFilter pe32AiObsFilterForTerror() noexcept {
    Pe32AiObsGroupFilter f;
    f.wantAllies = false;
    f.excludeWizards = true;
    f.excludeFlag798 = true;
    f.excludeFlagDE3 = true;
    f.requireLos = false;
    f.distanceZMode = Pe32AiObsZMode::halfHeightZ;
    return f;
}

Pe32AiObsGroupFilter pe32AiObsFilterForTotem(bool wantAllies) noexcept {
    Pe32AiObsGroupFilter f;
    f.wantAllies = wantAllies;
    // Exact Chaos.exe 0x00412cc0: ally collector checks visible[owner] != 0 AND cand.owner == owner.
    f.strictOwnedOnly = wantAllies;
    f.requireVisibleWhenStrictOwned = wantAllies;
    f.excludeWizards = false;
    f.requireLos = true;
    f.distanceZMode = Pe32AiObsZMode::topHeadZ;
    return f;
}

Pe32AiObsGroupFilter pe32AiObsFilterForHostilesExcludingHermes() noexcept {
    Pe32AiObsGroupFilter f;
    f.wantAllies = false;
    f.ignoreDistance = true;
    f.excludeHermes = true;
    return f;
}

Pe32AiObsGroupFilter pe32AiObsFilterForHostilesIn3DRange() noexcept {
    Pe32AiObsGroupFilter f;
    f.wantAllies = false;
    return f;
}

Pe32AiObsGroupFilter pe32AiObsFilterForOpenSky(bool strictOwned) noexcept {
    Pe32AiObsGroupFilter f;
    f.wantAllies = strictOwned;
    f.strictOwnedOnly = strictOwned;
    f.requireOpenSky = true;
    return f;
}

Pe32AiObsGroupFilter pe32AiObsFilterForNonLevitatingHostiles() noexcept {
    Pe32AiObsGroupFilter f;
    f.wantAllies = false;
    f.excludeFlag798 = true;
    return f;
}

Pe32AiObsGroupFilter pe32AiObsFilterForPestilence(bool strictOwned) noexcept {
    Pe32AiObsGroupFilter f;
    f.wantAllies = strictOwned;
    f.strictOwnedOnly = strictOwned;
    f.excludeUndead = true;
    return f;
}

Pe32AiObsGroupFilter pe32AiObsFilterForBury(bool strictOwned) noexcept {
    Pe32AiObsGroupFilter f;
    f.wantAllies = strictOwned;
    f.strictOwnedOnly = strictOwned;
    f.requireUndead = true;
    return f;
}

Pe32AiObsGroupFilter pe32AiObsFilterForStrictOwnedIn3DRange() noexcept {
    Pe32AiObsGroupFilter f;
    f.wantAllies = true;
    f.strictOwnedOnly = true;
    return f;
}

bool pe32AiHasOpenSky(
    Pe32AiGridCell position,
    std::int32_t creatureHeight,
    std::int32_t mapDepth,
    const Pe32AiTotemCellProbe& probeCell) {
    if (!probeCell || mapDepth <= 0)
        return true;
    const std::int32_t startZ = position.z + std::max<std::int32_t>(0, creatureHeight);
    if (startZ >= mapDepth)
        return true;
    for (std::int32_t z = std::max<std::int32_t>(0, startZ); z < mapDepth; ++z) {
        const auto info = probeCell(position.x, position.y, z);
        if (info.tileId != 0u || info.creatureOccupant != 0xffffu)
            return false;
    }
    return true;
}

bool pe32AiMatchesObsGroupFilter(
    const Pe32AiObsGroupFilter& filter,
    const Pe32AiObsCandidateState& cand,
    Pe32AiGridCell aimCell,
    std::int32_t rangeTiles,
    Pe32AiGridCell mapDims,
    bool wrapToroidal,
    const std::function<bool(Pe32AiGridCell fromCell, Pe32AiGridCell toCell)>& hasClearLos) {
    if (!cand.alive)
        return false;
    if (filter.strictOwnedOnly) {
        if (filter.requireVisibleWhenStrictOwned && !cand.visibleToOwner)
            return false;
        if (!cand.isStrictOwnedByOwner)
            return false;
    } else {
        if (!cand.visibleToOwner)
            return false;
        if (filter.wantAllies != cand.isAlliedToOwner)
            return false;
    }
    if (filter.excludeTargetSelf && cand.isSameAsTarget)
        return false;
    if (filter.excludeWizards && cand.isWizard)
        return false;
    if (filter.excludeHermes && cand.isHermes)
        return false;
    if (filter.excludeBehavior6 && cand.hasBehavior6)
        return false;
    if (filter.excludeFlag784 && cand.hasFlag784)
        return false;
    if (filter.excludeFlag798 && cand.hasFlag798)
        return false;
    if (filter.excludeFlagDE3 && cand.hasFlagDE3)
        return false;
    if (filter.requireUndead && !cand.isUndead)
        return false;
    if (filter.excludeUndead && cand.isUndead)
        return false;
    if (filter.requireOpenSky && !cand.hasOpenSky)
        return false;

    const std::int32_t h = std::max<std::int32_t>(1, cand.creatureHeight);
    if (!filter.ignoreDistance) {
        Pe32AiGridCell distPos = cand.position;
        if (filter.distanceZMode == Pe32AiObsZMode::halfHeightZ)
            distPos.z += (h / 2);
        else if (filter.distanceZMode == Pe32AiObsZMode::topHeadZ)
            distPos.z += (h - 1);

        if (!pe32AiWithinTileDistance3D(distPos, aimCell, rangeTiles, mapDims.x, mapDims.y,
                                        wrapToroidal)) {
            return false;
        }
    }

    if (filter.requireLos && hasClearLos) {
        Pe32AiGridCell fromCell = aimCell;
        if (filter.aimLosZOffset > 0) {
            fromCell.z = mapDims.z > 0
                             ? std::min<std::int32_t>(fromCell.z + filter.aimLosZOffset,
                                                      mapDims.z - 1)
                             : (fromCell.z + filter.aimLosZOffset);
        }
        if (filter.elevateAimLosZ && mapDims.z > 0 && fromCell.z + 1 < mapDims.z)
            ++fromCell.z;
        const Pe32AiGridCell toCell{cand.position.x, cand.position.y, cand.position.z + (h - 1)};
        if (!hasClearLos(fromCell, toCell))
            return false;
    }

    return true;
}

bool pe32AiSpyingEyeAdmits(std::int32_t usedCap,
                           std::int32_t limitCap,
                           std::int32_t existingEyes,
                           std::int32_t otherOwnedUnits) noexcept {
    // Exact owner_campaign_scout_raise.cpp:114-131 (prepareCampaignSpyingEyeTask):
    // requires at least 5 free capacity slots, <= 4 existing eyes, >= 3 other units,
    // and at least a 3:1 ratio of other owned units per existing Spying Eye.
    if (limitCap <= usedCap + 4)
        return false;
    if (existingEyes < 0 || existingEyes > 4 || otherOwnedUnits < 3)
        return false;
    if (existingEyes != 0 && (otherOwnedUnits / existingEyes) < 3)
        return false;
    return true;
}

Pe32AiSpellEvalResult pe32AiScoreSpyingEye(
    const Pe32AiSpyingEyeInput& in, const Pe32AiSlotTable& table) noexcept {
    // Exact owner_campaign_scout_raise.cpp:52-68 (eyeScore) + 173-175:
    double base = static_cast<double>(std::max<std::int32_t>(0, in.visibleSightSamples)) * 0.05;
    if (!in.elevated) {
        const std::int32_t clampedRestricted =
            std::clamp<std::int32_t>(in.restrictedDirs, 0, 18);
        base -= static_cast<double>(clampedRestricted) * 0.08;
    }
    const double heightTerm =
        in.aimZ < 20 ? static_cast<double>(20 - in.aimZ) * 0.02 : 0.0;
    double acc = std::clamp(base + (in.elevated ? 0.3 : -0.15) - heightTerm, -1.0, 1.0);
    double w = 4.0;
    pe32AiCombineGroupFactors(
        in.ownedGroup, in.enemyGroup,
        {{1, 1.5}, {-59, 1.0}},
        w, acc, table, in.ctx);
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}

Pe32AiSpellEvalResult pe32AiScoreGroupHaste(
    const Pe32AiGroupHasteInput& in, const Pe32AiSlotTable& table) noexcept {
    // Exact owner_campaign_group_haste.cpp:25-60 (scoreGroup):
    if (in.unhurriedCount <= 0 || (in.includesCaster && in.unhurriedCount == 1))
        return pe32AiFinalizeSpellEval(false, false, -1.0, 0.0, in.cast, table);
    const std::int32_t denom = in.unhurriedCount * 4;
    const std::int32_t measurement =
        (in.totalTravelMetric - std::max<std::int32_t>(0, in.maxRange)) / denom;
    if (measurement <= 0)
        return pe32AiFinalizeSpellEval(false, false, -1.0, 0.0, in.cast, table);
    const std::int32_t hurried = std::max<std::int32_t>(0, in.alreadyHurried);
    double acc = static_cast<double>(hurried) /
                     static_cast<double>(hurried + in.unhurriedCount) -
                 0.5;
    double w = 2.0;
    pe32AiCombineFactor(kPe32AiSlotScRangeUsed, measurement, 4.0, w, acc, table);
    pe32AiCombineGroupFactors(
        in.groupMembers, in.enemyGroup,
        {{2, 2.5}, {4, 2.0}, {5, 2.0}, {8, 1.0}, {13, 1.0}, {61, 2.0}},
        w, acc, table, in.ctx);
    Pe32AiSpellCastCommon cast = in.cast;
    cast.castCount = static_cast<std::uint32_t>(in.unhurriedCount);
    return pe32AiFinalizeSpellEval(true, false, acc, w, cast, table);
}

std::vector<Pe32AiGridCell> pe32AiBuildGraveyardCache(
    Pe32AiGridCell mapDims,
    const Pe32AiGraveyardTilePredicate& isGraveyardTile) {
    std::vector<Pe32AiGridCell> cache;
    if (!isGraveyardTile || mapDims.x <= 0 || mapDims.y <= 0 || mapDims.z <= 0)
        return cache;
    for (std::int32_t y = 0; y < mapDims.y; ++y) {
        for (std::int32_t x = 0; x < mapDims.x; ++x) {
            for (std::int32_t z = 0; z < mapDims.z; ++z) {
                if (isGraveyardTile(x, y, z)) {
                    if (cache.size() < kPe32GraveyardCacheCapacity) {
                        cache.push_back({x, y, z});
                        break; // Exact 0x00448F2E -> 0x00448F32: advance to next x column
                    }
                }
            }
        }
    }
    return cache;
}

bool pe32AiHasGraveyardInRange(
    const std::vector<Pe32AiGridCell>& cache,
    Pe32AiGridCell origin,
    std::int32_t rangeTiles,
    Pe32AiGridCell mapDims,
    bool wrapToroidal,
    const Pe32AiGraveyardTilePredicate& isGraveyardTile,
    Pe32AiGridCell* outNearest) {
    if (rangeTiles < 0 || !isGraveyardTile)
        return false;
    const std::int32_t maxOct = rangeTiles * 2;
    bool found = false;
    std::int32_t bestOct = std::numeric_limits<std::int32_t>::max();
    Pe32AiGridCell bestCell{};
    const std::size_t limit = std::min(cache.size(), kPe32GraveyardCacheCapacity);
    for (std::size_t i = 0; i < limit; ++i) {
        const auto& cell = cache[i];
        const std::int32_t dx =
            std::abs(torusSignedDeltaAi(origin.x, cell.x, mapDims.x, wrapToroidal));
        const std::int32_t dy =
            std::abs(torusSignedDeltaAi(origin.y, cell.y, mapDims.y, wrapToroidal));
        const std::int32_t dz = std::abs(origin.z - cell.z);
        const std::int32_t dMax = std::max(dx, dy);
        const std::int32_t dMin = std::min(dx, dy);
        // Exact 0x004F4B30 3D octile distance (2*max + min + dz).
        const std::int32_t oct = dMax * 2 + dMin + dz;
        if (oct > maxOct)
            continue;
        if (!isGraveyardTile(cell.x, cell.y, cell.z))
            continue;
        found = true;
        if (oct < bestOct) {
            bestOct = oct;
            bestCell = cell;
        }
    }
    if (found && outNearest)
        *outNearest = bestCell;
    return found;
}

std::int32_t pe32AiCountTotemsInRange(
    const std::vector<Pe32AiTotemEffectEntry>& effects,
    Pe32AiGridCell aimCell,
    std::int32_t rangeTiles,
    bool wantHostile,
    Pe32AiGridCell mapDims,
    bool wrapToroidal) noexcept {
    std::int32_t count = 0;
    for (const auto& ef : effects) {
        if (ef.spellId != 69u && ef.spellId != 70u)
            continue;
        if (wantHostile == ef.alliedToQueryOwner)
            continue;
        if (pe32AiWithinTileDistance3D(ef.position, aimCell, rangeTiles, mapDims.x, mapDims.y,
                                       wrapToroidal)) {
            ++count;
        }
    }
    return count;
}

bool pe32AiCasterWillEnterEffect(
    const Pe32AiCasterRouteState& caster,
    Pe32AiGridCell effectCenter,
    std::int32_t effectRadius,
    Pe32AiGridCell mapDims,
    bool wrapToroidal) noexcept {
    if (pe32AiWithinTileDistance3D(caster.position, effectCenter, effectRadius, mapDims.x,
                                   mapDims.y, wrapToroidal)) {
        return true;
    }
    if (caster.behavior == 1u)
        return false;
    if (caster.destination.x == caster.position.x &&
        caster.destination.y == caster.position.y &&
        caster.destination.z == caster.position.z) {
        return false;
    }
    bool hit = false;
    if (caster.hasRegionalRoute) {
        const std::size_t maxWaypoints = std::min<std::size_t>(caster.routeWaypoints.size(), 50u);
        for (std::size_t i = caster.routeCursor; i < maxWaypoints; ++i) {
            if (pe32AiWithinTileDistance3D(caster.routeWaypoints[i], effectCenter, effectRadius,
                                           mapDims.x, mapDims.y, wrapToroidal)) {
                hit = true;
                break;
            }
        }
    }
    if (pe32AiWithinTileDistance3D(caster.destination, effectCenter, effectRadius, mapDims.x,
                                   mapDims.y, wrapToroidal)) {
        return true;
    }
    return hit;
}

std::int32_t pe32AiTaskEvaluationDeadline(
    std::uint32_t taskKind,
    std::int32_t baseTick,
    std::int32_t groupMemberCount) noexcept {
    const std::int32_t n = std::max<std::int32_t>(0, groupMemberCount);
    switch (taskKind) {
    case 6u:  return baseTick + 20 + 2 * n; // 0x40f00a: 0x14 + 2*N
    case 7u:  return baseTick + 20 + 2 * n; // 0x40f040: 0x14 + 2*N
    case 8u:  return baseTick + 40 + 2 * n; // 0x40f076: 0x28 + 2*N
    case 9u:  return baseTick + 15;         // 0x40f0ac: 0x0f
    case 10u: return baseTick + 10;         // 0x40f0b9: 0x0a
    case 11u: return baseTick + 5 + 2 * n;  // 0x40f0c6: 0x05 + 2*N
    case 12u: return baseTick + 15 + 2 * n; // 0x40f0fc: 0x0f + 2*N
    case 13u: return baseTick + 5;          // 0x40f132: 0x05
    case 14u: return baseTick + 10 + 2 * n; // 0x40f13f: 0x0a + 2*N
    default:  return baseTick + 30;         // 0x40f175: 0x1e
    }
}

bool pe32AiWizardIsCriticalLowHealthAndDanger(
    bool isWizard,
    bool blocked7c,
    std::int32_t health,
    std::int32_t maxHealth,
    std::int32_t dangerNumerator,
    std::int32_t dangerDenominator) noexcept {
    if (!isWizard || blocked7c)
        return false;
    if (health > maxHealth / 2)
        return false;
    const double denom = static_cast<double>(std::max<std::int32_t>(0, dangerDenominator) + 1);
    return (static_cast<double>(dangerNumerator) / denom) > 0.5;
}

Pe32AiKind10PrepareResult pe32AiCanPrepareKind10EvadeDetection(
    const Pe32AiKind10PrepareInput& in) noexcept {
    Pe32AiKind10PrepareResult out;
    if (in.evadeDetectionWeight <= 0)
        return out;
    if (in.groupInvalid || in.groupFlag39)
        return out;
    if (!in.allMembersHaveValidRegion)
        return out;
    if (!in.allMembersOffSpecialCells && !in.singleUnblockedWizardWithMana)
        return out;
    if (!in.groupHasUnblockedWizard)
        return out;
    if (!in.ownerHasLivingWizard || in.ownerWizardCritical)
        return out;
    if (in.visibleHostileCount <= 0)
        return out;
    out.admitted = true;
    out.deadlineTick = pe32AiTaskEvaluationDeadline(10u, in.currentTick, in.groupMemberCount);
    return out;
}

bool pe32AiRoamCellSupported(
    Pe32AiGridCell candidate,
    Pe32AiGridCell anchor,
    Pe32AiGridCell avoidOrigin,
    std::int32_t maxRadius,
    std::int32_t ownerRange,
    std::uint32_t roamMode,
    std::int32_t waterLevel,
    std::int32_t creatureHeight,
    Pe32AiGridCell mapDims,
    bool wrapToroidal,
    const std::function<bool(Pe32AiGridCell)>& canStandFn) {
    if (!pe32AiWithinTileDistance3D(candidate, anchor, maxRadius, mapDims.x, mapDims.y,
                                    wrapToroidal)) {
        return false;
    }
    const std::int32_t innerRadius = std::min(ownerRange, maxRadius) - 1;
    if (pe32AiWithinTileDistance3D(candidate, avoidOrigin, innerRadius, mapDims.x, mapDims.y,
                                   wrapToroidal)) {
        return false;
    }
    if (roamMode > 3u)
        return false;
    if (roamMode == 0u)
        return true;
    const bool standable = canStandFn ? canStandFn(candidate) : false;
    if (roamMode == 1u)
        return standable;
    if (standable)
        return false;
    if (roamMode == 2u)
        return candidate.z >= waterLevel;
    // mode 3: unsigned compare (cand.z >= waterLevel - height && cand.z < waterLevel)
    const std::int32_t minSwimZ = waterLevel - std::max<std::int32_t>(0, creatureHeight);
    return candidate.z >= minSwimZ && candidate.z < waterLevel;
}

std::int32_t pe32AiTeleportDestinationDanger(
    std::int32_t regionIdx,
    std::int32_t regionCount,
    const std::function<std::int32_t(std::int32_t)>& evalRegionDanger) {
    if (regionIdx < 0)
        return kPe32TeleportNoRegionDangerSentinel;
    if (regionIdx >= regionCount || !evalRegionDanger)
        return 0;
    return evalRegionDanger(regionIdx);
}

bool pe32AiPlaceOfPowerOccupiedByAlly(
    std::int32_t ownerIdx,
    std::int32_t popIdx,
    const std::vector<Pe32AiGridCell>& powerPoints,
    const std::vector<Pe32AiPopAllyProbeCreature>& creatures,
    const std::function<bool(std::int32_t ownerA, std::int32_t ownerB)>& isAlliedFn,
    Pe32AiGridCell mapDims,
    bool wrapToroidal) {
    if (ownerIdx < 0 || popIdx < 0 ||
        static_cast<std::size_t>(popIdx) >= powerPoints.size() || !isAlliedFn) {
        return false;
    }
    auto wrapAxis = [](std::int32_t v, std::int32_t span) noexcept -> std::int32_t {
        if (span <= 0)
            return v;
        while (v < 0)
            v += span;
        while (v >= span)
            v -= span;
        return v;
    };
    Pe32AiGridCell popPos = powerPoints[static_cast<std::size_t>(popIdx)];
    if (wrapToroidal) {
        popPos.x = wrapAxis(popPos.x, mapDims.x);
        popPos.y = wrapAxis(popPos.y, mapDims.y);
    }
    for (const auto& cr : creatures) {
        if (!cr.alive || !cr.stationedOnPlaceOfPower)
            continue;
        if (cr.owner == ownerIdx)
            continue;
        if (!isAlliedFn(ownerIdx, cr.owner))
            continue;
        if (pe32AiWithinTileDistance3D(popPos, cr.position, kPe32AiPlaceOfPowerAllyRadius,
                                       mapDims.x, mapDims.y, wrapToroidal)) {
            return true;
        }
    }
    return false;
}

bool pe32AiStepOneCellTowardTarget(
    Pe32AiGridCell& pos,
    Pe32AiGridCell target,
    Pe32AiGridCell mapDims,
    const std::function<Pe32AiStepCellProbe(std::int32_t x, std::int32_t y, std::int32_t z)>&
        probeCell,
    bool wrapToroidal) {
    if (!probeCell || mapDims.x <= 0 || mapDims.y <= 0 || mapDims.z <= 1)
        return false;
    auto wrapAxis = [](std::int32_t v, std::int32_t span) noexcept -> std::int32_t {
        if (span <= 0)
            return v;
        while (v < 0)
            v += span;
        while (v >= span)
            v -= span;
        return v;
    };
    // Exact 0x00417363..0x004173af: dx = target.x - pos.x, dy = target.y - pos.y;
    // negate if |d| > span / 2 (shortest toroidal step).
    std::int32_t dx = target.x - pos.x;
    std::int32_t dy = target.y - pos.y;
    if (wrapToroidal) {
        if (std::abs(dx) > mapDims.x / 2)
            dx = -dx;
        if (std::abs(dy) > mapDims.y / 2)
            dy = -dy;
    }
    // Exact 0x004173b1..0x004173e6: step pos.x and pos.y by +/-1 with toroidal wrap.
    if (dx > 0) {
        pos.x = wrapToroidal ? wrapAxis(pos.x + 1, mapDims.x)
                             : std::clamp(pos.x + 1, 0, mapDims.x - 1);
    } else if (dx < 0) {
        pos.x = wrapToroidal ? wrapAxis(pos.x - 1, mapDims.x)
                             : std::clamp(pos.x - 1, 0, mapDims.x - 1);
    }
    if (dy > 0) {
        pos.y = wrapToroidal ? wrapAxis(pos.y + 1, mapDims.y)
                             : std::clamp(pos.y + 1, 0, mapDims.y - 1);
    } else if (dy < 0) {
        pos.y = wrapToroidal ? wrapAxis(pos.y - 1, mapDims.y)
                             : std::clamp(pos.y - 1, 0, mapDims.y - 1);
    }
    // Exact 0x004173ea..0x0041748e: scan z-1, z, z+1 for non-void, non-full-block,
    // unoccupied air cell (1 <= curZ < mapDims.z).
    pos.z -= 1;
    for (int i = 0; i < 3; ++i) {
        const std::int32_t curZ = pos.z;
        if (curZ > 0 && curZ < mapDims.z) {
            const auto cell = probeCell(pos.x, pos.y, curZ);
            if (!cell.isVoid && cell.classification94 != 0x10 && cell.unoccupied &&
                cell.terrainId == 0u) {
                return true;
            }
            if (curZ >= mapDims.z - 1)
                return false;
        }
        pos.z = curZ + 1;
    }
    return false;
}

// ---------------------------------------------------------------------------
// 21. AI Task Queue & Execution Micro-Rules (100-249 B Band)
// ---------------------------------------------------------------------------

double pe32AiTaskAbandonProbability(const Pe32AiTaskAbandonInput& in) noexcept {
    if (in.endTick == in.startTick || in.taskAttempts == -1 ||
        (in.hasOwnerWizard && in.wizardDenominator == -1)) {
        return std::numeric_limits<double>::quiet_NaN();
    }
    const double wizRatio = in.hasOwnerWizard
        ? static_cast<double>(in.wizardNumerator) /
              static_cast<double>(static_cast<std::int64_t>(in.wizardDenominator) + 1)
        : 0.0;
    const double taskSuccessRatio =
        static_cast<double>(static_cast<std::int64_t>(in.taskSuccesses) + 1) /
        static_cast<double>(static_cast<std::int64_t>(in.taskAttempts) + 1);
    const double numer =
        taskSuccessRatio * (static_cast<double>(in.taskBaseline) + kPe32AiAbandonEpsilon);
    const double denom = wizRatio + kPe32AiAbandonEpsilon;
    const double base = numer / denom;
    const double elapsed =
        static_cast<double>(static_cast<std::int64_t>(in.nowTick) - in.startTick) /
        static_cast<double>(static_cast<std::int64_t>(in.endTick) - in.startTick);
    return std::pow(base, elapsed);
}

bool pe32AiTaskShouldAbandon(const Pe32AiTaskAbandonInput& in) noexcept {
    if (in.endTick == in.startTick || in.taskAttempts == -1 ||
        (in.hasOwnerWizard && in.wizardDenominator == -1)) {
        return false;
    }
    const double prob = pe32AiTaskAbandonProbability(in);
    if (!std::isfinite(prob))
        return std::isnan(prob) ? false : (prob < static_cast<double>(kPe32AiAbandonThreshold));
    return prob < static_cast<double>(kPe32AiAbandonThreshold);
}

Pe32AiAttackTaskExecResult pe32AiExecuteAttackTask(
    const Pe32AiAttackTaskExecInput& in) noexcept {
    Pe32AiAttackTaskExecResult out;
    // Exact 0x0043ef37..0x0043ef77: creature present, 0x0051e4a0 hostile check,
    // owner in [0, 7], target visible to owner ([target+owner*4+0x24] != 0),
    // and target alive ([target+0xe4] != 0).
    if (in.hasCreature && !in.sameActor && !in.ownersAllied &&
        in.attackerOwner >= 0 && in.attackerOwner < 8 &&
        in.targetVisibleToOwner && in.targetHealth != 0) {
        out.issuedAttackOrder = true;
    }
    // Exact 0x0043ef7c..0x0043ef9a: always draws from AI PRNG 0x006a29d8.
    out.nextDelayTicks = kPe32AiAttackExecDelayBase +
                         static_cast<std::int32_t>((in.aiRngRaw & 0x7fffffffu) %
                                                   static_cast<std::uint32_t>(kPe32AiAttackExecDelaySpan));
    return out;
}

double pe32AiExponentialDelay(float mean, std::uint32_t aiRngRaw) noexcept {
    const std::uint32_t masked = aiRngRaw & 0x7fffffffu;
    if (masked == 0u)
        return 0.0;
    const double u = static_cast<double>(masked) * static_cast<double>(kPe32AiExpUniformScale);
    return -static_cast<double>(mean) * std::log(u);
}

Pe32AiMoveTaskExecResult pe32AiExecuteMoveTask(
    const Pe32AiMoveTaskExecInput& in,
    const std::function<std::uint32_t()>& aiRngNext) {
    Pe32AiMoveTaskExecResult out;
    out.destination = in.destination;
    out.nextDelayTicks = in.baseDelay;
    // Exact 0x0043fee7..0x0043fef4 & 0x0043ff3f: null creature or busy (0x0051e470 != 0)
    // skips move order and returns [task + 0x16b] without consuming AI PRNG.
    if (!in.hasCreature || in.creatureBusy)
        return out;

    out.issuedMoveOrder = true;
    out.consumedAiRng = true;
    const std::uint32_t raw = aiRngNext ? aiRngNext() : 0u;
    const double delay = pe32AiExponentialDelay(
        static_cast<float>(in.speciesWanderDelay), raw);
    const double total = static_cast<double>(in.baseDelay) + delay;
    if (!std::isfinite(total) ||
        total >= static_cast<double>(std::numeric_limits<std::int32_t>::max())) {
        out.nextDelayTicks = std::numeric_limits<std::int32_t>::max();
    } else if (total <= static_cast<double>(std::numeric_limits<std::int32_t>::min())) {
        out.nextDelayTicks = std::numeric_limits<std::int32_t>::min();
    } else {
        // Exact 0x0043ff37 -> 0x0059bee0 (_ftol): truncate toward zero.
        out.nextDelayTicks = static_cast<std::int32_t>(std::trunc(total));
    }
    return out;
}

bool pe32AiGroupIsSoleWizard(const std::vector<std::uint32_t>& memberSpecies) noexcept {
    if (memberSpecies.size() != 1u)
        return false;
    const std::uint32_t sp = memberSpecies.front();
    return sp == 0u || sp == 24u || sp == 25u || sp == 26u;
}

Pe32AiSimpleMoveTaskResult pe32AiExecuteSimpleMoveTask(
    const Pe32AiSimpleMoveTaskInput& in) noexcept {
    Pe32AiSimpleMoveTaskResult out;
    out.issuedMoveOrder = in.hasCreature;
    out.destination = in.destination;
    // Exact 0x0043f1b4..0x0043f1d1: always draws AI PRNG (0x006a29d8) and
    // returns 50 + ((raw & 0x7fffffff) % 100).
    out.nextDelayTicks =
        kPe32AiAttackExecDelayBase +
        static_cast<std::int32_t>((in.aiRngRaw & 0x7fffffffu) %
                                  static_cast<std::uint32_t>(kPe32AiAttackExecDelaySpan));
    return out;
}

std::int32_t pe32MapCountHostileOccupiedPoPs(
    std::int32_t ownerIdx,
    const std::array<bool, kPe32ArmySlotCount>& armyActive,
    const std::vector<std::array<std::int32_t, kPe32ArmySlotCount>>& popOccupancy) noexcept {
    std::int32_t count = 0;
    // Exact 0x004f3930..0x004f398c: for each PoP, count once if any active army
    // (esi != ownerIdx) holds a non-(-1) occupancy slot at [map + 0x1b0 + p*32 + esi*4].
    for (const auto& popSlots : popOccupancy) {
        for (std::size_t army = 0u; army < kPe32ArmySlotCount; ++army) {
            if (static_cast<std::int32_t>(army) == ownerIdx)
                continue;
            if (!armyActive[army])
                continue;
            if (popSlots[army] != -1) {
                ++count;
                break;
            }
        }
    }
    return count;
}

float pe32AiComputeSupportDeltaRatioVsWizard(
    bool hasOwnerWizard,
    bool isOwnerWizard,
    std::int32_t supportScore,
    std::int32_t baselineSupport92a,
    std::int32_t denominator922) noexcept {
    // Exact 0x0052a104..0x0052a10a -> 0x0052a142: return 0.0f ([0x005c5bb0]).
    if (!hasOwnerWizard || isOwnerWizard)
        return 0.0f;
    // Exact 0x0052a11f..0x0052a13f: fild(supportScore - [+0x92a]) / fidiv([+0x922] + 1).
    const std::int64_t diff =
        static_cast<std::int64_t>(supportScore) - static_cast<std::int64_t>(baselineSupport92a);
    const std::int64_t denom = static_cast<std::int64_t>(denominator922) + 1;
    if (denom == 0)
        return 0.0f;
    return static_cast<float>(static_cast<double>(diff) / static_cast<double>(denom));
}

bool pe32AiCreatureHasMeleePowerAndNotDragon(
    std::int32_t meleePower90e,
    std::uint32_t speciesId) noexcept {
    // Exact 0x0052a410..0x0052a42b: [+0x90e] > 0 && species (+0xa8) != 18 (0x12).
    return meleePower90e > 0 && speciesId != kPe32SpeciesDragon;
}

bool pe32ArmyManagerHasActiveHostileArmy(
    std::int32_t ownerIdx,
    const std::array<Pe32ArmyHostilityEntry, kPe32ArmySlotCount>& armies) noexcept {
    if (ownerIdx < 0 || ownerIdx >= static_cast<std::int32_t>(kPe32ArmySlotCount))
        return false;
    const auto idx = static_cast<std::size_t>(ownerIdx);
    // Exact 0x00466980..0x004669bb: scan Army[0..7] (stride 0x154); return true iff
    // [+0] != 0 && [+4] != 0 && byte[+0x18 + ownerIdx] == 0 (hostile).
    for (const auto& army : armies) {
        if (army.active && army.initialized4 && !army.alliedWith[idx])
            return true;
    }
    return false;
}

} // namespace mnm::game
