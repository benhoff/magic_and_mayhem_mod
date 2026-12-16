#include "simulation/pe32_pathfinding_scheduler.hpp"
#include "simulation/world.hpp"

#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
using namespace mnm::game;
using namespace mnm::game::simulation;

void require(bool cond, const char* msg) {
    if (!cond)
        throw std::runtime_error(msg);
}

void testConstantsAndPeriodicStagger() {
    require(kPe32CreatureStride == 3659u, "creature stride 0xe4b");
    require(kPe32TickRouteBudget == 53u, "tick route budget 0x35");
    require(kPe32ReqBudgetLong == 210, "long request budget 0xd2");
    require(kPe32ReqBudgetShort == 70, "short request budget 0x46");
    require(kPe32PeriodicModFast == 20u, "fast periodic mod 0x14");
    require(kPe32PeriodicModSlow == 90u, "slow periodic mod 0x5a");
    require(kPe32CorridorRingCapacity == 1345u, "corridor ring capacity 0x541");
    require(kPe32CorridorPerCallBudget == 10, "corridor per-call budget 0x0a");
    require(kPe32CorridorActiveCalls == 1u, "unpaused 1-step corridor call");
    require(kPe32CorridorPausedCalls == 10u, "paused 10-step corridor loop");

    require(pe32SchedTickRouteBudget(false) == 53u, "normal tick budget 53");
    require(pe32SchedTickRouteBudget(true) == 0u, "disabled tick budget 0");

    const auto sp = pe32SchedPeriodicHits(20u, 0u, 20u, false);
    require(sp.hitMod20 && sp.hitMod90, "SP hits both mod20 and mod90");
    const auto mp = pe32SchedPeriodicHits(20u, 0u, 20u, true);
    require(mp.hitMod20 && !mp.hitMod90, "MP disables mod90 stagger");

    require(pe32SchedAdvancePhase20(19u) == 0u, "phase20 wraps 19->0");
    require(pe32SchedAdvancePhase20(5u) == 6u, "phase20 increments");
    require(pe32SchedAdvancePhase90(89u) == 0u, "phase90 wraps 89->0");
    require(pe32SchedAdvancePhase90(12u) == 13u, "phase90 increments");
}

void testContinuationStateMachineAndRoundRobin() {
    require(pe32ContRequestBudget(0u, false) == 70, "short non-regional cap 70");
    require(pe32ContRequestBudget(0u, true) == 210, "regional cap 210");
    require(pe32ContRequestBudget(1u, false) == 210, "direct mode cap 210");

    Pe32RouteContinuationState cont{};
    const Pe32RouteContinuationKey keyA{1, 2, 0, 20, 25, 0, 1u};
    const Pe32RouteContinuationKey keyB{1, 2, 0, 21, 25, 0, 1u};

    // Fresh search: allocates 210 request budget; exhausts 53 tick budget -> saves continuation!
    cont.tickBudget = 53;
    require(!pe32ContPrepareSearch(cont, keyA, false), "first search is fresh");
    require(cont.requestBudget == 210, "request budget initialized to 210");
    const auto s1 = pe32ContApplyStepResult(cont, keyA, /*remainingAfterSearch=*/0, false);
    require(s1.returnCode == kPe32RouteResultContinue && s1.saveContinuation,
            "exhausted tick budget saves continuation");
    require(cont.active && cont.tickBudget == 0 && cont.requestBudget == 157,
            "continuation active with 157 request steps remaining");
    require(pe32ContGuardBlocks(cont), "0x0051a600 guard blocks competing probes");
    cont.deferred = true;
    require(!pe32ContGuardBlocks(cont), "deferred flag allows probe through guard");
    cont.deferred = false;

    // Next tick: matching 7-field key resumes with 157 remaining request budget
    cont.tickBudget = 53;
    require(pe32ContPrepareSearch(cont, keyA, false), "matching 7-field key resumes");
    require(cont.requestBudget == 157, "resumed request budget preserved");
    const auto s2 = pe32ContApplyStepResult(cont, keyA, /*remainingAfterSearch=*/13, true);
    require(s2.returnCode == kPe32RouteResultReady && !s2.saveContinuation && !cont.active,
            "route completion clears 0x006df184 continuation flag");
    require(cont.tickBudget == 13 && cont.requestBudget == 117, "40 steps deducted from both");

    // Mismatched key resets request budget cleanly
    cont.active = true;
    cont.key = keyA;
    cont.requestBudget = 99;
    require(!pe32ContPrepareSearch(cont, keyB, false), "mismatched dstX does not resume");
    require(cont.requestBudget == 210, "mismatched key resets request budget");

    // Pass 1 round-robin: holds cursor on continuation, then advances & wraps once per tick
    Pe32RoundRobinSchedulerState sched{};
    Pe32RouteContinuationState rrCont{};
    std::vector<std::uint32_t> visited;
    const auto pass1 = pe32SchedRunRoundRobinPass(
        4u, sched, rrCont, false,
        [](std::uint32_t) { return true; },
        [&](std::uint32_t slot, Pe32RouteContinuationState& c) -> std::uint32_t {
            visited.push_back(slot);
            if (slot == 1u) {
                c.tickBudget = 0;
                c.active = true;
                return kPe32RouteResultContinue;
            }
            c.tickBudget -= 10;
            return 0u;
        });
    require(pass1.stoppedOnContinuation && !pass1.wrapped && sched.cursor == 1u,
            "cursor freezes on slot 1 when continuation suspends");
    require(visited.size() == 2u && visited[0] == 0u && visited[1] == 1u,
            "slots 0 and 1 visited before suspension");

    // Next tick resumes slot 1, clears continuation, finishes 2..3, wraps to 0 and stops (single-pass)
    visited.clear();
    const auto pass2 = pe32SchedRunRoundRobinPass(
        4u, sched, rrCont, false,
        [](std::uint32_t) { return true; },
        [&](std::uint32_t slot, Pe32RouteContinuationState& c) -> std::uint32_t {
            visited.push_back(slot);
            c.tickBudget -= 5;
            return 0u; // Returning 0 clears stale active flag (0x0052a7e4..0x0052a7f0)
        });
    require(pass2.wrapped && !pass2.stoppedOnContinuation && !rrCont.active && sched.cursor == 0u,
            "resumes slot 1, clears continuation, wraps once to 0");
    require(visited.size() == 3u && visited[0] == 1u && visited[1] == 2u && visited[2] == 3u,
            "single-pass visits 1, 2, 3 and stops on wrap");
}

void testCorridorSchedulerAndWorldIntegration() {
    // 1-step unpaused vs 10-step paused catch-up (0x0046b7ae..0x0046b7da)
    require(pe32WorldCorridorStepCount(false, true, false) == 1u, "unpaused + enabled -> 1 step");
    require(pe32WorldCorridorStepCount(false, false, true) == 0u, "unpaused + disabled -> 0");
    require(pe32WorldCorridorStepCount(true, false, true) == 10u, "paused + catchup -> 10 steps");
    require(pe32WorldCorridorStepCount(true, true, false) == 0u, "paused + no catchup -> 0");

    // 1345-slot priority ring queue wrap
    require(pe32CorridorRingAdvance(1344u) == 0u, "ring head wraps 1344->0");
    Pe32CorridorRingQueue ring;
    require(ring.empty(), "ring starts empty");
    require(ring.enqueue(7, Pe32CorridorRepairMode::Incremental), "enqueue region 7 incremental");
    require(ring.enqueue(42, Pe32CorridorRepairMode::Full), "enqueue region 42 full");
    const auto p1 = ring.popNext();
    const auto p2 = ring.popNext();
    require(p1 && p1->regionIndex == 7 && p1->mode == Pe32CorridorRepairMode::Incremental, "pop 7");
    require(p2 && p2->regionIndex == 42 && p2->mode == Pe32CorridorRepairMode::Full, "pop 42");
    require(!ring.popNext().has_value() && ring.empty(), "ring drained");

    // Torus-wrapped octagonal distance & 8-tile / 5-tile mixed-passability filters
    require(pe32CorridorOctagonalDistance(1, 1, 99, 1, 100, 100) == 2, "torus wrap dx=2");
    require(pe32CorridorOctagonalDistance(0, 0, 6, 4, 100, 100) == 8, "octagonal (6,4)=8");
    require(pe32CorridorPairAllowed(8, true, true), "same passability dist 8 allowed");
    require(!pe32CorridorPairAllowed(9, true, true), "dist 9 rejected");
    require(pe32CorridorPairAllowed(5, true, false), "mixed passability dist 5 allowed");
    require(!pe32CorridorPairAllowed(6, true, false), "mixed passability dist 6 rejected");

    // Live World::step() integration with PE32 route budget & phase20/phase90 wraps
    World world;
    State init = world.state();
    init.phase20 = 19u;
    init.phase90 = 89u;
    world.restore(init);
    world.step(TickInput{true, false, false});
    require(world.state().expansionBudget == kPe32TickRouteBudget, "World sets expansionBudget=53");
    require(world.state().phase20 == 0u && world.state().phase90 == 0u,
            "World wraps phase20 (19->0) and phase90 (89->0)");
    world.step(TickInput{true, false, true});
    require(world.state().expansionBudget == 0u, "World suppressSearch zeroes expansionBudget");
}

} // namespace

int main() {
    testConstantsAndPeriodicStagger();
    testContinuationStateMachineAndRoundRobin();
    testCorridorSchedulerAndWorldIntegration();
    std::cout << "pe32-pathfinding-scheduler-test: all checks passed\n";
    return 0;
}
