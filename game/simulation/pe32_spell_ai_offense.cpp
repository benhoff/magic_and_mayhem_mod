#include "pe32_spell_ai_offense.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace mnm::game {
namespace {

inline std::int32_t clampI32(std::int64_t v) noexcept {
    constexpr std::int64_t kMin = std::numeric_limits<std::int32_t>::min();
    constexpr std::int64_t kMax = std::numeric_limits<std::int32_t>::max();
    if (v < kMin)
        return static_cast<std::int32_t>(kMin);
    if (v > kMax)
        return static_cast<std::int32_t>(kMax);
    return static_cast<std::int32_t>(v);
}

std::vector<Pe32AiCreatureMetrics> singleton(const Pe32AiCreatureMetrics& c) {
    return {c};
}

} // namespace

// ===========================================================================
// 3. Direct Projectiles & Lightning (71, 87, 72, 73)
// ===========================================================================
Pe32AiSpellEvalResult pe32AiScoreFireball(
    const Pe32AiBoltInput& in, const Pe32AiSlotTable& table) noexcept {
    const std::int32_t dmg = std::max<std::int32_t>(1, in.baseDamage);
    const std::int32_t hit = static_cast<std::int32_t>(
        std::min<std::int64_t>(dmg, std::max<std::int64_t>(0, static_cast<std::int64_t>(in.target.health) * 2)));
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
        const std::int64_t shotsNeeded = std::max<std::int64_t>(0, in.target.health) / dmg;
        if (in.cast.spellManaCost > 0 &&
            static_cast<std::int64_t>(in.cast.manaFp8 >> 8) >=
                shotsNeeded * static_cast<std::int64_t>(in.cast.spellManaCost)) {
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
    double w = static_cast<double>(in.affordableHits) + static_cast<double>(in.wizardHits);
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
    std::int64_t amount64 = std::max<std::int64_t>(1, in.baseDamage);
    if (in.targetProtected || in.target.ironSkin) {
        const std::int64_t keep = std::max<std::int64_t>(0, 100 - static_cast<std::int64_t>(in.protectionPct));
        amount64 = (amount64 * keep) / 100;
    }
    std::int32_t amount = clampI32(amount64);
    // Exact Chaos.exe 0x00445085 (owner_campaign_lightning.cpp:32-36):
    // petrified target (+0xa0 == 1) takes 0 if below shatter threshold or wizard,
    // else lethal exact health.
    if (in.targetPetrified) {
        amount = (amount < in.petrifiedThreshold || in.target.isWizard)
                     ? 0
                     : std::max<std::int32_t>(0, in.target.health);
    }
    const std::int32_t hit = static_cast<std::int32_t>(
        std::min<std::int64_t>(amount, std::max<std::int64_t>(0, static_cast<std::int64_t>(in.target.health) * 2)));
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
        const std::int64_t base = std::max<std::int64_t>(1, in.baseDamage);
        if (in.cast.spellManaCost > 0 &&
            (std::max<std::int64_t>(0, in.target.health) / base) *
                    static_cast<std::int64_t>(in.cast.spellManaCost) <=
                static_cast<std::int64_t>(in.cast.manaFp8 >> 8)) {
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
    const std::int32_t weightedDmg = clampI32((std::max<std::int64_t>(0, baseDamage) * 3) / 2);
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
    pe32AiCombineFactor(kPe32AiSlotScDHealth, clampI32(static_cast<std::int64_t>(in.netImpact) + 20),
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
    if (in.maxMana > 0 && static_cast<std::int64_t>(manaWhole) * 2 < static_cast<std::int64_t>(in.maxMana)) {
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
        std::int64_t sum = 0;
        for (const auto& e : in.affectedEnemies)
            sum += e.canFly ? static_cast<std::int64_t>(e.health) : 20;
        for (const auto& a : in.affectedAllies)
            sum -= a.canFly ? (static_cast<std::int64_t>(a.health) * 4) / 3 : 26;
        benefit = clampI32(sum * 2);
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
    if (in.maxMana > 0 && static_cast<std::int64_t>(manaWhole) * 2 < static_cast<std::int64_t>(in.maxMana)) {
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
    const std::int64_t rawBlast64 =
        std::min<std::int64_t>(150, static_cast<std::int64_t>(in.baseDamage) +
                                        static_cast<std::int64_t>(in.target.health) *
                                            static_cast<std::int64_t>(in.healthScale));
    const std::int32_t rawBlast = clampI32(rawBlast64);
    auto mitigated = [&](const Pe32AiCreatureMetrics& c) -> std::int64_t {
        std::int64_t d = rawBlast;
        if (c.ironSkin) {
            const std::int64_t keep = std::max<std::int64_t>(0, 100 - static_cast<std::int64_t>(in.ironSkinPct));
            d = (d * keep) / 100;
        }
        return std::min<std::int64_t>(d, std::max<std::int64_t>(0, c.health));
    };
    std::int64_t net = -static_cast<std::int64_t>(in.target.health);
    for (const auto& e : in.collateralEnemies) {
        const std::int64_t d = mitigated(e);
        const bool doubleVal = (d >= e.health && e.health > 0) || e.isWizard;
        net += doubleVal ? d * 2 : d;
    }
    for (const auto& a : in.collateralAllies) {
        const std::int64_t d = mitigated(a);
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
    pe32AiCombineFactor(kPe32AiSlotScDHealth, clampI32(net), 1.0, w, acc, table);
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
    for (std::int32_t i = 0; i < in.disenchantHostileCount && acc > -1.0; ++i) {
        acc = std::max(-1.0, acc - 0.33);
    }
    return pe32AiFinalizeSpellEval(true, false, acc, w, in.cast, table);
}


} // namespace mnm::game
