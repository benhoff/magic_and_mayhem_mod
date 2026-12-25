#include "ai_decision_profile.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <utility>

namespace mnm::game {
namespace {

std::string asciiLower(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

double clamp01(double v) {
    if (!std::isfinite(v))
        return v > 0.0 ? 1.0 : 0.0;
    return std::clamp(v, 0.0, 1.0);
}

struct CanonicalCurveRow {
    const char* key;
    std::int32_t threshold;
    std::int32_t scale;
};

// Exact 58 populated (threshold, scale) rows from installed CFG/Encrypted/ai.cfg.
constexpr std::array<CanonicalCurveRow, 58> kCanonicalAiCurves{{
    // OG_* (21 populated rows)
    {"og_ncreatures",               2,    1},
    {"og_average_health",          20,   10},
    {"og_average_maxspeed",       800,  250},
    {"og_general_hth_strength",  2000, 1000},
    {"og_general_lrc_strength",   800,  400},
    {"og_specific_hth_strength", 2000, 1000},
    {"og_specific_lrc_strength",  800,  400},
    {"og_average_magic_resistance",25,   25},
    {"og_mana",                   100,   40},
    {"og_maxmana",                 50,   20},
    {"og_mana_gain",                0,   15},
    {"og_average_intelligence",    10,   10},
    {"og_average_hth_duration",    20,   10},
    {"og_average_lrc_duration",    10,    5},
    {"og_nundead",                  1,    1},
    {"og_anti_undead_strength",  1400,  700},
    {"og_nfliers",                  1,    1},
    {"og_nwizards",                 0,    1},
    {"og_average_bravery",         25,   25},
    {"og_average_danger",         250,  250},
    {"og_percent_illusions",       25,   25},

    // EG_* (19 populated rows)
    {"eg_ncreatures",               2,    1},
    {"eg_average_health",          20,   10},
    {"eg_average_maxspeed",       800,  250},
    {"eg_general_hth_strength",  2000, 1000},
    {"eg_general_lrc_strength",   800,  400},
    {"eg_specific_hth_strength", 2000, 1000},
    {"eg_specific_lrc_strength",  800,  400},
    {"eg_average_magic_resistance",25,   25},
    {"eg_mana",                   100,   40},
    {"eg_maxmana",                 50,   20},
    {"eg_mana_gain",                0,   15},
    {"eg_average_intelligence",    10,   10},
    {"eg_average_hth_duration",    20,   10},
    {"eg_average_lrc_duration",    10,    5},
    {"eg_nundead",                  1,    1},
    {"eg_anti_undead_strength",  1400,  700},
    {"eg_nfliers",                  1,    1},
    {"eg_nwizards",                 0,    1},
    {"eg_average_bravery",         25,   25},

    // WA_* (12 populated rows)
    {"wa_ncreatures",              10,    2},
    {"wa_nscouts",                  5,    1},
    {"wa_nattackers",               3,    1},
    {"wa_ndefenders",               3,    1},
    {"wa_average_mr",              25,   25},
    {"wa_mana",                   100,   40},
    {"wa_maxmana",                 50,   20},
    {"wa_mana_gain",                0,   15},
    {"wa_wizard_health",           20,   10},
    {"wa_wizard_maxhealth",       100,  100},
    {"wa_average_danger",         250,  250},
    {"wa_wizard_danger",          125,  375},

    // SC_* (6 populated rows)
    {"sc_mana_remaining",          50,   20},
    {"sc_mana_delay",              10,   10},
    {"sc_spell_cost",              10,   15},
    {"sc_range_used",               5,    2},
    {"sc_dhealth",                 20,   30},
    {"sc_chance",                  75,   25},
}};

double scoreGroupPower(const AiDecisionProfile& profile,
                       std::string_view prefix,
                       const AiGroupSnapshot& group,
                       const AiGroupSnapshot& opponent) {
    const auto key = [&](const char* suffix) {
        std::string k(prefix);
        k += suffix;
        return k;
    };

    // Exact PE32 0x0040EA00..0x0040EB6E weighted hyperbolic utility fusion
    // (relativistic velocity addition: tanh(sum(w_i * atanh(x_i)) / sum(w_i))).
    double totalWeight = 0.0;
    double acc = 0.0;
    auto fold = [&](const char* suffix, double rawVal, double weight) {
        pe32AiCombineNormalized(profile.normalize(key(suffix), rawVal), weight, totalWeight, acc);
    };

    fold("ncreatures", group.creatures, 0.22);
    fold("average_health", group.averageHealth, 0.16);
    fold("specific_hth_strength", group.specificHthStrength, 0.14);
    fold("general_hth_strength", group.generalHthStrength, 0.10);
    fold("specific_lrc_strength", group.specificLrcStrength, 0.09);
    fold("general_lrc_strength", group.generalLrcStrength, 0.06);
    fold("average_hth_duration", group.averageHthDuration, 0.05);
    fold("average_lrc_duration", group.averageLrcDuration, 0.03);
    fold("average_magic_resistance", group.averageMagicResistance, 0.05);
    fold("average_bravery", group.averageBravery, 0.04);
    fold("average_maxspeed", group.averageMaxSpeed, 0.03);
    fold("nfliers", group.flierCount, 0.03);

    if (group.wizardCount > 0.0) {
        pe32AiCombineNormalized(std::max(0.0, profile.normalize(key("nwizards"), group.wizardCount)),
                                0.06, totalWeight, acc);
        fold("mana", group.mana, 0.05);
    }

    // Anti-undead strength matters specifically when opposing group contains undead.
    if (opponent.undeadCount > 0.0)
        fold("anti_undead_strength", group.antiUndeadStrength, 0.10);

    return acc;
}

} // namespace

double AiFeatureCurve::normalize(double value) const {
    if (scale <= 0)
        return 0.0;
    return pe32AiNormalizeContinuous(
        value, static_cast<double>(threshold), static_cast<double>(scale), false);
}

double AiDecisionProfile::scorePe32SpellCast(const Pe32AiSpellCastInput& input) const noexcept {
    return pe32AiScoreSpellCast(input, pe32Slots);
}

double AiDecisionProfile::applyPe32PersonalityBias(double score,
                                                   std::int32_t preferencePct) const noexcept {
    return pe32AiApplyPersonalityBias(score, preferencePct);
}

const AiFeatureCurve* AiDecisionProfile::findCurve(std::string_view key) const {
    const auto it = curves.find(asciiLower(key));
    return it == curves.end() ? nullptr : &it->second;
}

double AiDecisionProfile::normalize(std::string_view key, double value, double fallback) const {
    const auto* curve = findCurve(key);
    if (!curve || curve->scale == 0)
        return std::clamp(fallback, -1.0, 1.0);
    return curve->normalize(value);
}

std::uint32_t AiDecisionProfile::effectiveCadenceTicks(std::uint32_t baseCadenceTicks) const {
    if (baseCadenceTicks == 0u)
        return 1u;
    const std::int32_t pct = std::max<std::int32_t>(25, difficulty.enemyAiCadencePct);
    const double scaled = static_cast<double>(baseCadenceTicks) * 100.0 / static_cast<double>(pct);
    const long long rounded = std::llround(scaled);
    return static_cast<std::uint32_t>(std::clamp<long long>(
        rounded, 1LL, static_cast<long long>(std::numeric_limits<std::uint32_t>::max())));
}

AiDecisionProfile buildAiDecisionProfile(
    const assets::AiDecisionCatalog& catalog,
    CampaignDifficulty difficulty,
    std::optional<assets::SkirmishTuningOverrides> trainingTuning) {
    AiDecisionProfile profile;
    profile.pe32Slots = Pe32AiSlotTable{};
    profile.difficulty = difficultyModifiers(difficulty);
    profile.trainingTuning = std::move(trainingTuning);
    for (const auto& [k, param] : catalog.parameters) {
        if (param.threshold.has_value() && param.scale.has_value() && *param.scale != 0) {
            profile.curves[asciiLower(k)] = AiFeatureCurve{*param.threshold, *param.scale};
            if (const auto slot = pe32AiSlotForKey(k)) {
                profile.pe32Slots.setSlot(*slot,
                                          static_cast<float>(*param.threshold),
                                          static_cast<float>(*param.scale));
            }
        }
    }
    return profile;
}

AiDecisionProfile canonicalInstalledAiDecisionProfile(
    CampaignDifficulty difficulty,
    std::optional<assets::SkirmishTuningOverrides> trainingTuning) {
    AiDecisionProfile profile;
    profile.pe32Slots = pe32CanonicalAiSlotTable();
    profile.difficulty = difficultyModifiers(difficulty);
    profile.trainingTuning = std::move(trainingTuning);
    for (const auto& row : kCanonicalAiCurves)
        profile.curves.emplace(row.key, AiFeatureCurve{row.threshold, row.scale});
    return profile;
}

const char* aiEngagementStanceName(AiEngagementStance stance) {
    switch (stance) {
    case AiEngagementStance::retreat: return "retreat";
    case AiEngagementStance::defensiveHold: return "defensiveHold";
    case AiEngagementStance::cautiousSkirmish: return "cautiousSkirmish";
    case AiEngagementStance::favorableEngage: return "favorableEngage";
    case AiEngagementStance::overwhelmingAttack: return "overwhelmingAttack";
    }
    return "unknown";
}

const char* aiStrategicDirectiveName(AiStrategicDirective directive) {
    switch (directive) {
    case AiStrategicDirective::attack: return "attack";
    case AiStrategicDirective::defendWizard: return "defendWizard";
    case AiStrategicDirective::retreatWizard: return "retreatWizard";
    case AiStrategicDirective::summon: return "summon";
    case AiStrategicDirective::scout: return "scout";
    case AiStrategicDirective::capturePowerPoint: return "capturePowerPoint";
    case AiStrategicDirective::collectManaItems: return "collectManaItems";
    }
    return "unknown";
}

AiEngagementEvaluation evaluateGroupEngagement(const AiDecisionProfile& profile,
                                               const AiGroupSnapshot& ownGroup,
                                               const AiGroupSnapshot& enemyGroup) {
    AiEngagementEvaluation out;
    out.ownStrength = scoreGroupPower(profile, "og_", ownGroup, enemyGroup);
    out.enemyStrength = scoreGroupPower(profile, "eg_", enemyGroup, ownGroup);

    // Discount fragile illusion-heavy own groups slightly using OG_PERCENT_ILLUSIONS.
    if (ownGroup.percentIllusions > 0.0) {
        const double illScore =
            std::max(0.0, profile.normalize("og_percent_illusions", ownGroup.percentIllusions));
        out.ownStrength -= 0.14 * illScore;
    }

    // Penalize high local danger on own group (OG_AVERAGE_DANGER).
    const double dangerNorm = profile.normalize("og_average_danger", ownGroup.averageDanger);
    out.dangerPenalty = 0.25 * std::max(0.0, dangerNorm);

    // CampaignDifficulty aggression offset (-10 Initiate .. +15 Wizard) => [-0.10, +0.15].
    out.difficultyBias = static_cast<double>(profile.difficulty.aiAggressionOffset) / 100.0;

    out.forceAdvantage = std::clamp(
        (out.ownStrength - out.enemyStrength) - out.dangerPenalty + out.difficultyBias,
        -2.0, 2.0);

    if (out.forceAdvantage >= 0.45)
        out.stance = AiEngagementStance::overwhelmingAttack;
    else if (out.forceAdvantage >= 0.15)
        out.stance = AiEngagementStance::favorableEngage;
    else if (out.forceAdvantage >= -0.15)
        out.stance = AiEngagementStance::cautiousSkirmish;
    else if (out.forceAdvantage >= -0.45)
        out.stance = AiEngagementStance::defensiveHold;
    else
        out.stance = AiEngagementStance::retreat;

    return out;
}

AiStrategicPriorityReport evaluateStrategicPriorities(const AiDecisionProfile& profile,
                                                      const AiWizardArmySnapshot& army) {
    const double nCreatures = profile.normalize("wa_ncreatures", army.creatures);
    const double nScouts = profile.normalize("wa_nscouts", army.scouts);
    const double nAttackers = profile.normalize("wa_nattackers", army.attackers);
    const double nDefenders = profile.normalize("wa_ndefenders", army.defenders);
    const double mana = profile.normalize("wa_mana", army.mana);
    const double manaGain = profile.normalize("wa_mana_gain", army.manaGain);
    const double wizHealth = profile.normalize("wa_wizard_health", army.wizardHealth);
    const double avgDanger = profile.normalize("wa_average_danger", army.averageDanger);
    const double wizDanger = profile.normalize("wa_wizard_danger", army.wizardDanger);

    const double healthRatio =
        army.wizardMaxHealth > 0.0 ? clamp01(army.wizardHealth / army.wizardMaxHealth) : 0.0;
    const double difficultyBias =
        static_cast<double>(profile.difficulty.aiAggressionOffset) / 100.0;

    // Training.cfg regional economic/hazard adjustments.
    double popMapBoost = 0.0;
    double manaItemMapBoost = 0.0;
    double wanderCaution = 0.0;
    if (profile.trainingTuning) {
        const auto& t = *profile.trainingTuning;
        if (t.maxRegionOfPower && *t.maxRegionOfPower > 0)
            popMapBoost = std::min(0.25, static_cast<double>(*t.maxRegionOfPower) * 0.03);
        if (t.maxManaSprites && *t.maxManaSprites > 0) {
            manaItemMapBoost = std::min(0.22, static_cast<double>(*t.maxManaSprites) * 0.018);
            if (t.manaSpriteRegenRate && *t.manaSpriteRegenRate > 0 && *t.manaSpriteRegenRate <= 1500)
                manaItemMapBoost += 0.08;
        }
        if (t.maxWanderingCreatures && *t.maxWanderingCreatures >= 60)
            wanderCaution = 0.08;
    }

    AiStrategicPriorityReport rep;

    // 1. Wizard survival: retreat when low health + high wizard danger; defend when under pressure.
    const double lowHpUrgency = clamp01(1.0 - healthRatio);
    const double wizDangerPos = clamp01(0.5 * (wizDanger + 1.0));
    rep.retreatWizardPriority = clamp01(
        0.55 * lowHpUrgency +
        0.40 * wizDangerPos +
        0.20 * std::max(0.0, -wizHealth) -
        0.15 * std::max(0.0, nDefenders) -
        0.10 * difficultyBias);

    rep.defendWizardPriority = clamp01(
        0.45 * wizDangerPos +
        0.25 * std::max(0.0, avgDanger) +
        0.25 * std::max(0.0, -nDefenders) +
        0.20 * lowHpUrgency +
        wanderCaution);

    // 2. Attack priority: high attackers/creatures + low wizard danger + difficulty aggression.
    rep.attackPriority = clamp01(
        0.40 +
        0.25 * nAttackers +
        0.20 * nCreatures -
        0.30 * wizDangerPos -
        0.20 * lowHpUrgency +
        0.50 * difficultyBias);

    // 3. Summon priority: spare mana + free summon slots + low army size.
    const double slotsFactor = army.summonSlotsFree > 0u ? 1.0 : 0.0;
    rep.summonPriority = slotsFactor * clamp01(
        0.35 +
        0.35 * clamp01(0.5 * (mana + 1.0)) +
        0.30 * std::max(0.0, -nCreatures) +
        0.15 * std::max(0.0, -nDefenders));

    // 4. Scout priority: low scout count + calm wizard state.
    rep.scoutPriority = clamp01(
        0.25 +
        0.35 * std::max(0.0, -nScouts) +
        0.10 * clamp01(0.5 * (-avgDanger + 1.0)) -
        0.15 * wizDangerPos -
        wanderCaution * 0.5);

    // 5. Place of Power capture: uncontrolled PoPs + low mana income + Training.cfg PoP richness.
    const double uncontrolledRatio =
        army.totalPowerPoints > 0u
            ? clamp01(static_cast<double>(army.totalPowerPoints -
                                          std::min(army.controlledPowerPoints, army.totalPowerPoints)) /
                      static_cast<double>(army.totalPowerPoints))
            : (popMapBoost > 0.0 ? 0.5 : 0.0);
    rep.capturePowerPointPriority =
        (army.totalPowerPoints > 0u || popMapBoost > 0.0)
            ? clamp01(0.20 +
                      0.40 * uncontrolledRatio +
                      0.20 * std::max(0.0, -manaGain) +
                      popMapBoost -
                      0.20 * wizDangerPos)
            : 0.0;

    // 6. Map item / mana shard pickup: visible items + mana need + Training.cfg sprite richness.
    const double itemsPresent = army.availableMapItems > 0u ? 1.0 : 0.0;
    rep.collectManaItemsPriority =
        itemsPresent * clamp01(0.30 +
                               0.35 * std::max(0.0, -mana) +
                               0.15 * std::max(0.0, -manaGain) +
                               manaItemMapBoost -
                               0.15 * wizDangerPos);

    // Deterministic top directive selection.
    const std::array<std::pair<AiStrategicDirective, double>, 7> ranked{{
        {AiStrategicDirective::retreatWizard, rep.retreatWizardPriority},
        {AiStrategicDirective::defendWizard, rep.defendWizardPriority},
        {AiStrategicDirective::summon, rep.summonPriority},
        {AiStrategicDirective::capturePowerPoint, rep.capturePowerPointPriority},
        {AiStrategicDirective::collectManaItems, rep.collectManaItemsPriority},
        {AiStrategicDirective::attack, rep.attackPriority},
        {AiStrategicDirective::scout, rep.scoutPriority},
    }};
    auto best = ranked.front();
    for (const auto& entry : ranked) {
        if (entry.second > best.second)
            best = entry;
    }
    rep.topDirective = best.first;
    return rep;
}

AiSpellCastScore evaluateSpellCast(const AiDecisionProfile& profile,
                                   const AiSpellCastCandidate& candidate,
                                   const AiWizardArmySnapshot& army) {
    AiSpellCastScore out;
    out.spellId = candidate.spellId;

    // Refuse unaffordable, zero-chance, or out-of-range (>200 per 0x0040EC86) casts cleanly.
    if (candidate.manaRemainingAfterCast < 0.0 ||
        candidate.successChancePct <= 0.0 ||
        candidate.rangeUsed > static_cast<double>(kPe32AiSpellCastMaxRange)) {
        out.admissible = false;
        out.totalScore = -1.0;
        return out;
    }
    out.admissible = true;

    const double manaRem = profile.normalize("sc_mana_remaining", candidate.manaRemainingAfterCast);
    const double manaDelay = profile.normalize("sc_mana_delay", candidate.manaDelayTicks);
    const double spellCost = profile.normalize("sc_spell_cost", candidate.spellCost);
    const double rangeUsed = profile.normalize("sc_range_used", candidate.rangeUsed);
    const double dHealth = profile.normalize("sc_dhealth", candidate.expectedDeltaHealth);
    const double chance = profile.normalize("sc_chance", candidate.successChancePct);

    // Exact PE32 weighted hyperbolic utility fusion (0x0040EA00..0x0040EB6E).
    {
        double w = 0.0;
        double acc = 0.0;
        pe32AiCombineNormalized(manaRem, 0.45, w, acc);
        pe32AiCombineNormalized(-spellCost, 0.30, w, acc);
        pe32AiCombineNormalized(-manaDelay, 0.25, w, acc);
        out.economyScore = acc;
    }
    {
        double w = 0.0;
        double acc = 0.0;
        pe32AiCombineNormalized(dHealth, 0.80, w, acc);
        pe32AiCombineNormalized(rangeUsed, 0.20, w, acc);
        out.impactScore = acc;
    }
    out.reliabilityScore = chance;

    // Contextual urgency from WA_WIZARD_HEALTH / WA_WIZARD_DANGER / WA_NCREATURES.
    const double wizHealth = profile.normalize("wa_wizard_health", army.wizardHealth);
    const double wizDanger = profile.normalize("wa_wizard_danger", army.wizardDanger);
    const double nCreatures = profile.normalize("wa_ncreatures", army.creatures);
    if (candidate.isDefensive) {
        out.urgencyBonus = 0.60 * std::max(0.0, -wizHealth) + 0.50 * std::max(0.0, wizDanger);
    } else if (candidate.isSummon) {
        out.urgencyBonus =
            army.summonSlotsFree > 0u ? (0.45 * std::max(0.0, -nCreatures)) : -0.80;
    } else {
        out.urgencyBonus =
            0.20 * static_cast<double>(profile.difficulty.aiAggressionOffset) / 100.0;
    }

    double baseW = 0.0;
    double baseAcc = 0.0;
    pe32AiCombineNormalized(out.economyScore, 0.30, baseW, baseAcc);
    pe32AiCombineNormalized(out.impactScore, 0.40, baseW, baseAcc);
    pe32AiCombineNormalized(out.reliabilityScore, 0.30, baseW, baseAcc);
    baseAcc = pe32AiBayesPriorTransform(baseAcc, candidate.spellPriorP);
    baseAcc = pe32AiApplyPersonalityBias(baseAcc, candidate.personalityPreferencePct);

    out.totalScore = baseAcc + out.urgencyBonus;
    return out;
}

std::optional<AiSpellCastScore> selectBestSpellCast(
    const AiDecisionProfile& profile,
    const std::vector<AiSpellCastCandidate>& candidates,
    const AiWizardArmySnapshot& army) {
    std::optional<AiSpellCastScore> best;
    for (const auto& cand : candidates) {
        const auto scored = evaluateSpellCast(profile, cand, army);
        if (!scored.admissible)
            continue;
        if (!best || scored.totalScore > best->totalScore ||
            (scored.totalScore == best->totalScore && scored.spellId < best->spellId)) {
            best = scored;
        }
    }
    return best;
}

std::vector<AiNormalizedFeature> extractNormalizedFeatureVector(
    const AiDecisionProfile& profile,
    const AiGroupSnapshot& ownGroup,
    const AiGroupSnapshot& enemyGroup,
    const AiWizardArmySnapshot& army,
    const AiSpellCastCandidate& spell) {
    std::vector<AiNormalizedFeature> out;
    out.reserve(kCanonicalAiCurves.size());

    auto push = [&](const char* key, double rawVal) {
        out.push_back({key, profile.normalize(key, rawVal)});
    };

    // OG_* (21)
    push("og_ncreatures", ownGroup.creatures);
    push("og_average_health", ownGroup.averageHealth);
    push("og_average_maxspeed", ownGroup.averageMaxSpeed);
    push("og_general_hth_strength", ownGroup.generalHthStrength);
    push("og_general_lrc_strength", ownGroup.generalLrcStrength);
    push("og_specific_hth_strength", ownGroup.specificHthStrength);
    push("og_specific_lrc_strength", ownGroup.specificLrcStrength);
    push("og_average_magic_resistance", ownGroup.averageMagicResistance);
    push("og_mana", ownGroup.mana);
    push("og_maxmana", ownGroup.maxMana);
    push("og_mana_gain", ownGroup.manaGain);
    push("og_average_intelligence", ownGroup.averageIntelligence);
    push("og_average_hth_duration", ownGroup.averageHthDuration);
    push("og_average_lrc_duration", ownGroup.averageLrcDuration);
    push("og_nundead", ownGroup.undeadCount);
    push("og_anti_undead_strength", ownGroup.antiUndeadStrength);
    push("og_nfliers", ownGroup.flierCount);
    push("og_nwizards", ownGroup.wizardCount);
    push("og_average_bravery", ownGroup.averageBravery);
    push("og_average_danger", ownGroup.averageDanger);
    push("og_percent_illusions", ownGroup.percentIllusions);

    // EG_* (19)
    push("eg_ncreatures", enemyGroup.creatures);
    push("eg_average_health", enemyGroup.averageHealth);
    push("eg_average_maxspeed", enemyGroup.averageMaxSpeed);
    push("eg_general_hth_strength", enemyGroup.generalHthStrength);
    push("eg_general_lrc_strength", enemyGroup.generalLrcStrength);
    push("eg_specific_hth_strength", enemyGroup.specificHthStrength);
    push("eg_specific_lrc_strength", enemyGroup.specificLrcStrength);
    push("eg_average_magic_resistance", enemyGroup.averageMagicResistance);
    push("eg_mana", enemyGroup.mana);
    push("eg_maxmana", enemyGroup.maxMana);
    push("eg_mana_gain", enemyGroup.manaGain);
    push("eg_average_intelligence", enemyGroup.averageIntelligence);
    push("eg_average_hth_duration", enemyGroup.averageHthDuration);
    push("eg_average_lrc_duration", enemyGroup.averageLrcDuration);
    push("eg_nundead", enemyGroup.undeadCount);
    push("eg_anti_undead_strength", enemyGroup.antiUndeadStrength);
    push("eg_nfliers", enemyGroup.flierCount);
    push("eg_nwizards", enemyGroup.wizardCount);
    push("eg_average_bravery", enemyGroup.averageBravery);

    // WA_* (12)
    push("wa_ncreatures", army.creatures);
    push("wa_nscouts", army.scouts);
    push("wa_nattackers", army.attackers);
    push("wa_ndefenders", army.defenders);
    push("wa_average_mr", army.averageMagicResistance);
    push("wa_mana", army.mana);
    push("wa_maxmana", army.maxMana);
    push("wa_mana_gain", army.manaGain);
    push("wa_wizard_health", army.wizardHealth);
    push("wa_wizard_maxhealth", army.wizardMaxHealth);
    push("wa_average_danger", army.averageDanger);
    push("wa_wizard_danger", army.wizardDanger);

    // SC_* (6)
    push("sc_mana_remaining", spell.manaRemainingAfterCast);
    push("sc_mana_delay", spell.manaDelayTicks);
    push("sc_spell_cost", spell.spellCost);
    push("sc_range_used", spell.rangeUsed);
    push("sc_dhealth", spell.expectedDeltaHealth);
    push("sc_chance", spell.successChancePct);

    std::sort(out.begin(), out.end(),
              [](const AiNormalizedFeature& a, const AiNormalizedFeature& b) {
                  return a.key < b.key;
              });
    return out;
}

} // namespace mnm::game
