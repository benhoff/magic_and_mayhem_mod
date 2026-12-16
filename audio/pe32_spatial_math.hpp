#pragma once

#include <cstdint>

namespace mnm::audio {

// Exact static PE32 audio constants recovered from Chaos.exe (40209ca7):
// - PlaySound3D (0x0057138e) drops sounds at/below -5000 mB.
// - Calc3DVolumeAndPan (0x0057188f..0x0057190b) caps stereo pan at +/-3333 mB (+/-33.33 dB).
// - SoundManager::PlaySoundId (0x0056f0f1) substitutes 410 ('Generic impact') for missing IDs.
constexpr std::int32_t kPe32SilenceCutoffMb = -5000;
constexpr std::int32_t kPe32MaxPanMb = 3333;
constexpr std::int32_t kPe32MissingSoundFallbackId = 410;

// Exact static PE32 3D spatial helpers matching Chaos.exe Calc3DVolumeAndPan (0x005715b0..0x00571918).
std::int32_t pe32DistanceVolumeMb(std::int32_t halfDist, std::int32_t maxRange);
std::int32_t pe32ApplyFowMufflingMb(std::int32_t volMb,
                                    std::int8_t fowVisibility,
                                    std::int32_t fowThreshold);
std::int32_t pe32IsometricScreenDx(std::int32_t dx,
                                   std::int32_t dy,
                                   std::uint8_t cameraRotation);
std::int32_t pe32StereoPanMb(std::int32_t screenDx, std::int32_t panRange);

} // namespace mnm::audio
