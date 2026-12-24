#include "pe32_gameplay_rules.hpp"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <limits>
#include <map>
#include <optional>
#include <string>

namespace mnm::game {
namespace {

std::string trimAscii(std::string_view sv) {
    std::size_t b = 0;
    while (b < sv.size() && std::isspace(static_cast<unsigned char>(sv[b])))
        ++b;
    std::size_t e = sv.size();
    while (e > b && std::isspace(static_cast<unsigned char>(sv[e - 1])))
        --e;
    return std::string(sv.substr(b, e - b));
}

std::string toUpperAscii(std::string s) {
    for (char& ch : s)
        ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    return s;
}

using IniSections = std::map<std::string, std::map<std::string, std::string>>;

IniSections parseIniText(std::string_view text) {
    IniSections sections;
    std::string current;
    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t nl = text.find('\n', pos);
        const std::size_t end = (nl == std::string_view::npos) ? text.size() : nl;
        std::string_view line = text.substr(pos, end - pos);
        pos = (nl == std::string_view::npos) ? text.size() : nl + 1;

        if (const std::size_t semi = line.find(';'); semi != std::string_view::npos)
            line = line.substr(0, semi);
        const std::string trimmed = trimAscii(line);
        if (trimmed.empty())
            continue;
        if (trimmed.front() == '[' && trimmed.back() == ']') {
            current = toUpperAscii(trimAscii(std::string_view(trimmed).substr(1, trimmed.size() - 2)));
            continue;
        }
        if (const std::size_t eq = trimmed.find('='); eq != std::string::npos) {
            const std::string key = toUpperAscii(trimAscii(std::string_view(trimmed).substr(0, eq)));
            const std::string val = trimAscii(std::string_view(trimmed).substr(eq + 1));
            if (!key.empty())
                sections[current][key] = val;
        }
    }
    return sections;
}

std::optional<std::int32_t> tryParseInt32(const std::string& s) {
    if (s.empty())
        return std::nullopt;
    try {
        std::size_t consumed = 0;
        const long long v = std::stoll(s, &consumed, 10);
        if (consumed == 0 || v < std::numeric_limits<std::int32_t>::min() ||
            v > std::numeric_limits<std::int32_t>::max()) {
            return std::nullopt;
        }
        return static_cast<std::int32_t>(v);
    } catch (...) {
        return std::nullopt;
    }
}

// Exact C atoi truncation matching PE32 creature.cfg parsing (e.g. "176.5" -> 176).
std::int32_t parseAtoiTrunc(const std::string& s) {
    if (s.empty())
        return 0;
    char* endPtr = nullptr;
    const long v = std::strtol(s.c_str(), &endPtr, 10);
    if (endPtr == s.c_str())
        return 0;
    if (v < std::numeric_limits<std::int32_t>::min())
        return std::numeric_limits<std::int32_t>::min();
    if (v > std::numeric_limits<std::int32_t>::max())
        return std::numeric_limits<std::int32_t>::max();
    return static_cast<std::int32_t>(v);
}

} // namespace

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
    if (chargeSpeed > 1000)
        return 4 * impetusFp256;
    if (chargeSpeed > 750)
        return 3 * impetusFp256 + pe32DivTrunc((chargeSpeed - 750) * impetusFp256, 250);
    if (chargeSpeed > 500)
        return 2 * impetusFp256 + pe32DivTrunc((chargeSpeed - 500) * impetusFp256, 250);
    if (chargeSpeed > 200)
        return impetusFp256 + pe32DivTrunc((chargeSpeed - 200) * impetusFp256, 300);
    return 0;
}

std::int32_t pe32ComputeMeleeDamage(const Pe32MeleeDamageInput& input,
                                    std::int32_t roll0To256,
                                    const Pe32CombatModifiers& modifiers,
                                    const Pe32ManaSystemRules& rankRules) {
    std::int32_t dmg = (input.defenderUndead && !input.attackerUndead)
                           ? pe32DivTrunc(input.baseHth, 3)
                           : input.baseHth;
    if (input.meleeBonusPct != 0)
        dmg += pe32DivTrunc(dmg * input.meleeBonusPct, 100);
    if (input.berserk)
        dmg *= 2;

    std::int32_t mod = 0;
    if (input.heightCmp > 0)
        mod += modifiers.relativeHeightFp;
    else if (input.heightCmp < 0)
        mod -= modifiers.relativeHeightFp;
    mod += modifiers.relativeFacingFp[input.facingSector & 7u];
    if (input.charging)
        mod += pe32ChargeImpetusFp256(input.chargeSpeed, modifiers.impetusFp);
    if (input.targetVulnerable)
        mod += 50; // 0x32 at 0x0050c5ce

    if (mod != 0)
        dmg += pe32DivTrunc(dmg * mod, 256);
    if (dmg < 0)
        dmg = 0;

    std::int32_t hit = pe32DivTrunc(dmg * roll0To256, 128);
    if (hit <= 0)
        return 0;
    if (input.attackerRank == 1u || input.attackerRank == 2u)
        hit = pe32ApplyCreatureRankBooster(hit, input.attackerRank, rankRules);
    if (input.attackerGiant)
        hit *= 4;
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
    res.margin = roll - stunChance;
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
    std::int32_t hit = static_cast<std::int32_t>(
        (static_cast<std::uint64_t>(static_cast<std::uint32_t>(base)) * roll0To256) >> 7u);
    if (hit <= 0)
        return 0;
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
    const std::int32_t it = std::max<std::int32_t>(0, observerIntelligence);
    const std::int32_t denom = it + std::max<std::int32_t>(0, illusionSpellStrength);
    if (denom <= 0)
        return false;
    const std::int32_t threshold = (100 * it) / denom;
    const std::int32_t roll = static_cast<std::int32_t>((rawPrngWord & 0x7fffffffu) % 100u);
    const std::int32_t distPenalty = std::max<std::int32_t>(0, fineDist3D) / 4;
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
        const std::uint32_t clampedStrength =
            static_cast<std::uint32_t>(std::clamp<std::int32_t>(ironSkinStrength, 0, 100));
        const std::uint32_t remaining =
            (static_cast<std::uint32_t>(damage) * (100u - clampedStrength)) / 100u;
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
// 4. Mana Economy, World Balance & AI Behavioral Matrices
// ---------------------------------------------------------------------------

std::uint32_t pe32AddManaFp8(std::int32_t currentFp8,
                             std::int32_t deltaFp8,
                             std::uint32_t maxManaWhole) {
    const std::int64_t next = static_cast<std::int64_t>(currentFp8) + static_cast<std::int64_t>(deltaFp8);
    if (next <= 0)
        return 0u;
    const std::uint64_t cap = static_cast<std::uint64_t>(maxManaWhole) << 8u;
    return static_cast<std::uint32_t>(
        static_cast<std::uint64_t>(next) >= cap ? cap : static_cast<std::uint64_t>(next));
}

std::int32_t pe32SmoothManaRegenStepFp8(const Pe32ManaSystemRules& rules) {
    const std::int32_t delay = std::max<std::int32_t>(1, rules.manaRecoveryDelay);
    const std::int32_t recovery = std::max<std::int32_t>(0, rules.manaRecovery);
    return pe32DivTrunc(recovery << 8, delay);
}

std::uint32_t pe32PowerPointPulseFp8(const Pe32ManaSystemRules& rules) {
    const std::int32_t recovery = std::max<std::int32_t>(0, rules.manaRecovery);
    return static_cast<std::uint32_t>(recovery) << 8u;
}

std::uint32_t pe32EffectiveManaWithSpritesFp8(
    std::uint32_t baseManaFp8,
    const std::vector<Pe32ManaInventorySlot>& inventorySlots) {
    std::uint64_t total = baseManaFp8;
    const std::size_t limit = std::min<std::size_t>(inventorySlots.size(), 42u);
    for (std::size_t i = 0; i < limit; ++i) {
        const auto& slot = inventorySlots[i];
        if (slot.active && slot.objectId == kPe32ManaSpriteObjectId)
            total += static_cast<std::uint64_t>(slot.amount) << 8u;
    }
    return static_cast<std::uint32_t>(
        std::min<std::uint64_t>(total, std::numeric_limits<std::uint32_t>::max()));
}

std::uint32_t pe32WizardCountUniqueActiveSpellsPlusBase(
    const std::vector<Pe32WizardSpellbookSlot>& slots,
    std::uint32_t baseCount) noexcept {
    // Exact 0x00509dd0..0x00509e41: scan up to 42 (0x2a) slots (+0x17c, stride 0x18),
    // deduplicate active (+0x14 != 0) spell IDs (+0x00), add [+0x56c], cap at 26 (0x1a).
    std::array<std::uint32_t, kPe32WizardSpellbookSlotCount> seen{};
    std::uint32_t uniqueCount = 0u;
    const std::size_t limit = std::min(slots.size(), kPe32WizardSpellbookSlotCount);
    for (std::size_t i = 0; i < limit; ++i) {
        const auto& slot = slots[i];
        if (!slot.active)
            continue;
        bool duplicate = false;
        for (std::uint32_t j = 0; j < uniqueCount; ++j) {
            if (seen[j] == slot.spellId) {
                duplicate = true;
                break;
            }
        }
        if (!duplicate) {
            seen[uniqueCount++] = slot.spellId;
        }
    }
    const std::uint64_t total =
        static_cast<std::uint64_t>(baseCount) + static_cast<std::uint64_t>(uniqueCount);
    return total >= kPe32WizardMaxUniqueSpellCount
               ? kPe32WizardMaxUniqueSpellCount
               : static_cast<std::uint32_t>(total);
}

Pe32GrimoireDiscoveryEntry pe32GrimoireDiscoveryForObjectId(
    std::uint32_t objectId) noexcept {
    // Exact Chaos.exe 0x00509911..0x00509a9c Grimoire chapter 6/7 routing.
    Pe32GrimoireDiscoveryEntry out{};
    std::uint32_t chapter = 7u;
    std::uint32_t section = objectId;
    if (objectId < 0x61u) {
        chapter = 7u;
        if (objectId <= 4u) {
            section = 1u;
        } else if (objectId >= 28u && objectId <= 49u) {
            section = 0x1cu; // 28
        } else if (objectId == 51u || objectId == 52u) {
            section = 0x33u; // 51
        } else if (objectId >= 53u && objectId <= 56u) {
            section = 0x35u; // 53
        } else if (objectId >= 62u && objectId <= 84u) {
            section = 0x3eu; // 62
        } else {
            section = objectId;
        }
    } else if (objectId == 0x78u || objectId == 0x79u || objectId == 0x7au) {
        chapter = 7u;
        section = objectId;
    } else {
        chapter = 6u;
        section = objectId - 0x60u;
    }
    if (chapter < 10u && section < 0x7cu) {
        out.chapter = chapter;
        out.section = section;
        out.valid = true;
    }
    return out;
}

Pe32WizardAddBaseSpellResult pe32WizardAddBaseSpell(
    std::vector<std::uint32_t>& baseSpells,
    std::uint32_t spellId,
    std::uint32_t ownerIdx) {
    Pe32WizardAddBaseSpellResult out;
    out.newBaseSpellCount = baseSpells.size();
    // Exact 0x00509b64..0x00509b75: exclude {0, 24 (0x18), 25 (0x19), 26 (0x1a)}.
    if (spellId == 0u || spellId == 24u || spellId == 25u || spellId == 26u)
        return out;
    // Exact 0x00509b77..0x00509b80: unsigned cap [+0x56c] >= 30 (0x1e) -> return.
    if (baseSpells.size() >= kPe32WizardMaxBaseSpells)
        return out;
    // Exact 0x00509b82..0x00509bb5: append base spell and mark SpellDef[spellId]
    // diagonal ownerKnown[owner][owner] = 1 at 0x006b13ed + spellId*0x2d1 + owner*36.
    baseSpells.push_back(spellId);
    out.added = true;
    out.newBaseSpellCount = baseSpells.size();
    out.markedOwnerKnownDiagonal = true;
    out.spellDefKnownByteOffset =
        spellId * kPe32SpellDefStrideBytes + ownerIdx * kPe32SpellDefOwnerKnownDiagStride;
    return out;
}

std::int32_t pe32EstimateManaAffordFrames(std::int32_t deficitFp8,
                                         std::uint32_t occupiedPowerPoints,
                                         const Pe32ManaSystemRules& rules) {
    if (deficitFp8 <= 0)
        return 0;
    const std::int64_t pulse = static_cast<std::int64_t>(pe32PowerPointPulseFp8(rules));
    const std::int64_t rateFp8 = static_cast<std::int64_t>(occupiedPowerPoints) * pulse;
    if (rateFp8 <= 0)
        return std::numeric_limits<std::int32_t>::max();
    const std::int64_t periods = (static_cast<std::int64_t>(deficitFp8) + rateFp8 - 1) / rateFp8;
    const std::int64_t frames = periods * std::max<std::int32_t>(1, rules.manaRecoveryDelay);
    if (frames > std::numeric_limits<std::int32_t>::max())
        return std::numeric_limits<std::int32_t>::max();
    return static_cast<std::int32_t>(frames);
}

std::int32_t pe32UpdateWorldBalance(std::int32_t currentBalance,
                                    std::uint32_t spellAlignment,
                                    std::int32_t balanceAmount) {
    const std::int32_t clamped = std::clamp<std::int32_t>(balanceAmount, 0, 100);
    if (spellAlignment == 0u)
        return currentBalance - clamped;
    if (spellAlignment == 2u)
        return currentBalance + clamped;
    return currentBalance;
}

Pe32PersonalityDefaults canonicalPe32PersonalityDefaults() {
    return Pe32PersonalityDefaults{};
}

Pe32PersonalityDefaults parsePe32PersonalityDefaultsFromChaosCfg(std::string_view iniText) {
    Pe32PersonalityDefaults out = canonicalPe32PersonalityDefaults();
    const IniSections sections = parseIniText(iniText);
    const auto secIt = sections.find("PERSONALITY");
    if (secIt == sections.end())
        return out;
    const auto& sec = secIt->second;

    auto readKey = [&](const char* key, std::int32_t& dst) {
        const auto it = sec.find(toUpperAscii(key));
        if (it == sec.end())
            return;
        if (const auto parsed = tryParseInt32(it->second))
            dst = *parsed;
    };

    readKey("AggressiveAttack", out.aggressiveAttack);
    readKey("CautiousAttack", out.cautiousAttack);
    readKey("OccupyPowerPoint", out.occupyPowerPoint);
    readKey("CollectMana", out.collectMana);
    readKey("EvadeDetection", out.evadeDetection);
    readKey("Scout", out.scout);
    readKey("Retreat", out.retreat);
    readKey("CollectFood", out.collectFood);
    readKey("ProtectWizard", out.protectWizard);
    return out;
}

namespace {

// Exact standalone PE32 R250 PRNG (0x0054e170 init + 0x0054e200 step).
struct Pe32LocalR250Rng {
    std::uint32_t first = 0u;
    std::uint32_t second = 103u;
    std::uint32_t lcg = 0u;
    std::array<std::uint32_t, 250> words{};

    void seed(std::uint32_t s) noexcept {
        first = 0u;
        second = 103u;
        lcg = s;
        for (unsigned n = 250u; n > 0u; --n) {
            const std::uint64_t product = static_cast<std::uint64_t>(lcg) * 0x41c64e6du;
            const auto low = static_cast<std::uint32_t>(product);
            lcg = low + 0x3039u;
            const std::uint32_t high =
                (static_cast<std::uint32_t>(product >> 32u) << 16u) + 0xffffu +
                static_cast<std::uint32_t>(lcg < low);
            words[n - 1u] = (lcg >> 16u) | (high & 0xffff0000u);
        }
        for (unsigned i = 0u; i < 32u; ++i) {
            words[3u + 7u * i] =
                (words[3u + 7u * i] & (0xffffffffu >> i)) | (0x80000000u >> i);
        }
    }

    std::uint32_t next() noexcept {
        const std::uint32_t a = first;
        const std::uint32_t b = second;
        first = (a + 1u) % 250u;
        second = (b + 1u) % 250u;
        return words[a] ^= words[b];
    }
};

} // namespace

bool pe32InitDefaultWizardProfile(
    const char* name,
    std::int32_t flag08,
    std::uint32_t initialMaxMana,
    std::int32_t numSpells,
    std::uint32_t seed,
    const std::array<std::uint32_t, kPe32DefaultWizardSpellCount>& spellManaCosts,
    Pe32DefaultWizardProfile& outProfile,
    const Pe32PersonalityDefaults& personality,
    bool strictPe32SwapPopBug) {
    // Exact 0x005921de..0x00592203: null-name guard returns false without mutating profile.
    if (name == nullptr)
        return false;

    outProfile = Pe32DefaultWizardProfile{};
    outProfile.active = true;
    outProfile.flag08 = flag08;
    outProfile.name = name;
    outProfile.maxHealth = kPe32DefaultWizardInitialHealth; // 400 (0x190)
    outProfile.maxMana = initialMaxMana;
    outProfile.id84 = -1;

    // Exact 0x0059225f..0x005922b1: partition spells [0..91] excluding wizard
    // species {0, 24, 25, 26} and zero-cost spells into creature (< 28) and
    // non-creature (>= 28) candidate vectors.
    std::vector<std::uint32_t> creaturePool;
    std::vector<std::uint32_t> nonCreaturePool;
    creaturePool.reserve(kPe32DefaultWizardCreatureSplit);
    nonCreaturePool.reserve(kPe32DefaultWizardSpellCount - kPe32DefaultWizardCreatureSplit);
    for (std::uint32_t sp = 0u; sp < kPe32DefaultWizardSpellCount; ++sp) {
        if (sp == 0u || sp == 24u || sp == 25u || sp == 26u)
            continue;
        if (spellManaCosts[sp] == 0u)
            continue;
        if (sp < kPe32DefaultWizardCreatureSplit)
            creaturePool.push_back(sp);
        else
            nonCreaturePool.push_back(sp);
    }

    // Exact 0x005922b3..0x005923b2: re-seed local R250 and draft numSpells.
    Pe32LocalR250Rng rng;
    rng.seed(seed);
    if (numSpells > 0) {
        outProfile.draftedSpells.reserve(static_cast<std::size_t>(numSpells));
        for (std::int32_t i = 0; i < numSpells; ++i) {
            const std::uint32_t parityWord = rng.next() & 0x7fffffffu;
            std::vector<std::uint32_t>& pool =
                ((parityWord & 1u) == 0u) ? creaturePool : nonCreaturePool;
            if (pool.empty())
                continue;
            const std::size_t idx =
                static_cast<std::size_t>((rng.next() & 0x7fffffffu) % pool.size());
            const std::uint32_t picked = pool[idx];
            outProfile.draftedSpells.push_back(picked);

            // Swap-pop without replacement (0x0059233d..0x00592382).
            std::swap(pool[idx], pool.back());
            pool.pop_back();

            if (strictPe32SwapPopBug) {
                // Exact PE32 0x00592385..0x0059239d bug: reads *edi AFTER swap-pop
                // (so the swapped-in tail element if idx < pool.size(), else picked)
                // and compares against initialMaxMana (ebp), storing max into +0x3c.
                const std::uint32_t postSwapSpellId = (idx < pool.size()) ? pool[idx] : picked;
                const std::uint32_t spellCost = spellManaCosts[postSwapSpellId];
                outProfile.maxMana = std::max(initialMaxMana, spellCost);
            } else {
                // Native fix: raise maxMana monotonically against the actually drafted spell.
                outProfile.maxMana = std::max(outProfile.maxMana, spellManaCosts[picked]);
            }
        }
    }

    // Exact 0x005923b8..0x00592408: copy the 9 [PERSONALITY] globals.
    outProfile.personality = personality;
    return true;
}

// ---------------------------------------------------------------------------
// 6. Wave 5 & >= 2 KB Training Feedback Ratio & Install/Debug Config
// ---------------------------------------------------------------------------

Pe32OwnerTaskTrainingFeedback pe32ComputeOwnerTaskTrainingBucket(
    bool sourceHasTrainingFlag,
    std::int32_t trainingModelId,
    bool wizardFound,
    std::int32_t wizardNum,
    std::int32_t wizardDenom,
    std::int32_t ownProgress,
    std::int32_t ownTotal,
    float baseWeight) noexcept {
    Pe32OwnerTaskTrainingFeedback out{};
    // Exact 0x00428c54..0x00428c67: requires source training flag != 0 and modelId >= 0.
    if (!sourceHasTrainingFlag || trainingModelId < 0)
        return out;

    const double wizardRatio =
        wizardFound ? (static_cast<double>(wizardNum) / static_cast<double>(wizardDenom + 1)) : 0.0;
    const double ownRatio =
        static_cast<double>(ownProgress + 1) / static_cast<double>(ownTotal + 1);
    const float ratio = static_cast<float>(
        (ownRatio * (static_cast<double>(baseWeight) + 0.001)) / (wizardRatio + 0.001));

    // Exact 0x00428cd4..0x00428ced: compare against [0x5c5348] = {0.58f, 1.71f}.
    static constexpr std::array<float, 2> kThresholds{{0.58f, 1.71f}};
    std::int32_t bucket = 0;
    for (float th : kThresholds) {
        if (ratio <= th)
            break;
        ++bucket;
    }

    out.emitFeedback = true;
    out.ratio = ratio;
    out.bucket = bucket;
    return out;
}

Pe32InstallTypeConfig parsePe32InstallTypeConfig(std::string_view iniText) {
    Pe32InstallTypeConfig out{};
    const IniSections sections = parseIniText(iniText);
    for (const auto& [secName, kv] : sections) {
        (void)secName;
        const auto it = kv.find("INSTALL TYPE");
        if (it != kv.end()) {
            out.hasInstallTypeKey = true;
            out.rawInstallType = it->second;
            out.fullInstall = (toUpperAscii(it->second) == "FULL");
            return out;
        }
    }
    return out;
}

Pe32AiDebugConfig parsePe32AiDebugConfigFromChaosCfg(std::string_view iniText) {
    Pe32AiDebugConfig out{};
    const IniSections sections = parseIniText(iniText);
    const auto secIt = sections.find("DEBUG");
    if (secIt == sections.end())
        return out;
    const auto& sec = secIt->second;

    if (const auto it = sec.find("AI_TIMESYSTEM"); it != sec.end()) {
        const std::string val = toUpperAscii(it->second);
        if (val == "REAL_TIME")
            out.timeSystem = Pe32AiTimeSystem::RealTime;
        else if (val == "NOTIONAL_TIME")
            out.timeSystem = Pe32AiTimeSystem::NotionalTime;
    }
    if (const auto it = sec.find("AI_TIMELIMIT"); it != sec.end()) {
        if (const auto v = tryParseInt32(it->second))
            out.aiTimeLimit = *v;
    }
    if (const auto it = sec.find("AI_DIV_PLAN"); it != sec.end()) {
        if (const auto v = tryParseInt32(it->second))
            out.aiDivPlan = std::max<std::int32_t>(1, *v);
    }
    if (const auto it = sec.find("AI_DIV_EXEC"); it != sec.end()) {
        if (const auto v = tryParseInt32(it->second))
            out.aiDivExec = std::max<std::int32_t>(1, *v);
    }
    return out;
}

bool pe32AiCanSpeciesTaunt(std::uint32_t speciesId) {
    // Exact 27-case species switch at 0x005168ae..0x005168c5 (table 0x00516ad4 / 0x00516adc):
    // excludes wizards {0, 24, 25, 26}, Bat (15), Crocodile (17), and Spying Eye (22).
    if (speciesId > 26u)
        return false;
    switch (speciesId) {
    case 0u:
    case 15u:
    case 17u:
    case 22u:
    case 24u:
    case 25u:
    case 26u:
        return false;
    default:
        return true;
    }
}

bool pe32AiRollTauntGate(std::uint32_t rawPrngWord) {
    // Exact 0x005168a5: ((prng() & 0x7fffffff) % 100) <= 10 (11% chance).
    return ((rawPrngWord & 0x7fffffffu) % 100u) <= 10u;
}

std::int32_t pe32AiTauntCandidateScore(std::int32_t distance,
                                       std::int32_t tauntVal,
                                       std::uint32_t rawPrngWord) {
    // Exact 0x00516a10..0x00516a69: requires distance <= 2 * tauntVal (allowing tauntVal == 0 at dist 0),
    // then scores candidate as 4 * tauntVal + ((prng() & 0x7fffffff) % 50) against bestScore = -1.
    if (tauntVal < 0 || distance > 2 * tauntVal)
        return -1;
    const std::int32_t roll = static_cast<std::int32_t>((rawPrngWord & 0x7fffffffu) % 50u);
    return (4 * tauntVal) + roll;
}

bool pe32AiShouldTaunt(std::int32_t distance,
                       std::int32_t tauntVal,
                       std::uint32_t rawPrngWord) {
    return pe32AiTauntCandidateScore(distance, tauntVal, rawPrngWord) > -1;
}

std::int32_t pe32AiAssistDistanceThreshold(std::int32_t assistVal,
                                           std::int32_t fearHateVal,
                                           std::int32_t currentHp,
                                           std::int32_t maxHp,
                                           bool berserk) {
    if (maxHp <= 0)
        return 0;
    const std::int32_t fh = berserk ? 10 : fearHateVal;
    const std::int32_t combined = (2 * assistVal) + pe32DivTrunc(fh, 2);
    return pe32DivTrunc(combined * currentHp, maxHp);
}

Pe32LrcResponseMode pe32AiLrcResponseMode(std::int32_t responseVal,
                                          std::uint32_t currentHp,
                                          std::uint32_t maxHp,
                                          bool canEngage) {
    if (maxHp == 0u)
        return Pe32LrcResponseMode::ignore;
    const std::uint32_t hpDecile =
        static_cast<std::uint32_t>((static_cast<std::uint64_t>(currentHp) * 10u) / maxHp);
    const std::uint32_t absResp =
        static_cast<std::uint32_t>(responseVal < 0 ? -static_cast<std::int64_t>(responseVal)
                                                   : static_cast<std::int64_t>(responseVal));
    if (hpDecile > absResp)
        return Pe32LrcResponseMode::ignore;
    if (responseVal < 0)
        return Pe32LrcResponseMode::flee;
    return canEngage ? Pe32LrcResponseMode::engage : Pe32LrcResponseMode::flee;
}

bool pe32AiEvasionSucceeds(std::int32_t roll, std::int32_t evasionVal) {
    return roll <= evasionVal;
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

// ---------------------------------------------------------------------------
// 6. Standalone Owner Table, PoP Perceived Mana & Brain Feedback (GAP-512B-60)
// ---------------------------------------------------------------------------

bool pe32InitCampaignOrNetOwners(Pe32OwnerTable& outTable,
                                  bool singlePlayer,
                                  std::int32_t netPlayerCount,
                                  std::int32_t localPlayerIndex) {
    // Exact 0x004661d7..0x00466207 (G01): reset all 8 owner slots, localOwner=-1, count=0.
    outTable = Pe32OwnerTable{};
    outTable.localOwner = -1;
    outTable.activeCount = 0u;

    auto claimSlot = [&](std::size_t idx, std::string name, std::int32_t tag150) {
        auto& slot = outTable.slots[idx];
        slot.active = true;
        slot.flags08 = 1u;
        slot.name = std::move(name);
        slot.allied.fill(0u);
        slot.allied[idx] = 1u;
        // Exact 0x0046639a..0x004663db (G06): symmetric non-self hostility clear.
        for (std::size_t other = 0u; other < 8u; ++other) {
            if (other == idx)
                continue;
            slot.allied[other] = 0u;
            outTable.slots[other].allied[idx] = 0u;
        }
        slot.tag150 = tag150;
        ++outTable.activeCount;
    };

    // Exact 0x0046620d (G02): single-player campaign ([0x6e1f0c] == 1) vs network mode.
    if (singlePlayer) {
        // Exact 0x0046621b..0x004662e5 (G03/G04): "Cornelius" (slot 0, tag=1) & "secondAI" (slot 1, tag=2).
        claimSlot(0u, "Cornelius", 1);
        claimSlot(1u, "secondAI", 2);
        return true;
    }

    // Exact 0x004662ee..0x00466315 (G05): validate 1 <= netPlayerCount < 8 and 0 <= localPlayerIndex < count.
    if (netPlayerCount < 1 || netPlayerCount >= 8)
        return false;
    if (localPlayerIndex < 0 || localPlayerIndex >= netPlayerCount)
        return false;

    // Exact 0x0046631d..0x0046640d (G06/G07): format "net%d", clear symmetric hostility, bind localOwner.
    for (std::int32_t i = 0; i < netPlayerCount; ++i) {
        claimSlot(static_cast<std::size_t>(i), "net" + std::to_string(i), i + 1);
    }
    outTable.localOwner = localPlayerIndex;
    return true;
}

std::vector<Pe32WizardManaSnapshotCredit> pe32UpdateWizardPerceivedManaSnapshots(
    std::uint32_t speciesId,
    std::int32_t wizardOwner,
    const std::vector<Pe32PopHolderEntry>& placesOfPower,
    std::array<std::int32_t, 8>& perceivedManaFp8,
    const std::array<std::int32_t, 8>& maxManaFp8) {
    std::vector<Pe32WizardManaSnapshotCredit> credits;
    // Exact 0x00508050..0x0050805f (G01): wizard species gate {0, 24, 25, 26}.
    if (speciesId != 0u && speciesId != 24u && speciesId != 25u && speciesId != 26u)
        return credits;
    // Exact 0x00508074 (G02): Place-of-Power count ([0x6c5c84]) > 0 outer loop gate.
    if (placesOfPower.empty())
        return credits;
    if (wizardOwner < 0 || wizardOwner >= 8)
        return credits;

    // Exact 0x0050809c..0x0050823d (G03..G07): loop every PoP and owner 0..7.
    for (const auto& pop : placesOfPower) {
        if (pop.holderOwner != wizardOwner)
            continue;
        for (std::size_t owner = 0u; owner < 8u; ++owner) {
            const std::int32_t before = perceivedManaFp8[owner];
            const std::int64_t rawAfter =
                static_cast<std::int64_t>(before) + static_cast<std::int64_t>(pop.manaGainFp8);
            const std::int32_t cap = std::max<std::int32_t>(0, maxManaFp8[owner]);
            const std::int32_t clampedAfter =
                static_cast<std::int32_t>(std::clamp<std::int64_t>(rawAfter, 0, cap));
            perceivedManaFp8[owner] = clampedAfter;
            const std::int32_t deltaFp8 = clampedAfter - before;
            credits.push_back(Pe32WizardManaSnapshotCredit{
                speciesId,
                static_cast<std::uint32_t>(owner),
                clampedAfter / 256,
                deltaFp8 / 256,
            });
        }
    }
    return credits;
}

std::uint32_t pe32QuantizeBrainFeedbackBucket(float progressRatio) noexcept {
    // Exact 0x00428cd4..0x00428ceb: fcomp [0x5c5348..0x5c5350] ({0.58f, 1.71f});
    // test ah, 0x41 (<= breaks loop), producing bucket in {0, 1, 2}.
    std::uint32_t bucket = 0u;
    for (const float threshold : kPe32BrainFeedbackThresholds) {
        if (progressRatio <= threshold)
            break;
        ++bucket;
    }
    return bucket;
}

Pe32ScrollViewerOpenOutcome pe32OpenScrollViewer(
    Pe32ScrollViewerState& state,
    std::uint32_t scrollId,
    const std::function<std::int32_t(std::int32_t, std::int32_t)>& allocateBackdrop,
    const std::function<bool(std::uint32_t)>& allocateAnimation) {
    Pe32ScrollViewerOpenOutcome out;
    // Exact 0x004db169 (G01): cmp [ebp+0x4], -1; jne reuse.
    if (state.backdropHandle != -1) {
        out.reusedBackdrop = true;
    } else if (allocateBackdrop) {
        const std::int32_t handle =
            allocateBackdrop(kPe32ScrollBackdropWidth, kPe32ScrollBackdropHeight);
        if (handle != -1) {
            state.backdropHandle = handle;
            out.allocatedBackdrop = true;
        }
    }
    // Exact 0x004db1a0 (G02): null-guard scroll animation allocation (0x56d4e0).
    if (!allocateAnimation || !allocateAnimation(scrollId)) {
        state.animAllocated = false;
        out.animConstructed = false;
        return out;
    }
    state.animAllocated = true;
    state.lastScrollId = scrollId;
    state.lastSoundId = kPe32ScrollOpenSoundId;
    ++state.openCount;
    out.animConstructed = true;
    out.soundId = kPe32ScrollOpenSoundId;
    return out;
}

Pe32BattleTimeLimitState pe32InitBattleTimeLimit(std::int32_t gameMode,
                                                 std::int32_t gameTimeMinutes) noexcept {
    Pe32BattleTimeLimitState state;
    // Exact 0x00470b0c..0x00470b20 (G05): only modes 1 (QuickBattle) and 2 (MP) with
    // gameTime > 0 enable the countdown timer ([esi+0x10317] = 1).
    if ((gameMode == 1 || gameMode == 2) && gameTimeMinutes > 0) {
        const std::uint32_t clampedMinutes =
            static_cast<std::uint32_t>(std::clamp<std::int32_t>(gameTimeMinutes, 1, 240));
        state.enabled = true;
        state.totalTicks = clampedMinutes * 60u * 20u;
        state.remainingTicks = state.totalTicks;
    }
    return state;
}

bool pe32StepBattleTimeLimit(Pe32BattleTimeLimitState& state) noexcept {
    if (!state.enabled || state.expired)
        return state.expired;
    if (state.remainingTicks > 0u)
        --state.remainingTicks;
    if (state.remainingTicks == 0u)
        state.expired = true;
    return state.expired;
}

} // namespace mnm::game
