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

bool ScenarioRunner::hasActiveCommandEventForCharacter(std::string_view name) const {
    const std::string low = asciiLower(trim(name));
    if (low.empty())
        return false;
    for (std::size_t i = 0; i < script_.events.size(); ++i) {
        const auto& ev = script_.events[i];
        const auto& slot = slots_[i];
        if (!ev.valid || ev.type != assets::ScenarioEventType::command || slot.completed)
            continue;
        // Exact Chaos.exe 0x005234da (StrategicCreatureWork): strategyGuard only
        // suppresses while ev->state == 1 (activeCommand or PrePause). During
        // PostPause, EventManager::FinishEvent already reset ev->state to 0.
        const bool stateActive =
            slot.activeCommand || slot.prePauseRemaining >= 0;
        if (!stateActive)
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

bool ScenarioRunner::completeActiveCommand(std::uint32_t eventId, bool applyPostWait) {
    bool completedAny = false;
    for (std::size_t i = 0; i < script_.events.size(); ++i) {
        if (script_.events[i].id != eventId)
            continue;
        auto& slot = slots_[i];
        if (!slot.activeCommand || slot.completed)
            continue;
        slot.activeCommand = false;
        applyPe32CompleteEvent(script_.events[i], slot, applyPostWait);
        recomputeTutorialWatch();
        completedAny = true;
    }
    return completedAny;
}

bool ScenarioRunner::resetOrphanActiveCommands(const std::set<std::uint32_t>& liveEventIds) {
    bool clearedAny = false;
    for (std::size_t i = 0; i < script_.events.size(); ++i) {
        const auto& ev = script_.events[i];
        auto& slot = slots_[i];
        if (!slot.activeCommand || slot.completed ||
            ev.type != assets::ScenarioEventType::command)
            continue;
        if (liveEventIds.count(ev.id) > 0u)
            continue;
        slot.activeCommand = false;
        clearedAny = true;
    }
    return clearedAny;
}

bool ScenarioRunner::abortActiveCommand(std::uint32_t eventId) {
    bool abortedAny = false;
    for (std::size_t i = 0; i < script_.events.size(); ++i) {
        if (script_.events[i].id != eventId)
            continue;
        auto& slot = slots_[i];
        if (!slot.activeCommand || slot.completed)
            continue;
        slot.activeCommand = false;
        slot.prePauseRemaining = -1;
        slot.postPauseRemaining = 0;
        slot.artefactTriggerCount = 0;
        recomputeTutorialWatch();
        abortedAny = true;
    }
    return abortedAny;
}

std::vector<ScenarioAction> ScenarioRunner::pollBrainCommandEvents(
    const ScenarioWorldView& world,
    const std::function<bool(std::string_view)>& isActorIdle,
    const std::function<bool(const assets::ScenarioEvent&)>& isEventAllowed) {
    std::vector<ScenarioAction> emitted;
    if (!isActorIdle)
        return emitted;
    brainPrePausePolledThisTick_ = true;
    const std::uint64_t nextTick = elapsedTicks_ + 1u;
    for (std::size_t i = 0; i < script_.events.size(); ++i) {
        if (emitted.size() >= config_.maxActionsPerTick)
            break;
        const auto& ev = script_.events[i];
        auto& slot = slots_[i];
        if (slot.completed || slot.activeCommand || !ev.valid ||
            ev.type != assets::ScenarioEventType::command)
            continue;
        if (slot.postPauseRemaining > 0)
            continue;
        // Exact Chaos.exe 0x004417a6..0x0044180b (Brain TaskKind5::Update):
        // COMMAND events armed into PrePause decrement their negative counter
        // and call Creature::MoveTo (0x50fae0) inside Phase 11 BrainManager::Update
        // strictly BEFORE Creature::Update (maintainCreature) on the expiry tick.
        if (slot.prePauseRemaining >= 0) {
            if (config_.deferCommandCompletion) {
                if (slot.prePauseRemaining > 0)
                    --slot.prePauseRemaining;
                if (slot.prePauseRemaining <= 0) {
                    slot.prePauseRemaining = -1;
                    bool skipAlreadyAtLoc = false;
                    if (ev.command.commandCharacter && !ev.command.commandCharacter->empty() &&
                        ev.command.destinationType &&
                        equalsIgnoreCase(*ev.command.destinationType, "LOCATION") &&
                        ev.command.destinationLocation &&
                        !ev.command.destinationLocation->empty() &&
                        !ev.conditions.notAtLocation.value_or(false)) {
                        if (const auto* cmdActor = world.findActor(*ev.command.commandCharacter);
                            cmdActor &&
                            areas_.contains(*ev.command.destinationLocation, cmdActor->position,
                                            config_.strictAreaZ)) {
                            skipAlreadyAtLoc = true;
                        }
                    }
                    if (!skipAlreadyAtLoc) {
                        const auto match = evaluateConditions(ev, world, /*bypassCommandCadence=*/true, nextTick);
                        emitted.push_back(fireEvent(i, ev, world, match.activeActor));
                    }
                }
            }
            continue;
        }
        // Exact Chaos.exe 0x00440a50 (Brain 0 TaskKind 5, triggerClass = 4):
        //   1. Repeatable (NumberOfActions < 0) COMMAND events dispatch on-demand for
        //      idle actors before creature scheduling.
        //   2. Finite (NumberOfActions >= 0) zero-PrePause COMMAND events dispatch on
        //      the 20-tick cadence (nextTick % 20 == 0) for idle actors before
        //      Creature::Update so scripted moves start on the exact tick.
        //   3. Chained PrePause > 0 COMMAND events (Complete1 != empty) arm into
        //      PrePause immediately on the tick after their prerequisite finishes
        //      (bypassing the 20-tick CheckEvents gate via triggerClass = 4).
        if (!ev.command.commandCharacter || ev.command.commandCharacter->empty())
            continue;
        const bool repeatable = (ev.numberOfActions.value_or(1) < 0);
        const bool chainedPrePause =
            config_.deferCommandCompletion && !repeatable &&
            ev.prePause.value_or(0) > 0 && !ev.completeIds.empty();
        if (chainedPrePause) {
            // Exact Chaos.exe 0x00440a50..0x004413dc -> 0x00441702: TaskKind5::ConsiderCandidate
            // checks destination reachability / Guard / Interrupt (isEventAllowed) BEFORE
            // TaskKind5::Init arms PrePause and calls Creature::Reset (e.g. Celtic_R5 EVENT_59
            // where Percival is unreachable from Cornelius). Note TaskKind5::Init can still
            // interrupt a non-idle actor (0x00441719 Creature::Reset), so isActorIdle is not gated.
            if (isEventAllowed && !isEventAllowed(ev))
                continue;
            const auto match = evaluateConditions(ev, world, /*bypassCommandCadence=*/true, nextTick);
            if (!match.satisfied)
                continue;
            // Arm into PrePause and consume this tick's decrement (matching
            // Chaos.exe 0x004417a6 TaskKind5::Init + same-tick Update).
            slot.prePauseRemaining = std::max<std::int32_t>(0, *ev.prePause - 1);
            if (slot.prePauseRemaining <= 0) {
                slot.prePauseRemaining = -1;
                emitted.push_back(fireEvent(i, ev, world, match.activeActor));
            }
            continue;
        }
        // Exact Chaos.exe 0x00440a50 -> 0x0056527d (Brain TaskKind 5, triggerClass = 4):
        //   triggerClass = 4 NEVER gates COMMAND events on (tick % 20 == 0) (only
        //   triggerClass = 1 at 0x005651fd does). Both repeatable (NumberOfActions < 0)
        //   and finite zero-PrePause (NumberOfActions >= 0, PrePause == 0) COMMAND events
        //   dispatch immediately once their prerequisites are met (e.g. Celtic R6 EVENT_8
        //   at t=27, Greek R10 EVENT_4 at t=52).
        if (!repeatable &&
            ((!config_.deferCommandCompletion && (nextTick % 20u) != 0u) ||
             ev.prePause.value_or(0) > 0))
            continue;
        if (!isEventAllowed && ev.command.destinationType &&
            equalsIgnoreCase(*ev.command.destinationType, "LOCATION") &&
            ev.command.destinationLocation && !ev.command.destinationLocation->empty() &&
            !ev.conditions.notAtLocation.value_or(false)) {
            if (const auto* cmdActor = world.findActor(*ev.command.commandCharacter);
                cmdActor &&
                areas_.contains(*ev.command.destinationLocation, cmdActor->position,
                                config_.strictAreaZ)) {
                continue;
            }
        }
        if (!isActorIdle(*ev.command.commandCharacter))
            continue;
        if (isEventAllowed && !isEventAllowed(ev))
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

std::vector<std::size_t> ScenarioRunner::readyBrainCommandEventIndices(
    const ScenarioWorldView& world,
    std::string_view actorName) const {
    std::vector<std::size_t> out;
    const std::string low = asciiLower(trim(actorName));
    if (low.empty())
        return out;
    const std::uint64_t nextTick = elapsedTicks_ + 1u;
    for (std::size_t i = 0; i < script_.events.size(); ++i) {
        const auto& ev = script_.events[i];
        const auto& slot = slots_[i];
        if (slot.completed || slot.activeCommand || !ev.valid ||
            ev.type != assets::ScenarioEventType::command)
            continue;
        // Exact Chaos.exe 0x00565180 + 0x005654e0 (Kind 5 EVT scan):
        // admits any valid COMMAND event with state == 0 (ignores PostPause countdown).
        if (slot.prePauseRemaining >= 0)
            continue;
        if (!ev.command.commandCharacter ||
            asciiLower(trim(*ev.command.commandCharacter)) != low)
            continue;
        // Exact Chaos.exe 0x0055bb94 retail parser quirk:
        // Event::DependentLocation is char[32] (+0xbc..+0xdc) immediately followed
        // by DWORD NotAtLocation (+0xdc). A 32-char name (e.g. Celtic_R8 EVENT_163
        // "CP70 Percivals starting position") has its NUL overwritten by 0x01 when
        // NotAtLocation=True, so 0x56b790 never matches and NotAtLocation stays true.
        if (ev.conditions.dependentLocation &&
            ev.conditions.dependentLocation->size() >= 32u &&
            ev.conditions.notAtLocation.value_or(false)) {
            assets::ScenarioEvent patched = ev;
            patched.conditions.dependentLocation.reset();
            patched.conditions.notAtLocation.reset();
            const auto match = evaluateConditions(patched, world, /*bypassCommandCadence=*/true, nextTick);
            if (!match.satisfied)
                continue;
            out.push_back(i);
            continue;
        }
        const auto match = evaluateConditions(ev, world, /*bypassCommandCadence=*/true, nextTick);
        if (!match.satisfied)
            continue;
        out.push_back(i);
    }
    return out;
}

std::optional<ScenarioAction> ScenarioRunner::activateBrainCommandEvent(
    std::size_t eventIndex,
    const ScenarioWorldView& world) {
    if (eventIndex >= script_.events.size())
        return std::nullopt;
    const auto& ev = script_.events[eventIndex];
    auto& slot = slots_[eventIndex];
    if (slot.completed || slot.activeCommand || !ev.valid ||
        ev.type != assets::ScenarioEventType::command)
        return std::nullopt;
    const std::uint64_t nextTick = elapsedTicks_ + 1u;
    const auto match = evaluateConditions(ev, world, /*bypassCommandCadence=*/true, nextTick);
    auto act = fireEvent(eventIndex, ev, world, match.activeActor);
    act.tick = nextTick;
    return act;
}

std::vector<ScenarioAction> ScenarioRunner::advanceAutoDismissDialogues(
    const ScenarioWorldView& world) {
    std::vector<ScenarioAction> emitted;
    dialogueAutoDismissedThisTick_ = false;
    autoDismissAdvancedThisTick_ = true;
    bool dismissedAny = false;
    for (std::size_t i = 0; i < script_.events.size(); ++i) {
        auto& slot = slots_[i];
        if (slot.dialogueDismissRemaining <= 0 || slot.completed)
            continue;
        --slot.dialogueDismissRemaining;
        if (slot.dialogueDismissRemaining == 0) {
            applyPe32CompleteEvent(script_.events[i], slot, true);
            recomputeTutorialWatch();
            dialogueAutoDismissedThisTick_ = true;
            dismissedAny = true;
        }
    }
    if (dismissedAny) {
        const std::uint64_t nextTick = elapsedTicks_ + 1u;
        bool progress = true;
        while (progress) {
            progress = false;
            for (std::size_t i = 0; i < script_.events.size(); ++i) {
                const auto& ev = script_.events[i];
                auto& slot = slots_[i];
                if (slot.completed || slot.activeCommand || slot.activeDialogue ||
                    slot.dialogueDismissRemaining > 0 ||
                    !ev.valid || ev.type != assets::ScenarioEventType::dialogue)
                    continue;
                if (slot.postPauseRemaining > 0 || slot.prePauseRemaining >= 0)
                    continue;
                if (ev.prePause.value_or(0) > 0 || ev.completeIds.empty())
                    continue;
                const auto match = evaluateConditions(ev, world, false, nextTick);
                if (!match.satisfied)
                    continue;
                auto act = fireEvent(i, ev, world, match.activeActor);
                act.tick = nextTick;
                emitted.push_back(std::move(act));
                progress = true;
            }
        }
    }
    return emitted;
}

void ScenarioRunner::seedActorPositions(const ScenarioWorldView& world) {
    lastActorPositions_.clear();
    for (const auto& a : world.actors) {
        if (!a.name.empty())
            lastActorPositions_[asciiLower(trim(a.name))] = a.position;
    }
}

std::vector<ScenarioAction> ScenarioRunner::pollTriggerLocationDialogues(
    const ScenarioWorldView& world) {
    std::vector<ScenarioAction> emitted;
    if (pendingDialogueSlot_)
        return emitted;
    const std::uint64_t nextTick = elapsedTicks_ + 1u;
    for (std::size_t i = 0; i < script_.events.size(); ++i) {
        if (emitted.size() >= config_.maxActionsPerTick)
            break;
        const auto& ev = script_.events[i];
        auto& slot = slots_[i];
        if (slot.completed || slot.activeCommand || slot.activeDialogue ||
            slot.dialogueDismissRemaining > 0 || !ev.valid)
            continue;
        if (slot.postPauseRemaining > 0 || slot.prePauseRemaining >= 0)
            continue;
        if (ev.type != assets::ScenarioEventType::dialogue &&
            ev.type != assets::ScenarioEventType::trap)
            continue;
        if (!ev.conditions.triggerLocation || ev.conditions.triggerLocation->empty())
            continue;
        if (ev.prePause.value_or(0) > 0)
            continue;
        const auto match = evaluateConditions(ev, world, false, nextTick);
        if (!match.satisfied)
            continue;
        auto act = fireEvent(i, ev, world, match.activeActor);
        act.tick = nextTick;
        emitted.push_back(std::move(act));
        if (pendingDialogueSlot_)
            break;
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

    // Pass 0: advance non-pausing auto-dismiss SpeechBox timers if caller did not
    // already advance them via advanceAutoDismissDialogues() before Brain polling.
    if (!autoDismissAdvancedThisTick_) {
        dialogueAutoDismissedThisTick_ = false;
        for (std::size_t i = 0; i < script_.events.size(); ++i) {
            auto& slot = slots_[i];
            if (slot.dialogueDismissRemaining <= 0 || slot.completed)
                continue;
            --slot.dialogueDismissRemaining;
            if (slot.dialogueDismissRemaining == 0) {
                applyPe32CompleteEvent(script_.events[i], slot, true);
                recomputeTutorialWatch();
                dialogueAutoDismissedThisTick_ = true;
            }
        }
    }
    autoDismissAdvancedThisTick_ = false;

    // Exact Chaos.exe World::Update order:
    // Pass 0 (Creature::Move / cell flag 0x4000 TriggerLocation, 0x005121c0 -> 0x00564e90(1)):
    //   TriggerLocation events fire during creature movement BEFORE Phase 24 CheckEvents(0),
    //   so any lower-indexed event gated by Complete1..4 on a TriggerLocation event
    //   (e.g. Celtic_R9 EVENT_82 gated on EVENT_95) evaluates on the SAME tick in Pass 1.
    // Pass 1 (Phase 24 CheckEvents(0), 0x0046b90b): single linear scan 0..N-1 of IDLE events.
    //   Events with PrePause > 0 (except COMMAND, 0x00566d87) enter PrePause (state = 1)
    //   at full configured prePause so Pass 2 decrements them by 1 on this same tick.
    //   Lower-indexed events gated on a non-TriggerLocation event completing in Pass 1
    //   (e.g. Celtic_R9 EVENT_17 gated on EVENT_36) wait until the next tick.
    std::vector<bool> firedInPass2PrePause(script_.events.size(), false);
    std::vector<bool> armedInPass1PrePause(script_.events.size(), false);
    auto tryFirePass1Slot = [&](std::size_t i) {
        if (emitted.size() >= config_.maxActionsPerTick)
            return;
        const auto& ev = script_.events[i];
        auto& slot = slots_[i];
        if (slot.completed || slot.activeCommand || slot.activeDialogue ||
            slot.dialogueDismissRemaining > 0 || !ev.valid)
            return;
        if (slot.postPauseRemaining > 0 || slot.prePauseRemaining >= 0)
            return;
        if (pendingDialogueSlot_ && (*pendingDialogueSlot_ == i ||
                                     ev.type == assets::ScenarioEventType::dialogue)) {
            return;
        }

        if (ev.type == assets::ScenarioEventType::command) {
            // Exact Chaos.exe 0x00566d87 -> 0x0056b590: Phase 24 CheckEvents never
            // directly activates a COMMAND event into state == 1 or moves a creature;
            // it only cancels non-Kind-5 Brain tasks so Brain TaskKind 5
            // (pollBrainCommandEvents) dispatches it when idle/eligible (including
            // chained PrePause > 0 COMMAND events with Complete1 != empty).
            if (config_.deferCommandCompletion &&
                (ev.prePause.value_or(0) <= 0 ||
                 (brainPrePausePolledThisTick_ && !ev.completeIds.empty())))
                return;
            if (ev.command.commandCharacter && !ev.command.commandCharacter->empty() &&
                ev.command.destinationType &&
                equalsIgnoreCase(*ev.command.destinationType, "LOCATION") &&
                ev.command.destinationLocation && !ev.command.destinationLocation->empty() &&
                !ev.conditions.notAtLocation.value_or(false)) {
                if (const auto* cmdActor = stepWorld.findActor(*ev.command.commandCharacter);
                    cmdActor &&
                    areas_.contains(*ev.command.destinationLocation, cmdActor->position,
                                    config_.strictAreaZ)) {
                    return;
                }
            }
        }

        const auto match = evaluateConditions(ev, stepWorld);
        if (!match.satisfied)
            return;
        // Exact Chaos.exe 0x005121c0 -> 0x00564e90(1): TriggerLocation events fire
        // when a creature steps onto a flagged tile (cell != prevCell), not every tick
        // while standing stationary inside the area (e.g. GreekScript12 EVENT_121..130
        // GL23 Mana drain location).
        if (ev.conditions.triggerLocation && !ev.conditions.triggerLocation->empty() &&
            ev.numberOfActions.value_or(1) < 0 && match.activeActor != nullptr) {
            const std::string key = asciiLower(trim(match.activeActor->name));
            const auto prevIt = lastActorPositions_.find(key);
            if (prevIt != lastActorPositions_.end() &&
                prevIt->second.x == match.activeActor->position.x &&
                prevIt->second.y == match.activeActor->position.y &&
                prevIt->second.z == match.activeActor->position.z) {
                return;
            }
        }

        // Exact Chaos.exe 0x00566d80..0x00566da5: non-COMMAND events with PrePause > 0
        // enter PrePause directly; COMMAND events with PrePause > 0 enter PrePause
        // when deferred Brain TaskKind 5 scheduling is active (0x00564b78).
        const bool enterPrePause =
            simulation::pe32EvtShouldEnterPrePause(toPe32EventType(ev.type),
                                                   ev.prePause.value_or(0)) ||
            (config_.deferCommandCompletion &&
             ev.type == assets::ScenarioEventType::command &&
             ev.prePause.value_or(0) > 0);
        if (enterPrePause) {
            slot.prePauseRemaining = *ev.prePause;
            armedInPass1PrePause[i] = true;
            return;
        }

        emitted.push_back(fireEvent(i, ev, stepWorld, match.activeActor));
        recordInlineDeployment(emitted.back());
    };
    for (std::size_t i = 0; i < script_.events.size(); ++i) {
        if (emitted.size() >= config_.maxActionsPerTick)
            break;
        const auto& ev = script_.events[i];
        if (!ev.conditions.triggerLocation || ev.conditions.triggerLocation->empty())
            continue;
        tryFirePass1Slot(i);
    }
    for (std::size_t i = 0; i < script_.events.size(); ++i) {
        if (emitted.size() >= config_.maxActionsPerTick)
            break;
        const auto& ev = script_.events[i];
        if (ev.conditions.triggerLocation && !ev.conditions.triggerLocation->empty())
            continue;
        tryFirePass1Slot(i);
    }

    // Pass 2 (EventManager::Update, 0x00564b47): tick ACTIVE (state == 1) events.
    //   - PrePause decrements by 1; when it reaches 0, ExecuteEvent fires immediately
    //     (jumping to 0x00564c7a without also decrementing PostPause on the same tick).
    //   - PostPause decrements by 1; when it reaches 0, FinishPostPause (0x00564d60)
    //     completes or resets the event to Idle for next tick's Pass 1.
    for (std::size_t i = 0; i < script_.events.size(); ++i) {
        const auto& ev = script_.events[i];
        auto& slot = slots_[i];
        if (slot.completed || slot.activeCommand || slot.activeDialogue ||
            slot.dialogueDismissRemaining > 0 || !ev.valid)
            continue;
        if (pendingDialogueSlot_ && *pendingDialogueSlot_ == i)
            continue;

        if (slot.prePauseRemaining >= 0) {
            if (brainPrePausePolledThisTick_ && config_.deferCommandCompletion &&
                ev.type == assets::ScenarioEventType::command &&
                !armedInPass1PrePause[i]) {
                continue;
            }
            if (slot.prePauseRemaining > 0)
                --slot.prePauseRemaining;
            if (slot.prePauseRemaining <= 0) {
                slot.prePauseRemaining = -1;
                if (emitted.size() < config_.maxActionsPerTick &&
                    !(pendingDialogueSlot_ && ev.type == assets::ScenarioEventType::dialogue)) {
                    if (ev.type == assets::ScenarioEventType::command &&
            ev.command.commandCharacter && !ev.command.commandCharacter->empty() &&
            ev.command.destinationType &&
            equalsIgnoreCase(*ev.command.destinationType, "LOCATION") &&
            ev.command.destinationLocation && !ev.command.destinationLocation->empty() &&
            !ev.conditions.notAtLocation.value_or(false)) {
            if (const auto* cmdActor = stepWorld.findActor(*ev.command.commandCharacter);
                cmdActor &&
                areas_.contains(*ev.command.destinationLocation, cmdActor->position,
                                config_.strictAreaZ)) {
                continue;
            }
        }

        const auto match = evaluateConditions(ev, stepWorld);
                    emitted.push_back(fireEvent(i, ev, stepWorld, match.activeActor));
                    recordInlineDeployment(emitted.back());
                    firedInPass2PrePause[i] = true;
                }
            }
            continue;
        }

        if (slot.postPauseRemaining > 0 && !firedInPass2PrePause[i]) {
            --slot.postPauseRemaining;
            if (slot.postPauseRemaining == 0) {
                applyPe32CompleteEvent(ev, slot, false);
                recomputeTutorialWatch();
            }
        }
    }
    brainPrePausePolledThisTick_ = false;
    seedActorPositions(world);

    return emitted;
}


} // namespace mnm::game
