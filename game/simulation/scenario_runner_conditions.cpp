#include "scenario_runner_internal.hpp"
#include <algorithm>

namespace mnm::game {
using namespace scenario_detail;

bool ScenarioRunner::dependenciesSatisfied(const assets::ScenarioEvent& ev) const {
    if (!ev.completeIds.empty()) {
        std::vector<simulation::Pe32EvtState> states;
        states.reserve(ev.completeIds.size());
        for (std::uint32_t dep : ev.completeIds) {
            states.push_back(isCompleted(dep) ? simulation::Pe32EvtState::Completed
                                              : simulation::Pe32EvtState::Idle);
        }
        // Exact PE32 Event::Init (0x005599d0): +0x54 allComplete defaults to 0 (false = OR).
        if (!simulation::pe32EvtDependencyGroupAllows(
                states, /*requireCompleted=*/true, ev.allComplete.value_or(false))) {
            return false;
        }
    }
    if (!ev.incompleteIds.empty()) {
        std::vector<simulation::Pe32EvtState> states;
        states.reserve(ev.incompleteIds.size());
        for (std::uint32_t dep : ev.incompleteIds) {
            states.push_back(isCompleted(dep) ? simulation::Pe32EvtState::Completed
                                              : simulation::Pe32EvtState::Idle);
        }
        // Exact PE32 Event::Init (0x005599e1): +0x6c allIncomplete defaults to 0 (false = OR).
        if (!simulation::pe32EvtDependencyGroupAllows(
                states, /*requireCompleted=*/false, ev.allIncomplete.value_or(false))) {
            return false;
        }
    }
    return true;
}

bool ScenarioRunner::evaluateBasicEventGates(const assets::ScenarioEvent& ev,
                                             const ScenarioWorldView& world,
                                             std::uint64_t evalTick) const {
    // 1. Time window (TimeElapsed / TimeLimit)
    const std::uint32_t timeElapsed =
        (ev.timeElapsed && *ev.timeElapsed > 0) ? static_cast<std::uint32_t>(*ev.timeElapsed) : 0u;
    const std::uint32_t timeLimit =
        (ev.timeLimit && *ev.timeLimit > 0) ? static_cast<std::uint32_t>(*ev.timeLimit) : 0u;
    if (!simulation::pe32EvtTimeWindowAllows(evalTick, timeElapsed, timeLimit))
        return false;
    // 2. Complete1..5 / InComplete1..5 AND/OR dependency gates
    if (!dependenciesSatisfied(ev))
        return false;
    // 3. Signed inclusive difficulty gate (-1 = unconstrained)
    if (!simulation::pe32EvtDifficultyAllows(
            config_.difficulty,
            ev.minimumDifficulty.value_or(-1),
            ev.maximumDifficulty.value_or(-1))) {
        return false;
    }

    const auto& c = ev.conditions;

    // 4. Campaign 60-slot flag gates (FlagSet / FlagClear, -1 = unconstrained)
    if (!simulation::pe32EvtFlagGatesAllow(
            flagTable_, c.flagSet.value_or(-1), c.flagClear.value_or(-1))) {
        return false;
    }
    // 5. Cross-region completion gates (-1 = unconstrained)
    if (c.regionComplete && *c.regionComplete != -1 &&
        world.completedRegions.find(*c.regionComplete) == world.completedRegions.end()) {
        return false;
    }
    if (c.regionIncomplete && *c.regionIncomplete != -1 &&
        world.completedRegions.find(*c.regionIncomplete) != world.completedRegions.end()) {
        return false;
    }

    if (c.isAligned && !equalsIgnoreCase(world.playerAlignment, *c.isAligned))
        return false;
    if (c.notAligned && equalsIgnoreCase(world.playerAlignment, *c.notAligned))
        return false;

    // On EXPERIENCE events, ItemGained is an action reward (e.g. CelticScript2 EVENT_40 Tincal,
    // CelticScript4 EVENT_43 Clover). On other event types, treat it as a possession gate.
    if (c.itemGained && ev.type != assets::ScenarioEventType::experience) {
        const bool inWorld = world.gainedItems.find(*c.itemGained) != world.gainedItems.end();
        const bool inRunner =
            std::find(gainedItems_.begin(), gainedItems_.end(), *c.itemGained) != gainedItems_.end();
        if (!inWorld && !inRunner)
            return false;
    }

    // Diplomacy condition (FirstArmy + SecondArmy + Hostile) applies to all non-DIPLOMACY
    // events and to DIPLOMACY events that carry explicit DiplomacyArmy/FriendlyArmy/HostileArmy/ViewArmy
    // mutation fields (e.g. GreekScript8 EVENT_19/29/99/100, MedievalScript16 EVENT_136).
    if (ev.diplomacy.firstArmy && ev.diplomacy.secondArmy && ev.diplomacy.hostile &&
        !isStandaloneLegacyDiplomacyPair(ev)) {
        const bool currentlyHostile =
            diplomacy_.areHostile(*ev.diplomacy.firstArmy, *ev.diplomacy.secondArmy);
        if (currentlyHostile != *ev.diplomacy.hostile)
            return false;
    }

    // Destroyed/changed terrain/object location condition (e.g. GreekScript1 EVENT_36,
    // MedievalScript7 EVENT_18, MedievalScript14 EVENT_119).
    if (ev.trap.change && *ev.trap.change && ev.trap.changedLocation) {
        bool changed = false;
        for (const auto& loc : world.changedLocations) {
            if (equalsIgnoreCase(loc, *ev.trap.changedLocation)) {
                changed = true;
                break;
            }
        }
        if (!changed)
            return false;
    }
    return true;
}

bool ScenarioRunner::evaluateInterfaceAndTutorialGates(const assets::ScenarioEvent& ev,
                                                       const ScenarioWorldView& world) const {
    const auto& c = ev.conditions;
    if (c.interfaceCommand) {
        const auto parsedCmd = simulation::pe32EvtParseInterfaceCommand(*c.interfaceCommand);
        if (parsedCmd != simulation::Pe32EvtInterfaceCommand::Null) {
            bool found = false;
            for (const auto& cmd : world.observedInterfaceCommands) {
                if (parsedCmd.has_value()) {
                    const auto observedCmd = simulation::pe32EvtParseInterfaceCommand(cmd);
                    if (observedCmd && *observedCmd == *parsedCmd) {
                        found = true;
                        break;
                    }
                }
                if (equalsIgnoreCase(cmd, *c.interfaceCommand)) {
                    found = true;
                    break;
                }
            }
            if (!found)
                return false;
            // Exact Chaos.exe 0x00566928 (jump table 0x00566d3c): per-command argument
            // gating — 1,2 gate on spell (-1 = any), 3,4,6,7 gate on CreatureSelected
            // (-1 = any), 5,8,9 ignore both filters.
            if (parsedCmd.has_value()) {
                const std::int32_t expectedSpell = c.tutorialSpell.value_or(-1);
                const std::int32_t expectedCreature = c.creatureSelected.value_or(-1);
                if (!simulation::pe32EvtInterfaceCommandArgMatches(
                        *parsedCmd,
                        expectedSpell,
                        expectedCreature,
                        world.selectedTutorialSpell.value_or(-1),
                        world.selectedCreatureType.value_or(-1))) {
                    return false;
                }
            }
        }
    } else if (c.creatureSelected && world.selectedCreatureType != c.creatureSelected) {
        return false;
    }

    // On DIALOGUE events (CelticScript1 EVENT_29..32), TutorialCommand/TutorialSpell/TutorialSelected
    // describe the prompt action shown to the player rather than a precondition preventing the prompt.
    if (ev.type != assets::ScenarioEventType::dialogue) {
        if (c.tutorialCommand) {
            bool found = false;
            for (const auto& cmd : world.observedTutorialCommands) {
                if (equalsIgnoreCase(cmd, *c.tutorialCommand)) {
                    found = true;
                    break;
                }
            }
            if (!found)
                return false;
        }
        if (c.tutorialSpell && world.selectedTutorialSpell != c.tutorialSpell)
            return false;
        if (c.tutorialSelected && world.selectedCreatureType != c.tutorialSelected)
            return false;
    }
    return true;
}

bool ScenarioRunner::evaluateSpeakerStatusGate(const assets::ScenarioEvent& ev,
                                               const ScenarioWorldView& world) const {
    // Speaker status gate on DIALOGUE events (exact Chaos.exe 0x00566b53..0x00566d05,
    // jump table 0x00566d58):
    //   - Speakers not in the 0x006f37f8 script roster pass unconditionally (0x00566bfc).
    //   - Literal "Hermes" bypass applies ONLY to case 1 (ALIVE_IN_BATTLE, 0x00566c37).
    //   - When SpeakerStatus is omitted, roster characters deployed by script default to
    //     ALIVE_IN_BATTLE (1).
    if (ev.type != assets::ScenarioEventType::dialogue || !ev.dialogue.speakingCharacter)
        return true;
    const std::string speakerTrimmed = trim(*ev.dialogue.speakingCharacter);
    const std::string speakerLow = asciiLower(speakerTrimmed);
    if (speakerLow.empty() || speakerLow == "null")
        return true;
    const bool inRoster =
        isScriptRosterCharacter(speakerTrimmed) || deployedRosterLower_.count(speakerLow) > 0u;
    if (ev.dialogue.speakerStatus) {
        const auto parsedSpkStatus =
            simulation::pe32EvtParseDependentCharStatus(*ev.dialogue.speakerStatus);
        if (!parsedSpkStatus)
            return false;
        const auto* speaker = world.findActor(speakerTrimmed);
        const auto actualStatus =
            speaker ? toPe32CharStatus(speaker->status)
                    : simulation::Pe32EvtDependentCharStatus::Null;
        return simulation::pe32EvtSpeakerStatusMatches(
            speakerTrimmed, inRoster, actualStatus, *parsedSpkStatus);
    }
    if (deployedRosterLower_.count(speakerLow) > 0u) {
        const auto* speaker = world.findActor(speakerTrimmed);
        const auto actualStatus =
            speaker ? toPe32CharStatus(speaker->status)
                    : simulation::Pe32EvtDependentCharStatus::Null;
        return simulation::pe32EvtSpeakerStatusMatches(
            speakerTrimmed, true, actualStatus,
            simulation::Pe32EvtDependentCharStatus::AliveInBattle);
    }
    return true;
}

bool ScenarioRunner::evaluateDependentCharacterGates(const assets::ScenarioEvent& ev,
                                                     const ScenarioWorldView& world,
                                                     const ScenarioActorState*& depActor) const {
    const auto& c = ev.conditions;
    depActor = nullptr;
    if (c.dependentCharacter) {
        depActor = world.findActor(*c.dependentCharacter);
        if (!depActor) {
            const auto parsedStatus =
                c.dependentCharacterStatus
                    ? simulation::pe32EvtParseDependentCharStatus(*c.dependentCharacterStatus)
                    : std::nullopt;
            const bool absentSatisfies =
                parsedStatus == simulation::Pe32EvtDependentCharStatus::NotAliveInBattle &&
                !c.dependentArmy && !c.isInArmy && !c.minimumHealth && !c.maximumHealth &&
                !c.minimumMana && !c.maximumMana && !c.dependentLocation &&
                !(ev.type != assets::ScenarioEventType::diplomacy && c.viewArmy && c.canView);
            if (!absentSatisfies)
                return false;
        } else {
            if (c.dependentCharacterStatus &&
                !matchesCharacterStatus(depActor->status, *c.dependentCharacterStatus)) {
                return false;
            }
            if (c.dependentArmy) {
                const bool wantInArmy =
                    c.isInArmy ? parseBoolToken(*c.isInArmy).value_or(true) : true;
                const bool isMember = equalsIgnoreCase(depActor->army, *c.dependentArmy);
                if (isMember != wantInArmy)
                    return false;
            } else if (c.isInArmy) {
                // Legacy fallback when caller passes an army name directly in IsInArmy.
                if (!parseBoolToken(*c.isInArmy).has_value() &&
                    !equalsIgnoreCase(depActor->army, *c.isInArmy)) {
                    return false;
                }
            }
            // Exact Chaos.exe EVT conditions: MinimumHealth/MaximumHealth/MinimumMana/MaximumMana
            // are percentages (0..100) of actor maxHealth/maxMana (e.g. MedievalScript8 EVENT_9
            // Lucan 311/890 = 34% <= MaximumHealth 95%).
            if (c.minimumHealth || c.maximumHealth) {
                const std::int64_t denom = std::max<std::int64_t>(1, depActor->maxHealth);
                const std::int64_t hpPct = (static_cast<std::int64_t>(depActor->health) * 100) / denom;
                if (c.minimumHealth && hpPct < *c.minimumHealth)
                    return false;
                if (c.maximumHealth && hpPct > *c.maximumHealth)
                    return false;
            }
            if (c.minimumMana || c.maximumMana) {
                const std::int64_t denom = std::max<std::int64_t>(1, depActor->maxMana);
                const std::int64_t manaPct =
                    depActor->maxMana > 0 ? (static_cast<std::int64_t>(depActor->mana) * 100) / denom : 0;
                if (c.minimumMana && manaPct < *c.minimumMana)
                    return false;
                if (c.maximumMana && manaPct > *c.maximumMana)
                    return false;
            }
            if (c.dependentLocation) {
                const bool inside =
                    areas_.contains(*c.dependentLocation, depActor->position, config_.strictAreaZ);
                const bool wantOutside = c.notAtLocation.value_or(false);
                if (inside == wantOutside)
                    return false;
            }
            // Only treat ViewArmy+CanView as a sight predicate on non-DIPLOMACY events; on DIPLOMACY
            // events (53/53 in shipped scripts) ViewArmy+CanView is a shared-vision action.
            if (ev.type != assets::ScenarioEventType::diplomacy && c.viewArmy && c.canView) {
                const std::string sightKey =
                    asciiLower(trim(*c.viewArmy)) + ":" + asciiLower(trim(depActor->name));
                const bool canSee =
                    world.visibleTargets.find(sightKey) != world.visibleTargets.end();
                if (canSee != *c.canView)
                    return false;
            }
        }
    }

    // CharacterDiscovered gate: boolean True/False on DependentCharacter (47/48 shipped events),
    // with graceful actor-name fallback for CelticScript6 EVENT_15 ("Twigkindle").
    if (c.characterDiscovered) {
        if (const auto wantDisc = parseBoolToken(*c.characterDiscovered)) {
            if (!depActor || depActor->discovered != *wantDisc)
                return false;
        } else {
            const auto* disc = world.findActor(*c.characterDiscovered);
            if (!disc)
                disc = depActor;
            if (!disc || !disc->discovered)
                return false;
        }
    }

    // Range predicate between DependentCharacter (or non-numeric RangeFromCharacter) and RangeCharacter
    if (c.range && c.rangeCharacter) {
        const ScenarioActorState* a = depActor;
        if (c.rangeFromCharacter && !parseSignedIntToken(*c.rangeFromCharacter).has_value())
            a = world.findActor(*c.rangeFromCharacter);
        const ScenarioActorState* b = world.findActor(*c.rangeCharacter);
        if (!a || !b)
            return false;
        if (a->status != ScenarioCharacterStatus::aliveInBattle ||
            b->status != ScenarioCharacterStatus::aliveInBattle) {
            return false;
        }
        const std::int32_t dist =
            pe32EvtDistanceTiles(a->position, b->position, areas_.mapWidth(), areas_.mapHeight());
        const bool outOfRange = c.outOfRange.value_or(false);
        if (outOfRange) {
            if (dist <= *c.range)
                return false;
        } else {
            if (dist > *c.range)
                return false;
        }
    }
    return true;
}

bool ScenarioRunner::evaluateArtefactGates(const assets::ScenarioEvent& ev,
                                           const ScenarioWorldView& world,
                                           const ScenarioActorState* depActor) const {
    const auto& c = ev.conditions;
    // Character artefact predicate (CharactersArtefact + DependentArtefactStatus, 34 SP events)
    if (ev.command.charactersArtefact) {
        const std::int32_t artId = *ev.command.charactersArtefact;
        const std::string status = asciiUpper(trim(
            c.dependentArtefactStatus
                ? *c.dependentArtefactStatus
                : (c.artefactStatus ? *c.artefactStatus : std::string("POSSESSED"))));
        bool possessed = false;
        if (depActor) {
            possessed = actorPossessesArtefact(*depActor, artId);
        } else {
            for (const auto& actor : world.actors) {
                if (c.possessingArmy && !equalsIgnoreCase(actor.army, *c.possessingArmy))
                    continue;
                if (actorPossessesArtefact(actor, artId)) {
                    possessed = true;
                    break;
                }
            }
        }
        if (status == "POSSESSED" && !possessed)
            return false;
        if (status == "NOT" && possessed)
            return false;
    }

    // World / army artefact predicate (DependentArtefact + ArtefactStatus + ArtefactLocation + ArtefactNumber)
    if (c.dependentArtefact) {
        const std::int32_t artId = *c.dependentArtefact;
        const std::string status = asciiUpper(trim(
            c.artefactStatus
                ? *c.artefactStatus
                : (c.dependentArtefactStatus ? *c.dependentArtefactStatus : std::string{})));
        const auto parsedArtStatus = simulation::pe32EvtParseDependentArtefactStatus(status);
        auto isPossessedByFilter = [&]() -> bool {
            if (c.possessingArmy) {
                // Exact Chaos.exe 0x005660a7 / 0x00566101 -> 0x0056bea0
                // (EventManager::ArmyHasSpellCount): scans all alive creatures of
                // PossessingArmy across up to 42 inventory/spellbook slots for
                // count > 0 && count >= ArtefactNumber (+0x140).
                std::vector<simulation::Pe32EvtArmyCreatureInventory> armyCreatures;
                armyCreatures.reserve(world.actors.size());
                for (const auto& actor : world.actors) {
                    if (!equalsIgnoreCase(actor.army, *c.possessingArmy))
                        continue;
                    simulation::Pe32EvtArmyCreatureInventory inv{};
                    inv.armyIndex = 0;
                    inv.active = (actor.status == ScenarioCharacterStatus::aliveInBattle);
                    inv.health = actor.health;
                    inv.slotCount = static_cast<std::int32_t>(actor.artefacts.size());
                    inv.slots.reserve(actor.artefacts.size());
                    for (std::int32_t heldId : actor.artefacts) {
                        inv.slots.push_back({heldId, 1});
                    }
                    armyCreatures.push_back(std::move(inv));
                }
                const std::int32_t minCount = ev.command.artefactNumber.value_or(1);
                return simulation::pe32EvtArmyHasSpellCount(armyCreatures, 0, artId, minCount);
            }
            for (const auto& actor : world.actors) {
                if (c.dependentCharacter && !equalsIgnoreCase(actor.name, *c.dependentCharacter))
                    continue;
                if (actorPossessesArtefact(actor, artId))
                    return true;
            }
            return false;
        };
        if (parsedArtStatus == simulation::Pe32EvtDependentArtefactStatus::Null) {
            // Unconstrained in Chaos.exe
        } else if (parsedArtStatus == simulation::Pe32EvtDependentArtefactStatus::Exists) {
            // Exact Chaos.exe 0x00565f56: scans world/ground objects (0x6b1248) and
            // requires count > 0 && count >= ArtefactNumber (+0x140).
            std::int32_t groundCount = 0;
            for (const auto& [id, pos] : world.groundArtefacts) {
                (void)pos;
                if (id == artId)
                    ++groundCount;
            }
            simulation::Pe32EvtArtefactEvalContext actx{};
            actx.requiredCount = std::max<std::int32_t>(1, ev.command.artefactNumber.value_or(1));
            actx.groundCount = groundCount;
            if (!simulation::pe32EvtEvaluateArtefactStatus(
                    simulation::Pe32EvtDependentArtefactStatus::Exists, actx)) {
                return false;
            }
        } else if (parsedArtStatus == simulation::Pe32EvtDependentArtefactStatus::Possessed ||
                   parsedArtStatus == simulation::Pe32EvtDependentArtefactStatus::Not) {
            const bool possessed = isPossessedByFilter();
            if (parsedArtStatus == simulation::Pe32EvtDependentArtefactStatus::Possessed && !possessed)
                return false;
            if (parsedArtStatus == simulation::Pe32EvtDependentArtefactStatus::Not && possessed)
                return false;
        } else if (parsedArtStatus == simulation::Pe32EvtDependentArtefactStatus::Used) {
            if (world.usedArtefacts.find(artId) == world.usedArtefacts.end())
                return false;
        } else if (parsedArtStatus == simulation::Pe32EvtDependentArtefactStatus::PickedUp) {
            const bool picked =
                world.pickedUpArtefacts.find(artId) != world.pickedUpArtefacts.end() ||
                isPossessedByFilter();
            if (!picked)
                return false;
        } else if (parsedArtStatus == simulation::Pe32EvtDependentArtefactStatus::AtLocation ||
                   status == "NOT_AT_LOCATION") {
            const std::optional<std::string>& locName =
                ev.command.artefactLocation ? ev.command.artefactLocation : c.dependentLocation;
            if (locName) {
                const std::int32_t requiredCount = std::max<std::int32_t>(1, ev.command.artefactNumber.value_or(1));
                std::int32_t foundCount = 0;
                for (const auto& [id, pos] : world.groundArtefacts) {
                    if (id == artId && areas_.contains(*locName, pos, config_.strictAreaZ))
                        ++foundCount;
                }
                if (parsedArtStatus == simulation::Pe32EvtDependentArtefactStatus::AtLocation &&
                    foundCount < requiredCount) {
                    return false;
                }
                if (status == "NOT_AT_LOCATION" && foundCount >= requiredCount)
                    return false;
            }
        }
    }
    return true;
}

bool ScenarioRunner::findSpatialTriggerActor(const assets::ScenarioEvent& ev,
                                             const ScenarioWorldView& world,
                                             const ScenarioActorState*& activeActor) const {
    const auto& c = ev.conditions;
    activeActor = nullptr;
    if (!c.triggerLocation)
        return true;
    const bool wantDead = c.deathActivate.value_or(false);
    const std::string targetKind =
        c.triggerTarget ? asciiUpper(trim(*c.triggerTarget)) : std::string{};
    for (const auto& actor : world.actors) {
        if (wantDead) {
            if (actor.status != ScenarioCharacterStatus::deadInBattle)
                continue;
        } else {
            if (actor.status != ScenarioCharacterStatus::aliveInBattle)
                continue;
        }
        // Exact Chaos.exe: Hermes (species 27) is a scripted messenger owl and must
        // not trip generic ARMY / ANY_CREATURE spatial triggers or traps unless
        // explicitly targeted by TriggerCharacter or TriggerCreatureType.
        if (actor.speciesId == simulation::kPe32EvtHermesSpeciesId &&
            !(c.triggerCharacter && equalsIgnoreCase(actor.name, *c.triggerCharacter)) &&
            !(c.triggerCreatureType &&
              *c.triggerCreatureType == simulation::kPe32EvtHermesSpeciesId)) {
            continue;
        }
        if (!areas_.contains(*c.triggerLocation, actor.position, config_.strictAreaZ))
            continue;
        if (c.triggerArmy && !equalsIgnoreCase(actor.army, *c.triggerArmy))
            continue;
        // Exact Chaos.exe TRAP SafeArmy exclusion (e.g. MedievalScript15 EVENT_26..33
        // SafeArmy = Wandering prevents fireball traps from triggering on wandering units).
        if (ev.deployment.safeArmy && !ev.deployment.safeArmy->empty() &&
            !equalsIgnoreCase(*ev.deployment.safeArmy, "NULL") &&
            equalsIgnoreCase(actor.army, *ev.deployment.safeArmy)) {
            continue;
        }
        if (c.triggerCharacter &&
            (targetKind.empty() || targetKind == "CHARACTER") &&
            !equalsIgnoreCase(actor.name, *c.triggerCharacter)) {
            continue;
        }
        // Exact Chaos.exe: EVT TriggerCreatureType=0 / ExcludeCreatureType=0 match ALL
        // wizard species {0, 24, 25, 26}, not only player species 0 (e.g. Medieval R4
        // EVENT_87 ExcludeCreatureType=0 TrapSpell=60 Unsummon must never unsummon Ariadne!).
        const auto matchesEvtSpecies = [&](std::int32_t expected) {
            if (actor.speciesId == expected)
                return true;
            if (expected == 0 && (actor.speciesId >= 24 && actor.speciesId <= 26))
                return true;
            return false;
        };
        if (c.triggerCreatureType && !matchesEvtSpecies(*c.triggerCreatureType))
            continue;
        if (c.excludeCreatureType && matchesEvtSpecies(*c.excludeCreatureType))
            continue;
        if (c.minWeight && actor.weight < *c.minWeight)
            continue;
        activeActor = &actor;
        return true;
    }
    return false;
}

ScenarioRunner::TriggerMatch ScenarioRunner::evaluateConditions(
    const assets::ScenarioEvent& ev,
    const ScenarioWorldView& world,
    bool bypassCommandCadence,
    std::optional<std::uint64_t> overrideTick) const {
    TriggerMatch fail{};
    if (!ev.valid)
        return fail;
    // Exact PE32 CheckEventConditions order (0x005654eb..0x00565687):
    // Exact Chaos.exe 0x005651fd..0x0056520d: COMMAND (EventType 1) events are only
    // polled every 20 simulation ticks (gameTick % 20 == 0) from EventManager::CheckEvents
    // (triggerClass = 1); Brain 0 TaskKind 5 (0x00440a50, triggerClass = 4) bypasses this gate.
    const std::uint64_t evalTick = overrideTick.value_or(elapsedTicks_);
    if (!bypassCommandCadence && ev.type == assets::ScenarioEventType::command &&
        (evalTick % 20u) != 0u) {
        return fail;
    }
    if (!evaluateBasicEventGates(ev, world, evalTick))
        return fail;
    if (!evaluateInterfaceAndTutorialGates(ev, world))
        return fail;
    if (!evaluateSpeakerStatusGate(ev, world))
        return fail;
    // Exact Chaos.exe 0x00566af0..0x00566b50 (EventManager::CheckEventConditions):
    // A DEPLOYMENT event with a named DeployedCharacter (+0x2d0) cannot fire when
    // that roster character is DEAD_IN_BATTLE (2), EXITED_FROM_BATTLE (4), or
    // DEAD_IN_CAMPAIGN (5), unless DependentCharacter == DeployedCharacter and
    // DependentCharacterStatus explicitly targets that dead status.
    if (ev.type == assets::ScenarioEventType::deployment && ev.deployment.deployedCharacter) {
        const std::string depName = trim(*ev.deployment.deployedCharacter);
        if (!depName.empty() && !equalsIgnoreCase(depName, "NULL")) {
            if (const auto* existing = world.findActor(depName)) {
                const auto depStatus =
                    ev.conditions.dependentCharacterStatus
                        ? simulation::pe32EvtParseDependentCharStatus(
                              *ev.conditions.dependentCharacterStatus)
                        : std::nullopt;
                if (existing->status == ScenarioCharacterStatus::aliveInBattle &&
                    ev.numberOfActions.value_or(1) < 0) {
                    const bool explicitAliveRedeploy =
                        ev.conditions.dependentCharacter &&
                        equalsIgnoreCase(*ev.conditions.dependentCharacter, depName) &&
                        depStatus == simulation::Pe32EvtDependentCharStatus::AliveInBattle;
                    // Exact Chaos.exe 0x00566af0..0x00566afb & 0x005688e4 -> 0x00568be0:
                    // repeating in-place re-deployments (e.g. Medieval_R14 EVENT_2..5
                    // poisoning Ariadne, Medieval_R9 EVENT_2) target the living character
                    // directly via DeploymentType=CHARACTER or apply status/stat directives
                    // without requiring DependentCharacterStatus=ALIVE_IN_BATTLE.
                    const bool hasInPlaceDirective =
                        (ev.deployment.deploymentType &&
                         equalsIgnoreCase(*ev.deployment.deploymentType, "CHARACTER")) ||
                        ev.deployment.initialPoison.has_value() ||
                        ev.deployment.initialHealth.has_value() ||
                        ev.deployment.initialMana.has_value() ||
                        ev.deployment.invisibility.has_value() ||
                        ev.deployment.ironSkin.has_value() ||
                        ev.deployment.haste.has_value() ||
                        ev.deployment.bloodlust.has_value() ||
                        ev.deployment.levitation.has_value() ||
                        ev.deployment.gorgonStare.has_value() ||
                        ev.deployment.earthBind.has_value() ||
                        ev.deployment.manaBoost.value_or(false) ||
                        ev.deployment.unsummonDuration.has_value() ||
                        ev.deployment.promotion.has_value() ||
                        !ev.deployment.artefacts.empty();
                    if (!explicitAliveRedeploy && !hasInPlaceDirective)
                        return fail;
                }
                if (existing->status == ScenarioCharacterStatus::deadInBattle ||
                    existing->status == ScenarioCharacterStatus::exitedFromBattle ||
                    existing->status == ScenarioCharacterStatus::deadInCampaign) {
                    const bool explicitDeadRedeploy =
                        ev.conditions.dependentCharacter &&
                        equalsIgnoreCase(*ev.conditions.dependentCharacter, depName) &&
                        ((existing->status == ScenarioCharacterStatus::deadInBattle &&
                          depStatus == simulation::Pe32EvtDependentCharStatus::DeadInBattle) ||
                         (existing->status == ScenarioCharacterStatus::deadInCampaign &&
                          depStatus == simulation::Pe32EvtDependentCharStatus::DeadInCampaign));
                    if (!explicitDeadRedeploy)
                        return fail;
                }
            }
        }
    }
    if (ev.type == assets::ScenarioEventType::command && ev.command.commandCharacter) {
        const std::string cmdName = trim(*ev.command.commandCharacter);
        if (!cmdName.empty() && !equalsIgnoreCase(cmdName, "NULL")) {
            if (const auto* cmdActor = world.findActor(cmdName)) {
                if (cmdActor->status == ScenarioCharacterStatus::deadInBattle ||
                    cmdActor->status == ScenarioCharacterStatus::exitedFromBattle ||
                    cmdActor->status == ScenarioCharacterStatus::deadInCampaign) {
                    return fail;
                }
            }
        }
    }
    const ScenarioActorState* depActor = nullptr;
    if (!evaluateDependentCharacterGates(ev, world, depActor))
        return fail;
    if (!evaluateArtefactGates(ev, world, depActor))
        return fail;
    const ScenarioActorState* activeActor = nullptr;
    if (!findSpatialTriggerActor(ev, world, activeActor))
        return fail;
    return TriggerMatch{true, activeActor};
}


} // namespace mnm::game
