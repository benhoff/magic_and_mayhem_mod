#include "pe32_doors_traps.hpp"

#include <algorithm>
#include <limits>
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
    auto incClamp = [](std::int32_t v) noexcept -> std::int32_t {
        return v == std::numeric_limits<std::int32_t>::max() ? v : (v + 1);
    };
    std::int32_t rank = currentRank;
    if (mode == Pe32TrapPromotion::Lord) {
        if (rank == 0)
            grants.push_back(incClamp(lordThresholdXp));
    } else if (mode == Pe32TrapPromotion::King) {
        if (rank == 0) {
            grants.push_back(incClamp(lordThresholdXp));
            rank = 1;
        }
        if (rank == 1)
            grants.push_back(incClamp(kingThresholdXp));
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

} // namespace mnm::game
