#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>

namespace mnm::game::simulation {

// Pure-native static PE32 pathfinding scheduler (0x0052a780), continuation state
// (0x006df184), and 1-step vs 10-step corridor obstacle scheduler (0x005404a0)
// recovered from Chaos.exe (40209ca7).
//
// Authoritative references:
//   - research/runtime/pe32-pathfinding-scheduler.md
//   - tools/verify-pe32-pathfinding-scheduler.py (17 .text byte anchors)
//
// Scope boundary: static PE32 formula implementation and pure-native headless
// verification only; live_equivalence and live_replacement remain unpromoted.

inline constexpr std::uint32_t kPe32CreatureStride = 0x0e4bu;        // 3659 bytes
inline constexpr std::uint32_t kPe32TickRouteBudget = 0x35u;         // 53 steps/tick (0x006df188)
inline constexpr std::int32_t kPe32ReqBudgetLong = 0xd2;             // 210 max steps (direct/regional)
inline constexpr std::int32_t kPe32ReqBudgetShort = 0x46;            // 70 max steps (short local)
inline constexpr std::uint32_t kPe32PeriodicModFast = 0x14u;         // 20 ticks (1 Hz @ 20 Hz)
inline constexpr std::uint32_t kPe32PeriodicModSlow = 0x5au;         // 90 ticks (4.5 s @ 20 Hz)

inline constexpr std::uint32_t kPe32RegionRecordStride = 0x294u;     // 660 bytes
inline constexpr std::uint32_t kPe32CorridorRingCapacity = 0x541u;   // 1345 ring slots
inline constexpr std::int32_t kPe32CorridorPerCallBudget = 0x0a;     // 10 probes per 0x005404a0 call
inline constexpr std::uint32_t kPe32CorridorActiveCalls = 1u;        // 1 call/tick when unpaused
inline constexpr std::uint32_t kPe32CorridorPausedCalls = 0x0au;     // 10 calls/tick when paused catch-up
inline constexpr std::int32_t kPe32CorridorMaxOctDist = 8;           // Skip region pairs with dist > 8
inline constexpr std::int32_t kPe32CorridorMixedPassMaxDist = 5;     // Reject mixed-passability if dist > 5
inline constexpr std::uint32_t kPe32CorridorMaxNeighbors = 0x12u;    // 18 neighbor slots/region

inline constexpr std::uint32_t kPe32RouteResultFailed = 0u;
inline constexpr std::uint32_t kPe32RouteResultReady = 1u;
inline constexpr std::uint32_t kPe32RouteResultContinue = 2u;

struct Pe32PeriodicHits {
    bool hitMod20 = false;
    bool hitMod90 = false;
};

struct Pe32RouteContinuationKey {
    std::int32_t srcX = 0;
    std::int32_t srcY = 0;
    std::int32_t srcZ = 0;
    std::int32_t dstX = 0;
    std::int32_t dstY = 0;
    std::int32_t dstZ = 0;
    std::uint32_t searchMode = 0;

    constexpr bool operator==(const Pe32RouteContinuationKey& o) const noexcept {
        return srcX == o.srcX && srcY == o.srcY && srcZ == o.srcZ &&
               dstX == o.dstX && dstY == o.dstY && dstZ == o.dstZ &&
               searchMode == o.searchMode;
    }
    constexpr bool operator!=(const Pe32RouteContinuationKey& o) const noexcept {
        return !(*this == o);
    }
};

struct Pe32RouteContinuationState {
    bool active = false;            // 0x006df184 (CreaturePool + 0x22c)
    bool deferred = false;          // 0x006df1a0 (CreaturePool + 0x248)
    std::int32_t tickBudget = 0;    // 0x006df188 (CreaturePool + 0x230)
    std::int32_t requestBudget = 0; // 0x006df18c (CreaturePool + 0x234)
    Pe32RouteContinuationKey key{}; // 0x006df190..0x006df19c, 0x006df1a4..0x006df1ac
};

struct Pe32ContStepOutcome {
    std::int32_t nextTickBudget = 0;
    std::int32_t nextRequestBudget = 0;
    bool saveContinuation = false;
    std::uint32_t returnCode = kPe32RouteResultFailed;
};

struct Pe32RoundRobinSchedulerState {
    std::uint32_t cursor = 0;  // CreaturePool + 0x258
    std::uint32_t phase20 = 0; // CreaturePool + 0x25c
    std::uint32_t phase90 = 0; // CreaturePool + 0x264
};

struct Pe32RoundRobinPassResult {
    std::uint32_t slotsVisited = 0;
    std::uint32_t slotsInvoked = 0;
    bool wrapped = false;
    bool stoppedOnContinuation = false;
    bool stoppedOnYield = false;
};

enum class Pe32CorridorRepairMode : std::uint8_t {
    None = 0,
    Incremental = 1, // [RegionManager + 0x6a05] = 1
    Full = 2,        // [RegionManager + 0x6a09] = 1
};

struct Pe32CorridorRingEntry {
    std::int32_t regionIndex = -1;
    Pe32CorridorRepairMode mode = Pe32CorridorRepairMode::None;
};

// 0x0052a78f..0x0052a7a9: Per-tick route budget (53, or 0 if debug disable flag != 0).
constexpr std::uint32_t pe32SchedTickRouteBudget(bool disableFlag = false) noexcept {
    return disableFlag ? 0u : kPe32TickRouteBudget;
}

// 0x0052a849 & 0x0052a947: Periodic modulo-20 (1 Hz) and single-player modulo-90 (4.5 s) hits.
constexpr Pe32PeriodicHits pe32SchedPeriodicHits(std::uint32_t slotIdx,
                                                 std::uint32_t phase20,
                                                 std::uint32_t phase90,
                                                 bool isMultiplayer = false) noexcept {
    return Pe32PeriodicHits{
        (slotIdx % kPe32PeriodicModFast) == phase20,
        !isMultiplayer && ((slotIdx % kPe32PeriodicModSlow) == phase90),
    };
}

// 0x0052a9b2..0x0052a9e6: Advance modulo-20 and modulo-90 phase cursors.
constexpr std::uint32_t pe32SchedAdvancePhase20(std::uint32_t phase20) noexcept {
    const std::uint32_t next = phase20 + 1u;
    return next >= kPe32PeriodicModFast ? 0u : next;
}

constexpr std::uint32_t pe32SchedAdvancePhase90(std::uint32_t phase90) noexcept {
    const std::uint32_t next = phase90 + 1u;
    return next >= kPe32PeriodicModSlow ? 0u : next;
}

// 0x00513134..0x00513162: Per-request search step cap (210 vs 70).
constexpr std::int32_t pe32ContRequestBudget(std::uint32_t searchMode,
                                             bool allowRegional) noexcept {
    return (searchMode == 0u && !allowRegional) ? kPe32ReqBudgetShort : kPe32ReqBudgetLong;
}

// 0x0051a600..0x0051a621: Continuation guard blocks competing probes when active && !deferred.
constexpr bool pe32ContGuardBlocks(const Pe32RouteContinuationState& state) noexcept {
    return state.active && !state.deferred;
}

// 0x0046b7ae..0x0046b7da: World::Update 1-step (unpaused) vs 10-step (paused) corridor scheduler.
constexpr std::uint32_t pe32WorldCorridorStepCount(bool simPaused,
                                                   bool regionalEnabled,
                                                   bool pausedCatchupFlag) noexcept {
    if (!simPaused)
        return regionalEnabled ? kPe32CorridorActiveCalls : 0u;
    return pausedCatchupFlag ? kPe32CorridorPausedCalls : 0u;
}

// 0x0054051e..0x0054053a: Priority ring head wrap at 0x541 (1345).
constexpr std::uint32_t pe32CorridorRingAdvance(std::uint32_t head) noexcept {
    const std::uint32_t next = head + 1u;
    return next >= kPe32CorridorRingCapacity ? 0u : next;
}

// 0x00540614 & 0x005406e1/0x005407a7: Distance (<=8) and mixed-passability (<=5) corridor filters.
constexpr bool pe32CorridorPairAllowed(std::int32_t octDist,
                                       bool passableA,
                                       bool passableB) noexcept {
    if (octDist > kPe32CorridorMaxOctDist)
        return false;
    if (passableA != passableB && octDist > kPe32CorridorMixedPassMaxDist)
        return false;
    return true;
}

// 0x005130d4..0x00513162: Match 7-field continuation key; on miss, reset requestBudget (210 or 70).
// Returns true if resuming an existing matching continuation, false if starting a fresh search.
bool pe32ContPrepareSearch(Pe32RouteContinuationState& state,
                           const Pe32RouteContinuationKey& key,
                           bool allowRegional) noexcept;

// 0x00513162..0x00513310: Compute dual budget deduction and continuation-save decision.
Pe32ContStepOutcome pe32ContStepTransition(std::int32_t tickBudget,
                                           std::int32_t reqBudget,
                                           std::int32_t remainingAfterSearch,
                                           bool pathValid) noexcept;

// Apply a slice outcome directly into Pe32RouteContinuationState (sets/clears 0x006df184).
Pe32ContStepOutcome pe32ContApplyStepResult(Pe32RouteContinuationState& state,
                                            const Pe32RouteContinuationKey& key,
                                            std::int32_t remainingAfterSearch,
                                            bool pathValid) noexcept;

// 0x0052a78f..0x0052a822: Pass 1 budgeted round-robin creature route execution.
//   - isEligible(slot) checks [creature+0x4] != 0 && [creature+0xe4] != 0.
//   - runSlot(slot, cont) invokes 0x00519ae0 equivalent and returns 0 (normal) or non-zero (yield).
Pe32RoundRobinPassResult pe32SchedRunRoundRobinPass(
    std::uint32_t activeLimit,
    Pe32RoundRobinSchedulerState& sched,
    Pe32RouteContinuationState& cont,
    bool disableRouteBudget,
    const std::function<bool(std::uint32_t)>& isEligible,
    const std::function<std::uint32_t(std::uint32_t, Pe32RouteContinuationState&)>& runSlot);

// 0x005405a6..0x00540614: Torus-wrapped octagonal distance between two region coordinates.
std::int32_t pe32CorridorOctagonalDistance(std::int32_t x1,
                                           std::int32_t y1,
                                           std::int32_t x2,
                                           std::int32_t y2,
                                           std::int32_t mapW,
                                           std::int32_t mapH) noexcept;

// 0x005404a0..0x00540550: 1345-slot priority ring buffer for RegionManager corridor repairs.
class Pe32CorridorRingQueue {
public:
    Pe32CorridorRingQueue() noexcept;

    bool enqueue(std::int32_t regionIndex, Pe32CorridorRepairMode mode) noexcept;
    std::optional<Pe32CorridorRingEntry> popNext() noexcept;

    std::uint32_t head() const noexcept { return head_; }
    std::uint32_t tail() const noexcept { return tail_; }
    bool empty() const noexcept { return slots_[head_].regionIndex < 0; }
    void clear() noexcept;

private:
    std::array<Pe32CorridorRingEntry, kPe32CorridorRingCapacity> slots_{};
    std::uint32_t head_ = 0;
    std::uint32_t tail_ = 0;
};

} // namespace mnm::game::simulation
