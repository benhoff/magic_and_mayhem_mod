#pragma once

#include <cstddef>
#include <cstdint>

namespace mnm::shell::battle_audio_detail {

constexpr std::uint32_t kSpellCureId = 41u;
constexpr std::uint32_t kSpellBloodLustId = 42u;
constexpr std::uint32_t kSpellMagicSphereId = 73u;
constexpr std::int32_t kSoundAmbientCricketsId = 1015;
constexpr std::int32_t kSoundAmbientWaterId = 1021;
constexpr std::int32_t kSoundAmbientPortalId = 1040;
constexpr std::int32_t kSoundPortalEnterId = 1040;
constexpr std::int32_t kSoundPortalVanishId = 1041;
constexpr std::int32_t kSoundPortalCloseId = 1042;
constexpr std::int32_t kSoundPortalOpenId = 1044;
constexpr std::int32_t kChannelSilenceFloor = -5000;
constexpr std::uint32_t kSpellFireballId = 71u;
constexpr std::uint32_t kSpellLightningId = 87u;
constexpr std::uint32_t kSpellMeteorId = 34u;
constexpr std::uint32_t kSpellAreaHazardId = 33u;
constexpr std::uint32_t kSpellTotemId = 69u;
constexpr std::uint32_t kSpellBuryId = 38u;
constexpr std::uint32_t kSpellDisenchantId = 43u;
constexpr std::uint32_t kSpellTeleportId = 55u;
constexpr std::uint32_t kSpellInvisibilityId = 85u;
constexpr std::uint32_t kSpellGorgonStareId = 46u;
constexpr std::uint32_t kSpellLevitateId = 80u;
constexpr std::uint32_t kSpellSubversionId = 54u;
constexpr std::uint32_t kSpellBuffId = 74u;
constexpr std::uint32_t kSpellRangedShotId = 93u;
constexpr std::int32_t kSoundExplodeGroupId = 1026;
constexpr std::uint64_t kFootfallGlobalCadenceMs = 380u;
constexpr std::uint64_t kFootfallSpeciesCadenceMs = 450u;
constexpr std::uint64_t kIdleBarkIntervalMs = 7500u;
constexpr std::uint64_t kFootfallGlobalCadenceTicks = 6u;
constexpr std::uint64_t kFootfallSpeciesCadenceTicks = 6u;
constexpr std::uint64_t kIdleBarkIntervalTicks = 150u;
constexpr std::size_t kMaxPlayedHistory = 256u;

} // namespace mnm::shell::battle_audio_detail
