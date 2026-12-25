#include "pe32_pathfinding_scheduler.hpp"

#include <algorithm>
#include <cstdlib>
#include <limits>

namespace mnm::game::simulation {

bool pe32ContPrepareSearch(Pe32RouteContinuationState& state,
                           const Pe32RouteContinuationKey& key,
                           bool allowRegional) noexcept {
    if (state.active && state.key == key) {
        return true;
    }
    state.requestBudget = pe32ContRequestBudget(key.searchMode, allowRegional);
    return false;
}

Pe32ContStepOutcome pe32ContStepTransition(std::int32_t tickBudget,
                                           std::int32_t reqBudget,
                                           std::int32_t remainingAfterSearch,
                                           bool pathValid) noexcept {
    auto clampI32 = [](std::int64_t v) noexcept -> std::int32_t {
        return static_cast<std::int32_t>(std::clamp<std::int64_t>(
            v, std::numeric_limits<std::int32_t>::min(),
            std::numeric_limits<std::int32_t>::max()));
    };
    const std::int64_t sliceBudget = std::min<std::int64_t>(tickBudget, reqBudget);
    const std::int64_t used = sliceBudget - static_cast<std::int64_t>(remainingAfterSearch);
    const std::int32_t nextReq = clampI32(static_cast<std::int64_t>(reqBudget) - used);
    const std::int32_t nextTick = clampI32(static_cast<std::int64_t>(tickBudget) - used);
    const bool saveCont = (nextTick <= 0) && (nextReq > 0);
    const std::uint32_t rc = saveCont
                                 ? kPe32RouteResultContinue
                                 : (pathValid ? kPe32RouteResultReady : kPe32RouteResultFailed);
    return Pe32ContStepOutcome{nextTick, nextReq, saveCont, rc};
}

Pe32ContStepOutcome pe32ContApplyStepResult(Pe32RouteContinuationState& state,
                                            const Pe32RouteContinuationKey& key,
                                            std::int32_t remainingAfterSearch,
                                            bool pathValid) noexcept {
    const auto out =
        pe32ContStepTransition(state.tickBudget, state.requestBudget, remainingAfterSearch, pathValid);
    state.tickBudget = out.nextTickBudget;
    state.requestBudget = out.nextRequestBudget;
    if (out.saveContinuation) {
        state.active = true;
        state.key = key;
    } else {
        state.active = false;
    }
    return out;
}

Pe32RoundRobinPassResult pe32SchedRunRoundRobinPass(
    std::uint32_t activeLimit,
    Pe32RoundRobinSchedulerState& sched,
    Pe32RouteContinuationState& cont,
    bool disableRouteBudget,
    const std::function<bool(std::uint32_t)>& isEligible,
    const std::function<std::uint32_t(std::uint32_t, Pe32RouteContinuationState&)>& runSlot) {
    Pe32RoundRobinPassResult result{};
    cont.tickBudget = static_cast<std::int32_t>(pe32SchedTickRouteBudget(disableRouteBudget));
    if (activeLimit == 0u)
        return result;

    while (!result.wrapped && cont.tickBudget > 0) {
        const std::uint32_t slot = sched.cursor;
        ++result.slotsVisited;
        std::uint32_t rc = 0u;
        if (slot < activeLimit && isEligible && isEligible(slot)) {
            ++result.slotsInvoked;
            if (runSlot)
                rc = runSlot(slot, cont);
            // 0x0052a7e0..0x0052a7f8: if rc == 0 and active != 0, clear active;
            // if active remains non-zero, break immediately WITHOUT advancing cursor!
            if (rc == 0u && cont.active)
                cont.active = false;
            if (cont.active) {
                result.stoppedOnContinuation = true;
                break;
            }
        }
        // 0x0052a7fa..0x0052a820: advance cursor; wrap to 0 setting wrapped=true.
        ++sched.cursor;
        if (sched.cursor >= activeLimit) {
            sched.cursor = 0u;
            result.wrapped = true;
        }
        if (rc != 0u) {
            result.stoppedOnYield = true;
            break;
        }
    }
    return result;
}

std::int32_t pe32CorridorOctagonalDistance(std::int32_t x1,
                                           std::int32_t y1,
                                           std::int32_t x2,
                                           std::int32_t y2,
                                           std::int32_t mapW,
                                           std::int32_t mapH) noexcept {
    auto abs64 = [](std::int64_t v) noexcept { return v < 0 ? -v : v; };
    std::int64_t dx = abs64(static_cast<std::int64_t>(x1) - static_cast<std::int64_t>(x2));
    if (mapW > 0) {
        dx %= static_cast<std::int64_t>(mapW);
        if (dx > (mapW / 2))
            dx = static_cast<std::int64_t>(mapW) - dx;
    }
    std::int64_t dy = abs64(static_cast<std::int64_t>(y1) - static_cast<std::int64_t>(y2));
    if (mapH > 0) {
        dy %= static_cast<std::int64_t>(mapH);
        if (dy > (mapH / 2))
            dy = static_cast<std::int64_t>(mapH) - dy;
    }
    const std::int64_t oct = (dx > dy) ? ((dy + dx * 2) / 2) : ((dx + dy * 2) / 2);
    return static_cast<std::int32_t>(std::clamp<std::int64_t>(
        oct, std::numeric_limits<std::int32_t>::min(),
        std::numeric_limits<std::int32_t>::max()));
}

Pe32CorridorRingQueue::Pe32CorridorRingQueue() noexcept {
    clear();
}

void Pe32CorridorRingQueue::clear() noexcept {
    for (auto& slot : slots_)
        slot = Pe32CorridorRingEntry{-1, Pe32CorridorRepairMode::None};
    head_ = 0u;
    tail_ = 0u;
}

bool Pe32CorridorRingQueue::enqueue(std::int32_t regionIndex,
                                    Pe32CorridorRepairMode mode) noexcept {
    if (regionIndex < 0)
        return false;
    if (slots_[tail_].regionIndex >= 0)
        return false; // Ring full (all 1345 slots occupied)
    slots_[tail_] = Pe32CorridorRingEntry{regionIndex, mode};
    tail_ = pe32CorridorRingAdvance(tail_);
    return true;
}

std::optional<Pe32CorridorRingEntry> Pe32CorridorRingQueue::popNext() noexcept {
    if (slots_[head_].regionIndex < 0)
        return std::nullopt;
    const auto entry = slots_[head_];
    slots_[head_] = Pe32CorridorRingEntry{-1, Pe32CorridorRepairMode::None};
    head_ = pe32CorridorRingAdvance(head_);
    return entry;
}

} // namespace mnm::game::simulation
