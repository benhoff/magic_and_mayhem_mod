#include "scenario_runner_internal.hpp"
#include <algorithm>

namespace mnm::game {
using namespace scenario_detail;

std::optional<Point> ScenarioRunner::resolveLocationOrActor(
    const std::optional<std::string>& locationName,
    const std::optional<std::string>& actorName,
    const ScenarioWorldView& world) const {
    if (locationName) {
        if (const auto pt = areas_.centerOf(*locationName))
            return pt;
    }
    if (actorName) {
        if (const auto* actor = world.findActor(*actorName);
            actor && (actor->status == ScenarioCharacterStatus::aliveInBattle ||
                      actor->status == ScenarioCharacterStatus::deadInBattle)) {
            return actor->position;
        }
    }
    return std::nullopt;
}

ScenarioDialogueAction ScenarioRunner::buildDialogueAction(
    const assets::ScenarioEvent& ev,
    const ScenarioWorldView& world) const {
    ScenarioDialogueAction p;
    p.speakingCharacter = ev.dialogue.speakingCharacter.value_or(std::string{});
    p.speakerName = ev.dialogue.speakerName.value_or(p.speakingCharacter);
    p.speech = ev.dialogue.speech.value_or(std::string{});
    p.portrait = ev.dialogue.portrait.value_or(std::string{});
    p.scrollType = ev.dialogue.scrollType;
    p.illuminate = ev.dialogue.illuminate.value_or(false);
    p.dontScrollBack = ev.dialogue.dontScrollBack.value_or(false);
    p.disembodied = ev.dialogue.disembodied.value_or(false);
    p.sound = ev.dialogue.sound.value_or(std::string{});
    p.locationName = ev.dialogue.speechLocation.value_or(std::string{});
    p.resolvedLocation =
        resolveLocationOrActor(ev.dialogue.speechLocation, ev.dialogue.speakingCharacter, world);
    p.hermesAtCharacter = ev.dialogue.hermesAtCharacter.value_or(false);
    p.hermesWait = ev.dialogue.hermesWait.value_or(false);
    p.interrupt = ev.dialogue.interrupt.value_or(false);
    p.speechArtefact = ev.dialogue.speechArtefact.value_or(std::string{});
    p.tutorialCommand = ev.conditions.tutorialCommand.value_or(std::string{});
    p.tutorialSpell = ev.conditions.tutorialSpell;
    p.tutorialSelected = ev.conditions.tutorialSelected;
    return p;
}

ScenarioDeploymentAction ScenarioRunner::buildDeploymentAction(
    const assets::ScenarioEvent& ev,
    const ScenarioWorldView& world) const {
    ScenarioDeploymentAction p;
    p.characterName = ev.deployment.deployedCharacter.value_or(std::string{});
    p.army = ev.deployment.deployedArmy.value_or(std::string{});
    p.deploymentType = ev.deployment.deploymentType.value_or(std::string{});
    p.locationName = ev.deployment.deploymentLocation.value_or(std::string{});
    p.deployNextToCharacter = ev.deployment.deployNextToCharacter.value_or(std::string{});
    p.resolvedLocation = resolveLocationOrActor(ev.deployment.deploymentLocation,
                                                ev.deployment.deployNextToCharacter, world);
    p.creatureType = ev.deployment.creatureType;
    p.wizard = ev.deployment.wizard.value_or(false);
    p.temporary = ev.deployment.temporary.value_or(false);
    p.initialHealth = ev.deployment.initialHealth;
    p.initialMana = ev.deployment.initialMana;
    p.initialManaFromTypo = ev.deployment.initialManaFromTypo;
    p.initialPoison = ev.deployment.initialPoison;
    p.rank = ev.deployment.rank.value_or(std::string{});
    p.aggression = ev.deployment.aggression;
    p.guard = ev.deployment.guard.value_or(false);
    p.wanderMode = ev.deployment.wanderMode;
    p.wanderRange = ev.deployment.wanderRange;
    p.wanderDistance = ev.deployment.wanderDistance;
    p.wanderDelay = ev.deployment.wanderDelay;
    p.equipment = ev.deployment.equipment.value_or(std::string{});
    p.artefacts = ev.deployment.artefacts;
    p.deployedArtefact = ev.deployment.deployedArtefact;
    p.keyCharacter = ev.deployment.keyCharacter.value_or(false);
    p.illusion = ev.deployment.illusion.value_or(false);
    p.undead = ev.deployment.undead.value_or(false);
    p.invisibilityTicks = ev.deployment.invisibility;
    p.ironSkinTicks = ev.deployment.ironSkin;
    p.hasteTicks = ev.deployment.haste;
    p.bloodlustTicks = ev.deployment.bloodlust;
    p.levitationTicks = ev.deployment.levitation;
    p.gorgonStareTicks = ev.deployment.gorgonStare;
    p.earthBindTicks = ev.deployment.earthBind;
    p.maxSpeed = ev.deployment.maxSpeed;
    p.manaBoost = ev.deployment.manaBoost.value_or(false);
    p.unsummonDuration = ev.deployment.unsummonDuration;
    p.promotion = ev.deployment.promotion.value_or(std::string{});
    p.deployNextToArtefact = ev.deployment.deployNextToArtefact.value_or(false);
    for (const auto& kv : ev.rawFields) {
        if (equalsIgnoreCase(kv.key, "DeployNextToArtefact") ||
            equalsIgnoreCase(kv.key, "DeployArtefact") ||
            equalsIgnoreCase(kv.key, "Artefact")) {
            if (const auto id = parseSignedIntToken(kv.value)) {
                p.deployNextToArtefactId = *id;
                break;
            }
        }
    }
    if (!p.deployNextToArtefactId && equalsIgnoreCase(p.deploymentType, "ARTEFACT") &&
        ev.conditions.dependentArtefact) {
        p.deployNextToArtefactId = ev.conditions.dependentArtefact;
    }
    if (!p.resolvedLocation && p.deployNextToArtefactId) {
        for (const auto& [artId, pos] : world.groundArtefacts) {
            if (artId == *p.deployNextToArtefactId) {
                p.resolvedLocation = pos;
                break;
            }
        }
    }
    p.rating = ev.deployment.rating;
    p.canCastOnAllies = ev.deployment.canCastOnAllies;
    p.safeArmy = ev.deployment.safeArmy.value_or(std::string{});
    p.safeRoute = ev.deployment.safeRoute;
    return p;
}

ScenarioTrapAction ScenarioRunner::buildTrapAction(
    const assets::ScenarioEvent& ev,
    const ScenarioWorldView& world,
    const ScenarioActorState* activeActor) const {
    ScenarioTrapAction p;
    p.trapTarget = ev.trap.trapTarget.value_or(std::string{});
    p.trapTargetCharacter = ev.trap.trapTargetCharacter.value_or(std::string{});
    p.trapTargetLocation = ev.trap.trapTargetLocation.value_or(std::string{});
    p.resolvedTargetLocation =
        resolveLocationOrActor(ev.trap.trapTargetLocation, ev.trap.trapTargetCharacter, world);
    if (activeActor) {
        p.triggeringCharacter = activeActor->name;
        const auto targetKind = pe32TrapParseTarget(p.trapTarget);
        if (targetKind == Pe32TrapTarget::Active || targetKind == Pe32TrapTarget::Triggering)
            p.resolvedTargetLocation = activeActor->position;
    }
    p.sourceLocation = ev.trap.sourceLocation.value_or(std::string{});
    p.resolvedSourceLocation = resolveLocationOrActor(ev.trap.sourceLocation, std::nullopt, world);
    p.trapSpell = ev.trap.trapSpell;
    p.terrainEvent = ev.trap.terrainEvent.value_or(std::string{});
    p.createdTerrain = ev.trap.createdTerrain;
    p.poisonCharacter = ev.trap.poisonCharacter;
    p.sound = ev.trap.sound.value_or(std::string{});
    p.soundDelay = ev.soundDelay;
    p.centre = ev.trap.centre.value_or(false);
    p.promotion = ev.deployment.promotion.value_or(std::string{});
    p.change = ev.trap.change.value_or(false);
    p.changedLocation = ev.trap.changedLocation.value_or(std::string{});
    return p;
}

ScenarioCommandAction ScenarioRunner::buildCommandAction(
    const assets::ScenarioEvent& ev,
    const ScenarioWorldView& world) const {
    ScenarioCommandAction p;
    p.commandCharacter = ev.command.commandCharacter.value_or(std::string{});
    p.destinationType = ev.command.destinationType.value_or(std::string{});
    p.destinationLocation = ev.command.destinationLocation.value_or(std::string{});
    p.destinationCharacter = ev.command.destinationCharacter.value_or(std::string{});
    p.resolvedDestination = resolveLocationOrActor(ev.command.destinationLocation,
                                                   ev.command.destinationCharacter, world);
    p.targetCharacter = ev.command.targetCharacter.value_or(std::string{});
    p.spellToCast = ev.command.spellToCast;
    p.spellTarget = ev.command.spellTarget.value_or(std::string{});
    p.manaBoost = ev.deployment.manaBoost.value_or(false);
    p.dropArtefact = ev.command.dropArtefact.value_or(false);
    p.giveArtefact = ev.command.giveArtefact.value_or(false);
    p.rating = ev.command.rating;
    p.commandArtefact = ev.command.commandArtefact;
    p.destinationArtefact = ev.command.destinationArtefact;
    p.rangeToArtefact = ev.conditions.rangeToArtefact;
    p.threshold = ev.conditions.threshold;
    p.interrupt = ev.dialogue.interrupt;
    p.safeRoute = ev.deployment.safeRoute;
    return p;
}

ScenarioDiplomacyAction ScenarioRunner::executeDiplomacyAction(const assets::ScenarioEvent& ev) {
    ScenarioDiplomacyAction p;
    p.diplomacyArmy = ev.diplomacy.diplomacyArmy.value_or(std::string{});
    p.diplomacyCharacter = ev.diplomacy.diplomacyCharacter.value_or(std::string{});
    p.newArmy = ev.diplomacy.newArmy.value_or(std::string{});
    p.firstArmy = ev.diplomacy.firstArmy.value_or(std::string{});
    p.secondArmy = ev.diplomacy.secondArmy.value_or(std::string{});
    p.friendlyArmy = ev.diplomacy.friendlyArmy.value_or(std::string{});
    p.hostileArmy = ev.diplomacy.hostileArmy.value_or(std::string{});
    p.hostile = ev.diplomacy.hostile;
    p.viewArmy = ev.conditions.viewArmy.value_or(std::string{});
    p.canView = ev.conditions.canView;

    // Apply army-to-army alliance and shared-vision mutations to runner's diplomacy state.
    if (isStandaloneLegacyDiplomacyPair(ev) && !p.firstArmy.empty() && !p.secondArmy.empty() &&
        p.hostile) {
        diplomacy_.setRelation(p.firstArmy, p.secondArmy,
                               *p.hostile ? assets::ArmyRelation::enemy
                                          : assets::ArmyRelation::friendly);
    }
    if (!p.diplomacyArmy.empty() && !p.friendlyArmy.empty())
        diplomacy_.setRelation(p.diplomacyArmy, p.friendlyArmy, assets::ArmyRelation::friendly);
    if (!p.diplomacyArmy.empty() && !p.hostileArmy.empty())
        diplomacy_.setRelation(p.diplomacyArmy, p.hostileArmy, assets::ArmyRelation::enemy);
    if (!p.diplomacyArmy.empty() && !p.viewArmy.empty() && p.canView)
        diplomacy_.setCanView(p.diplomacyArmy, p.viewArmy, *p.canView);
    return p;
}

ScenarioExperienceAction ScenarioRunner::executeExperienceAction(const assets::ScenarioEvent& ev) {
    ScenarioExperienceAction p;
    p.character = ev.experience.experienceCharacter.value_or(std::string{});
    p.points = ev.experience.experiencePoints.value_or(0);
    p.text = ev.experience.experienceText.value_or(std::string{});
    p.experienceType = ev.experience.experienceType.value_or(std::string{});
    p.itemGained = ev.conditions.itemGained;
    awardedExperience_.push_back(p);
    totalExperiencePoints_ += p.points;
    if (p.itemGained &&
        std::find(gainedItems_.begin(), gainedItems_.end(), *p.itemGained) == gainedItems_.end()) {
        gainedItems_.push_back(*p.itemGained);
    }
    return p;
}

ScenarioPortalAction ScenarioRunner::executePortalAction(const assets::ScenarioEvent& ev,
                                                         const ScenarioWorldView& world) {
    ScenarioPortalAction p;
    p.portalPosition = ev.portal.portalPosition.value_or(std::string{});
    p.portalLocation = ev.portal.portalLocation.value_or(std::string{});
    p.portalCharacter = ev.portal.portalCharacter.value_or(std::string{});
    p.dependentCharacter = ev.conditions.dependentCharacter.value_or(std::string{});
    p.dependentCharacterStatus = ev.conditions.dependentCharacterStatus.value_or(std::string{});
    for (const auto& kv : ev.rawFields) {
        if (equalsIgnoreCase(kv.key, "PortalArtefact") ||
            equalsIgnoreCase(kv.key, "Artefact")) {
            if (const auto id = parseSignedIntToken(kv.value)) {
                p.portalArtefact = *id;
                break;
            }
        }
    }
    if (!p.portalArtefact && equalsIgnoreCase(p.portalPosition, "ARTEFACT")) {
        if (ev.deployment.deployedArtefact)
            p.portalArtefact = ev.deployment.deployedArtefact;
        else if (ev.conditions.dependentArtefact)
            p.portalArtefact = ev.conditions.dependentArtefact;
    }
    p.resolvedLocation =
        resolveLocationOrActor(ev.portal.portalLocation, ev.portal.portalCharacter, world);
    if (!p.resolvedLocation && equalsIgnoreCase(p.portalPosition, "ARTEFACT") &&
        p.portalArtefact) {
        for (const auto& [artId, pos] : world.groundArtefacts) {
            if (artId == *p.portalArtefact) {
                p.resolvedLocation = pos;
                break;
            }
        }
    }
    p.countdown = ev.portal.portalCountdown;
    if (ev.conditions.rangeFromCharacter)
        p.rangeFromCharacter = parseSignedIntToken(*ev.conditions.rangeFromCharacter);
    if (ev.dialogue.sound)
        p.sound = *ev.dialogue.sound;
    p.soundDelay = ev.soundDelay;
    openedPortals_.push_back(p);
    return p;
}

ScenarioFlagAction ScenarioRunner::executeFlagAction(const assets::ScenarioEvent& ev) {
    // Exact Chaos.exe 0x00566def..0x00566e1b: ClearFlag executes FIRST, then SetFlag,
    // both strictly bounded to [0, 60).
    const auto res = simulation::pe32EvtExecuteFlagAction(
        flagTable_, ev.flag.clearFlag.value_or(-1), ev.flag.setFlag.value_or(-1));
    ScenarioFlagAction p;
    p.clearedFlagId = res.clearedIndex;
    p.setFlagId = res.setIndex;
    if (res.setIndex) {
        p.flagId = *res.setIndex;
        p.value = true;
    } else if (res.clearedIndex) {
        p.flagId = *res.clearedIndex;
        p.value = false;
    }
    return p;
}

ScenarioAction ScenarioRunner::fireEvent(std::size_t slotIndex,
                                         const assets::ScenarioEvent& ev,
                                         const ScenarioWorldView& world,
                                         const ScenarioActorState* activeActor) {
    auto& slot = slots_[slotIndex];
    ++slot.actionsExecuted;

    ScenarioAction action;
    action.eventId = ev.id;
    action.tick = elapsedTicks_;
    action.type = ev.type;

    switch (ev.type) {
    case assets::ScenarioEventType::dialogue:
        action.payload = buildDialogueAction(ev, world);
        break;
    case assets::ScenarioEventType::deployment:
        action.payload = buildDeploymentAction(ev, world);
        break;
    case assets::ScenarioEventType::trap:
        action.payload = buildTrapAction(ev, world, activeActor);
        break;
    case assets::ScenarioEventType::command:
        action.payload = buildCommandAction(ev, world);
        break;
    case assets::ScenarioEventType::diplomacy:
        action.payload = executeDiplomacyAction(ev);
        break;
    case assets::ScenarioEventType::experience:
        action.payload = executeExperienceAction(ev);
        break;
    case assets::ScenarioEventType::portal:
        action.payload = executePortalAction(ev, world);
        break;
    case assets::ScenarioEventType::flag:
        action.payload = executeFlagAction(ev);
        break;
    case assets::ScenarioEventType::none:
    case assets::ScenarioEventType::unknown:
    default:
        action.payload = ScenarioGateAction{};
        break;
    }

    if (ev.type == assets::ScenarioEventType::dialogue && !config_.autoCompleteDialogue) {
        pendingDialogueEventId_ = ev.id;
        pendingDialogueSlot_ = slotIndex;
    } else if (ev.type == assets::ScenarioEventType::dialogue &&
               config_.autoDialogueDismissDelayTicks > 0u &&
               !dialogueAutoDismissedThisTick_) {
        // Exact Chaos.exe single global SpeechBox (0x00658964) + oracle_observer.c
        // global auto-dismiss timer: if another non-pausing DIALOGUE is already open
        // waiting to auto-dismiss (e.g. Celtic_R9 EVENT_4 when EVENT_7 fires 1 tick
        // later), superseding it leaves the older event orphaned in state == 1
        // (activeDialogue = true) and inherits its remaining dismiss ticks.
        std::int32_t dismissTicks =
            static_cast<std::int32_t>(config_.autoDialogueDismissDelayTicks);
        for (std::size_t j = 0; j < slots_.size(); ++j) {
            if (j == slotIndex || slots_[j].completed || slots_[j].dialogueDismissRemaining <= 0)
                continue;
            dismissTicks = std::min(dismissTicks, slots_[j].dialogueDismissRemaining);
            slots_[j].dialogueDismissRemaining = 0;
            slots_[j].activeDialogue = true;
        }
        slot.dialogueDismissRemaining = dismissTicks;
    } else if (ev.type == assets::ScenarioEventType::command && config_.deferCommandCompletion) {
        // Exact Chaos.exe 0x00564bbf..0x00564c77 & 0x00441ce3: COMMAND events remain
        // ACTIVE (state = 1) while their Brain TaskKind 5 executes and complete via
        // EventManager::FinishEvent (0x00564d60) when the task arrives or terminates.
        slot.activeCommand = true;
    } else {
        applyPe32CompleteEvent(ev, slot, true);
        recomputeTutorialWatch();
    }
    return action;
}


} // namespace mnm::game
