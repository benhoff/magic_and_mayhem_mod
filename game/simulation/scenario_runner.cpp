#include "scenario_runner.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <stdexcept>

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

std::optional<bool> parseBoolToken(std::string_view raw) {
    const std::string low = asciiLower(trim(raw));
    if (low == "true" || low == "1" || low == "yes")
        return true;
    if (low == "false" || low == "0" || low == "no")
        return false;
    return std::nullopt;
}

std::optional<std::int32_t> parseSignedIntToken(std::string_view raw) {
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

bool isStandaloneLegacyDiplomacyPair(const assets::ScenarioEvent& ev) {
    return ev.type == assets::ScenarioEventType::diplomacy &&
           !ev.diplomacy.diplomacyArmy.has_value() &&
           !ev.diplomacy.friendlyArmy.has_value() &&
           !ev.diplomacy.hostileArmy.has_value() &&
           !ev.conditions.viewArmy.has_value();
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
    for (auto& vrow : visionMatrix_)
        vrow.push_back(0u);
    std::vector<std::uint8_t> newVision(n + 1, 0u);
    newVision[n] = 1u;
    visionMatrix_.push_back(std::move(newVision));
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

void ScenarioDiplomacyState::setCanView(std::string_view viewerArmy,
                                        std::string_view viewedArmy,
                                        bool canViewFlag) {
    const auto iv = indexOf(viewerArmy);
    const auto it = indexOf(viewedArmy);
    if (!iv || !it)
        return;
    if (*iv == *it) {
        visionMatrix_[*iv][*it] = 1u;
        return;
    }
    visionMatrix_[*iv][*it] = canViewFlag ? 1u : 0u;
}

bool ScenarioDiplomacyState::canView(std::string_view viewerArmy,
                                     std::string_view viewedArmy) const {
    const auto iv = indexOf(viewerArmy);
    const auto it = indexOf(viewedArmy);
    if (!iv || !it)
        return false;
    if (*iv == *it)
        return true;
    return visionMatrix_[*iv][*it] != 0u;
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

ScenarioRunner::TriggerMatch ScenarioRunner::evaluateConditions(
    const assets::ScenarioEvent& ev,
    const ScenarioWorldView& world) const {
    TriggerMatch fail{};
    if (!ev.valid)
        return fail;
    if (ev.minimumDifficulty && config_.difficulty < *ev.minimumDifficulty)
        return fail;
    if (ev.maximumDifficulty && config_.difficulty > *ev.maximumDifficulty)
        return fail;
    if (ev.timeElapsed && std::int64_t(elapsedTicks_) < std::int64_t(*ev.timeElapsed))
        return fail;
    if (!dependenciesSatisfied(ev))
        return fail;

    const auto& c = ev.conditions;

    if (c.flagSet && !hasFlag(*c.flagSet))
        return fail;
    if (c.regionComplete && world.completedRegions.find(*c.regionComplete) == world.completedRegions.end())
        return fail;
    if (c.regionIncomplete && world.completedRegions.find(*c.regionIncomplete) != world.completedRegions.end())
        return fail;

    if (c.isAligned && !equalsIgnoreCase(world.playerAlignment, *c.isAligned))
        return fail;
    if (c.notAligned && equalsIgnoreCase(world.playerAlignment, *c.notAligned))
        return fail;

    // On EXPERIENCE events, ItemGained is an action reward (e.g. CelticScript2 EVENT_40 Tincal,
    // CelticScript4 EVENT_43 Clover). On other event types, treat it as a possession gate.
    if (c.itemGained && ev.type != assets::ScenarioEventType::experience) {
        const bool inWorld = world.gainedItems.find(*c.itemGained) != world.gainedItems.end();
        const bool inRunner =
            std::find(gainedItems_.begin(), gainedItems_.end(), *c.itemGained) != gainedItems_.end();
        if (!inWorld && !inRunner)
            return fail;
    }

    // Diplomacy condition (FirstArmy + SecondArmy + Hostile) applies to all non-DIPLOMACY
    // events and to DIPLOMACY events that carry explicit DiplomacyArmy/FriendlyArmy/HostileArmy/ViewArmy
    // mutation fields (e.g. GreekScript8 EVENT_19/29/99/100, MedievalScript16 EVENT_136).
    if (ev.diplomacy.firstArmy && ev.diplomacy.secondArmy && ev.diplomacy.hostile &&
        !isStandaloneLegacyDiplomacyPair(ev)) {
        const bool currentlyHostile =
            diplomacy_.areHostile(*ev.diplomacy.firstArmy, *ev.diplomacy.secondArmy);
        if (currentlyHostile != *ev.diplomacy.hostile)
            return fail;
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
            return fail;
    }

    if (c.interfaceCommand) {
        bool found = false;
        for (const auto& cmd : world.observedInterfaceCommands) {
            if (equalsIgnoreCase(cmd, *c.interfaceCommand)) {
                found = true;
                break;
            }
        }
        if (!found)
            return fail;
    }
    if (c.creatureSelected && world.selectedCreatureType != c.creatureSelected)
        return fail;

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
                return fail;
        }
        if (c.tutorialSpell && world.selectedTutorialSpell != c.tutorialSpell)
            return fail;
        if (c.tutorialSelected && world.selectedCreatureType != c.tutorialSelected)
            return fail;
    }

    // Speaker status gate on DIALOGUE events (e.g. SpeakerStatus = ALIVE_IN_BATTLE / EXITED_FROM_BATTLE)
    if (ev.type == assets::ScenarioEventType::dialogue && ev.dialogue.speakerStatus &&
        ev.dialogue.speakingCharacter) {
        const auto* speaker = world.findActor(*ev.dialogue.speakingCharacter);
        if (!speaker || !matchesCharacterStatus(speaker->status, *ev.dialogue.speakerStatus))
            return fail;
    }

    // DependentCharacter predicates
    const ScenarioActorState* depActor = nullptr;
    if (c.dependentCharacter) {
        depActor = world.findActor(*c.dependentCharacter);
        if (!depActor)
            return fail;
        if (c.dependentCharacterStatus &&
            !matchesCharacterStatus(depActor->status, *c.dependentCharacterStatus)) {
            return fail;
        }
        if (c.dependentArmy) {
            const bool wantInArmy =
                c.isInArmy ? parseBoolToken(*c.isInArmy).value_or(true) : true;
            const bool isMember = equalsIgnoreCase(depActor->army, *c.dependentArmy);
            if (isMember != wantInArmy)
                return fail;
        } else if (c.isInArmy) {
            // Legacy fallback when caller passes an army name directly in IsInArmy.
            if (!parseBoolToken(*c.isInArmy).has_value() &&
                !equalsIgnoreCase(depActor->army, *c.isInArmy)) {
                return fail;
            }
        }
        if (c.minimumHealth && depActor->health < *c.minimumHealth)
            return fail;
        if (c.maximumHealth && depActor->health > *c.maximumHealth)
            return fail;
        if (c.minimumMana && depActor->mana < *c.minimumMana)
            return fail;
        if (c.maximumMana && depActor->mana > *c.maximumMana)
            return fail;
        if (c.dependentLocation) {
            const bool inside =
                areas_.contains(*c.dependentLocation, depActor->position, config_.strictAreaZ);
            const bool wantOutside = c.notAtLocation.value_or(false);
            if (inside == wantOutside)
                return fail;
        }
        // Only treat ViewArmy+CanView as a sight predicate on non-DIPLOMACY events; on DIPLOMACY
        // events (53/53 in shipped scripts) ViewArmy+CanView is a shared-vision action.
        if (ev.type != assets::ScenarioEventType::diplomacy && c.viewArmy && c.canView) {
            const std::string sightKey =
                asciiLower(trim(*c.viewArmy)) + ":" + asciiLower(trim(depActor->name));
            const bool canSee = world.visibleTargets.find(sightKey) != world.visibleTargets.end();
            if (canSee != *c.canView)
                return fail;
        }
    }

    // CharacterDiscovered gate: boolean True/False on DependentCharacter (47/48 shipped events),
    // with graceful actor-name fallback for CelticScript6 EVENT_15 ("Twigkindle").
    if (c.characterDiscovered) {
        if (const auto wantDisc = parseBoolToken(*c.characterDiscovered)) {
            if (!depActor || depActor->discovered != *wantDisc)
                return fail;
        } else {
            const auto* disc = world.findActor(*c.characterDiscovered);
            if (!disc)
                disc = depActor;
            if (!disc || !disc->discovered)
                return fail;
        }
    }

    // Range predicate between DependentCharacter (or non-numeric RangeFromCharacter) and RangeCharacter
    if (c.range && c.rangeCharacter) {
        const ScenarioActorState* a = depActor;
        if (c.rangeFromCharacter && !parseSignedIntToken(*c.rangeFromCharacter).has_value())
            a = world.findActor(*c.rangeFromCharacter);
        const ScenarioActorState* b = world.findActor(*c.rangeCharacter);
        if (!a || !b)
            return fail;
        if (a->status != ScenarioCharacterStatus::aliveInBattle ||
            b->status != ScenarioCharacterStatus::aliveInBattle) {
            return fail;
        }
        const std::int32_t dist = chebyshevDistance2D(a->position, b->position);
        const bool outOfRange = c.outOfRange.value_or(false);
        if (outOfRange) {
            if (dist <= *c.range)
                return fail;
        } else {
            if (dist > *c.range)
                return fail;
        }
    }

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
            return fail;
        if (status == "NOT" && possessed)
            return fail;
    }

    // World / army artefact predicate (DependentArtefact + ArtefactStatus + ArtefactLocation + ArtefactNumber)
    if (c.dependentArtefact) {
        const std::int32_t artId = *c.dependentArtefact;
        const std::string status = asciiUpper(trim(
            c.artefactStatus
                ? *c.artefactStatus
                : (c.dependentArtefactStatus ? *c.dependentArtefactStatus : std::string{})));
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
                return fail;
            if (status == "NOT" && possessed)
                return fail;
        } else if (status == "AT_LOCATION" || status == "NOT_AT_LOCATION") {
            const std::optional<std::string>& locName =
                ev.command.artefactLocation ? ev.command.artefactLocation : c.dependentLocation;
            if (locName) {
                const std::int32_t requiredCount = std::max<std::int32_t>(1, ev.command.artefactNumber.value_or(1));
                std::int32_t foundCount = 0;
                for (const auto& [id, pos] : world.groundArtefacts) {
                    if (id == artId && areas_.contains(*locName, pos, config_.strictAreaZ))
                        ++foundCount;
                }
                if (status == "AT_LOCATION" && foundCount < requiredCount)
                    return fail;
                if (status == "NOT_AT_LOCATION" && foundCount >= requiredCount)
                    return fail;
            }
        }
    }

    // Spatial area trigger predicate (TriggerLocation + TriggerTarget/Army/Character/CreatureType/DeathActivate/MinWeight)
    const ScenarioActorState* activeActor = nullptr;
    if (c.triggerLocation) {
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
            if (!areas_.contains(*c.triggerLocation, actor.position, config_.strictAreaZ))
                continue;
            if (c.triggerArmy && !equalsIgnoreCase(actor.army, *c.triggerArmy))
                continue;
            if (c.triggerCharacter &&
                (targetKind.empty() || targetKind == "CHARACTER") &&
                !equalsIgnoreCase(actor.name, *c.triggerCharacter)) {
                continue;
            }
            if (c.triggerCreatureType && actor.speciesId != *c.triggerCreatureType)
                continue;
            if (c.excludeCreatureType && actor.speciesId == *c.excludeCreatureType)
                continue;
            if (c.minWeight && actor.weight < *c.minWeight)
                continue;
            activeActor = &actor;
            break;
        }
        if (!activeActor)
            return fail;
    }

    return TriggerMatch{true, activeActor};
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
                                         const ScenarioWorldView& world,
                                         const ScenarioActorState* activeActor) {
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
        p.speechArtefact = ev.dialogue.speechArtefact.value_or(std::string{});
        p.tutorialCommand = ev.conditions.tutorialCommand.value_or(std::string{});
        p.tutorialSpell = ev.conditions.tutorialSpell;
        p.tutorialSelected = ev.conditions.tutorialSelected;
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
        p.deployNextToArtefact = ev.deployment.deployNextToArtefact.value_or(false);
        p.rating = ev.deployment.rating;
        p.canCastOnAllies = ev.deployment.canCastOnAllies;
        p.safeArmy = ev.deployment.safeArmy.value_or(std::string{});
        p.safeRoute = ev.deployment.safeRoute;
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
        if (activeActor) {
            p.triggeringCharacter = activeActor->name;
            if (equalsIgnoreCase(p.trapTarget, "ACTIVE"))
                p.resolvedTargetLocation = activeActor->position;
        }
        p.sourceLocation = ev.trap.sourceLocation.value_or(std::string{});
        p.resolvedSourceLocation = resolveLocationOrActor(ev.trap.sourceLocation, std::nullopt, world);
        p.trapSpell = ev.trap.trapSpell;
        p.terrainEvent = ev.trap.terrainEvent.value_or(std::string{});
        p.createdTerrain = ev.trap.createdTerrain;
        p.sound = ev.trap.sound.value_or(std::string{});
        p.centre = ev.trap.centre.value_or(false);
        p.promotion = ev.deployment.promotion.value_or(std::string{});
        p.change = ev.trap.change.value_or(false);
        p.changedLocation = ev.trap.changedLocation.value_or(std::string{});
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
        p.commandArtefact = ev.command.commandArtefact;
        p.destinationArtefact = ev.command.destinationArtefact;
        p.rangeToArtefact = ev.conditions.rangeToArtefact;
        p.threshold = ev.conditions.threshold;
        p.interrupt = ev.dialogue.interrupt;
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
        action.payload = std::move(p);
        break;
    }
    case assets::ScenarioEventType::experience: {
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
        if (ev.conditions.rangeFromCharacter)
            p.rangeFromCharacter = parseSignedIntToken(*ev.conditions.rangeFromCharacter);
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
            const auto match = evaluateConditions(ev, world);
            emitted.push_back(fireEvent(i, ev, world, match.activeActor));
            continue;
        }

        const auto match = evaluateConditions(ev, world);
        if (!match.satisfied)
            continue;

        if (ev.prePause && *ev.prePause > 0) {
            slot.prePauseRemaining = *ev.prePause - 1;
            continue;
        }

        emitted.push_back(fireEvent(i, ev, world, match.activeActor));
    }

    return emitted;
}

namespace {

constexpr std::array<std::uint8_t, 8> kRunnerMagic{{'M', 'N', 'M', 'S', 'C', 'R', '0', '1'}};
constexpr std::uint32_t kRunnerVersionV1 = 1;
constexpr std::uint32_t kRunnerVersion = 2;
constexpr std::size_t kMaxSnapshotBytes = 8 * 1024 * 1024;
constexpr std::uint32_t kMaxSlots = 4096;
constexpr std::uint32_t kMaxArmies = 64;
constexpr std::uint32_t kMaxStringBytes = 4096;
constexpr std::uint32_t kMaxRecords = 4096;

[[noreturn]] void failSnap(const char* why) { throw std::invalid_argument(why); }

void validateSnapshot(const ScenarioRunnerSnapshot& s) {
    if (s.config.difficulty < 0 || s.config.difficulty > 3)
        failSnap("scenario runner snapshot difficulty out of bounds");
    if (s.config.maxActionsPerTick == 0 || s.config.maxActionsPerTick > 4096)
        failSnap("scenario runner snapshot maxActionsPerTick out of bounds");
    if (s.slots.size() > kMaxSlots)
        failSnap("scenario runner snapshot slots exceed bound");
    if (s.activeFlags.size() > kMaxRecords)
        failSnap("scenario runner snapshot activeFlags exceed bound");
    if (s.pendingDialogueEventId.has_value() != s.pendingDialogueSlot.has_value())
        failSnap("scenario runner snapshot pending dialogue mismatch");
    if (s.pendingDialogueSlot && *s.pendingDialogueSlot >= s.slots.size())
        failSnap("scenario runner snapshot pending dialogue slot out of range");
    const std::size_t n = s.diplomacy.armyNames.size();
    if (n > kMaxArmies || s.diplomacy.controlCodes.size() != n || s.diplomacy.matrix.size() != n)
        failSnap("scenario runner snapshot diplomacy dimensions mismatch");
    if (!s.diplomacy.visionMatrix.empty() && s.diplomacy.visionMatrix.size() != n)
        failSnap("scenario runner snapshot vision matrix dimensions mismatch");
    for (std::size_t i = 0; i < n; ++i) {
        if (s.diplomacy.armyNames[i].size() > kMaxStringBytes)
            failSnap("scenario runner snapshot army name exceeds limit");
        if (s.diplomacy.matrix[i].size() != n)
            failSnap("scenario runner snapshot diplomacy row size mismatch");
        for (auto rel : s.diplomacy.matrix[i]) {
            if (static_cast<std::uint32_t>(rel) > static_cast<std::uint32_t>(assets::ArmyRelation::enemy))
                failSnap("scenario runner snapshot invalid diplomacy relation");
        }
        if (!s.diplomacy.visionMatrix.empty()) {
            if (s.diplomacy.visionMatrix[i].size() != n)
                failSnap("scenario runner snapshot vision row size mismatch");
            for (auto vis : s.diplomacy.visionMatrix[i]) {
                if (vis > 1u)
                    failSnap("scenario runner snapshot invalid vision flag");
            }
        }
    }
    if (s.awardedExperience.size() > kMaxRecords || s.openedPortals.size() > kMaxRecords ||
        s.gainedItems.size() > kMaxRecords) {
        failSnap("scenario runner snapshot log exceeds bound");
    }
}

struct SnapWriter {
    Bytes out;
    void u8(std::uint8_t v) {
        if (out.size() >= kMaxSnapshotBytes) failSnap("scenario runner snapshot size limit");
        out.push_back(v);
    }
    void u32(std::uint32_t v) {
        for (unsigned i = 0; i < 4; ++i) u8(static_cast<std::uint8_t>((v >> (8 * i)) & 0xffu));
    }
    void i32(std::int32_t v) { u32(static_cast<std::uint32_t>(v)); }
    void u64(std::uint64_t v) {
        for (unsigned i = 0; i < 8; ++i) u8(static_cast<std::uint8_t>((v >> (8 * i)) & 0xffu));
    }
    void i64(std::int64_t v) { u64(static_cast<std::uint64_t>(v)); }
    void str(const std::string& s) {
        if (s.size() > kMaxStringBytes) failSnap("scenario runner snapshot string limit");
        u32(static_cast<std::uint32_t>(s.size()));
        if (s.size() > kMaxSnapshotBytes - out.size()) failSnap("scenario runner snapshot size limit");
        out.insert(out.end(), s.begin(), s.end());
    }
};

struct SnapReader {
    const Bytes& in;
    std::size_t pos = 0;
    void need(std::size_t n) const {
        if (n > in.size() - pos) failSnap("truncated scenario runner snapshot");
    }
    std::uint8_t u8() { need(1); return in[pos++]; }
    bool flag() { const auto v = u8(); if (v > 1) failSnap("invalid scenario runner flag"); return v != 0; }
    std::uint32_t u32() {
        need(4);
        std::uint32_t v = 0;
        for (unsigned i = 0; i < 4; ++i) v |= std::uint32_t(in[pos++]) << (8 * i);
        return v;
    }
    std::int32_t i32() {
        const auto raw = u32();
        return raw <= 0x7fffffffu ? static_cast<std::int32_t>(raw)
                                  : static_cast<std::int32_t>(static_cast<std::int64_t>(raw) - 0x100000000LL);
    }
    std::uint64_t u64() {
        need(8);
        std::uint64_t v = 0;
        for (unsigned i = 0; i < 8; ++i) v |= std::uint64_t(in[pos++]) << (8 * i);
        return v;
    }
    std::int64_t i64() { return static_cast<std::int64_t>(u64()); }
    std::string str() {
        const auto n = u32();
        if (n > kMaxStringBytes) failSnap("scenario runner snapshot string limit");
        need(n);
        std::string s(in.begin() + static_cast<std::ptrdiff_t>(pos),
                      in.begin() + static_cast<std::ptrdiff_t>(pos + n));
        pos += n;
        return s;
    }
};

} // namespace

Bytes encodeScenarioRunnerSnapshot(const ScenarioRunnerSnapshot& s) {
    validateSnapshot(s);
    SnapWriter w;
    for (auto b : kRunnerMagic) w.u8(b);
    w.u32(kRunnerVersion);
    w.u64(s.elapsedTicks);
    w.i32(s.config.difficulty);
    w.u8(s.config.autoCompleteDialogue ? 1 : 0);
    w.u8(s.config.strictAreaZ ? 1 : 0);
    w.u32(s.config.maxActionsPerTick);

    w.u32(static_cast<std::uint32_t>(s.slots.size()));
    for (const auto& sl : s.slots) {
        w.u32(sl.actionsExecuted);
        w.i32(sl.prePauseRemaining);
        w.i32(sl.postPauseRemaining);
        w.u8(sl.completed ? 1 : 0);
    }

    w.u32(static_cast<std::uint32_t>(s.activeFlags.size()));
    for (auto fl : s.activeFlags) w.i32(fl);

    w.u8(s.pendingDialogueEventId.has_value() ? 1 : 0);
    if (s.pendingDialogueEventId) {
        w.u32(*s.pendingDialogueEventId);
        w.u32(static_cast<std::uint32_t>(*s.pendingDialogueSlot));
    }

    const std::size_t n = s.diplomacy.armyNames.size();
    w.u32(static_cast<std::uint32_t>(n));
    for (std::size_t i = 0; i < n; ++i) {
        w.str(s.diplomacy.armyNames[i]);
        w.i32(s.diplomacy.controlCodes[i]);
    }
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = 0; j < n; ++j)
            w.u8(static_cast<std::uint8_t>(s.diplomacy.matrix[i][j]));
    }
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = 0; j < n; ++j) {
            const std::uint8_t v =
                !s.diplomacy.visionMatrix.empty() ? s.diplomacy.visionMatrix[i][j] : (i == j ? 1u : 0u);
            w.u8(v);
        }
    }

    w.u32(static_cast<std::uint32_t>(s.awardedExperience.size()));
    for (const auto& xp : s.awardedExperience) {
        w.str(xp.character);
        w.i32(xp.points);
        w.str(xp.text);
        w.str(xp.experienceType);
        w.u8(xp.itemGained.has_value() ? 1u : 0u);
        if (xp.itemGained) w.i32(*xp.itemGained);
    }
    w.i64(s.totalExperiencePoints);

    w.u32(static_cast<std::uint32_t>(s.openedPortals.size()));
    for (const auto& p : s.openedPortals) {
        w.str(p.portalPosition);
        w.str(p.portalLocation);
        w.str(p.portalCharacter);
        w.u8(p.resolvedLocation.has_value() ? 1 : 0);
        if (p.resolvedLocation) {
            w.i32(p.resolvedLocation->x);
            w.i32(p.resolvedLocation->y);
            w.i32(p.resolvedLocation->z);
        }
        w.u8(p.countdown.has_value() ? 1 : 0);
        if (p.countdown) w.i32(*p.countdown);
        w.u8(p.rangeFromCharacter.has_value() ? 1 : 0);
        if (p.rangeFromCharacter) w.i32(*p.rangeFromCharacter);
    }

    w.u32(static_cast<std::uint32_t>(s.gainedItems.size()));
    for (auto itemId : s.gainedItems) w.i32(itemId);
    return w.out;
}

ScenarioRunnerSnapshot decodeScenarioRunnerSnapshot(const Bytes& bytes) {
    if (bytes.size() > kMaxSnapshotBytes) failSnap("scenario runner snapshot exceeds limit");
    SnapReader r{bytes};
    for (auto b : kRunnerMagic) {
        if (r.u8() != b) failSnap("invalid scenario runner snapshot signature");
    }
    const auto version = r.u32();
    if (version != kRunnerVersionV1 && version != kRunnerVersion)
        failSnap("unsupported scenario runner snapshot version");

    ScenarioRunnerSnapshot s;
    s.elapsedTicks = r.u64();
    s.config.difficulty = r.i32();
    s.config.autoCompleteDialogue = r.flag();
    s.config.strictAreaZ = r.flag();
    s.config.maxActionsPerTick = r.u32();

    const auto slotCount = r.u32();
    if (slotCount > kMaxSlots) failSnap("scenario runner snapshot slot count exceeds bound");
    s.slots.reserve(slotCount);
    for (std::uint32_t i = 0; i < slotCount; ++i) {
        ScenarioEventSlotSnapshot sl;
        sl.actionsExecuted = r.u32();
        sl.prePauseRemaining = r.i32();
        sl.postPauseRemaining = r.i32();
        sl.completed = r.flag();
        s.slots.push_back(sl);
    }

    const auto flagCount = r.u32();
    if (flagCount > kMaxRecords) failSnap("scenario runner snapshot flag count exceeds bound");
    s.activeFlags.reserve(flagCount);
    for (std::uint32_t i = 0; i < flagCount; ++i) s.activeFlags.push_back(r.i32());

    if (r.flag()) {
        s.pendingDialogueEventId = r.u32();
        s.pendingDialogueSlot = r.u32();
    }

    const auto armyCount = r.u32();
    if (armyCount > kMaxArmies) failSnap("scenario runner snapshot army count exceeds bound");
    s.diplomacy.armyNames.reserve(armyCount);
    s.diplomacy.controlCodes.reserve(armyCount);
    for (std::uint32_t i = 0; i < armyCount; ++i) {
        s.diplomacy.armyNames.push_back(r.str());
        s.diplomacy.controlCodes.push_back(r.i32());
    }
    s.diplomacy.matrix.assign(armyCount, std::vector<assets::ArmyRelation>(armyCount));
    for (std::uint32_t i = 0; i < armyCount; ++i) {
        for (std::uint32_t j = 0; j < armyCount; ++j) {
            const auto v = r.u8();
            if (v > static_cast<std::uint8_t>(assets::ArmyRelation::enemy))
                failSnap("invalid diplomacy relation byte in snapshot");
            s.diplomacy.matrix[i][j] = static_cast<assets::ArmyRelation>(v);
        }
    }
    s.diplomacy.visionMatrix.assign(armyCount, std::vector<std::uint8_t>(armyCount, 0u));
    for (std::uint32_t i = 0; i < armyCount; ++i)
        s.diplomacy.visionMatrix[i][i] = 1u;
    if (version >= kRunnerVersion) {
        for (std::uint32_t i = 0; i < armyCount; ++i) {
            for (std::uint32_t j = 0; j < armyCount; ++j)
                s.diplomacy.visionMatrix[i][j] = r.flag() ? 1u : 0u;
        }
    }

    const auto xpCount = r.u32();
    if (xpCount > kMaxRecords) failSnap("scenario runner snapshot xp count exceeds bound");
    s.awardedExperience.reserve(xpCount);
    for (std::uint32_t i = 0; i < xpCount; ++i) {
        ScenarioExperienceAction xp;
        xp.character = r.str();
        xp.points = r.i32();
        xp.text = r.str();
        xp.experienceType = r.str();
        if (version >= kRunnerVersion && r.flag())
            xp.itemGained = r.i32();
        s.awardedExperience.push_back(std::move(xp));
    }
    s.totalExperiencePoints = r.i64();

    const auto portalCount = r.u32();
    if (portalCount > kMaxRecords) failSnap("scenario runner snapshot portal count exceeds bound");
    s.openedPortals.reserve(portalCount);
    for (std::uint32_t i = 0; i < portalCount; ++i) {
        ScenarioPortalAction p;
        p.portalPosition = r.str();
        p.portalLocation = r.str();
        p.portalCharacter = r.str();
        if (r.flag()) {
            const auto x = r.i32(), y = r.i32(), z = r.i32();
            p.resolvedLocation = Point{x, y, z};
        }
        if (r.flag()) p.countdown = r.i32();
        if (version >= kRunnerVersion && r.flag()) p.rangeFromCharacter = r.i32();
        s.openedPortals.push_back(std::move(p));
    }

    if (version >= kRunnerVersion) {
        const auto itemCount = r.u32();
        if (itemCount > kMaxRecords) failSnap("scenario runner snapshot gained item count exceeds bound");
        s.gainedItems.reserve(itemCount);
        for (std::uint32_t i = 0; i < itemCount; ++i)
            s.gainedItems.push_back(r.i32());
    }

    if (r.pos != bytes.size()) failSnap("unexpected trailing bytes in scenario runner snapshot");
    validateSnapshot(s);
    return s;
}

ScenarioRunnerSnapshot ScenarioRunner::snapshot() const {
    ScenarioRunnerSnapshot s;
    s.elapsedTicks = elapsedTicks_;
    s.config = config_;
    s.slots.reserve(slots_.size());
    for (const auto& sl : slots_) {
        s.slots.push_back({sl.actionsExecuted, sl.prePauseRemaining, sl.postPauseRemaining, sl.completed});
    }
    s.activeFlags.assign(activeFlags_.begin(), activeFlags_.end());
    s.pendingDialogueEventId = pendingDialogueEventId_;
    s.pendingDialogueSlot = pendingDialogueSlot_;
    s.diplomacy.armyNames = diplomacy_.armyNames();
    s.diplomacy.controlCodes = diplomacy_.controlCodes();
    s.diplomacy.matrix = diplomacy_.relationMatrix();
    s.diplomacy.visionMatrix = diplomacy_.visionMatrix();
    s.awardedExperience = awardedExperience_;
    s.totalExperiencePoints = totalExperiencePoints_;
    s.openedPortals = openedPortals_;
    s.gainedItems = gainedItems_;
    return s;
}

void ScenarioRunner::restore(const ScenarioRunnerSnapshot& s) {
    validateSnapshot(s);
    if (s.slots.size() != script_.events.size())
        failSnap("scenario runner snapshot slot count does not match script");
    if (s.pendingDialogueSlot && script_.events[*s.pendingDialogueSlot].id != *s.pendingDialogueEventId)
        failSnap("scenario runner snapshot pending dialogue event ID mismatch");

    ScenarioDiplomacyState nextDip;
    const std::size_t n = s.diplomacy.armyNames.size();
    for (std::size_t i = 0; i < n; ++i)
        nextDip.addArmy(s.diplomacy.armyNames[i], s.diplomacy.controlCodes[i]);
    if (nextDip.armyCount() != n)
        failSnap("scenario runner snapshot contains duplicate army names");
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = 0; j < n; ++j) {
            if (i != j)
                nextDip.setRelation(s.diplomacy.armyNames[i], s.diplomacy.armyNames[j],
                                    s.diplomacy.matrix[i][j], false);
            if (!s.diplomacy.visionMatrix.empty())
                nextDip.setCanView(s.diplomacy.armyNames[i], s.diplomacy.armyNames[j],
                                   s.diplomacy.visionMatrix[i][j] != 0u);
        }
    }

    std::vector<EventSlotState> nextSlots;
    nextSlots.reserve(s.slots.size());
    for (const auto& sl : s.slots)
        nextSlots.push_back({sl.actionsExecuted, sl.prePauseRemaining, sl.postPauseRemaining, sl.completed});

    // Commit staged state atomically.
    elapsedTicks_ = s.elapsedTicks;
    config_ = s.config;
    slots_ = std::move(nextSlots);
    activeFlags_.clear();
    activeFlags_.insert(s.activeFlags.begin(), s.activeFlags.end());
    pendingDialogueEventId_ = s.pendingDialogueEventId;
    pendingDialogueSlot_ = s.pendingDialogueSlot;
    diplomacy_ = std::move(nextDip);
    awardedExperience_ = s.awardedExperience;
    totalExperiencePoints_ = s.totalExperiencePoints;
    openedPortals_ = s.openedPortals;
    gainedItems_ = s.gainedItems;
}

Bytes ScenarioRunner::exportSnapshot() const {
    return encodeScenarioRunnerSnapshot(snapshot());
}

void ScenarioRunner::importSnapshot(const Bytes& bytes) {
    restore(decodeScenarioRunnerSnapshot(bytes));
}

} // namespace mnm::game
