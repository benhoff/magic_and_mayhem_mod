#include "pe32_mana_wizard_rules.hpp"
#include "pe32_ini_parse_internal.hpp"
#include <algorithm>
#include <limits>
#include <string>

namespace mnm::game {
using namespace pe32_rules_detail;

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
    const std::int64_t delay = std::max<std::int64_t>(1, rules.manaRecoveryDelay);
    const std::int64_t recovery = std::max<std::int64_t>(0, rules.manaRecovery);
    const std::int64_t step = (recovery * 256) / delay;
    return static_cast<std::int32_t>(std::min<std::int64_t>(
        step, std::numeric_limits<std::int32_t>::max()));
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
    const std::uint64_t pulse = static_cast<std::uint64_t>(pe32PowerPointPulseFp8(rules));
    if (occupiedPowerPoints == 0u || pulse == 0u)
        return std::numeric_limits<std::int32_t>::max();
    const std::uint64_t deficitU = static_cast<std::uint64_t>(deficitFp8);
    std::uint64_t periods = 1u;
    if (static_cast<std::uint64_t>(occupiedPowerPoints) < deficitU && pulse < deficitU) {
        const std::uint64_t rateFp8 = static_cast<std::uint64_t>(occupiedPowerPoints) * pulse;
        periods = (deficitU + rateFp8 - 1u) / rateFp8;
    }
    const std::uint64_t delay = static_cast<std::uint64_t>(std::max<std::int32_t>(1, rules.manaRecoveryDelay));
    const std::uint64_t maxI32 = static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max());
    if (periods > maxI32 / delay)
        return std::numeric_limits<std::int32_t>::max();
    return static_cast<std::int32_t>(periods * delay);
}

std::int32_t pe32UpdateWorldBalance(std::int32_t currentBalance,
                                    std::uint32_t spellAlignment,
                                    std::int32_t balanceAmount) {
    const std::int64_t clamped = std::clamp<std::int32_t>(balanceAmount, 0, 100);
    std::int64_t next = currentBalance;
    if (spellAlignment == 0u)
        next -= clamped;
    else if (spellAlignment == 2u)
        next += clamped;
    return static_cast<std::int32_t>(std::clamp<std::int64_t>(
        next, std::numeric_limits<std::int32_t>::min(),
        std::numeric_limits<std::int32_t>::max()));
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
            const std::int64_t deltaFp8 =
                static_cast<std::int64_t>(clampedAfter) - static_cast<std::int64_t>(before);
            credits.push_back(Pe32WizardManaSnapshotCredit{
                speciesId,
                static_cast<std::uint32_t>(owner),
                clampedAfter / 256,
                static_cast<std::int32_t>(deltaFp8 / 256),
            });
        }
    }
    return credits;
}

} // namespace mnm::game
