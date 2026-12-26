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

    // 0x005672da..0x005673f4: HermesAtCharacter selects first traversable neighbor region
    // (including targetParameter == 0!) and adopts all three coordinates (targetX, targetY, targetZ).
    links[1].targetZ = 7;
    const auto atChar = pe32EvtResolveHermesAtCharacterTarget(12, 9, 6, hermesCaps, links);
    require(atChar.usedNeighborRegion && atChar.chosenRegionId == 2 &&
                atChar.targetX == 20 && atChar.targetY == 25 && atChar.targetZ == 7,
            "HermesAtCharacter adopts first traversable neighbor (x,y,z) even when targetParameter == 0");
    const auto atCharFallback = pe32EvtResolveHermesAtCharacterTarget(12, 9, 6, hermesCaps, {});
    require(!atCharFallback.usedNeighborRegion &&
                atCharFallback.targetX == 12 && atCharFallback.targetY == 9 &&
                atCharFallback.targetZ == 6,
            "HermesAtCharacter falls back to speaker cell when no neighbor link passes");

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

void testGroup1LocationCenterInterfaceCommandDeathAndExitGate() {
    // 1. 0x0056ba90 ScriptManager::FindLocationCenter: floor z0 & toroidal XY wrap.
    const auto nonWrapped = pe32EvtFindLocationCenter({10, 20, 4}, {14, 28, 8}, 80, 80);
    require(nonWrapped == Pe32EvtPoint3D{12, 24, 4},
            "0x0056ba90 non-wrapped center must average XY and return floor z0 (4, not 6)");
    const auto wrapped = pe32EvtFindLocationCenter({78, 76, 3}, {2, 6, 9}, 80, 80);
    // X: (78 + 2 + 80)/2 = 80 -> 80 - 80 = 0; Y: (76 + 6 + 80)/2 = 81 -> 81 - 80 = 1; Z = z0 = 3
    require(wrapped == Pe32EvtPoint3D{0, 1, 3},
            "0x0056ba90 toroidal seam wrap must fold (x0+x1+mapW)/2 mod mapW and keep z0");
    const auto wrappedNearEdge = pe32EvtFindLocationCenter({70, 50, 2}, {4, 10, 6}, 80, 80);
    // X: (70 + 4 + 80)/2 = 77 (< 80); Y: (50 + 10 + 80)/2 = 70 (< 80); Z = 2
    require(wrappedNearEdge == Pe32EvtPoint3D{77, 70, 2},
            "0x0056ba90 toroidal wrap below mapW stays at (x0+x1+mapW)/2");

    // 2. 0x0056c060 (0x0056c188) / 0x00566928 (0x00566d3c): per-command arg gate.
    require(!pe32EvtInterfaceCommandArgMatches(Pe32EvtInterfaceCommand::Null, -1, -1, 14, 14),
            "Null command never matches");
    // SpellSelected (1) & SpellCast (2) gate on arg1Spell ONLY (ignore expectedCreature/arg2)
    require(pe32EvtInterfaceCommandArgMatches(Pe32EvtInterfaceCommand::SpellSelected, 14, 99, 14, 0),
            "SpellSelected checks spell arg and ignores creature filter");
    require(!pe32EvtInterfaceCommandArgMatches(Pe32EvtInterfaceCommand::SpellCast, 14, -1, 71, 14),
            "SpellCast rejects mismatched spell even if creature matches");
    require(pe32EvtInterfaceCommandArgMatches(Pe32EvtInterfaceCommand::SpellSelected, -1, 14, 71, 0),
            "SpellSelected with expectedSpell==-1 matches any spell (CelticScript9 EVENT_19)");
    // CreatureSelected (3), MovementOrder (4), AttackOrder (6), DragSelection (7) gate on arg2Creature ONLY
    for (auto cmd : {Pe32EvtInterfaceCommand::CreatureSelected,
                     Pe32EvtInterfaceCommand::MovementOrder,
                     Pe32EvtInterfaceCommand::AttackOrder,
                     Pe32EvtInterfaceCommand::DragSelection}) {
        require(pe32EvtInterfaceCommandArgMatches(cmd, 99, 14, 0, 14),
                "Unit-order commands check creature arg and ignore spell filter");
        require(!pe32EvtInterfaceCommandArgMatches(cmd, -1, 14, 14, 10),
                "Unit-order commands reject mismatched creature");
        require(pe32EvtInterfaceCommandArgMatches(cmd, -1, -1, -1, -1),
                "Unit-order commands with expectedCreature==-1 match any");
    }
    // FlyingOrder (5), RoofRemoval (8), MapRotated (9) ignore both filters
    for (auto cmd : {Pe32EvtInterfaceCommand::FlyingOrder,
                     Pe32EvtInterfaceCommand::RoofRemoval,
                     Pe32EvtInterfaceCommand::MapRotated}) {
        require(pe32EvtInterfaceCommandArgMatches(cmd, 14, 14, 99, 99),
                "FlyingOrder/RoofRemoval/MapRotated ignore both arg filters");
    }

    // 3. 0x0056c290 ScriptManager::OnActorDeath.
    const auto hermesDeath = pe32EvtEvaluateActorDeath(
        kPe32EvtHermesSpeciesId, Pe32EvtDependentCharStatus::AliveInBattle, true);
    require(hermesDeath.suppressNormalDeath && !hermesDeath.fireDeathEvents &&
                !hermesDeath.triggerMissionDefeat,
            "Species 27 (Hermes) early-outs without failing mission");
    const auto exitedDeath = pe32EvtEvaluateActorDeath(
        0, Pe32EvtDependentCharStatus::ExitedFromBattle, true);
    require(exitedDeath.suppressNormalDeath && exitedDeath.fireDeathEvents &&
                exitedDeath.nextStatus == Pe32EvtDependentCharStatus::ExitedFromBattle &&
                !exitedDeath.triggerMissionDefeat,
            "EXITED_FROM_BATTLE actor preserves status 4 and never triggers defeat");
    const auto keyDeath = pe32EvtEvaluateActorDeath(
        0, Pe32EvtDependentCharStatus::AliveInBattle, true);
    require(!keyDeath.suppressNormalDeath && keyDeath.fireDeathEvents &&
                keyDeath.nextStatus == Pe32EvtDependentCharStatus::DeadInBattle &&
                keyDeath.triggerMissionDefeat,
            "KeyCharacter death transitions to DeadInBattle and triggers mission defeat");
    const auto normalDeath = pe32EvtEvaluateActorDeath(
        10, Pe32EvtDependentCharStatus::AliveInBattle, false);
    require(!normalDeath.suppressNormalDeath && normalDeath.fireDeathEvents &&
                normalDeath.nextStatus == Pe32EvtDependentCharStatus::DeadInBattle &&
                !normalDeath.triggerMissionDefeat,
            "Non-key death transitions to DeadInBattle without mission defeat");

    // 4. 0x0056c7a0 ScriptManager::CheckCorneliusExit event filter.
    require(pe32EvtIsCorneliusExitGateEvent(true,
                                            Pe32EvtState::Idle,
                                            Pe32EvtEventType::Dialogue,
                                            "Cornelius",
                                            Pe32EvtDependentCharStatus::ExitedFromBattle,
                                            "Cornelius"),
            "Exact Cornelius exit-gate DIALOGUE matches");
    require(!pe32EvtIsCorneliusExitGateEvent(true,
                                             Pe32EvtState::Completed,
                                             Pe32EvtEventType::Dialogue,
                                             "Cornelius",
                                             Pe32EvtDependentCharStatus::ExitedFromBattle,
                                             "Cornelius"),
            "Completed exit-gate event is skipped");
    require(!pe32EvtIsCorneliusExitGateEvent(true,
                                             Pe32EvtState::Idle,
                                             Pe32EvtEventType::Deployment,
                                             "Cornelius",
                                             Pe32EvtDependentCharStatus::ExitedFromBattle,
                                             "Cornelius"),
            "Non-DIALOGUE EXITED_FROM_BATTLE event is skipped");
    require(!pe32EvtIsCorneliusExitGateEvent(true,
                                             Pe32EvtState::Idle,
                                             Pe32EvtEventType::Dialogue,
                                             "Cornelius",
                                             Pe32EvtDependentCharStatus::ExitedFromBattle,
                                             "Hermes"),
            "Non-Cornelius speaker is skipped");
}

void testGroup2100bEvtVmHelpers() {
    // 1. 0x0056b690 EventManager::IsPointInNamedRegion (toroidal XY wrap + inclusive Z)
    {
        const std::vector<Pe32EvtRegionBox> regions{
            {"SeamBox", {76, 72, 2}, {3, 5, 6}},
            {"MultiBox", {10, 10, 1}, {15, 15, 2}},
            {"MultiBox", {30, 30, 3}, {35, 35, 4}},
        };
        require(pe32EvtIsPointInNamedRegion(regions, "SeamBox", {79, 3, 4}),
                "0x0056b690 wrapped X high + wrapped Y low + in-bounds Z must match");
        require(pe32EvtIsPointInNamedRegion(regions, "SeamBox", {1, 75, 2}),
                "0x0056b690 wrapped X low + wrapped Y high + Z min edge must match");
        require(!pe32EvtIsPointInNamedRegion(regions, "SeamBox", {40, 3, 4}),
                "0x0056b690 interior gap between wrapped X endpoints must reject");
        require(!pe32EvtIsPointInNamedRegion(regions, "SeamBox", {79, 40, 4}),
                "0x0056b690 interior gap between wrapped Y endpoints must reject");
        require(!pe32EvtIsPointInNamedRegion(regions, "SeamBox", {79, 3, 1}),
                "0x0056b690 Z below minZ must reject (Z never wraps)");
        require(!pe32EvtIsPointInNamedRegion(regions, "SeamBox", {79, 3, 7}),
                "0x0056b690 Z above maxZ must reject");
        require(!pe32EvtIsPointInNamedRegion(regions, "seambox", {79, 3, 4}, true),
                "0x0056b690 PE32 strcmp is case-sensitive by default");
        require(pe32EvtIsPointInNamedRegion(regions, "seambox", {79, 3, 4}, false),
                "case-insensitive option matches normalized name");
        require(pe32EvtIsPointInNamedRegion(regions, "MultiBox", {32, 33, 4}),
                "0x0056b690 scans all boxes sharing a name");
        require(!pe32EvtIsPointInNamedRegion(regions, "MultiBox", {20, 20, 2}),
                "0x0056b690 rejects points outside all boxes of name");
    }

    // 2. 0x0056bea0 EventManager::ArmyHasSpellCount (42-slot scan, +0x178 gate, count>0)
    {
        Pe32EvtArmyCreatureInventory aliveWiz{};
        aliveWiz.armyIndex = 0;
        aliveWiz.active = true;
        aliveWiz.health = 100;
        aliveWiz.slotCount = 4;
        aliveWiz.slots = {{14, 1}, {14, 0}, {71, 1}, {14, 1}}; // 2 active hits of 14

        Pe32EvtArmyCreatureInventory deadWiz = aliveWiz;
        deadWiz.health = 0; // dead (+0xe4 == 0) must be skipped

        Pe32EvtArmyCreatureInventory noBookWiz = aliveWiz;
        noBookWiz.slotCount = 0; // +0x178 == 0 must be skipped

        Pe32EvtArmyCreatureInventory enemyWiz = aliveWiz;
        enemyWiz.armyIndex = 1; // wrong army (+0x174) must be skipped

        // Test 42-slot cap: 42 inactive entries + active entry at index 42 must NOT count
        Pe32EvtArmyCreatureInventory overCapWiz{};
        overCapWiz.armyIndex = 0;
        overCapWiz.active = true;
        overCapWiz.health = 50;
        overCapWiz.slotCount = 43;
        overCapWiz.slots.assign(42u, {14, 0});
        overCapWiz.slots.push_back({14, 1}); // index 42 -> beyond 0x2a cap!

        const std::vector<Pe32EvtArmyCreatureInventory> army{
            aliveWiz, deadWiz, noBookWiz, enemyWiz, overCapWiz};
        require(pe32EvtArmyHasSpellCount(army, 0, 14, 2),
                "0x0056bea0 counts 2 active matching slots on alive army-0 wizard");
        require(!pe32EvtArmyHasSpellCount(army, 0, 14, 3),
                "0x0056bea0 skips dead, slotCount==0, enemy army, inactive, and >=42nd slots");
        require(!pe32EvtArmyHasSpellCount(army, -1, 14, 1),
                "0x0056bea0 rejects unresolved army (< 0)");
        require(!pe32EvtArmyHasSpellCount(army, 0, 99, 0),
                "0x0056bea0 0x0056bf6b test ebx,ebx returns false when count==0 even if minCount==0");
        require(pe32EvtArmyHasSpellCount(army, 0, 71, 0),
                "0x0056bea0 returns true when count==1 >= minCount==0");
    }

    // 3. 0x0056c1b0 tutorial / command restriction gate (jump table 0x0056c268)
    {
        // No active tutorial dialogue -> allowed (not restricted)
        require(!pe32EvtIsInterfaceCommandRestricted({}, Pe32EvtInterfaceCommand::SpellCast, 71, -1),
                "0x0056c1b0 empty event list does not restrict");
        const Pe32EvtTutorialGateEvent inactiveGate{
            true, Pe32EvtEventType::Dialogue, Pe32EvtState::Idle,
            Pe32EvtInterfaceCommand::SpellCast, 14, -1};
        require(!pe32EvtIsInterfaceCommandRestricted(
                    {inactiveGate}, Pe32EvtInterfaceCommand::SpellCast, 71, -1),
                "0x0056c1b0 Idle (state 0) dialogue does not restrict");

        // Active SPELL_CAST(14) tutorial dialogue
        const Pe32EvtTutorialGateEvent castGate{
            true, Pe32EvtEventType::Dialogue, Pe32EvtState::PrePause,
            Pe32EvtInterfaceCommand::SpellCast, 14, 99};
        require(!pe32EvtIsInterfaceCommandRestricted(
                    {castGate}, Pe32EvtInterfaceCommand::SpellCast, 14, -1),
                "0x0056c1b0 allows matching SPELL_CAST spell 14");
        require(pe32EvtIsInterfaceCommandRestricted(
                    {castGate}, Pe32EvtInterfaceCommand::SpellCast, 71, -1),
                "0x0056c1b0 restricts mismatched SPELL_CAST spell 71");
        require(pe32EvtIsInterfaceCommandRestricted(
                    {castGate}, Pe32EvtInterfaceCommand::MovementOrder, 14, 99),
                "0x0056c1b0 restricts mismatched command kind");

        // Active MOVEMENT_ORDER(14) / ATTACK_ORDER(-1)
        const Pe32EvtTutorialGateEvent moveGate{
            true, Pe32EvtEventType::Dialogue, Pe32EvtState::PrePause,
            Pe32EvtInterfaceCommand::MovementOrder, -1, 14};
        require(!pe32EvtIsInterfaceCommandRestricted(
                    {moveGate}, Pe32EvtInterfaceCommand::MovementOrder, -1, 14),
                "0x0056c1b0 allows matching MOVEMENT_ORDER creature 14");
        require(pe32EvtIsInterfaceCommandRestricted(
                    {moveGate}, Pe32EvtInterfaceCommand::MovementOrder, -1, 10),
                "0x0056c1b0 restricts mismatched MOVEMENT_ORDER creature 10");

        const Pe32EvtTutorialGateEvent atkAnyGate{
            true, Pe32EvtEventType::Dialogue, Pe32EvtState::PrePause,
            Pe32EvtInterfaceCommand::AttackOrder, -1, -1};
        require(!pe32EvtIsInterfaceCommandRestricted(
                    {atkAnyGate}, Pe32EvtInterfaceCommand::AttackOrder, -1, 10),
                "0x0056c1b0 allows ATTACK_ORDER when tutorialSelected == -1");

        // Exact 0x0056c268 slot 4 (FlyingOrder -> 0x56c260) and > 7 (RoofRemoval/MapRotated -> ja 0x56c260)
        for (auto cmd : {Pe32EvtInterfaceCommand::FlyingOrder,
                         Pe32EvtInterfaceCommand::RoofRemoval,
                         Pe32EvtInterfaceCommand::MapRotated}) {
            const Pe32EvtTutorialGateEvent g{
                true, Pe32EvtEventType::Dialogue, Pe32EvtState::PrePause, cmd, -1, -1};
            require(pe32EvtIsInterfaceCommandRestricted({g}, cmd, -1, -1),
                    "0x0056c1b0 jump table slot 4 (FlyingOrder) & >7 return 1 (restricted)");
        }
    }

    // 4. 0x00568100 EventManager::ProcessTriggerType10
    {
        // Normal chain mode (skipDialogueChain == false): prePause == 0 keeps box open
        std::vector<Pe32EvtTrigger10Event> normalImmediate{
            {true, Pe32EvtEventType::Trap, Pe32EvtState::Idle, true, 0, 0, 0, 1},
            {true, Pe32EvtEventType::Dialogue, Pe32EvtState::Idle, false, 0, 0, 0, 1},
            {true, Pe32EvtEventType::Dialogue, Pe32EvtState::Idle, true, 0, 0, 0, 1},
        };
        const auto r1 = pe32EvtProcessTriggerType10(false, normalImmediate);
        require(r1.keepDialogueBoxOpen && r1.executedIndex == 2u &&
                    normalImmediate[2].state == Pe32EvtState::PrePause,
                "0x00568100 normal mode chains first satisfied idle DIALOGUE with prePause==0");

        // Normal chain mode with prePause > 0: executes into PrePause and closes dialogue box
        std::vector<Pe32EvtTrigger10Event> normalDelayed{
            {true, Pe32EvtEventType::Dialogue, Pe32EvtState::Idle, true, 15, 0, 0, 1},
        };
        const auto r2 = pe32EvtProcessTriggerType10(false, normalDelayed);
        require(!r2.keepDialogueBoxOpen && r2.executedIndex == 0u &&
                    normalDelayed[0].state == Pe32EvtState::PrePause,
                "0x00568100 normal mode with prePause>0 returns 0 (close box)");

        // Skip-chain mode (skipDialogueChain == true): skips prePause==0 events,
        // ignores prePause>0, stops when postPause>0, always returns keepDialogueBoxOpen=false
        std::vector<Pe32EvtTrigger10Event> skipChain{
            {true, Pe32EvtEventType::Dialogue, Pe32EvtState::Idle, true, 10, 0, 0, 1}, // prePause!=0 skipped
            {true, Pe32EvtEventType::Dialogue, Pe32EvtState::Idle, true, 0, 0, 0, 1},  // completed, restart
            {true, Pe32EvtEventType::Dialogue, Pe32EvtState::Idle, true, 0, 5, 0, 1},  // PostPause -> stops
            {true, Pe32EvtEventType::Dialogue, Pe32EvtState::Idle, true, 0, 0, 0, 1},  // not reached
        };
        const auto r3 = pe32EvtProcessTriggerType10(true, skipChain);
        require(!r3.keepDialogueBoxOpen && r3.skippedCompletedIndices.size() == 2u &&
                    r3.skippedCompletedIndices[0] == 1u && r3.skippedCompletedIndices[1] == 2u &&
                    skipChain[1].state == Pe32EvtState::Completed &&
                    skipChain[2].state == Pe32EvtState::PostPause &&
                    skipChain[3].state == Pe32EvtState::Idle,
                "0x00568100 skip mode completes prePause==0 dialogues and stops at postPause!=0");
    }
}

void testSlice1bEvtVmSwitches() {
    // 1. Script::Load (0x0055a650) enum parsers
    require(pe32EvtParseDestinationType("PORTAL") == Pe32EvtDestinationType::Portal &&
                pe32EvtParseDestinationType("ARTEFACT") == Pe32EvtDestinationType::Artefact &&
                pe32EvtParseDestinationType("RANDOM") == Pe32EvtDestinationType::Random,
            "DestinationType parser");
    require(pe32EvtParseSpellTarget("SELF") == Pe32EvtSpellTarget::Self &&
                pe32EvtParseSpellTarget("CREATURE_TYPE") == Pe32EvtSpellTarget::CreatureType,
            "SpellTarget parser");
    require(pe32EvtParseDeploymentType("LOCATION") == Pe32EvtDeploymentType::Location &&
                pe32EvtParsePortalPosition("CHARACTER") == Pe32EvtPortalPosition::Character &&
                pe32EvtParseTriggerTarget("CREATURE_TYPE") == Pe32EvtTriggerTarget::CreatureType &&
                pe32EvtParseExperienceType("ARTEFACT") == Pe32EvtExperienceType::Artefact,
            "Deployment/Portal/Trigger/Experience enum parsers");
    require(pe32EvtParseEquipment("SWORD") == Pe32EvtEquipment::Sword &&
                pe32EvtParseEquipment("MAGIC_SWORD") == Pe32EvtEquipment::Sword &&
                pe32EvtParseEquipment("BOW") == Pe32EvtEquipment::Bow &&
                pe32EvtParseEquipment("WINGS") == Pe32EvtEquipment::Wings &&
                pe32EvtParseEquipment("MAGIC_WINGS") == Pe32EvtEquipment::Wings &&
                pe32EvtParseEquipment("NONE") == Pe32EvtEquipment::None,
            "Equipment strstr-compatible parser");

    // 2. DependentCharacterStatus switch (0x0056576b / 0x00566d08)
    require(pe32EvtDependentCharStatusMatches(
                Pe32EvtDependentCharStatus::AliveInCampaign,
                Pe32EvtDependentCharStatus::AliveInCampaign) &&
                !pe32EvtDependentCharStatusMatches(
                    Pe32EvtDependentCharStatus::AliveInBattle,
                    Pe32EvtDependentCharStatus::AliveInCampaign),
            "ALIVE_IN_CAMPAIGN (3) is strict equality in PE32 0x00565796");
    require(pe32EvtDependentCharStatusMatches(
                Pe32EvtDependentCharStatus::DeadInCampaign,
                Pe32EvtDependentCharStatus::DeadInCampaign) &&
                !pe32EvtDependentCharStatusMatches(
                    Pe32EvtDependentCharStatus::DeadInBattle,
                    Pe32EvtDependentCharStatus::DeadInCampaign),
            "DEAD_IN_CAMPAIGN (5) is strict equality in PE32 0x005657ba");
    require(pe32EvtDependentCharStatusMatches(
                Pe32EvtDependentCharStatus::AliveInBattle,
                Pe32EvtDependentCharStatus::DeployedInBattle) &&
                pe32EvtDependentCharStatusMatches(
                    Pe32EvtDependentCharStatus::DeadInBattle,
                    Pe32EvtDependentCharStatus::DeployedInBattle) &&
                pe32EvtDependentCharStatusMatches(
                    Pe32EvtDependentCharStatus::ExitedFromBattle,
                    Pe32EvtDependentCharStatus::DeployedInBattle) &&
                !pe32EvtDependentCharStatusMatches(
                    Pe32EvtDependentCharStatus::AliveInCampaign,
                    Pe32EvtDependentCharStatus::DeployedInBattle),
            "DEPLOYED_IN_BATTLE (6) accepts {1, 2, 4} per 0x005657cc");
    require(pe32EvtDependentCharStatusMatches(
                Pe32EvtDependentCharStatus::DeadInBattle,
                Pe32EvtDependentCharStatus::NotAliveInBattle, false) &&
                !pe32EvtDependentCharStatusMatches(
                    Pe32EvtDependentCharStatus::DeadInBattle,
                    Pe32EvtDependentCharStatus::NotAliveInBattle, true) &&
                pe32EvtDependentCharStatusMatches(
                    Pe32EvtDependentCharStatus::AliveInBattle,
                    Pe32EvtDependentCharStatus::NotAliveInBattle, true),
            "NOT_ALIVE_IN_BATTLE (7) supports logical !=1 and strict 0x005657ea PE32 bug");

    // 3. DIALOGUE SpeakerStatus switch (0x00566c30 / 0x00566d58)
    require(pe32EvtSpeakerStatusMatches("NonRosterNPC", false,
                                        Pe32EvtDependentCharStatus::DeadInBattle,
                                        Pe32EvtDependentCharStatus::AliveInBattle),
            "0x00566bfc non-roster speaker passes unconditionally");
    require(pe32EvtSpeakerStatusMatches("Hermes", true,
                                        Pe32EvtDependentCharStatus::AliveInCampaign,
                                        Pe32EvtDependentCharStatus::AliveInBattle),
            "0x00566c37 literal Hermes bypasses case 1 ALIVE_IN_BATTLE");
    require(!pe32EvtSpeakerStatusMatches("Hermes", true,
                                         Pe32EvtDependentCharStatus::AliveInBattle,
                                         Pe32EvtDependentCharStatus::DeadInBattle),
            "0x00566c86 Hermes does NOT bypass case 2 DEAD_IN_BATTLE");

    // 4. ArtefactStatus switch (0x00565f4f / 0x00566d24)
    {
        Pe32EvtArtefactEvalContext ctx{};
        ctx.requiredCount = 2;
        ctx.groundCount = 1;
        require(!pe32EvtEvaluateArtefactStatus(Pe32EvtDependentArtefactStatus::Exists, ctx),
                "EXISTS requires groundCount >= requiredCount");
        ctx.groundCount = 2;
        require(pe32EvtEvaluateArtefactStatus(Pe32EvtDependentArtefactStatus::Exists, ctx),
                "EXISTS passes when groundCount == requiredCount");

        ctx.hasPossessingArmy = false;
        ctx.armyHasRequiredCount = false;
        require(pe32EvtEvaluateArtefactStatus(Pe32EvtDependentArtefactStatus::Possessed, ctx) &&
                    pe32EvtEvaluateArtefactStatus(Pe32EvtDependentArtefactStatus::Not, ctx),
                "0x00566060/0x005660ba pass when PossessingArmy is empty");
        ctx.hasPossessingArmy = true;
        require(!pe32EvtEvaluateArtefactStatus(Pe32EvtDependentArtefactStatus::Possessed, ctx) &&
                    pe32EvtEvaluateArtefactStatus(Pe32EvtDependentArtefactStatus::Not, ctx),
                "POSSESSED/NOT gate on 0x0056bea0 when PossessingArmy is set");

        ctx.triggerClass = Pe32EvtTriggerClass::ArtefactUsed;
        ctx.triggerCounter = 1;
        require(!pe32EvtEvaluateArtefactStatus(Pe32EvtDependentArtefactStatus::Used, ctx),
                "USED requires triggerCounter >= requiredCount");
        ctx.triggerCounter = 2;
        require(pe32EvtEvaluateArtefactStatus(Pe32EvtDependentArtefactStatus::Used, ctx) &&
                    !pe32EvtEvaluateArtefactStatus(Pe32EvtDependentArtefactStatus::PickedUp, ctx),
                "USED requires class 7, PICKED_UP requires class 6");
    }

    // 5. CheckTriggerPrecond switch (0x00565180 / 0x005654b8, classes 1..10)
    {
        Pe32EvtTriggerPrecondInput in{};
        in.valid = true;
        in.state = Pe32EvtState::Idle;
        in.eventType = Pe32EvtEventType::Command;
        in.gameTick = 20;
        require(pe32EvtCheckTriggerPrecondition(Pe32EvtTriggerClass::TickPoll, in),
                "class 1 admits COMMAND on tick % 20 == 0");
        in.gameTick = 21;
        require(!pe32EvtCheckTriggerPrecondition(Pe32EvtTriggerClass::TickPoll, in),
                "class 1 rejects COMMAND on tick % 20 != 0");

        in.eventType = Pe32EvtEventType::Trap;
        in.triggerTarget = Pe32EvtTriggerTarget::CreatureType;
        in.hasActor = true;
        in.hasTriggerLocation = true;
        in.actorInTriggerLocation = true;
        require(!pe32EvtCheckTriggerPrecondition(Pe32EvtTriggerClass::TickPoll, in),
                "class 1 excludes TriggerTarget != 0 events");
        require(pe32EvtCheckTriggerPrecondition(Pe32EvtTriggerClass::EnterTriggerLocation, in),
                "class 2 admits living actor in TriggerLocation when DeathActivate == false");
        in.deathActivate = true;
        require(!pe32EvtCheckTriggerPrecondition(Pe32EvtTriggerClass::EnterTriggerLocation, in) &&
                    pe32EvtCheckTriggerPrecondition(Pe32EvtTriggerClass::ActorDeath, in),
                "DeathActivate switches trigger from class 2 to class 3");

        Pe32EvtTriggerPrecondInput artIn{};
        artIn.valid = true;
        artIn.state = Pe32EvtState::Idle;
        artIn.eventType = Pe32EvtEventType::Dialogue;
        artIn.hasDependentArtefact = true;
        artIn.artefactStatus = Pe32EvtDependentArtefactStatus::PickedUp;
        require(!pe32EvtCheckTriggerPrecondition(Pe32EvtTriggerClass::TickPoll, artIn) &&
                    pe32EvtCheckTriggerPrecondition(Pe32EvtTriggerClass::ArtefactPickedUp, artIn) &&
                    !pe32EvtCheckTriggerPrecondition(Pe32EvtTriggerClass::ArtefactUsed, artIn),
                "PICKED_UP admitted only by class 6, excluded from class 1/7");
        require(!pe32EvtCheckTriggerPrecondition(Pe32EvtTriggerClass::Unused5, artIn) &&
                    !pe32EvtCheckTriggerPrecondition(Pe32EvtTriggerClass::Unused8, artIn),
                "classes 5 and 8 always return false");
    }
}

void testWave5AndUpperBandEvtVm() {
    // 1. 0x0056b1e0 (#025) ScriptManager::ExecuteExperience
    {
        // Mode 1: Character (live creature adds creatureHeight to Z)
        Pe32EvtExecuteExperienceInput in{};
        in.experienceType = Pe32EvtExperienceType::Character;
        in.characterName = "Cornelius";
        in.panCamera = true;
        in.xpAmount = 50;
        in.xpMessage = "Bonus";
        in.rawItemGained = 100; // 100 - 97 = 3
        in.soundId = 77;
        in.soundDelay = 0;
        in.priorEarnedXp = 100;
        in.totalActiveEventXp = 300;
        in.roster.push_back({true, "Cornelius", 1, 5, {10, 12, 2}, 4, {1, 2, 3}});

        const auto r1 = pe32EvtExecuteExperience(in);
        require(r1.hasTargetCoord && r1.targetCoord.x == 10 && r1.targetCoord.y == 12 &&
                    r1.targetCoord.z == 6 && r1.pannedCamera && r1.itemGainedId == 3 &&
                    r1.totalEarnedXp == 150 &&
                    r1.formattedBanner == "Bonus 50 Experience Points (150/300)" &&
                    r1.spawnedFloatingXp && r1.played3dSound && r1.playedSoundId == 77,
                "0x0056b1e0 Character live mode computes z+height, banner, item-97, pan & 3D SFX");

        // Dead/exited roster entry (creatureId == -1, status24 == 2) uses savedPos; soundDelay != 0 suppresses SFX
        in.roster[0].creatureId = -1;
        in.roster[0].status24 = 2;
        in.soundDelay = 10;
        in.rawItemGained = -1;
        const auto rDead = pe32EvtExecuteExperience(in);
        require(rDead.hasTargetCoord && rDead.targetCoord.x == 1 && rDead.targetCoord.y == 2 &&
                    rDead.targetCoord.z == 3 && rDead.itemGainedId == -1 && !rDead.played3dSound,
                "0x0056b1e0 status24==2 uses savedPos and soundDelay!=0 skips 3D SFX");

        // Mode 2: Location
        Pe32EvtExecuteExperienceInput locIn{};
        locIn.experienceType = Pe32EvtExperienceType::Location;
        locIn.locationName = "Shrine";
        locIn.resolvedLocationPoint = Pe32EvtPoint3D{8, 9, 1};
        locIn.xpAmount = 25;
        const auto rLoc = pe32EvtExecuteExperience(locIn);
        require(rLoc.hasTargetCoord && rLoc.targetCoord.x == 8 && rLoc.targetCoord.y == 9 &&
                    rLoc.targetCoord.z == 1 && rLoc.spawnedFloatingXp && rLoc.formattedBanner.empty(),
                "0x0056b1e0 Location mode resolves location coord and omits banner when xpMessage empty");

        // Mode 3: Artefact
        Pe32EvtExecuteExperienceInput artIn{};
        artIn.experienceType = Pe32EvtExperienceType::Artefact;
        artIn.artefactType = 42;
        artIn.worldObjects.push_back({10, {1, 1, 1}});
        artIn.worldObjects.push_back({42, {14, 15, 3}});
        const auto rArt = pe32EvtExecuteExperience(artIn);
        require(rArt.hasTargetCoord && rArt.targetCoord.x == 14 && rArt.targetCoord.y == 15 &&
                    rArt.targetCoord.z == 3,
                "0x0056b1e0 Artefact mode matches world object type");
    }

    // 2. 0x0055a650 G03 (ValidateScripts missing-ID gap) & 0x00560eb0 (ValidateEvent)
    {
        std::vector<Pe32EvtValidationEventRecord> good = {
            {1, true, Pe32EvtEventType::Dialogue, true, 2, Pe32EvtDeploymentType::None, "", 0, {-1, -1, -1, -1, -1}},
            {2, true, Pe32EvtEventType::Trap, false, 0, Pe32EvtDeploymentType::None, "", 3, {1, -1, -1, -1, -1}},
        };
        const auto repOk = pe32EvtValidateScenarioEvents(good, 2, true);
        require(repOk.ok && repOk.missingEventIds.empty() && repOk.diagnostics.empty(),
                "0x00560eb0 accepts valid cross-event script");

        // Empty count guard (0x00560ecd returns immediately with no errors)
        const auto repEmpty = pe32EvtValidateScenarioEvents({}, 0, true);
        require(repEmpty.ok && repEmpty.diagnostics.empty(),
                "0x00560ecd returns early cleanly when declaredEventCount <= 0 and events empty");

        // Missing ID gap (1, 3 with declaredCount=3 -> missing ID 2), plus semantic errors
        std::vector<Pe32EvtValidationEventRecord> bad = {
            {1, true, Pe32EvtEventType::Dialogue, true, 0, Pe32EvtDeploymentType::None, "", 0, {99, -1, -1, -1, -1}},
            {3, true, Pe32EvtEventType::Deployment, false, 0, Pe32EvtDeploymentType::Character, "", 0, {-1, -1, -1, -1, -1}},
            {4, true, Pe32EvtEventType::Trap, false, 0, Pe32EvtDeploymentType::None, "", 8, {-1, -1, -1, -1, -1}},
        };
        const auto repBad = pe32EvtValidateScenarioEvents(bad, 4, true);
        require(!repBad.ok && repBad.missingEventIds.size() == 1u &&
                    repBad.missingEventIds[0] == 2 && repBad.diagnostics.size() >= 4u,
                "0x0055a94f/0x00560eb0 catches missing ID gap, disembodied scroll, empty deploy char, bad trap target, dangling Complete");
    }
}

} // namespace

int main() {
    testEnumParsersAndConstants();
    testTimeWindowAndDependencies();
    testDifficultyFlagsPrePauseAndCompletion();
    testHermesDeparture();
    testGroup1LocationCenterInterfaceCommandDeathAndExitGate();
    testGroup2100bEvtVmHelpers();
    testSlice1bEvtVmSwitches();
    testWave5AndUpperBandEvtVm();
    std::cout << "pe32-evt-vm-test: all checks passed\n";
    return 0;
}
