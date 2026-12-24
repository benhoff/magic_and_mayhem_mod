#pragma once
#include "../../assets/scenario_script.hpp"
#include "pe32_doors_traps_ai.hpp"
#include "pe32_evt_vm.hpp"
#include "world.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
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

struct ScenarioDeploymentAction {
    std::string characterName;
    std::string army;
    std::string deploymentType;
    std::string locationName;
    std::optional<Point> resolvedLocation;
    std::string deployNextToCharacter;
    std::optional<std::int32_t> creatureType;
    bool wizard = false;
    bool temporary = false;
    std::optional<std::int32_t> initialHealth;
    std::optional<std::int32_t> initialMana;
    bool initialManaFromTypo = false;
    std::optional<std::int32_t> initialPoison;
    std::string rank;
    std::optional<std::int32_t> aggression;
    bool guard = false;
    std::optional<std::int32_t> wanderMode;
    std::optional<std::int32_t> wanderRange;
    std::optional<std::int32_t> wanderDistance;
    std::optional<std::int32_t> wanderDelay;
    std::string equipment;
    std::vector<std::int32_t> artefacts;
    std::optional<std::int32_t> deployedArtefact;
    bool keyCharacter = false;
    bool illusion = false;
    bool undead = false;
    std::optional<std::int32_t> invisibilityTicks;
    std::optional<std::int32_t> ironSkinTicks;
    std::optional<std::int32_t> hasteTicks;
    std::optional<std::int32_t> bloodlustTicks;
    std::optional<std::int32_t> levitationTicks;
    std::optional<std::int32_t> gorgonStareTicks;
    std::optional<std::int32_t> earthBindTicks;
    std::optional<std::int32_t> maxSpeed;
    bool manaBoost = false;
    std::optional<std::int32_t> unsummonDuration;
    std::string promotion;
    bool deployNextToArtefact = false;
    std::optional<std::int32_t> deployNextToArtefactId;
    std::optional<std::int32_t> rating;
    std::optional<bool> canCastOnAllies;
    std::string safeArmy;
    std::optional<bool> safeRoute;
};

struct ScenarioDialogueAction {
    std::string speakingCharacter;
    std::string speakerName;
    std::string speech;
    std::string portrait;
    std::optional<std::int32_t> scrollType;
    bool illuminate = false;
    bool dontScrollBack = false;
    bool disembodied = false;
    std::string sound;
    std::string locationName;
    std::optional<Point> resolvedLocation;
    bool hermesAtCharacter = false;
    bool hermesWait = false;
    bool interrupt = false;
    std::string speechArtefact;
    std::string tutorialCommand;
    std::optional<std::int32_t> tutorialSpell;
    std::optional<std::int32_t> tutorialSelected;
};

struct ScenarioTrapAction {
    std::string trapTarget;
    std::string trapTargetCharacter;
    std::string trapTargetLocation;
    std::optional<Point> resolvedTargetLocation;
    std::string sourceLocation;
    std::optional<Point> resolvedSourceLocation;
    std::optional<std::int32_t> trapSpell;
    std::string terrainEvent;
    std::optional<std::int32_t> createdTerrain;
    std::optional<std::int32_t> poisonCharacter;
    std::string sound;
    bool centre = false;
    std::string triggeringCharacter;
    std::string promotion;
    bool change = false;
    std::string changedLocation;

    Pe32TrapTarget pe32Target() const noexcept { return pe32TrapParseTarget(trapTarget); }
    Pe32TrapTerrainEvent pe32TerrainEvent() const noexcept {
        return pe32TrapParseTerrainEvent(terrainEvent);
    }
    Pe32TrapPromotion pe32Promotion() const noexcept { return pe32TrapParsePromotion(promotion); }
    Pe32TrapSpellDispatch pe32SpellDispatch() const noexcept {
        return trapSpell ? pe32TrapClassifySpell(*trapSpell) : Pe32TrapSpellDispatch::None;
    }
};

struct ScenarioCommandAction {
    std::string commandCharacter;
    std::string destinationType;
    std::string destinationLocation;
    std::optional<Point> resolvedDestination;
    std::string destinationCharacter;
    std::string targetCharacter;
    std::optional<std::int32_t> spellToCast;
    std::string spellTarget;
    bool manaBoost = false;
    bool dropArtefact = false;
    bool giveArtefact = false;
    std::optional<std::int32_t> rating;
    std::optional<std::int32_t> commandArtefact;
    std::optional<std::int32_t> destinationArtefact;
    std::optional<std::int32_t> rangeToArtefact;
    std::optional<std::int32_t> threshold;
    std::optional<bool> interrupt;
    std::optional<bool> safeRoute;
};

struct ScenarioDiplomacyAction {
    std::string diplomacyArmy;
    std::string diplomacyCharacter;
    std::string newArmy;
    std::string firstArmy;
    std::string secondArmy;
    std::string friendlyArmy;
    std::string hostileArmy;
    std::optional<bool> hostile;
    std::string viewArmy;
    std::optional<bool> canView;
};

struct ScenarioExperienceAction {
    std::string character;
    std::int32_t points = 0;
    std::string text;
    std::string experienceType;
    std::optional<std::int32_t> itemGained;
};

struct ScenarioPortalAction {
    std::string portalPosition;
    std::string portalLocation;
    std::string portalCharacter;
    std::string dependentCharacter;
    std::string dependentCharacterStatus;
    std::optional<std::int32_t> portalArtefact;
    std::optional<Point> resolvedLocation;
    std::optional<std::int32_t> countdown;
    std::optional<std::int32_t> rangeFromCharacter;
    std::string sound;
    std::optional<std::int32_t> soundDelay;
};

struct ScenarioFlagAction {
    std::int32_t flagId = 0;
    bool value = false;
    std::optional<std::int32_t> clearedFlagId;
    std::optional<std::int32_t> setFlagId;
};

struct ScenarioGateAction {};

using ScenarioActionPayload = std::variant<
    ScenarioGateAction,
    ScenarioDialogueAction,
    ScenarioDeploymentAction,
    ScenarioTrapAction,
    ScenarioCommandAction,
    ScenarioDiplomacyAction,
    ScenarioExperienceAction,
    ScenarioPortalAction,
    ScenarioFlagAction>;

struct ScenarioAction {
    std::uint32_t eventId = 0;
    std::uint64_t tick = 0;
    assets::ScenarioEventType type = assets::ScenarioEventType::none;
    ScenarioActionPayload payload = ScenarioGateAction{};
};

struct ScenarioRunnerConfig {
    std::int32_t difficulty = 1; // 0 = Easy/Tutorial, 1 = Normal, 2 = Hard, 3 = Very Hard
    bool autoCompleteDialogue = true;
    bool strictAreaZ = false;
    std::uint32_t maxActionsPerTick = 256;
};

struct ScenarioEventSlotSnapshot {
    std::uint32_t actionsExecuted = 0;
    std::int32_t prePauseRemaining = -1;
    std::int32_t postPauseRemaining = 0;
    bool completed = false;
};

struct ScenarioDiplomacySnapshot {
    std::vector<std::string> armyNames;
    std::vector<std::int32_t> controlCodes;
    std::vector<std::vector<assets::ArmyRelation>> matrix;
    std::vector<std::vector<std::uint8_t>> visionMatrix;
};

struct ScenarioRunnerSnapshot {
    std::uint64_t elapsedTicks = 0;
    ScenarioRunnerConfig config;
    std::vector<ScenarioEventSlotSnapshot> slots;
    std::vector<std::int32_t> activeFlags;
    std::optional<std::uint32_t> pendingDialogueEventId;
    std::optional<std::size_t> pendingDialogueSlot;
    ScenarioDiplomacySnapshot diplomacy;
    std::vector<ScenarioExperienceAction> awardedExperience;
    std::int64_t totalExperiencePoints = 0;
    std::vector<ScenarioPortalAction> openedPortals;
    std::vector<std::int32_t> gainedItems;
};

Bytes encodeScenarioRunnerSnapshot(const ScenarioRunnerSnapshot& snapshot);
ScenarioRunnerSnapshot decodeScenarioRunnerSnapshot(const Bytes& bytes);

// Exact Chaos.exe 0x005606f0 ScriptManager::PostLoadInit character roster entry (0x006f37f8).
struct ScenarioScriptRosterEntry {
    std::string name;
    bool temporary = false; // DEPLOYMENT.Temporary (+0x2ec -> roster +0x38)
};

// Maximum ChangedLocation baseline tile IDs cached by Chaos.exe 0x00560a40 (local_1c < 100).
inline constexpr std::size_t kPe32MaxChangedLocationTiles = 100u;

// Exact Chaos.exe 0x0056c060 ScriptManager::OnInterfaceCommand result.
struct ScenarioInterfaceCommandResult {
    std::optional<std::uint32_t> dismissedDialogueEventId;
    std::vector<ScenarioAction> triggeredActions;
};

// Exact Chaos.exe 0x0056c7a0 ScriptManager::CheckCorneliusExit result.
struct ScenarioExitGateResult {
    bool canExit = true;
    std::string defeatReason;
    std::vector<std::uint32_t> triggeredEventIds;
    std::vector<std::uint32_t> consumedEventIds;
};

// Exact Chaos.exe 0x00568100 EventManager::ProcessTriggerType10 dialogue-chain result.
struct ScenarioDialogueChainResult {
    bool keepDialogueBoxOpen = false;
    std::vector<ScenarioAction> chainedActions;
    std::vector<std::uint32_t> skippedEventIds;
};

class ScenarioRunner {
public:
    ScenarioRunner(assets::ScenarioScript script,
                   ScenarioAreaIndex areas = {},
                   ScenarioDiplomacyState diplomacy = {},
                   ScenarioRunnerConfig config = {});

    std::vector<ScenarioAction> step(const ScenarioWorldView& world);

    // Exact Chaos.exe 0x00440a50 Brain 0 TaskKind 5 (triggerClass = 4):
    // polls repeatable COMMAND events for idle actors on every simulation tick
    // without the 0x005651fd tick % 20 == 0 preemption cadence gate.
    std::vector<ScenarioAction> pollBrainCommandEvents(
        const ScenarioWorldView& world,
        const std::function<bool(std::string_view)>& isActorIdle);

    // Exact Chaos.exe 0x0056c060 ScriptManager::OnInterfaceCommand(cmd, arg1, arg2):
    // auto-completes a matching active tutorial DIALOGUE using the 0x0056c188
    // per-command argument gate, recomputes hasTutorialWatch_, and transiently
    // evaluates idle InterfaceCommand events (0x00564e90 class 9).
    ScenarioInterfaceCommandResult handleInterfaceCommand(
        std::string_view commandName,
        std::optional<std::int32_t> spellId,
        std::optional<std::int32_t> creatureType,
        const ScenarioWorldView& world);

    // Exact Chaos.exe 0x00564feb..0x00565147 DispatchTrigger classes 6 (PICKED_UP)
    // and 7 (USED): increments per-event counter (event+0x24) for matching
    // DependentArtefact + optional PossessingArmy and evaluates CheckEventConditions.
    std::vector<ScenarioAction> handleArtefactEvent(
        simulation::Pe32EvtTriggerClass triggerClass,
        std::int32_t artefactId,
        std::string_view armyName,
        const ScenarioWorldView& world);

    // Exact Chaos.exe 0x0056c7a0 ScriptManager::CheckCorneliusExit():
    // scans valid IDLE DIALOGUE events with DependentCharacter == playerName,
    // DependentCharacterStatus == EXITED_FROM_BATTLE, and SpeakingCharacter == playerName;
    // evaluates CheckEventConditions (with player EXITED_FROM_BATTLE in world),
    // marks each matching event COMPLETED (state=2), and blocks exit / sets defeat
    // with concatenated Speech if any triggers.
    ScenarioExitGateResult evaluatePlayerExitGate(const ScenarioWorldView& world,
                                                  std::string_view playerName = "Cornelius");

    // Completes a dialogue event paused waiting for player acknowledgment
    // when config.autoCompleteDialogue == false.
    bool acknowledgeDialogue(std::uint32_t eventId);
    std::optional<std::uint32_t> pendingDialogueEventId() const { return pendingDialogueEventId_; }

    // Exact Chaos.exe 0x0056c1b0 ScriptManager::IsInterfaceCommandRestricted(cmd, arg1, arg2):
    // returns true iff an active tutorial DIALOGUE (type==2, state==1, TutorialCommand!=0)
    // blocks the requested command/argument combination via jump table 0x0056c268.
    bool isInterfaceCommandRestricted(std::string_view commandName,
                                      std::optional<std::int32_t> spellId = std::nullopt,
                                      std::optional<std::int32_t> creatureType = std::nullopt) const;

    // Exact Chaos.exe 0x00568100 EventManager::ProcessTriggerType10():
    // invoked after completing a dialogue event (0x005681f0 -> 0x00568266) to chain
    // the next idle DIALOGUE event passing CheckEventConditions (or skip zero-PrePause
    // chained dialogues when skipDialogueChain == true).
    ScenarioDialogueChainResult processDialogueChain(const ScenarioWorldView& world,
                                                     bool skipDialogueChain = false);

    void setFlag(std::int32_t flagId, bool value);
    bool hasFlag(std::int32_t flagId) const;

    // Exact Chaos.exe 0x005606f0 / 0x00564a40 PostLoadInit queries.
    const std::vector<ScenarioScriptRosterEntry>& scriptRoster() const { return scriptRoster_; }
    bool isScriptRosterCharacter(std::string_view name) const;
    bool isTemporaryCharacter(std::string_view name) const;
    bool hasPendingCommandForCharacter(std::string_view name) const;
    // Exact Chaos.exe 0x0056c290..0x0056c34d ScriptManager::OnActorDeath(actor):
    // true if an uncompleted, difficulty-allowed, dependency-ready PORTAL event
    // with PortalCharacter == actorName is waiting on actorName's death so the
    // Death Portal transitions them to EXITED_FROM_BATTLE before KeyCharacter defeat.
    bool hasPendingDeathPortalFor(std::string_view actorName) const;
    // INTENTIONAL NATIVE FIX (RBF-15, see docs/retail-bug-fixes.md):
    // True if any valid event in the scenario references actorName with
    // EXITED_FROM_BATTLE (e.g. Ariadne GreekScript3, Camulos CelticScript1,
    // Medea GreekScript8/11, Mordred MedievalScript4/9), identifying an escaping
    // boss who should vanish upright through their Death Portal rather than die.
    bool hasExitedEventFor(std::string_view actorName) const;
    bool hasTutorialWatch() const { return hasTutorialWatch_; }
    std::vector<std::string> changedLocationNames() const;
    std::vector<std::string> keyDeploymentCharacters() const;
    void lockArmyAlliance(std::string_view armyA, std::string_view armyB, bool locked = true);

    std::uint64_t elapsedTicks() const { return elapsedTicks_; }
    const assets::ScenarioScript& script() const { return script_; }
    std::size_t eventCount() const { return script_.events.size(); }
    std::size_t completedEventCount() const;
    bool isCompleted(std::uint32_t eventId) const;
    std::uint32_t actionsExecuted(std::uint32_t eventId) const;

    const ScenarioDiplomacyState& diplomacy() const { return diplomacy_; }
    const ScenarioAreaIndex& areas() const { return areas_; }
    const std::vector<ScenarioExperienceAction>& awardedExperience() const {
        return awardedExperience_;
    }
    std::int64_t totalExperiencePoints() const { return totalExperiencePoints_; }
    const std::vector<ScenarioPortalAction>& openedPortals() const { return openedPortals_; }
    const std::vector<std::int32_t>& gainedItems() const { return gainedItems_; }
    const ScenarioRunnerConfig& config() const { return config_; }

    ScenarioRunnerSnapshot snapshot() const;
    void restore(const ScenarioRunnerSnapshot& snapshot);
    Bytes exportSnapshot() const;
    void importSnapshot(const Bytes& bytes);

private:
    struct EventSlotState {
        std::uint32_t actionsExecuted = 0;
        std::int32_t prePauseRemaining = -1; // -1 = not armed yet
        std::int32_t postPauseRemaining = 0;
        bool completed = false;
        std::int32_t artefactTriggerCount = 0; // Exact Chaos.exe event+0x24
    };

    struct TriggerMatch {
        bool satisfied = false;
        const ScenarioActorState* activeActor = nullptr;
    };

    bool dependenciesSatisfied(const assets::ScenarioEvent& ev) const;
    void recomputeTutorialWatch();
    bool evaluateBasicEventGates(const assets::ScenarioEvent& ev,
                                 const ScenarioWorldView& world,
                                 std::uint64_t evalTick) const;
    bool evaluateInterfaceAndTutorialGates(const assets::ScenarioEvent& ev,
                                           const ScenarioWorldView& world) const;
    bool evaluateSpeakerStatusGate(const assets::ScenarioEvent& ev,
                                   const ScenarioWorldView& world) const;
    bool evaluateDependentCharacterGates(const assets::ScenarioEvent& ev,
                                         const ScenarioWorldView& world,
                                         const ScenarioActorState*& depActor) const;
    bool evaluateArtefactGates(const assets::ScenarioEvent& ev,
                               const ScenarioWorldView& world,
                               const ScenarioActorState* depActor) const;
    bool findSpatialTriggerActor(const assets::ScenarioEvent& ev,
                                 const ScenarioWorldView& world,
                                 const ScenarioActorState*& activeActor) const;
    TriggerMatch evaluateConditions(const assets::ScenarioEvent& ev,
                                    const ScenarioWorldView& world,
                                    bool bypassCommandCadence = false,
                                    std::optional<std::uint64_t> overrideTick = std::nullopt) const;
    ScenarioDialogueAction buildDialogueAction(const assets::ScenarioEvent& ev,
                                               const ScenarioWorldView& world) const;
    ScenarioDeploymentAction buildDeploymentAction(const assets::ScenarioEvent& ev,
                                                   const ScenarioWorldView& world) const;
    ScenarioTrapAction buildTrapAction(const assets::ScenarioEvent& ev,
                                       const ScenarioWorldView& world,
                                       const ScenarioActorState* activeActor) const;
    ScenarioCommandAction buildCommandAction(const assets::ScenarioEvent& ev,
                                             const ScenarioWorldView& world) const;
    ScenarioDiplomacyAction executeDiplomacyAction(const assets::ScenarioEvent& ev);
    ScenarioExperienceAction executeExperienceAction(const assets::ScenarioEvent& ev);
    ScenarioPortalAction executePortalAction(const assets::ScenarioEvent& ev,
                                             const ScenarioWorldView& world);
    ScenarioFlagAction executeFlagAction(const assets::ScenarioEvent& ev);
    ScenarioAction fireEvent(std::size_t slotIndex,
                             const assets::ScenarioEvent& ev,
                             const ScenarioWorldView& world,
                             const ScenarioActorState* activeActor);
    std::optional<Point> resolveLocationOrActor(const std::optional<std::string>& locationName,
                                                const std::optional<std::string>& actorName,
                                                const ScenarioWorldView& world) const;

    assets::ScenarioScript script_;
    ScenarioAreaIndex areas_;
    ScenarioDiplomacyState diplomacy_;
    ScenarioRunnerConfig config_;
    std::set<std::string> deployedRosterLower_;
    std::vector<ScenarioScriptRosterEntry> scriptRoster_;
    std::map<std::string, std::size_t> scriptRosterIndexByLower_;
    bool hasTutorialWatch_ = false;
    std::vector<EventSlotState> slots_;
    std::uint64_t elapsedTicks_ = 0;
    std::array<std::uint8_t, simulation::kPe32EvtFlagArraySize> flagTable_{};
    std::optional<std::uint32_t> pendingDialogueEventId_;
    std::optional<std::size_t> pendingDialogueSlot_;
    std::vector<ScenarioExperienceAction> awardedExperience_;
    std::int64_t totalExperiencePoints_ = 0;
    std::vector<ScenarioPortalAction> openedPortals_;
    std::vector<std::int32_t> gainedItems_;
};

} // namespace mnm::game
