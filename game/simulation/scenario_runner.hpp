#pragma once
#include "pe32_evt_vm.hpp"
#include "scenario_actions.hpp"
#include "scenario_world_types.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace mnm::game {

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
        const std::function<bool(std::string_view)>& isActorIdle,
        const std::function<bool(const assets::ScenarioEvent&)>& isEventAllowed = {});

    // Per-actor query & commit hooks for Pe32DualOwnerBrain Kind 5 (0x00440a50):
    std::vector<std::size_t> readyBrainCommandEventIndices(
        const ScenarioWorldView& world,
        std::string_view actorName) const;
    std::optional<ScenarioAction> activateBrainCommandEvent(
        std::size_t eventIndex,
        const ScenarioWorldView& world);

    // Exact Chaos.exe oracle_observer.c g_auto_dismiss_dialogue timing:
    // advances auto-dismiss SpeechBox timers and immediately completes chained
    // zero-PrePause dialogues BEFORE Brain TaskKind 5 polls COMMAND events so
    // commands gated on a dialogue's completion (e.g. Greek R10 EVENT_2->3->4)
    // dispatch on the exact same tick as Wine.
    std::vector<ScenarioAction> advanceAutoDismissDialogues(const ScenarioWorldView& world);
    // Exact Chaos.exe 0x005121c0 -> 0x00564e90(1): evaluates idle zero-PrePause
    // TriggerLocation DIALOGUE events mid-tick right after creature movement and
    // before route scheduling so Hermes departures start on the same tick.
    std::vector<ScenarioAction> pollTriggerLocationDialogues(const ScenarioWorldView& world);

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

    // Exact Chaos.exe 0x00441ce3 / 0x00564c77 -> 0x00564d60: completes a deferred
    // active COMMAND event (state == 1) when its Kind-5 Brain task arrives or terminates.
    bool completeActiveCommand(std::uint32_t eventId, bool applyPostWait = true);
    // Exact Chaos.exe 0x00564bbf..0x00564c77 (EventManager::Update): clears any
    // active COMMAND event (state == 1, prePause == 0, postPause == 0) whose Brain
    // TaskKind 5 is absent (e.g. immediately after .sav load) by resetting state -> 0
    // without calling FinishEvent / decrementing remainingActions.
    bool resetOrphanActiveCommands(const std::set<std::uint32_t>& liveEventIds);
    // Exact Chaos.exe 0x00441e92..0x00441ece: when an interruptible COMMAND event's
    // actor dies or aborts before arrival while state == 1, reset the event to
    // state == 0 (pending) with its initial pauses restored and remainingActions intact.
    bool abortActiveCommand(std::uint32_t eventId);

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
    // True when any valid uncompleted COMMAND event for `name` is currently in
    // PE32 state == 1 (PrePause or activeCommand execution — NOT PostPause,
    // where PE32 ev->state == 0), matching Chaos.exe 0x00523484 / 0x005234da.
    bool hasActiveCommandEventForCharacter(std::string_view name) const;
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
    void replaceAreas(ScenarioAreaIndex areas) { areas_ = std::move(areas); }
    void seedActorPositions(const ScenarioWorldView& world);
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
        bool activeCommand = false;
        bool activeDialogue = false;
        std::int32_t artefactTriggerCount = 0; // Exact Chaos.exe event+0x24
        std::int32_t dialogueDismissRemaining = 0; // Auto-dismiss SpeechBox timer
    };
    bool dialogueAutoDismissedThisTick_ = false;
    bool brainPrePausePolledThisTick_ = false;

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
    bool autoDismissAdvancedThisTick_ = false;
    std::vector<ScenarioExperienceAction> awardedExperience_;
    std::int64_t totalExperiencePoints_ = 0;
    std::vector<ScenarioPortalAction> openedPortals_;
    std::vector<std::int32_t> gainedItems_;
    std::map<std::string, Point> lastActorPositions_;
};

} // namespace mnm::game
