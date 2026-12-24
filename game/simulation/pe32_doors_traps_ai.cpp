#include "pe32_doors_traps_ai.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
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
// 1. PE32 Doors & Gates
// ===========================================================================
std::int32_t pe32DoorClampCount(std::int32_t rawCount) noexcept {
    if (rawCount >= kPe32DoorMaxCount)
        return kPe32DoorMaxCount;
    if (rawCount <= 0)
        return 0;
    return rawCount;
}

std::int32_t pe32DoorClampHeight(std::int32_t rawHeight) noexcept {
    if (rawHeight >= kPe32DoorMaxHeight)
        return kPe32DoorMaxHeight;
    if (rawHeight <= 0)
        return 0;
    return rawHeight;
}

std::int32_t pe32DoorClampU16Cap(std::int32_t rawValue) noexcept {
    if (rawValue >= kPe32DoorMaxU16Cap)
        return kPe32DoorMaxU16Cap;
    if (rawValue <= 0)
        return 0;
    return rawValue;
}

std::int32_t pe32DoorSpanMultiplier(std::int32_t tileA,
                                    std::int32_t tileB,
                                    std::int32_t tileC) noexcept {
    if (tileA == tileB)
        return 1;
    if (tileA == tileC)
        return 2;
    return 4;
}

std::int32_t pe32DoorClearSliceCount(std::int32_t height,
                                     std::int32_t tileA,
                                     std::int32_t tileB,
                                     std::int32_t tileC) noexcept {
    // Exact Chaos.exe 0x004f372c..0x004f37c4: limit = Height * spanMultiplier and
    // loop counter increments by spanMultiplier per slice (add eax, ebx; inc ebp),
    // so exactly Height slices are cleared regardless of spanMultiplier (1/2/4).
    const std::int32_t mult = pe32DoorSpanMultiplier(tileA, tileB, tileC);
    const std::int32_t clampedH = pe32DoorClampHeight(height);
    return mult > 0 ? clampedH : 0;
}

bool pe32DoorIsWizardSpecies(std::int32_t speciesId) noexcept {
    return std::find(kPe32DoorWizardSpeciesIds.begin(),
                     kPe32DoorWizardSpeciesIds.end(),
                     speciesId) != kPe32DoorWizardSpeciesIds.end();
}

bool pe32DoorIsKeyObject(std::int32_t objectId) noexcept {
    return objectId == kPe32DoorKeySingleUseObjectId ||
           objectId == kPe32DoorKeyMultiUseObjectId;
}

bool pe32DoorConsumeKeyUse(Pe32DoorInventorySlot& slot) noexcept {
    if (!slot.active)
        return false;
    if (slot.usesLeft > 1) {
        --slot.usesLeft;
        return false;
    }
    slot.usesLeft = 0;
    slot.active = false;
    return true;
}

std::uint16_t pe32DoorPostLoadTileFlags(std::uint16_t existingFlags,
                                        bool hasDoorDef,
                                        std::int32_t doorObjectNum) noexcept {
    if (hasDoorDef && doorObjectNum == -1)
        return static_cast<std::uint16_t>(existingFlags | kPe32DoorTileFlagUnlocked);
    return existingFlags;
}

Pe32DoorOpenCheck pe32DoorCanOpenTile(
    std::uint16_t tileFlags,
    std::int32_t speciesId,
    const std::vector<Pe32DoorInventorySlot>& inventory,
    bool cheatOverride) noexcept {
    const bool isUnlocked = (tileFlags & kPe32DoorTileFlagUnlocked) != 0u;
    const bool isLocked = (tileFlags & kPe32DoorTileFlagLocked) != 0u;
    if (!isUnlocked && !isLocked)
        return {false, std::nullopt};

    if (isLocked && pe32DoorIsWizardSpecies(speciesId)) {
        for (std::size_t idx = 0; idx < inventory.size(); ++idx) {
            if (inventory[idx].active && inventory[idx].usesLeft > 0 &&
                pe32DoorIsKeyObject(inventory[idx].objectId)) {
                return {true, idx};
            }
        }
    }
    if (isUnlocked || cheatOverride)
        return {true, std::nullopt};
    return {false, std::nullopt};
}

// ===========================================================================
// 2. PE32 Scenario Traps
// ===========================================================================
Pe32TrapTarget pe32TrapParseTarget(std::string_view token) noexcept {
    const std::string up = asciiUpperTrim(token);
    if (up == "CHARACTER")
        return Pe32TrapTarget::Character;
    if (up == "LOCATION")
        return Pe32TrapTarget::Location;
    if (up == "CREATURE_TYPE" || up == "TRIGGERING" || up == "TRIGGERING_CHARACTER")
        return Pe32TrapTarget::CreatureType;
    if (up == "ACTIVE")
        return Pe32TrapTarget::Active;
    return Pe32TrapTarget::None;
}

Pe32TrapTerrainEvent pe32TrapParseTerrainEvent(std::string_view token) noexcept {
    const std::string up = asciiUpperTrim(token);
    if (up == "DESTRUCTION")
        return Pe32TrapTerrainEvent::Destruction;
    if (up == "COLLAPSE")
        return Pe32TrapTerrainEvent::Collapse;
    if (up == "CREATION")
        return Pe32TrapTerrainEvent::Creation;
    return Pe32TrapTerrainEvent::None;
}

Pe32TrapPromotion pe32TrapParsePromotion(std::string_view token) noexcept {
    const std::string up = asciiUpperTrim(token);
    if (up == "LORD" || up == "1")
        return Pe32TrapPromotion::Lord;
    if (up == "KING" || up == "2")
        return Pe32TrapPromotion::King;
    return Pe32TrapPromotion::Common;
}

Pe32TrapSpellDispatch pe32TrapClassifySpell(std::int32_t trapSpell) noexcept {
    if (trapSpell < 0)
        return Pe32TrapSpellDispatch::None;
    if (trapSpell == kPe32TrapSpellTeleport)
        return Pe32TrapSpellDispatch::TeleportSwap;
    if (trapSpell == kPe32TrapSpellUnsummon)
        return Pe32TrapSpellDispatch::DirectUnsummon;
    return Pe32TrapSpellDispatch::GenericSpellCast;
}

std::int32_t pe32TrapCreationTileVariant(std::int32_t orientation,
                                         std::int32_t tile84,
                                         std::int32_t tile90,
                                         std::int32_t tile8c,
                                         std::int32_t tile88) noexcept {
    switch (orientation & 3) {
    case 0: return tile84;
    case 1: return tile90;
    case 2: return tile8c;
    case 3: return tile88;
    default: return tile84;
    }
}

std::vector<std::int32_t> pe32TrapPromotionXpGrants(std::int32_t speciesId,
                                                    std::int32_t currentRank,
                                                    Pe32TrapPromotion mode,
                                                    std::int32_t lordThresholdXp,
                                                    std::int32_t kingThresholdXp) {
    if (mode == Pe32TrapPromotion::Common || pe32DoorIsWizardSpecies(speciesId))
        return {};
    std::vector<std::int32_t> grants;
    std::int32_t rank = currentRank;
    if (mode == Pe32TrapPromotion::Lord) {
        if (rank == 0)
            grants.push_back(lordThresholdXp + 1);
    } else if (mode == Pe32TrapPromotion::King) {
        if (rank == 0) {
            grants.push_back(lordThresholdXp + 1);
            rank = 1;
        }
        if (rank == 1)
            grants.push_back(kingThresholdXp + 1);
    }
    return grants;
}

Pe32RemoveAnimatedTileResult pe32MapRemoveAnimatedTile(
    std::vector<std::uint32_t>& animatedCellIndices,
    std::uint32_t cellIndex,
    std::uint16_t& cellFlags,
    std::uint16_t& cellTerrainId,
    std::uint16_t replacementTerrainId) noexcept {
    // Exact 0x004F2EB0..0x004F2F14 Map::RemoveAnimatedTile(MapCell* cell, uint32_t terrainId):
    // Walks [map+0x7e8] circular list for cellIndex. If absent, returns untouched (0x004F2ECF).
    // If present: clears cell+0xa bit 0x0008 (and 0xfff7), calls 0x004EB710(cell, terrainId),
    // unlinks/frees node, and decrements [map+0x7ec].
    for (auto it = animatedCellIndices.begin(); it != animatedCellIndices.end(); ++it) {
        if (*it == cellIndex) {
            cellFlags = static_cast<std::uint16_t>(cellFlags & ~kPe32MapCellFlagAnimated);
            cellTerrainId = replacementTerrainId;
            animatedCellIndices.erase(it);
            return Pe32RemoveAnimatedTileResult{
                true,
                cellFlags,
                cellTerrainId,
                animatedCellIndices.size(),
            };
        }
    }
    return Pe32RemoveAnimatedTileResult{
        false,
        cellFlags,
        cellTerrainId,
        animatedCellIndices.size(),
    };
}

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
    const std::int64_t c = static_cast<std::int64_t>(static_cast<std::int32_t>(center));
    const std::int64_t s = static_cast<std::int64_t>(static_cast<std::int32_t>(spread));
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
    pe32AiCombineFactor(-kPe32AiSlotScSpellCost, input.spellManaCost * input.castCount,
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
    std::int32_t speed = creature.maxSpeed;
    if (creature.hasted)
        speed += speed;
    if (creature.slowed)
        speed /= 2;
    return speed;
}

std::int32_t pe32AiSpecificHthVs(const Pe32AiCreatureMetrics& attacker,
                                 std::uint32_t targetSpecies,
                                 bool targetIsUndead,
                                 bool targetIronSkin,
                                 const Pe32AiStrengthModifiers& mods) noexcept {
    std::int32_t base = targetSpecies < attacker.hthRow.size()
                            ? attacker.hthRow[targetSpecies]
                            : 0;
    // Exact 0x00524CE0: living attacking undead divides HTH by 3 (truncated toward zero).
    if (targetIsUndead && !attacker.isUndead)
        base /= 3;
    // Exact 0x0040E2E6..0x0040E36C: Giant %, Bloodlust x2, Lord/King %, Excalibur bonus.
    std::int32_t val = base + (attacker.giantPct * base) / 100;
    if (attacker.bloodlust)
        val += val;
    if (attacker.rank == 1)
        val += (mods.lordBonusPct * val) / 100;
    else if (attacker.rank == 2)
        val += (mods.kingBonusPct * val) / 100;
    if (attacker.hasExcalibur)
        val += mods.excaliburBonus;
    // Exact 0x0040B5FA..0x0040B61E: target IronSkin scales by (100 - ironSkinPct) / 100.
    if (targetIronSkin) {
        const std::int32_t keep = std::max<std::int32_t>(0, 100 - mods.ironSkinPct);
        val = static_cast<std::int32_t>(
            (static_cast<std::int64_t>(val) * static_cast<std::int64_t>(keep)) / 100);
    }
    return val;
}

std::int32_t pe32AiSpecificLrcVs(const Pe32AiCreatureMetrics& attacker,
                                 std::uint32_t targetSpecies,
                                 bool targetIsUndead,
                                 bool targetIronSkin,
                                 const Pe32AiStrengthModifiers& mods) noexcept {
    std::int32_t base = 0;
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
    std::int32_t val = base;
    if (attacker.rank == 1)
        val += (mods.lordBonusPct * val) / 100;
    else if (attacker.rank == 2)
        val += (mods.kingBonusPct * val) / 100;
    if (attacker.hasScythianBow)
        val += mods.scythianBowBonus;
    // Exact 0x0040B681..0x0040B6A5: target IronSkin scales by (100 - ironSkinPct) / 100.
    if (targetIronSkin) {
        const std::int32_t keep = std::max<std::int32_t>(0, 100 - mods.ironSkinPct);
        val = static_cast<std::int32_t>(
            (static_cast<std::int64_t>(val) * static_cast<std::int64_t>(keep)) / 100);
    }
    return val;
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
    std::int32_t strength = static_cast<std::int32_t>(avg * static_cast<std::int64_t>(creature.health));
    if (applyStunHalf && creature.stunnedOrBlocked)
        strength /= 2;
    return strength;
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
    std::int32_t strength = static_cast<std::int32_t>(avg * static_cast<std::int64_t>(creature.health));
    if (applyStunHalf && creature.stunnedOrBlocked)
        strength /= 2;
    return strength;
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

// ===========================================================================
// 5. PE32 Task Kind 7 Cautious Attack Execution (0x00433CD0..0x0043435F)
// ===========================================================================
namespace {

std::int32_t pe32DistSq3(std::int32_t ax, std::int32_t ay, std::int32_t az,
                         std::int32_t bx, std::int32_t by, std::int32_t bz) noexcept {
    const std::int64_t dx = static_cast<std::int64_t>(ax) - bx;
    const std::int64_t dy = static_cast<std::int64_t>(ay) - by;
    const std::int64_t dz = static_cast<std::int64_t>(az) - bz;
    const std::int64_t d2 = dx * dx + dy * dy + dz * dz;
    if (d2 > std::numeric_limits<std::int32_t>::max())
        return std::numeric_limits<std::int32_t>::max();
    return static_cast<std::int32_t>(d2);
}

std::int32_t pe32FloorSqrt(std::int32_t v) noexcept {
    if (v <= 0)
        return 0;
    return static_cast<std::int32_t>(std::sqrt(static_cast<double>(v)));
}

// Exact 0x005D85D0 (back-step) and 0x005D8610 (forward) 8-way compass tables.
constexpr std::array<std::pair<std::int32_t, std::int32_t>, 8> kPe32DirBack5D85D0{{
    {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}, {0, -1}, {1, -1}, {1, 0}, {1, 1},
}};
constexpr std::array<std::pair<std::int32_t, std::int32_t>, 8> kPe32DirFwd5D8610{{
    {0, -1}, {1, -1}, {1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}, {-1, -1},
}};

} // namespace

Pe32AiKind7Result pe32AiExecuteKind7CautiousAttack(const Pe32AiKind7Input& input) {
    Pe32AiKind7Result out{};
    if (input.members.empty())
        return out;

    // 0x00433D17..0x00433D9F: abort and stop every member if any member exceeds danger threshold.
    bool anyDanger = false;
    for (const auto& m : input.members) {
        if (m.exceedsDanger) {
            anyDanger = true;
            break;
        }
    }
    if (anyDanger) {
        out.abortedByDanger = true;
        out.continued = false;
        out.actions.reserve(input.members.size());
        for (const auto& m : input.members)
            out.actions.push_back({m.slot, Pe32AiKind7ActionKind::stop, 0u});
        return out;
    }

    // 0x00433D9F..0x00433DCC: abort if owner's wizard is in danger.
    if (input.wizardInDanger) {
        out.abortedByWizardDanger = true;
        out.continued = false;
        return out;
    }

    // 0x00433E01..0x00433F2D: compute 3 distance envelopes across friendly members.
    const std::int32_t memberCountPlus1 = static_cast<std::int32_t>(input.members.size()) + 1;
    std::int32_t minAllSq = std::numeric_limits<std::int32_t>::max();
    std::int32_t maxNonWizSq = 0;
    std::int32_t minMeleeSq = std::numeric_limits<std::int32_t>::max();
    std::int32_t maxMeleeSq = 0;
    for (const auto& m : input.members) {
        const std::int32_t dSq = pe32DistSq3(
            m.x, m.y, m.z, input.targetCenterX, input.targetCenterY, input.targetCenterZ);
        if (dSq < minAllSq)
            minAllSq = dSq;
        if (!m.isWizard && dSq > maxNonWizSq)
            maxNonWizSq = dSq;
        if (m.isMeleeUnit) {
            if (dSq < minMeleeSq)
                minMeleeSq = dSq;
            if (dSq > maxMeleeSq)
                maxMeleeSq = dSq;
        }
    }

    // 0x00433F2D..0x00433FBC: exact integer-sqrt formation cohesion & standoff bands.
    const std::int32_t minAll = pe32FloorSqrt(minAllSq);
    const std::int32_t maxNonWiz = pe32FloorSqrt(maxNonWizSq);
    if (maxNonWiz - minAll > memberCountPlus1) {
        const std::int32_t sum = maxNonWiz + minAll;
        out.cohesionMidSq = (sum * sum) / 4;
    } else {
        out.cohesionMidSq = 0;
    }
    if (maxNonWizSq > 0) {
        const std::int32_t wStand = maxNonWiz + 3;
        out.wizardStandOffSq = wStand * wStand;
    } else {
        out.wizardStandOffSq = 0;
    }
    if (minMeleeSq < std::numeric_limits<std::int32_t>::max()) {
        const std::int32_t minMelee = pe32FloorSqrt(minMeleeSq);
        const std::int32_t maxMelee = pe32FloorSqrt(maxMeleeSq);
        if (maxMelee - minMelee > memberCountPlus1) {
            const std::int32_t sum = maxMelee + minMelee;
            out.meleeHoldSq = (sum * sum) / 4;
        } else {
            out.meleeHoldSq = 0;
        }
    }

    // 0x00433FC4..0x00433FE3: arrived within 3 tiles and no enemies remain -> complete.
    if (minAllSq <= 9 && input.enemies.empty()) {
        out.abortedByArrival = true;
        out.continued = false;
        return out;
    }

    // 0x00433FE8..0x0043434B: coordinated target allocation & formation hold execution.
    std::vector<std::int64_t> assignedThreat(input.enemies.size(), 0);
    out.actions.reserve(input.members.size());
    for (const auto& m : input.members) {
        if (m.dirty)
            continue;
        if (!m.isWizard && m.isBusy)
            continue;

        std::int64_t bestPriority = std::numeric_limits<std::int64_t>::min();
        std::size_t bestEnemyIdx = input.enemies.size();
        for (std::size_t ei = 0; ei < input.enemies.size(); ++ei) {
            const auto& e = input.enemies[ei];
            const std::int64_t hp = std::max<std::int64_t>(1, e.health);
            const std::int64_t hpSq = hp * hp;
            const std::int64_t num =
                static_cast<std::int64_t>(e.combatValue) * 1000 - assignedThreat[ei] * 1000;
            std::int64_t prio = num / hpSq;

            // 0x004340D1..0x004340EC: living attacker vs undead enemy halves priority.
            if (!m.isUndead && e.isUndead)
                prio /= 2;
            // 0x004340EE..0x00434128: enemy wizard x4 (x2 more if attacker has ranged attack).
            if (e.isWizard) {
                prio *= 4;
                if (!m.isBusy && m.hasRangedAttack)
                    prio *= 2;
            }
            // 0x00434128..0x00434184: enemy targeting our units (x4 if our wizard, x2 if ranged).
            if (e.targetOwnedByUs) {
                if (e.targetIsWizard)
                    prio *= 4;
                if (e.targetIsRanged)
                    prio *= 2;
            }

            if (prio > bestPriority) {
                bestPriority = prio;
                bestEnemyIdx = ei;
            }
        }

        const std::int32_t dSq = pe32DistSq3(
            m.x, m.y, m.z, input.targetCenterX, input.targetCenterY, input.targetCenterZ);
        if (bestEnemyIdx < input.enemies.size()) {
            // 0x0043422F..0x0043429F: attack unless melee cohesion or wizard standoff requires hold.
            if (m.isMeleeUnit && dSq < out.meleeHoldSq) {
                out.actions.push_back({m.slot, Pe32AiKind7ActionKind::stop, 0u});
            } else if (m.isWizard && dSq < out.wizardStandOffSq) {
                out.actions.push_back({m.slot, Pe32AiKind7ActionKind::stop, 0u});
            } else {
                assignedThreat[bestEnemyIdx] += std::max<std::int32_t>(0, m.combatValue);
                out.actions.push_back(
                    {m.slot, Pe32AiKind7ActionKind::attack, input.enemies[bestEnemyIdx].slot});
            }
        } else {
            // 0x004342A4..0x0043432F: advance cautiously unless cohesion/wizard standoff holds.
            if (dSq < out.cohesionMidSq) {
                out.actions.push_back({m.slot, Pe32AiKind7ActionKind::stop, 0u});
            } else if (m.isWizard && dSq < out.wizardStandOffSq && dSq > 25) {
                out.actions.push_back({m.slot, Pe32AiKind7ActionKind::stop, 0u});
            } else {
                out.actions.push_back({m.slot, Pe32AiKind7ActionKind::advance, 0u});
            }
        }
    }
    out.continued = true;
    return out;
}

// ===========================================================================
// 6. PE32 Brain1 Tactical Spell-Aiming Helpers (0x00414180, 0x00413940, 0x00412630)
// ===========================================================================
Pe32AiChokepointResult pe32AiFindChokepointAlongPath(
    const std::vector<Pe32AiGridCell>& path,
    Pe32AiGridCell anchor,
    std::int32_t minDistFromAnchor,
    std::int32_t maxSearchWidth,
    const Pe32AiStepPassableFn& stepPassable,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles) {
    Pe32AiChokepointResult out{};
    if (path.size() < 2u || !stepPassable)
        return out;

    const std::int64_t minDistSq =
        static_cast<std::int64_t>(std::max<std::int32_t>(0, minDistFromAnchor)) *
        static_cast<std::int64_t>(std::max<std::int32_t>(0, minDistFromAnchor));
    std::int32_t bestWidth = std::max<std::int32_t>(2, maxSearchWidth);

    auto sgn = [](std::int32_t v) noexcept -> std::int32_t {
        return (v > 0) ? 1 : ((v < 0) ? -1 : 0);
    };
    auto wrapCoord = [](std::int32_t v, std::int32_t span) noexcept -> std::int32_t {
        if (span <= 0)
            return v;
        std::int32_t m = v % span;
        return m < 0 ? (m + span) : m;
    };

    for (std::size_t i = 0; i + 1u < path.size(); ++i) {
        const auto cur = path[i];
        const auto nxt = path[i + 1u];
        const std::int64_t dSq = pe32DistSq3(cur.x, cur.y, cur.z, anchor.x, anchor.y, anchor.z);
        if (dSq < minDistSq)
            break;

        const std::int32_t dx = sgn(nxt.x - cur.x);
        const std::int32_t dy = sgn(nxt.y - cur.y);
        if (dx == 0 && dy == 0)
            continue;

        // Exact 0x00414180 perpendicular corridor cross-section scan:
        // Ray 1 = (-dy, +dx), Ray 2 = (+dy, -dx), probing dz in {+1, 0, -1}
        // with toroidal XY wrap across map seams (0x004145e5 G06).
        std::int32_t width = 1;
        auto walkRay = [&](std::int32_t rx, std::int32_t ry) {
            std::int32_t cx = cur.x;
            std::int32_t cy = cur.y;
            std::int32_t cz = cur.z;
            while (width < bestWidth) {
                const std::int32_t tx = wrapCoord(cx + rx, mapWidthTiles);
                const std::int32_t ty = wrapCoord(cy + ry, mapHeightTiles);
                bool stepped = false;
                for (std::int32_t dz : {1, 0, -1}) {
                    if (stepPassable(cx, cy, cz, tx, ty, cz + dz)) {
                        cx = tx;
                        cy = ty;
                        cz += dz;
                        ++width;
                        stepped = true;
                        break;
                    }
                }
                if (!stepped)
                    break;
            }
        };
        walkRay(-dy, dx);
        walkRay(dy, -dx);

        if (width < bestWidth) {
            out.found = true;
            out.cell = cur;
            out.corridorWidth = width;
            bestWidth = width;
        }
    }
    return out;
}

std::vector<Pe32AiUnitCluster> pe32AiClusterOwnerUnits(
    const std::vector<Pe32AiClusterUnit>& units,
    const Pe32AiPairReachableFn& pairReachable,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles,
    const Pe32AiRegionMidpointFn& regionMidpoint) {
    std::vector<Pe32AiUnitCluster> clusters;
    clusters.reserve(units.size());
    for (const auto& u : units) {
        Pe32AiUnitCluster c;
        c.centroid = {u.x, u.y, u.z};
        c.spread = 0;
        c.canFly = u.canFly;
        c.totalWeight = u.weight;
        c.region = u.region;
        c.members.push_back(u.slot);
        clusters.push_back(std::move(c));
    }

    auto clusterDistSq = [&](const Pe32AiGridCell& a, const Pe32AiGridCell& b) -> std::int32_t {
        if (mapWidthTiles > 0 || mapHeightTiles > 0) {
            // Exact Chaos.exe 0x0040a6b0: toroidal XY + (dz^2 / 4).
            std::int32_t dx = std::abs(a.x - b.x);
            std::int32_t dy = std::abs(a.y - b.y);
            if (mapWidthTiles > 0 && dx > mapWidthTiles / 2)
                dx = mapWidthTiles - dx;
            if (mapHeightTiles > 0 && dy > mapHeightTiles / 2)
                dy = mapHeightTiles - dy;
            const std::int32_t dz = a.z - b.z;
            return dx * dx + dy * dy + (dz * dz) / 4;
        }
        return pe32DistSq3(a.x, a.y, a.z, b.x, b.y, b.z);
    };

    // Exact 0x00413940..0x00413E56 greedy agglomerative merging while min metric <= 100.
    while (clusters.size() > 1u) {
        std::int32_t bestMetric = std::numeric_limits<std::int32_t>::max();
        std::size_t bestI = clusters.size();
        std::size_t bestJ = clusters.size();
        std::int32_t bestMidRegion = -1;
        for (std::size_t i = 0; i < clusters.size(); ++i) {
            for (std::size_t j = i + 1u; j < clusters.size(); ++j) {
                if (clusters[i].canFly != clusters[j].canFly)
                    continue;
                const std::int32_t dSq =
                    clusterDistSq(clusters[i].centroid, clusters[j].centroid);
                const std::int32_t metric =
                    dSq + (clusters[i].spread + clusters[j].spread) / 2;
                if (metric >= bestMetric)
                    continue;
                std::int32_t midReg = -1;
                // G05 (0x00413c6e): regional midpoint (0x542810) when both regions valid;
                // line reachability (0x4f4ba0) when either region == -1.
                if (clusters[i].region != -1 && clusters[j].region != -1 && regionMidpoint) {
                    midReg = regionMidpoint(clusters[i].region, clusters[j].region);
                    if (midReg < 0)
                        continue;
                } else if (pairReachable &&
                           !pairReachable(clusters[i].centroid, clusters[j].centroid,
                                          clusters[i].canFly)) {
                    continue;
                }
                bestMetric = metric;
                bestI = i;
                bestJ = j;
                bestMidRegion = midReg;
            }
        }
        if (bestI >= clusters.size() || bestMetric > kPe32AiClusterMaxMetric)
            break;

        auto& a = clusters[bestI];
        const auto& b = clusters[bestJ];
        a.centroid.x = (a.centroid.x + b.centroid.x) / 2;
        a.centroid.y = (a.centroid.y + b.centroid.y) / 2;
        a.centroid.z = (a.centroid.z + b.centroid.z) / 2;
        a.spread = bestMetric;
        a.totalWeight += b.totalWeight;
        a.region = bestMidRegion;
        a.members.insert(a.members.end(), b.members.begin(), b.members.end());
        clusters.erase(clusters.begin() + static_cast<std::ptrdiff_t>(bestJ));
    }
    return clusters;
}

std::int32_t pe32AiCompassDirection8(std::int32_t dx, std::int32_t dy) noexcept {
    // Exact 0x004EACC0: atan2(dx, -dy) mapped into [0, 7] matching 0x005D8610.
    if (dx == 0 && dy == 0)
        return 0;
    constexpr double kTwoPi = 6.28318530717958647692;
    constexpr double kFourOverPi = 8.0 / kTwoPi;
    double angle = std::atan2(static_cast<double>(dx), static_cast<double>(-dy));
    if (angle < 0.0)
        angle += kTwoPi;
    const std::int32_t dir =
        static_cast<std::int32_t>(std::floor(angle * kFourOverPi + 0.5)) & 7;
    return dir;
}

std::vector<std::uint32_t> pe32AiCollectSlothConeTargets(
    Pe32AiGridCell casterPos,
    Pe32AiGridCell aimPos,
    std::int32_t radiusTiles,
    const std::vector<Pe32AiSlothCandidate>& candidates,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles) {
    std::vector<std::uint32_t> hits;
    if (candidates.empty() || radiusTiles <= 0)
        return hits;

    const auto torusDelta = [](std::int32_t to, std::int32_t from,
                               std::int32_t span) noexcept -> std::int32_t {
        std::int32_t d = to - from;
        if (span > 0) {
            d %= span;
            if (d > span / 2)
                d -= span;
            else if (d < -(span / 2))
                d += span;
        }
        return d;
    };
    const auto wrapCoord = [](std::int32_t v, std::int32_t span) noexcept -> std::int32_t {
        if (span <= 0)
            return v;
        std::int32_t r = v % span;
        return r < 0 ? r + span : r;
    };

    // 0x0041263F..0x004126E6: toroidal direction from caster to aim; shift cone apex
    // 1 tile back along 0x005D85D0[dir] so creatures at aimPos sit squarely inside.
    const std::int32_t dx = torusDelta(aimPos.x, casterPos.x, mapWidthTiles);
    const std::int32_t dy = torusDelta(aimPos.y, casterPos.y, mapHeightTiles);
    const std::int32_t dir = pe32AiCompassDirection8(dx, dy);
    std::int32_t apexX = wrapCoord(aimPos.x, mapWidthTiles);
    std::int32_t apexY = wrapCoord(aimPos.y, mapHeightTiles);
    const std::int32_t apexZ = aimPos.z;
    if (dx != 0 || dy != 0) {
        apexX = wrapCoord(apexX + kPe32DirBack5D85D0[static_cast<std::size_t>(dir)].first,
                          mapWidthTiles);
        apexY = wrapCoord(apexY + kPe32DirBack5D85D0[static_cast<std::size_t>(dir)].second,
                          mapHeightTiles);
    }

    const std::int64_t radiusSq =
        static_cast<std::int64_t>(radiusTiles) * static_cast<std::int64_t>(radiusTiles);
    const std::int64_t fwdX =
        static_cast<std::int64_t>(kPe32DirFwd5D8610[static_cast<std::size_t>(dir)].first) * 32;
    const std::int64_t fwdY =
        static_cast<std::int64_t>(kPe32DirFwd5D8610[static_cast<std::size_t>(dir)].second) * 32;
    const std::int64_t fwdLenSq = fwdX * fwdX + fwdY * fwdY;

    // 0x0041272F..0x004128B8: radius check, !alreadySlowed, !atApex, and +-60 deg 3D cone test
    // using toroidal 0x0040f7a0/0x0040fb00 XY deltas when map dimensions are supplied.
    for (const auto& c : candidates) {
        if (c.alreadySlowed)
            continue;
        const std::int32_t cdx = torusDelta(c.x, apexX, mapWidthTiles);
        const std::int32_t cdy = torusDelta(c.y, apexY, mapHeightTiles);
        const std::int32_t cdz = c.z - apexZ;
        if (cdx == 0 && cdy == 0 && cdz == 0)
            continue;
        const std::int64_t dSqTiles =
            static_cast<std::int64_t>(cdx) * cdx +
            static_cast<std::int64_t>(cdy) * cdy +
            static_cast<std::int64_t>(cdz) * cdz;
        if (dSqTiles > radiusSq)
            continue;

        const std::int64_t fx = static_cast<std::int64_t>(cdx) * 32;
        const std::int64_t fy = static_cast<std::int64_t>(cdy) * 32;
        const std::int64_t fz = static_cast<std::int64_t>(cdz) * 16;
        const std::int64_t dot = fx * fwdX + fy * fwdY;
        if (dot < 0)
            continue;
        const std::int64_t vecLenSq = fx * fx + fy * fy + fz * fz;
        // Exact 0x004128AD: (dot^2 << 2) >= vecLenSq * fwdLenSq  <=>  cos(theta) >= 0.5 (+-60 deg)
        if (4 * dot * dot >= vecLenSq * fwdLenSq)
            hits.push_back(c.slot);
    }
    return hits;
}

// ===========================================================================
// 7. PE32 AI Wizard Talisman/Spellbook Loadout Scorer & Trial Optimizer
//    (0x00579D30, 0x00579F70 / 0x00579F86, CreatureDef +0x595 @ 0x005047F1)
// ===========================================================================
std::uint32_t pe32ParseAiCreatureCategory(std::string_view value) noexcept {
    std::uint32_t mask = 0u;
    std::size_t pos = 0u;
    while (pos < value.size()) {
        const std::size_t comma = value.find(',', pos);
        std::string_view tok = (comma == std::string_view::npos)
            ? value.substr(pos)
            : value.substr(pos, comma - pos);
        pos = (comma == std::string_view::npos) ? value.size() : (comma + 1u);

        // Exact 0x00504838..0x00504861: strip '=...' suffix and leading/trailing whitespace.
        if (const std::size_t eq = tok.find('='); eq != std::string_view::npos)
            tok = tok.substr(0u, eq);
        while (!tok.empty() && (tok.front() == ' ' || tok.front() == '\t' ||
                                tok.front() == '\r' || tok.front() == '\n'))
            tok.remove_prefix(1u);
        while (!tok.empty() && (tok.back() == ' ' || tok.back() == '\t' ||
                                tok.back() == '\r' || tok.back() == '\n'))
            tok.remove_suffix(1u);

        const auto eqNoCase = [](std::string_view a, std::string_view b) noexcept {
            if (a.size() != b.size())
                return false;
            for (std::size_t i = 0u; i < a.size(); ++i) {
                char ca = a[i];
                char cb = b[i];
                if (ca >= 'a' && ca <= 'z')
                    ca = static_cast<char>(ca - 'a' + 'A');
                if (cb >= 'a' && cb <= 'z')
                    cb = static_cast<char>(cb - 'a' + 'A');
                if (ca != cb)
                    return false;
            }
            return true;
        };
        if (eqNoCase(tok, "SCOUT"))
            mask |= kPe32AiCreatureRoleScout;
        else if (eqNoCase(tok, "ATTACKER"))
            mask |= kPe32AiCreatureRoleAttacker;
        else if (eqNoCase(tok, "DEFENDER"))
            mask |= kPe32AiCreatureRoleDefender;
    }
    return mask;
}

std::int32_t pe32ScoreAiWizardLoadout(
    const std::vector<std::uint8_t>& spells,
    const std::vector<std::int32_t>& ownedItems,
    std::uint32_t maxMana,
    const Pe32AiLoadoutCatalog& catalog,
    const std::function<std::uint32_t()>& rngNext) {
    // Exact 0x00579F78: if (spellCount < 1) return 0;
    const std::int32_t spellCount = static_cast<std::int32_t>(spells.size());
    if (spellCount < 1)
        return 0;

    constexpr std::uint32_t kInfCost = 0x7fffffffu;
    std::int32_t summonCount = 0;
    std::uint32_t summonMaxCost = 0u;
    std::uint32_t summonMinCost = kInfCost;
    std::int32_t flyingCount = 0;
    std::int32_t rangedCount = 0;
    std::int32_t scoutCount = 0;
    std::int32_t defenderCount = 0;
    std::int32_t attackerCount = 0;

    std::int32_t powerupCount = 0;
    std::uint32_t powerupMaxCost = 0u;
    std::uint32_t powerupMinCost = kInfCost;

    std::int32_t attackSpellCount = 0;
    std::uint32_t attackMaxCost = 0u;
    std::uint32_t attackMinCost = kInfCost;

    std::int32_t otherSpellCount = 0;
    std::uint32_t otherMaxCost = 0u;
    std::uint32_t otherMinCost = kInfCost;

    std::int32_t totemCount = 0;
    std::int32_t castableCount = 0;

    bool hasSpyingEye = false;        // spell 0x16 (22)
    bool hasInvisibility = false;     // spell 0x55 (85)
    bool hasGhost = false;            // spell 0x0D (13)
    bool hasCure = false;             // spell 0x29 (41)
    bool hasGorgonStare = false;      // spell 0x2E (46)
    bool hasHighDamageAttack = false; // attack spell with Damage >= SPELL[46].Data1
    bool hasBury = false;             // spell 0x26 (38)

    // Exact 0x0057A005..0x0057A224 per-spell classification loop.
    for (std::uint8_t sp : spells) {
        if (sp >= catalog.spells.size())
            continue;
        const auto& sinfo = catalog.spells[sp];
        const std::uint32_t cost = sinfo.manaCost;
        // Exact 0x0057A02E: cmp maxMana, cost; jbe skip (strictly cost < maxMana).
        if (maxMana <= cost)
            continue;
        ++castableCount;

        if (sp <= 0x17u && sp != 0x16u) {
            // Standard creature summon (0..23 except 22 Spying Eye).
            ++summonCount;
            if (cost > summonMaxCost)
                summonMaxCost = cost;
            if (cost < summonMinCost)
                summonMinCost = cost;
            const auto& cinfo = catalog.creatures[sp];
            if (cinfo.canFly)
                ++flyingCount;
            if (cinfo.hasRanged)
                ++rangedCount;
            if ((cinfo.roleFlags & kPe32AiCreatureRoleScout) != 0u)
                ++scoutCount;
            if ((cinfo.roleFlags & kPe32AiCreatureRoleDefender) != 0u)
                ++defenderCount;
            if ((cinfo.roleFlags & kPe32AiCreatureRoleAttacker) != 0u)
                ++attackerCount;
            if (sp == 0x0Du)
                hasGhost = true;
        } else if (sp == 0x56u || sp == 0x36u || sp == 0x34u) {
            // Special summons: 86 Illusion, 54 Subversion, 52 Raise Dead.
            ++summonCount;
            if (cost > summonMaxCost)
                summonMaxCost = cost;
            if (cost < summonMinCost)
                summonMinCost = cost;
            if (sp == 0x34u)
                ++rangedCount;
        } else if (sinfo.aiDefensivePowerUp || sinfo.aiOffensivePowerUp) {
            // Power-up spells (SpellDef +0x299 or +0x295).
            ++powerupCount;
            if (cost > powerupMaxCost)
                powerupMaxCost = cost;
            if (cost < powerupMinCost)
                powerupMinCost = cost;
        } else if (sp == 0x49u || sp == 0x47u || sp == 0x48u ||
                   sp == 0x57u || sp == 0x3Au || sp == 0x3Eu) {
            // Direct attack spells: 73 Magic Sphere, 71 Fireball, 72 Lightning,
            // 87 Chain Lightning, 58 Fire, 62 Super Fireball.
            ++attackSpellCount;
            if (cost > attackMaxCost)
                attackMaxCost = cost;
            if (cost < attackMinCost)
                attackMinCost = cost;
            if (sinfo.damage >= catalog.gorgonShatterDamageThreshold)
                hasHighDamageAttack = true;
        } else {
            // Utility / totem / other spells (including 22 Spying Eye).
            ++otherSpellCount;
            if (cost > otherMaxCost)
                otherMaxCost = cost;
            if (cost < otherMinCost)
                otherMinCost = cost;
            if (sp == 0x45u || sp == 0x46u || sp == 0x5Bu)
                ++totemCount;
            else if (sp == 0x16u)
                hasSpyingEye = true;
            else if (sp == 0x55u)
                hasInvisibility = true;
            else if (sp == 0x29u)
                hasCure = true;
            else if (sp == 0x2Eu)
                hasGorgonStare = true;
            else if (sp == 0x26u)
                hasBury = true;
        }
    }

    // Exact 0x0057A22A..0x0057A29B owned-ingredient flag table (0x0057A4F4 / 0x0057A510).
    bool itemFlagAntiAir = false;    // bl: items 2 (Tincal), 13 (Valerian)
    bool itemFlagIron = false;       // [esp+0x78]: item 18 (Iron)
    bool itemFlagHemlock = false;    // [esp+0x6c]: item 7 (Hemlock)
    bool itemFlagGalactides = false; // [esp+0x15] & [esp+0x14]: item 10 (Galactides)
    bool itemFlagBlueZircon = false; // [esp+0x13]: item 12 (Blue Zircon)
    bool itemFlagBuryTarget = false; // [esp+0x68]: items 1, 4, 9, 10, 19, 20

    for (std::int32_t item : ownedItems) {
        switch (item) {
        case 1:
        case 4:
        case 9:
        case 19:
        case 20:
            itemFlagBuryTarget = true;
            break;
        case 2:
        case 13:
            itemFlagAntiAir = true;
            break;
        case 7:
            itemFlagHemlock = true;
            break;
        case 10:
            itemFlagGalactides = true;
            itemFlagBuryTarget = true;
            break;
        case 12:
            itemFlagBlueZircon = true;
            break;
        case 18:
            itemFlagIron = true;
            break;
        default:
            break;
        }
    }

    // Exact 0x0057A29D..0x0057A2C6: R250 jitter [0..49] + castable ratio * 100.
    std::int32_t score = 0;
    if (rngNext) {
        const std::int32_t raw = static_cast<std::int32_t>(rngNext() & 0x7fffffffu);
        score = raw % 50;
    }
    score += (castableCount * 100) / spellCount;

    // Exact 0x0057A2C6..0x0057A31B: mana cost spread bonuses.
    if (summonMinCost != kInfCost)
        score += static_cast<std::int32_t>(summonMaxCost - summonMinCost) / 2;
    if (powerupMinCost != kInfCost)
        score += static_cast<std::int32_t>(powerupMaxCost - powerupMinCost);
    if (attackMinCost != kInfCost)
        score += static_cast<std::int32_t>(attackMaxCost - attackMinCost);
    if (otherMinCost != kInfCost)
        score += static_cast<std::int32_t>(otherMaxCost - otherMinCost);

    // Exact 0x0057A31D..0x0057A3A0: category balance vs summonCount.
    const std::int32_t halfSpells = spellCount / 2;
    const std::int32_t halfSpellsSq = halfSpells * halfSpells;
    if (powerupCount + summonCount > 1 && halfSpellsSq > 0)
        score += (powerupCount * summonCount * 100) / halfSpellsSq;
    if (attackSpellCount + summonCount > 1 && halfSpellsSq > 0)
        score += (attackSpellCount * summonCount * 100) / halfSpellsSq;
    if (otherSpellCount + summonCount > 1 && halfSpellsSq > 0)
        score += (otherSpellCount * summonCount * 100) / halfSpellsSq;

    // Exact 0x0057A3A2..0x0057A449: flying & ranged summon balance.
    if (summonCount > 1) {
        const std::int32_t halfSummons = summonCount / 2;
        const std::int32_t halfSummonsSq = halfSummons * halfSummons;
        if (itemFlagAntiAir) {
            score += ((summonCount - flyingCount) * flyingCount * 100) / halfSummonsSq;
        } else {
            score += (flyingCount * 100) / summonCount;
        }

        if (itemFlagIron && !itemFlagHemlock) {
            score += ((summonCount - rangedCount) * 100) / summonCount;
        } else if (!itemFlagIron && itemFlagHemlock) {
            score += (rangedCount * 100) / summonCount;
        } else {
            score += ((summonCount - rangedCount) * rangedCount * 100) / halfSummonsSq;
        }
    }

    // Exact 0x0057A44B..0x0057A479: role & totem presence bonuses (+10 each).
    if (scoutCount != 0)
        score += 10;
    if (defenderCount != 0)
        score += 10;
    if (attackerCount != 0)
        score += 10;
    if (totemCount != 0)
        score += 10;

    // Exact 0x0057A47A..0x0057A4E8: synergy & counter adjustments.
    if (hasSpyingEye && (itemFlagBlueZircon || itemFlagGalactides))
        score += 10;
    if (itemFlagGalactides && (hasInvisibility || hasGhost))
        score -= 10;
    if (itemFlagHemlock && !hasCure)
        score -= 10;
    if (hasGorgonStare && hasHighDamageAttack)
        score += 20;
    if (itemFlagBuryTarget && hasBury)
        score += 15;

    return score;
}

Pe32AiLoadoutTrialResult pe32RunAiWizardLoadoutTrial(
    const std::vector<std::int32_t>& ownedItems,
    std::array<std::uint32_t, 3> talismanCounts,
    std::uint32_t maxMana,
    const Pe32AiLoadoutCatalog& catalog,
    const std::function<std::uint32_t()>& rngNext) {
    Pe32AiLoadoutTrialResult out;
    // Exact 0x00579DC5..0x00579DD6: copy up to 25 owned items (stop on -1).
    std::vector<std::int32_t> shuffledItems;
    shuffledItems.reserve(std::min(ownedItems.size(), kPe32AiLoadoutMaxOwnedItems));
    for (std::int32_t item : ownedItems) {
        if (item == -1 || shuffledItems.size() >= kPe32AiLoadoutMaxOwnedItems)
            break;
        shuffledItems.push_back(item);
    }
    const std::int32_t numItems = static_cast<std::int32_t>(shuffledItems.size());

    // Exact 0x00579DE0..0x00579E0C: in-place R250 shuffle over [0..numItems-1].
    if (numItems > 0 && rngNext) {
        for (std::int32_t i = 0; i < numItems; ++i) {
            const std::int32_t j =
                static_cast<std::int32_t>(rngNext() & 0x7fffffffu) % numItems;
            std::swap(shuffledItems[static_cast<std::size_t>(i)],
                      shuffledItems[static_cast<std::size_t>(j)]);
        }
    }

    // Exact 0x00579E0E..0x00579E66: build [0]*law + [1]*neutral + [2]*chaos.
    std::vector<std::uint8_t> aligns;
    const std::size_t totalTalismans =
        static_cast<std::size_t>(talismanCounts[0]) +
        static_cast<std::size_t>(talismanCounts[1]) +
        static_cast<std::size_t>(talismanCounts[2]);
    aligns.reserve(totalTalismans);
    for (std::uint8_t a = 0u; a < 3u; ++a) {
        for (std::uint32_t c = 0u; c < talismanCounts[a]; ++c)
            aligns.push_back(a);
    }
    const std::int32_t numAligns = static_cast<std::int32_t>(aligns.size());

    // Exact 0x00579E68..0x00579E91: in-place R250 shuffle over [0..numAligns-1].
    if (numAligns > 0 && rngNext) {
        for (std::int32_t i = 0; i < numAligns; ++i) {
            const std::int32_t j =
                static_cast<std::int32_t>(rngNext() & 0x7fffffffu) % numAligns;
            std::swap(aligns[static_cast<std::size_t>(i)],
                      aligns[static_cast<std::size_t>(j)]);
        }
    }

    // Exact 0x00579E97..0x00579EC8: pair min(numItems, numAligns) via recipes[item][align].
    const std::size_t count = static_cast<std::size_t>(std::min(numItems, numAligns));
    out.spells.reserve(count);
    out.pairings.reserve(count);
    for (std::size_t k = 0u; k < count; ++k) {
        const std::int32_t item = shuffledItems[k];
        const std::uint8_t align = aligns[k];
        std::uint8_t spell = 0u;
        if (item >= 0 && static_cast<std::size_t>(item) < catalog.recipes.size() &&
            align < 3u) {
            spell = catalog.recipes[static_cast<std::size_t>(item)][align];
        }
        out.spells.push_back(spell);
        out.pairings.emplace_back(item, align);
    }

    // Exact 0x00579EEC: score against unshuffled ownedItems (0x65BC16) and maxMana.
    std::vector<std::int32_t> unshuffledPrefix;
    unshuffledPrefix.reserve(static_cast<std::size_t>(numItems));
    for (std::int32_t i = 0; i < numItems; ++i)
        unshuffledPrefix.push_back(ownedItems[static_cast<std::size_t>(i)]);
    out.score = pe32ScoreAiWizardLoadout(out.spells, unshuffledPrefix, maxMana,
                                         catalog, rngNext);
    return out;
}

Pe32AiLoadoutTrialResult pe32OptimizeAiWizardLoadout(
    const std::vector<std::int32_t>& ownedItems,
    std::array<std::uint32_t, 3> talismanCounts,
    std::uint32_t maxMana,
    const Pe32AiLoadoutCatalog& catalog,
    std::uint32_t trials,
    const std::function<std::uint32_t()>& rngNext) {
    Pe32AiLoadoutTrialResult best;
    best.score = std::numeric_limits<std::int32_t>::min();
    bool hasBest = false;
    for (std::uint32_t t = 0u; t < trials; ++t) {
        auto candidate = pe32RunAiWizardLoadoutTrial(ownedItems, talismanCounts,
                                                     maxMana, catalog, rngNext);
        // Exact 0x00579EF5: cmp eax, [bestScore]; jle skip (strictly greater).
        if (!hasBest || candidate.score > best.score) {
            best = std::move(candidate);
            hasBest = true;
        }
    }
    if (!hasBest)
        best.score = 0;
    return best;
}

Pe32WizardStartSelection pe32SelectWizardStartPos(
    const std::vector<Pe32WizardStartAnchor>& anchors,
    std::int32_t requestedMode,
    std::int32_t argOwner,
    const std::vector<Pe32AiGridCell>& activeWizards,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles,
    const std::function<std::uint32_t()>& rngNext) {
    Pe32WizardStartSelection out{};
    const std::int32_t halfW = mapWidthTiles / 2;
    const std::int32_t halfH = mapHeightTiles / 2;

    auto torusAbsDelta = [](std::int32_t a, std::int32_t b, std::int32_t span) -> std::int32_t {
        std::int32_t d = a - b;
        if (d < 0)
            d = -d;
        if (span > 0 && d > span / 2)
            d = span - d;
        return d;
    };

    for (int pass = 0; pass < 2; ++pass) {
        const bool relaxed = (pass == 1);
        struct Candidate {
            std::size_t index = 0u;
            std::int32_t cumWeight = 0;
        };
        std::vector<Candidate> candidates;
        std::int32_t totalWeight = 0;

        for (std::size_t i = 0; i < anchors.size(); ++i) {
            const auto& a = anchors[i];
            // G01 (0x004f0af2): skip occupied anchor cell.
            if (a.occupied)
                continue;
            // G02 (0x004f0b1c): match mode.
            if (a.mode != requestedMode)
                continue;
            // G03 (0x004f0b3b / 0x004f0b53): per-owner filter.
            if (requestedMode == 2) {
                if (argOwner != -1 && a.owner != argOwner)
                    continue;
            } else {
                if (argOwner != -1)
                    continue;
            }
            // G04 (0x004f0b6b): pass-1 non-enemy proximity exclusion against active wizards.
            if (requestedMode != 2 && !relaxed && !activeWizards.empty() &&
                halfW > 0 && halfH > 0) {
                bool tooClose = false;
                for (const auto& w : activeWizards) {
                    const std::int32_t dx = torusAbsDelta(a.x, w.x, mapWidthTiles);
                    const std::int32_t dy = torusAbsDelta(a.y, w.y, mapHeightTiles);
                    if (dx < halfW && dy < halfH) {
                        tooClose = true;
                        break;
                    }
                }
                if (tooClose)
                    continue;
            }
            // G06 guaranteed arm: chance == 100 returns immediately with 0 RNG draws.
            if (a.chance == 100) {
                out.found = true;
                out.usedRelaxedPass = relaxed;
                out.anchorIndex = i;
                out.x = a.x;
                out.y = a.y;
                out.z = a.z;
                out.rngDraws = 0u;
                return out;
            }
            if (a.chance > 0)
                totalWeight += a.chance;
            candidates.push_back({i, totalWeight});
        }

        // G05 (0x004f0cbf): retry with relaxedPass if pass-1 found 0 candidates.
        if (candidates.empty())
            continue;

        std::size_t chosenIdx = candidates.front().index;
        if (totalWeight > 0) {
            const std::uint32_t raw = rngNext ? rngNext() : 0u;
            out.rngDraws = 1u;
            const std::int32_t r = static_cast<std::int32_t>(
                (raw & 0x7fffffffu) % static_cast<std::uint32_t>(totalWeight));
            for (const auto& c : candidates) {
                if (r < c.cumWeight) {
                    chosenIdx = c.index;
                    break;
                }
            }
        }
        out.found = true;
        out.usedRelaxedPass = relaxed;
        out.anchorIndex = chosenIdx;
        out.x = anchors[chosenIdx].x;
        out.y = anchors[chosenIdx].y;
        out.z = anchors[chosenIdx].z;
        return out;
    }

    return out;
}

Pe32BattleWizardDeployPlan pe32PlanBattleWizardDeployment(
    const Pe32BattleWizardDeployInput& in) {
    Pe32BattleWizardDeployPlan out{};
    out.effectiveWizardName = in.loadedWizardName;
    // G04 (0x00470613): Tutorial mode (4) overrides wizard name from 0x5da100 if strlen < 0x46.
    if (in.gameMode == 4 && in.overrideWizardName.size() < 0x46u)
        out.effectiveWizardName = in.overrideWizardName;

    // Count active armies and find first campaign unassigned army (G05: 0x004706ac).
    for (std::size_t i = 0u; i < 8u; ++i) {
        if (in.armyActive[i]) {
            ++out.activeArmyCount;
            if (out.firstUnassignedArmyIndex == -1 && in.armyControlCode[i] == -1)
                out.firstUnassignedArmyIndex = static_cast<std::int32_t>(i);
        }
    }

    // G06 (0x004706fe): Demo/AI-duel mode (0x6e1f0c == 1) initializes Cornelius + CelticWizard @ 200 mana.
    if (in.demoOrStressMode == 1) {
        out.isDemoAiDuel = true;
        out.demoWizardA = in.overrideWizardName;
        out.demoWizardB = "CelticWizard";
        out.effectiveQbMana = 200;
    } else {
        // G08 (0x004708dd): Stress-test mode (0x6e1f0c > 1) forces g_qbMana = 10000 (0x2710).
        out.effectiveQbMana = (in.demoOrStressMode > 1) ? 10000 : in.configuredQbMana;
    }

    // G07 (0x0047089d): QuickBattle PoP cap = min(mapPoPs, g_placesOfPower).
    out.effectivePopCap = std::min(in.mapPoPCount, in.qbPlacesOfPower);
    out.withinPopCap = (out.activeArmyCount <= out.effectivePopCap);
    return out;
}

// ===========================================================================
// 10. PE32 Effect::SpawnScriptedWizard (0x0048F930, EffectType 0x40, GAP-512B-36)
// ===========================================================================

Pe32ScriptedWizardResult pe32SpawnScriptedWizard(
    const Pe32ScriptedWizardInput& in,
    const Pe32ScriptedWizardCallbacks& cb) {
    Pe32ScriptedWizardResult out{};

    // G01 (0x0048F96A..0x0048F992): validate deployment event index [0, scriptEventCount) & non-null event.
    if (in.eventIndex < 0 || in.eventIndex >= in.scriptEventCount ||
        !cb.resolveEventCharacterName) {
        out.failure = Pe32ScriptedWizardFailure::InvalidEventIndex;
        return out;
    }
    const auto charNameOpt = cb.resolveEventCharacterName(in.eventIndex);
    if (!charNameOpt) {
        out.failure = Pe32ScriptedWizardFailure::InvalidEventIndex;
        return out;
    }
    const std::string& characterName = *charNameOpt;

    // G02 (0x0048F9E2..0x0048FA6C): probe slots 1..9 matching [GENERAL] Name against event characterName.
    std::int32_t slot = 1;
    for (; slot < 10; ++slot) {
        ++out.slotsProbed;
        const std::string probePath =
            "wizards/" + in.wizardPrefix + std::to_string(in.regionId) +
            std::to_string(slot) + ".wzd";
        const std::string generalName =
            cb.readWizardName ? cb.readWizardName(slot, probePath) : std::string{};
        if (generalName == characterName)
            break;
    }
    out.matchedWzdSlot = slot;

    // G03 (0x0048FA72..0x0048FA90): reject if exhausted slots 1..9 without matching .wzd.
    if (slot == 10) {
        out.failure = Pe32ScriptedWizardFailure::WizardSlotNotFound;
        return out;
    }

    // G04 (0x0048FA95..0x0048FAE5): format "<prefix><regionId><slot>.wzd" and call Wizard::Load (0x590c10).
    out.matchedWzdPath =
        in.wizardPrefix + std::to_string(in.regionId) + std::to_string(slot) + ".wzd";
    if (!cb.loadWizardProfile || !cb.loadWizardProfile(slot, out.matchedWzdPath)) {
        out.failure = Pe32ScriptedWizardFailure::WizardLoadFailed;
        return out;
    }

    // G05 (0x0048FAEA..0x0048FB14): look up OwnerTable entry by name via 0x466900.
    out.ownerIndex = cb.findOwnerByName ? cb.findOwnerByName(characterName) : -1;
    if (out.ownerIndex < 0) {
        out.failure = Pe32ScriptedWizardFailure::OwnerNotFound;
        return out;
    }

    // G06 (0x0048FB19..0x0048FB6C): validate spawn tile (x>>5, y>>5, z>>4) in map bounds.
    if (in.targetSubX < 0 || in.targetSubY < 0 || in.targetSubZ < 0) {
        out.failure = Pe32ScriptedWizardFailure::OutOfMapBounds;
        return out;
    }
    const std::int32_t tx = static_cast<std::int32_t>(static_cast<std::uint32_t>(in.targetSubX) >> 5);
    const std::int32_t ty = static_cast<std::int32_t>(static_cast<std::uint32_t>(in.targetSubY) >> 5);
    const std::int32_t tz = static_cast<std::int32_t>(static_cast<std::uint32_t>(in.targetSubZ) >> 4);
    out.spawnTileX = tx;
    out.spawnTileY = ty;
    out.spawnTileZ = tz;
    if (tx < 0 || tx >= in.mapWidthTiles ||
        ty < 0 || ty >= in.mapHeightTiles ||
        tz < 0 || tz >= in.mapDepthTiles) {
        out.failure = Pe32ScriptedWizardFailure::OutOfMapBounds;
        return out;
    }

    // G07 (0x0048FB6E..0x0048FBDE): call Wizard::Spawn (0x592780), clear [owner+0x10] = -1,
    // and invoke ScriptManager::ApplyDeploymentProperties (0x568be0) if spawned slot is valid.
    out.spawnedCreatureSlot =
        cb.spawnWizard ? cb.spawnWizard(out.ownerIndex, tx, ty, tz) : -1;
    out.clearedOwnerSecondarySlot = true;
    if (out.spawnedCreatureSlot != -1 && out.spawnedCreatureSlot >= 0 &&
        static_cast<std::uint32_t>(out.spawnedCreatureSlot) < in.creatureCount) {
        if (cb.applyDeploymentProperties)
            cb.applyDeploymentProperties(out.spawnedCreatureSlot, in.eventIndex);
        out.appliedDeploymentProperties = true;
    }
    out.spawned = true;
    out.failure = Pe32ScriptedWizardFailure::None;
    return out;
}

} // namespace mnm::game
