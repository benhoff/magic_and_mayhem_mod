#include "scenario_runner.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace mnm::game {
namespace {

std::string trim(std::string_view sv) {
    std::size_t a = 0;
    while (a < sv.size() && (sv[a] == ' ' || sv[a] == '\t' || sv[a] == '\r' || sv[a] == '\n'))
        ++a;
    std::size_t b = sv.size();
    while (b > a && (sv[b - 1] == ' ' || sv[b - 1] == '\t' || sv[b - 1] == '\r' || sv[b - 1] == '\n'))
        --b;
    return std::string(sv.substr(a, b - a));
}

std::string asciiLower(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z')
            c = char(c - 'A' + 'a');
    }
    return out;
}

std::string asciiUpper(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) {
        if (c >= 'a' && c <= 'z')
            c = char(c - 'a' + 'A');
    }
    return out;
}

bool equalsIgnoreCase(std::string_view a, std::string_view b) {
    return asciiLower(trim(a)) == asciiLower(trim(b));
}

std::string extractEvtName(const assets::EvtArea& area) {
    std::string out;
    for (std::uint8_t byte : area.nameBytes) {
        if (byte == 0)
            break;
        out.push_back(static_cast<char>(byte));
    }
    return out;
}

Point transformSectionPoint(const std::array<std::int32_t, 3>& local,
                            const Point& sectionOrigin,
                            int rotation,
                            int sectionWidth,
                            int sectionHeight) {
    const int rot = ((rotation % 4) + 4) % 4;
    std::int32_t rx = local[0];
    std::int32_t ry = local[1];
    switch (rot) {
    case 1:
        rx = (sectionHeight - 1) - local[1];
        ry = local[0];
        break;
    case 2:
        rx = (sectionWidth - 1) - local[0];
        ry = (sectionHeight - 1) - local[1];
        break;
    case 3:
        rx = local[1];
        ry = (sectionWidth - 1) - local[0];
        break;
    case 0:
    default:
        break;
    }
    return Point{sectionOrigin.x + rx, sectionOrigin.y + ry, sectionOrigin.z + local[2]};
}

bool matchesCharacterStatus(ScenarioCharacterStatus actual, std::string_view expectedRaw) {
    const std::string expected = asciiUpper(trim(expectedRaw));
    if (expected == "ALIVE_IN_BATTLE")
        return actual == ScenarioCharacterStatus::aliveInBattle;
    if (expected == "DEAD_IN_BATTLE")
        return actual == ScenarioCharacterStatus::deadInBattle;
    if (expected == "EXITED_FROM_BATTLE")
        return actual == ScenarioCharacterStatus::exitedFromBattle;
    if (expected == "ALIVE_IN_CAMPAIGN")
        return actual == ScenarioCharacterStatus::aliveInCampaign ||
               actual == ScenarioCharacterStatus::aliveInBattle;
    if (expected == "DEAD_IN_CAMPAIGN")
        return actual == ScenarioCharacterStatus::deadInCampaign ||
               actual == ScenarioCharacterStatus::deadInBattle;
    return false;
}

std::int32_t chebyshevDistance2D(const Point& a, const Point& b) {
    const std::int32_t dx = a.x >= b.x ? (a.x - b.x) : (b.x - a.x);
    const std::int32_t dy = a.y >= b.y ? (a.y - b.y) : (b.y - a.y);
    return std::max(dx, dy);
}

bool actorPossessesArtefact(const ScenarioActorState& actor, std::int32_t artefactId) {
    return std::find(actor.artefacts.begin(), actor.artefacts.end(), artefactId) !=
           actor.artefacts.end();
}

} // namespace

bool ScenarioAreaBox::contains(const Point& p, bool strictZ) const {
    if (p.x < minPoint.x || p.x > maxPoint.x)
        return false;
    if (p.y < minPoint.y || p.y > maxPoint.y)
        return false;
    if (strictZ && (p.z < minPoint.z || p.z > maxPoint.z))
        return false;
    return true;
}

Point ScenarioAreaBox::center() const {
    return Point{
        minPoint.x + (maxPoint.x - minPoint.x) / 2,
        minPoint.y + (maxPoint.y - minPoint.y) / 2,
        minPoint.z + (maxPoint.z - minPoint.z) / 2,
    };
}

void ScenarioAreaIndex::addArea(std::string name, Point first, Point second) {
    const std::string trimmed = trim(name);
    if (trimmed.empty())
        return;
    ScenarioAreaBox box;
    box.name = trimmed;
    box.minPoint = Point{
        std::min(first.x, second.x),
        std::min(first.y, second.y),
        std::min(first.z, second.z),
    };
    box.maxPoint = Point{
        std::max(first.x, second.x),
        std::max(first.y, second.y),
        std::max(first.z, second.z),
    };
    const std::size_t idx = areas_.size();
    areas_.push_back(std::move(box));
    byLowerName_[asciiLower(trimmed)].push_back(idx);
}

void ScenarioAreaIndex::addEvtAsset(const assets::EvtAsset& evt,
                                    Point sectionOrigin,
                                    int rotation,
                                    int sectionWidth,
                                    int sectionHeight) {
    for (const auto& area : evt.areas) {
        const std::string name = extractEvtName(area);
        if (name.empty())
            continue;
        const Point p1 =
            transformSectionPoint(area.first, sectionOrigin, rotation, sectionWidth, sectionHeight);
        const Point p2 =
            transformSectionPoint(area.second, sectionOrigin, rotation, sectionWidth, sectionHeight);
        addArea(name, p1, p2);
    }
}

bool ScenarioAreaIndex::hasArea(std::string_view name) const {
    return byLowerName_.find(asciiLower(trim(name))) != byLowerName_.end();
}

bool ScenarioAreaIndex::contains(std::string_view name, const Point& p, bool strictZ) const {
    const auto it = byLowerName_.find(asciiLower(trim(name)));
    if (it == byLowerName_.end())
        return false;
    for (std::size_t idx : it->second) {
        if (areas_[idx].contains(p, strictZ))
            return true;
    }
    return false;
}

std::optional<Point> ScenarioAreaIndex::centerOf(std::string_view name) const {
    const auto it = byLowerName_.find(asciiLower(trim(name)));
    if (it == byLowerName_.end() || it->second.empty())
        return std::nullopt;
    return areas_[it->second.front()].center();
}

std::vector<ScenarioAreaBox> ScenarioAreaIndex::findAreas(std::string_view name) const {
    std::vector<ScenarioAreaBox> result;
    const auto it = byLowerName_.find(asciiLower(trim(name)));
    if (it == byLowerName_.end())
        return result;
    result.reserve(it->second.size());
    for (std::size_t idx : it->second)
        result.push_back(areas_[idx]);
    return result;
}

const ScenarioActorState* ScenarioWorldView::findActor(std::string_view name) const {
    for (const auto& actor : actors) {
        if (equalsIgnoreCase(actor.name, name))
            return &actor;
    }
    return nullptr;
}

ScenarioDiplomacyState ScenarioDiplomacyState::fromRegion(const assets::RealmScenarioRegion& region) {
    ScenarioDiplomacyState state;
    for (const auto& army : region.armies)
        state.addArmy(army.name, army.controlCode);
    for (std::size_t i = 0; i < region.armies.size(); ++i) {
        const auto& rels = region.armies[i].relations;
        for (std::size_t j = 0; j < rels.size() && j < state.matrix_[i].size(); ++j)
            state.matrix_[i][j] = rels[j];
        state.matrix_[i][i] = assets::ArmyRelation::self;
    }
    return state;
}

void ScenarioDiplomacyState::addArmy(std::string name, std::int32_t controlCode) {
    const std::string key = asciiLower(trim(name));
    if (byLowerName_.find(key) != byLowerName_.end())
        return;
    const std::size_t n = armyNames_.size();
    byLowerName_[key] = n;
    armyNames_.push_back(trim(name));
    controlCodes_.push_back(controlCode);
    for (auto& row : matrix_)
        row.push_back(assets::ArmyRelation::friendly);
    std::vector<assets::ArmyRelation> newRow(n + 1, assets::ArmyRelation::friendly);
    newRow[n] = assets::ArmyRelation::self;
    matrix_.push_back(std::move(newRow));
}

std::optional<std::size_t> ScenarioDiplomacyState::indexOf(std::string_view name) const {
    const auto it = byLowerName_.find(asciiLower(trim(name)));
    if (it == byLowerName_.end())
        return std::nullopt;
    return it->second;
}

void ScenarioDiplomacyState::setRelation(std::string_view armyA,
                                         std::string_view armyB,
                                         assets::ArmyRelation rel,
                                         bool symmetric) {
    const auto ia = indexOf(armyA);
    const auto ib = indexOf(armyB);
    if (!ia || !ib || *ia == *ib)
        return;
    matrix_[*ia][*ib] = rel;
    if (symmetric)
        matrix_[*ib][*ia] = rel;
}

assets::ArmyRelation ScenarioDiplomacyState::relation(std::string_view armyA,
                                                      std::string_view armyB) const {
    const auto ia = indexOf(armyA);
    const auto ib = indexOf(armyB);
    if (!ia || !ib)
        return assets::ArmyRelation::unknown;
    if (*ia == *ib)
        return assets::ArmyRelation::self;
    return matrix_[*ia][*ib];
}

bool ScenarioDiplomacyState::areHostile(std::string_view armyA, std::string_view armyB) const {
    return relation(armyA, armyB) == assets::ArmyRelation::enemy;
}

bool ScenarioDiplomacyState::areFriendly(std::string_view armyA, std::string_view armyB) const {
    const auto r = relation(armyA, armyB);
    return r == assets::ArmyRelation::friendly || r == assets::ArmyRelation::self;
}

ScenarioRunner::ScenarioRunner(assets::ScenarioScript script,
                               ScenarioAreaIndex areas,
                               ScenarioDiplomacyState diplomacy,
                               ScenarioRunnerConfig config)
    : script_(std::move(script)),
      areas_(std::move(areas)),
      diplomacy_(std::move(diplomacy)),
      config_(config),
      slots_(script_.events.size()) {}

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
    if (value)
        activeFlags_.insert(flagId);
    else
        activeFlags_.erase(flagId);
}

bool ScenarioRunner::hasFlag(std::int32_t flagId) const {
    return activeFlags_.find(flagId) != activeFlags_.end();
}

bool ScenarioRunner::acknowledgeDialogue(std::uint32_t eventId) {
    if (!pendingDialogueEventId_ || *pendingDialogueEventId_ != eventId || !pendingDialogueSlot_)
        return false;
    const std::size_t slotIdx = *pendingDialogueSlot_;
    const auto& ev = script_.events[slotIdx];
    auto& slot = slots_[slotIdx];
    const std::int32_t limit = ev.numberOfActions.value_or(1);
    if (limit >= 0 && std::int32_t(slot.actionsExecuted) >= limit)
        slot.completed = true;
    else if (ev.postPause && *ev.postPause > 0)
        slot.postPauseRemaining = *ev.postPause;
    pendingDialogueEventId_.reset();
    pendingDialogueSlot_.reset();
    return true;
}

bool ScenarioRunner::dependenciesSatisfied(const assets::ScenarioEvent& ev) const {
    if (!ev.completeIds.empty()) {
        const bool requireAll = ev.allComplete.value_or(true);
        if (requireAll) {
            for (std::uint32_t dep : ev.completeIds) {
                if (!isCompleted(dep))
                    return false;
            }
        } else {
            bool anyDone = false;
            for (std::uint32_t dep : ev.completeIds) {
                if (isCompleted(dep)) {
                    anyDone = true;
                    break;
                }
            }
            if (!anyDone)
                return false;
        }
    }
    if (!ev.incompleteIds.empty()) {
        const bool requireAll = ev.allIncomplete.value_or(true);
        if (requireAll) {
            for (std::uint32_t dep : ev.incompleteIds) {
                if (isCompleted(dep))
                    return false;
            }
        } else {
            bool anyOpen = false;
            for (std::uint32_t dep : ev.incompleteIds) {
                if (!isCompleted(dep)) {
                    anyOpen = true;
                    break;
                }
            }
            if (!anyOpen)
                return false;
        }
    }
    return true;
}

bool ScenarioRunner::conditionsSatisfied(const assets::ScenarioEvent& ev,
                                         const ScenarioWorldView& world) const {
    if (!ev.valid)
        return false;
    if (ev.minimumDifficulty && config_.difficulty < *ev.minimumDifficulty)
        return false;
    if (ev.maximumDifficulty && config_.difficulty > *ev.maximumDifficulty)
        return false;
    if (ev.timeElapsed && std::int64_t(elapsedTicks_) < std::int64_t(*ev.timeElapsed))
        return false;
    if (!dependenciesSatisfied(ev))
        return false;

    const auto& c = ev.conditions;

    if (c.flagSet && !hasFlag(*c.flagSet))
        return false;
    if (c.regionComplete && world.completedRegions.find(*c.regionComplete) == world.completedRegions.end())
        return false;
    if (c.regionIncomplete && world.completedRegions.find(*c.regionIncomplete) != world.completedRegions.end())
        return false;

    if (c.isAligned && !equalsIgnoreCase(world.playerAlignment, *c.isAligned))
        return false;
    if (c.notAligned && equalsIgnoreCase(world.playerAlignment, *c.notAligned))
        return false;

    if (c.itemGained && world.gainedItems.find(*c.itemGained) == world.gainedItems.end())
        return false;

    if (c.interfaceCommand) {
        bool found = false;
        for (const auto& cmd : world.observedInterfaceCommands) {
            if (equalsIgnoreCase(cmd, *c.interfaceCommand)) {
                found = true;
                break;
            }
        }
        if (!found)
            return false;
    }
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
    if (c.creatureSelected && world.selectedCreatureType != c.creatureSelected)
        return false;

    // Speaker status gate on DIALOGUE events (e.g. SpeakerStatus = ALIVE_IN_BATTLE / EXITED_FROM_BATTLE)
    if (ev.type == assets::ScenarioEventType::dialogue && ev.dialogue.speakerStatus &&
        ev.dialogue.speakingCharacter) {
        const auto* speaker = world.findActor(*ev.dialogue.speakingCharacter);
        if (!speaker || !matchesCharacterStatus(speaker->status, *ev.dialogue.speakerStatus))
            return false;
    }

    // CharacterDiscovered gate
    if (c.characterDiscovered) {
        const auto* disc = world.findActor(*c.characterDiscovered);
        if (!disc || !disc->discovered)
            return false;
    }

    // DependentCharacter predicates
    const ScenarioActorState* depActor = nullptr;
    if (c.dependentCharacter) {
        depActor = world.findActor(*c.dependentCharacter);
        if (!depActor)
            return false;
        if (c.dependentCharacterStatus &&
            !matchesCharacterStatus(depActor->status, *c.dependentCharacterStatus)) {
            return false;
        }
        if (c.isInArmy && !equalsIgnoreCase(depActor->army, *c.isInArmy))
            return false;
        if (c.minimumHealth && depActor->health < *c.minimumHealth)
            return false;
        if (c.maximumHealth && depActor->health > *c.maximumHealth)
            return false;
        if (c.minimumMana && depActor->mana < *c.minimumMana)
            return false;
        if (c.maximumMana && depActor->mana > *c.maximumMana)
            return false;
        if (c.dependentLocation) {
            const bool inside =
                areas_.contains(*c.dependentLocation, depActor->position, config_.strictAreaZ);
            const bool wantOutside = c.notAtLocation.value_or(false);
            if (inside == wantOutside)
                return false;
        }
        if (c.viewArmy && c.canView) {
            const std::string sightKey =
                asciiLower(trim(*c.viewArmy)) + ":" + asciiLower(trim(depActor->name));
            const bool canSee = world.visibleTargets.find(sightKey) != world.visibleTargets.end();
            if (canSee != *c.canView)
                return false;
        }
    }

    // Range predicate between DependentCharacter (or RangeFromCharacter) and RangeCharacter
    if (c.range && c.rangeCharacter) {
        const ScenarioActorState* a =
            c.rangeFromCharacter ? world.findActor(*c.rangeFromCharacter) : depActor;
        const ScenarioActorState* b = world.findActor(*c.rangeCharacter);
        if (!a || !b)
            return false;
        if (a->status != ScenarioCharacterStatus::aliveInBattle ||
            b->status != ScenarioCharacterStatus::aliveInBattle) {
            return false;
        }
        const std::int32_t dist = chebyshevDistance2D(a->position, b->position);
        const bool outOfRange = c.outOfRange.value_or(false);
        if (outOfRange) {
            if (dist <= *c.range)
                return false;
        } else {
            if (dist > *c.range)
                return false;
        }
    }

    // Artefact possession / location predicates
    if (c.dependentArtefact) {
        const std::int32_t artId = *c.dependentArtefact;
        const std::string status = asciiUpper(
            trim(c.dependentArtefactStatus ? *c.dependentArtefactStatus
                                           : (c.artefactStatus ? *c.artefactStatus : std::string{})));
        if (status == "POSSESSED" || status == "NOT") {
            bool possessed = false;
            for (const auto& actor : world.actors) {
                if (c.possessingArmy) {
                    if (!equalsIgnoreCase(actor.army, *c.possessingArmy))
                        continue;
                } else if (c.dependentCharacter && !equalsIgnoreCase(actor.name, *c.dependentCharacter)) {
                    continue;
                }
                if (actorPossessesArtefact(actor, artId)) {
                    possessed = true;
                    break;
                }
            }
            if (status == "POSSESSED" && !possessed)
                return false;
            if (status == "NOT" && possessed)
                return false;
        } else if ((status == "AT_LOCATION" || status == "NOT_AT_LOCATION") &&
                   c.dependentLocation) {
            bool atLoc = false;
            for (const auto& [id, pos] : world.groundArtefacts) {
                if (id == artId && areas_.contains(*c.dependentLocation, pos, config_.strictAreaZ)) {
                    atLoc = true;
                    break;
                }
            }
            if (status == "AT_LOCATION" && !atLoc)
                return false;
            if (status == "NOT_AT_LOCATION" && atLoc)
                return false;
        }
    }

    // Spatial area trigger predicate (TriggerLocation + TriggerTarget/Army/Character/CreatureType)
    if (c.triggerLocation) {
        bool matched = false;
        const std::string targetKind =
            c.triggerTarget ? asciiUpper(trim(*c.triggerTarget)) : std::string{};
        for (const auto& actor : world.actors) {
            if (actor.status != ScenarioCharacterStatus::aliveInBattle)
                continue;
            if (!areas_.contains(*c.triggerLocation, actor.position, config_.strictAreaZ))
                continue;
            if (c.triggerArmy && !equalsIgnoreCase(actor.army, *c.triggerArmy))
                continue;
            if (targetKind == "CHARACTER" && c.triggerCharacter &&
                !equalsIgnoreCase(actor.name, *c.triggerCharacter)) {
                continue;
            }
            if (c.triggerCreatureType && actor.speciesId != *c.triggerCreatureType)
                continue;
            if (c.excludeCreatureType && actor.speciesId == *c.excludeCreatureType)
                continue;
            matched = true;
            break;
        }
        if (!matched)
            return false;
    }

    return true;
}

std::optional<Point> ScenarioRunner::resolveLocationOrActor(
    const std::optional<std::string>& locationName,
    const std::optional<std::string>& actorName,
    const ScenarioWorldView& world) const {
    if (locationName) {
        if (const auto pt = areas_.centerOf(*locationName))
            return pt;
    }
    if (actorName) {
        if (const auto* actor = world.findActor(*actorName))
            return actor->position;
    }
    return std::nullopt;
}

ScenarioAction ScenarioRunner::fireEvent(std::size_t slotIndex,
                                         const assets::ScenarioEvent& ev,
                                         const ScenarioWorldView& world) {
    auto& slot = slots_[slotIndex];
    ++slot.actionsExecuted;

    ScenarioAction action;
    action.eventId = ev.id;
    action.tick = elapsedTicks_;
    action.type = ev.type;

    switch (ev.type) {
    case assets::ScenarioEventType::dialogue: {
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
        action.payload = std::move(p);
        break;
    }
    case assets::ScenarioEventType::deployment: {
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
        p.gorgonStareTicks = ev.deployment.gorgonStare;
        p.maxSpeed = ev.deployment.maxSpeed;
        p.manaBoost = ev.deployment.manaBoost.value_or(false);
        p.unsummonDuration = ev.deployment.unsummonDuration;
        p.promotion = ev.deployment.promotion.value_or(std::string{});
        action.payload = std::move(p);
        break;
    }
    case assets::ScenarioEventType::trap: {
        ScenarioTrapAction p;
        p.trapTarget = ev.trap.trapTarget.value_or(std::string{});
        p.trapTargetCharacter = ev.trap.trapTargetCharacter.value_or(std::string{});
        p.trapTargetLocation = ev.trap.trapTargetLocation.value_or(std::string{});
        p.resolvedTargetLocation =
            resolveLocationOrActor(ev.trap.trapTargetLocation, ev.trap.trapTargetCharacter, world);
        p.sourceLocation = ev.trap.sourceLocation.value_or(std::string{});
        p.resolvedSourceLocation = resolveLocationOrActor(ev.trap.sourceLocation, std::nullopt, world);
        p.trapSpell = ev.trap.trapSpell;
        p.terrainEvent = ev.trap.terrainEvent.value_or(std::string{});
        p.createdTerrain = ev.trap.createdTerrain;
        p.sound = ev.trap.sound.value_or(std::string{});
        p.centre = ev.trap.centre.value_or(false);
        action.payload = std::move(p);
        break;
    }
    case assets::ScenarioEventType::command: {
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
        p.dropArtefact = ev.command.dropArtefact.value_or(false);
        p.giveArtefact = ev.command.giveArtefact.value_or(false);
        p.rating = ev.command.rating;
        action.payload = std::move(p);
        break;
    }
    case assets::ScenarioEventType::diplomacy: {
        ScenarioDiplomacyAction p;
        p.diplomacyArmy = ev.diplomacy.diplomacyArmy.value_or(std::string{});
        p.diplomacyCharacter = ev.diplomacy.diplomacyCharacter.value_or(std::string{});
        p.newArmy = ev.diplomacy.newArmy.value_or(std::string{});
        p.firstArmy = ev.diplomacy.firstArmy.value_or(std::string{});
        p.secondArmy = ev.diplomacy.secondArmy.value_or(std::string{});
        p.friendlyArmy = ev.diplomacy.friendlyArmy.value_or(std::string{});
        p.hostileArmy = ev.diplomacy.hostileArmy.value_or(std::string{});
        p.hostile = ev.diplomacy.hostile;

        // Apply army-to-army alliance mutations directly to runner's diplomacy state.
        if (!p.firstArmy.empty() && !p.secondArmy.empty() && p.hostile) {
            diplomacy_.setRelation(p.firstArmy, p.secondArmy,
                                   *p.hostile ? assets::ArmyRelation::enemy
                                              : assets::ArmyRelation::friendly);
        }
        if (!p.diplomacyArmy.empty() && !p.friendlyArmy.empty())
            diplomacy_.setRelation(p.diplomacyArmy, p.friendlyArmy, assets::ArmyRelation::friendly);
        if (!p.diplomacyArmy.empty() && !p.hostileArmy.empty())
            diplomacy_.setRelation(p.diplomacyArmy, p.hostileArmy, assets::ArmyRelation::enemy);
        action.payload = std::move(p);
        break;
    }
    case assets::ScenarioEventType::experience: {
        ScenarioExperienceAction p;
        p.character = ev.experience.experienceCharacter.value_or(std::string{});
        p.points = ev.experience.experiencePoints.value_or(0);
        p.text = ev.experience.experienceText.value_or(std::string{});
        p.experienceType = ev.experience.experienceType.value_or(std::string{});
        awardedExperience_.push_back(p);
        totalExperiencePoints_ += p.points;
        action.payload = std::move(p);
        break;
    }
    case assets::ScenarioEventType::portal: {
        ScenarioPortalAction p;
        p.portalPosition = ev.portal.portalPosition.value_or(std::string{});
        p.portalLocation = ev.portal.portalLocation.value_or(std::string{});
        p.portalCharacter = ev.portal.portalCharacter.value_or(std::string{});
        p.resolvedLocation =
            resolveLocationOrActor(ev.portal.portalLocation, ev.portal.portalCharacter, world);
        p.countdown = ev.portal.portalCountdown;
        openedPortals_.push_back(p);
        action.payload = std::move(p);
        break;
    }
    case assets::ScenarioEventType::flag: {
        ScenarioFlagAction p;
        if (ev.flag.setFlag) {
            p.flagId = *ev.flag.setFlag;
            p.value = true;
            setFlag(p.flagId, true);
        } else if (ev.flag.clearFlag) {
            p.flagId = *ev.flag.clearFlag;
            p.value = false;
            setFlag(p.flagId, false);
        }
        action.payload = std::move(p);
        break;
    }
    case assets::ScenarioEventType::none:
    case assets::ScenarioEventType::unknown:
    default:
        action.payload = ScenarioGateAction{};
        break;
    }

    const std::int32_t limit = ev.numberOfActions.value_or(1);
    if (ev.type == assets::ScenarioEventType::dialogue && !config_.autoCompleteDialogue) {
        pendingDialogueEventId_ = ev.id;
        pendingDialogueSlot_ = slotIndex;
    } else if (limit >= 0 && std::int32_t(slot.actionsExecuted) >= limit) {
        slot.completed = true;
    } else if (ev.postPause && *ev.postPause > 0) {
        slot.postPauseRemaining = *ev.postPause;
    }
    return action;
}

std::vector<ScenarioAction> ScenarioRunner::step(const ScenarioWorldView& world) {
    ++elapsedTicks_;
    std::vector<ScenarioAction> emitted;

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
            continue;
        }

        if (slot.prePauseRemaining >= 0) {
            if (slot.prePauseRemaining > 0) {
                --slot.prePauseRemaining;
                continue;
            }
            slot.prePauseRemaining = -1;
            emitted.push_back(fireEvent(i, ev, world));
            continue;
        }

        if (!conditionsSatisfied(ev, world))
            continue;

        if (ev.prePause && *ev.prePause > 0) {
            slot.prePauseRemaining = *ev.prePause - 1;
            continue;
        }

        emitted.push_back(fireEvent(i, ev, world));
    }

    return emitted;
}

} // namespace mnm::game
