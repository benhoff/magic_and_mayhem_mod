#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace mnm::game::simulation {

// Pure-native static PE32 EVT / Script*.CFG VM rules recovered from Chaos.exe (40209ca7).
// Authoritative reference: research/runtime/pe32-evt-script-vm.md and
// tools/verify-pe32-evt-vm.py.
//
// Scope boundary: static PE32 formula implementation only; does not claim live
// Wine/Win32 runtime observation (live_equivalence) or live_replacement.

inline constexpr std::size_t kPe32EvtStructStride = 0x47cu;      // 1148 bytes per event record
inline constexpr std::size_t kPe32EvtFlagArraySize = 60u;        // 0x3c bytes at 0x006f3808
inline constexpr std::size_t kPe32EvtMaxDependencySlots = 5u;    // Complete1..5 / InComplete1..5

// Exact Chaos.exe EventType enum (parser 0x0055aadd..0x0055aef2, ExecuteEvent 0x00566e24).
// Note slot 7 is an unassigned gap in parser, validator, and executor.
enum class Pe32EvtEventType : std::uint8_t {
    Null = 0,
    Command = 1,
    Dialogue = 2,
    Deployment = 3,
    Portal = 4,
    Trap = 5,
    Diplomacy = 6,
    UnusedGap = 7,
    Experience = 8,
    Flag = 9,
};

// Exact event lifecycle state at offset +0x008 (0x00564e82, 0x00566d9e).
// Both PrePause and PostPause/SoundDelay write state = 1 (Paused/Active) in Chaos.exe.
enum class Pe32EvtState : std::uint8_t {
    Idle = 0,
    PrePause = 1,
    PostPause = 1,
    Completed = 2,
};

// Exact DependentCharacterStatus enum at offset +0x0a8 (0x0055b8be..0x0055b9b4, 0x00566d08).
enum class Pe32EvtDependentCharStatus : std::uint8_t {
    Null = 0,
    AliveInBattle = 1,
    DeadInBattle = 2,
    AliveInCampaign = 3,
    ExitedFromBattle = 4,
    DeadInCampaign = 5,
    DeployedInBattle = 6,
    NotAliveInBattle = 7,
};

// Exact DependentArtefactStatus enum at offset +0x110/+0x13c (0x0055bea8..0x0055bf79, 0x00566d24).
enum class Pe32EvtDependentArtefactStatus : std::uint8_t {
    Null = 0,
    Exists = 1,
    Possessed = 2,
    Not = 3,
    AtLocation = 4,
    Used = 5,
    PickedUp = 6,
};

// Exact InterfaceCommand enum at offset +0x27c (0x0055d0c8..0x0055d21a, 0x00566d3c).
enum class Pe32EvtInterfaceCommand : std::uint8_t {
    Null = 0,
    SpellSelected = 1,
    SpellCast = 2,
    CreatureSelected = 3,
    MovementOrder = 4,
    FlyingOrder = 5,
    AttackOrder = 6,
    DragSelection = 7,
    RoofRemoval = 8,
    MapRotated = 9,
};

struct Pe32EvtFlagActionResult {
    std::optional<std::int32_t> clearedIndex;
    std::optional<std::int32_t> setIndex;
};

struct Pe32EvtCompletionTransition {
    Pe32EvtState nextState = Pe32EvtState::Completed;
    std::int32_t nextRemainingActions = 0;
    bool reloadTimers = false;
};

struct Pe32EvtPoint3D {
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t z = 0;

    constexpr bool operator==(const Pe32EvtPoint3D& other) const noexcept {
        return x == other.x && y == other.y && z == other.z;
    }
    constexpr bool operator!=(const Pe32EvtPoint3D& other) const noexcept {
        return !(*this == other);
    }
};

struct Pe32EvtActorDeathOutcome {
    bool suppressNormalDeath = false;       // returns 1 in 0x0056c290 (species 27 or EXITED_FROM_BATTLE)
    bool fireDeathEvents = true;            // invokes 0x00564e90(3, actor)
    Pe32EvtDependentCharStatus nextStatus = Pe32EvtDependentCharStatus::DeadInBattle;
    bool triggerMissionDefeat = false;      // sets 0x006dbc27 = 1 when status == DeadInBattle && keyCharacter
};

// Exact Chaos.exe 0x0056c290 species early-out (0x1b = 27 = Hermes).
inline constexpr std::int32_t kPe32EvtHermesSpeciesId = 27;

// Case-insensitive keyword parsers matching Chaos.exe script loader tables.
std::optional<Pe32EvtEventType> pe32EvtParseEventType(std::string_view token) noexcept;
std::optional<Pe32EvtDependentCharStatus> pe32EvtParseDependentCharStatus(std::string_view token) noexcept;
std::optional<Pe32EvtDependentArtefactStatus> pe32EvtParseDependentArtefactStatus(std::string_view token) noexcept;
std::optional<Pe32EvtInterfaceCommand> pe32EvtParseInterfaceCommand(std::string_view token) noexcept;

// Strict 60-slot flag table bounds check (cmp $0x3c at 0x00566df8 / 0x00566e0d).
constexpr bool pe32EvtFlagIndexValid(std::int32_t flagIdx) noexcept {
    return flagIdx >= 0 && static_cast<std::size_t>(flagIdx) < kPe32EvtFlagArraySize;
}

// 0x005654eb..0x00565515: Unsigned tick window check against g_gameTick (0x006c4830).
// Zero for timeElapsed or timeLimit means unconstrained.
bool pe32EvtTimeWindowAllows(std::uint64_t gameTick,
                             std::uint32_t timeElapsed = 0,
                             std::uint32_t timeLimit = 0) noexcept;

// 0x00565515..0x00565603: Complete1..5 / InComplete1..5 AND/OR group check.
// state == Pe32EvtState::Completed (2) is the exact PE32 completion predicate.
bool pe32EvtDependencyGroupAllows(const std::vector<Pe32EvtState>& depStates,
                                  bool requireCompleted,
                                  bool requireAll) noexcept;

// 0x00565603..0x00565629: Signed inclusive difficulty gate (-1 = unconstrained).
bool pe32EvtDifficultyAllows(std::int32_t difficulty,
                             std::int32_t minDifficulty = -1,
                             std::int32_t maxDifficulty = -1) noexcept;

// 0x00565629..0x00565655: Campaign flag gate on 60-byte table (-1 = unconstrained).
// Out-of-range non-(-1) indices fail safely without out-of-bounds memory access.
bool pe32EvtFlagGatesAllow(const std::array<std::uint8_t, kPe32EvtFlagArraySize>& flags,
                           std::int32_t flagSet = -1,
                           std::int32_t flagClear = -1) noexcept;

// 0x00566d80..0x00566da5: ExecuteEvent PrePause gate.
// EventType::Command (1) bypasses PrePause before the switch; all other event
// types enter PrePause when prePause > 0.
bool pe32EvtShouldEnterPrePause(Pe32EvtEventType eventType, std::int32_t prePause) noexcept;

// 0x00566def..0x00566e1b: Inline FLAG action.
// Clears clearFlag FIRST, then sets setFlag, strictly bounded to [0, 60).
// If both name the same valid index, SetFlag wins; out-of-range indices are no-ops.
Pe32EvtFlagActionResult pe32EvtExecuteFlagAction(
    std::array<std::uint8_t, kPe32EvtFlagArraySize>& flags,
    std::int32_t clearFlag = -1,
    std::int32_t setFlag = -1) noexcept;

// 0x00564d60..0x00564e89: CompleteEvent repeat, PostPause/SoundDelay, and finish transition.
//   1. If postPause > 0 || soundDelay > 0 -> PostPause (1), remainingActions unchanged.
//   2. If remainingActions == -1 -> Idle (0), -1, reloadTimers = true (infinite repeat).
//   3. If remainingActions == 0 -> Completed (2), 0.
//   4. Else decrement remainingActions: if > 0 -> Idle (0), reloadTimers = true; else Completed (2), 0.
Pe32EvtCompletionTransition pe32EvtCompleteEventTransition(std::int32_t remainingActions,
                                                           std::int32_t postPause = 0,
                                                           std::int32_t soundDelay = 0) noexcept;

// 0x00568290..0x00568599 (script.cpp): Post-dialogue Hermes fly-away / region-exit move.
// Called at 0x00568171 right after CompleteEvent (0x00564d60) when a dialogue completes.
// If speakerCharacterName == "Hermes" (0x005ed8dc) and hermesWait (+0x368) == false:
//   - Defaults destination to (hermesX, hermesY, mapZ - 1).
//   - Scans up to 18 (0x12) outgoing links of Hermes's current regional nav node (0x0053d7d0):
//     picks the first active link admitted by Hermes's capability clearances (ground +0x08,
//     flying +0x0b, moveCategory 1/2/3 at +0x14/+0x0e/+0x11) whose target region has
//     parameter (+0x20c) != 0, replacing (destX, destY) with (targetX, targetY) while keeping
//     destZ = mapZ - 1, then orders Creature::MoveTo (0x0050fae0).
inline constexpr std::size_t kPe32HermesMaxRegionLinks = 18u; // 0x12

struct Pe32EvtHermesRegionLink {
    std::int32_t cost = 0;                          // conn+0x00 (nonzero = active)
    std::int32_t targetRegionId = -1;               // conn+0x04
    std::array<std::int8_t, 20> clearance{};        // conn+0x08..+0x1b
    std::int32_t targetX = 0;                       // targetNode+0x04
    std::int32_t targetY = 0;                       // targetNode+0x08
    std::uint32_t targetParameter = 0;              // targetNode+0x20c (nonzero = active)
};

struct Pe32EvtHermesCaps {
    std::int32_t width = 1;         // CreatureDef+0x08 (1 or 2)
    std::int32_t height = 1;        // CreatureDef+0x0c
    bool canFly = true;             // Creature+0x104 != 0
    std::int32_t moveCategory = 0;  // CreatureDef+0x44 (0..3)
};

struct Pe32EvtHermesDepartureOutcome {
    bool shouldDepart = false;
    bool usedNeighborRegion = false;
    std::int32_t chosenRegionId = -1;
    std::int32_t destinationX = 0;
    std::int32_t destinationY = 0;
    std::int32_t destinationZ = 0;
};

Pe32EvtHermesDepartureOutcome pe32EvtEvaluateHermesDeparture(
    std::string_view speakerCharacterName,
    bool hermesWait,
    std::int32_t hermesX,
    std::int32_t hermesY,
    std::int32_t mapZ,
    const Pe32EvtHermesCaps& caps,
    const std::vector<Pe32EvtHermesRegionLink>& regionLinks) noexcept;

// 0x0056ba90..0x0056bbb0: ScriptManager::FindLocationCenter(name, &x, &y, &z).
// Toroidal XY midpoint: if x0 <= x1 -> (x0 + x1) / 2; if x0 > x1 (seam wrap) and
// mapWidth > 0 -> ((x0 + x1 + mapWidth) / 2) wrapped by subtracting mapWidth while >= mapWidth.
// Symmetric for Y with mapHeight. Z ALWAYS returns floor endpoint z0 (0x0056bba1: [ebp+0x8]).
Pe32EvtPoint3D pe32EvtFindLocationCenter(Pe32EvtPoint3D first,
                                         Pe32EvtPoint3D second,
                                         std::int32_t mapWidth = 0,
                                         std::int32_t mapHeight = 0) noexcept;

// 0x0056c060 (jump table 0x0056c188) & 0x00566928 (jump table 0x00566d3c):
// Per-command argument gate for InterfaceCommand / TutorialCommand:
//   - SpellSelected (1), SpellCast (2): expectedSpell == -1 || arg1Spell == expectedSpell
//   - CreatureSelected (3), MovementOrder (4), AttackOrder (6), DragSelection (7):
//       expectedCreature == -1 || arg2Creature == expectedCreature
//   - FlyingOrder (5), RoofRemoval (8), MapRotated (9): unconditional match (ignores args)
//   - Null (0): never matches
bool pe32EvtInterfaceCommandArgMatches(Pe32EvtInterfaceCommand cmd,
                                       std::int32_t expectedSpell = -1,
                                       std::int32_t expectedCreature = -1,
                                       std::int32_t arg1Spell = -1,
                                       std::int32_t arg2Creature = -1) noexcept;

// 0x0056c290..0x0056c3a7: ScriptManager::OnActorDeath(actor).
//   1. Species 27 (0x1b Hermes): suppresses normal death/sound and does not fail mission.
//   2. Already EXITED_FROM_BATTLE (4): preserves status 4, fires death events, suppresses
//      death sound/corpse and does not fail mission.
//   3. Otherwise transitions to DEAD_IN_BATTLE (2), fires death events, and triggers
//      mission defeat (0x006dbc27 = 1, "You let %s die.") if keyCharacter is true.
Pe32EvtActorDeathOutcome pe32EvtEvaluateActorDeath(std::int32_t speciesId,
                                                   Pe32EvtDependentCharStatus currentStatus,
                                                   bool keyCharacter) noexcept;

// 0x0056c7a0..0x0056c952: ScriptManager::CheckCorneliusExit() event selector.
// Matches valid IDLE (state==0) DIALOGUE (type==2) events where
// DependentCharacter == playerName ("Cornelius"),
// DependentCharacterStatus == EXITED_FROM_BATTLE (4), and
// SpeakingCharacter == playerName ("Cornelius").
bool pe32EvtIsCorneliusExitGateEvent(bool valid,
                                     Pe32EvtState state,
                                     Pe32EvtEventType eventType,
                                     std::string_view dependentCharacter,
                                     Pe32EvtDependentCharStatus dependentStatus,
                                     std::string_view speakingCharacter,
                                     std::string_view playerName = "Cornelius") noexcept;

} // namespace mnm::game::simulation
