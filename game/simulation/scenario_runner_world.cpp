#include "scenario_runner_internal.hpp"
#include <algorithm>
#include <cmath>

namespace mnm::game {
using namespace scenario_detail;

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


} // namespace mnm::game
