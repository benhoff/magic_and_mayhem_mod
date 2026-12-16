#include "pe32_evt_vm.hpp"

#include <cctype>
#include <string>

namespace mnm::game::simulation {
namespace {

std::string normalizeToken(std::string_view sv) {
    std::size_t a = 0;
    while (a < sv.size() &&
           (sv[a] == ' ' || sv[a] == '\t' || sv[a] == '\r' || sv[a] == '\n')) {
        ++a;
    }
    std::size_t b = sv.size();
    while (b > a &&
           (sv[b - 1] == ' ' || sv[b - 1] == '\t' || sv[b - 1] == '\r' || sv[b - 1] == '\n')) {
        --b;
    }
    std::string out;
    out.reserve(b - a);
    for (std::size_t i = a; i < b; ++i) {
        const unsigned char ch = static_cast<unsigned char>(sv[i]);
        out.push_back(static_cast<char>(std::toupper(ch)));
    }
    return out;
}

} // namespace

std::optional<Pe32EvtEventType> pe32EvtParseEventType(std::string_view token) noexcept {
    const std::string up = normalizeToken(token);
    if (up == "NULL")
        return Pe32EvtEventType::Null;
    if (up == "COMMAND")
        return Pe32EvtEventType::Command;
    if (up == "DIALOGUE")
        return Pe32EvtEventType::Dialogue;
    if (up == "DEPLOYMENT")
        return Pe32EvtEventType::Deployment;
    if (up == "PORTAL")
        return Pe32EvtEventType::Portal;
    if (up == "TRAP")
        return Pe32EvtEventType::Trap;
    if (up == "DIPLOMACY")
        return Pe32EvtEventType::Diplomacy;
    if (up == "EXPERIENCE")
        return Pe32EvtEventType::Experience;
    if (up == "FLAG")
        return Pe32EvtEventType::Flag;
    return std::nullopt;
}

std::optional<Pe32EvtDependentCharStatus> pe32EvtParseDependentCharStatus(
    std::string_view token) noexcept {
    const std::string up = normalizeToken(token);
    if (up == "NULL")
        return Pe32EvtDependentCharStatus::Null;
    if (up == "ALIVE_IN_BATTLE")
        return Pe32EvtDependentCharStatus::AliveInBattle;
    if (up == "DEAD_IN_BATTLE")
        return Pe32EvtDependentCharStatus::DeadInBattle;
    if (up == "ALIVE_IN_CAMPAIGN")
        return Pe32EvtDependentCharStatus::AliveInCampaign;
    if (up == "EXITED_FROM_BATTLE")
        return Pe32EvtDependentCharStatus::ExitedFromBattle;
    if (up == "DEAD_IN_CAMPAIGN")
        return Pe32EvtDependentCharStatus::DeadInCampaign;
    if (up == "DEPLOYED_IN_BATTLE")
        return Pe32EvtDependentCharStatus::DeployedInBattle;
    if (up == "NOT_ALIVE_IN_BATTLE")
        return Pe32EvtDependentCharStatus::NotAliveInBattle;
    return std::nullopt;
}

std::optional<Pe32EvtDependentArtefactStatus> pe32EvtParseDependentArtefactStatus(
    std::string_view token) noexcept {
    const std::string up = normalizeToken(token);
    if (up == "NULL")
        return Pe32EvtDependentArtefactStatus::Null;
    if (up == "EXISTS")
        return Pe32EvtDependentArtefactStatus::Exists;
    if (up == "POSSESSED")
        return Pe32EvtDependentArtefactStatus::Possessed;
    if (up == "NOT")
        return Pe32EvtDependentArtefactStatus::Not;
    if (up == "AT_LOCATION")
        return Pe32EvtDependentArtefactStatus::AtLocation;
    if (up == "USED")
        return Pe32EvtDependentArtefactStatus::Used;
    if (up == "PICKED_UP")
        return Pe32EvtDependentArtefactStatus::PickedUp;
    return std::nullopt;
}

std::optional<Pe32EvtInterfaceCommand> pe32EvtParseInterfaceCommand(
    std::string_view token) noexcept {
    const std::string up = normalizeToken(token);
    if (up == "NULL")
        return Pe32EvtInterfaceCommand::Null;
    if (up == "SPELL_SELECTED")
        return Pe32EvtInterfaceCommand::SpellSelected;
    if (up == "SPELL_CAST")
        return Pe32EvtInterfaceCommand::SpellCast;
    if (up == "CREATURE_SELECTED")
        return Pe32EvtInterfaceCommand::CreatureSelected;
    if (up == "MOVEMENT_ORDER")
        return Pe32EvtInterfaceCommand::MovementOrder;
    if (up == "FLYING_ORDER")
        return Pe32EvtInterfaceCommand::FlyingOrder;
    if (up == "ATTACK_ORDER")
        return Pe32EvtInterfaceCommand::AttackOrder;
    if (up == "DRAG_SELECTION")
        return Pe32EvtInterfaceCommand::DragSelection;
    if (up == "ROOF_REMOVAL")
        return Pe32EvtInterfaceCommand::RoofRemoval;
    if (up == "MAP_ROTATED")
        return Pe32EvtInterfaceCommand::MapRotated;
    return std::nullopt;
}

bool pe32EvtTimeWindowAllows(std::uint64_t gameTick,
                             std::uint32_t timeElapsed,
                             std::uint32_t timeLimit) noexcept {
    if (timeElapsed != 0u && gameTick < static_cast<std::uint64_t>(timeElapsed))
        return false;
    if (timeLimit != 0u && gameTick > static_cast<std::uint64_t>(timeLimit))
        return false;
    return true;
}

bool pe32EvtDependencyGroupAllows(const std::vector<Pe32EvtState>& depStates,
                                  bool requireCompleted,
                                  bool requireAll) noexcept {
    if (depStates.empty())
        return true;
    if (requireAll) {
        for (Pe32EvtState s : depStates) {
            const bool match =
                requireCompleted ? (s == Pe32EvtState::Completed) : (s != Pe32EvtState::Completed);
            if (!match)
                return false;
        }
        return true;
    }
    for (Pe32EvtState s : depStates) {
        const bool match =
            requireCompleted ? (s == Pe32EvtState::Completed) : (s != Pe32EvtState::Completed);
        if (match)
            return true;
    }
    return false;
}

bool pe32EvtDifficultyAllows(std::int32_t difficulty,
                             std::int32_t minDifficulty,
                             std::int32_t maxDifficulty) noexcept {
    if (minDifficulty != -1 && difficulty < minDifficulty)
        return false;
    if (maxDifficulty != -1 && difficulty > maxDifficulty)
        return false;
    return true;
}

bool pe32EvtFlagGatesAllow(const std::array<std::uint8_t, kPe32EvtFlagArraySize>& flags,
                           std::int32_t flagSet,
                           std::int32_t flagClear) noexcept {
    if (flagSet != -1) {
        if (!pe32EvtFlagIndexValid(flagSet) || flags[static_cast<std::size_t>(flagSet)] == 0u)
            return false;
    }
    if (flagClear != -1) {
        if (!pe32EvtFlagIndexValid(flagClear) || flags[static_cast<std::size_t>(flagClear)] != 0u)
            return false;
    }
    return true;
}

bool pe32EvtShouldEnterPrePause(Pe32EvtEventType eventType, std::int32_t prePause) noexcept {
    if (eventType == Pe32EvtEventType::Command)
        return false;
    return prePause > 0;
}

Pe32EvtFlagActionResult pe32EvtExecuteFlagAction(
    std::array<std::uint8_t, kPe32EvtFlagArraySize>& flags,
    std::int32_t clearFlag,
    std::int32_t setFlag) noexcept {
    Pe32EvtFlagActionResult res{};
    if (pe32EvtFlagIndexValid(clearFlag)) {
        flags[static_cast<std::size_t>(clearFlag)] = 0u;
        res.clearedIndex = clearFlag;
    }
    if (pe32EvtFlagIndexValid(setFlag)) {
        flags[static_cast<std::size_t>(setFlag)] = 1u;
        res.setIndex = setFlag;
    }
    return res;
}

Pe32EvtCompletionTransition pe32EvtCompleteEventTransition(std::int32_t remainingActions,
                                                           std::int32_t postPause,
                                                           std::int32_t soundDelay) noexcept {
    if (postPause > 0 || soundDelay > 0) {
        return Pe32EvtCompletionTransition{Pe32EvtState::PostPause, remainingActions, false};
    }
    if (remainingActions == -1) {
        return Pe32EvtCompletionTransition{Pe32EvtState::Idle, -1, true};
    }
    if (remainingActions <= 0) {
        return Pe32EvtCompletionTransition{Pe32EvtState::Completed, 0, false};
    }
    const std::int32_t nextRemaining = remainingActions - 1;
    if (nextRemaining > 0) {
        return Pe32EvtCompletionTransition{Pe32EvtState::Idle, nextRemaining, true};
    }
    return Pe32EvtCompletionTransition{Pe32EvtState::Completed, 0, false};
}

} // namespace mnm::game::simulation
