#pragma once

#include "pe32_gameplay_rules.hpp"
#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

namespace mnm::game {

// Exact static PE32 4-rotation isometric sub-tile projection, selection
// tolerance, water/drowning rules, poison/MR recovery clamp timers, AlignDrift,
// melee positional modifier helper, and 3-tier speech box scroll physics
// recovered from No-CD Chaos.exe (40209ca7).
//
// References:
//   - research/runtime/pe32-iso-projection-drowning.md
//   - research/runtime/pe32-combat-modifiers-speech.md
//
// Scope: pure-native C++17 static formula library with zero Qt, Wine, or PE32
// hook dependencies. Live runtime equivalence claims remain separate gates.

// ---------------------------------------------------------------------------
// 1. 4-Rotation Isometric Sub-Tile Projection (0x004f80f0, table 0x004f8214)
// ---------------------------------------------------------------------------

// Exact x86 signed truncation-toward-zero divide by 2 (`cdq; sub eax, edx; sar eax, 1`).
constexpr std::int32_t pe32TruncDiv2(std::int32_t value) noexcept {
    return value / 2;
}

// Exact 0x004f814e..0x004f815e toroidal wrap into [-half, +half).
std::int32_t pe32WrapSignedSubTile(std::int32_t delta, std::int32_t mapSubExtent) noexcept;

struct Pe32ScreenPoint {
    std::int32_t x = 0;
    std::int32_t y = 0;

    bool operator==(const Pe32ScreenPoint& o) const noexcept { return x == o.x && y == o.y; }
    bool operator!=(const Pe32ScreenPoint& o) const noexcept { return !(*this == o); }
};

struct Pe32IsoCamera {
    std::int32_t camTileX = 0;
    std::int32_t camTileY = 0;
    std::int32_t camTileZ = 0;
    std::int32_t camOffX = 0;
    std::int32_t camOffY = 0;
    std::int32_t camOffZ = 0;
    std::int32_t viewLeft = 0;
    std::int32_t viewTop = 0;
    std::int32_t viewWidth = 640;
    std::int32_t viewHeight = 480;
    std::int32_t mapTilesW = 64;
    std::int32_t mapTilesH = 64;
    std::uint32_t rotation = 0; // 0..3
    std::int32_t selectTolerance = 45; // g_camera+0xc1 (0x006899f1), retail chaos.cfg = 45 px
};

// Exact 0x004f80f0 Camera::ProjectSubTile across all 4 rotations (0..3).
Pe32ScreenPoint pe32ProjectSubTile(std::int32_t worldSubX,
                                   std::int32_t worldSubY,
                                   std::int32_t worldSubZ,
                                   const Pe32IsoCamera& camera) noexcept;

// ---------------------------------------------------------------------------
// 2. Water Level & Creature Drowning Rules (0x0052d9b5, 0x004e54d3, 0x0052aa96)
// ---------------------------------------------------------------------------

struct Pe32WaterDrowningConfig {
    std::int32_t waterLevel = 6;       // g_waterLevel (0x006e2020) retail fallback
    std::int32_t rateOfDrowning = 5;   // g_rateOfDrowning (0x005e1748), clamped >= 0
    std::int32_t selectTolerance = 45; // g_camera+0xc1 (0x006899f1), raw atoi

    bool operator==(const Pe32WaterDrowningConfig& o) const noexcept {
        return waterLevel == o.waterLevel &&
               rateOfDrowning == o.rateOfDrowning &&
               selectTolerance == o.selectTolerance;
    }
    bool operator!=(const Pe32WaterDrowningConfig& o) const noexcept { return !(*this == o); }
};

Pe32WaterDrowningConfig canonicalPe32WaterDrowningConfig() noexcept;
Pe32WaterDrowningConfig parsePe32WaterDrowningConfigFromChaosCfg(std::string_view iniText);

// Exact 0x0052aa96..0x0052ab28 swimmingAbility (0..3) drowning switch.
bool pe32IsCreatureDrowning(std::int32_t z,
                            std::int32_t height,
                            std::int32_t waterLevel,
                            std::int32_t swimmingAbility,
                            bool hasSurfaceSupport = false) noexcept;

// Returns -rateOfDrowning (clamped <= 0) when drowning triggers, else 0.
std::int32_t pe32ComputeDrowningHealthDelta(std::int32_t z,
                                            std::int32_t height,
                                            std::int32_t waterLevel,
                                            std::int32_t swimmingAbility,
                                            bool hasSurfaceSupport,
                                            std::int32_t rateOfDrowning = 5) noexcept;

// ---------------------------------------------------------------------------
// 3. Poison Delay, MR Recovery Clamp Quirk & AlignDrift (0x004e7c14..0x0050a80e)
// ---------------------------------------------------------------------------

struct Pe32RecoveryTimersConfig {
    std::int32_t poisonDelay = 4;  // g_poisonDelay (0x006de830): missing def=5, clamp [0, 25], retail=4
    std::int32_t mrDelay = 25;     // g_mrDelay (0x006a49dc): missing def=30, clamp [0, 25], retail 60->25!
    std::int32_t alignDrift = 128; // g_alignDrift (0x005e1750): .data def=256, clamp [0, 10000], retail=128

    bool operator==(const Pe32RecoveryTimersConfig& o) const noexcept {
        return poisonDelay == o.poisonDelay &&
               mrDelay == o.mrDelay &&
               alignDrift == o.alignDrift;
    }
    bool operator!=(const Pe32RecoveryTimersConfig& o) const noexcept { return !(*this == o); }
};

Pe32RecoveryTimersConfig canonicalPe32RecoveryTimersConfig() noexcept;
Pe32RecoveryTimersConfig parsePe32RecoveryTimersConfigFromChaosCfg(std::string_view iniText);

// Exact 0x004e7c42 (PoisonDelay def=5) and 0x004e7ccd (MRDelay def=30), both clamped [0, 25].
std::int32_t pe32ClampPoisonOrMrDelay(std::optional<std::int32_t> rawValue,
                                      std::int32_t defaultIfMissing) noexcept;

// Exact 0x0050a7b4: schedules nextPoisonTick = gameTick + poisonDelay.
std::uint32_t pe32ScheduleNextPoisonTick(std::uint32_t gameTick,
                                         const Pe32RecoveryTimersConfig& cfg =
                                             canonicalPe32RecoveryTimersConfig()) noexcept;

// Exact 0x0050a7d3..0x0050a80e: increments mr by +1 and reschedules nextMrTick
// whenever mr < baseMr and gameTick > nextMrTick. Returns true iff incremented.
bool pe32StepMrRecoveryTick(std::int32_t& mr,
                            std::int32_t baseMr,
                            std::uint32_t gameTick,
                            std::uint32_t& nextMrTick,
                            const Pe32RecoveryTimersConfig& cfg =
                                canonicalPe32RecoveryTimersConfig()) noexcept;

// ---------------------------------------------------------------------------
// 4. Melee Positional Modifier Helper (0x0050c4bb..0x0050c5ba)
// ---------------------------------------------------------------------------

// Combines height advantage (+/- relativeHeightFp), relative facing octant (0..7),
// and 4-tier piecewise charge impetus (clearing hasImpetus = false on strike).
std::int32_t pe32EvaluateMeleePositionalModifier(
    std::int32_t attackerZ,
    std::int32_t defenderZ,
    std::uint32_t relativeOctant,
    bool& hasImpetus,
    std::int32_t momentum,
    const Pe32CombatModifiers& modifiers = canonicalPe32CombatModifiers()) noexcept;

// ---------------------------------------------------------------------------
// 5. Speech Box 3-Tier Scroll Physics (0x004e7d2f..0x00574617)
// ---------------------------------------------------------------------------

struct Pe32SpeechBoxConfig {
    std::array<std::int32_t, 3> maxSpeed{64, 128, 256};
    std::array<std::int32_t, 3> startSpeed{8, 16, 24};
    std::array<std::int32_t, 3> accelSpeed{6, 8, 12};

    bool operator==(const Pe32SpeechBoxConfig& o) const noexcept {
        return maxSpeed == o.maxSpeed &&
               startSpeed == o.startSpeed &&
               accelSpeed == o.accelSpeed;
    }
    bool operator!=(const Pe32SpeechBoxConfig& o) const noexcept { return !(*this == o); }
};

// .data compiled-in defaults at 0x005f08d0..0x005f08f0: [32,64,128], [2,4,8], [2,4,8].
Pe32SpeechBoxConfig dataDefaultPe32SpeechBoxConfig() noexcept;

// Retail chaos.cfg [SPEECH_BOX]: [64,128,256], [8,16,24], [6,8,12].
Pe32SpeechBoxConfig canonicalPe32SpeechBoxConfig() noexcept;

Pe32SpeechBoxConfig parsePe32SpeechBoxConfigFromChaosCfg(std::string_view iniText);

// Exact 0x005745b0..0x00574617 per-frame speech box scroll velocity step.
std::int32_t pe32StepSpeechBoxSpeed(std::int32_t currentSpeed,
                                    std::int32_t remainingDist,
                                    std::int32_t brakingDist,
                                    std::uint32_t tier,
                                    const Pe32SpeechBoxConfig& cfg =
                                        canonicalPe32SpeechBoxConfig()) noexcept;

} // namespace mnm::game
