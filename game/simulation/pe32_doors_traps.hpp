#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace mnm::game {

// Pure-native static PE32 rules for Doors (CFG/doors.cfg, 0x00487570, 0x004F35D0,
// 0x0050F850) and Scenario Traps (EventType = 5, 0x0055AC15, 0x00569C80..0x0056A897)
// recovered from No-CD Chaos.exe (40209ca7).

// ===========================================================================
// 1. PE32 Doors & Gates (0x00487570, 0x004F35D0, 0x0050F850)
// ===========================================================================
inline constexpr std::int32_t kPe32DoorMaxCount = 500;           // 0x1F4
inline constexpr std::int32_t kPe32DoorMaxHeight = 10;           // 0x0A
inline constexpr std::int32_t kPe32DoorMaxU16Cap = 9999;         // 0x270F
inline constexpr std::uint16_t kPe32DoorTileFlagUnlocked = 0x0080u;
inline constexpr std::uint16_t kPe32DoorTileFlagLocked = 0x0100u;
inline constexpr std::uint16_t kPe32DoorTileFlagClearMask = 0xFE7Fu;
inline constexpr std::int32_t kPe32DoorHardcodedSoundId = 813;   // 0x032D
inline constexpr std::int32_t kPe32DoorKeySingleUseObjectId = 51; // 0x33 (Door Key)
inline constexpr std::int32_t kPe32DoorKeyMultiUseObjectId = 16;  // 0x10 (Hand of Glory)

inline constexpr std::array<std::int32_t, 4> kPe32DoorWizardSpeciesIds{{0, 24, 25, 26}};

inline constexpr std::array<std::pair<std::int32_t, std::int32_t>, 4>
    kPe32DoorOrthogonalNeighbors{{{0, -1}, {1, 0}, {0, 1}, {-1, 0}}};

inline constexpr std::array<std::pair<std::int32_t, std::int32_t>, 4>
    kPe32DoorProximity1x1Offsets{{{0, -1}, {1, 0}, {0, 1}, {-1, 0}}};

inline constexpr std::array<std::pair<std::int32_t, std::int32_t>, 4>
    kPe32DoorProximity2x2Offsets{{{0, -1}, {2, 0}, {1, 2}, {-1, 2}}};

inline constexpr std::int32_t kPe32DoorKeyMultiUseCharges = 3; // Hand of Glory (0x10) default uses

struct Pe32DoorInventorySlot {
    std::int32_t objectId = -1;
    bool active = false;
    std::int32_t usesLeft = 1; // +0x10 in Chaos.exe (1 for Key 51/52, 3 for Hand of Glory 16)
};

struct Pe32DoorOpenCheck {
    bool canOpen = false;
    std::optional<std::size_t> matchedInventorySlot;
};

// Exact loader clamps (0x00487667..0x00487966).
std::int32_t pe32DoorClampCount(std::int32_t rawCount) noexcept;
std::int32_t pe32DoorClampHeight(std::int32_t rawHeight) noexcept;
std::int32_t pe32DoorClampU16Cap(std::int32_t rawValue) noexcept;

// Exact 0x004F36EA..0x004F3711 vertical span multiplier (1, 2, or 4).
std::int32_t pe32DoorSpanMultiplier(std::int32_t tileA,
                                    std::int32_t tileB,
                                    std::int32_t tileC) noexcept;

// Exact 0x004F3721..0x004F37C4 cleared vertical slice count.
std::int32_t pe32DoorClearSliceCount(std::int32_t height,
                                     std::int32_t tileA,
                                     std::int32_t tileB,
                                     std::int32_t tileC) noexcept;

bool pe32DoorIsWizardSpecies(std::int32_t speciesId) noexcept;
bool pe32DoorIsKeyObject(std::int32_t objectId) noexcept;

// Exact 0x0050F9B2..0x0050F9C5 key use decrement.
bool pe32DoorConsumeKeyUse(Pe32DoorInventorySlot& slot) noexcept;

// Post-load tile pass (0x0048797D..0x004879E4).
std::uint16_t pe32DoorPostLoadTileFlags(std::uint16_t existingFlags,
                                        bool hasDoorDef,
                                        std::int32_t doorObjectNum) noexcept;

// OpenDoor flag clearing (0x004F3766): clears both 0x0080 and 0x0100.
constexpr std::uint16_t pe32DoorClearTileFlags(std::uint16_t tileFlags) noexcept {
    return static_cast<std::uint16_t>(tileFlags & kPe32DoorTileFlagClearMask);
}

// Exact 0x0050F8DE..0x0050FA7A proximity door-open & wizard-only key unlock check.
Pe32DoorOpenCheck pe32DoorCanOpenTile(
    std::uint16_t tileFlags,
    std::int32_t speciesId,
    const std::vector<Pe32DoorInventorySlot>& inventory,
    bool cheatOverride = false) noexcept;

// ===========================================================================
// 2. PE32 Scenario Traps (EventType = 5, 0x0055AC15, 0x00569C80..0x0056A897)
// ===========================================================================
inline constexpr std::int32_t kPe32TrapSpellTeleport = 55;     // 0x37
inline constexpr std::int32_t kPe32TrapSpellUnsummon = 60;     // 0x3C
inline constexpr std::int32_t kPe32TrapUnsummonSoundId = 728;  // 0x02D8
inline constexpr std::int32_t kPe32TrapDefaultCaster = -1;
inline constexpr std::int32_t kPe32TrapDefaultPower = 4;

enum class Pe32TrapTarget : std::uint8_t {
    None = 0,
    Character = 1,
    Location = 2,
    CreatureType = 6,
    Triggering = 6,
    Active = 7,
};

enum class Pe32TrapTerrainEvent : std::uint8_t {
    None = 0,
    Destruction = 1,
    Collapse = 2,
    Creation = 3,
};

enum class Pe32TrapPromotion : std::uint8_t {
    Common = 0,
    Lord = 1,
    King = 2,
};

enum class Pe32TrapSpellDispatch : std::uint8_t {
    None = 0,
    TeleportSwap = 1,    // Spell 55 (0x0056A093): swap source & target, power=4, caster=-1
    DirectUnsummon = 2,  // Spell 60 (0x00569F97): direct unsummon + sound 728
    GenericSpellCast = 3 // All other spells (0x00569EF8): cast with caster=-1, power=4
};

struct Pe32PixelCoord3D {
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t z = 0;
};

Pe32TrapTarget pe32TrapParseTarget(std::string_view token) noexcept;
Pe32TrapTerrainEvent pe32TrapParseTerrainEvent(std::string_view token) noexcept;
Pe32TrapPromotion pe32TrapParsePromotion(std::string_view token) noexcept;
Pe32TrapSpellDispatch pe32TrapClassifySpell(std::int32_t trapSpell) noexcept;

// Exact 0x00569EE0 tile-to-pixel center: (x*32 + 16, y*32 + 16, z*16).
constexpr Pe32PixelCoord3D pe32TrapTileToPixelCenter(std::int32_t tileX,
                                                     std::int32_t tileY,
                                                     std::int32_t tileZ) noexcept {
    return {tileX * 32 + 16, tileY * 32 + 16, tileZ * 16};
}

// Exact 0x0056A8B4 orientation-specific CREATION tile variant lookup.
std::int32_t pe32TrapCreationTileVariant(std::int32_t orientation,
                                         std::int32_t tile84,
                                         std::int32_t tile90,
                                         std::int32_t tile8c,
                                         std::int32_t tile88) noexcept;

// Exact 0x0056A7AF..0x0056A85F TRAP Promotion XP grant sequence.
std::vector<std::int32_t> pe32TrapPromotionXpGrants(std::int32_t speciesId,
                                                    std::int32_t currentRank,
                                                    Pe32TrapPromotion mode,
                                                    std::int32_t lordThresholdXp,
                                                    std::int32_t kingThresholdXp);

// Exact 0x004F2EB0..0x004F2F14 Map::RemoveAnimatedTile(MapCell* cell, uint32_t terrainId).
inline constexpr std::uint16_t kPe32MapCellFlagAnimated = 0x0008u;

struct Pe32RemoveAnimatedTileResult {
    bool foundAndRemoved = false;
    std::uint16_t newFlags = 0u;
    std::uint16_t newTerrainId = 0u;
    std::size_t remainingCount = 0u;
};

Pe32RemoveAnimatedTileResult pe32MapRemoveAnimatedTile(
    std::vector<std::uint32_t>& animatedCellIndices,
    std::uint32_t cellIndex,
    std::uint16_t& cellFlags,
    std::uint16_t& cellTerrainId,
    std::uint16_t replacementTerrainId = 0u) noexcept;

} // namespace mnm::game
