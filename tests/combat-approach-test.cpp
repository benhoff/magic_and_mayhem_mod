#include "../game/combat-approach/approach.hpp"
#include <algorithm>
#include <deque>
#include <iostream>
#include <map>
#include <set>
#include <tuple>

namespace ca = mnm::game::combat_approach;
namespace cp = mnm::game::combat_positioning;
namespace {
unsigned checks = 0;
void require(bool value, const char* reason) {
    ++checks;
    if (!value) throw std::runtime_error(reason);
}
template<class F> void invalid(F&& f) {
    bool caught = false;
    try { f(); } catch (const std::invalid_argument&) { caught = true; }
    require(caught, "invalid request/provider result refused");
}
using Key = std::tuple<int, int, int>;
Key key(cp::Cell p) { return {p.x, p.y, p.z}; }
int wrap(int x, int n) { return (x % n + n) % n; }
bool overlaps(cp::Cell a, cp::Footprint af, cp::Cell b, cp::Footprint bf, cp::Cell d) {
    std::set<Key> voxels;
    for (unsigned z = 0; z < af.height; ++z) for (unsigned y = 0; y < af.width; ++y)
        for (unsigned x = 0; x < af.width; ++x)
            voxels.emplace(wrap(a.x + int(x), d.x), wrap(a.y + int(y), d.y), a.z + int(z));
    for (unsigned z = 0; z < bf.height; ++z) for (unsigned y = 0; y < bf.width; ++y)
        for (unsigned x = 0; x < bf.width; ++x)
            if (voxels.count({wrap(b.x + int(x), d.x), wrap(b.y + int(y), d.y), b.z + int(z)})) return true;
    return false;
}
ca::Request request(unsigned count = 2) {
    ca::Request r; r.environment = 1; r.positions.session = 10;
    r.positions.dimensions = {12, 12, 6};
    r.positions.target = {{90, 7}, {8, 6, 1}, {1, 2}};
    for (unsigned i = 0; i < count; ++i)
        r.positions.attackers.push_back({{i, 3}, 11, {1, 3 + int(i) * 4, 1}, {2, 2}});
    return r;
}
struct Graph {
    ca::Request input;
    bool gate = false;
    unsigned calls = 0, routes = 0;
    std::map<std::uint32_t, std::set<Key>> certified{};
    bool free(const cp::Attacker& actor, cp::Cell p) const {
        auto d = input.positions.dimensions;
        if (p.z < 0 || p.z + int(actor.footprint.height) > d.z) return false;
        for (unsigned y = 0; y < actor.footprint.width; ++y)
            for (unsigned x = 0; x < actor.footprint.width; ++x) {
                const int xx = wrap(p.x + int(x), d.x), yy = wrap(p.y + int(y), d.y);
                if (xx == 0 || (xx == 5 && !(gate && yy >= 4 && yy <= 7))) return false;
            }
        const auto& t = input.positions.target;
        if (overlaps(p, actor.footprint, t.position, t.footprint, d)) return false;
        for (const auto& peer : input.positions.attackers)
            if (!(actor.identity == peer.identity) && overlaps(p, actor.footprint, peer.position, peer.footprint, d)) return false;
        return true;
    }
    ca::Services services() {
        return {
            [&](const auto& a, const auto&, auto p) { ++calls; return free(a, p); },
            [&](const auto&, const auto&, auto) { ++calls; return true; },
            [&](const auto& a, const auto&, auto goal, unsigned offer) {
                ++calls; ++routes;
                // Independent cardinal graph over whole footprints. A completed
                // search can certify blocked only in this authored graph domain.
                const auto d = input.positions.dimensions;
                std::deque<cp::Cell> queue{a.position}; std::set<Key> seen{key(a.position)};
                unsigned work = 0;
                while (!queue.empty() && work < offer) {
                    auto from = queue.front(); queue.pop_front(); ++work;
                    if (from == goal) { certified[a.identity.slot].insert(key(goal)); return ca::RouteResult{ca::Verdict::reachable, work}; }
                    for (const auto& [dx, dy] : {std::pair{1,0}, {-1,0}, {0,1}, {0,-1}}) {
                        cp::Cell to{wrap(from.x + dx, d.x), wrap(from.y + dy, d.y), from.z};
                        if (free(a, to) && seen.insert(key(to)).second) queue.push_back(to);
                    }
                }
                return ca::RouteResult{queue.empty() ? ca::Verdict::blocked : ca::Verdict::pending, work};
            }};
    }
};
void verify(const ca::Request& r, const ca::Result& result) {
    require(result.target.identity == r.positions.target.identity && result.target.position == r.positions.target.position,
            "enemy intent preserved");
    require(result.intents.size() == r.positions.attackers.size(), "one intent per actor");
    require(result.routeWork <= r.routeBudget && result.providerCalls <= r.positions.providerBudget, "global work bounds");
    for (unsigned i = 0; i < result.intents.size(); ++i) {
        const auto& intent = result.intents[i]; const auto& a = r.positions.attackers[i];
        require(intent.actor == a.identity && intent.order == a.order, "actor/order identity retained");
        require(bool(intent.destination) == (intent.phase == ca::Phase::holding || intent.phase == ca::Phase::approaching),
                "blocked/planning/waiting never issue a destination");
        if (intent.destination) for (unsigned j = 0; j < i; ++j)
            if (result.intents[j].destination)
                require(!overlaps(*intent.destination, a.footprint, *result.intents[j].destination,
                                 r.positions.attackers[j].footprint, r.positions.dimensions), "endpoint claims do not overlap");
    }
}
void blockedAndGate() {
    auto r = request(); Graph graph{r}; auto services = graph.services(); ca::Controller controller;
    auto result = controller.update(r, services); verify(r, result);
    for (const auto& intent : result.intents) require(intent.phase == ca::Phase::blocked, "closed toroidal wall blocks both large actors");
    const auto calls = graph.calls;
    for (unsigned i = 0; i < 100; ++i) {
        result = controller.update(r, services); verify(r, result);
        require(result.reused && !result.providerCalls && !result.routeWork, "unchanged blocked snapshot performs no retry");
    }
    require(graph.calls == calls, "no provider work over unchanged blocked frames");
    ++r.environment; graph.input = r; graph.gate = true;
    result = controller.update(r, services); verify(r, result);
    for (const auto& intent : result.intents) {
        require(intent.phase == ca::Phase::approaching && bool(intent.destination), "environment change opens a certified route");
        require(graph.certified[intent.actor.slot].count(key(*intent.destination)), "selected endpoint has a completed graph path");
    }
    auto old = result; old.intents[0].destination = cp::Cell{0, 0, 0};
    result = controller.update(r, services); require(result.reused && result.intents[0].destination != old.intents[0].destination,
                                                   "returned values cannot mutate private cached state");
    ++r.environment; graph.input = r; graph.gate = false;
    result = controller.update(r, services);
    for (const auto& intent : result.intents) require(intent.phase == ca::Phase::blocked && !intent.destination, "closed gate revokes previously certified goals");
    controller.clear(); result = controller.update(r, services); require(!result.reused, "cancellation/session teardown clears state");
}
ca::Services simple(ca::Verdict verdict = ca::Verdict::reachable) {
    return {[](const auto&, const auto&, auto) { return true; },
            [](const auto&, const auto&, auto) { return true; },
            [verdict](const auto&, const auto&, auto, unsigned) { return ca::RouteResult{verdict, 0}; }};
}
void budgetAndFailure() {
    auto r = request(1); ca::Controller controller; auto services = simple(ca::Verdict::blocked);
    auto result = controller.update(r, services); require(result.intents[0].phase == ca::Phase::blocked, "completed provider refusal blocks");
    auto changed = r; ++changed.environment; changed.routeBudget = 3;
    unsigned used = 0;
    services.approach = [&](const auto&, const auto&, auto, unsigned offer) {
        ++used; require(offer == 3, "whole update allowance offered once"); return ca::RouteResult{ca::Verdict::pending, offer};
    };
    result = controller.update(changed, services); verify(changed, result);
    require(result.routeWork == 3 && used == 1 && result.intents[0].phase == ca::Phase::planning, "pending work never becomes an unreachable verdict");
    result = controller.update(changed, services); require(!result.reused && used == 2, "unfinished planning remains eligible for explicit continuation");
    changed.routeBudget = 0; result = controller.update(changed, services);
    require(result.intents[0].phase == ca::Phase::planning && result.routeWork == 0 && used == 2, "zero work does not call route provider or mark blocked");
    changed.routeBudget = 10;
    services.approach = [](const auto&, const auto&, auto, unsigned offer) { return ca::RouteResult{ca::Verdict::reachable, offer + 1}; };
    invalid([&] { controller.update(changed, services); });
    services.approach = [](const auto&, const auto&, auto, unsigned) { return ca::RouteResult{static_cast<ca::Verdict>(99), 0}; };
    invalid([&] { controller.update(changed, services); });
    services.approach = [](const auto&, const auto&, auto, unsigned) -> ca::RouteResult { throw std::logic_error("provider failed"); };
    bool caught = false; try { controller.update(changed, services); } catch (const std::logic_error&) { caught = true; }
    require(caught, "provider exception propagates");
    // The latest successful zero-budget planning state, not the older settled
    // result, survives all three provider failures. Fresh computation is needed.
    result = controller.update(changed, simple()); require(!result.reused && result.intents[0].destination.has_value(), "provider failures do not commit partial state");
    auto stable = controller.update(changed, simple()); require(stable.reused, "settled positive assignment is cached");
    auto low = changed; low.positions.providerBudget = 0;
    bool budget = false; try { controller.update(low, simple()); } catch (const cp::BudgetExhausted&) { budget = true; }
    require(budget && controller.update(changed, simple()).reused, "allocator budget failure leaves completed state intact");
}
void invalidationAndRetention() {
    const auto r = request(); const auto services = simple();
    const auto change = [&](auto mutate) {
        ca::Controller controller; const auto before = controller.update(r, services);
        auto next = r; mutate(next); const auto after = controller.update(next, services);
        verify(next, after); require(!after.reused, "changed binding triggers fresh validation");
        require(controller.update(next, services).reused, "new completed binding becomes stable");
        return std::pair{before, after};
    };
    change([](auto& n) { ++n.environment; }); change([](auto& n) { ++n.positions.session; });
    change([](auto& n) { ++n.positions.target.identity.generation; });
    change([](auto& n) { ++n.positions.target.identity.slot; });
    change([](auto& n) { ++n.positions.target.position.y; });
    change([](auto& n) { n.positions.target.footprint.height = 3; });
    change([](auto& n) { n.positions.largeTargetAdjacentLayers = true; });
    change([](auto& n) { n.positions.dimensions.x = 13; });
    change([](auto& n) { ++n.positions.attackers[0].identity.generation; });
    change([](auto& n) { n.positions.attackers[0].identity.slot = 4; });
    change([](auto& n) { ++n.positions.attackers[0].order; });
    change([](auto& n) { --n.positions.attackers[0].position.y; });
    change([](auto& n) { n.positions.attackers[0].footprint.height = 3; });
    change([](auto& n) { --n.positions.providerBudget; }); change([](auto& n) { --n.routeBudget; });
    change([](auto& n) { n.positions.crossLayerApproach=true; });
    auto permutation = change([](auto& n) { std::reverse(n.positions.attackers.begin(), n.positions.attackers.end()); });
    require(permutation.first.intents[0].destination == permutation.second.intents[1].destination,
            "input permutation keeps valid identity-bound endpoints");
    auto departure = change([](auto& n) { n.positions.attackers.pop_back(); });
    require(departure.first.intents[0].destination == departure.second.intents[0].destination, "departure releases claims without shuffling survivor");
    ca::Controller controller; auto before = controller.update(r, services);
    auto next = r; ++next.environment;
    auto excluding = services; const auto forbidden = before.intents[0].destination;
    excluding.standing = [forbidden](const auto&, const auto&, auto p) { return p != *forbidden; };
    auto after = controller.update(next, excluding); require(after.intents[0].destination != forbidden, "changed geometry rechecks retained endpoint");
    auto holding = request(1); holding.positions.attackers[0].position = {6, 6, 1}; holding.routeBudget = 0;
    after = controller.update(holding, services); require(after.intents[0].phase == ca::Phase::holding && !after.routeWork, "current usable melee position needs no route search");
    for (unsigned which = 0; which < 7; ++which) {
        auto bad = holding; auto badServices = services;
        if (which == 0) bad.environment = 0;
        if (which == 1) bad.routeBudget = ca::maxRouteWork + 1;
        if (which == 2) bad.positions.target.identity.generation = 0;
        if (which == 3) bad.positions.attackers[0].order = 0;
        if (which == 4) badServices.standing = {};
        if (which == 5) badServices.attackReach = {};
        if (which == 6) badServices.approach = {};
        invalid([&] { controller.update(bad, badServices); });
        require(controller.update(holding, services).reused, "invalid update preserves prior completed state");
    }
}
void contention() {
    auto r = request(); auto services = simple(); ca::Controller controller;
    services.standing = [](const auto&, const auto&, auto p) { return p == cp::Cell{6, 6, 1}; };
    auto result = controller.update(r, services); verify(r, result);
    require(result.intents[0].phase == ca::Phase::approaching && result.intents[1].phase == ca::Phase::waitingForSpace,
            "known reachable but reserved endpoint is contention, not unreachable");
    require(controller.update(r, services).reused, "unchanged capacity wait performs no retries");
    r.positions.attackers.erase(r.positions.attackers.begin());
    result = controller.update(r, services); require(result.intents[0].phase == ca::Phase::approaching, "departed claimant frees waiting actor");
}
void sharedBudgetAndAlternate() {
    auto r = request(); r.routeBudget = 2; auto services = simple(); ca::Controller controller;
    std::vector<unsigned> offers;
    services.approach = [&](const auto&, const auto&, auto, unsigned offer) {
        offers.push_back(offer); return ca::RouteResult{ca::Verdict::blocked, 1};
    };
    auto result = controller.update(r, services); verify(r, result);
    require(offers == std::vector<unsigned>{2, 1} && result.routeWork == 2, "one charged work pool covers the entire cohort");
    for (const auto& intent : result.intents)
        require(intent.phase == ca::Phase::planning, "partially checked candidates are not completed blockage");
    r = request(1); controller.clear(); unsigned routes = 0;
    std::optional<cp::Cell> incomplete;
    services.approach = [&](const auto&, const auto&, auto goal, unsigned) {
        ++routes;
        if (routes == 1) { incomplete = goal; return ca::RouteResult{ca::Verdict::pending, 1}; }
        return ca::RouteResult{ca::Verdict::reachable, 1};
    };
    result = controller.update(r, services); verify(r, result);
    require(result.intents[0].phase == ca::Phase::approaching && result.intents[0].destination != incomplete,
            "nearest incomplete route yields to a positively certified alternate");
    require(controller.update(r, services).reused && routes == 2, "a certified usable endpoint stays stable despite an unselected pending candidate");
}
}
int main() {
    try {
        blockedAndGate(); budgetAndFailure(); invalidationAndRetention(); contention(); sharedBudgetAndAlternate();
        std::cout << "{\"success\":true,\"checks\":" << checks << "}\n"; return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
