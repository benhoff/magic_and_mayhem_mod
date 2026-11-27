#include "approach.hpp"
#include <algorithm>
#include <map>
#include <type_traits>
#include <utility>

namespace mnm::game::combat_approach {
namespace {
bool same(const Request& a, const Request& b) {
    const auto& x = a.positions; const auto& y = b.positions;
    if (a.environment != b.environment || a.routeBudget != b.routeBudget ||
        x.crossLayerApproach != y.crossLayerApproach ||
        x.largeTargetAdjacentLayers != y.largeTargetAdjacentLayers ||
        x.session != y.session || x.providerBudget != y.providerBudget ||
        x.dimensions != y.dimensions || !(x.target.identity == y.target.identity) ||
        x.target.position != y.target.position || !(x.target.footprint == y.target.footprint) ||
        x.attackers.size() != y.attackers.size()) return false;
    for (unsigned i = 0; i < x.attackers.size(); ++i) {
        const auto& p = x.attackers[i]; const auto& q = y.attackers[i];
        if (!(p.identity == q.identity) || p.order != q.order ||
            p.position != q.position || !(p.footprint == q.footprint)) return false;
    }
    return true;
}
}
Result Controller::update(const Request& request, const Services& services) {
    if (!request.environment || request.routeBudget > maxRouteWork ||
        !services.standing || !services.attackReach || !services.approach)
        throw std::invalid_argument("unsupported combat approach request");
    if (state_ && state_->reusable && same(request, state_->request)) {
        auto result = state_->result;
        result.providerCalls = result.routeWork = 0; result.reused = true;
        return result;
    }
    unsigned work = 0;
    std::map<std::uint32_t, bool> pending;
    positions::Services providers{services.standing, services.attackReach, {}};
    providers.approach = [&](const auto& actor, const auto& target, auto goal) {
        const auto offer = request.routeBudget - work;
        if (!offer) { pending[actor.identity.slot] = true; return false; }
        const auto result = services.approach(actor, target, goal, offer);
        if (result.work > offer ||
            (result.verdict != Verdict::reachable && result.verdict != Verdict::blocked &&
             result.verdict != Verdict::pending))
            throw std::invalid_argument("invalid combat route provider result");
        work += result.work;
        if (result.verdict == Verdict::pending) pending[actor.identity.slot] = true;
        return result.verdict == Verdict::reachable;
    };
    // Environment-only invalidation still lets the allocator retain a destination
    // after fresh checks. Session/identity/order/profile changes invalidate it there.
    auto plan = positions::allocate(request.positions, providers, state_ ? &state_->plan : nullptr);
    Result result{request.positions.target, {}, plan.providerCalls, work, false};
    bool reusable = true;
    for (const auto& assignment : plan.assignments) {
        auto phase = Phase::blocked;
        if (assignment.status == positions::Status::holding) phase = Phase::holding;
        else if (assignment.position) phase = Phase::approaching;
        else if (pending[assignment.actor.slot]) { phase = Phase::planning; reusable = false; }
        else if (assignment.wait == positions::WaitReason::assignedSpaceOccupied) phase = Phase::waitingForSpace;
        result.intents.push_back({assignment.actor, assignment.order, phase, assignment.position});
    }
    // Prepare every potentially allocating copy before committing private state.
    // Returning the independently owned result cannot expose/mutate cached plans.
    State next{request, std::move(plan), result, reusable};
    static_assert(std::is_nothrow_move_assignable_v<decltype(state_)>);
    state_ = std::move(next);
    return result;
}
void Controller::clear() noexcept { state_.reset(); }
}
