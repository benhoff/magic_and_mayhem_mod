#pragma once
#include "../../assets/scenario_script.hpp"
#include "../../assets/ui_config_catalog.hpp"
#include "pe32_doors_traps.hpp"
#include "scenario_actions.hpp"
#include "scenario_world_types.hpp"
#include "world.hpp"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mnm::game {

// ---------------------------------------------------------------------------
// 1. Door type catalog (derived from CFG/doors.cfg or canonical defaults)
// ---------------------------------------------------------------------------
struct DoorRuleSpec {
    std::uint32_t doorTypeId = 0; // 0..3 matching DOOR_0..DOOR_3 in CFG/doors.cfg
    std::int32_t tileHeight = 4;  // Vertical tile height (Height)
    std::int32_t openAnim = 32;   // Opening animation ID (OpenAnims)
    std::int32_t closeAnim = 38;  // Closing animation ID (CloseAnims)
    std::int32_t soundNum = 1012; // Sound cue ID (SoundNum)
    std::optional<std::int32_t> requiredObjectNum; // Key object ID (ObjectNum, nullopt = NONE)
    std::uint32_t openDurationTicks = 6;
    std::uint32_t closeDurationTicks = 6;
};

struct DoorCatalog {
    std::vector<DoorRuleSpec> specs; // Sorted by doorTypeId

    const DoorRuleSpec* find(std::uint32_t doorTypeId) const;
};

// Build a DoorCatalog directly from decoded CFG/doors.cfg.
DoorCatalog buildDoorCatalog(const assets::DoorConfigCatalog& cfg);

// Canonical built-in 4-door catalog matching installed CFG/doors.cfg so
// headless game/ tests require no installed media.
DoorCatalog canonicalInstalledDoorCatalog();

// ---------------------------------------------------------------------------
// 2. Interactive door / gate instance state, lock modes & events
// ---------------------------------------------------------------------------
enum class DoorState : std::uint8_t {
    closed = 0,
    opening = 1,
    open = 2,
    closing = 3,
    destroyed = 4,
};

enum class DoorLockMode : std::uint8_t {
    unlocked = 0,
    keyObject = 1,
    scriptSealed = 2,
};

enum class DoorInteractionResult : std::uint8_t {
    opened = 0,
    closed = 1,
    unlockedAndOpened = 2,
    alreadyOpen = 3,
    alreadyClosed = 4,
    blockedByOccupant = 5,
    lockedMissingKey = 6,
    lockedScriptSealed = 7,
    unauthorizedOwner = 8,
    notFound = 9,
    destroyed = 10,
};

enum class DoorEventKind : std::uint8_t {
    unlocked = 0,
    opening = 1,
    opened = 2,
    closing = 3,
    closed = 4,
    destroyed = 5,
    sealed = 6,
    keyConsumed = 7,
    blockedMissingKey = 8,
    blockedScriptSealed = 9,
    closeDeferredOccupant = 10,
};

const char* doorStateName(DoorState state);
const char* doorLockModeName(DoorLockMode mode);

struct DoorInstance {
    std::uint32_t id = 0;
    std::uint32_t doorTypeId = 0;
    std::string name;
    std::string locationName; // Optional .evt / ScenarioScript TrapTargetLocation
    Point minCorner{};        // Inclusive XY footprint min + base Z
    Point maxCorner{};        // Inclusive XY footprint max + base Z
    std::int32_t tileHeight = 0; // 0 = inherit from DoorCatalog spec
    std::int32_t spanMultiplier = 1; // PE32 0x004F36EA vertical span multiplier (1, 2, or 4)
    std::int32_t closedTileKind = 0;
    std::int32_t openTileKind = 0;
    DoorState state = DoorState::closed;
    DoorLockMode lockMode = DoorLockMode::unlocked;
    std::optional<std::int32_t> requiredObjectNum; // Overrides catalog key when set
    bool consumeKeyOnUnlock = false;
    std::optional<std::int32_t> allowedOwner; // Optional owner gate (nullopt = any)
    bool proximityAutoOpen = false;
    std::int32_t proximityRadius = 1;
    std::uint32_t autoCloseDelayTicks = 0; // 0 = stay open indefinitely
    std::uint32_t transitionRemainingTicks = 0;
    std::uint32_t clearTicksSinceOpen = 0;

    std::int32_t effectiveTileHeight() const;
    std::uint16_t pe32TileFlags() const;
    bool blocksPassage() const;
    bool containsFootprintXY(Point p) const;
    bool containsCell(Point p) const;
    bool isOrthogonallyAdjacentXY(const DoorInstance& other,
                                  std::int32_t mapWidth = 0,
                                  std::int32_t mapHeight = 0) const;
    std::int32_t distanceXY(Point p) const;
    std::vector<Point> occupiedCells() const;
};

struct DoorEvent {
    std::uint64_t tick = 0;
    std::uint32_t doorId = 0;
    DoorEventKind kind = DoorEventKind::opened;
    std::int32_t animationId = 0;
    std::int32_t soundId = 0;
    std::optional<std::int32_t> objectId;
    std::string actorName;
};

struct DoorTerrainDelta {
    std::uint32_t doorId = 0;
    Point cell{};
    bool passable = false;
    std::int32_t tileKind = 0;
};

struct DoorActorProbe {
    std::string actorName;
    std::int32_t owner = 0;
    Point position{};
    bool alive = true;
    std::vector<std::int32_t> carriedObjects;
    std::int32_t speciesId = 0; // 0/24/25/26 = wizard archetypes per PE32 0x0050F901
    bool footprint2x2 = false;  // Selects 2x2 vs 1x1 proximity offset table (0x005E5330 / 0x005E5310)
};

struct DoorStepResult {
    std::uint64_t tick = 0;
    std::vector<DoorEvent> events;
    std::vector<DoorTerrainDelta> terrainDeltas;
    std::vector<std::pair<std::string, std::int32_t>> consumedKeys;
};

// ---------------------------------------------------------------------------
// 3. Deterministic Door & Gate Simulation System
// ---------------------------------------------------------------------------
class DoorGateSystem {
public:
    static constexpr std::size_t kMaxDoors = 512;
    static constexpr std::int32_t kMaxFootprintSpan = 32;
    static constexpr std::int32_t kMaxTileHeight = 40; // Supports PE32 max Height(10) * spanMultiplier(4)

    explicit DoorGateSystem(DoorCatalog catalog = canonicalInstalledDoorCatalog());

    const DoorCatalog& catalog() const { return catalog_; }
    std::uint64_t tick() const { return tick_; }
    const std::vector<DoorInstance>& doors() const { return doors_; }
    bool pe32RulesEnabled() const { return pe32RulesEnabled_; }
    void setPe32RulesEnabled(bool enabled) { pe32RulesEnabled_ = enabled; }
    void setMapDimensions(std::int32_t width, std::int32_t height) {
        mapWidth_ = width > 0 ? width : 0;
        mapHeight_ = height > 0 ? height : 0;
    }
    std::int32_t mapWidth() const { return mapWidth_; }
    std::int32_t mapHeight() const { return mapHeight_; }

    // Registers a door/gate instance, inheriting height/key defaults from catalog.
    std::uint32_t addDoor(DoorInstance spec);

    const DoorInstance* findDoor(std::uint32_t doorId) const;
    const DoorInstance* findDoorByLocation(std::string_view locationName) const;
    std::vector<const DoorInstance*> findDoorsAtLocation(std::string_view locationName) const;

    // Pathfinding / terrain occupancy queries.
    const DoorInstance* doorBlockingCell(Point cell) const;
    bool isCellBlocked(Point cell) const;
    std::vector<Point> allBlockedCells() const;

    // Player / actor direct interaction (right-click, proximity, or toggle).
    DoorInteractionResult tryOpen(std::uint32_t doorId,
                                  const DoorActorProbe& actor,
                                  DoorStepResult* out = nullptr);
    // Exact PE32 OpenDoor (0x004F35D0) + proximity key unlock (0x0050F850):
    // wizard-only key 51/16 unlock, hardcoded sound 813, and recursive 4-neighbor
    // orthogonal door chain opening.
    DoorInteractionResult tryOpenPe32(std::uint32_t doorId,
                                      const DoorActorProbe& actor,
                                      DoorStepResult* out = nullptr,
                                      bool cheatOverride = false);
    DoorInteractionResult tryClose(std::uint32_t doorId,
                                   const std::vector<DoorActorProbe>& actors,
                                   DoorStepResult* out = nullptr);
    DoorInteractionResult tryToggle(std::uint32_t doorId,
                                    const DoorActorProbe& actor,
                                    const std::vector<DoorActorProbe>& allActors,
                                    DoorStepResult* out = nullptr);

    // Script / trigger control (magic seals, TerrainEvent DESTRUCTION / CREATION).
    bool unlockByScript(std::uint32_t doorId,
                        bool alsoOpen = false,
                        DoorStepResult* out = nullptr);
    bool sealByScript(std::uint32_t doorId,
                      std::optional<std::int32_t> createdTileKind = std::nullopt,
                      DoorStepResult* out = nullptr);
    bool destroyDoor(std::uint32_t doorId, DoorStepResult* out = nullptr);
    // Direct state restoration for mid-battle save import (sets state/lockMode immediately
    // with zero transition countdown and emits DoorTerrainDelta if passability changed).
    bool restoreDoorState(std::uint32_t doorId,
                          DoorState state,
                          DoorLockMode lockMode,
                          DoorStepResult* out = nullptr);

    // Advance open/close animations, proximity triggers, and occupant-safe auto-close.
    DoorStepResult step(const std::vector<DoorActorProbe>& actors = {});

    // ScenarioScript & ScenarioTrapAction bridge.
    // When doorsAndGatesOnly is true, registers DESTRUCTION/CREATION trap target
    // locations whose name or event comment references a door, gate, cell, or blockade.
    std::size_t registerDoorsFromScript(const assets::ScenarioScript& script,
                                        const ScenarioAreaIndex& areas,
                                        std::uint32_t defaultDoorTypeId = 0,
                                        bool doorsAndGatesOnly = true);

    std::size_t applyScenarioTrap(const ScenarioTrapAction& trap,
                                  DoorStepResult* out = nullptr);

    // Binary checkpoint helpers (MNMDR01 v1).
    friend Bytes encodeDoorSystemState(const DoorGateSystem& system);
    friend DoorGateSystem decodeDoorSystemState(const Bytes& bytes, DoorCatalog catalog);

private:
    DoorInstance* findDoorMutable(std::uint32_t doorId);
    DoorRuleSpec resolveSpec(std::uint32_t doorTypeId) const;
    bool actorHasKey(const DoorActorProbe& actor, std::int32_t keyObjectId) const;
    bool anyOccupantInside(const DoorInstance& door,
                           const std::vector<DoorActorProbe>& actors,
                           std::int32_t extraMargin = 0) const;
    void emitTerrainDeltas(const DoorInstance& door, bool passable, DoorStepResult* out) const;
    void emitEvent(std::uint32_t doorId,
                   DoorEventKind kind,
                   std::int32_t animId,
                   std::int32_t soundId,
                   std::optional<std::int32_t> objectId,
                   std::string actorName,
                   DoorStepResult* out) const;

    void openOrthogonalNeighborsPe32(std::uint32_t seedDoorId,
                                     const std::string& actorName,
                                     DoorStepResult* out);
    bool actorMatchesPe32Proximity(const DoorInstance& door,
                                   const DoorActorProbe& actor) const;

    DoorCatalog catalog_;
    std::uint64_t tick_ = 0;
    std::uint32_t nextDoorId_ = 1;
    bool pe32RulesEnabled_ = false;
    std::int32_t mapWidth_ = 0;
    std::int32_t mapHeight_ = 0;
    std::vector<DoorInstance> doors_;
};

Bytes encodeDoorSystemState(const DoorGateSystem& system);
DoorGateSystem decodeDoorSystemState(const Bytes& bytes,
                                     DoorCatalog catalog = canonicalInstalledDoorCatalog());

} // namespace mnm::game
