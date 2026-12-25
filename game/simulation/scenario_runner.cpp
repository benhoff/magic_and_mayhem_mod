#include "scenario_runner_internal.hpp"
#include <algorithm>

namespace mnm::game {
using namespace scenario_detail;

ScenarioRunner::ScenarioRunner(assets::ScenarioScript script,
                               ScenarioAreaIndex areas,
                               ScenarioDiplomacyState diplomacy,
                               ScenarioRunnerConfig config)
    : script_(std::move(script)),
      areas_(std::move(areas)),
      diplomacy_(std::move(diplomacy)),
      config_(config),
      slots_(script_.events.size()) {
    // Mirror Chaos.exe 0x005606f0 ScriptManager::PostLoadInit:
    // 1. Register all 6 character-name slots across every valid event into the
    //    0x006f37f8 script character roster (setting Temporary on DEPLOYMENT events).
    // 2. Detect tutorial-watch flag (scriptMgr +0x20 = 1) when any valid event sets
    //    InterfaceCommand != NULL or a DIALOGUE event sets TutorialCommand != NULL.
    auto registerRosterName = [&](const std::optional<std::string>& optName,
                                  bool isDeployment,
                                  bool isTemporary) {
        if (!optName)
            return;
        const std::string trimmed = trim(*optName);
        const std::string low = asciiLower(trimmed);
        if (low.empty() || low == "null")
            return;
        auto it = scriptRosterIndexByLower_.find(low);
        if (it == scriptRosterIndexByLower_.end()) {
            const std::size_t idx = scriptRoster_.size();
            scriptRoster_.push_back({trimmed, isDeployment && isTemporary});
            scriptRosterIndexByLower_[low] = idx;
        } else if (isDeployment) {
            scriptRoster_[it->second].temporary = isTemporary;
        }
    };

    for (const auto& ev : script_.events) {
        if (!ev.valid)
            continue;
        const bool isDeploy = (ev.type == assets::ScenarioEventType::deployment);
        const bool isTemp = ev.deployment.temporary.value_or(false);
        // Slot 0 (+0x88) & Slot 1 (+0xe4): DependentCharacter, RangeCharacter.
        registerRosterName(ev.conditions.dependentCharacter, isDeploy, isTemp);
        registerRosterName(ev.conditions.rangeCharacter, isDeploy, isTemp);
        // Slot 2/3 (+0x2cc / +0x2d0 / +0x3d8): primary event character by EventType.
        switch (ev.type) {
            case assets::ScenarioEventType::command:
                registerRosterName(ev.command.commandCharacter, false, false);
                registerRosterName(ev.command.destinationCharacter, false, false); // Slot 4 (+0x2fc)
                registerRosterName(ev.command.targetCharacter, false, false);      // Slot 5 (+0x35c)
                break;
            case assets::ScenarioEventType::dialogue:
                registerRosterName(ev.dialogue.speakingCharacter, false, false);
                break;
            case assets::ScenarioEventType::deployment:
                registerRosterName(ev.deployment.deployedCharacter, true, isTemp);
                registerRosterName(ev.deployment.deployNextToCharacter, true, isTemp); // Slot 4 (+0x318)
                break;
            case assets::ScenarioEventType::portal:
                registerRosterName(ev.portal.portalCharacter, false, false);
                break;
            case assets::ScenarioEventType::trap:
                registerRosterName(ev.trap.trapTargetCharacter, false, false);
                break;
            case assets::ScenarioEventType::diplomacy:
                registerRosterName(ev.diplomacy.diplomacyCharacter, false, false);
                break;
            case assets::ScenarioEventType::experience:
                registerRosterName(ev.experience.experienceCharacter, false, false);
                break;
            case assets::ScenarioEventType::none:
            case assets::ScenarioEventType::flag:
            case assets::ScenarioEventType::unknown:
                break;
        }
        if (ev.deployment.deployedCharacter) {
            const std::string low = asciiLower(trim(*ev.deployment.deployedCharacter));
            if (!low.empty() && low != "null")
                deployedRosterLower_.insert(low);
        }
        if (ev.conditions.interfaceCommand) {
            const auto parsed =
                simulation::pe32EvtParseInterfaceCommand(*ev.conditions.interfaceCommand);
            if (parsed.has_value() && *parsed != simulation::Pe32EvtInterfaceCommand::Null)
                hasTutorialWatch_ = true;
        }
        if (ev.type == assets::ScenarioEventType::dialogue && ev.conditions.tutorialCommand) {
            const auto parsed =
                simulation::pe32EvtParseInterfaceCommand(*ev.conditions.tutorialCommand);
            if (parsed.has_value() && *parsed != simulation::Pe32EvtInterfaceCommand::Null)
                hasTutorialWatch_ = true;
        }
    }
}

bool ScenarioRunner::isScriptRosterCharacter(std::string_view name) const {
    const std::string low = asciiLower(trim(name));
    return !low.empty() && scriptRosterIndexByLower_.count(low) > 0u;
}

bool ScenarioRunner::isTemporaryCharacter(std::string_view name) const {
    const std::string low = asciiLower(trim(name));
    const auto it = scriptRosterIndexByLower_.find(low);
    return it != scriptRosterIndexByLower_.end() && scriptRoster_[it->second].temporary;
}

bool ScenarioRunner::hasPendingCommandForCharacter(std::string_view name) const {
    const std::string low = asciiLower(trim(name));
    if (low.empty())
        return false;
    // Exact Chaos.exe 0x00564a40: scans valid, uncompleted COMMAND (eventType == 1) events
    // matching CommandCharacter (+0x2cc) to set actor->0x8e5 = 1.
    for (std::size_t i = 0; i < script_.events.size(); ++i) {
        const auto& ev = script_.events[i];
        if (!ev.valid || ev.type != assets::ScenarioEventType::command || slots_[i].completed)
            continue;
        if (ev.command.commandCharacter &&
            asciiLower(trim(*ev.command.commandCharacter)) == low) {
            return true;
        }
    }
    return false;
}

bool ScenarioRunner::hasPendingDeathPortalFor(std::string_view actorName) const {
    const std::string low = asciiLower(trim(actorName));
    if (low.empty())
        return false;
    for (std::size_t i = 0; i < script_.events.size(); ++i) {
        const auto& ev = script_.events[i];
        if (!ev.valid || slots_[i].completed || ev.type != assets::ScenarioEventType::portal)
            continue;
        if (!simulation::pe32EvtDifficultyAllows(
                config_.difficulty,
                ev.minimumDifficulty.value_or(-1),
                ev.maximumDifficulty.value_or(-1))) {
            continue;
        }
        if (!dependenciesSatisfied(ev))
            continue;
        if (!ev.portal.portalCharacter || asciiLower(trim(*ev.portal.portalCharacter)) != low)
            continue;
        if (ev.conditions.dependentCharacter &&
            asciiLower(trim(*ev.conditions.dependentCharacter)) == low &&
            ev.conditions.dependentCharacterStatus) {
            const auto st = simulation::pe32EvtParseDependentCharStatus(
                *ev.conditions.dependentCharacterStatus);
            if (st == simulation::Pe32EvtDependentCharStatus::DeadInBattle ||
                st == simulation::Pe32EvtDependentCharStatus::NotAliveInBattle ||
                st == simulation::Pe32EvtDependentCharStatus::DeadInCampaign) {
                return true;
            }
        }
    }
    return false;
}

bool ScenarioRunner::hasExitedEventFor(std::string_view actorName) const {
    const std::string low = asciiLower(trim(actorName));
    if (low.empty())
        return false;
    for (const auto& ev : script_.events) {
        if (!ev.valid)
            continue;
        if (ev.conditions.dependentCharacter &&
            asciiLower(trim(*ev.conditions.dependentCharacter)) == low &&
            ev.conditions.dependentCharacterStatus &&
            simulation::pe32EvtParseDependentCharStatus(*ev.conditions.dependentCharacterStatus) ==
                simulation::Pe32EvtDependentCharStatus::ExitedFromBattle) {
            return true;
        }
        if (ev.dialogue.speakingCharacter &&
            asciiLower(trim(*ev.dialogue.speakingCharacter)) == low &&
            ev.dialogue.speakerStatus &&
            simulation::pe32EvtParseDependentCharStatus(*ev.dialogue.speakerStatus) ==
                simulation::Pe32EvtDependentCharStatus::ExitedFromBattle) {
            return true;
        }
    }
    return false;
}

std::vector<std::string> ScenarioRunner::changedLocationNames() const {
    std::vector<std::string> out;
    std::set<std::string> seen;
    for (const auto& ev : script_.events) {
        if (!ev.valid || !ev.trap.changedLocation)
            continue;
        const std::string trimmed = trim(*ev.trap.changedLocation);
        const std::string low = asciiLower(trimmed);
        if (low.empty() || low == "null" || !seen.insert(low).second)
            continue;
        out.push_back(trimmed);
    }
    return out;
}

std::vector<std::string> ScenarioRunner::keyDeploymentCharacters() const {
    std::vector<std::string> out;
    std::set<std::string> seen;
    for (const auto& ev : script_.events) {
        if (!ev.valid || ev.type != assets::ScenarioEventType::deployment)
            continue;
        if (!ev.deployment.keyCharacter.value_or(false) || !ev.deployment.deployedCharacter)
            continue;
        const std::string trimmed = trim(*ev.deployment.deployedCharacter);
        const std::string low = asciiLower(trimmed);
        if (low.empty() || low == "null" || !seen.insert(low).second)
            continue;
        out.push_back(trimmed);
    }
    return out;
}

void ScenarioRunner::lockArmyAlliance(std::string_view armyA,
                                      std::string_view armyB,
                                      bool locked) {
    diplomacy_.setAllianceLocked(armyA, armyB, locked, true);
}

bool ScenarioRunner::isCompleted(std::uint32_t eventId) const {
    for (std::size_t i = 0; i < script_.events.size(); ++i) {
        if (script_.events[i].id == eventId && slots_[i].completed)
            return true;
    }
    return false;
}

std::uint32_t ScenarioRunner::actionsExecuted(std::uint32_t eventId) const {
    std::uint32_t total = 0;
    for (std::size_t i = 0; i < script_.events.size(); ++i) {
        if (script_.events[i].id == eventId)
            total += slots_[i].actionsExecuted;
    }
    return total;
}

std::size_t ScenarioRunner::completedEventCount() const {
    std::size_t count = 0;
    for (const auto& slot : slots_) {
        if (slot.completed)
            ++count;
    }
    return count;
}

void ScenarioRunner::setFlag(std::int32_t flagId, bool value) {
    if (!simulation::pe32EvtFlagIndexValid(flagId))
        return;
    flagTable_[static_cast<std::size_t>(flagId)] = value ? 1u : 0u;
}

bool ScenarioRunner::hasFlag(std::int32_t flagId) const {
    if (!simulation::pe32EvtFlagIndexValid(flagId))
        return false;
    return flagTable_[static_cast<std::size_t>(flagId)] != 0u;
}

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
        if (slot.prePauseRemaining >= 0 || slot.postPauseRemaining > 0)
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

    // 1. Exact Chaos.exe 0x0056c079..0x0056c169: auto-complete active (state==1)
    //    tutorial DIALOGUE matching TutorialCommand and per-command 0x0056c188 arg gate.
    if (pendingDialogueSlot_ && *pendingDialogueSlot_ < script_.events.size()) {
        const std::size_t dlgSlot = *pendingDialogueSlot_;
        const auto& ev = script_.events[dlgSlot];
        if (ev.valid && !slots_[dlgSlot].completed &&
            ev.type == assets::ScenarioEventType::dialogue && ev.conditions.tutorialCommand) {
            const auto expectedCmd =
                simulation::pe32EvtParseInterfaceCommand(*ev.conditions.tutorialCommand);
            if (expectedCmd.has_value() && *expectedCmd == *parsedCmd) {
                const std::int32_t expectedSpell = ev.conditions.tutorialSpell.value_or(-1);
                const std::int32_t expectedSelected = ev.conditions.tutorialSelected.value_or(-1);
                const std::int32_t arg1 =
                    spellId.value_or(world.selectedTutorialSpell.value_or(-1));
                const std::int32_t arg2 =
                    creatureType.value_or(world.selectedCreatureType.value_or(-1));
                if (simulation::pe32EvtInterfaceCommandArgMatches(
                        *parsedCmd, expectedSpell, expectedSelected, arg1, arg2)) {
                    result.dismissedDialogueEventId = ev.id;
                    (void)acknowledgeDialogue(ev.id);
                }
            }
        }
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
        if (!ev.valid || slot.completed)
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
        if (!ev.valid || slot.completed)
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
                : ((slot.prePauseRemaining >= 0 || slot.postPauseRemaining > 0 ||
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


std::vector<ScenarioAction> ScenarioRunner::pollBrainCommandEvents(
    const ScenarioWorldView& world,
    const std::function<bool(std::string_view)>& isActorIdle) {
    std::vector<ScenarioAction> emitted;
    if (!isActorIdle)
        return emitted;
    const std::uint64_t nextTick = elapsedTicks_ + 1u;
    for (std::size_t i = 0; i < script_.events.size(); ++i) {
        if (emitted.size() >= config_.maxActionsPerTick)
            break;
        const auto& ev = script_.events[i];
        auto& slot = slots_[i];
        if (slot.completed || !ev.valid || ev.type != assets::ScenarioEventType::command)
            continue;
        if (slot.postPauseRemaining > 0 || slot.prePauseRemaining >= 0)
            continue;
        // Exact Chaos.exe 0x00440a50 (Brain 0 TaskKind 5, triggerClass = 4):
        // dispatch repeatable (NumberOfActions < 0) COMMAND events on-demand for idle actors
        // before creature scheduling without advancing elapsedTicks_ or prematurely completing
        // one-shot events gated on the 20-tick CheckEvents cadence.
        if (ev.numberOfActions.value_or(1) >= 0)
            continue;
        if (!ev.command.commandCharacter || ev.command.commandCharacter->empty())
            continue;
        if (!isActorIdle(*ev.command.commandCharacter))
            continue;
        const auto match = evaluateConditions(ev, world, /*bypassCommandCadence=*/true, nextTick);
        if (!match.satisfied)
            continue;
        auto act = fireEvent(i, ev, world, match.activeActor);
        act.tick = nextTick;
        emitted.push_back(std::move(act));
    }
    return emitted;
}

std::vector<ScenarioAction> ScenarioRunner::step(const ScenarioWorldView& world) {
    ++elapsedTicks_;
    std::vector<ScenarioAction> emitted;
    // Mirror Chaos.exe inline CheckEvents execution (0x00564e90): when an earlier
    // event in the same tick deploys a character, later events in the same tick
    // (e.g. GreekScript6 EVENT_1 Lucan -> EVENT_26 dialogue, EVENT_59 Charon redeploy)
    // immediately observe that character as ALIVE_IN_BATTLE.
    ScenarioWorldView stepWorld = world;
    auto recordInlineDeployment = [&](const ScenarioAction& action) {
        if (action.type != assets::ScenarioEventType::deployment)
            return;
        const auto* dep = std::get_if<ScenarioDeploymentAction>(&action.payload);
        if (!dep || dep->characterName.empty())
            return;
        for (auto& existing : stepWorld.actors) {
            if (equalsIgnoreCase(existing.name, dep->characterName)) {
                existing.status = ScenarioCharacterStatus::aliveInBattle;
                if (dep->resolvedLocation)
                    existing.position = *dep->resolvedLocation;
                if (dep->initialHealth && *dep->initialHealth > 0) {
                    existing.health = static_cast<std::int32_t>(
                        (static_cast<std::int64_t>(std::max<std::int32_t>(1, existing.maxHealth)) *
                         *dep->initialHealth) /
                        100);
                }
                if (dep->initialMana && *dep->initialMana >= 0) {
                    existing.mana = static_cast<std::int32_t>(
                        (static_cast<std::int64_t>(std::max<std::int32_t>(0, existing.maxMana)) *
                         *dep->initialMana) /
                        100);
                }
                return;
            }
        }
        ScenarioActorState spawned;
        spawned.name = dep->characterName;
        spawned.army = dep->army.empty() ? dep->characterName : dep->army;
        spawned.status = ScenarioCharacterStatus::aliveInBattle;
        spawned.isWizard = dep->wizard || (dep->creatureType && *dep->creatureType == 0);
        spawned.speciesId = dep->creatureType.value_or(spawned.isWizard ? 0 : 10);
        spawned.maxHealth = 100;
        spawned.health = dep->initialHealth.value_or(100);
        spawned.maxMana = 100;
        spawned.mana = dep->initialMana.value_or(100);
        if (dep->resolvedLocation)
            spawned.position = *dep->resolvedLocation;
        stepWorld.actors.push_back(std::move(spawned));
    };

    for (std::size_t i = 0; i < script_.events.size(); ++i) {
        if (emitted.size() >= config_.maxActionsPerTick)
            break;
        const auto& ev = script_.events[i];
        auto& slot = slots_[i];
        if (slot.completed || !ev.valid)
            continue;
        if (pendingDialogueSlot_ && *pendingDialogueSlot_ == i)
            continue;
        // Serialize dialogue chains cleanly when interactive acknowledgment is active.
        if (pendingDialogueSlot_ && ev.type == assets::ScenarioEventType::dialogue)
            continue;

        if (slot.postPauseRemaining > 0) {
            --slot.postPauseRemaining;
            if (slot.postPauseRemaining == 0) {
                applyPe32CompleteEvent(ev, slot, false);
                recomputeTutorialWatch();
            }
            continue;
        }

        if (slot.prePauseRemaining >= 0) {
            if (slot.prePauseRemaining > 0) {
                --slot.prePauseRemaining;
                continue;
            }
            slot.prePauseRemaining = -1;
            const auto match = evaluateConditions(ev, stepWorld);
            emitted.push_back(fireEvent(i, ev, stepWorld, match.activeActor));
            recordInlineDeployment(emitted.back());
            if (slot.postPauseRemaining > 0) {
                --slot.postPauseRemaining;
                if (slot.postPauseRemaining == 0)
                    applyPe32CompleteEvent(ev, slot, false);
            }
            continue;
        }

        const auto match = evaluateConditions(ev, stepWorld);
        if (!match.satisfied)
            continue;

        // Exact Chaos.exe 0x00566d80..0x00566da5: COMMAND (1) bypasses PrePause.
        if (simulation::pe32EvtShouldEnterPrePause(toPe32EventType(ev.type),
                                                   ev.prePause.value_or(0))) {
            slot.prePauseRemaining = *ev.prePause - 1;
            continue;
        }

        emitted.push_back(fireEvent(i, ev, stepWorld, match.activeActor));
        recordInlineDeployment(emitted.back());
        // Exact Chaos.exe World::Update order (0x0046b90b CheckEvents -> 0x0046b915 Update):
        // ScriptManager::Update runs on the same tick after CheckEvents fires an event,
        // decrementing postPause by 1 immediately (e.g. MedievalScript14 EVENT_3: 110 -> 109).
        if (slot.postPauseRemaining > 0) {
            --slot.postPauseRemaining;
            if (slot.postPauseRemaining == 0)
                applyPe32CompleteEvent(ev, slot, false);
        }
    }

    return emitted;
}


} // namespace mnm::game
