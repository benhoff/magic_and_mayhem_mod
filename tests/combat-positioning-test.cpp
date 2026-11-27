#include "../game/combat-positioning/positions.hpp"
#include "../reconstruction/combat/control.hpp"
#include <algorithm>
#include <climits>
#include <iostream>
#include <set>
#include <string>
#include <tuple>

namespace cp = mnm::game::combat_positioning;
namespace rec = mnm::reconstruction::combat;
namespace {
unsigned checks = 0;
void require(bool value, const std::string& message) {
    ++checks;
    if (!value) throw std::runtime_error(message);
}
int wrap(int n, int size) { return (n % size + size) % size; }
using Voxel = std::tuple<int, int, int>;
std::set<Voxel> occupied(cp::Cell p, cp::Footprint f, cp::Cell d) {
    std::set<Voxel> out;
    for (unsigned z = 0; z < f.height; ++z)
        for (unsigned y = 0; y < f.width; ++y)
            for (unsigned x = 0; x < f.width; ++x)
                out.emplace(wrap(p.x + int(x), d.x), wrap(p.y + int(y), d.y), p.z + int(z));
    return out;
}
bool intersects(const std::set<Voxel>& a, const std::set<Voxel>& b) {
    return std::any_of(a.begin(), a.end(), [&](const auto& q) { return b.count(q); });
}
cp::Request request(unsigned count = 4, unsigned width = 2, unsigned targetWidth = 1) {
    cp::Request r; r.session = 1; r.target = {{200, 7}, {20, 20, 1}, {targetWidth, 2}};
    for (unsigned i = 0; i < count; ++i)
        r.attackers.push_back({{i, 3}, 11, {int(i % 16) * 3, int(i / 16) * 3 + 2, 1}, {width, 2}});
    return r;
}
cp::Services services(const cp::Request& r) {
    cp::Services s;
    s.standing = [](const auto&, const auto&, auto) { return true; };
    s.attackReach = [d = r.dimensions](const auto& a, const auto& t, auto p) {
        rec::ReachActor attacker{{p.x, p.y, p.z}, p.z * 16, int(a.footprint.width), int(a.footprint.height), {}, 0};
        rec::ReachActor target{{t.position.x, t.position.y, t.position.z}, t.position.z * 16,
                              int(t.footprint.width), int(t.footprint.height), {}, 0};
        return rec::meleeReach(attacker, target, {d.x, d.y, d.z}, [](auto, auto) { return true; }).admitted;
    };
    s.approach = [](const auto&, const auto&, auto) { return true; };
    return s;
}
unsigned assigned(const cp::Plan& p) {
    return unsigned(std::count_if(p.assignments.begin(), p.assignments.end(), [](const auto& a) { return a.position.has_value(); }));
}
void verify(const cp::Request& r, const cp::Services& s, const cp::Plan& p) {
    require(p.session == r.session && p.dimensions == r.dimensions, "plan binding");
    require(p.assignments.size() == r.attackers.size(), "one result per attacker");
    require(p.providerCalls <= r.providerBudget, "bounded providers");
    std::set<Voxel> claims = occupied(r.target.position, r.target.footprint, r.dimensions);
    for (unsigned i = 0; i < p.assignments.size(); ++i) {
        const auto& a = p.assignments[i]; const auto& input = r.attackers[i];
        require(a.actor == input.identity && a.order == input.order && a.footprint == input.footprint, "actor binding/order");
        if (!a.position) {
            require(a.status == cp::Status::waiting && a.wait != cp::WaitReason::none, "explicit waiting without destination");
            continue;
        }
        const auto q = *a.position;
        require(q.x >= 0 && q.x < r.dimensions.x && q.y >= 0 && q.y < r.dimensions.y && q.z == r.target.position.z, "canonical same-layer point");
        require(a.status != cp::Status::waiting && a.wait == cp::WaitReason::none, "assigned status");
        const auto cells = occupied(q, input.footprint, r.dimensions);
        require(!intersects(cells, claims), "whole assigned volumes do not overlap target or peers");
        claims.insert(cells.begin(), cells.end());
        require(s.standing(input, r.target, q) && s.attackReach(input, r.target, q) &&
                (q == input.position || s.approach(input, r.target, q)), "all provider contracts");
    }
}
cp::Plan run(const cp::Request& r, const cp::Services& s, const cp::Plan* previous = nullptr) {
    auto p = cp::allocate(r, s, previous); verify(r, s, p); return p;
}
void geometry() {
    for (unsigned aw : {1u, 2u}) for (unsigned tw : {1u, 2u}) {
        auto r = request(4, aw, tw); auto s = services(r);
        auto p = run(r, s); require(assigned(p) == 4, "four attackers fit");
        auto again = run(r, s, &p);
        for (unsigned i = 0; i < 4; ++i) {
            require(again.assignments[i].position == p.assignments[i].position, "stable repeated assignments");
            require(again.assignments[i].status == cp::Status::retained, "compatible assignment retained");
        }
    }
    // The old one-cell fallback cannot propose this west-side width-two anchor.
    auto r = request(1); auto s = services(r);
    s.standing = [](const auto&, const auto&, auto p) { return p == cp::Cell{18, 20, 1}; };
    auto p = run(r, s);
    require(p.assignments[0].position == cp::Cell{18, 20, 1}, "full attacker width on negative side");
    s.approach = [](const auto&, const auto&, auto) { return false; };
    p = run(r, s);
    require(!assigned(p) && p.assignments[0].wait == cp::WaitReason::noAdmittedPosition, "standing is insufficient without route admission");
    // Diagonal reach provider can veto even a terrain-legal perimeter corner.
    s = services(r);
    s.standing = [](const auto&, const auto&, auto p) { return p == cp::Cell{18, 18, 1}; };
    s.attackReach = [](const auto&, const auto&, auto) { return false; };
    require(!assigned(run(r, s)), "reach veto");
}
void capacityAndPriority() {
    auto r = request(32, 1); auto s = services(r); auto p = run(r, s);
    require(assigned(p) == 8, "one-cell target has eight small positions");
    require(std::count_if(p.assignments.begin(), p.assignments.end(), [](const auto& a) {
        return a.wait == cp::WaitReason::assignedSpaceOccupied;
    }) == 24, "excess attackers wait for occupied assigned space");
    r = request(32, 2); s = services(r); p = run(r, s);
    require(assigned(p) >= 1 && assigned(p) <= 4, "large attackers have bounded capacity");
    // One admitted anchor: larger footprint wins independent of caller ordering.
    r = request(2, 1); r.attackers[1].footprint.width = 2; s = services(r);
    s.standing = [](const auto&, const auto&, auto q) { return q == cp::Cell{21, 20, 1}; };
    p = run(r, s);
    require(!p.assignments[0].position && p.assignments[1].position, "large-footprint allocation first");
    std::reverse(r.attackers.begin(), r.attackers.end());
    auto reversed = run(r, s);
    require(reversed.assignments[0].position == p.assignments[1].position &&
            reversed.assignments[1].position == p.assignments[0].position, "input ordering does not choose winner");
    // Current contact outranks a larger incoming attacker.
    r = request(2, 1); r.attackers[0].position = {21, 20, 1}; r.attackers[1].footprint.width = 2;
    s = services(r); s.standing = [](const auto&, const auto&, auto q) { return q == cp::Cell{21, 20, 1}; };
    s.approach = [](const auto&, const auto&, auto) { return false; };
    p = run(r, s);
    require(p.assignments[0].status == cp::Status::holding && !p.assignments[1].position, "holding requires no route and wins");
}
void lifetimeAndObstructions() {
    auto r = request(); auto s = services(r); const auto original = run(r, s);
    for (unsigned variation = 0; variation < 8; ++variation) {
        auto next = r;
        switch (variation) {
        case 0: ++next.session; break;
        case 1: ++next.target.identity.generation; break;
        case 2: ++next.target.position.x; break;
        case 3: ++next.target.footprint.width; break;
        case 4: ++next.dimensions.x; break;
        case 5: ++next.attackers[0].identity.generation; break;
        case 6: ++next.attackers[0].order; break;
        case 7: next.attackers[0].footprint.width = 1; break;
        }
        auto p = run(next, services(next), &original);
        require(p.assignments[0].status != cp::Status::retained, "changed binding expires old assignment");
    }
    // A wall removes the old anchor; the others retain their claims.
    auto s2 = s;
    const auto blocked = *original.assignments[0].position;
    s2.standing = [blocked](const auto&, const auto&, auto q) { return !(q == blocked); };
    auto changed = run(r, s2, &original);
    require(changed.assignments[0].position != original.assignments[0].position, "invalid old anchor not retained");
    for (unsigned i = 1; i < 4; ++i) require(changed.assignments[i].position == original.assignments[i].position, "unaffected retained positions");
    // New attacker occupies an old planned position: current melee contact wins.
    auto arrival = r; arrival.attackers[1].position = blocked;
    auto p = run(arrival, services(arrival), &original);
    require(p.assignments[1].status == cp::Status::holding && p.assignments[0].position != blocked, "current occupancy beats planned claim");
    // Removing an actor releases capacity without shuffling survivors.
    auto crowded = request(12, 1); auto cs = services(crowded); auto full = run(crowded, cs);
    auto departing = std::find_if(full.assignments.begin(), full.assignments.end(), [](const auto& a) { return bool(a.position); });
    const auto slot = departing->actor.slot;
    crowded.attackers.erase(std::remove_if(crowded.attackers.begin(), crowded.attackers.end(), [slot](const auto& a) { return a.identity.slot == slot; }), crowded.attackers.end());
    auto replacement = run(crowded, cs, &full); require(assigned(replacement) == 8, "departure releases one position");
    unsigned retained = 0;
    for (const auto& a : replacement.assignments) retained += a.status == cp::Status::retained;
    require(retained == 7, "seven survivors stay while a waiting attacker advances");
    // Malformed prior output is never trusted as current admission.
    auto bad = original; bad.assignments[0].position = cp::Cell{INT_MIN, INT_MAX, INT_MIN};
    run(r, s, &bad);
    bad = original; bad.assignments[0].status = cp::Status(99); run(r, s, &bad);
    bad = original; bad.assignments.push_back(bad.assignments[0]);
    p = run(r, s, &bad); require(p.assignments[0].status == cp::Status::assigned, "ambiguous prior identities ignored");
}
void seamsAndWall() {
    for (int size : {4, 5, 16, 64, 256}) for (unsigned aw : {1u, 2u}) for (unsigned tw : {1u, 2u}) {
        auto r = request(1, aw, tw); r.dimensions = {size, size, 8}; r.target.position = {0, 0, 1};
        r.attackers[0].position = {2, 2, 1}; auto s = services(r); auto p = run(r, s);
        require(assigned(p) == 1, "seam/minimum-map assignment");
    }
    auto r = request(12, 1, 2); r.target.position.x = 0; auto s = services(r);
    s.standing = [](const auto&, const auto&, auto p) { return p.x < 3; };
    auto p = run(r, s);
    for (const auto& a : p.assignments) if (a.position) require(a.position->x < 3, "wall constrains usable perimeter");
    // Test actual footprint clearance, not just the anchor: a two-cell body at
    // x=21 would enter the wall at x=22 even though its anchor is clear.
    r = request(1, 2); s = services(r);
    s.standing = [d = r.dimensions](const auto& a, const auto&, auto q) {
        const auto voxels = occupied(q, a.footprint, d);
        return std::none_of(voxels.begin(), voxels.end(), [](const auto& v) { return std::get<0>(v) >= 22; });
    };
    run(r, s);
    // Independently exhaust each map cell as the sole allowed goal. All cells
    // admitted by the existing reach helper must be discoverable, on every
    // footprint pair, including negative-side anchors and wrapped corners.
    for (unsigned aw : {1u, 2u}) for (unsigned tw : {1u, 2u}) {
        auto q = request(1, aw, tw); q.dimensions = {8, 8, 8}; q.target.position = {0, 0, 1};
        q.attackers[0].position = {3, 3, 1}; auto qs = services(q);
        for (int y = 0; y < 8; ++y) for (int x = 0; x < 8; ++x) {
            cp::Cell candidate{x, y, 1};
            const bool expected = qs.attackReach(q.attackers[0], q.target, candidate) &&
                !intersects(occupied(candidate, q.attackers[0].footprint, q.dimensions),
                            occupied(q.target.position, q.target.footprint, q.dimensions));
            auto only = qs; only.standing = [candidate](const auto&, const auto&, auto at) { return at == candidate; };
            require(bool(assigned(run(q, only))) == expected, "complete perimeter matches independent reach oracle");
        }
    }
    // Exhaust all target locations on a small torus and all width pairs. The
    // independent voxel oracle checks overlap, including both wrapped edges.
    for (int x = 0; x < 8; ++x) for (int y = 0; y < 8; ++y)
        for (unsigned aw : {1u, 2u}) for (unsigned tw : {1u, 2u}) {
            auto q = request(1, aw, tw); q.dimensions = {8, 8, 8}; q.target.position = {x, y, 1};
            q.attackers[0].position = {wrap(x + 3, 8), wrap(y + 3, 8), 1};
            auto qs = services(q); require(assigned(run(q, qs)) == 1, "exhaustive torus footprint placement");
        }
}
template<class Exception, class F> void rejects(F operation, const std::string& message) {
    try { operation(); } catch (const Exception&) { require(true, message); return; }
    require(false, message);
}
void failures() {
    const auto r = request(); const auto s = services(r); const auto previous = run(r, s);
    for (unsigned variation = 0; variation < 15; ++variation) {
        auto q = r;
        switch (variation) {
        case 0: q.session = 0; break;
        case 1: q.target.identity.generation = 0; break;
        case 2: q.attackers.clear(); break;
        case 3: q = request(33); break;
        case 4: q.providerBudget = cp::maxProviderCalls + 1; break;
        case 5: q.dimensions.x = INT_MIN; break;
        case 6: q.dimensions.z = 33; break;
        case 7: q.target.position.x = INT_MAX; break;
        case 8: q.attackers[0].footprint.width = 3; break;
        case 9: q.attackers[0].position.z = 2; break;
        case 10: q.attackers[0].order = 0; break;
        case 11: q.attackers[0].identity.generation = 0; break;
        case 12: q.attackers[0].identity.slot = q.target.identity.slot; break;
        case 13: q.attackers[0].identity = q.attackers[1].identity; break;
        case 14: q.attackers[0].position = q.attackers[1].position; break;
        }
        rejects<std::invalid_argument>([&] { cp::allocate(q, s, &previous); }, "invalid snapshot rejected");
    }
    for (unsigned i = 0; i < 3; ++i) {
        auto missing = s;
        if (!i) missing.standing = {}; else if (i == 1) missing.attackReach = {}; else missing.approach = {};
        rejects<std::invalid_argument>([&] { cp::allocate(r, missing); }, "required provider");
    }
    // Every possible budget cut refuses without returning a partial plan, and
    // does not mutate the prior accepted plan or invoke excess callbacks.
    for (unsigned cut = 0; cut < previous.providerCalls; ++cut) {
        auto limited = r; limited.providerBudget = cut;
        unsigned calls = 0; auto counted = s;
        const auto wrapProvider = [&](auto provider) {
            return [&, provider](const auto& a, const auto& t, auto p) { ++calls; return provider(a, t, p); };
        };
        counted.standing = wrapProvider(s.standing); counted.attackReach = wrapProvider(s.attackReach); counted.approach = wrapProvider(s.approach);
        rejects<cp::BudgetExhausted>([&] { cp::allocate(limited, counted); }, "atomic budget exhaustion");
        require(calls == cut, "provider calls stop at exact budget");
    }
    auto exact = r; exact.providerBudget = previous.providerCalls;
    require(assigned(run(exact, s)) == assigned(previous), "exact budget succeeds");
    auto throwing = s; throwing.approach = [](const auto&, const auto&, auto) -> bool { throw std::logic_error("provider refused"); };
    rejects<std::logic_error>([&] { cp::allocate(r, throwing, &previous); }, "provider exception propagates atomically");
    auto after = run(r, s, &previous);
    for (unsigned i = 0; i < after.assignments.size(); ++i)
        require(after.assignments[i].position == previous.assignments[i].position, "failure leaves prior usable");
}
}
void crossLayer() {
    auto r=request(1);auto s=services(r);r.attackers[0].position.z=0;
    rejects<std::invalid_argument>([&]{cp::allocate(r,s);},"cross-layer default remains refused");
    r.crossLayerApproach=true;auto p=cp::allocate(r,s);
    require(p.assignments[0].position&&p.assignments[0].position->z==r.target.position.z,"explicit cross-layer arrival uses target layer");
    r.attackers[0].position={18,20,0};s.approach=[](const auto&,const auto&,auto)->bool{throw std::logic_error("holding needs no route");};
    p=cp::allocate(r,s);require(p.assignments[0].status==cp::Status::holding,"admitted current melee contact at different height is retained");
    r.attackers[0].footprint.height=5;r.attackers[0].position.z=4;
    rejects<std::invalid_argument>([&]{cp::allocate(r,s);},"cross-layer flag does not bypass full height bounds");
}
void wideTargetLayers() {
    auto r = request(2, 2, 2);
    r.target.position.z = 2;
    r.target.footprint.height = 3;
    r.crossLayerApproach = true;
    auto s = services(r);
    const cp::Cell nearSide{18, 20, 1}, farSide{22, 20, 3}, level{18, 20, 2};
    s.standing = [&](const auto& a, const auto&, auto p) {
        return a.identity.slot == 0 ? p == nearSide : p == farSide;
    };
    require(!assigned(cp::allocate(r, s)), "ordinary approach offers only the target layer");
    r.largeTargetAdjacentLayers = true;
    const auto split = cp::allocate(r, s);
    require(split.assignments[0].position == nearSide && split.assignments[1].position == farSide,
            "large target offers certified approaches above and below");
    const auto first = occupied(nearSide, r.attackers[0].footprint, r.dimensions);
    const auto second = occupied(farSide, r.attackers[1].footprint, r.dimensions);
    const auto target = occupied(r.target.position, r.target.footprint, r.dimensions);
    require(!intersects(first, second) && !intersects(first, target) && !intersects(second, target),
            "adjacent-layer endpoints leave both full footprints and target clear");

    s.standing = [&](const auto& a, const auto&, auto p) {
        return a.identity.slot == 0 ? p == nearSide || p == level : p == farSide;
    };
    require(cp::allocate(r, s).assignments[0].position == level, "fresh approach prefers the target layer");
    require(cp::allocate(r, s, &split).assignments[0].position == nearSide,
            "existing certified adjacent-layer destination remains stable");

    s.approach = [&](const auto&, const auto&, auto p) { return p != level; };
    require(cp::allocate(r, s).assignments[0].position == nearSide, "no route on the target layer allows a fallback");
    auto overlapServices = services(r);
    overlapServices.standing = [&](const auto& a, const auto&, auto p) {
        return a.identity.slot == 0 ? p == nearSide : p == level;
    };
    const auto stacked = cp::allocate(r, overlapServices);
    require(stacked.assignments[0].position == nearSide && !stacked.assignments[1].position,
            "different anchor layers still conflict when body volumes intersect");

    s.attackReach = [](const auto&, const auto&, auto) { return false; };
    require(!assigned(cp::allocate(r, s)), "standing and path never override melee reach");

    auto small = r;
    small.target.footprint.width = 1;
    auto smallServices = services(small);
    smallServices.standing = [&](const auto&, const auto&, auto p) { return p == nearSide; };
    require(!assigned(cp::allocate(small, smallServices)), "narrow target gains no adjacent-layer destinations");
}
int main() {
    try {
        geometry(); capacityAndPriority(); lifetimeAndObstructions(); seamsAndWall(); failures(); crossLayer(); wideTargetLayers();
        std::cout << "{\"success\":true,\"checks\":" << checks << ",\"scope\":\"offline stationary combat position allocation\"}\n";
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
