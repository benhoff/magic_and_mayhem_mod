#include "pe32_spell_ai_support.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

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
    return static_cast<std::int32_t>(std::clamp<std::int64_t>(
        sum, std::numeric_limits<std::int32_t>::min(),
        std::numeric_limits<std::int32_t>::max()));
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
    res.rawScore = std::isfinite(rawScore) ? std::clamp(rawScore, -1.0, 1.0) : 0.0;
    res.totalWeight = (std::isfinite(totalWeight) && totalWeight > 0.0) ? totalWeight : 0.0;
    if (!admissible) {
        res.finalScore = -1.0;
        return res;
    }
    if (instantMaxScore) {
        res.finalScore = 1.0;
        return res;
    }
    // Exact Chaos.exe 0x0040ec88..0x0040ec9d (AiScoreSpellCast):
    // if wait > 200, return -1.0f immediately BEFORE calling 0x0040ed48 jitter.
    if (cast.castRange > 200) {
        res.finalScore = -1.0;
        return res;
    }
    Pe32AiSpellCastInput sc;
    sc.manaFp8 = cast.manaFp8;
    sc.castRange = cast.castRange;
    sc.spellManaCost = cast.spellManaCost;
    sc.castCount = cast.castCount;
    sc.spellPriorP = cast.spellPriorP;
    // Exact Chaos.exe 0x0040EC70 (AiScoreSpellCast) -> 0x0040EA00 (CombineFactor):
    // preserve exact caller totalWeight (including 0.0 for empty-group Excalibur /
    // Scythian Bow evaluations, where 0x40EA00 leaves score=0.0 so only the
    // spellPriorP Bayes transform applies).
    sc.initialTotalWeight = res.totalWeight;
    sc.initialScore = res.rawScore;
    // Exact Chaos.exe 0x0040EC88: when wait > 200 (kPe32AiSpellCastMaxRange),
    // AiScoreSpellCast returns -1.0f immediately without drawing jitter RNG (0x40ed48).
    if (cast.rngNext != nullptr && sc.castRange <= kPe32AiSpellCastMaxRange) {
        sc.applyJitter = true;
        sc.rngRaw = cast.rngNext(cast.rngCtx);
    } else {
        sc.applyJitter = false;
    }
    res.finalScore = pe32AiScoreSpellCast(sc, table);
    return res;
}

// ===========================================================================
// 1. Ally Healing & Protection / Buffs
// ===========================================================================
Pe32AiSpellEvalResult pe32AiScoreCure(
    const Pe32AiCureInput& in, const Pe32AiSlotTable& table) noexcept {
    const std::int64_t maxHp = std::max<std::int64_t>(1, in.maxHealth);
    const std::int64_t missing = std::max<std::int64_t>(0, maxHp - static_cast<std::int64_t>(in.target.health));
    const std::int64_t danger = static_cast<std::int64_t>(in.target.health) - (in.recentDamage / 2);
    const bool urgent = danger < (maxHp / 2);
    // Exact Chaos.exe 0x0044630d (owner_campaign_wizard.cpp:136):
    // curePriority (+50) boosts healVal below; it does NOT bypass urgent || missing >= healing.
    if (!urgent && missing < static_cast<std::int64_t>(in.healing))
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
    const std::int64_t healVal64 =
        std::min<std::int64_t>(missing, std::max<std::int64_t>(0, in.healing)) +
        std::max<std::int64_t>(0, in.recentDamage) +
        (in.curePriority ? 50 : 0);
    const std::int32_t healVal = static_cast<std::int32_t>(std::clamp<std::int64_t>(
        healVal64, std::numeric_limits<std::int32_t>::min(),
        std::numeric_limits<std::int32_t>::max()));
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
    const std::int64_t str = std::max<std::int64_t>(1, in.spellStrength);
    const std::int64_t mr = std::max<std::int64_t>(0, in.target.magicResist);
    const std::int64_t chance = (str * 100) / (str + mr);
    const std::int64_t benefit64 =
        (static_cast<std::int64_t>(in.target.health) * chance) / 100 +
        static_cast<std::int64_t>(in.statusBonusValue);
    const std::int32_t benefit = static_cast<std::int32_t>(std::clamp<std::int64_t>(
        benefit64, std::numeric_limits<std::int32_t>::min(),
        std::numeric_limits<std::int32_t>::max()));

    double w = 20.0;
    double acc = std::isfinite(in.creatureProfileScore)
        ? std::clamp(in.creatureProfileScore, -1.0, 1.0)
        : 0.0;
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
    pe32AiCombineFactor(kPe32AiSlotScChance, static_cast<std::int32_t>(chance), 3.0, w, acc, table);
    const std::int64_t manaWhole = static_cast<std::int64_t>(in.cast.manaFp8 >> 8);
    if (in.maxMana > 0 && manaWhole * 2 < static_cast<std::int64_t>(in.maxMana)) {
        pe32AiCombineFactor(kPe32AiSlotScManaRemaining,
                            static_cast<std::int32_t>(manaWhole), w * 0.125, w, acc, table);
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
    const std::int64_t cappedDrop64 =
        std::min<std::int64_t>(std::max<std::int64_t>(0, in.expectedDamage),
                               std::max<std::int64_t>(0, static_cast<std::int64_t>(in.target.health) * 2));
    const std::int32_t cappedDrop = static_cast<std::int32_t>(std::min<std::int64_t>(
        cappedDrop64, std::numeric_limits<std::int32_t>::max()));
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


} // namespace mnm::game
