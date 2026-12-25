#pragma once

#include "pe32_spatial_types.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace mnm::game {

// ===========================================================================
// PE32 Map Observation-Point (Place of Power) Proximity Intel Tracker
// (0x0052B8A0, 0x004F3840, 0x004F38D0, 0x004F3900)
// ===========================================================================
inline constexpr std::size_t kPe32MaxMapObservationPoints = 15u;
inline constexpr std::size_t kPe32ObservationOwners = 8u;
inline constexpr std::uint32_t kPe32ObservationPointUnseenAge = 0x7fffffffu;

struct Pe32MapObservationIntel {
    // map+0x1b0: [pointIdx][observerOwner] -> last observed holder owner (-1 if unoccupied)
    std::array<std::array<std::int32_t, kPe32ObservationOwners>,
               kPe32MaxMapObservationPoints>
        lastSeenHolderOwner;
    // map+0x390: [pointIdx][observerOwner] -> ticks since last observed (0x7fffffff => unseen)
    std::array<std::array<std::uint32_t, kPe32ObservationOwners>,
               kPe32MaxMapObservationPoints>
        ticksSinceSeen;
    // 0x006E9864: round-robin point index advanced once per 0x0052B8A0 call
    std::int32_t scanCursor = 0;

    Pe32MapObservationIntel() noexcept { reset(); }

    void reset() noexcept {
        for (auto& row : lastSeenHolderOwner)
            row.fill(-1);
        for (auto& row : ticksSinceSeen)
            row.fill(kPe32ObservationPointUnseenAge);
        scanCursor = 0;
    }
};

struct Pe32ObservationPointActor {
    Pe32IntVec3 tile{};
    std::int32_t owner = -1;
    bool active = false;
    bool canClaimObservationPoint = false; // [creature+0xfc] != 0
};

// Exact 0x004F3840 toroidal X/Y wrap for a map observation point (Z preserved).
Pe32IntVec3 pe32WrapMapObservationPoint(Pe32IntVec3 rawPoint,
                                        std::int32_t mapWidthTiles,
                                        std::int32_t mapHeightTiles) noexcept;

// Exact 0x004F38D0: records holderOwner for (pointIndex, observerOwner) and zeroes age.
void pe32RecordObservationPointIntel(Pe32MapObservationIntel& intel,
                                     std::size_t pointIndex,
                                     std::int32_t observerOwner,
                                     std::int32_t holderOwner) noexcept;

// Exact 0x004F3900: increments age for all 15x8 entries (saturating at 0x7fffffff).
void pe32AgeObservationPointIntel(Pe32MapObservationIntel& intel) noexcept;

// Exact 0x0052B8A0: round-robin visibility pass over map observation points:
// - Pass 1: first active canClaimObservationPoint actor within tile radius 3 (0x004E1380)
//   sets holderOwner (else -1).
// - Pass 2: every active actor within tile radius 10 (0x004E1380) records holderOwner
//   for its own owner via 0x004F38D0.
// - Advances scanCursor.
void pe32StepMapObservationPointVisibility(
    Pe32MapObservationIntel& intel,
    const Pe32IntVec3* points,
    std::size_t pointCount,
    const Pe32ObservationPointActor* actors,
    std::size_t actorCount,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles) noexcept;

// Exact 0x0040E6CA..0x0040E6E8 query: returns lastSeenHolderOwner if observed
// (ticksSinceSeen < 0x7fffffff), otherwise std::nullopt.
std::optional<std::int32_t> pe32ObservedPointHolder(
    const Pe32MapObservationIntel& intel,
    std::size_t pointIndex,
    std::int32_t observerOwner) noexcept;

} // namespace mnm::game
