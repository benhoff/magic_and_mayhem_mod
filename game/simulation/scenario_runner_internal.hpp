#pragma once
#include "scenario_runner.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>

namespace mnm::game::scenario_detail {


inline std::string trim(std::string_view sv) {
    std::size_t a = 0;
    while (a < sv.size() && (sv[a] == ' ' || sv[a] == '\t' || sv[a] == '\r' || sv[a] == '\n'))
        ++a;
    std::size_t b = sv.size();
    while (b > a && (sv[b - 1] == ' ' || sv[b - 1] == '\t' || sv[b - 1] == '\r' || sv[b - 1] == '\n'))
        --b;
    return std::string(sv.substr(a, b - a));
}

inline std::string asciiLower(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z')
            c = char(c - 'A' + 'a');
    }
    return out;
}

inline std::string asciiUpper(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) {
        if (c >= 'a' && c <= 'z')
            c = char(c - 'a' + 'A');
    }
    return out;
}

inline bool equalsIgnoreCase(std::string_view a, std::string_view b) {
    return asciiLower(trim(a)) == asciiLower(trim(b));
}

inline std::string extractEvtName(const assets::EvtArea& area) {
    std::string out;
    for (std::uint8_t byte : area.nameBytes) {
        if (byte == 0)
            break;
        out.push_back(static_cast<char>(byte));
    }
    return out;
}

inline Point transformSectionPoint(const std::array<std::int32_t, 3>& local,
                            const Point& sectionOrigin,
                            int rotation,
                            int sectionWidth,
                            int sectionHeight) {
    auto clampI32 = [](std::int64_t v) noexcept -> std::int32_t {
        return static_cast<std::int32_t>(std::clamp<std::int64_t>(
            v, std::numeric_limits<std::int32_t>::min(),
            std::numeric_limits<std::int32_t>::max()));
    };
    const int rot = ((rotation % 4) + 4) % 4;
    std::int64_t rx = local[0];
    std::int64_t ry = local[1];
    switch (rot) {
    case 1:
        rx = (static_cast<std::int64_t>(sectionHeight) - 1) - local[1];
        ry = local[0];
        break;
    case 2:
        rx = (static_cast<std::int64_t>(sectionWidth) - 1) - local[0];
        ry = (static_cast<std::int64_t>(sectionHeight) - 1) - local[1];
        break;
    case 3:
        rx = local[1];
        ry = (static_cast<std::int64_t>(sectionWidth) - 1) - local[0];
        break;
    case 0:
    default:
        break;
    }
    return Point{
        clampI32(static_cast<std::int64_t>(sectionOrigin.x) + rx),
        clampI32(static_cast<std::int64_t>(sectionOrigin.y) + ry),
        clampI32(static_cast<std::int64_t>(sectionOrigin.z) + local[2]),
    };
}

inline simulation::Pe32EvtEventType toPe32EventType(assets::ScenarioEventType type) noexcept {
    switch (type) {
    case assets::ScenarioEventType::none:
        return simulation::Pe32EvtEventType::Null;
    case assets::ScenarioEventType::command:
        return simulation::Pe32EvtEventType::Command;
    case assets::ScenarioEventType::dialogue:
        return simulation::Pe32EvtEventType::Dialogue;
    case assets::ScenarioEventType::deployment:
        return simulation::Pe32EvtEventType::Deployment;
    case assets::ScenarioEventType::portal:
        return simulation::Pe32EvtEventType::Portal;
    case assets::ScenarioEventType::trap:
        return simulation::Pe32EvtEventType::Trap;
    case assets::ScenarioEventType::diplomacy:
        return simulation::Pe32EvtEventType::Diplomacy;
    case assets::ScenarioEventType::experience:
        return simulation::Pe32EvtEventType::Experience;
    case assets::ScenarioEventType::flag:
        return simulation::Pe32EvtEventType::Flag;
    case assets::ScenarioEventType::unknown:
    default:
        return simulation::Pe32EvtEventType::UnusedGap;
    }
}

inline simulation::Pe32EvtDependentCharStatus toPe32CharStatus(ScenarioCharacterStatus status) noexcept {
    switch (status) {
    case ScenarioCharacterStatus::aliveInBattle:
        return simulation::Pe32EvtDependentCharStatus::AliveInBattle;
    case ScenarioCharacterStatus::deadInBattle:
        return simulation::Pe32EvtDependentCharStatus::DeadInBattle;
    case ScenarioCharacterStatus::exitedFromBattle:
        return simulation::Pe32EvtDependentCharStatus::ExitedFromBattle;
    case ScenarioCharacterStatus::aliveInCampaign:
        return simulation::Pe32EvtDependentCharStatus::AliveInCampaign;
    case ScenarioCharacterStatus::deadInCampaign:
        return simulation::Pe32EvtDependentCharStatus::DeadInCampaign;
    }
    return simulation::Pe32EvtDependentCharStatus::Null;
}

inline bool matchesCharacterStatus(ScenarioCharacterStatus actual, std::string_view expectedRaw) {
    const auto parsed = simulation::pe32EvtParseDependentCharStatus(expectedRaw);
    if (!parsed)
        return false;
    return simulation::pe32EvtDependentCharStatusMatches(toPe32CharStatus(actual), *parsed);
}

inline std::int32_t pe32RemainingBeforeDecrement(const assets::ScenarioEvent& ev,
                                          std::uint32_t actionsExecutedAfterFire) noexcept {
    const std::int32_t limit = ev.numberOfActions.value_or(1);
    if (limit < 0)
        return -1;
    if (limit == 0)
        return 0;
    const std::int64_t rem =
        static_cast<std::int64_t>(limit) - static_cast<std::int64_t>(actionsExecutedAfterFire) + 1;
    if (rem <= 0)
        return 0;
    return static_cast<std::int32_t>(std::min<std::int64_t>(
        rem, std::numeric_limits<std::int32_t>::max()));
}

template <typename SlotT>
void applyPe32CompleteEvent(const assets::ScenarioEvent& ev,
                            SlotT& slot,
                            bool applyPostWait) noexcept {
    const std::int32_t postPause =
        applyPostWait ? std::max<std::int32_t>(0, ev.postPause.value_or(0)) : 0;
    const std::int32_t soundDelay =
        applyPostWait ? std::max<std::int32_t>(0, ev.soundDelay.value_or(0)) : 0;
    const std::int32_t rem = pe32RemainingBeforeDecrement(ev, slot.actionsExecuted);
    const auto tr = simulation::pe32EvtCompleteEventTransition(rem, postPause, soundDelay);
    if (tr.nextState == simulation::Pe32EvtState::PostPause) {
        slot.postPauseRemaining = std::max(postPause, soundDelay);
        slot.completed = false;
    } else if (tr.nextState == simulation::Pe32EvtState::Completed) {
        slot.postPauseRemaining = 0;
        slot.completed = true;
    } else {
        slot.postPauseRemaining = 0;
        slot.completed = false;
    }
}

// Exact Chaos.exe 0x00565aff / 0x00565b47 -> 0x004f4b30 (Map::Distance) / 2:
// toroidal XY + 3D octile distance (2*max + mid + min) / 2 in tiles.
inline std::int32_t pe32EvtDistanceTiles(const Point& a, const Point& b, int mapW, int mapH) {
    const std::int64_t ax = a.x, bx = b.x;
    const std::int64_t ay = a.y, by = b.y;
    const std::int64_t az = a.z, bz = b.z;
    std::int64_t dx = ax >= bx ? (ax - bx) : (bx - ax);
    std::int64_t dy = ay >= by ? (ay - by) : (by - ay);
    const std::int64_t dz = az >= bz ? (az - bz) : (bz - az);
    if (mapW > 0) {
        dx %= static_cast<std::int64_t>(mapW);
        if (dx > mapW / 2)
            dx = static_cast<std::int64_t>(mapW) - dx;
    }
    if (mapH > 0) {
        dy %= static_cast<std::int64_t>(mapH);
        if (dy > mapH / 2)
            dy = static_cast<std::int64_t>(mapH) - dy;
    }
    std::array<std::int64_t, 3> d{{dx, dy, dz}};
    std::sort(d.begin(), d.end());
    const std::int64_t oct = (d[2] * 2 + d[1] + d[0]) / 2;
    return static_cast<std::int32_t>(std::min<std::int64_t>(
        oct, std::numeric_limits<std::int32_t>::max()));
}

inline bool actorPossessesArtefact(const ScenarioActorState& actor, std::int32_t artefactId) {
    return std::find(actor.artefacts.begin(), actor.artefacts.end(), artefactId) !=
           actor.artefacts.end();
}

inline std::optional<bool> parseBoolToken(std::string_view raw) {
    const std::string low = asciiLower(trim(raw));
    if (low == "true" || low == "1" || low == "yes")
        return true;
    if (low == "false" || low == "0" || low == "no")
        return false;
    return std::nullopt;
}

inline std::optional<std::int32_t> parseSignedIntToken(std::string_view raw) {
    const std::string s = trim(raw);
    if (s.empty())
        return std::nullopt;
    std::size_t i = 0;
    bool neg = false;
    if (s[i] == '+' || s[i] == '-') {
        neg = (s[i] == '-');
        ++i;
    }
    if (i == s.size())
        return std::nullopt;
    std::int64_t val = 0;
    for (; i < s.size(); ++i) {
        if (s[i] < '0' || s[i] > '9')
            return std::nullopt;
        val = val * 10 + (s[i] - '0');
        if (val > 0x7fffffffLL)
            return std::nullopt;
    }
    return static_cast<std::int32_t>(neg ? -val : val);
}

inline bool isStandaloneLegacyDiplomacyPair(const assets::ScenarioEvent& ev) {
    return ev.type == assets::ScenarioEventType::diplomacy &&
           !ev.diplomacy.diplomacyArmy.has_value() &&
           !ev.diplomacy.friendlyArmy.has_value() &&
           !ev.diplomacy.hostileArmy.has_value() &&
           !ev.conditions.viewArmy.has_value();
}


} // namespace mnm::game::scenario_detail
