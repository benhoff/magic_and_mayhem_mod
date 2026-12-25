#include "pe32_ai_utility.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace mnm::game {
namespace {

std::string asciiUpperTrim(std::string_view sv) {
    std::size_t a = 0;
    while (a < sv.size() && (sv[a] == ' ' || sv[a] == '\t' || sv[a] == '\r' || sv[a] == '\n'))
        ++a;
    std::size_t b = sv.size();
    while (b > a && (sv[b - 1] == ' ' || sv[b - 1] == '\t' || sv[b - 1] == '\r' || sv[b - 1] == '\n'))
        --b;
    std::string out(sv.substr(a, b - a));
    for (char& c : out) {
        if (c >= 'a' && c <= 'z')
            c = static_cast<char>(c - 'a' + 'A');
    }
    return out;
}

// Exact 1..130 slot keys from Chaos.exe (0x00407F60..0x0040A090).
constexpr std::array<const char*, kPe32AiSlotCount> kPe32AiSlotKeys{{
    // 1..58: OG_*
    "OG_NCREATURES",
    "OG_AVERAGE_HEALTH",
    "OG_AVERAGE_MAXSPEED",
    "OG_GENERAL_HTH_STRENGTH",
    "OG_GENERAL_LRC_STRENGTH",
    "OG_SPECIFIC_HTH_STRENGTH",
    "OG_SPECIFIC_LRC_STRENGTH",
    "OG_AVERAGE_MAGIC_RESISTANCE",
    "OG_MANA",
    "OG_MAXMANA",
    "OG_MANA_INCOME",
    "OG_MANA_GAIN",
    "OG_AVERAGE_INTELLIGENCE",
    "OG_AVERAGE_HTH_DURATION",
    "OG_AVERAGE_LRC_DURATION",
    "OG_NUNDEAD",
    "OG_ANTI_UNDEAD_STRENGTH",
    "OG_NFLIERS",
    "OG_NSWIMMERS",
    "OG_NWIZARDS",
    "OG_NEXPLODERS",
    "OG_SPELL_POWER_AGAINST_MR",
    "OG_SPELL_POWER_AGAINST_IT",
    "OG_INVISIBILITY",
    "OG_DAMAGE_RATE",
    "OG_SPREAD",
    "OG_AVERAGE_BRAVERY",
    "OG_GENERAL_COMBAT",
    "OG_ANTI_UNDEAD",
    "OG_RANGED_COMBAT",
    "OG_DEFENCE",
    "OG_PERCENT_FLIERS",
    "OG_PERCENT_UNDEAD",
    "OG_AVERAGE_FIRE_VULNERABILITY",
    "OG_POTENTIAL_MANA",
    "OG_WIZARD_IN_GROUP",
    "OG_SP_FLYING_CREATURE",
    "OG_SP_UNDEAD_CREATURE",
    "OG_SP_OTHER_CREATURE",
    "OG_SP_OFFENSIVE_POWER_UP",
    "OG_SP_DEFENSIVE_POWER_UP",
    "OG_SP_MISSILE",
    "OG_SP_AREA",
    "OG_SP_ANTI_MR",
    "OG_SP_ANTI_INTELLIGENCE",
    "OG_SP_ANTI_UNDEAD",
    "OG_SP_ANTI_BRAVERY",
    "OG_SP_ANTI_FLYING",
    "OG_SP_PESTILENCE",
    "OG_SP_GUARDIAN",
    "OG_SP_TOTEM_OF_LIFE",
    "OG_SP_DISENCHANT",
    "OG_SP_RESTRICTOR",
    "OG_SP_EVADER",
    "OG_AVERAGE_DANGER",
    "OG_NILLUSIONS",
    "OG_PERCENT_ILLUSIONS",
    "OG_PERCENT_WIZARD_HEALTH",
    // 59..112: EG_*
    "EG_NCREATURES",
    "EG_AVERAGE_HEALTH",
    "EG_AVERAGE_MAXSPEED",
    "EG_GENERAL_HTH_STRENGTH",
    "EG_GENERAL_LRC_STRENGTH",
    "EG_SPECIFIC_HTH_STRENGTH",
    "EG_SPECIFIC_LRC_STRENGTH",
    "EG_AVERAGE_MAGIC_RESISTANCE",
    "EG_MANA",
    "EG_MAXMANA",
    "EG_MANA_INCOME",
    "EG_MANA_GAIN",
    "EG_AVERAGE_INTELLIGENCE",
    "EG_AVERAGE_HTH_DURATION",
    "EG_AVERAGE_LRC_DURATION",
    "EG_NUNDEAD",
    "EG_ANTI_UNDEAD_STRENGTH",
    "EG_NFLIERS",
    "EG_NSWIMMERS",
    "EG_NWIZARDS",
    "EG_NEXPLODERS",
    "EG_SPELL_POWER_AGAINST_MR",
    "EG_SPELL_POWER_AGAINST_IT",
    "EG_INVISIBILITY",
    "EG_DAMAGE_RATE",
    "EG_SPREAD",
    "EG_AVERAGE_BRAVERY",
    "EG_GENERAL_COMBAT",
    "EG_ANTI_UNDEAD",
    "EG_RANGED_COMBAT",
    "EG_DEFENCE",
    "EG_PERCENT_FLIERS",
    "EG_PERCENT_UNDEAD",
    "EG_AVERAGE_FIRE_VULNERABILITY",
    "EG_POTENTIAL_MANA",
    "EG_WIZARD_IN_GROUP",
    "EG_SP_FLYING_CREATURE",
    "EG_SP_UNDEAD_CREATURE",
    "EG_SP_OTHER_CREATURE",
    "EG_SP_OFFENSIVE_POWER_UP",
    "EG_SP_DEFENSIVE_POWER_UP",
    "EG_SP_MISSILE",
    "EG_SP_AREA",
    "EG_SP_ANTI_MR",
    "EG_SP_ANTI_INTELLIGENCE",
    "EG_SP_ANTI_UNDEAD",
    "EG_SP_ANTI_BRAVERY",
    "EG_SP_ANTI_FLYING",
    "EG_SP_PESTILENCE",
    "EG_SP_GUARDIAN",
    "EG_SP_TOTEM_OF_LIFE",
    "EG_SP_DISENCHANT",
    "EG_SP_RESTRICTOR",
    "EG_SP_EVADER",
    // 113..124: WA_*
    "WA_NCREATURES",
    "WA_NSCOUTS",
    "WA_NATTACKERS",
    "WA_NDEFENDERS",
    "WA_AVERAGE_MR",
    "WA_MANA",
    "WA_MAXMANA",
    "WA_MANA_GAIN",
    "WA_AVERAGE_DANGER",
    "WA_WIZARD_DANGER",
    "WA_WIZARD_HEALTH",
    "WA_WIZARD_MAXHEALTH",
    // 125..130: SC_*
    "SC_MANA_REMAINING",
    "SC_MANA_DELAY",
    "SC_SPELL_COST",
    "SC_RANGE_USED",
    "SC_DHEALTH",
    "SC_CHANCE",
}};

struct CanonicalSlotInit {
    std::size_t slot;
    float center;
    float spread;
};

constexpr std::array<CanonicalSlotInit, 58> kCanonicalSlotInits{{
    // OG_* (21 populated)
    {1u, 2.0f, 1.0f},
    {2u, 20.0f, 10.0f},
    {3u, 800.0f, 250.0f},
    {4u, 2000.0f, 1000.0f},
    {5u, 800.0f, 400.0f},
    {6u, 2000.0f, 1000.0f},
    {7u, 800.0f, 400.0f},
    {8u, 25.0f, 25.0f},
    {9u, 100.0f, 40.0f},
    {10u, 50.0f, 20.0f},
    {12u, 0.0f, 15.0f},
    {13u, 10.0f, 10.0f},
    {14u, 20.0f, 10.0f},
    {15u, 10.0f, 5.0f},
    {16u, 1.0f, 1.0f},
    {17u, 1400.0f, 700.0f},
    {18u, 1.0f, 1.0f},
    {20u, 0.0f, 1.0f},
    {27u, 25.0f, 25.0f},
    {55u, 250.0f, 250.0f},
    {57u, 25.0f, 25.0f},
    // EG_* (19 populated)
    {59u, 2.0f, 1.0f},
    {60u, 20.0f, 10.0f},
    {61u, 800.0f, 250.0f},
    {62u, 2000.0f, 1000.0f},
    {63u, 800.0f, 400.0f},
    {64u, 2000.0f, 1000.0f},
    {65u, 800.0f, 400.0f},
    {66u, 25.0f, 25.0f},
    {67u, 100.0f, 40.0f},
    {68u, 50.0f, 20.0f},
    {70u, 0.0f, 15.0f},
    {71u, 10.0f, 10.0f},
    {72u, 20.0f, 10.0f},
    {73u, 10.0f, 5.0f},
    {74u, 1.0f, 1.0f},
    {75u, 1400.0f, 700.0f},
    {76u, 1.0f, 1.0f},
    {78u, 0.0f, 1.0f},
    {85u, 25.0f, 25.0f},
    // WA_* (12 populated)
    {113u, 10.0f, 2.0f},
    {114u, 5.0f, 1.0f},
    {115u, 3.0f, 1.0f},
    {116u, 3.0f, 1.0f},
    {117u, 25.0f, 25.0f},
    {118u, 100.0f, 40.0f},
    {119u, 50.0f, 20.0f},
    {120u, 0.0f, 15.0f},
    {121u, 250.0f, 250.0f},
    {122u, 125.0f, 375.0f},
    {123u, 20.0f, 10.0f},
    {124u, 100.0f, 100.0f},
    // SC_* (6 populated)
    {125u, 50.0f, 20.0f},
    {126u, 10.0f, 10.0f},
    {127u, 10.0f, 15.0f},
    {128u, 5.0f, 2.0f},
    {129u, 20.0f, 30.0f},
    {130u, 75.0f, 25.0f},
}};

} // namespace

// ===========================================================================
// 3. PE32 Empirical AI Utility Fusion
// ===========================================================================
void Pe32AiSlotTable::setSlot(std::size_t slot, float c, float s) noexcept {
    if (slot == 0u || slot > kPe32AiSlotCount)
        return;
    center[slot] = c;
    spread[slot] = s;
    populated[slot] = true;
}

bool Pe32AiSlotTable::hasSlot(std::size_t slot) const noexcept {
    return slot >= 1u && slot <= kPe32AiSlotCount && populated[slot];
}

std::optional<std::size_t> pe32AiSlotForKey(std::string_view key) noexcept {
    std::string up = asciiUpperTrim(key);
    while (!up.empty() && up.back() == ':')
        up.pop_back();
    if (up == "OG_INVISIBILTY")
        up = "OG_INVISIBILITY";
    else if (up == "EG_INVISIBILTY")
        up = "EG_INVISIBILITY";
    for (std::size_t i = 0; i < kPe32AiSlotKeys.size(); ++i) {
        if (up == kPe32AiSlotKeys[i])
            return i + 1u;
    }
    return std::nullopt;
}

Pe32AiSlotTable pe32CanonicalAiSlotTable() noexcept {
    Pe32AiSlotTable table{};
    for (const auto& init : kCanonicalSlotInits)
        table.setSlot(init.slot, init.center, init.spread);
    return table;
}

double pe32AiNormalizeFactor(std::int32_t value,
                             float center,
                             float spread,
                             bool invert) noexcept {
    if (!std::isfinite(center) || !std::isfinite(spread))
        return 0.0;
    auto truncToI64 = [](float f) noexcept -> std::int64_t {
        constexpr double kMin = static_cast<double>(std::numeric_limits<std::int32_t>::min());
        constexpr double kMax = static_cast<double>(std::numeric_limits<std::int32_t>::max());
        const double d = std::trunc(static_cast<double>(f));
        if (d <= kMin)
            return std::numeric_limits<std::int32_t>::min();
        if (d >= kMax)
            return std::numeric_limits<std::int32_t>::max();
        return static_cast<std::int64_t>(d);
    };
    const std::int64_t c = truncToI64(center);
    const std::int64_t s = truncToI64(spread);
    const std::int64_t diff = static_cast<std::int64_t>(value) - c;
    const std::int64_t absDiff = diff < 0 ? -diff : diff;
    const std::int64_t denom = s + absDiff;
    if (denom == 0)
        return 0.0;
    const double x = static_cast<double>(diff) / static_cast<double>(denom);
    return invert ? -x : x;
}

double pe32AiNormalizeContinuous(double value,
                                 double center,
                                 double spread,
                                 bool invert) noexcept {
    const double diff = value - center;
    const double denom = spread + std::abs(diff);
    if (denom <= 0.0)
        return 0.0;
    const double x = diff / denom;
    return invert ? -x : x;
}

double pe32AiScaleOddsTanh(double val, double exponent) noexcept {
    const double clamped = std::clamp(val, -1.0, 1.0);
    if (exponent <= 0.0)
        return 0.0;
    if (clamped >= 1.0)
        return 1.0;
    if (clamped <= -1.0)
        return -1.0;
    const double pPos = std::pow(1.0 + clamped, exponent);
    const double pNeg = std::pow(1.0 - clamped, exponent);
    const double denom = pPos + pNeg;
    if (denom == 0.0)
        return 0.0;
    return (pPos - pNeg) / denom;
}

void pe32AiCombineNormalized(double norm,
                             double weight,
                             double& totalWeight,
                             double& accumulator) noexcept {
    if (weight <= 0.0)
        return;
    const double newTotal = totalWeight + weight;
    if (newTotal <= 0.0)
        return;
    const double aScaled =
        (totalWeight == 0.0) ? 0.0 : pe32AiScaleOddsTanh(accumulator, totalWeight / newTotal);
    const double xScaled = pe32AiScaleOddsTanh(norm, weight / newTotal);
    const double denom = 1.0 + aScaled * xScaled;
    accumulator = (denom <= 0.0) ? 0.0 : ((aScaled + xScaled) / denom);
    totalWeight = newTotal;
}

void pe32AiCombineFactor(std::int32_t signedSlot,
                         std::int32_t value,
                         double weight,
                         double& totalWeight,
                         double& accumulator,
                         const Pe32AiSlotTable& table) noexcept {
    if (signedSlot == 0)
        return;
    const bool invert = signedSlot < 0;
    const std::size_t slot = static_cast<std::size_t>(invert ? -signedSlot : signedSlot);
    if (slot == 0u || slot > kPe32AiSlotCount)
        return;
    const double norm = pe32AiNormalizeFactor(value, table.center[slot], table.spread[slot], invert);
    pe32AiCombineNormalized(norm, weight, totalWeight, accumulator);
}

double pe32AiBayesPriorTransform(double score, double priorP) noexcept {
    const double num = (priorP + 1.0) * score + (priorP - 1.0);
    const double den = (priorP - 1.0) * score + (priorP + 1.0);
    if (den == 0.0)
        return 0.0;
    return num / den;
}

double pe32AiScoreSpellCast(const Pe32AiSpellCastInput& input,
                            const Pe32AiSlotTable& table) noexcept {
    if (input.castRange > kPe32AiSpellCastMaxRange)
        return -1.0;
    double w = input.initialTotalWeight;
    double acc = input.initialScore;
    pe32AiCombineFactor(kPe32AiSlotScManaRemaining, input.manaFp8 >> 8, w * 0.1, w, acc, table);
    pe32AiCombineFactor(-kPe32AiSlotScManaDelay, input.castRange, w, w, acc, table);
    const std::int64_t totalCost64 =
        static_cast<std::int64_t>(input.spellManaCost) * static_cast<std::int64_t>(input.castCount);
    const std::int32_t totalCost = static_cast<std::int32_t>(std::clamp<std::int64_t>(
        totalCost64, std::numeric_limits<std::int32_t>::min(),
        std::numeric_limits<std::int32_t>::max()));
    pe32AiCombineFactor(-kPe32AiSlotScSpellCost, totalCost,
                        w * (1.0 / 6.0), w, acc, table);
    acc = pe32AiBayesPriorTransform(acc, input.spellPriorP);
    if (input.applyJitter) {
        const std::int32_t bucket = static_cast<std::int32_t>((input.rngRaw & 0x7fffffffu) % 100u) - 50;
        acc += static_cast<double>(bucket) * 0.001;
    }
    return std::clamp(acc, -1.0, 1.0);
}

double pe32AiApplyPersonalityBias(double score, std::int32_t preferencePct) noexcept {
    if (preferencePct == 100)
        return score;
    const double adjusted = (score + 1.0) * static_cast<double>(preferencePct) * 0.01 - 1.0;
    // Exact 0x0040EE61..0x0040EE88 bounds: > 1.0 -> 0.999f (0x3f7fbe77), < -1.0 -> -1.0f.
    // (Strict > matches Chaos.exe fmuls 0x5c53b4 where 200 * 0.01f - 1.0 = 0.99999994f < 1.0.)
    if (adjusted > 1.0)
        return 0.999;
    if (adjusted < -1.0)
        return -1.0;
    return adjusted;
}

// ===========================================================================
// 4. PE32 Creature/Species Profile Scorer (0x0040F1B0, 0x0044220F, 0x005244F0)
// ===========================================================================
std::int32_t pe32AiEffectiveSpeed(const Pe32AiCreatureMetrics& creature) noexcept {
    std::int64_t speed = creature.maxSpeed;
    if (creature.hasted)
        speed += speed;
    if (creature.slowed)
        speed /= 2;
    return static_cast<std::int32_t>(std::clamp<std::int64_t>(
        speed, std::numeric_limits<std::int32_t>::min(),
        std::numeric_limits<std::int32_t>::max()));
}

std::int32_t pe32AiSpecificHthVs(const Pe32AiCreatureMetrics& attacker,
                                 std::uint32_t targetSpecies,
                                 bool targetIsUndead,
                                 bool targetIronSkin,
                                 const Pe32AiStrengthModifiers& mods) noexcept {
    auto clampI32 = [](std::int64_t v) noexcept -> std::int32_t {
        return static_cast<std::int32_t>(std::clamp<std::int64_t>(
            v, std::numeric_limits<std::int32_t>::min(),
            std::numeric_limits<std::int32_t>::max()));
    };
    std::int64_t base = targetSpecies < attacker.hthRow.size()
                            ? attacker.hthRow[targetSpecies]
                            : 0;
    // Exact 0x00524CE0: living attacking undead divides HTH by 3 (truncated toward zero).
    if (targetIsUndead && !attacker.isUndead)
        base /= 3;
    // Exact 0x0040E2E6..0x0040E36C: Giant %, Bloodlust x2, Lord/King %, Excalibur bonus.
    std::int64_t val = base + (static_cast<std::int64_t>(attacker.giantPct) * base) / 100;
    if (attacker.bloodlust)
        val += val;
    val = clampI32(val);
    if (attacker.rank == 1)
        val += (static_cast<std::int64_t>(mods.lordBonusPct) * val) / 100;
    else if (attacker.rank == 2)
        val += (static_cast<std::int64_t>(mods.kingBonusPct) * val) / 100;
    if (attacker.hasExcalibur)
        val += mods.excaliburBonus;
    val = clampI32(val);
    // Exact 0x0040B5FA..0x0040B61E: target IronSkin scales by (100 - ironSkinPct) / 100.
    if (targetIronSkin) {
        const std::int64_t keep = std::max<std::int64_t>(0, 100 - static_cast<std::int64_t>(mods.ironSkinPct));
        val = (val * keep) / 100;
    }
    return clampI32(val);
}

std::int32_t pe32AiSpecificLrcVs(const Pe32AiCreatureMetrics& attacker,
                                 std::uint32_t targetSpecies,
                                 bool targetIsUndead,
                                 bool targetIronSkin,
                                 const Pe32AiStrengthModifiers& mods) noexcept {
    auto clampI32 = [](std::int64_t v) noexcept -> std::int32_t {
        return static_cast<std::int32_t>(std::clamp<std::int64_t>(
            v, std::numeric_limits<std::int32_t>::min(),
            std::numeric_limits<std::int32_t>::max()));
    };
    std::int64_t base = 0;
    // Exact 0x00524D80..0x00524DDF: Hell Hound (8) and Champ of Law (20) return 10.
    if (attacker.species == kPe32AiSpeciesHellHound ||
        attacker.species == kPe32AiSpeciesChampOfLaw) {
        base = kPe32AiSpecialLrcRating;
    } else {
        base = targetSpecies < attacker.lrcRow.size()
                   ? attacker.lrcRow[targetSpecies]
                   : 0;
        if (targetIsUndead && !attacker.isUndead)
            base /= 3;
    }
    // Exact 0x0040E477..0x0040E4D0: Lord/King %, Scythian Bow bonus.
    std::int64_t val = base;
    if (attacker.rank == 1)
        val += (static_cast<std::int64_t>(mods.lordBonusPct) * val) / 100;
    else if (attacker.rank == 2)
        val += (static_cast<std::int64_t>(mods.kingBonusPct) * val) / 100;
    if (attacker.hasScythianBow)
        val += mods.scythianBowBonus;
    val = clampI32(val);
    // Exact 0x0040B681..0x0040B6A5: target IronSkin scales by (100 - ironSkinPct) / 100.
    if (targetIronSkin) {
        const std::int64_t keep = std::max<std::int64_t>(0, 100 - static_cast<std::int64_t>(mods.ironSkinPct));
        val = (val * keep) / 100;
    }
    return clampI32(val);
}

std::int32_t pe32AiGeneralHthStrength(const Pe32AiCreatureMetrics& creature,
                                      std::uint32_t undeadSpeciesMask,
                                      bool applyStunHalf,
                                      const Pe32AiStrengthModifiers& mods) noexcept {
    std::int64_t sum = 0;
    for (std::uint32_t sp = 0u; sp < 28u; ++sp) {
        const bool targetUndead = ((undeadSpeciesMask >> sp) & 1u) != 0u;
        sum += pe32AiSpecificHthVs(creature, sp, targetUndead, false, mods);
    }
    // Exact 0x0052461B..0x0052463C: (sum / 28) * health.
    const std::int64_t avg = sum / 28;
    std::int64_t strength = avg * static_cast<std::int64_t>(creature.health);
    if (applyStunHalf && creature.stunnedOrBlocked)
        strength /= 2;
    return static_cast<std::int32_t>(std::clamp<std::int64_t>(
        strength, std::numeric_limits<std::int32_t>::min(),
        std::numeric_limits<std::int32_t>::max()));
}

std::int32_t pe32AiGeneralLrcStrength(const Pe32AiCreatureMetrics& creature,
                                      std::uint32_t undeadSpeciesMask,
                                      bool applyStunHalf,
                                      const Pe32AiStrengthModifiers& mods) noexcept {
    std::int64_t sum = 0;
    for (std::uint32_t sp = 0u; sp < 28u; ++sp) {
        const bool targetUndead = ((undeadSpeciesMask >> sp) & 1u) != 0u;
        sum += pe32AiSpecificLrcVs(creature, sp, targetUndead, false, mods);
    }
    // Exact 0x00524736..0x00524757: (sum / 28) * health.
    const std::int64_t avg = sum / 28;
    std::int64_t strength = avg * static_cast<std::int64_t>(creature.health);
    if (applyStunHalf && creature.stunnedOrBlocked)
        strength /= 2;
    return static_cast<std::int32_t>(std::clamp<std::int64_t>(
        strength, std::numeric_limits<std::int32_t>::min(),
        std::numeric_limits<std::int32_t>::max()));
}

namespace {

std::int32_t groupMeanGeneralHth(const std::vector<Pe32AiCreatureMetrics>& group,
                                 std::uint32_t undeadSpeciesMask,
                                 bool applyStunHalf,
                                 const Pe32AiStrengthModifiers& mods) noexcept {
    if (group.empty())
        return 0;
    std::int64_t sum = 0;
    for (const auto& c : group)
        sum += pe32AiGeneralHthStrength(c, undeadSpeciesMask, applyStunHalf, mods);
    return static_cast<std::int32_t>(sum / static_cast<std::int64_t>(group.size()));
}

std::int32_t groupMeanGeneralLrc(const std::vector<Pe32AiCreatureMetrics>& group,
                                 std::uint32_t undeadSpeciesMask,
                                 bool applyStunHalf,
                                 const Pe32AiStrengthModifiers& mods) noexcept {
    if (group.empty())
        return 0;
    std::int64_t sum = 0;
    for (const auto& c : group)
        sum += pe32AiGeneralLrcStrength(c, undeadSpeciesMask, applyStunHalf, mods);
    return static_cast<std::int32_t>(sum / static_cast<std::int64_t>(group.size()));
}

std::int32_t meanSpecificHthVsGroup(const Pe32AiCreatureMetrics& attacker,
                                    const std::vector<Pe32AiCreatureMetrics>& targets,
                                    bool applyAttackerStunHalf,
                                    const Pe32AiStrengthModifiers& mods) noexcept {
    if (targets.empty())
        return 0;
    std::int64_t sum = 0;
    for (const auto& t : targets)
        sum += pe32AiSpecificHthVs(attacker, t.species, t.isUndead, t.ironSkin, mods);
    if (applyAttackerStunHalf && attacker.stunnedOrBlocked)
        sum /= 2;
    return static_cast<std::int32_t>(sum / static_cast<std::int64_t>(targets.size()));
}

std::int32_t meanSpecificLrcVsGroup(const Pe32AiCreatureMetrics& attacker,
                                    const std::vector<Pe32AiCreatureMetrics>& targets,
                                    bool applyAttackerStunHalf,
                                    const Pe32AiStrengthModifiers& mods) noexcept {
    if (targets.empty())
        return 0;
    std::int64_t sum = 0;
    for (const auto& t : targets)
        sum += pe32AiSpecificLrcVs(attacker, t.species, t.isUndead, t.ironSkin, mods);
    if (applyAttackerStunHalf && attacker.stunnedOrBlocked)
        sum /= 2;
    return static_cast<std::int32_t>(sum / static_cast<std::int64_t>(targets.size()));
}

std::int32_t meanGroupSpecificHthVsCandidate(const std::vector<Pe32AiCreatureMetrics>& enemies,
                                             const Pe32AiCreatureMetrics& candidate,
                                             const Pe32AiStrengthModifiers& mods) noexcept {
    if (enemies.empty())
        return 0;
    std::int64_t sum = 0;
    for (const auto& e : enemies)
        sum += pe32AiSpecificHthVs(e, candidate.species, candidate.isUndead, candidate.ironSkin, mods);
    return static_cast<std::int32_t>(sum / static_cast<std::int64_t>(enemies.size()));
}

std::int32_t meanGroupSpecificLrcVsCandidate(const std::vector<Pe32AiCreatureMetrics>& enemies,
                                             const Pe32AiCreatureMetrics& candidate,
                                             const Pe32AiStrengthModifiers& mods) noexcept {
    if (enemies.empty())
        return 0;
    std::int64_t sum = 0;
    for (const auto& e : enemies)
        sum += pe32AiSpecificLrcVs(e, candidate.species, candidate.isUndead, candidate.ironSkin, mods);
    return static_cast<std::int32_t>(sum / static_cast<std::int64_t>(enemies.size()));
}

} // namespace

double pe32AiComputeSummonBaseScore(const std::vector<Pe32AiCreatureMetrics>& friendlyGroup,
                                    const std::vector<Pe32AiCreatureMetrics>& enemyGroup,
                                    std::uint32_t undeadSpeciesMask,
                                    const Pe32AiSlotTable& table,
                                    const Pe32AiStrengthModifiers& mods) noexcept {
    // Exact 0x0044220F..0x00442269:
    //   (-1, 4.0), (-4, 2.0), (-5, 2.0), (+59, 4.0), (+62, 2.0), (+63, 2.0)
    double w = 0.0;
    double acc = 0.0;
    pe32AiCombineFactor(-1, static_cast<std::int32_t>(friendlyGroup.size()), 4.0, w, acc, table);
    pe32AiCombineFactor(-4, groupMeanGeneralHth(friendlyGroup, undeadSpeciesMask, true, mods),
                        2.0, w, acc, table);
    pe32AiCombineFactor(-5, groupMeanGeneralLrc(friendlyGroup, undeadSpeciesMask, true, mods),
                        2.0, w, acc, table);
    pe32AiCombineFactor(59, static_cast<std::int32_t>(enemyGroup.size()), 4.0, w, acc, table);
    pe32AiCombineFactor(62, groupMeanGeneralHth(enemyGroup, undeadSpeciesMask, false, mods),
                        2.0, w, acc, table);
    pe32AiCombineFactor(63, groupMeanGeneralLrc(enemyGroup, undeadSpeciesMask, false, mods),
                        2.0, w, acc, table);
    return acc;
}

Pe32AiCreatureProfileBreakdown pe32AiScoreCreatureProfile(
    const Pe32AiCreatureProfileInput& input,
    const Pe32AiSlotTable& table) noexcept {
    Pe32AiCreatureProfileBreakdown out{};
    const auto& cand = input.candidate;
    const std::int32_t candSpeed = pe32AiEffectiveSpeed(cand);
    const std::int32_t candGenHth =
        pe32AiGeneralHthStrength(cand, input.undeadSpeciesMask, true, input.mods);
    const std::int32_t candGenLrc =
        pe32AiGeneralLrcStrength(cand, input.undeadSpeciesMask, true, input.mods);
    const std::int32_t candFlier = cand.canFly ? 1 : 0;
    const std::int32_t candUndead = cand.isUndead ? 1 : 0;

    std::int32_t enemyWizards = 0;
    for (const auto& e : input.enemyGroup) {
        if (e.isWizard)
            ++enemyWizards;
    }

    // -----------------------------------------------------------------------
    // Role 1 (0x0040F1BF..0x0040F283): Scout / Fast Utility (esp+0x20, w=0)
    // -----------------------------------------------------------------------
    {
        double w = 0.0;
        double acc = 0.0;
        pe32AiCombineFactor(-78, enemyWizards, 3.0, w, acc, table);
        pe32AiCombineFactor(-59, static_cast<std::int32_t>(input.enemyGroup.size()), 2.0, w, acc, table);
        pe32AiCombineFactor(-1, static_cast<std::int32_t>(input.friendlyGroup.size()), 3.0, w, acc, table);
        pe32AiCombineFactor(-55, input.casterDanger, 2.0, w, acc, table);
        pe32AiCombineFactor(3, candSpeed, 2.0, w, acc, table);
        pe32AiCombineFactor(18, candFlier, 1.0, w, acc, table);
        pe32AiCombineFactor(5, candGenLrc, 1.0, w, acc, table);
        pe32AiCombineFactor(4, candGenHth, 0.5, w, acc, table);
        pe32AiCombineFactor(2, cand.health, 0.5, w, acc, table);
        out.utilityScore = acc;
    }

    // Specific matchup averages against threatGroup (arg4).
    const std::int32_t specHthCand =
        meanSpecificHthVsGroup(cand, input.threatGroup, true, input.mods);
    const std::int32_t specLrcCand =
        meanSpecificLrcVsGroup(cand, input.threatGroup, true, input.mods);
    const std::int32_t specHthThreat =
        meanGroupSpecificHthVsCandidate(input.threatGroup, cand, input.mods);
    const std::int32_t specLrcThreat =
        meanGroupSpecificLrcVsCandidate(input.threatGroup, cand, input.mods);

    // -----------------------------------------------------------------------
    // Role 2 (0x0040F289..0x0040F32D): Fast Counter-Attacker (esp+0x1C, w=8)
    // -----------------------------------------------------------------------
    {
        double w = 8.0;
        double acc = input.baseScore;
        pe32AiCombineFactor(-55, input.casterDanger, 2.0, w, acc, table);
        pe32AiCombineFactor(6, specHthCand, 3.0, w, acc, table);
        pe32AiCombineFactor(7, specLrcCand, 3.0, w, acc, table);
        pe32AiCombineFactor(-64, specHthThreat, 3.0, w, acc, table);
        pe32AiCombineFactor(-65, specLrcThreat, 3.0, w, acc, table);
        pe32AiCombineFactor(3, candSpeed, 3.0, w, acc, table);
        out.meleeScore = acc;
    }

    // -----------------------------------------------------------------------
    // Role 3 (0x0040F330..0x0040F3F0): High-Danger Tank (esp+0x18, w=8)
    //   Exact 0x0040F330: species == 8 (Hell Hound) is excluded -> -1.0f.
    // -----------------------------------------------------------------------
    if (cand.species == kPe32AiSpeciesHellHound) {
        out.tankScore = -1.0;
    } else {
        double w = 8.0;
        double acc = input.baseScore;
        pe32AiCombineFactor(55, input.casterDanger, 2.0, w, acc, table);
        pe32AiCombineFactor(6, specHthCand, 3.0, w, acc, table);
        pe32AiCombineFactor(7, specLrcCand, 3.0, w, acc, table);
        pe32AiCombineFactor(-64, specHthThreat, 3.0, w, acc, table);
        pe32AiCombineFactor(-65, specLrcThreat, 3.0, w, acc, table);
        pe32AiCombineFactor(2, cand.health, 2.0, w, acc, table);
        out.tankScore = acc;
    }

    // -----------------------------------------------------------------------
    // Combine max(Role 1, Role 2, Role 3) + 13 Enemy-Spell Counter Checks
    // (0x0040F3F1..0x0040F78E, initial weight = 50.0f [0x42480000]).
    // -----------------------------------------------------------------------
    double w = 50.0;
    double acc = std::max(out.utilityScore, std::max(out.meleeScore, out.tankScore));
    for (const auto& enemySpells : input.hostileEnemySpells) {
        if (enemySpells.gooeyBlob)
            pe32AiCombineFactor(18, candFlier, 1.0, w, acc, table);
        if (enemySpells.tangleVine)
            pe32AiCombineFactor(18, candFlier, 1.0, w, acc, table);
        if (enemySpells.bury && cand.isUndead) {
            pe32AiCombineFactor(-16, candUndead, 2.0, w, acc, table);
            pe32AiCombineFactor(8, cand.magicResist, 1.0, w, acc, table);
        }
        if (enemySpells.earthbind)
            pe32AiCombineFactor(-18, candFlier, 1.0, w, acc, table);
        if (enemySpells.gorgonStare)
            pe32AiCombineFactor(8, cand.magicResist, 1.0, w, acc, table);
        if (enemySpells.subversion)
            pe32AiCombineFactor(8, cand.magicResist, 4.0, w, acc, table);
        if (enemySpells.judgement)
            pe32AiCombineFactor(8, cand.magicResist, 4.0, w, acc, table);
        if (enemySpells.lure)
            pe32AiCombineFactor(13, cand.intelligence, 1.0, w, acc, table);
        if (enemySpells.terror)
            pe32AiCombineFactor(27, cand.bravery, 1.0, w, acc, table);
        if (enemySpells.magicMist)
            pe32AiCombineFactor(13, cand.intelligence, 1.0, w, acc, table);
        if (enemySpells.totemOfFear)
            pe32AiCombineFactor(27, cand.bravery, 1.0, w, acc, table);
        if (enemySpells.lorelei)
            pe32AiCombineFactor(13, cand.intelligence, 1.0, w, acc, table);
        if (enemySpells.pestilence)
            pe32AiCombineFactor(16, candUndead, 1.0, w, acc, table);
    }
    out.finalScore = acc;
    return out;
}

} // namespace mnm::game
