#include "simulation/pe32_evt_vm.hpp"

#include <array>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
using namespace mnm::game::simulation;

void require(bool cond, const char* msg) {
    if (!cond)
        throw std::runtime_error(msg);
}

void testEnumParsersAndConstants() {
    require(kPe32EvtStructStride == 1148u, "EVT struct stride is 0x47c (1148)");
    require(kPe32EvtFlagArraySize == 60u, "EVT flag array has 60 slots");
    require(kPe32EvtMaxDependencySlots == 5u, "EVT max dependency slots is 5");

    require(pe32EvtParseEventType("NULL") == Pe32EvtEventType::Null, "parse NULL");
    require(pe32EvtParseEventType(" command ") == Pe32EvtEventType::Command, "parse COMMAND");
    require(pe32EvtParseEventType("DIALOGUE") == Pe32EvtEventType::Dialogue, "parse DIALOGUE");
    require(pe32EvtParseEventType("DEPLOYMENT") == Pe32EvtEventType::Deployment, "parse DEPLOYMENT");
    require(pe32EvtParseEventType("PORTAL") == Pe32EvtEventType::Portal, "parse PORTAL");
    require(pe32EvtParseEventType("TRAP") == Pe32EvtEventType::Trap, "parse TRAP");
    require(pe32EvtParseEventType("DIPLOMACY") == Pe32EvtEventType::Diplomacy, "parse DIPLOMACY");
    require(pe32EvtParseEventType("EXPERIENCE") == Pe32EvtEventType::Experience, "parse EXPERIENCE");
    require(pe32EvtParseEventType("FLAG") == Pe32EvtEventType::Flag, "parse FLAG");
    require(!pe32EvtParseEventType("False").has_value(), "False is not an EventType");
    require(static_cast<std::uint8_t>(Pe32EvtEventType::UnusedGap) == 7u, "slot 7 gap");
    require(static_cast<std::uint8_t>(Pe32EvtEventType::Experience) == 8u, "EXPERIENCE is slot 8");
    require(static_cast<std::uint8_t>(Pe32EvtEventType::Flag) == 9u, "FLAG is slot 9");

    require(pe32EvtParseDependentCharStatus("NULL") == Pe32EvtDependentCharStatus::Null, "char NULL");
    require(pe32EvtParseDependentCharStatus("ALIVE_IN_BATTLE") == Pe32EvtDependentCharStatus::AliveInBattle,
            "char ALIVE_IN_BATTLE");
    require(pe32EvtParseDependentCharStatus("DEAD_IN_BATTLE") == Pe32EvtDependentCharStatus::DeadInBattle,
            "char DEAD_IN_BATTLE");
    require(pe32EvtParseDependentCharStatus("ALIVE_IN_CAMPAIGN") == Pe32EvtDependentCharStatus::AliveInCampaign,
            "char ALIVE_IN_CAMPAIGN");
    require(pe32EvtParseDependentCharStatus("EXITED_FROM_BATTLE") == Pe32EvtDependentCharStatus::ExitedFromBattle,
            "char EXITED_FROM_BATTLE");
    require(pe32EvtParseDependentCharStatus("DEAD_IN_CAMPAIGN") == Pe32EvtDependentCharStatus::DeadInCampaign,
            "char DEAD_IN_CAMPAIGN");
    require(pe32EvtParseDependentCharStatus("DEPLOYED_IN_BATTLE") == Pe32EvtDependentCharStatus::DeployedInBattle,
            "char DEPLOYED_IN_BATTLE");
    require(pe32EvtParseDependentCharStatus("NOT_ALIVE_IN_BATTLE") == Pe32EvtDependentCharStatus::NotAliveInBattle,
            "char NOT_ALIVE_IN_BATTLE");
    require(!pe32EvtParseDependentCharStatus("ALIVE_IN BATTLE").has_value(),
            "shipped typo ALIVE_IN BATTLE does not match raw enum");

    require(pe32EvtParseDependentArtefactStatus("NULL") == Pe32EvtDependentArtefactStatus::Null, "art NULL");
    require(pe32EvtParseDependentArtefactStatus("EXISTS") == Pe32EvtDependentArtefactStatus::Exists, "art EXISTS");
    require(pe32EvtParseDependentArtefactStatus("POSSESSED") == Pe32EvtDependentArtefactStatus::Possessed,
            "art POSSESSED");
    require(pe32EvtParseDependentArtefactStatus("NOT") == Pe32EvtDependentArtefactStatus::Not, "art NOT");
    require(pe32EvtParseDependentArtefactStatus("AT_LOCATION") == Pe32EvtDependentArtefactStatus::AtLocation,
            "art AT_LOCATION");
    require(pe32EvtParseDependentArtefactStatus("USED") == Pe32EvtDependentArtefactStatus::Used, "art USED");
    require(pe32EvtParseDependentArtefactStatus("PICKED_UP") == Pe32EvtDependentArtefactStatus::PickedUp,
            "art PICKED_UP");

    require(pe32EvtParseInterfaceCommand("NULL") == Pe32EvtInterfaceCommand::Null, "cmd NULL");
    require(pe32EvtParseInterfaceCommand("SPELL_SELECTED") == Pe32EvtInterfaceCommand::SpellSelected,
            "cmd SPELL_SELECTED");
    require(pe32EvtParseInterfaceCommand("SPELL_CAST") == Pe32EvtInterfaceCommand::SpellCast, "cmd SPELL_CAST");
    require(pe32EvtParseInterfaceCommand("CREATURE_SELECTED") == Pe32EvtInterfaceCommand::CreatureSelected,
            "cmd CREATURE_SELECTED");
    require(pe32EvtParseInterfaceCommand("MOVEMENT_ORDER") == Pe32EvtInterfaceCommand::MovementOrder,
            "cmd MOVEMENT_ORDER");
    require(pe32EvtParseInterfaceCommand("FLYING_ORDER") == Pe32EvtInterfaceCommand::FlyingOrder,
            "cmd FLYING_ORDER");
    require(pe32EvtParseInterfaceCommand("ATTACK_ORDER") == Pe32EvtInterfaceCommand::AttackOrder,
            "cmd ATTACK_ORDER");
    require(pe32EvtParseInterfaceCommand("DRAG_SELECTION") == Pe32EvtInterfaceCommand::DragSelection,
            "cmd DRAG_SELECTION");
    require(pe32EvtParseInterfaceCommand("ROOF_REMOVAL") == Pe32EvtInterfaceCommand::RoofRemoval,
            "cmd ROOF_REMOVAL");
    require(pe32EvtParseInterfaceCommand("MAP_ROTATED") == Pe32EvtInterfaceCommand::MapRotated, "cmd MAP_ROTATED");
}

void testTimeWindowAndDependencies() {
    require(pe32EvtTimeWindowAllows(0, 0, 0), "0/0 unconstrained");
    require(!pe32EvtTimeWindowAllows(99, 100, 200), "tick < timeElapsed fails");
    require(pe32EvtTimeWindowAllows(100, 100, 200), "tick == timeElapsed passes");
    require(pe32EvtTimeWindowAllows(200, 100, 200), "tick == timeLimit passes");
    require(!pe32EvtTimeWindowAllows(201, 100, 200), "tick > timeLimit fails");
    require(pe32EvtTimeWindowAllows(9999, 100, 0), "timeLimit == 0 unconstrained");

    const std::vector<Pe32EvtState> mixed{Pe32EvtState::Completed, Pe32EvtState::Idle};
    const std::vector<Pe32EvtState> allDone{Pe32EvtState::Completed, Pe32EvtState::Completed};
    const std::vector<Pe32EvtState> noneDone{Pe32EvtState::Idle, Pe32EvtState::PostPause};

    require(pe32EvtDependencyGroupAllows({}, true, true), "empty deps always allow");
    require(!pe32EvtDependencyGroupAllows(mixed, true, true), "Complete AND rejects mixed");
    require(pe32EvtDependencyGroupAllows(mixed, true, false), "Complete OR accepts mixed");
    require(pe32EvtDependencyGroupAllows(allDone, true, true), "Complete AND accepts allDone");
    require(!pe32EvtDependencyGroupAllows(noneDone, true, false), "Complete OR rejects noneDone");

    require(!pe32EvtDependencyGroupAllows(mixed, false, true), "InComplete AND rejects mixed");
    require(pe32EvtDependencyGroupAllows(mixed, false, false), "InComplete OR accepts mixed");
    require(pe32EvtDependencyGroupAllows(noneDone, false, true), "InComplete AND accepts noneDone");
    require(!pe32EvtDependencyGroupAllows(allDone, false, false), "InComplete OR rejects allDone");
}

void testDifficultyFlagsPrePauseAndCompletion() {
    require(pe32EvtDifficultyAllows(0, -1, -1), "difficulty -1/-1 unconstrained");
    require(!pe32EvtDifficultyAllows(0, 1, 2), "below minDifficulty rejected");
    require(pe32EvtDifficultyAllows(1, 1, 2), "at minDifficulty allowed");
    require(pe32EvtDifficultyAllows(2, 1, 2), "at maxDifficulty allowed");
    require(!pe32EvtDifficultyAllows(3, 1, 2), "above maxDifficulty rejected");

    // 60-slot flag table bounds & ClearFlag-before-SetFlag ordering (0x00566def..0x00566e1b)
    std::array<std::uint8_t, kPe32EvtFlagArraySize> flags{};
    require(pe32EvtFlagIndexValid(0) && pe32EvtFlagIndexValid(59), "0..59 valid");
    require(!pe32EvtFlagIndexValid(-1) && !pe32EvtFlagIndexValid(60), "-1 and 60 invalid");

    // Same index: ClearFlag runs first, then SetFlag wins -> flag stays 1
    flags[7] = 1u;
    const auto r1 = pe32EvtExecuteFlagAction(flags, 7, 7);
    require(r1.clearedIndex == 7 && r1.setIndex == 7 && flags[7] == 1u,
            "ClearFlag runs before SetFlag so SetFlag wins on same index");

    // Distinct indices: both clear and set take effect in one FLAG event
    const auto r2 = pe32EvtExecuteFlagAction(flags, 7, 59);
    require(r2.clearedIndex == 7 && r2.setIndex == 59 && flags[7] == 0u && flags[59] == 1u,
            "Distinct ClearFlag and SetFlag both apply");

    // Out-of-range indices are silently ignored
    const auto r3 = pe32EvtExecuteFlagAction(flags, -1, 60);
    require(!r3.clearedIndex.has_value() && !r3.setIndex.has_value() && flags[59] == 1u,
            "Out-of-range flag indices are no-ops");

    // FlagSet / FlagClear gates
    require(pe32EvtFlagGatesAllow(flags, 59, 7), "flagSet=59(1) & flagClear=7(0) pass");
    require(!pe32EvtFlagGatesAllow(flags, 7, -1), "flagSet=7(0) fails");
    require(!pe32EvtFlagGatesAllow(flags, -1, 59), "flagClear=59(1) fails");
    require(!pe32EvtFlagGatesAllow(flags, 60, -1), "out-of-range flagSet fails safely");

    // PrePause bypass on COMMAND (0x00566d80..0x00566da5)
    require(!pe32EvtShouldEnterPrePause(Pe32EvtEventType::Command, 50),
            "COMMAND bypasses PrePause");
    require(pe32EvtShouldEnterPrePause(Pe32EvtEventType::Dialogue, 50),
            "DIALOGUE enters PrePause");
    require(pe32EvtShouldEnterPrePause(Pe32EvtEventType::Trap, 1), "TRAP enters PrePause");
    require(!pe32EvtShouldEnterPrePause(Pe32EvtEventType::Trap, 0), "PrePause=0 does not pause");

    // CompleteEvent transitions (0x00564d60..0x00564e89)
    const auto tPost = pe32EvtCompleteEventTransition(1, 5, 0);
    require(tPost.nextState == Pe32EvtState::PostPause &&
                static_cast<int>(tPost.nextState) == 1 &&
                tPost.nextRemainingActions == 1 && !tPost.reloadTimers,
            "PostPause defers completion into state 1 (0x00564e82)");
    const auto tSound = pe32EvtCompleteEventTransition(2, 0, 3);
    require(tSound.nextState == Pe32EvtState::PostPause && tSound.nextRemainingActions == 2,
            "SoundDelay defers completion into state 3");
    const auto tInf = pe32EvtCompleteEventTransition(-1, 0, 0);
    require(tInf.nextState == Pe32EvtState::Idle && tInf.nextRemainingActions == -1 && tInf.reloadTimers,
            "remainingActions == -1 infinite repeat resets to Idle and reloads timers");
    const auto tZero = pe32EvtCompleteEventTransition(0, 0, 0);
    require(tZero.nextState == Pe32EvtState::Completed && tZero.nextRemainingActions == 0,
            "remainingActions == 0 completes immediately");
    const auto tOne = pe32EvtCompleteEventTransition(1, 0, 0);
    require(tOne.nextState == Pe32EvtState::Completed && tOne.nextRemainingActions == 0,
            "remainingActions == 1 decrements to 0 -> Completed");
    const auto tTwo = pe32EvtCompleteEventTransition(2, 0, 0);
    require(tTwo.nextState == Pe32EvtState::Idle && tTwo.nextRemainingActions == 1 && tTwo.reloadTimers,
            "remainingActions == 2 decrements to 1 -> Idle + reloadTimers");
}

void testHermesDeparture() {
    Pe32EvtHermesCaps hermesCaps{};
    hermesCaps.width = 1;
    hermesCaps.height = 2;
    hermesCaps.canFly = true;
    hermesCaps.moveCategory = 0;

    // Non-Hermes speaker or HermesWait == true must not depart (0x00568330..0x00568376)
    require(!pe32EvtEvaluateHermesDeparture("Cornelius", false, 10, 12, 6, hermesCaps, {}).shouldDepart,
            "Non-Hermes speaker must not trigger Hermes departure");
    require(!pe32EvtEvaluateHermesDeparture("Hermes", true, 10, 12, 6, hermesCaps, {}).shouldDepart,
            "HermesWait == true must suppress Hermes departure");

    // No neighbor regions -> straight up to (hermesX, hermesY, mapZ - 1) (0x005683ac..0x005683cc)
    const auto straightUp = pe32EvtEvaluateHermesDeparture("Hermes", false, 10, 12, 6, hermesCaps, {});
    require(straightUp.shouldDepart && !straightUp.usedNeighborRegion &&
                straightUp.destinationX == 10 && straightUp.destinationY == 12 &&
                straightUp.destinationZ == 5,
            "No region links falls back to straight up (x, y, mapZ - 1)");

    // Skip inactive link, skip link with targetParameter == 0 (+0x20c), pick first flying-admitted active target
    std::vector<Pe32EvtHermesRegionLink> links(3);
    links[0].cost = 0; // inactive
    links[0].targetRegionId = 1;
    links[0].targetX = 1;
    links[0].targetY = 1;
    links[0].targetParameter = 1u;

    links[1].cost = 10;
    links[1].targetRegionId = 2;
    links[1].clearance[3] = 1; // fly flag
    links[1].clearance[4] = 3; // fly clearance for width=1 (>= height=2)
    links[1].targetX = 20;
    links[1].targetY = 25;
    links[1].targetParameter = 0u; // inactive target node (+0x20c == 0) -> must skip

    links[2].cost = 12;
    links[2].targetRegionId = 3;
    links[2].clearance[3] = 1; // fly flag
    links[2].clearance[4] = 2; // fly clearance == height=2 -> admitted
    links[2].targetX = 33;
    links[2].targetY = 44;
    links[2].targetParameter = 1u;

    const auto viaFly = pe32EvtEvaluateHermesDeparture("Hermes", false, 10, 12, 6, hermesCaps, links);
    require(viaFly.shouldDepart && viaFly.usedNeighborRegion && viaFly.chosenRegionId == 3 &&
                viaFly.destinationX == 33 && viaFly.destinationY == 44 && viaFly.destinationZ == 5,
            "Hermes departs to first traversable active neighbor region at z = mapZ - 1");

    // moveCategory == 1 checks both upper (clearance[12+w] >= h) and lower (clearance[14+w] <= h) bounds
    Pe32EvtHermesCaps cat1Caps{1, 2, false, 1};
    std::vector<Pe32EvtHermesRegionLink> cat1Links(2);
    cat1Links[0].cost = 5;
    cat1Links[0].targetRegionId = 7;
    cat1Links[0].clearance[12] = 1;
    cat1Links[0].clearance[13] = 3; // >= 2
    cat1Links[0].clearance[15] = 3; // > 2 -> fails lower bound!
    cat1Links[0].targetX = 50;
    cat1Links[0].targetY = 50;
    cat1Links[0].targetParameter = 1u;

    cat1Links[1].cost = 5;
    cat1Links[1].targetRegionId = 8;
    cat1Links[1].clearance[12] = 1;
    cat1Links[1].clearance[13] = 2; // >= 2
    cat1Links[1].clearance[15] = 2; // <= 2 -> passes!
    cat1Links[1].targetX = 60;
    cat1Links[1].targetY = 61;
    cat1Links[1].targetParameter = 1u;

    const auto viaCat1 = pe32EvtEvaluateHermesDeparture("Hermes", false, 10, 12, 6, cat1Caps, cat1Links);
    require(viaCat1.shouldDepart && viaCat1.usedNeighborRegion && viaCat1.chosenRegionId == 8 &&
                viaCat1.destinationX == 60 && viaCat1.destinationY == 61 && viaCat1.destinationZ == 5,
            "moveCategory==1 enforces both upper and lower clearance bounds");

    // Links beyond the 18-slot cap (0x12) must not be inspected
    std::vector<Pe32EvtHermesRegionLink> overCap(20);
    overCap[18].cost = 5;
    overCap[18].targetRegionId = 99;
    overCap[18].clearance[0] = 1;
    overCap[18].clearance[1] = 5;
    overCap[18].targetX = 77;
    overCap[18].targetY = 88;
    overCap[18].targetParameter = 1u;
    const auto capped = pe32EvtEvaluateHermesDeparture("Hermes", false, 10, 12, 6, hermesCaps, overCap);
    require(capped.shouldDepart && !capped.usedNeighborRegion &&
                capped.destinationX == 10 && capped.destinationY == 12 && capped.destinationZ == 5,
            "Hermes departure scans at most 18 (0x12) neighbor region links");
}

} // namespace

int main() {
    testEnumParsersAndConstants();
    testTimeWindowAndDependencies();
    testDifficultyFlagsPrePauseAndCompletion();
    testHermesDeparture();
    std::cout << "pe32-evt-vm-test: all checks passed\n";
    return 0;
}
