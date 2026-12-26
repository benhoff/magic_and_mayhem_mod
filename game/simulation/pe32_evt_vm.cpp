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

namespace {

bool pe32HermesLinkAdmitted(const Pe32EvtHermesRegionLink& link,
                            const Pe32EvtHermesCaps& caps) noexcept {
    if (link.cost == 0)
        return false;
    const std::int32_t w = caps.width;
    if (w < 0 || w > 2)
        return false;
    auto capPass = [&](std::size_t base) noexcept -> bool {
        return link.clearance[base] != 0 &&
               static_cast<std::int32_t>(link.clearance[base + static_cast<std::size_t>(w)]) >=
                   caps.height;
    };
    // Exact 0x0056733b..0x005673a9 & 0x005684b9..0x0056852b:
    // ground (+0x08), flying (+0x0b), moveCategory 1/2/3.
    if (capPass(0u) || (caps.canFly && capPass(3u)))
        return true;
    if (caps.moveCategory == 3)
        return capPass(9u);
    if (caps.moveCategory == 2)
        return capPass(6u);
    if (caps.moveCategory == 1) {
        return capPass(12u) &&
               static_cast<std::int32_t>(link.clearance[14u + static_cast<std::size_t>(w)]) <=
                   caps.height;
    }
    return false;
}

} // namespace

Pe32EvtHermesAtCharacterOutcome pe32EvtResolveHermesAtCharacterTarget(
    std::int32_t speakerX,
    std::int32_t speakerY,
    std::int32_t speakerZ,
    const Pe32EvtHermesCaps& speakerCaps,
    const std::vector<Pe32EvtHermesRegionLink>& regionLinks) noexcept {
    Pe32EvtHermesAtCharacterOutcome out{};
    out.targetX = speakerX;
    out.targetY = speakerY;
    out.targetZ = speakerZ;

    const std::size_t limit =
        regionLinks.size() < kPe32HermesMaxRegionLinks ? regionLinks.size() : kPe32HermesMaxRegionLinks;
    for (std::size_t i = 0; i < limit; ++i) {
        const auto& link = regionLinks[i];
        if (!pe32HermesLinkAdmitted(link, speakerCaps))
            continue;
        out.usedNeighborRegion = true;
        out.chosenRegionId = link.targetRegionId;
        out.targetX = link.targetX;
        out.targetY = link.targetY;
        out.targetZ = link.targetZ;
        break;
    }
    return out;
}

Pe32EvtHermesDepartureOutcome pe32EvtEvaluateHermesDeparture(
    std::string_view speakerCharacterName,
    bool hermesWait,
    std::int32_t hermesX,
    std::int32_t hermesY,
    std::int32_t mapZ,
    const Pe32EvtHermesCaps& caps,
    const std::vector<Pe32EvtHermesRegionLink>& regionLinks) noexcept {
    Pe32EvtHermesDepartureOutcome out{};
    // Exact 0x00568330..0x00568376: literal "Hermes" match and event+0x368 (HermesWait) == 0.
    if (speakerCharacterName != "Hermes" || hermesWait || mapZ <= 0)
        return out;

    // Exact 0x005683ac..0x005683cc: default destination is (hermesX, hermesY, mapZ - 1).
    out.shouldDepart = true;
    out.destinationX = hermesX;
    out.destinationY = hermesY;
    out.destinationZ = mapZ - 1;

    const std::size_t limit =
        regionLinks.size() < kPe32HermesMaxRegionLinks ? regionLinks.size() : kPe32HermesMaxRegionLinks;
    for (std::size_t i = 0; i < limit; ++i) {
        const auto& link = regionLinks[i];
        if (!pe32HermesLinkAdmitted(link, caps))
            continue;

        // Exact 0x00568555..0x00568578: target region node+0x20c (parameter) != 0.
        if (link.targetParameter != 0u) {
            out.usedNeighborRegion = true;
            out.chosenRegionId = link.targetRegionId;
            out.destinationX = link.targetX;
            out.destinationY = link.targetY;
            break;
        }
    }

    return out;
}

Pe32EvtPoint3D pe32EvtFindLocationCenter(Pe32EvtPoint3D first,
                                         Pe32EvtPoint3D second,
                                         std::int32_t mapWidth,
                                         std::int32_t mapHeight) noexcept {
    auto axisMidpoint = [](std::int32_t a, std::int32_t b, std::int32_t extent) noexcept -> std::int32_t {
        const std::int64_t a64 = static_cast<std::int64_t>(a);
        const std::int64_t b64 = static_cast<std::int64_t>(b);
        if (a <= b || extent <= 0) {
            return static_cast<std::int32_t>((a64 + b64) / 2);
        }
        const std::int64_t ext64 = static_cast<std::int64_t>(extent);
        std::int64_t mid = (a64 + b64 + ext64) / 2;
        if (mid >= ext64) {
            mid %= ext64;
        }
        return static_cast<std::int32_t>(mid);
    };
    return Pe32EvtPoint3D{
        axisMidpoint(first.x, second.x, mapWidth),
        axisMidpoint(first.y, second.y, mapHeight),
        first.z,
    };
}

bool pe32EvtInterfaceCommandArgMatches(Pe32EvtInterfaceCommand cmd,
                                       std::int32_t expectedSpell,
                                       std::int32_t expectedCreature,
                                       std::int32_t arg1Spell,
                                       std::int32_t arg2Creature) noexcept {
    switch (cmd) {
    case Pe32EvtInterfaceCommand::Null:
        return false;
    case Pe32EvtInterfaceCommand::SpellSelected:
    case Pe32EvtInterfaceCommand::SpellCast:
        return expectedSpell == -1 || arg1Spell == expectedSpell;
    case Pe32EvtInterfaceCommand::CreatureSelected:
    case Pe32EvtInterfaceCommand::MovementOrder:
    case Pe32EvtInterfaceCommand::AttackOrder:
    case Pe32EvtInterfaceCommand::DragSelection:
        return expectedCreature == -1 || arg2Creature == expectedCreature;
    case Pe32EvtInterfaceCommand::FlyingOrder:
    case Pe32EvtInterfaceCommand::RoofRemoval:
    case Pe32EvtInterfaceCommand::MapRotated:
        return true;
    }
    return false;
}

Pe32EvtActorDeathOutcome pe32EvtEvaluateActorDeath(std::int32_t speciesId,
                                                   Pe32EvtDependentCharStatus currentStatus,
                                                   bool keyCharacter) noexcept {
    Pe32EvtActorDeathOutcome out{};
    if (speciesId == kPe32EvtHermesSpeciesId) {
        out.suppressNormalDeath = true;
        out.fireDeathEvents = false;
        out.nextStatus = currentStatus;
        out.triggerMissionDefeat = false;
        return out;
    }
    if (currentStatus == Pe32EvtDependentCharStatus::ExitedFromBattle) {
        out.suppressNormalDeath = true;
        out.fireDeathEvents = true;
        out.nextStatus = Pe32EvtDependentCharStatus::ExitedFromBattle;
        out.triggerMissionDefeat = false;
        return out;
    }
    out.suppressNormalDeath = false;
    out.fireDeathEvents = true;
    out.nextStatus = Pe32EvtDependentCharStatus::DeadInBattle;
    out.triggerMissionDefeat = keyCharacter;
    return out;
}

bool pe32EvtIsCorneliusExitGateEvent(bool valid,
                                     Pe32EvtState state,
                                     Pe32EvtEventType eventType,
                                     std::string_view dependentCharacter,
                                     Pe32EvtDependentCharStatus dependentStatus,
                                     std::string_view speakingCharacter,
                                     std::string_view playerName) noexcept {
    if (!valid || state != Pe32EvtState::Idle)
        return false;
    if (eventType != Pe32EvtEventType::Dialogue)
        return false;
    if (dependentStatus != Pe32EvtDependentCharStatus::ExitedFromBattle)
        return false;
    const std::string target = normalizeToken(playerName);
    if (target.empty())
        return false;
    return normalizeToken(dependentCharacter) == target &&
           normalizeToken(speakingCharacter) == target;
}

bool pe32EvtPointInRegionBox(Pe32EvtPoint3D point,
                             Pe32EvtPoint3D minPoint,
                             Pe32EvtPoint3D maxPoint,
                             bool checkZ) noexcept {
    // Exact 0x0056b6f3..0x0056b719: X bounds with toroidal wrap when minPoint.x > maxPoint.x.
    const bool inX = (minPoint.x <= maxPoint.x)
                         ? (point.x >= minPoint.x && point.x <= maxPoint.x)
                         : (point.x >= minPoint.x || point.x <= maxPoint.x);
    if (!inX)
        return false;
    // Exact 0x0056b71b..0x0056b739: Y bounds with toroidal wrap when minPoint.y > maxPoint.y.
    const bool inY = (minPoint.y <= maxPoint.y)
                         ? (point.y >= minPoint.y && point.y <= maxPoint.y)
                         : (point.y >= minPoint.y || point.y <= maxPoint.y);
    if (!inY)
        return false;
    // Exact 0x0056b73b..0x0056b750: Z bounds (non-wrapping inclusive [minZ, maxZ]).
    if (checkZ && (point.z < minPoint.z || point.z > maxPoint.z))
        return false;
    return true;
}

bool pe32EvtIsPointInNamedRegion(const std::vector<Pe32EvtRegionBox>& regions,
                                 std::string_view regionName,
                                 Pe32EvtPoint3D point,
                                 bool caseSensitive) noexcept {
    // Exact 0x0056b690..0x0056b781: scans 0x48-byte boxes at [0x6cbb52] (count [0x6cbb56]),
    // matching box->name (+0x18) and testing toroidal XY + inclusive Z bounds.
    const std::string normalizedTarget = caseSensitive ? std::string{} : normalizeToken(regionName);
    for (const auto& box : regions) {
        const bool nameMatch =
            caseSensitive ? (box.name == regionName) : (normalizeToken(box.name) == normalizedTarget);
        if (!nameMatch)
            continue;
        if (pe32EvtPointInRegionBox(point, box.minPoint, box.maxPoint, true))
            return true;
    }
    return false;
}

bool pe32EvtArmyHasSpellCount(const std::vector<Pe32EvtArmyCreatureInventory>& creatures,
                              std::int32_t targetArmyIndex,
                              std::int32_t targetId,
                              std::int32_t minCount) noexcept {
    // Exact 0x0056bea0..0x0056bf88:
    //   - Rejects unresolved army (ebp == nullptr -> targetArmyIndex < 0).
    //   - Scans all creatures with active (+0x04 != 0), health (+0xe4 != 0),
    //     armyIndex (+0x174) == targetArmyIndex, and slotCount (+0x178) != 0.
    //   - Scans up to 42 (0x2a) slots (+0x17c, stride 0x18): slot+0x14 != 0 && slot+0x00 == targetId.
    //   - Final gate (0x0056bf6b..0x0056bf74): count != 0 && count >= minCount.
    if (targetArmyIndex < 0)
        return false;
    std::int32_t count = 0;
    for (const auto& c : creatures) {
        if (!c.active || c.health == 0 || c.armyIndex != targetArmyIndex || c.slotCount == 0)
            continue;
        const std::size_t slotLimit =
            c.slots.size() < kPe32EvtInventorySlotCount ? c.slots.size() : kPe32EvtInventorySlotCount;
        for (std::size_t i = 0; i < slotLimit; ++i) {
            if (c.slots[i].active != 0 && c.slots[i].itemId == targetId) {
                ++count;
                if (count >= minCount)
                    break;
            }
        }
        if (count != 0 && count >= minCount)
            break;
    }
    return count != 0 && count >= minCount;
}

bool pe32EvtIsInterfaceCommandRestricted(const std::vector<Pe32EvtTutorialGateEvent>& events,
                                         Pe32EvtInterfaceCommand cmd,
                                         std::int32_t arg1Spell,
                                         std::int32_t arg2Creature) noexcept {
    // Exact 0x0056c1b0..0x0056c283 (jump table 0x0056c268):
    // Find first valid, active (state == 1), DIALOGUE (type == 2) event with
    // tutorialCommand (+0x470) != 0.
    const Pe32EvtTutorialGateEvent* activeGate = nullptr;
    for (const auto& ev : events) {
        if (ev.valid && ev.state == Pe32EvtState::PrePause &&
            ev.eventType == Pe32EvtEventType::Dialogue &&
            ev.tutorialCommand != Pe32EvtInterfaceCommand::Null) {
            activeGate = &ev;
            break;
        }
    }
    if (!activeGate)
        return false; // 0x0056c1e9: no active tutorial dialogue -> allowed (0).

    if (activeGate->tutorialCommand != cmd)
        return true; // 0x0056c1fa..0x0056c1ff: mismatched command -> restricted (1).

    // Exact 0x0056c201..0x0056c262 (7-entry jump table 0x0056c268 for cmd 1..7):
    switch (cmd) {
    case Pe32EvtInterfaceCommand::SpellSelected: // slot 0 -> 0x0056c20e
    case Pe32EvtInterfaceCommand::SpellCast:     // slot 1 -> 0x0056c20e
        if (activeGate->tutorialSpell == -1 || arg1Spell == activeGate->tutorialSpell)
            return false;
        return true;
    case Pe32EvtInterfaceCommand::CreatureSelected: // slot 2 -> 0x0056c22b
    case Pe32EvtInterfaceCommand::MovementOrder:    // slot 3 -> 0x0056c22b
    case Pe32EvtInterfaceCommand::AttackOrder:      // slot 5 -> 0x0056c248
    case Pe32EvtInterfaceCommand::DragSelection:    // slot 6 -> 0x0056c22b
        if (activeGate->tutorialSelected == -1 || arg2Creature == activeGate->tutorialSelected)
            return false;
        return true;
    case Pe32EvtInterfaceCommand::FlyingOrder: // slot 4 -> 0x0056c260 (returns 1)
    case Pe32EvtInterfaceCommand::RoofRemoval: // > 6 -> ja 0x0056c260 (returns 1)
    case Pe32EvtInterfaceCommand::MapRotated:  // > 6 -> ja 0x0056c260 (returns 1)
    case Pe32EvtInterfaceCommand::Null:
        return true;
    }
    return true;
}

Pe32EvtTrigger10Result pe32EvtProcessTriggerType10(bool skipDialogueChain,
                                                   std::vector<Pe32EvtTrigger10Event>& events,
                                                   std::size_t maxSkipSteps) noexcept {
    Pe32EvtTrigger10Result out{};
    if (events.empty())
        return out;

    if (skipDialogueChain) {
        // Exact 0x0056810d..0x00568183: skip-chain mode ([this+0x24] != 0).
        // Repeatedly completes the first eligible idle DIALOGUE with prePause == 0
        // and conditionsSatisfied == true, restarting from index 0 while postPause == 0.
        std::size_t steps = 0u;
        while (steps < maxSkipSteps) {
            bool matched = false;
            bool shouldRestart = false;
            for (std::size_t i = 0; i < events.size(); ++i) {
                auto& ev = events[i];
                if (!pe32EvtTriggerType10Eligible(ev.valid, ev.eventType, ev.state))
                    continue;
                if (!ev.conditionsSatisfied || ev.prePause != 0)
                    continue;
                matched = true;
                ++steps;
                const auto tr = pe32EvtCompleteEventTransition(
                    ev.remainingActions, ev.postPause, ev.soundDelay);
                ev.state = tr.nextState;
                ev.remainingActions = tr.nextRemainingActions;
                out.skippedCompletedIndices.push_back(i);
                // Exact 0x00568176..0x0056817b: restart scan from 0 iff postPause == 0.
                shouldRestart = (ev.postPause == 0);
                break;
            }
            if (!matched || !shouldRestart)
                break;
        }
        out.keepDialogueBoxOpen = false;
        return out;
    }

    // Exact 0x00568184..0x005681ef: normal chain mode ([this+0x24] == 0).
    // Executes the first eligible idle DIALOGUE passing CheckEventConditions via
    // ExecuteEvent (0x00566d80) and returns 1 iff prePause == 0.
    for (std::size_t i = 0; i < events.size(); ++i) {
        auto& ev = events[i];
        if (!pe32EvtTriggerType10Eligible(ev.valid, ev.eventType, ev.state))
            continue;
        if (!ev.conditionsSatisfied)
            continue;
        out.executedIndex = i;
        ev.state = Pe32EvtState::PrePause; // Active (state == 1) in ExecuteEvent/PrePause
        out.keepDialogueBoxOpen = (ev.prePause == 0);
        return out;
    }
    out.keepDialogueBoxOpen = false;
    return out;
}

std::optional<Pe32EvtDestinationType> pe32EvtParseDestinationType(std::string_view token) noexcept {
    const std::string up = normalizeToken(token);
    if (up == "NONE" || up == "NULL")
        return Pe32EvtDestinationType::None;
    if (up == "CHARACTER")
        return Pe32EvtDestinationType::Character;
    if (up == "LOCATION")
        return Pe32EvtDestinationType::Location;
    if (up == "ARTEFACT")
        return Pe32EvtDestinationType::Artefact;
    if (up == "RANDOM")
        return Pe32EvtDestinationType::Random;
    if (up == "PORTAL")
        return Pe32EvtDestinationType::Portal;
    return std::nullopt;
}

std::optional<Pe32EvtSpellTarget> pe32EvtParseSpellTarget(std::string_view token) noexcept {
    const std::string up = normalizeToken(token);
    if (up == "NONE" || up == "NULL")
        return Pe32EvtSpellTarget::None;
    if (up == "CHARACTER")
        return Pe32EvtSpellTarget::Character;
    if (up == "LOCATION")
        return Pe32EvtSpellTarget::Location;
    if (up == "SELF")
        return Pe32EvtSpellTarget::Self;
    if (up == "ENEMY")
        return Pe32EvtSpellTarget::Enemy;
    if (up == "FRIEND")
        return Pe32EvtSpellTarget::Friend;
    if (up == "CREATURE_TYPE")
        return Pe32EvtSpellTarget::CreatureType;
    return std::nullopt;
}

std::optional<Pe32EvtDeploymentType> pe32EvtParseDeploymentType(std::string_view token) noexcept {
    const std::string up = normalizeToken(token);
    if (up == "NONE" || up == "NULL")
        return Pe32EvtDeploymentType::None;
    if (up == "CHARACTER")
        return Pe32EvtDeploymentType::Character;
    if (up == "LOCATION")
        return Pe32EvtDeploymentType::Location;
    if (up == "ARTEFACT")
        return Pe32EvtDeploymentType::Artefact;
    if (up == "RANDOM")
        return Pe32EvtDeploymentType::Random;
    return std::nullopt;
}

std::optional<Pe32EvtPortalPosition> pe32EvtParsePortalPosition(std::string_view token) noexcept {
    const std::string up = normalizeToken(token);
    if (up == "NONE" || up == "NULL")
        return Pe32EvtPortalPosition::None;
    if (up == "RANDOM")
        return Pe32EvtPortalPosition::Random;
    if (up == "LOCATION")
        return Pe32EvtPortalPosition::Location;
    if (up == "CHARACTER")
        return Pe32EvtPortalPosition::Character;
    if (up == "ARTEFACT")
        return Pe32EvtPortalPosition::Artefact;
    return std::nullopt;
}

std::optional<Pe32EvtTriggerTarget> pe32EvtParseTriggerTarget(std::string_view token) noexcept {
    const std::string up = normalizeToken(token);
    if (up == "NONE" || up == "NULL")
        return Pe32EvtTriggerTarget::None;
    if (up == "CHARACTER")
        return Pe32EvtTriggerTarget::Character;
    if (up == "CREATURE_TYPE")
        return Pe32EvtTriggerTarget::CreatureType;
    return std::nullopt;
}

std::optional<Pe32EvtExperienceType> pe32EvtParseExperienceType(std::string_view token) noexcept {
    const std::string up = normalizeToken(token);
    if (up == "NONE" || up == "NULL")
        return Pe32EvtExperienceType::None;
    if (up == "CHARACTER")
        return Pe32EvtExperienceType::Character;
    if (up == "LOCATION")
        return Pe32EvtExperienceType::Location;
    if (up == "ARTEFACT")
        return Pe32EvtExperienceType::Artefact;
    return std::nullopt;
}

Pe32EvtEquipment pe32EvtParseEquipment(std::string_view token) noexcept {
    // Exact Chaos.exe 0x0055e764 strstr (0x0059dac0) order:
    // NONE -> SWORD (matches MAGIC_SWORD) -> BOW -> WINGS (matches MAGIC_WINGS).
    const std::string up = normalizeToken(token);
    if (up.empty() || up.find("NONE") != std::string::npos)
        return Pe32EvtEquipment::None;
    if (up.find("SWORD") != std::string::npos)
        return Pe32EvtEquipment::Sword;
    if (up.find("BOW") != std::string::npos)
        return Pe32EvtEquipment::Bow;
    if (up.find("WINGS") != std::string::npos)
        return Pe32EvtEquipment::Wings;
    return Pe32EvtEquipment::None;
}

bool pe32EvtDependentCharStatusMatches(Pe32EvtDependentCharStatus actualStatus,
                                       Pe32EvtDependentCharStatus expectedStatus,
                                       bool strictPe32NotAliveBug) noexcept {
    // Exact 0x0056576b (jump table 0x00566d08, cases 1..7).
    switch (expectedStatus) {
    case Pe32EvtDependentCharStatus::Null:
        return true;
    case Pe32EvtDependentCharStatus::AliveInBattle:
        return actualStatus == Pe32EvtDependentCharStatus::AliveInBattle;
    case Pe32EvtDependentCharStatus::DeadInBattle:
        return actualStatus == Pe32EvtDependentCharStatus::DeadInBattle;
    case Pe32EvtDependentCharStatus::AliveInCampaign:
        return actualStatus == Pe32EvtDependentCharStatus::AliveInCampaign;
    case Pe32EvtDependentCharStatus::ExitedFromBattle:
        return actualStatus == Pe32EvtDependentCharStatus::ExitedFromBattle;
    case Pe32EvtDependentCharStatus::DeadInCampaign:
        return actualStatus == Pe32EvtDependentCharStatus::DeadInCampaign;
    case Pe32EvtDependentCharStatus::DeployedInBattle:
        // Exact 0x005657cc..0x005657dc: accepts {1, 2, 4}.
        return actualStatus == Pe32EvtDependentCharStatus::AliveInBattle ||
               actualStatus == Pe32EvtDependentCharStatus::DeadInBattle ||
               actualStatus == Pe32EvtDependentCharStatus::ExitedFromBattle;
    case Pe32EvtDependentCharStatus::NotAliveInBattle:
        // Exact 0x005657ea: cmpl $1, 0x24(%ebp); jne 0x566054 (inverted bug in Chaos.exe).
        return strictPe32NotAliveBug
                   ? (actualStatus == Pe32EvtDependentCharStatus::AliveInBattle)
                   : (actualStatus != Pe32EvtDependentCharStatus::AliveInBattle);
    }
    return false;
}

bool pe32EvtSpeakerStatusMatches(std::string_view speakerName,
                                 bool inScriptRoster,
                                 Pe32EvtDependentCharStatus actualStatus,
                                 Pe32EvtDependentCharStatus expectedStatus,
                                 bool strictPe32NotAliveBug) noexcept {
    // Exact 0x00566b93..0x00566d05 (jump table 0x00566d58, cases 1..7).
    if (!inScriptRoster)
        return true; // 0x00566bfc: speaker not in 0x006f37f8 roster -> pass.
    if (expectedStatus == Pe32EvtDependentCharStatus::AliveInBattle &&
        speakerName == "Hermes") {
        // Exact 0x00566c37..0x00566c6a: literal "Hermes" bypass applies ONLY to case 1.
        return true;
    }
    return pe32EvtDependentCharStatusMatches(actualStatus, expectedStatus, strictPe32NotAliveBug);
}

bool pe32EvtEvaluateArtefactStatus(Pe32EvtDependentArtefactStatus status,
                                   const Pe32EvtArtefactEvalContext& ctx) noexcept {
    // Exact 0x00565f4f (jump table 0x00566d24, cases 1..6).
    switch (status) {
    case Pe32EvtDependentArtefactStatus::Null:
        return true;
    case Pe32EvtDependentArtefactStatus::Exists:
        // 0x00565f56: ground world objects only, count > 0 && count >= requiredCount.
        return ctx.groundCount > 0 && ctx.groundCount >= ctx.requiredCount;
    case Pe32EvtDependentArtefactStatus::Possessed:
        // 0x00566060: empty PossessingArmy passes immediately; else 0x0056bea0.
        return !ctx.hasPossessingArmy || ctx.armyHasRequiredCount;
    case Pe32EvtDependentArtefactStatus::Not:
        // 0x005660ba: empty PossessingArmy passes immediately; else !0x0056bea0.
        return !ctx.hasPossessingArmy || !ctx.armyHasRequiredCount;
    case Pe32EvtDependentArtefactStatus::AtLocation:
        // 0x00565fa7: matching world objects inside ArtefactLocation, count > 0 && >= requiredCount.
        return ctx.locationGroundCount > 0 && ctx.locationGroundCount >= ctx.requiredCount;
    case Pe32EvtDependentArtefactStatus::Used:
        // 0x0056601b: triggerClass == 7 && event+0x24 > 0 && >= requiredCount.
        return ctx.triggerClass == Pe32EvtTriggerClass::ArtefactUsed &&
               ctx.triggerCounter > 0 && ctx.triggerCounter >= ctx.requiredCount;
    case Pe32EvtDependentArtefactStatus::PickedUp:
        // 0x0056602c: triggerClass == 6 && event+0x24 > 0 && >= requiredCount.
        return ctx.triggerClass == Pe32EvtTriggerClass::ArtefactPickedUp &&
               ctx.triggerCounter > 0 && ctx.triggerCounter >= ctx.requiredCount;
    }
    return false;
}

bool pe32EvtCheckTriggerPrecondition(Pe32EvtTriggerClass triggerClass,
                                     const Pe32EvtTriggerPrecondInput& input) noexcept {
    // Exact 0x00565180..0x005654b2 (jump table 0x005654b8, classes 1..10).
    if (!input.valid || input.state != Pe32EvtState::Idle)
        return false;

    switch (triggerClass) {
    case Pe32EvtTriggerClass::TickPoll:
        // 0x005651b7: COMMAND polls every 20 ticks (0x005651fd).
        if (input.eventType == Pe32EvtEventType::Command)
            return (input.gameTick % 20u) == 0u;
        // All other event types reject TriggerTarget!=0, InterfaceCommand!=0, and USED/PICKED_UP.
        if (input.triggerTarget != Pe32EvtTriggerTarget::None)
            return false;
        if (input.interfaceCommand != Pe32EvtInterfaceCommand::Null)
            return false;
        if (input.hasDependentArtefact &&
            (input.artefactStatus == Pe32EvtDependentArtefactStatus::PickedUp ||
             input.artefactStatus == Pe32EvtDependentArtefactStatus::Used)) {
            return false;
        }
        return true;

    case Pe32EvtTriggerClass::EnterTriggerLocation:
        // 0x00565314: TriggerTarget != 0, actor != null, DeathActivate == 0,
        // and either empty TriggerLocation or actor inside TriggerLocation (0x0056b790).
        if (input.triggerTarget == Pe32EvtTriggerTarget::None || !input.hasActor ||
            input.deathActivate) {
            return false;
        }
        return !input.hasTriggerLocation || input.actorInTriggerLocation;

    case Pe32EvtTriggerClass::ActorDeath:
        // 0x0056537b: PORTAL event with DependentCharacter != "", status == DEAD_IN_BATTLE (2),
        // and PortalCharacter != "" admits immediately.
        if (input.eventType == Pe32EvtEventType::Portal && input.hasDependentCharacter &&
            input.dependentCharStatus == Pe32EvtDependentCharStatus::DeadInBattle &&
            input.hasPortalCharacter) {
            return true;
        }
        // Otherwise 0x0056540f: TriggerTarget != 0, actor != null, DeathActivate != 0,
        // and either empty TriggerLocation or actor inside TriggerLocation.
        if (input.triggerTarget == Pe32EvtTriggerTarget::None || !input.hasActor ||
            !input.deathActivate) {
            return false;
        }
        return !input.hasTriggerLocation || input.actorInTriggerLocation;

    case Pe32EvtTriggerClass::ActorIdleCommand:
        // 0x0056527d: COMMAND whose CommandCharacter matches actor.
        return input.eventType == Pe32EvtEventType::Command && input.hasActor &&
               input.actorMatchesCommandCharacter;

    case Pe32EvtTriggerClass::Unused5:
    case Pe32EvtTriggerClass::Unused8:
        return false;

    case Pe32EvtTriggerClass::ArtefactPickedUp:
        // 0x00565237: DependentArtefact != -1 && ArtefactStatus == PICKED_UP (6).
        return input.hasDependentArtefact &&
               input.artefactStatus == Pe32EvtDependentArtefactStatus::PickedUp;

    case Pe32EvtTriggerClass::ArtefactUsed:
        // 0x0056525e: DependentArtefact != -1 && ArtefactStatus == USED (5).
        return input.hasDependentArtefact &&
               input.artefactStatus == Pe32EvtDependentArtefactStatus::Used;

    case Pe32EvtTriggerClass::InterfaceCommand:
        // 0x0056549a: InterfaceCommand != 0.
        return input.interfaceCommand != Pe32EvtInterfaceCommand::Null;

    case Pe32EvtTriggerClass::DialogueChain:
        // 0x00565220: EventType == DIALOGUE (2).
        return input.eventType == Pe32EvtEventType::Dialogue;
    }
    return false;
}

// ===========================================================================
// Wave 5 & >= 2 KB EVT Execution / Load-Time Semantic Validation
// ===========================================================================

Pe32EvtExecuteExperienceResult pe32EvtExecuteExperience(
    const Pe32EvtExecuteExperienceInput& input) {
    Pe32EvtExecuteExperienceResult out{};

    // Exact 0x0056b1f0..0x0056b396: 3-mode target coordinate resolver (+0x3d4).
    switch (input.experienceType) {
    case Pe32EvtExperienceType::Character: // 1
        for (const auto& entry : input.roster) {
            if (!entry.active || entry.name != input.characterName)
                continue;
            if (entry.creatureId != -1) {
                out.targetCoord = {
                    entry.creaturePos.x,
                    entry.creaturePos.y,
                    entry.creaturePos.z + entry.creatureHeight,
                };
                out.hasTargetCoord = true;
            } else if (entry.status24 == 2 || entry.status24 == 4) {
                out.targetCoord = entry.savedPos;
                out.hasTargetCoord = true;
            }
            break;
        }
        break;
    case Pe32EvtExperienceType::Location: // 2
        if (input.resolvedLocationPoint.has_value()) {
            out.targetCoord = *input.resolvedLocationPoint;
            out.hasTargetCoord = true;
        }
        break;
    case Pe32EvtExperienceType::Artefact: // 3
        for (const auto& obj : input.worldObjects) {
            if (obj.objectType == input.artefactType) {
                out.targetCoord = obj.pos;
                out.hasTargetCoord = true;
                break;
            }
        }
        break;
    case Pe32EvtExperienceType::None:
        break;
    }

    // Exact 0x0056b39d..0x0056b3c8: optional camera pan (+0x41c) when coord resolved.
    if (input.panCamera && out.hasTargetCoord) {
        out.pannedCamera = true;
    }

    // Exact 0x0056b3c8..0x0056b41b: itemGained = rawItemGained == -1 ? -1 : rawItemGained - 97.
    out.itemGainedId = (input.rawItemGained == -1) ? -1 : (input.rawItemGained - 97);
    out.totalEarnedXp = input.priorEarnedXp + input.xpAmount;

    // Exact 0x0056b41b..0x0056b4c2: format banner "%s %d %s (%d/%d)" when xpMessage non-empty.
    if (!input.xpMessage.empty()) {
        out.formattedBanner = input.xpMessage + " " + std::to_string(input.xpAmount) + " " +
                              input.experiencePointsLabel + " (" +
                              std::to_string(out.totalEarnedXp) + "/" +
                              std::to_string(input.totalActiveEventXp) + ")";
    }

    // Exact 0x0056b4c2..0x0056b502: floating XP text at targetCoord (0x0049d720).
    if (out.hasTargetCoord) {
        out.spawnedFloatingXp = true;
    }

    // Exact 0x0056b502..0x0056b531: play 3D sound iff soundId != -1 && soundDelay == 0.
    if (input.soundId != -1 && input.soundDelay == 0) {
        out.played3dSound = true;
        out.playedSoundId = input.soundId;
    }

    return out;
}

Pe32EvtValidationReport pe32EvtValidateScenarioEvents(
    const std::vector<Pe32EvtValidationEventRecord>& events,
    std::int32_t declaredEventCount,
    bool validateScriptsGaps) {
    Pe32EvtValidationReport report{};

    // Exact 0x00560ecd: loaded-event count guard (<= 0 returns immediately).
    if (declaredEventCount <= 0 && events.empty())
        return report;

    // Exact 0x0055a94f: ValidateScripts missing-ID gap detection across 1..declaredEventCount.
    if (validateScriptsGaps && declaredEventCount > 0) {
        for (std::int32_t id = 1; id <= declaredEventCount; ++id) {
            bool present = false;
            for (const auto& ev : events) {
                if (ev.eventId == id) {
                    present = true;
                    break;
                }
            }
            if (!present) {
                report.ok = false;
                report.missingEventIds.push_back(id);
                report.diagnostics.push_back("SCRIPT ERROR: Event " + std::to_string(id) + " missing");
            }
        }
    }

    auto hasValidEventId = [&](std::int32_t targetId) -> bool {
        for (const auto& ev : events) {
            if (ev.eventId == targetId && ev.valid)
                return true;
        }
        return false;
    };

    // Exact 0x00560ede..0x00563950: per-event semantic validation pass.
    for (const auto& ev : events) {
        if (!ev.valid)
            continue;

        const auto typeCode = static_cast<std::uint8_t>(ev.eventType);
        if (typeCode == 0u || typeCode > 9u || typeCode == 7u) {
            report.ok = false;
            report.diagnostics.push_back("Event " + std::to_string(ev.eventId) + ": invalid EventType");
        } else {
            switch (ev.eventType) {
            case Pe32EvtEventType::Dialogue:
                // Exact 0x00561e29: disembodied DIALOGUE requires valid scroll-box type (> 0).
                if (ev.disembodiedDialogue && ev.scrollBoxType <= 0) {
                    report.ok = false;
                    report.diagnostics.push_back("Event " + std::to_string(ev.eventId) +
                                                 ": disembodied DIALOGUE missing scroll type");
                }
                break;
            case Pe32EvtEventType::Deployment:
                // Exact 0x005620e1: DEPLOYMENT type 1 (Character) requires non-empty character name.
                if (ev.deploymentType == Pe32EvtDeploymentType::Character &&
                    ev.deployCharacterName.empty()) {
                    report.ok = false;
                    report.diagnostics.push_back("Event " + std::to_string(ev.eventId) +
                                                 ": character DEPLOYMENT missing character name");
                }
                break;
            case Pe32EvtEventType::Trap:
                // Exact 0x005626c9: TRAP TrapTarget switch accepts 1..7.
                if (ev.trapTarget < 1 || ev.trapTarget > 7) {
                    report.ok = false;
                    report.diagnostics.push_back("Event " + std::to_string(ev.eventId) +
                                                 ": TRAP TrapTarget out of range 1..7");
                }
                break;
            default:
                break;
            }
        }

        // Exact 0x005638f2: Complete1..5 referenced-event validity check.
        for (const std::int32_t depId : ev.completeDependencies) {
            if (depId > 0 && !hasValidEventId(depId)) {
                report.ok = false;
                report.diagnostics.push_back("Event " + std::to_string(ev.eventId) +
                                             ": dangling Complete dependency " + std::to_string(depId));
            }
        }
    }

    return report;
}

} // namespace mnm::game::simulation
