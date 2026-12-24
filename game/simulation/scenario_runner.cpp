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

simulation::Pe32EvtEventType toPe32EventType(assets::ScenarioEventType type) noexcept {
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

simulation::Pe32EvtDependentCharStatus toPe32CharStatus(ScenarioCharacterStatus status) noexcept {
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

bool matchesCharacterStatus(ScenarioCharacterStatus actual, std::string_view expectedRaw) {
    const auto parsed = simulation::pe32EvtParseDependentCharStatus(expectedRaw);
    if (!parsed)
        return false;
    return simulation::pe32EvtDependentCharStatusMatches(toPe32CharStatus(actual), *parsed);
}

std::int32_t pe32RemainingBeforeDecrement(const assets::ScenarioEvent& ev,
                                          std::uint32_t actionsExecutedAfterFire) noexcept {
    const std::int32_t limit = ev.numberOfActions.value_or(1);
    if (limit < 0)
        return -1;
    if (limit == 0)
        return 0;
    const std::int64_t rem =
        static_cast<std::int64_t>(limit) - static_cast<std::int64_t>(actionsExecutedAfterFire) + 1;
    return rem > 0 ? static_cast<std::int32_t>(rem) : 0;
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
std::int32_t pe32EvtDistanceTiles(const Point& a, const Point& b, int mapW, int mapH) {
    std::int32_t dx = a.x >= b.x ? (a.x - b.x) : (b.x - a.x);
    std::int32_t dy = a.y >= b.y ? (a.y - b.y) : (b.y - a.y);
    const std::int32_t dz = a.z >= b.z ? (a.z - b.z) : (b.z - a.z);
    if (mapW > 0 && dx > mapW / 2)
        dx = mapW - dx;
    if (mapH > 0 && dy > mapH / 2)
        dy = mapH - dy;
    std::array<std::int32_t, 3> d{{dx, dy, dz}};
    std::sort(d.begin(), d.end());
    return (d[2] * 2 + d[1] + d[0]) / 2;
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
    // Exact Chaos.exe 0x0056b690 EventManager::IsPointInNamedRegion:
    // toroidal XY wrap (when minPoint > maxPoint) + inclusive Z bounds.
    return simulation::pe32EvtPointInRegionBox(
        {p.x, p.y, p.z},
        {minPoint.x, minPoint.y, minPoint.z},
        {maxPoint.x, maxPoint.y, maxPoint.z},
        strictZ);
}

Point ScenarioAreaBox::center(int mapWidth, int mapHeight) const {
    // Exact Chaos.exe 0x0056ba90 ScriptManager::FindLocationCenter:
    // toroidal XY midpoint + floor Z endpoint (minPoint.z, never averaged with maxPoint.z).
    const auto c = simulation::pe32EvtFindLocationCenter(
        {minPoint.x, minPoint.y, minPoint.z},
        {maxPoint.x, maxPoint.y, maxPoint.z},
        mapWidth,
        mapHeight);
    return Point{c.x, c.y, c.z};
}

void ScenarioAreaIndex::addArea(std::string name, Point first, Point second, int sectionRotation) {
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
    box.sectionRotation = ((sectionRotation % 4) + 4) % 4;
    const std::size_t idx = areas_.size();
    areas_.push_back(std::move(box));
    byLowerName_[asciiLower(trimmed)].push_back(idx);
}

void ScenarioAreaIndex::addWrappedArea(std::string name,
                                       Point first,
                                       Point second,
                                       int sectionRotation) {
    const std::string trimmed = trim(name);
    if (trimmed.empty())
        return;
    ScenarioAreaBox box;
    box.name = trimmed;
    box.minPoint = Point{first.x, first.y, std::min(first.z, second.z)};
    box.maxPoint = Point{second.x, second.y, std::max(first.z, second.z)};
    box.sectionRotation = ((sectionRotation % 4) + 4) % 4;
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
        addArea(name, p1, p2, rotation);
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
    return areas_[it->second.front()].center(mapWidth_, mapHeight_);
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
        for (std::size_t j = 0; j < rels.size() && j < state.matrix_[i].size(); ++j) {
            if (i == j)
                continue;
            // Exact Chaos.exe 0x00466044..0x004660eb: each Army_N F/E token writes
            // both matrix[i][j] and matrix[j][i] symmetrically in row order, so later
            // Army rows (e.g. Celtic Region 3 Army_3 Twigkindle 'E' vs Army_1 Cornelius 'F')
            // establish mutual hostility.
            if (rels[j] == assets::ArmyRelation::friendly ||
                rels[j] == assets::ArmyRelation::enemy) {
                state.matrix_[i][j] = rels[j];
                state.matrix_[j][i] = rels[j];
            } else {
                state.matrix_[i][j] = rels[j];
            }
        }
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
    for (auto& lrow : allianceLockMatrix_)
        lrow.push_back(0u);
    std::vector<std::uint8_t> newLock(n + 1, 0u);
    allianceLockMatrix_.push_back(std::move(newLock));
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

void ScenarioDiplomacyState::setAllianceLocked(std::string_view armyA,
                                               std::string_view armyB,
                                               bool locked,
                                               bool symmetric) {
    const auto ia = indexOf(armyA);
    const auto ib = indexOf(armyB);
    if (!ia || !ib || *ia == *ib)
        return;
    allianceLockMatrix_[*ia][*ib] = locked ? 1u : 0u;
    if (symmetric)
        allianceLockMatrix_[*ib][*ia] = locked ? 1u : 0u;
}

bool ScenarioDiplomacyState::isAllianceLocked(std::string_view armyA,
                                              std::string_view armyB) const {
    const auto ia = indexOf(armyA);
    const auto ib = indexOf(armyB);
    if (!ia || !ib || *ia == *ib)
        return false;
    return allianceLockMatrix_[*ia][*ib] != 0u;
}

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
        if (c.triggerCreatureType && actor.speciesId != *c.triggerCreatureType)
            continue;
        if (c.excludeCreatureType && actor.speciesId == *c.excludeCreatureType)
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
    } else {
        applyPe32CompleteEvent(ev, slot, true);
        recomputeTutorialWatch();
    }
    return action;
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
    for (std::size_t idx = 0; idx < flagTable_.size(); ++idx) {
        if (flagTable_[idx] != 0u)
            s.activeFlags.push_back(static_cast<std::int32_t>(idx));
    }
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
    flagTable_.fill(0u);
    for (std::int32_t flagId : s.activeFlags) {
        if (simulation::pe32EvtFlagIndexValid(flagId))
            flagTable_[static_cast<std::size_t>(flagId)] = 1u;
    }
    pendingDialogueEventId_ = s.pendingDialogueEventId;
    pendingDialogueSlot_ = s.pendingDialogueSlot;
    diplomacy_ = std::move(nextDip);
    awardedExperience_ = s.awardedExperience;
    totalExperiencePoints_ = s.totalExperiencePoints;
    openedPortals_ = s.openedPortals;
    gainedItems_ = s.gainedItems;
    recomputeTutorialWatch();
}

Bytes ScenarioRunner::exportSnapshot() const {
    return encodeScenarioRunnerSnapshot(snapshot());
}

void ScenarioRunner::importSnapshot(const Bytes& bytes) {
    restore(decodeScenarioRunnerSnapshot(bytes));
}

} // namespace mnm::game
