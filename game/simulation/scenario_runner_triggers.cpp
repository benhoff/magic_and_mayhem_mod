#include "scenario_runner_internal.hpp"
#include <algorithm>

namespace mnm::game {
using namespace scenario_detail;

bool ScenarioRunner::acknowledgeDialogue(std::uint32_t eventId) {
    if (!pendingDialogueEventId_ || *pendingDialogueEventId_ != eventId || !pendingDialogueSlot_)
        return false;
    const std::size_t slotIdx = *pendingDialogueSlot_;
    const auto& ev = script_.events[slotIdx];
    auto& slot = slots_[slotIdx];
    applyPe32CompleteEvent(ev, slot, true);
    pendingDialogueEventId_.reset();
    pendingDialogueSlot_.reset();
    recomputeTutorialWatch();
    return true;
}

bool ScenarioRunner::isInterfaceCommandRestricted(
    std::string_view commandName,
    std::optional<std::int32_t> spellId,
    std::optional<std::int32_t> creatureType) const {
    // Exact Chaos.exe 0x004fdc7c..0x004fdc97 -> 0x0056c1b0:
    // When no tutorial watch or no active tutorial dialogue is pending, command is allowed.
    if (!hasTutorialWatch_ || !pendingDialogueSlot_ ||
        *pendingDialogueSlot_ >= script_.events.size()) {
        return false;
    }
    const auto parsedCmd = simulation::pe32EvtParseInterfaceCommand(commandName);
    const auto cmd = parsedCmd.value_or(simulation::Pe32EvtInterfaceCommand::Null);
    const std::size_t dlgSlot = *pendingDialogueSlot_;
    const auto& ev = script_.events[dlgSlot];
    if (!ev.valid || slots_[dlgSlot].completed ||
        ev.type != assets::ScenarioEventType::dialogue || !ev.conditions.tutorialCommand) {
        return false;
    }
    const auto tutCmd = simulation::pe32EvtParseInterfaceCommand(*ev.conditions.tutorialCommand);
    if (!tutCmd.has_value() || *tutCmd == simulation::Pe32EvtInterfaceCommand::Null)
        return false;

    simulation::Pe32EvtTutorialGateEvent gate{};
    gate.valid = true;
    gate.eventType = simulation::Pe32EvtEventType::Dialogue;
    gate.state = simulation::Pe32EvtState::PrePause; // Active (state == 1)
    gate.tutorialCommand = *tutCmd;
    gate.tutorialSpell = ev.conditions.tutorialSpell.value_or(-1);
    gate.tutorialSelected = ev.conditions.tutorialSelected.value_or(-1);
    return simulation::pe32EvtIsInterfaceCommandRestricted(
        {gate}, cmd, spellId.value_or(-1), creatureType.value_or(-1));
}

ScenarioDialogueChainResult ScenarioRunner::processDialogueChain(const ScenarioWorldView& world,
                                                                 bool skipDialogueChain) {
    ScenarioDialogueChainResult res{};
    if (pendingDialogueSlot_.has_value()) {
        res.keepDialogueBoxOpen = true;
        return res;
    }

    auto stateOf = [&](std::size_t i) noexcept -> simulation::Pe32EvtState {
        const auto& slot = slots_[i];
        if (slot.completed)
            return simulation::Pe32EvtState::Completed;
        if (slot.activeCommand || slot.activeDialogue ||
            slot.prePauseRemaining >= 0 || slot.postPauseRemaining > 0)
            return simulation::Pe32EvtState::PrePause;
        return simulation::Pe32EvtState::Idle;
    };

    if (skipDialogueChain) {
        // Exact 0x0056810d..0x00568183: skip-chain mode ([this+0x24] != 0).
        // Completes eligible idle DIALOGUE events with prePause == 0, restarting from
        // index 0 while postPause == 0 and stopping when postPause != 0.
        std::uint32_t steps = 0u;
        while (steps < config_.maxActionsPerTick) {
            bool matched = false;
            bool shouldRestart = false;
            for (std::size_t i = 0; i < script_.events.size(); ++i) {
                const auto& ev = script_.events[i];
                if (!simulation::pe32EvtTriggerType10Eligible(
                        ev.valid, toPe32EventType(ev.type), stateOf(i))) {
                    continue;
                }
                if (ev.prePause.value_or(0) > 0)
                    continue;
                const auto match = evaluateConditions(ev, world);
                if (!match.satisfied)
                    continue;
                matched = true;
                ++steps;
                auto& slot = slots_[i];
                ++slot.actionsExecuted;
                applyPe32CompleteEvent(ev, slot, true);
                res.skippedEventIds.push_back(ev.id);
                shouldRestart = (ev.postPause.value_or(0) <= 0);
                break;
            }
            if (!matched || !shouldRestart)
                break;
        }
        recomputeTutorialWatch();
        res.keepDialogueBoxOpen = false;
        return res;
    }

    // Exact 0x00568184..0x005681ef: normal chain mode ([this+0x24] == 0).
    // Fires the first eligible idle DIALOGUE event passing CheckEventConditions,
    // keeping the dialogue box open iff prePause == 0.
    for (std::size_t i = 0; i < script_.events.size(); ++i) {
        const auto& ev = script_.events[i];
        if (!simulation::pe32EvtTriggerType10Eligible(
                ev.valid, toPe32EventType(ev.type), stateOf(i))) {
            continue;
        }
        const auto match = evaluateConditions(ev, world);
        if (!match.satisfied)
            continue;
        auto& slot = slots_[i];
        if (simulation::pe32EvtShouldEnterPrePause(
                simulation::Pe32EvtEventType::Dialogue, ev.prePause.value_or(0))) {
            slot.prePauseRemaining = *ev.prePause - 1;
            res.keepDialogueBoxOpen = false;
            recomputeTutorialWatch();
            return res;
        }
        res.chainedActions.push_back(fireEvent(i, ev, world, match.activeActor));
        if (slot.postPauseRemaining > 0) {
            --slot.postPauseRemaining;
            if (slot.postPauseRemaining == 0)
                applyPe32CompleteEvent(ev, slot, false);
        }
        res.keepDialogueBoxOpen = true;
        recomputeTutorialWatch();
        return res;
    }
    res.keepDialogueBoxOpen = false;
    return res;
}

void ScenarioRunner::recomputeTutorialWatch() {
    // Exact Chaos.exe 0x0056c125..0x0056c169 / 0x00564d60:
    // scans all valid, non-completed (state != 2) events for InterfaceCommand != 0
    // or DIALOGUE TutorialCommand != 0.
    hasTutorialWatch_ = false;
    for (std::size_t i = 0; i < script_.events.size(); ++i) {
        const auto& ev = script_.events[i];
        if (!ev.valid || slots_[i].completed)
            continue;
        if (ev.conditions.interfaceCommand) {
            const auto parsed =
                simulation::pe32EvtParseInterfaceCommand(*ev.conditions.interfaceCommand);
            if (parsed.has_value() && *parsed != simulation::Pe32EvtInterfaceCommand::Null) {
                hasTutorialWatch_ = true;
                return;
            }
        }
        if (ev.type == assets::ScenarioEventType::dialogue && ev.conditions.tutorialCommand) {
            const auto parsed =
                simulation::pe32EvtParseInterfaceCommand(*ev.conditions.tutorialCommand);
            if (parsed.has_value() && *parsed != simulation::Pe32EvtInterfaceCommand::Null) {
                hasTutorialWatch_ = true;
                return;
            }
        }
    }
}

ScenarioInterfaceCommandResult ScenarioRunner::handleInterfaceCommand(
    std::string_view commandName,
    std::optional<std::int32_t> spellId,
    std::optional<std::int32_t> creatureType,
    const ScenarioWorldView& world) {
    ScenarioInterfaceCommandResult result;
    const auto parsedCmd = simulation::pe32EvtParseInterfaceCommand(commandName);
    if (!parsedCmd.has_value() || *parsedCmd == simulation::Pe32EvtInterfaceCommand::Null)
        return result;

    // 1. Exact Chaos.exe 0x0056c079..0x0056c169: scan all valid state==1
    //    (activeDialogue OR prePauseRemaining >= 0) tutorial DIALOGUE events
    //    matching TutorialCommand and per-command 0x0056c188 arg gate.
    const std::int32_t arg1 =
        spellId.value_or(world.selectedTutorialSpell.value_or(-1));
    const std::int32_t arg2 =
        creatureType.value_or(world.selectedCreatureType.value_or(-1));
    for (std::size_t i = 0; i < script_.events.size(); ++i) {
        const auto& ev = script_.events[i];
        auto& slot = slots_[i];
        if (!ev.valid || slot.completed ||
            ev.type != assets::ScenarioEventType::dialogue || !ev.conditions.tutorialCommand)
            continue;
        const bool isActiveOrPrePause =
            slot.activeDialogue || slot.prePauseRemaining >= 0 ||
            (pendingDialogueSlot_ && *pendingDialogueSlot_ == i);
        if (!isActiveOrPrePause)
            continue;
        const auto expectedCmd =
            simulation::pe32EvtParseInterfaceCommand(*ev.conditions.tutorialCommand);
        if (!expectedCmd.has_value() || *expectedCmd != *parsedCmd)
            continue;
        const std::int32_t expectedSpell = ev.conditions.tutorialSpell.value_or(-1);
        const std::int32_t expectedSelected = ev.conditions.tutorialSelected.value_or(-1);
        if (!simulation::pe32EvtInterfaceCommandArgMatches(
                *parsedCmd, expectedSpell, expectedSelected, arg1, arg2))
            continue;
        if (pendingDialogueSlot_ && *pendingDialogueSlot_ == i) {
            result.dismissedDialogueEventId = ev.id;
            (void)acknowledgeDialogue(ev.id);
        } else {
            // PrePause tutorial dialogue (state==1, prePauseRemaining >= 0):
            // 0x0056c118 sets state = 2 directly without firing dialogue/Hermes.
            slot.prePauseRemaining = -1;
            slot.activeDialogue = false;
            slot.completed = true;
            recomputeTutorialWatch();
        }
        break;
    }

    // 2. Exact Chaos.exe 0x0056c169..0x0056c185 -> 0x00564e90(9, 0, -1, cmd, arg1, arg2):
    //    transiently evaluate idle events gated by this InterfaceCommand.
    ScenarioWorldView cmdWorld = world;
    cmdWorld.observedInterfaceCommands.clear();
    cmdWorld.observedInterfaceCommands.insert(std::string(commandName));
    if (spellId.has_value())
        cmdWorld.selectedTutorialSpell = spellId;
    if (creatureType.has_value())
        cmdWorld.selectedCreatureType = creatureType;

    for (std::size_t i = 0; i < script_.events.size(); ++i) {
        if (result.triggeredActions.size() >= config_.maxActionsPerTick)
            break;
        const auto& ev = script_.events[i];
        auto& slot = slots_[i];
        if (!ev.valid || slot.completed || slot.activeDialogue)
            continue;
        if (slot.prePauseRemaining >= 0 || slot.postPauseRemaining > 0)
            continue;
        if (pendingDialogueSlot_ && (*pendingDialogueSlot_ == i ||
                                     ev.type == assets::ScenarioEventType::dialogue)) {
            continue;
        }
        if (!ev.conditions.interfaceCommand)
            continue;
        const auto evCmd =
            simulation::pe32EvtParseInterfaceCommand(*ev.conditions.interfaceCommand);
        if (!evCmd.has_value() || *evCmd != *parsedCmd)
            continue;
        const auto match = evaluateConditions(ev, cmdWorld);
        if (!match.satisfied)
            continue;
        if (simulation::pe32EvtShouldEnterPrePause(toPe32EventType(ev.type),
                                                   ev.prePause.value_or(0))) {
            slot.prePauseRemaining = *ev.prePause - 1;
            continue;
        }
        result.triggeredActions.push_back(fireEvent(i, ev, cmdWorld, match.activeActor));
        if (slot.postPauseRemaining > 0) {
            --slot.postPauseRemaining;
            if (slot.postPauseRemaining == 0)
                applyPe32CompleteEvent(ev, slot, false);
        }
    }
    recomputeTutorialWatch();
    return result;
}

std::vector<ScenarioAction> ScenarioRunner::handleArtefactEvent(
    simulation::Pe32EvtTriggerClass triggerClass,
    std::int32_t artefactId,
    std::string_view armyName,
    const ScenarioWorldView& world) {
    std::vector<ScenarioAction> emitted;
    if (triggerClass != simulation::Pe32EvtTriggerClass::ArtefactPickedUp &&
        triggerClass != simulation::Pe32EvtTriggerClass::ArtefactUsed) {
        return emitted;
    }

    ScenarioWorldView artWorld = world;
    if (triggerClass == simulation::Pe32EvtTriggerClass::ArtefactPickedUp)
        artWorld.pickedUpArtefacts.insert(artefactId);
    else
        artWorld.usedArtefacts.insert(artefactId);

    // Exact Chaos.exe 0x00564feb..0x00565147: scan all valid IDLE events matching
    // triggerClass 6 (PICKED_UP) or 7 (USED), DependentArtefact == artefactId, and
    // optional PossessingArmy; increment event+0x24 counter before evaluating
    // CheckEventConditions (requiring counter > 0 && counter >= ArtefactNumber).
    for (std::size_t i = 0; i < script_.events.size(); ++i) {
        if (emitted.size() >= config_.maxActionsPerTick)
            break;
        const auto& ev = script_.events[i];
        auto& slot = slots_[i];
        if (!ev.valid || slot.completed || slot.activeDialogue)
            continue;
        if (slot.prePauseRemaining >= 0 || slot.postPauseRemaining > 0)
            continue;
        if (pendingDialogueSlot_ && (*pendingDialogueSlot_ == i ||
                                     ev.type == assets::ScenarioEventType::dialogue)) {
            continue;
        }
        if (!ev.conditions.dependentArtefact || *ev.conditions.dependentArtefact != artefactId)
            continue;
        const std::string statusStr = asciiUpper(trim(
            ev.conditions.artefactStatus
                ? *ev.conditions.artefactStatus
                : (ev.conditions.dependentArtefactStatus
                       ? *ev.conditions.dependentArtefactStatus
                       : std::string{})));
        const auto parsedArtStatus =
            simulation::pe32EvtParseDependentArtefactStatus(statusStr)
                .value_or(simulation::Pe32EvtDependentArtefactStatus::Null);
        simulation::Pe32EvtTriggerPrecondInput pre{};
        pre.valid = ev.valid;
        pre.state = simulation::Pe32EvtState::Idle;
        pre.eventType = toPe32EventType(ev.type);
        pre.hasDependentArtefact = true;
        pre.artefactStatus = parsedArtStatus;
        if (!simulation::pe32EvtCheckTriggerPrecondition(triggerClass, pre))
            continue;
        if (ev.conditions.possessingArmy && !ev.conditions.possessingArmy->empty() &&
            !equalsIgnoreCase(*ev.conditions.possessingArmy, armyName)) {
            continue;
        }
        ++slot.artefactTriggerCount;
        const std::int32_t requiredCount =
            std::max<std::int32_t>(1, ev.command.artefactNumber.value_or(1));
        if (slot.artefactTriggerCount < requiredCount)
            continue;
        const auto match = evaluateConditions(ev, artWorld);
        if (!match.satisfied)
            continue;
        if (simulation::pe32EvtShouldEnterPrePause(toPe32EventType(ev.type),
                                                   ev.prePause.value_or(0))) {
            slot.prePauseRemaining = *ev.prePause - 1;
            continue;
        }
        emitted.push_back(fireEvent(i, ev, artWorld, match.activeActor));
        if (slot.postPauseRemaining > 0) {
            --slot.postPauseRemaining;
            if (slot.postPauseRemaining == 0)
                applyPe32CompleteEvent(ev, slot, false);
        }
    }
    if (!emitted.empty())
        recomputeTutorialWatch();
    return emitted;
}

ScenarioExitGateResult ScenarioRunner::evaluatePlayerExitGate(const ScenarioWorldView& world,
                                                              std::string_view playerName) {
    // Exact Chaos.exe 0x0056c7a0..0x0056c952 ScriptManager::CheckCorneliusExit():
    // Scans every valid IDLE (state==0) DIALOGUE event with:
    //   DependentCharacter == playerName ("Cornelius"),
    //   DependentCharacterStatus == EXITED_FROM_BATTLE (4),
    //   SpeakingCharacter == playerName ("Cornelius").
    // Evaluates CheckEventConditions (0x005654e0) for each, appends Speech + " " and
    // sets canExit = false if satisfied, and marks the event COMPLETED (state=2, 0x0056c8f9)
    // unconditionally.
    ScenarioExitGateResult res;
    for (std::size_t i = 0; i < script_.events.size(); ++i) {
        const auto& ev = script_.events[i];
        auto& slot = slots_[i];
        const simulation::Pe32EvtState state =
            slot.completed
                ? simulation::Pe32EvtState::Completed
                : ((slot.activeCommand || slot.activeDialogue ||
                    slot.prePauseRemaining >= 0 || slot.postPauseRemaining > 0 ||
                    (pendingDialogueSlot_ && *pendingDialogueSlot_ == i))
                       ? simulation::Pe32EvtState::PrePause
                       : simulation::Pe32EvtState::Idle);
        const auto depStatus =
            ev.conditions.dependentCharacterStatus
                ? simulation::pe32EvtParseDependentCharStatus(*ev.conditions.dependentCharacterStatus)
                      .value_or(simulation::Pe32EvtDependentCharStatus::Null)
                : simulation::Pe32EvtDependentCharStatus::Null;
        const std::string_view depChar =
            ev.conditions.dependentCharacter ? std::string_view(*ev.conditions.dependentCharacter)
                                             : std::string_view{};
        const std::string_view spkChar =
            ev.dialogue.speakingCharacter ? std::string_view(*ev.dialogue.speakingCharacter)
                                          : std::string_view{};
        if (!simulation::pe32EvtIsCorneliusExitGateEvent(
                ev.valid, state, toPe32EventType(ev.type), depChar, depStatus, spkChar, playerName)) {
            continue;
        }
        const auto match = evaluateConditions(ev, world);
        if (match.satisfied) {
            res.canExit = false;
            res.triggeredEventIds.push_back(ev.id);
            if (ev.dialogue.speech && !ev.dialogue.speech->empty()) {
                res.defeatReason += *ev.dialogue.speech;
                res.defeatReason += ' ';
            }
        }
        slot.completed = true;
        slot.prePauseRemaining = -1;
        slot.postPauseRemaining = 0;
        res.consumedEventIds.push_back(ev.id);
    }
    if (!res.consumedEventIds.empty())
        recomputeTutorialWatch();
    return res;
}


} // namespace mnm::game
