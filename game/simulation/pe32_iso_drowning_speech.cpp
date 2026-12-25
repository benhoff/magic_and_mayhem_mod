#include "pe32_iso_drowning_speech.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <map>
#include <string>

namespace mnm::game {
namespace {

std::string trimAscii(std::string_view sv) {
    std::size_t b = 0;
    while (b < sv.size() && std::isspace(static_cast<unsigned char>(sv[b])))
        ++b;
    std::size_t e = sv.size();
    while (e > b && std::isspace(static_cast<unsigned char>(sv[e - 1])))
        --e;
    return std::string(sv.substr(b, e - b));
}

std::string toUpperAscii(std::string s) {
    for (char& ch : s)
        ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    return s;
}

using IniSections = std::map<std::string, std::map<std::string, std::string>>;

IniSections parseIniSections(std::string_view text) {
    IniSections sections;
    std::string current;
    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t nl = text.find('\n', pos);
        const std::size_t end = (nl == std::string_view::npos) ? text.size() : nl;
        std::string_view line = text.substr(pos, end - pos);
        pos = (nl == std::string_view::npos) ? text.size() : nl + 1;

        if (const std::size_t semi = line.find(';'); semi != std::string_view::npos)
            line = line.substr(0, semi);
        const std::string trimmed = trimAscii(line);
        if (trimmed.empty())
            continue;
        if (trimmed.front() == '[' && trimmed.back() == ']') {
            current = toUpperAscii(trimAscii(std::string_view(trimmed).substr(1, trimmed.size() - 2)));
            continue;
        }
        if (const std::size_t eq = trimmed.find('='); eq != std::string::npos) {
            const std::string key = toUpperAscii(trimAscii(std::string_view(trimmed).substr(0, eq)));
            const std::string val = trimAscii(std::string_view(trimmed).substr(eq + 1));
            if (!key.empty())
                sections[current][key] = val;
        }
    }
    return sections;
}

std::optional<std::int32_t> tryParseAtoi32(const std::string& s) {
    if (s.empty())
        return std::nullopt;
    char* endPtr = nullptr;
    const long v = std::strtol(s.c_str(), &endPtr, 10);
    if (endPtr == s.c_str())
        return std::nullopt;
    if (v < std::numeric_limits<std::int32_t>::min())
        return std::numeric_limits<std::int32_t>::min();
    if (v > std::numeric_limits<std::int32_t>::max())
        return std::numeric_limits<std::int32_t>::max();
    return static_cast<std::int32_t>(v);
}

std::optional<std::int32_t> findInt(const IniSections& sections,
                                    const std::string& section,
                                    const std::string& key) {
    const auto secIt = sections.find(section);
    if (secIt == sections.end())
        return std::nullopt;
    const auto keyIt = secIt->second.find(key);
    if (keyIt == secIt->second.end())
        return std::nullopt;
    return tryParseAtoi32(keyIt->second);
}

} // namespace

// ---------------------------------------------------------------------------
// 1. 4-Rotation Isometric Sub-Tile Projection
// ---------------------------------------------------------------------------

std::int32_t pe32WrapSignedSubTile(std::int32_t delta, std::int32_t mapSubExtent) noexcept {
    if (mapSubExtent <= 0)
        return delta;
    const std::int64_t ext = static_cast<std::int64_t>(mapSubExtent);
    const std::int64_t half = ext / 2;
    std::int64_t d = static_cast<std::int64_t>(delta);
    if (d >= half)
        d -= ext;
    if (d < -half)
        d += ext;
    return static_cast<std::int32_t>(std::clamp<std::int64_t>(
        d, std::numeric_limits<std::int32_t>::min(),
        std::numeric_limits<std::int32_t>::max()));
}

Pe32ScreenPoint pe32ProjectSubTile(std::int32_t worldSubX,
                                   std::int32_t worldSubY,
                                   std::int32_t worldSubZ,
                                   const Pe32IsoCamera& camera) noexcept {
    auto clampI32 = [](std::int64_t v) noexcept -> std::int32_t {
        return static_cast<std::int32_t>(std::clamp<std::int64_t>(
            v, std::numeric_limits<std::int32_t>::min(),
            std::numeric_limits<std::int32_t>::max()));
    };
    auto wrap64 = [](std::int64_t delta, std::int64_t extent) noexcept -> std::int64_t {
        if (extent <= 0)
            return delta;
        const std::int64_t half = extent / 2;
        if (delta >= half)
            delta -= extent;
        if (delta < -half)
            delta += extent;
        return delta;
    };

    const std::int64_t cx = static_cast<std::int64_t>(camera.viewLeft) + (camera.viewWidth / 2);
    std::int64_t cy = static_cast<std::int64_t>(camera.viewTop) + (camera.viewHeight / 2);

    const std::int64_t camSubX = static_cast<std::int64_t>(camera.camTileX) * 32 +
                                 static_cast<std::int64_t>(camera.camOffX) + 16;
    const std::int64_t camSubY = static_cast<std::int64_t>(camera.camTileY) * 32 +
                                 static_cast<std::int64_t>(camera.camOffY) + 16;
    const std::int64_t camSubZ = static_cast<std::int64_t>(camera.camTileZ) * 16 +
                                 static_cast<std::int64_t>(camera.camOffZ);

    const std::int64_t dx = wrap64(camSubX - worldSubX, static_cast<std::int64_t>(camera.mapTilesW) * 32);
    const std::int64_t dy = wrap64(camSubY - worldSubY, static_cast<std::int64_t>(camera.mapTilesH) * 32);
    const std::int64_t dz = camSubZ - worldSubZ;
    cy += dz;

    switch (camera.rotation) {
    case 0u:
        return {clampI32(cx + (dy - dx)), clampI32(cy - ((dx + dy) / 2))};
    case 1u:
        return {clampI32(cx - (dx + dy)), clampI32(cy + ((dx - dy) / 2))};
    case 2u:
        return {clampI32(cx + (dx - dy)), clampI32(cy + ((dx + dy) / 2))};
    case 3u:
        return {clampI32(cx + (dx + dy)), clampI32(cy - ((dx - dy) / 2))};
    default:
        return {clampI32(cx), clampI32(cy)};
    }
}

// ---------------------------------------------------------------------------
// 2. Water Level & Creature Drowning Rules
// ---------------------------------------------------------------------------

Pe32WaterDrowningConfig canonicalPe32WaterDrowningConfig() noexcept {
    return Pe32WaterDrowningConfig{};
}

Pe32WaterDrowningConfig parsePe32WaterDrowningConfigFromChaosCfg(std::string_view iniText) {
    Pe32WaterDrowningConfig cfg;
    const IniSections sections = parseIniSections(iniText);
    if (const auto wl = findInt(sections, "GLOBAL_OPTIONS", "WATERLEVEL"))
        cfg.waterLevel = *wl;
    if (const auto rod = findInt(sections, "GLOBAL_OPTIONS", "RATEOFDROWNING"))
        cfg.rateOfDrowning = std::max<std::int32_t>(0, *rod);
    if (const auto tol = findInt(sections, "GLOBAL_OPTIONS", "SELECTTOLERENCE"))
        cfg.selectTolerance = *tol;
    return cfg;
}

bool pe32IsCreatureDrowning(std::int32_t z,
                            std::int32_t height,
                            std::int32_t waterLevel,
                            std::int32_t swimmingAbility,
                            bool hasSurfaceSupport) noexcept {
    const std::int64_t topZ = static_cast<std::int64_t>(z) + static_cast<std::int64_t>(height) - 1;
    const std::int64_t wl = static_cast<std::int64_t>(waterLevel);
    switch (swimmingAbility) {
    case 0:
    case 1:
        return topZ < wl;
    case 2:
        if (topZ < wl - 1)
            return true;
        if (topZ == wl - 1)
            return !hasSurfaceSupport;
        return false;
    case 3:
        return false;
    default:
        return false;
    }
}

std::int32_t pe32ComputeDrowningHealthDelta(std::int32_t z,
                                            std::int32_t height,
                                            std::int32_t waterLevel,
                                            std::int32_t swimmingAbility,
                                            bool hasSurfaceSupport,
                                            std::int32_t rateOfDrowning) noexcept {
    if (rateOfDrowning <= 0)
        return 0;
    if (!pe32IsCreatureDrowning(z, height, waterLevel, swimmingAbility, hasSurfaceSupport))
        return 0;
    return -rateOfDrowning;
}

// ---------------------------------------------------------------------------
// 3. Poison Delay, MR Recovery Clamp Quirk & AlignDrift
// ---------------------------------------------------------------------------

std::int32_t pe32ClampPoisonOrMrDelay(std::optional<std::int32_t> rawValue,
                                      std::int32_t defaultIfMissing,
                                      std::int32_t maxValue) noexcept {
    if (!rawValue.has_value())
        return defaultIfMissing;
    return std::clamp<std::int32_t>(*rawValue, 0, maxValue);
}

Pe32RecoveryTimersConfig canonicalPe32RecoveryTimersConfig(bool strictPe32MrDelayClamp) noexcept {
    Pe32RecoveryTimersConfig cfg{};
    cfg.mrDelay = strictPe32MrDelayClamp ? 25 : 60;
    return cfg;
}

Pe32RecoveryTimersConfig parsePe32RecoveryTimersConfigFromChaosCfg(
    std::string_view iniText,
    bool strictPe32MrDelayClamp) {
    Pe32RecoveryTimersConfig cfg;
    const IniSections sections = parseIniSections(iniText);

    // 0x004e7c42: missing default = 5, present value clamped [0, 25].
    cfg.poisonDelay = pe32ClampPoisonOrMrDelay(
        findInt(sections, "POISON_POINTS", "POISONDELAY"), 5, 25);

    // 0x004e7ccd: missing default = 30. Strict PE32 clamps [0, 25] (crushing retail 60 -> 25);
    // native default clamps [0, 1000] so retail chaos.cfg MRDelay = 60 is honored.
    cfg.mrDelay = pe32ClampPoisonOrMrDelay(
        findInt(sections, "MR_RECOVERY", "MRDELAY"),
        30,
        strictPe32MrDelayClamp ? 25 : kPe32MrDelayNativeMax);

    // 0x004e49dd: .data default = 256, clamped [0, 10000].
    if (const auto drift = findInt(sections, "GLOBAL_OPTIONS", "ALIGNDRIFT"))
        cfg.alignDrift = std::clamp<std::int32_t>(*drift, 0, 10000);
    else
        cfg.alignDrift = 256;

    return cfg;
}

std::uint32_t pe32ScheduleNextPoisonTick(std::uint32_t gameTick,
                                         const Pe32RecoveryTimersConfig& cfg) noexcept {
    const auto delay = static_cast<std::uint32_t>(std::max<std::int32_t>(0, cfg.poisonDelay));
    return gameTick + delay;
}

bool pe32StepMrRecoveryTick(std::int32_t& mr,
                            std::int32_t baseMr,
                            std::uint32_t gameTick,
                            std::uint32_t& nextMrTick,
                            const Pe32RecoveryTimersConfig& cfg) noexcept {
    if (mr < baseMr && gameTick > nextMrTick) {
        ++mr;
        const auto delay = static_cast<std::uint32_t>(std::max<std::int32_t>(0, cfg.mrDelay));
        nextMrTick = gameTick + delay;
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// 4. Melee Positional Modifier Helper
// ---------------------------------------------------------------------------

std::int32_t pe32EvaluateMeleePositionalModifier(std::int32_t attackerZ,
                                                 std::int32_t defenderZ,
                                                 std::uint32_t relativeOctant,
                                                 bool& hasImpetus,
                                                 std::int32_t momentum,
                                                 const Pe32CombatModifiers& modifiers) noexcept {
    const std::int64_t dz = static_cast<std::int64_t>(attackerZ) - static_cast<std::int64_t>(defenderZ);
    std::int64_t bonus = 0;
    if (dz > 0)
        bonus += modifiers.relativeHeightFp;
    else if (dz < 0)
        bonus -= modifiers.relativeHeightFp;

    bonus += modifiers.relativeFacingFp[relativeOctant & 7u];

    if (hasImpetus) {
        hasImpetus = false;
        bonus += pe32ChargeImpetusFp256(momentum, modifiers.impetusFp);
    }
    return static_cast<std::int32_t>(std::clamp<std::int64_t>(
        bonus, std::numeric_limits<std::int32_t>::min(),
        std::numeric_limits<std::int32_t>::max()));
}

// ---------------------------------------------------------------------------
// 5. Speech Box 3-Tier Scroll Physics
// ---------------------------------------------------------------------------

Pe32SpeechBoxConfig dataDefaultPe32SpeechBoxConfig() noexcept {
    Pe32SpeechBoxConfig cfg;
    cfg.maxSpeed = {32, 64, 128};
    cfg.startSpeed = {2, 4, 8};
    cfg.accelSpeed = {2, 4, 8};
    return cfg;
}

Pe32SpeechBoxConfig canonicalPe32SpeechBoxConfig() noexcept {
    return Pe32SpeechBoxConfig{};
}

Pe32SpeechBoxConfig parsePe32SpeechBoxConfigFromChaosCfg(std::string_view iniText) {
    Pe32SpeechBoxConfig cfg = dataDefaultPe32SpeechBoxConfig();
    const IniSections sections = parseIniSections(iniText);
    for (std::size_t tier = 0; tier < 3u; ++tier) {
        const std::string suffix = "_" + std::to_string(tier);
        if (const auto v = findInt(sections, "SPEECH_BOX", "MAXSPEED" + suffix))
            cfg.maxSpeed[tier] = *v;
        if (const auto v = findInt(sections, "SPEECH_BOX", "STARTSPEED" + suffix))
            cfg.startSpeed[tier] = *v;
        if (const auto v = findInt(sections, "SPEECH_BOX", "ACCELSPEED" + suffix))
            cfg.accelSpeed[tier] = *v;
    }
    return cfg;
}

std::int32_t pe32StepSpeechBoxSpeed(std::int32_t currentSpeed,
                                    std::int32_t remainingDist,
                                    std::int32_t brakingDist,
                                    std::uint32_t tier,
                                    const Pe32SpeechBoxConfig& cfg) noexcept {
    auto clampI32 = [](std::int64_t v) noexcept -> std::int32_t {
        return static_cast<std::int32_t>(std::clamp<std::int64_t>(
            v, std::numeric_limits<std::int32_t>::min(),
            std::numeric_limits<std::int32_t>::max()));
    };
    const std::size_t idx = (tier < 3u) ? static_cast<std::size_t>(tier) : 2u;
    const std::int64_t rem64 = remainingDist;
    const std::int64_t absRem = (rem64 < 0) ? -rem64 : rem64;
    if (absRem < static_cast<std::int64_t>(brakingDist)) {
        const std::int64_t decel = static_cast<std::int64_t>(currentSpeed) -
                                   static_cast<std::int64_t>(cfg.accelSpeed[idx]);
        return clampI32(std::max<std::int64_t>(cfg.startSpeed[idx], decel));
    }
    const std::int64_t accel = static_cast<std::int64_t>(currentSpeed) +
                               static_cast<std::int64_t>(cfg.accelSpeed[idx]);
    return clampI32(std::min<std::int64_t>(cfg.maxSpeed[idx], accel));
}

std::int32_t pe32StepSpeechBoxSpeed2D(std::int32_t currentSpeed,
                                      std::int32_t targetSubX,
                                      std::int32_t targetSubY,
                                      std::int32_t curSubX,
                                      std::int32_t curSubY,
                                      std::uint32_t tier,
                                      const Pe32SpeechBoxConfig& cfg) noexcept {
    auto clampI32 = [](std::int64_t v) noexcept -> std::int32_t {
        return static_cast<std::int32_t>(std::clamp<std::int64_t>(
            v, std::numeric_limits<std::int32_t>::min(),
            std::numeric_limits<std::int32_t>::max()));
    };
    // Exact 0x00574591..0x00574617: 2D Chebyshev check against 8 * currentSpeed.
    const std::size_t idx = (tier < 3u) ? static_cast<std::size_t>(tier) : 2u;
    const std::int64_t absDx = std::abs(static_cast<std::int64_t>(targetSubX) -
                                        static_cast<std::int64_t>(curSubX));
    const std::int64_t absDy = std::abs(static_cast<std::int64_t>(targetSubY) -
                                        static_cast<std::int64_t>(curSubY));
    const std::int64_t brake = static_cast<std::int64_t>(currentSpeed) * 8ll;
    if (absDx < brake && absDy < brake) {
        const std::int64_t decel = static_cast<std::int64_t>(currentSpeed) -
                                   static_cast<std::int64_t>(cfg.accelSpeed[idx]);
        return clampI32(std::max<std::int64_t>(cfg.startSpeed[idx], decel));
    }
    const std::int64_t accel = static_cast<std::int64_t>(currentSpeed) +
                               static_cast<std::int64_t>(cfg.accelSpeed[idx]);
    return clampI32(std::min<std::int64_t>(cfg.maxSpeed[idx], accel));
}

Pe32SpeechBoxTickResult pe32TickSpeechBoxScrollAndDismiss(
    Pe32SpeechBoxState& state,
    std::int32_t mapWidthTiles,
    std::int32_t mapHeightTiles,
    const Pe32SpeechBoxConfig& cfg,
    const std::function<void(Pe32SpeechBoxState&)>& onTextScroll) {
    Pe32SpeechBoxTickResult result{};
    // Exact 0x0057442f..0x00574435: active gate (+0x21).
    if (!state.active)
        return result;

    const std::int64_t mapWSub = static_cast<std::int64_t>(mapWidthTiles) * 32;
    const std::int64_t mapHSub = static_cast<std::int64_t>(mapHeightTiles) * 32;

    // Exact 0x0057443b..0x00574453: increment frame counter (+0xba).
    ++state.frameCounter;

    const bool arrived = (state.curSubX == state.targetSubX &&
                          state.curSubY == state.targetSubY &&
                          state.curSubZ == state.targetSubZ);
    // Exact 0x00574451..0x0057447e: pan camera unless arrived or skipScroll (+0x60) != 0.
    if (!arrived && !state.skipScroll) {
        if (state.speed > 0) {
            std::int32_t distScratch = 0;
            const std::int32_t maxSteps = std::min<std::int32_t>(state.speed, 65536);
            for (std::int32_t step = 0; step < maxSteps; ++step) {
                state.ray.step(state.curSubX, state.curSubY, state.curSubZ, distScratch);
                if (mapWSub > 0 && mapWSub <= std::numeric_limits<std::int32_t>::max()) {
                    const auto w32 = static_cast<std::int32_t>(mapWSub);
                    if (state.curSubX < 0)
                        state.curSubX = static_cast<std::int32_t>(
                            static_cast<std::int64_t>(state.curSubX) + w32);
                    if (state.curSubX >= w32)
                        state.curSubX = static_cast<std::int32_t>(
                            static_cast<std::int64_t>(state.curSubX) - w32);
                }
                if (mapHSub > 0 && mapHSub <= std::numeric_limits<std::int32_t>::max()) {
                    const auto h32 = static_cast<std::int32_t>(mapHSub);
                    if (state.curSubY < 0)
                        state.curSubY = static_cast<std::int32_t>(
                            static_cast<std::int64_t>(state.curSubY) + h32);
                    if (state.curSubY >= h32)
                        state.curSubY = static_cast<std::int32_t>(
                            static_cast<std::int64_t>(state.curSubY) - h32);
                }
                result.cameraMoved = true;
                ++result.cameraStepsTaken;

                // Exact 0x005744ff..0x00574515: break on exact target coordinate match.
                if (state.curSubX == state.targetSubX &&
                    state.curSubY == state.targetSubY &&
                    state.curSubZ == state.targetSubZ) {
                    break;
                }

                // Exact 0x00574517..0x00574578: target-tile entry/exit overshoot latch (+0xbe).
                const bool sameTile =
                    (((state.targetSubX ^ state.curSubX) & ~0x1f) == 0) &&
                    (((state.targetSubY ^ state.curSubY) & ~0x1f) == 0) &&
                    (((state.targetSubZ ^ state.curSubZ) & ~0x0f) == 0);
                if (sameTile) {
                    if (!state.enteredTargetTile)
                        state.enteredTargetTile = true;
                } else if (state.enteredTargetTile) {
                    break;
                }
            }
        }

        // Exact 0x00574591..0x00574617: 2D Chebyshev 8*speed accel/decel step.
        state.speed = pe32StepSpeechBoxSpeed2D(
            state.speed, state.targetSubX, state.targetSubY,
            state.curSubX, state.curSubY, state.speedTier, cfg);
        return result;
    }

    // Exact 0x00574618..0x00574640: dismissal request (+0x22 != 0).
    if (state.closing) {
        state.active = false;
        state.closing = false;
        result.dismissed = true;
        result.newGameState = 2; // [0x5e16fc] = 2
        return result;
    }

    // Exact 0x00574641..0x0057468f: 2-frame text-scroll countdown ([0x5f08f4]) when +0x6d == 0.
    if (state.scrollComplete == 0) {
        const std::int32_t prevCount = state.scrollDelayCounter;
        if (state.scrollDelayCounter > std::numeric_limits<std::int32_t>::min())
            --state.scrollDelayCounter;
        if (prevCount == 0) {
            result.textScrolled = true;
            if (onTextScroll)
                onTextScroll(state);
            state.scrollDelayCounter = 2;
            if (!state.keepVoiceOpen) {
                state.voiceHandle = -1;
                result.voiceStopped = true;
            }
            return result;
        }
        if (state.scrollComplete == 0)
            return result;
    }

    // Exact 0x00574691..0x0057469c: latch readyToDismiss (+0x23 = 1).
    if (!state.readyToDismiss) {
        state.readyToDismiss = true;
        result.becameReadyToDismiss = true;
    }
    return result;
}

// ---------------------------------------------------------------------------
// 6. Effect 16-Way & 8-Way Compass Facing (0x00487d60, 0x00488010)
// ---------------------------------------------------------------------------

namespace {

// Exact 0x005c6258 .rdata double constant (0x404ca5dc1a63c0b1).
constexpr double kPe32RadToDegEffect = 57.29577951308;

void pe32ComputeEffectToroidalDelta(std::int32_t startSubX,
                                    std::int32_t startSubY,
                                    std::int32_t endSubX,
                                    std::int32_t endSubY,
                                    std::int32_t mapWidthTiles,
                                    std::int32_t mapHeightTiles,
                                    std::int32_t& outDx,
                                    std::int32_t& outDy) noexcept {
    // Exact 0x00487d68..0x00487e1e / 0x00488022..0x004880c7 shortest toroidal image.
    auto abs64 = [](std::int64_t v) noexcept { return v < 0 ? -v : v; };
    auto clampI32 = [](std::int64_t v) noexcept -> std::int32_t {
        return static_cast<std::int32_t>(std::clamp<std::int64_t>(
            v, std::numeric_limits<std::int32_t>::min(),
            std::numeric_limits<std::int32_t>::max()));
    };
    const std::int64_t wSub = static_cast<std::int64_t>(mapWidthTiles) * 32;
    const std::int64_t hSub = static_cast<std::int64_t>(mapHeightTiles) * 32;

    std::int64_t adjEndX = endSubX;
    if (wSub > 0) {
        const std::int64_t diffX = static_cast<std::int64_t>(startSubX) - static_cast<std::int64_t>(endSubX);
        const std::int64_t absDirect = abs64(diffX);
        const std::int64_t absPlusW = abs64(diffX + wSub);
        const std::int64_t absMinusW = abs64(diffX - wSub);
        if (absDirect > absPlusW)
            adjEndX -= wSub;
        if (absDirect > absMinusW)
            adjEndX += wSub;
    }

    std::int64_t adjEndY = endSubY;
    if (hSub > 0) {
        const std::int64_t diffY = static_cast<std::int64_t>(startSubY) - static_cast<std::int64_t>(endSubY);
        const std::int64_t absDirect = abs64(diffY);
        const std::int64_t absPlusH = abs64(diffY + hSub);
        const std::int64_t absMinusH = abs64(diffY - hSub);
        if (absDirect > absPlusH)
            adjEndY -= hSub;
        if (absDirect > absMinusH)
            adjEndY += hSub;
    }

    outDx = clampI32(adjEndX - static_cast<std::int64_t>(startSubX));
    outDy = clampI32(adjEndY - static_cast<std::int64_t>(startSubY));
}

} // namespace

void pe32UpdateEffectFacing16(std::int32_t startSubX,
                              std::int32_t startSubY,
                              std::int32_t endSubX,
                              std::int32_t endSubY,
                              std::int32_t mapWidthTiles,
                              std::int32_t mapHeightTiles,
                              std::uint32_t& facing16) noexcept {
    std::int32_t dx = 0;
    std::int32_t dy = 0;
    pe32ComputeEffectToroidalDelta(startSubX, startSubY, endSubX, endSubY,
                                   mapWidthTiles, mapHeightTiles, dx, dy);

    // Exact 0x00487e34..0x00487e90: vertical axis & zero-delta no-op.
    if (dx == 0) {
        if (dy == 0)
            return;
        facing16 = (dy > 0) ? 8u : 0u;
        return;
    }
    // Exact 0x00487e91..0x00487ed0: horizontal axis.
    if (dy == 0) {
        facing16 = (dx > 0) ? 4u : 12u;
        return;
    }

    // Exact 0x00487ed1..0x00487f2a: |trunc(atan(dy/dx) * 57.29577951308)| with
    // same-sign quadrant reflection (90 - deg).
    const double angleDeg =
        std::atan(static_cast<double>(dy) / static_cast<double>(dx)) * kPe32RadToDegEffect;
    std::int32_t deg = std::abs(static_cast<std::int32_t>(angleDeg));
    if ((dx < 0 && dy < 0) || (dx > 0 && dy > 0))
        deg = 90 - deg;

    // Exact 0x00487f2c..0x00487f7f: non-uniform 16-way isometric thresholds {12, 38, 52, 78, 90}.
    std::uint32_t dir = facing16;
    if (deg < 12)
        dir = 4u;
    else if (deg < 38)
        dir = 3u;
    else if (deg < 52)
        dir = 2u;
    else if (deg < 78)
        dir = 1u;
    else if (deg <= 90)
        dir = 0u;

    // Exact 0x00487f80..0x00487ff2: quadrant offsets (+4/+8/+12).
    if (dx > 0 && dy > 0)
        dir += 4u;
    else if (dx < 0 && dy > 0)
        dir += 8u;
    else if (dx < 0 && dy < 0)
        dir += 12u;

    // Exact 0x00487ff3..0x00488006: modulo-16 wrap (> 15 -> -16).
    if (dir > 15u)
        dir -= 16u;
    facing16 = dir;
}

std::uint32_t pe32ComputeEffectFacing8(std::int32_t startSubX,
                                       std::int32_t startSubY,
                                       std::int32_t endSubX,
                                       std::int32_t endSubY,
                                       std::int32_t mapWidthTiles,
                                       std::int32_t mapHeightTiles) noexcept {
    std::int32_t dx = 0;
    std::int32_t dy = 0;
    pe32ComputeEffectToroidalDelta(startSubX, startSubY, endSubX, endSubY,
                                   mapWidthTiles, mapHeightTiles, dx, dy);

    // Exact 0x004880e1..0x0048812e: vertical axis & zero-delta returns 0.
    if (dx == 0) {
        if (dy == 0)
            return 0u;
        return (dy > 0) ? 4u : 0u;
    }
    // Exact 0x0048812f..0x00488160: horizontal axis.
    if (dy == 0)
        return (dx > 0) ? 2u : 6u;

    // Exact 0x00488161..0x004881bc: |trunc(atan(dy/dx) * 57.29577951308)| with
    // same-sign quadrant reflection (90 - deg).
    const double angleDeg =
        std::atan(static_cast<double>(dy) / static_cast<double>(dx)) * kPe32RadToDegEffect;
    std::int32_t deg = std::abs(static_cast<std::int32_t>(angleDeg));
    if ((dx < 0 && dy < 0) || (dx > 0 && dy > 0))
        deg = 90 - deg;

    // Exact 0x004881bd..0x004881e1: 8-way thresholds {23, 68, 90}.
    std::uint32_t dir = 0u;
    if (deg < 23)
        dir = 2u;
    else if (deg < 68)
        dir = 1u;
    else if (deg <= 90)
        dir = 0u;

    // Exact 0x004881e2..0x0048823d: quadrant offsets (+2/+4/+6).
    if (dx > 0 && dy > 0)
        dir += 2u;
    else if (dx < 0 && dy > 0)
        dir += 4u;
    else if (dx < 0 && dy < 0)
        dir += 6u;

    // Exact 0x0048823e..0x00488246: modulo-8 wrap (> 7 -> -8).
    if (dir > 7u)
        dir -= 8u;
    return dir;
}

} // namespace mnm::game
