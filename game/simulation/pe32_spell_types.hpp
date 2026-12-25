#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace mnm::game {

// Shared PE32 spell handler leaf types and constants recovered from No-CD
// Chaos.exe (40209ca7). Kept minimal and stable so broad downstream headers
// (e.g. encounter.hpp) do not depend on the full spell handler declarations.

inline constexpr std::uint32_t kPe32SoundSpellFail = 0x3f3u;
inline constexpr std::uint32_t kPe32SoundEarthbind = 0x2deu;
inline constexpr std::uint32_t kPe32SoundLevitate = 0x2ccu;
inline constexpr std::uint32_t kPe32SoundLure = 0x2dau;
inline constexpr std::uint32_t kPe32SoundBury = 0x2dbu;
inline constexpr std::uint32_t kPe32SoundTangleVine = 0x2c0u;
inline constexpr std::uint32_t kPe32SoundExcalibur = 0x2ecu;
inline constexpr std::uint32_t kPe32SoundScythianBow = 0x2efu;
inline constexpr std::uint32_t kPe32SoundLucifersFarewell = 0x2cfu;

inline constexpr std::uint32_t kPe32StateGorgonStare = 0x43u;
inline constexpr std::uint32_t kPe32StateJudgementArea = 0x45u;
inline constexpr std::uint32_t kPe32StateLucifersFarewell = 0x49u;
inline constexpr std::uint32_t kPe32StateEarthbindExpire = 0x4au;
inline constexpr std::uint32_t kPe32StateSlothField = 0x4bu;
inline constexpr std::uint32_t kPe32StateTangleVine = 0x38u;
inline constexpr std::uint32_t kPe32StateScythianBow = 0x34u;
inline constexpr std::uint32_t kPe32StateTornadoActive = 0x09u;
inline constexpr std::uint32_t kPe32StateTotemWarmup = 0x20u;
inline constexpr std::uint32_t kPe32StateTotemActive = 0x21u;

inline constexpr std::uint32_t kPe32SpeciesSkeleton = 11u; // 0x0b
inline constexpr std::uint32_t kPe32SpeciesWraith = 13u;   // 0x0d
inline constexpr std::uint32_t kPe32SpeciesZombie = 14u;   // 0x0e
inline constexpr std::int32_t kPe32EntangleHermesSpeciesId = 27; // 0x1b -> resets via 0x0050ab30

inline constexpr std::uint32_t kPe32TornadoPhaseThreshold = 36u; // 0x24
inline constexpr std::uint32_t kPe32GooeyBlobBlockedTerrainType = 0x10u;
inline constexpr std::uint32_t kPe32MagicMistTileFlag = 0x40u;
inline constexpr std::uint32_t kPe32MagicMistBurstCount = 5u;

struct Pe32WorldSubcellPoint {
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t z = 0;
};

struct Pe32TileCoord3 {
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t z = 0;

    bool operator==(const Pe32TileCoord3& o) const { return x == o.x && y == o.y && z == o.z; }
    bool operator!=(const Pe32TileCoord3& o) const { return !(*this == o); }
};

// Exact 0x004908a0 G08 (1-2KB #21): player spell-journal discovery + 20-entry cap.
inline constexpr std::size_t kPe32SpellJournalPopupCap = 20u; // 0x14

struct Pe32SpellJournalState {
    std::array<std::uint8_t, 124> discoveredSpells{};
    std::vector<std::uint32_t> popupQueue; // capped at 20
};

} // namespace mnm::game
