#include "pe32_iso_drowning_speech.hpp"

#include <algorithm>
#include <cctype>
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
    const std::int32_t half = mapSubExtent >> 1;
    if (delta >= half)
        delta -= mapSubExtent;
    if (delta < -half)
        delta += mapSubExtent;
    return delta;
}

Pe32ScreenPoint pe32ProjectSubTile(std::int32_t worldSubX,
                                   std::int32_t worldSubY,
                                   std::int32_t worldSubZ,
                                   const Pe32IsoCamera& camera) noexcept {
    const std::int32_t cx = camera.viewLeft + pe32TruncDiv2(camera.viewWidth);
    std::int32_t cy = camera.viewTop + pe32TruncDiv2(camera.viewHeight);

    const std::int32_t camSubX = (camera.camTileX * 32) + camera.camOffX + 16;
    const std::int32_t camSubY = (camera.camTileY * 32) + camera.camOffY + 16;
    const std::int32_t camSubZ = (camera.camTileZ * 16) + camera.camOffZ;

    const std::int32_t dx = pe32WrapSignedSubTile(camSubX - worldSubX, camera.mapTilesW * 32);
    const std::int32_t dy = pe32WrapSignedSubTile(camSubY - worldSubY, camera.mapTilesH * 32);
    const std::int32_t dz = camSubZ - worldSubZ;
    cy += dz;

    switch (camera.rotation) {
    case 0u:
        return {cx + (dy - dx), cy - pe32TruncDiv2(dx + dy)};
    case 1u:
        return {cx - (dx + dy), cy + pe32TruncDiv2(dx - dy)};
    case 2u:
        return {cx + (dx - dy), cy + pe32TruncDiv2(dx + dy)};
    case 3u:
        return {cx + (dx + dy), cy - pe32TruncDiv2(dx - dy)};
    default:
        return {cx, cy};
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
    const std::int32_t topZ = z + height - 1;
    switch (swimmingAbility) {
    case 0:
    case 1:
        return topZ < waterLevel;
    case 2:
        if (topZ < waterLevel - 1)
            return true;
        if (topZ == waterLevel - 1)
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
                                      std::int32_t defaultIfMissing) noexcept {
    if (!rawValue.has_value())
        return defaultIfMissing;
    return std::clamp<std::int32_t>(*rawValue, 0, 25);
}

Pe32RecoveryTimersConfig canonicalPe32RecoveryTimersConfig() noexcept {
    return Pe32RecoveryTimersConfig{};
}

Pe32RecoveryTimersConfig parsePe32RecoveryTimersConfigFromChaosCfg(std::string_view iniText) {
    Pe32RecoveryTimersConfig cfg;
    const IniSections sections = parseIniSections(iniText);

    // 0x004e7c42: missing default = 5, present value clamped [0, 25].
    cfg.poisonDelay = pe32ClampPoisonOrMrDelay(
        findInt(sections, "POISON_POINTS", "POISONDELAY"), 5);

    // 0x004e7ccd: missing default = 30, present value clamped [0, 25] (retail 60 -> 25).
    cfg.mrDelay = pe32ClampPoisonOrMrDelay(
        findInt(sections, "MR_RECOVERY", "MRDELAY"), 30);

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
    const std::int32_t dz = attackerZ - defenderZ;
    std::int32_t bonus = 0;
    if (dz > 0)
        bonus += modifiers.relativeHeightFp;
    else if (dz < 0)
        bonus -= modifiers.relativeHeightFp;

    bonus += modifiers.relativeFacingFp[relativeOctant & 7u];

    if (hasImpetus) {
        hasImpetus = false;
        bonus += pe32ChargeImpetusFp256(momentum, modifiers.impetusFp);
    }
    return bonus;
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
    const std::size_t idx = (tier < 3u) ? static_cast<std::size_t>(tier) : 2u;
    const std::int64_t rem64 = remainingDist;
    const std::int64_t absRem = (rem64 < 0) ? -rem64 : rem64;
    if (absRem < static_cast<std::int64_t>(brakingDist)) {
        const std::int64_t decel = static_cast<std::int64_t>(currentSpeed) -
                                   static_cast<std::int64_t>(cfg.accelSpeed[idx]);
        return static_cast<std::int32_t>(
            std::max<std::int64_t>(cfg.startSpeed[idx], decel));
    }
    const std::int64_t accel = static_cast<std::int64_t>(currentSpeed) +
                               static_cast<std::int64_t>(cfg.accelSpeed[idx]);
    return static_cast<std::int32_t>(
        std::min<std::int64_t>(cfg.maxSpeed[idx], accel));
}

} // namespace mnm::game
