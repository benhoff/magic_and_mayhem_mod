#pragma once
#include "../../assets/scenario_script.hpp"
#include "world.hpp"
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mnm::game {

struct ScenarioAreaBox {
    std::string name;
    Point minPoint{};
    Point maxPoint{};
    int sectionRotation = 0; // Stitched map section orientation 0..3 (Chaos.exe 0x0056a421)

    bool contains(const Point& p, bool strictZ = false) const;
    // Exact Chaos.exe 0x0056ba90 ScriptManager::FindLocationCenter:
    // toroidal XY midpoint (when minPoint.x > maxPoint.x / minPoint.y > maxPoint.y)
    // and floor Z endpoint (minPoint.z, never averaged with maxPoint.z).
    Point center(int mapWidth = 0, int mapHeight = 0) const;
};

class ScenarioAreaIndex {
public:
    void setMapDimensions(int width, int height) {
        mapWidth_ = width > 0 ? width : 0;
        mapHeight_ = height > 0 ? height : 0;
    }
    int mapWidth() const { return mapWidth_; }
    int mapHeight() const { return mapHeight_; }

    void addArea(std::string name, Point first, Point second, int sectionRotation = 0);
    // Exact Chaos.exe 0x004ef2c0: preserves pre-reordered, toroidally wrapped XY
    // endpoints (so minPoint.x > maxPoint.x / minPoint.y > maxPoint.y marks a
    // seam-crossing box) while ordering Z so minPoint.z <= maxPoint.z.
    void addWrappedArea(std::string name, Point first, Point second, int sectionRotation = 0);
    void addEvtAsset(const assets::EvtAsset& evt,
                     Point sectionOrigin = {0, 0, 0},
                     int rotation = 0,
                     int sectionWidth = 20,
                     int sectionHeight = 20);

    bool hasArea(std::string_view name) const;
    bool contains(std::string_view name, const Point& p, bool strictZ = false) const;
    std::optional<Point> centerOf(std::string_view name) const;
    std::vector<ScenarioAreaBox> findAreas(std::string_view name) const;
    const std::vector<ScenarioAreaBox>& allAreas() const { return areas_; }
    std::size_t areaCount() const { return areas_.size(); }

private:
    std::vector<ScenarioAreaBox> areas_;
    std::map<std::string, std::vector<std::size_t>> byLowerName_;
    int mapWidth_ = 0;
    int mapHeight_ = 0;
};

enum class ScenarioCharacterStatus {
    aliveInBattle,
    deadInBattle,
    exitedFromBattle,
    aliveInCampaign,
    deadInCampaign,
};

struct ScenarioActorState {
    std::string name;
    std::string army;
    std::int32_t speciesId = 0;
    bool isWizard = false;
    Point position{};
    ScenarioCharacterStatus status = ScenarioCharacterStatus::aliveInBattle;
    std::int32_t health = 100;
    std::int32_t maxHealth = 100;
    std::int32_t mana = 100;
    std::int32_t maxMana = 100;
    bool discovered = false;
    bool selected = false;
    std::int32_t weight = 1;
    std::vector<std::int32_t> artefacts;
};

struct ScenarioWorldView {
    std::vector<ScenarioActorState> actors;
    std::vector<std::pair<std::int32_t, Point>> groundArtefacts;
    std::string playerAlignment; // "CHAOS", "LAW", or "NEUTRAL"
    std::set<std::int32_t> completedRegions;
    std::set<std::string> observedInterfaceCommands;
    std::set<std::string> observedTutorialCommands;
    std::optional<std::int32_t> selectedTutorialSpell;
    std::optional<std::int32_t> selectedCreatureType;
    std::set<std::int32_t> gainedItems;
    // Artefact IDs matching PE32 DependentArtefactStatus::USED (5) and PICKED_UP (6).
    std::set<std::int32_t> usedArtefacts;
    std::set<std::int32_t> pickedUpArtefacts;
    // Area/location names whose terrain or breakable object has been destroyed/changed.
    std::set<std::string> changedLocations;
    // Entries formatted as "<army_lower>:<character_lower>" when army can view character.
    std::set<std::string> visibleTargets;

    const ScenarioActorState* findActor(std::string_view name) const;
};

class ScenarioDiplomacyState {
public:
    static ScenarioDiplomacyState fromRegion(const assets::RealmScenarioRegion& region);

    void addArmy(std::string name, std::int32_t controlCode = 0);
    void setRelation(std::string_view armyA,
                     std::string_view armyB,
                     assets::ArmyRelation relation,
                     bool symmetric = true);
    assets::ArmyRelation relation(std::string_view armyA, std::string_view armyB) const;
    bool areHostile(std::string_view armyA, std::string_view armyB) const;
    bool areFriendly(std::string_view armyA, std::string_view armyB) const;
    void setCanView(std::string_view viewerArmy, std::string_view viewedArmy, bool canView);
    bool canView(std::string_view viewerArmy, std::string_view viewedArmy) const;
    // Exact Chaos.exe 0x00465650 / 0x004656c0 Army +0x28[other] alliance-lock flag:
    // prevents friendly-fire betrayal when a pre-deployed KeyCharacter army is hit.
    void setAllianceLocked(std::string_view armyA,
                           std::string_view armyB,
                           bool locked,
                           bool symmetric = true);
    bool isAllianceLocked(std::string_view armyA, std::string_view armyB) const;
    std::size_t armyCount() const { return armyNames_.size(); }
    const std::vector<std::string>& armyNames() const { return armyNames_; }
    const std::vector<std::int32_t>& controlCodes() const { return controlCodes_; }
    const std::vector<std::vector<assets::ArmyRelation>>& relationMatrix() const { return matrix_; }
    const std::vector<std::vector<std::uint8_t>>& visionMatrix() const { return visionMatrix_; }
    const std::vector<std::vector<std::uint8_t>>& allianceLockMatrix() const {
        return allianceLockMatrix_;
    }
    std::optional<std::size_t> armyIndex(std::string_view name) const { return indexOf(name); }

private:
    std::optional<std::size_t> indexOf(std::string_view name) const;
    std::vector<std::string> armyNames_;
    std::vector<std::int32_t> controlCodes_;
    std::map<std::string, std::size_t> byLowerName_;
    std::vector<std::vector<assets::ArmyRelation>> matrix_;
    std::vector<std::vector<std::uint8_t>> visionMatrix_;
    std::vector<std::vector<std::uint8_t>> allianceLockMatrix_;
};

} // namespace mnm::game
