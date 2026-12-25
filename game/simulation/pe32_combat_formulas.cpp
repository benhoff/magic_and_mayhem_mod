#include "pe32_combat_formulas.hpp"
#include "pe32_ini_parse_internal.hpp"
#include <algorithm>
#include <limits>
#include <string>

namespace mnm::game {
using namespace pe32_rules_detail;

// ---------------------------------------------------------------------------
// 1. [COMBAT_MODIFIERS] & Melee / Ranged Combat Formulas
// ---------------------------------------------------------------------------

std::int32_t pe32ScaleCombatModifierFp256(std::int32_t percent) {
    const std::int32_t clamped = std::clamp<std::int32_t>(percent, 0, 500);
    return pe32DivTrunc(clamped * 5, 2);
}

Pe32CombatModifiers canonicalPe32CombatModifiers() {
    return Pe32CombatModifiers{};
}

Pe32CombatModifiers parsePe32CombatModifiersFromChaosCfg(std::string_view iniText) {
    Pe32CombatModifiers mods = canonicalPe32CombatModifiers();
    const IniSections sections = parseIniText(iniText);
    const auto secIt = sections.find("COMBAT_MODIFIERS");
    if (secIt == sections.end())
        return mods;
    const auto& sec = secIt->second;

    if (const auto it = sec.find("RELATIVEFACING"); it != sec.end()) {
        std::size_t idx = 0;
        std::size_t pos = 0;
        const std::string& raw = it->second;
        while (pos <= raw.size() && idx < 8u) {
            const std::size_t comma = raw.find(',', pos);
            const std::size_t end = (comma == std::string::npos) ? raw.size() : comma;
            const std::string tok = trimAscii(std::string_view(raw).substr(pos, end - pos));
            if (const auto parsed = tryParseInt32(tok))
                mods.relativeFacingFp[idx] = pe32ScaleCombatModifierFp256(*parsed);
            ++idx;
            if (comma == std::string::npos)
                break;
            pos = comma + 1;
        }
    }
    if (const auto it = sec.find("RELATIVEHEIGHT"); it != sec.end()) {
        if (const auto parsed = tryParseInt32(it->second))
            mods.relativeHeightFp = pe32ScaleCombatModifierFp256(*parsed);
    }
    if (const auto it = sec.find("IMPETUS"); it != sec.end()) {
        if (const auto parsed = tryParseInt32(it->second))
            mods.impetusFp = pe32ScaleCombatModifierFp256(*parsed);
    }
    return mods;
}

std::int32_t pe32ChargeImpetusFp256(std::int32_t chargeSpeed,
                                    std::int32_t impetusFp256) {
    auto clampI32 = [](std::int64_t v) noexcept -> std::int32_t {
        return static_cast<std::int32_t>(std::clamp<std::int64_t>(
            v, std::numeric_limits<std::int32_t>::min(),
            std::numeric_limits<std::int32_t>::max()));
    };
    const std::int64_t imp = static_cast<std::int64_t>(impetusFp256);
    if (chargeSpeed > 1000)
        return clampI32(4 * imp);
    if (chargeSpeed > 750)
        return clampI32(3 * imp + (static_cast<std::int64_t>(chargeSpeed - 750) * imp) / 250);
    if (chargeSpeed > 500)
        return clampI32(2 * imp + (static_cast<std::int64_t>(chargeSpeed - 500) * imp) / 250);
    if (chargeSpeed > 200)
        return clampI32(imp + (static_cast<std::int64_t>(chargeSpeed - 200) * imp) / 300);
    return 0;
}

std::int32_t pe32ComputeMeleeDamage(const Pe32MeleeDamageInput& input,
                                    std::int32_t roll0To256,
                                    const Pe32CombatModifiers& modifiers,
                                    const Pe32ManaSystemRules& rankRules) {
    auto clampI32 = [](std::int64_t v) noexcept -> std::int32_t {
        return static_cast<std::int32_t>(std::clamp<std::int64_t>(
            v, std::numeric_limits<std::int32_t>::min(),
            std::numeric_limits<std::int32_t>::max()));
    };
    std::int64_t dmg = (input.defenderUndead && !input.attackerUndead)
                           ? pe32DivTrunc(input.baseHth, 3)
                           : input.baseHth;
    if (input.meleeBonusPct != 0)
        dmg += (dmg * static_cast<std::int64_t>(input.meleeBonusPct)) / 100;
    if (input.berserk)
        dmg = clampI32(dmg * 2);

    std::int64_t mod = 0;
    if (input.heightCmp > 0)
        mod += modifiers.relativeHeightFp;
    else if (input.heightCmp < 0)
        mod -= modifiers.relativeHeightFp;
    mod += modifiers.relativeFacingFp[input.facingSector & 7u];
    if (input.charging)
        mod += pe32ChargeImpetusFp256(input.chargeSpeed, modifiers.impetusFp);
    if (input.targetVulnerable)
        mod += 50; // 0x32 at 0x0050c5ce

    if (mod != 0) {
        dmg = clampI32(dmg);
        const std::int64_t clampedMod = clampI32(mod);
        dmg = clampI32(dmg + (dmg * clampedMod) / 256);
    }
    if (dmg < 0)
        dmg = 0;

    std::int64_t hit64 = (clampI32(dmg) * static_cast<std::int64_t>(roll0To256)) / 128;
    if (hit64 <= 0)
        return 0;
    std::int32_t hit = clampI32(hit64);
    if (input.attackerRank == 1u || input.attackerRank == 2u)
        hit = pe32ApplyCreatureRankBooster(hit, input.attackerRank, rankRules);
    if (input.attackerGiant)
        hit = clampI32(static_cast<std::int64_t>(hit) * 4);
    return hit;
}

std::int32_t pe32ComputeMeleeDamageFromPrng(const Pe32MeleeDamageInput& input,
                                            std::uint32_t rawPrngWord,
                                            const Pe32CombatModifiers& modifiers,
                                            const Pe32ManaSystemRules& rankRules) {
    const std::int32_t roll = static_cast<std::int32_t>((rawPrngWord & 0x7fffffffu) % 257u);
    return pe32ComputeMeleeDamage(input, roll, modifiers, rankRules);
}

Pe32MeleeStunResult pe32EvaluateMeleeStun(std::int32_t stunChance,
                                          std::uint32_t stunRollPrngWord,
                                          std::uint32_t durationPrngWord) {
    const std::int32_t roll = static_cast<std::int32_t>((stunRollPrngWord & 0x7fffffffu) % 100u);
    Pe32MeleeStunResult res;
    res.margin = static_cast<std::int32_t>(std::clamp<std::int64_t>(
        static_cast<std::int64_t>(roll) - static_cast<std::int64_t>(stunChance),
        std::numeric_limits<std::int32_t>::min(),
        std::numeric_limits<std::int32_t>::max()));
    if (roll <= stunChance) {
        res.triggered = true;
        res.durationFrames = 20u + ((durationPrngWord & 0x7fffffffu) % 20u);
    }
    return res;
}

std::int32_t pe32ComputeRangedDamage(const Pe32RangedDamageInput& input,
                                     std::uint32_t roll0To256,
                                     const Pe32ManaSystemRules& rankRules) {
    // Exact Chaos.exe 0x00515cff..0x00515d36: Creature+0xf8 (IsUndead).
    // Living attacker vs Undead target divides LRC_Matrix[self][target] by 3.
    const std::int32_t base = (input.defenderUndead && !input.attackerUndead)
                                  ? pe32DivTrunc(input.baseLrc, 3)
                                  : input.baseLrc;
    if (base <= 0)
        return 0;
    const std::uint64_t scaled =
        (static_cast<std::uint64_t>(static_cast<std::uint32_t>(base)) * roll0To256) >> 7u;
    if (scaled == 0u)
        return 0;
    std::int32_t hit = static_cast<std::int32_t>(std::min<std::uint64_t>(
        scaled, static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max())));
    if (input.attackerRank == 1u || input.attackerRank == 2u)
        hit = pe32ApplyCreatureRankBooster(hit, input.attackerRank, rankRules);
    return hit;
}

std::int32_t pe32ComputeRangedDamageFromPrng(const Pe32RangedDamageInput& input,
                                             std::uint32_t rawPrngWord,
                                             const Pe32ManaSystemRules& rankRules) {
    const std::uint32_t roll = (rawPrngWord & 0x7fffffffu) % 257u;
    return pe32ComputeRangedDamage(input, roll, rankRules);
}

bool pe32EvaluateRangedIllusionDisbelief(std::uint32_t rawPrngWord,
                                         std::int32_t fineDist3D,
                                         std::int32_t observerIntelligence,
                                         std::int32_t illusionSpellStrength) {
    const std::int64_t it = std::max<std::int64_t>(0, observerIntelligence);
    const std::int64_t denom = it + std::max<std::int64_t>(0, illusionSpellStrength);
    if (denom <= 0)
        return false;
    const std::int64_t threshold = (100 * it) / denom;
    const std::int64_t roll = static_cast<std::int64_t>((rawPrngWord & 0x7fffffffu) % 100u);
    const std::int64_t distPenalty = std::max<std::int64_t>(0, fineDist3D) / 4;
    return (roll + distPenalty) < threshold;
}

// ---------------------------------------------------------------------------
// 2. ApplyDamage Mitigation & Hyperbolic Spell Resistance
// ---------------------------------------------------------------------------

Pe32DamageMitigationResult pe32ApplyDamageMitigation(std::int32_t damage,
                                                     bool ironSkinActive,
                                                     std::int32_t ironSkinStrength,
                                                     bool defenderGiant,
                                                     bool invulnerable) {
    Pe32DamageMitigationResult res;
    if (damage <= 0 || invulnerable)
        return res;

    if (ironSkinActive) {
        const std::uint64_t clampedStrength =
            static_cast<std::uint64_t>(std::clamp<std::int32_t>(ironSkinStrength, 0, 100));
        const std::uint64_t remaining =
            (static_cast<std::uint64_t>(static_cast<std::uint32_t>(damage)) * (100u - clampedStrength)) / 100u;
        res.ironSkinAbsorbed = damage - static_cast<std::int32_t>(remaining);
        damage = static_cast<std::int32_t>(remaining);
        if (damage <= 0) {
            res.finalDamage = 0;
            return res;
        }
    }

    if (defenderGiant)
        damage = pe32DivTrunc(damage, 4);

    res.finalDamage = std::max<std::int32_t>(0, damage);
    return res;
}

std::uint32_t pe32SpellResistChancePct(std::uint32_t spellStrength,
                                       std::uint32_t targetResistance) {
    const std::uint64_t denom =
        static_cast<std::uint64_t>(spellStrength) + static_cast<std::uint64_t>(targetResistance);
    if (denom == 0u)
        return 0u;
    return static_cast<std::uint32_t>((static_cast<std::uint64_t>(spellStrength) * 100u) / denom);
}

bool pe32SpellLands(std::uint32_t roll0To99,
                    std::uint32_t spellStrength,
                    std::uint32_t targetResistance,
                    bool doMRCheck,
                    bool doITCheck,
                    bool doBRCheck) {
    if (!doMRCheck && !doITCheck && !doBRCheck)
        return true;
    return roll0To99 < pe32SpellResistChancePct(spellStrength, targetResistance);
}

bool pe32SpellLandsFromPrng(std::uint32_t rawPrngWord,
                            std::uint32_t spellStrength,
                            std::uint32_t targetResistance,
                            bool doMRCheck,
                            bool doITCheck,
                            bool doBRCheck) {
    if (!doMRCheck && !doITCheck && !doBRCheck)
        return true;
    const std::uint32_t roll = (rawPrngWord & 0x7fffffffu) % 100u;
    return pe32SpellLands(roll, spellStrength, targetResistance, doMRCheck, doITCheck, doBRCheck);
}

// ---------------------------------------------------------------------------
// 3. Creature XP & Lord / King Promotion
// ---------------------------------------------------------------------------

std::array<Pe32SpeciesRankThresholds, 28>
parsePe32SpeciesRankThresholdsFromCreatureCfg(std::string_view iniText) {
    std::array<Pe32SpeciesRankThresholds, 28> out{};
    const IniSections sections = parseIniText(iniText);
    for (std::size_t id = 0; id < out.size(); ++id) {
        const auto secIt = sections.find("CREATURE_" + std::to_string(id));
        if (secIt == sections.end())
            continue;
        const auto& sec = secIt->second;
        if (const auto it = sec.find("LORDEXPERIENCELEVEL"); it != sec.end())
            out[id].lordXp = std::max<std::int32_t>(0, parseAtoiTrunc(it->second));
        if (const auto it = sec.find("KINGEXPERIENCELEVEL"); it != sec.end())
            out[id].kingXp = std::max<std::int32_t>(0, parseAtoiTrunc(it->second));
    }
    return out;
}

bool pe32IsRankEligibleSpecies(std::uint32_t speciesId) {
    return speciesId != 0u && speciesId != 24u && speciesId != 25u && speciesId != 26u;
}

std::uint32_t pe32PromoteCreatureRank(std::uint32_t currentRank,
                                      std::int32_t newXp,
                                      std::int32_t lordXpThreshold,
                                      std::int32_t kingXpThreshold,
                                      bool speciesKingAlreadyExists,
                                      std::uint32_t speciesId,
                                      bool alive) {
    if (!alive || !pe32IsRankEligibleSpecies(speciesId))
        return currentRank;
    if (currentRank == 0u && newXp > lordXpThreshold)
        return 1u;
    if (currentRank == 1u && newXp > kingXpThreshold && !speciesKingAlreadyExists)
        return 2u;
    return currentRank;
}

// ---------------------------------------------------------------------------
// 5. Core Spell Family Formulas
// ---------------------------------------------------------------------------

std::uint32_t pe32UnsummonManaRefundFp8(std::uint32_t speciesSummonCost,
                                        std::uint32_t currentHp,
                                        std::uint32_t maxHp,
                                        bool isIllusion,
                                        std::uint32_t illusionManaCost) {
    if (maxHp == 0u || currentHp == 0u)
        return 0u;
    const std::uint64_t cost = isIllusion ? illusionManaCost : speciesSummonCost;
    return static_cast<std::uint32_t>(
        ((cost * static_cast<std::uint64_t>(currentHp)) << 8u) / maxHp);
}

bool pe32StormLightningStrikes(std::uint32_t roll0To99,
                               std::uint32_t stormSpellStrength) {
    return roll0To99 < stormSpellStrength;
}

bool pe32StormLightningStrikesFromPrng(std::uint32_t rawPrngWord,
                                       std::uint32_t stormSpellStrength) {
    const std::uint32_t roll = (rawPrngWord & 0x7fffffffu) % 100u;
    return pe32StormLightningStrikes(roll, stormSpellStrength);
}

std::uint32_t pe32CureHealHp(std::uint32_t currentHp,
                             std::uint32_t maxHp,
                             std::uint32_t cureSpellStrength) {
    if (currentHp == 0u)
        return 0u;
    const std::uint64_t sum =
        static_cast<std::uint64_t>(currentHp) + static_cast<std::uint64_t>(cureSpellStrength);
    return static_cast<std::uint32_t>(std::min<std::uint64_t>(sum, maxHp));
}

bool pe32CanApplyInvisibility(bool targetIsIllusion) {
    return !targetIsIllusion;
}

bool pe32DisenchantStripsTarget(std::uint32_t rawPrngWord,
                                std::uint32_t targetMagicResist,
                                std::uint32_t disenchantStrength) {
    return pe32SpellLandsFromPrng(rawPrngWord, disenchantStrength, targetMagicResist,
                                  /*doMRCheck=*/true, /*doITCheck=*/false, /*doBRCheck=*/false);
}

} // namespace mnm::game
