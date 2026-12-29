#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace mnm::game {

// Single source of truth for the MNMMIS01 CampaignMissionCheckpoint binary
// container header, version range, and framing limits shared between
// apps/native-encounter/campaign_mission_checkpoint.cpp and
// game/persistence/save_library.cpp so version bumps can never drift.
inline constexpr std::array<std::uint8_t, 8> kMissionCheckpointMagic{
    {'M', 'N', 'M', 'M', 'I', 'S', '0', '1'}};

inline constexpr std::uint32_t kMissionCheckpointMinVersion = 1u;
inline constexpr std::uint32_t kMissionCheckpointV1 = 1u;
inline constexpr std::uint32_t kMissionCheckpointV2 = 2u;
inline constexpr std::uint32_t kMissionCheckpointV3 = 3u;
inline constexpr std::uint32_t kMissionCheckpointV4 = 4u;
inline constexpr std::uint32_t kMissionCheckpointV5 = 5u;
inline constexpr std::uint32_t kMissionCheckpointV6 = 6u;
inline constexpr std::uint32_t kMissionCheckpointV7 = 7u;
inline constexpr std::uint32_t kMissionCheckpointV8 = 8u;
inline constexpr std::uint32_t kMissionCheckpointV9 = 9u;
inline constexpr std::uint32_t kMissionCheckpointV10 = 10u;
inline constexpr std::uint32_t kMissionCheckpointV11 = 11u;
inline constexpr std::uint32_t kMissionCheckpointV12 = 12u;
inline constexpr std::uint32_t kMissionCheckpointV13 = 13u;
inline constexpr std::uint32_t kMissionCheckpointV14 = 14u;
inline constexpr std::uint32_t kMissionCheckpointV15 = 15u;
inline constexpr std::uint32_t kMissionCheckpointV16 = 16u;
inline constexpr std::uint32_t kMissionCheckpointCurrentVersion = kMissionCheckpointV16;

inline constexpr std::array<std::uint8_t, 8> kDualOwnerBrainSnapshotMagic{
    {'M', 'N', 'M', 'D', 'O', 'B', '0', '1'}};
inline constexpr std::uint32_t kDualOwnerBrainSnapshotCurrentVersion = 1u;

inline constexpr std::size_t kMissionCheckpointMaxBytes = 32u * 1024u * 1024u;
inline constexpr std::uint32_t kMissionCheckpointMaxString = 8192u;
inline constexpr std::uint32_t kMissionCheckpointMaxList = 4096u;
inline constexpr std::uint32_t kMissionCheckpointMaxLightningSegments = 1024u;

} // namespace mnm::game
