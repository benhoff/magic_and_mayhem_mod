#include "owner_brain_driver.hpp"
#include "owner_campaign_entangling.hpp"
#include "owner_campaign_kind11.hpp"
#include "owner_group_task.hpp"
#include "owner_memory_groups.hpp"
#include "owner_planner.hpp"
#include "owner_planner_features.hpp"
#include "owner_task_probe.hpp"
#include "regional_danger.hpp"
#include "regional_graph.hpp"
#include "regional_maintenance.hpp"
#include "regional_navigation.hpp"
#include "source_decision.hpp"
#include "source_lifecycle.hpp"

#include <cassert>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

using namespace mnm::reconstruction;
using namespace mnm::reconstruction::combat;

namespace {

template <class Ex, class Fn>
void expect_throw(Fn&& fn) {
    bool threw = false;
    try {
        fn();
    } catch (const Ex&) {
        threw = true;
    }
    assert(threw);
}

std::vector<NavigationRegion> make_grid_regions(int gx_count, int gy_count) {
    std::vector<NavigationRegion> g;
    for (int gx = 0; gx < gx_count; ++gx) {
        for (int gy = 0; gy < gy_count; ++gy) {
            NavigationRegion r;
            r.position = {gx * 4 + 1, gy * 4 + 1, 1};
            r.parameter = static_cast<unsigned>(gy % 2);
            r.dangerBase = 2;
            r.danger[0] = {3, 4, 5, 6, 7, 8, 9};
            r.deductedDanger[0] = {1, 1, 2, 1, 1, 2, 1};
            g.push_back(r);
        }
    }
    auto id = [&](int x, int y) { return x * gy_count + y; };
    for (int gx = 0; gx < gx_count; ++gx) {
        for (int gy = 0; gy < gy_count; ++gy) {
            int slot = 0;
            for (int dx = -1; dx <= 1; ++dx) {
                for (int dy = -1; dy <= 1; ++dy) {
                    if (!dx && !dy) continue;
                    int nx = gx + dx, ny = gy + dy;
                    if (nx < 0 || nx >= gx_count || ny < 0 || ny >= gy_count) continue;
                    auto& c = g[unsigned(id(gx, gy))].connections[unsigned(slot++)];
                    c.destination = id(nx, ny);
                    c.cost = (dx && dy) ? 30 : 20;
                    c.clearance[0] = 1; c.clearance[1] = 4; c.clearance[2] = 4;
                    c.clearance[3] = 1; c.clearance[4] = 4; c.clearance[5] = 4;
                    c.clearance[6] = 1; c.clearance[7] = 4; c.clearance[8] = 4;
                    c.clearance[9] = 1; c.clearance[10] = 4; c.clearance[11] = 4;
                    c.clearance[12] = 1; c.clearance[13] = 4; c.clearance[14] = 4;
                    c.clearance[15] = 1; c.clearance[16] = 1;
                }
            }
        }
    }
    return g;
}

void test_regional_navigation_edges() {
    auto g = make_grid_regions(6, 4);
    assert(regionEdgeDistance(g, 0, 1) == 20);
    assert(regionEdgeDistance(g, 0, 23) == 0);
    expect_throw<std::invalid_argument>([&] { (void)regionEdgeDistance(g, -1, 0); });

    // regionLowerBound
    std::vector<NavigationRegion> empty_g;
    expect_throw<std::invalid_argument>([&] { (void)regionLowerBound(empty_g, 0); });
    assert(regionLowerBound(g, 0) == 0);
    assert(regionLowerBound(g, 9) == 8);
    assert(regionLowerBound(g, 100) == int(g.size()) - 1);

    // regionConnectionAdmitted
    RegionConnection rc{};
    CreatureMovementParameters p{2, 1, 0, 0, 0, 0, 0};
    assert(!regionConnectionAdmitted(rc, p));
    rc.cost = 20;
    p.type_08 = -1;
    expect_throw<std::invalid_argument>([&] { (void)regionConnectionAdmitted(rc, p); });
    p.type_08 = 3;
    expect_throw<std::invalid_argument>([&] { (void)regionConnectionAdmitted(rc, p); });
    p.type_08 = 1;
    rc.clearance[0] = 1; rc.clearance[1] = 2;
    assert(regionConnectionAdmitted(rc, p));
    rc.clearance.fill(0);
    p.object_104 = 1; rc.clearance[3] = 1; rc.clearance[4] = 2;
    assert(regionConnectionAdmitted(rc, p));
    p.object_104 = 0; rc.clearance.fill(0);
    p.type_44 = 1; rc.clearance[12] = 1; rc.clearance[13] = 3; rc.clearance[15] = 1;
    assert(regionConnectionAdmitted(rc, p));
    p.type_44 = 2; rc.clearance[6] = 1; rc.clearance[7] = 3;
    assert(regionConnectionAdmitted(rc, p));
    p.type_44 = 3; rc.clearance[9] = 1; rc.clearance[10] = 3;
    assert(regionConnectionAdmitted(rc, p));
    p.type_44 = 0;
    assert(!regionConnectionAdmitted(rc, p));

    // regionDanger
    AutonomousCreature a{};
    a.ai.owner = -1;
    expect_throw<std::invalid_argument>([&] { (void)regionDanger(a, g[0], {10, 10}); });
    a.ai.owner = 8;
    expect_throw<std::invalid_argument>([&] { (void)regionDanger(a, g[0], {10, 10}); });
    a.ai.owner = 0; a.ai.bravery = 0;
    expect_throw<std::invalid_argument>([&] { (void)regionDanger(a, g[0], {0, 0}); });
    a.ai.bravery = 50; a.flag104 = 1; a.ai.physical = 0;
    int d1 = regionDanger(a, g[1], {50, 25}, false);
    int d2 = regionDanger(a, g[1], {50, 25}, true);
    assert(d1 > d2);
    a.flag104 = 0; a.ai.physical = 1;
    (void)regionDanger(a, g[0], {50, 25}, false);

    // lookupNavigationRegion: empty, missing services, >8 candidates (quicksort partition) + wrapped seam + boundedRoute
    RegionalQuery rq{};
    rq.movement = {2, 1, 0, 2, 0, 0, 0};
    RegionalServices rs{};
    assert(lookupNavigationRegion(empty_g, {1, 1, 1}, rq, {24, 24, 4}, 2, 0, 0, rs) == -1);
    expect_throw<std::invalid_argument>([&] {
        (void)lookupNavigationRegion(g, {1, 1, 1}, rq, {24, 24, 4}, 2, 0, 0, rs);
    });
    // Pack 14 regions close to x=0 and x=23 so wrapped scan collects >8 candidates (triggers middle-pivot sort)
    std::vector<NavigationRegion> dense;
    for (int i = 0; i < 6; ++i) {
        NavigationRegion r; r.position = {i % 3, i % 2, 1}; dense.push_back(r);
    }
    for (int i = 0; i < 6; ++i) {
        NavigationRegion r; r.position = {21 + (i % 3), i % 2, 1}; dense.push_back(r);
    }
    std::sort(dense.begin(), dense.end(), [](const auto& x, const auto& y) { return x.position.x < y.position.x; });
    rs.legal = [](Cell) { return true; };
    rs.line = [](Cell, Cell) { return false; };
    rs.boundedRoute = [](Cell, Cell b) { return b.x == 22; };
    int found = lookupNavigationRegion(dense, {23, 0, 1}, rq, {24, 24, 4}, 3, 1, -1, rs);
    assert(found >= 0 && dense[unsigned(found)].position.x == 22);
    rs.boundedRoute = [](Cell, Cell) { return false; };
    assert(lookupNavigationRegion(dense, {23, 0, 1}, rq, {24, 24, 4}, 3, 0, 0, rs) == -1);
    rs.line = [](Cell, Cell) { return true; };
    assert(lookupNavigationRegion(dense, {23, 0, 1}, rq, {24, 24, 4}, 3, 0, 0, rs) >= 0);

    // searchNavigationRegions: multi-tick resume, dangerPenalty, trafficPenalty, danger exception sync, cycle throw, unreachable
    RegionalSearchState st;
    std::array<int, 50> path{};
    rq.movement = {2, 1, 0, 0, 0, 0, 0};
    rq.creature = true; rq.dangerPenalty = true; rq.trafficPenalty = true;
    int b = 4;
    expect_throw<std::invalid_argument>([&] {
        (void)searchNavigationRegions(g, 0, 23, rq, {24, 24, 4}, path, b, true, st, rs); // missing danger
    });
    rs.danger = [](int id) { return id % 4; };
    b = 2;
    bool ok = searchNavigationRegions(g, 0, 23, rq, {24, 24, 4}, path, b, true, st, rs);
    assert(!ok && !st.dirty && !st.open.empty());
    // Identity mismatch on resume throws
    expect_throw<std::invalid_argument>([&] {
        int b2 = 5;
        (void)searchNavigationRegions(g, 1, 23, rq, {24, 24, 4}, path, b2, false, st, rs);
    });
    // Exception during expansion syncs s.open cleanly
    rs.danger = [](int) -> int { throw std::runtime_error("boom"); };
    expect_throw<std::runtime_error>([&] {
        int b2 = 5;
        (void)searchNavigationRegions(g, 0, 23, rq, {24, 24, 4}, path, b2, false, st, rs);
    });
    rs.danger = [](int id) { return id % 4; };
    b = 500;
    ok = searchNavigationRegions(g, 0, 23, rq, {24, 24, 4}, path, b, false, st, rs);
    assert(ok && st.dirty && g[0].traffic > 0);
    // Unreachable region (queue_empty)
    auto disconnected = g;
    disconnected[23].connections = {};
    for (auto& r : disconnected)
        for (auto& c : r.connections)
            if (c.destination == 23) c.cost = 0;
    b = 200;
    assert(!searchNavigationRegions(disconnected, 0, 23, rq, {24, 24, 4}, path, b, true, st, rs));
    // Predecessor cycle throw
    st.dirty = false; st.initialized = true; st.start = 0; st.destination = 23; st.best = 1;
    st.open.clear();
    st.records = {{0, 0, -1, {}}, {1, 10, 1, {}}};
    b = 10;
    expect_throw<std::invalid_argument>([&] {
        (void)searchNavigationRegions(g, 0, 23, rq, {24, 24, 4}, path, b, false, st, rs);
    });

    // snapToReachableNavigationRegion (reachable + unreachable relocation + empty/null guards)
    rs.line = [](Cell a, Cell b) { return std::abs(a.x - b.x) <= 2 && std::abs(a.y - b.y) <= 2; };
    auto snapOk = [](Cell p) -> std::optional<Cell> { return p; };
    auto snapNone = [](Cell) -> std::optional<Cell> { return std::nullopt; };
    assert(!snapToReachableNavigationRegion(empty_g, {1, 1, 1}, {1, 1, 1}, rq.movement, {24, 24, 4}, 1, rs, snapOk).ok);
    assert(!snapToReachableNavigationRegion(g, {1, 1, 1}, {1, 1, 1}, rq.movement, {24, 24, 4}, 1, rs, snapNone).ok);
    auto r_reach = snapToReachableNavigationRegion(g, g[0].position, g[23].position, rq.movement, {24, 24, 4}, 1, rs, snapOk, 500);
    assert(r_reach.ok && !r_reach.snappedToNearestRegion && r_reach.bestRegion == 23);
    auto r_reloc = snapToReachableNavigationRegion(disconnected, disconnected[0].position, disconnected[23].position,
                                                   rq.movement, {24, 24, 4}, 1, rs, snapOk, 500);
    assert(r_reloc.ok && r_reloc.snappedToNearestRegion && r_reloc.bestRegion != 23);
    int snapCalls = 0;
    auto snapFailSecond = [&](Cell p) -> std::optional<Cell> {
        return ++snapCalls == 1 ? std::optional<Cell>(p) : std::nullopt;
    };
    auto r_reloc_fail = snapToReachableNavigationRegion(disconnected, disconnected[0].position, disconnected[23].position,
                                                        rq.movement, {24, 24, 4}, 1, rs, snapFailSecond, 500);
    assert(!r_reloc_fail.ok && r_reloc_fail.snappedToNearestRegion);

    // regionalCandidate: flying raise, flying lower-preserve, swimming boundary clamp
    AutonomousCreature flyer{};
    flyer.ai.position = {2, 2, 3}; flyer.height = 1;
    Cell cand{2, 2, 1};
    regionalCandidate(flyer, cand, 1, {2, 2, 4}, true, 2, 0, 1, 6, [](Cell) { return true; });
    assert(cand.z == 2);
    cand = {2, 2, 1};
    regionalCandidate(flyer, cand, 1, {2, 2, 1}, true, 2, 2, 4, 6, [](Cell) { return true; });
    assert(cand.z == 3);
}

void test_owner_planner_and_features() {
    OwnerTaskSelection sel;
    expect_throw<std::invalid_argument>([&] { validateOwnerTaskSelection(sel, 257); });
    sel.evaluator = 5;
    expect_throw<std::invalid_argument>([&] { validateOwnerTaskSelection(sel, 4); });
    sel = {}; sel.selected = 4;
    expect_throw<std::invalid_argument>([&] { validateOwnerTaskSelection(sel, 4); });
    sel = {}; sel.weight = -1.f;
    expect_throw<std::invalid_argument>([&] { validateOwnerTaskSelection(sel, 4); });
    sel = {}; sel.value = std::numeric_limits<float>::quiet_NaN();
    expect_throw<std::invalid_argument>([&] { validateOwnerTaskSelection(sel, 4); });
    sel = {}; sel.ties = 1000001;
    expect_throw<std::invalid_argument>([&] { validateOwnerTaskSelection(sel, 4); });

    sel = {};
    OwnerTaskSelectionServices svc;
    svc.count = 2;
    int budget = 10;
    RandomState rng{};
    expect_throw<std::invalid_argument>([&] {
        (void)advanceOwnerTaskSelection(sel, budget, rng, svc, 0.f, true, false);
    });
    int step = 0;
    svc.prepare = [&](unsigned) { step = 0; };
    svc.next = [&](unsigned i, int& b) -> std::optional<float> {
        if (step++ > 0) return std::nullopt;
        --b;
        return i == 0 ? 0.5f : 0.5f;
    };
    svc.save = [](unsigned) {};
    svc.finish = [] {};
    // Root timedBudgetExpired true on reset
    svc.root = true;
    assert(!advanceOwnerTaskSelection(sel, budget, rng, svc, 0.f, true, false, [] { return true; }));
    // Root count budget exhaustion on reset
    sel = {}; budget = 1;
    assert(!advanceOwnerTaskSelection(sel, budget, rng, svc, 0.f, true, false));
    // Weighted sampling + rejectOne + tie + completion
    sel = {}; sel.weighted = true; budget = 10;
    svc.root = false;
    svc.next = [&](unsigned i, int& b) -> std::optional<float> {
        if (step >= 2) return std::nullopt;
        --b;
        return step++ == 0 ? 1.0f : (i == 0 ? 0.25f : -1.0f);
    };
    (void)advanceOwnerTaskSelection(sel, budget, rng, svc, 0.f, true, true);
    assert(sel.reset);
    // Out-of-range candidate throws
    sel = {}; budget = 10;
    svc.next = [](unsigned, int&) -> std::optional<float> { return 2.0f; };
    expect_throw<std::invalid_argument>([&] {
        (void)advanceOwnerTaskSelection(sel, budget, rng, svc, 0.f, true, false);
    });
    // Mid-loop budget exhaustion
    sel = {}; budget = 1;
    svc.next = [&](unsigned, int& b) -> std::optional<float> {
        if (step++ > 0) return std::nullopt;
        b = 0;
        return 0.2f;
    };
    (void)advanceOwnerTaskSelection(sel, budget, rng, svc, 0.f, true, false);
    assert(!sel.reset && sel.evaluator == 0);

    // owner_planner_features
    OwnerPlannerActor a{}, b_act{};
    a.speed = 50; a.power = 20; a.bravery = 30; a.defense5c5 = 40;
    a.factor5a9 = 2; a.factor5ad = 3; a.combatValue = {1, 2, 3, 4, 5};
    a.flag104 = true; a.physical = true; a.danger = 10;
    auto feats = hostileTaskCandidateFeatures(a, b_act, {32, 32, 4}, 100, {10, 20, 30}, true);
    assert(feats.size() == 72 && feats.back() == 1);
    OwnerPlannerActor bad = a; bad.combatValue[0] = -1;
    expect_throw<std::invalid_argument>([&] { validateOwnerPlannerActor(bad); });
    bad = a; bad.danger = -1;
    expect_throw<std::invalid_argument>([&] { validateOwnerPlannerActor(bad); });
    bad = a; bad.speed = 10001;
    expect_throw<std::invalid_argument>([&] { validateOwnerPlannerActor(bad); });
    expect_throw<std::invalid_argument>([&] { (void)hostileTaskFeatures(a, b_act, {0, 32, 4}); });
    expect_throw<std::invalid_argument>([&] { (void)hostileTaskCandidateFeatures(a, b_act, {32, 32, 4}, -1, {0, 0, 0}, false); });
    expect_throw<std::invalid_argument>([&] { (void)hostileTaskCandidateFeatures(a, b_act, {32, 32, 4}, 0, {-1, 0, 0}, false); });
}

void test_memory_groups_probe_driver_decision_lifecycle_group_task() {
    // owner_memory_groups
    OwnerMemoryGroups mg;
    validateOwnerMemoryGroups(mg, {32, 32, 4});
    expect_throw<std::invalid_argument>([&] { validateOwnerMemoryGroups(mg, {0, 32, 4}); });
    OwnerKnowledge k;
    for (int i = 0; i < 4; ++i) {
        OwnerMemory rec;
        rec.memory.key = i + 1; rec.memory.observedTick = 1; rec.markedTick = 5;
        rec.memory.actor.owner = 1; rec.memory.actor.health = i == 3 ? 0 : 100;
        rec.memory.actor.position = {5 + i, 5, 1};
        rec.memory.actor.region = i == 0 ? -1 : i;
        rec.planning.emplace(); rec.planning->motionB63 = 10;
        k.records[0].push_back(rec);
    }
    std::array<std::array<std::uint8_t, 8>, 8> allied{};
    OwnerMemoryGroupServices mgs{[](int a, int b, int& mid) { mid = a; return a != b; },
                                 [](Cell, Cell) { return true; }};
    buildOwnerMemoryGroups(mg, k, 0, 5, false, {32, 32, 4}, allied, mgs);
    assert(!mg.nodes.empty());
    auto keys = ownerGroupKeys(mg, 0);
    assert(keys.size() == 3);
    // Duplicate leaf key rejected
    auto bad_mg = mg;
    for (auto& n : bad_mg.nodes) if (n.memoryKey >= 0) n.memoryKey = 1;
    expect_throw<std::invalid_argument>([&] { validateOwnerMemoryGroups(bad_mg, {32, 32, 4}); });
    // Unreachable node rejected
    bad_mg = mg; bad_mg.nodes.emplace_back();
    expect_throw<std::invalid_argument>([&] { validateOwnerMemoryGroups(bad_mg, {32, 32, 4}); });

    // owner_task_probe
    auto g = make_grid_regions(10, 6);
    RegionalQuery rq{}; rq.movement = {2, 1, 0, 0, 0, 0, 0}; rq.creature = true;
    RegionalServices rs{}; rs.danger = [](int) { return 0; };
    OwnerTaskProbe probe; probe.remaining = 20;
    int budget = 1;
    assert(advanceOwnerTaskProbe(probe, g, 0, 59, rq, {48, 32, 4}, budget, rs) == OwnerTaskProbeResult::pending);
    budget = 20;
    assert(advanceOwnerTaskProbe(probe, g, 0, 59, rq, {48, 32, 4}, budget, rs) == OwnerTaskProbeResult::reached);
    assert(advanceOwnerTaskProbe(probe, g, 0, 59, rq, {48, 32, 4}, budget, rs) == OwnerTaskProbeResult::reached);
    rq.trafficPenalty = true;
    expect_throw<std::invalid_argument>([&] {
        (void)advanceOwnerTaskProbe(probe, g, 0, 59, rq, {48, 32, 4}, budget, rs);
    });
    OwnerTaskPathTotals totals{};
    addOwnerTaskPath(totals, 100, 50, 1, 2, 3);
    assert(totals.travel > 0 && totals.risk == 3);
    assert(ownerTaskTravelTime(0, 0) == 0 && ownerTaskTravelTime(10, 0) == std::numeric_limits<int>::max());
    expect_throw<std::invalid_argument>([&] { addOwnerTaskPath(totals, -1, 50, 0, 0, 0); });

    // owner_brain_driver
    OwnerBrainDriver drv;
    drv.execution = {1, 2, 1};
    expect_throw<std::invalid_argument>([&] { validateOwnerBrainDriver(drv); });
    assert(ownerWorldBrainAllocation(100) == 50);
    expect_throw<std::invalid_argument>([&] { (void)ownerWorldBrainAllocation(-1); });
    drv = {};
    OwnerSourceStorage st;
    st.pending.general = {10}; st.pending.wizard = {20}; st.pending.other = {30};
    OwnerBrainDriverServices bds;
    bds.cleanup = [] {};
    bds.snapshot = [](bool) {};
    bds.sources = [] { return std::vector<unsigned>{40}; };
    bds.hasTask = [](unsigned) { return false; };
    bds.plan = [](unsigned, bool, int& b) { b -= 5; };
    bds.tasks = [] { return std::vector<unsigned>{1, 2}; };
    bds.execute = [](unsigned, int& b) { b -= 5; };
    (void)advanceOwnerBrainDriver(drv, st, 100, bds, false);
    assert(drv.clock == 1 && drv.execution.empty());
    drv.skipPlanning = true; drv.executionTimingMode = 1;
    int ticksLeft = 1;
    bds.timedBudgetRemaining = [&] { return ticksLeft-- > 0; };
    (void)advanceOwnerBrainDriver(drv, st, 100, bds, false);
    assert(drv.execution.size() == 1);
    (void)advanceOwnerBrainDriver(drv, st, 100, bds, true);

    // source_decision
    OwnerSourceDecision dec;
    dec.stage = 6;
    expect_throw<std::invalid_argument>([&] { validateOwnerSourceDecision(dec); });
    OwnerSourceDecisionInputs din;
    din.members = {1, 2, 3}; din.speeds = {10, 20, 10}; din.otherMembers = {4};
    validateOwnerSourceDecisionInputs(din, 125);
    auto split = ownerSourceSplitMembers(din, 125);
    assert(split.size() == 1 && split[0] == 2);
    din.otherMembers = {2}; // duplicate across members/otherMembers
    expect_throw<std::invalid_argument>([&] { validateOwnerSourceDecisionInputs(din, 125); });
    assert(ownerSourceDistance({{0, 0, 1}}, {{31, 0, 1}}, {32, 32, 4}, 125) == 1);
    RandomState rng{};
    auto chosen = chooseOwnerMergeCandidate({{1, 10}, {2, 10}, {3, 20}}, rng);
    assert(chosen.has_value());
    expect_throw<std::invalid_argument>([&] { (void)chooseOwnerMergeCandidate({{1, 5}, {1, 6}}, rng); });
    OwnerReplacementPolicy pol;
    OwnerPreviousTask prev; prev.started = 0; prev.expires = 100; prev.value = 0.2f;
    assert(replaceOwnerSourceTask(1.5f, &prev, 10, pol));
    prev.completed = true;
    assert(replaceOwnerSourceTask(1.5f, &prev, 10, pol));
    prev.completed = false; prev.weighted = true;
    assert(!replaceOwnerSourceTask(1.5f, &prev, 10, pol));

    // source_lifecycle
    OwnerSourceStorage ss;
    ss.manager.kind = 0;
    ss.sources.roots.resize(4); ss.sources.actorFlag8e5.resize(4, 0);
    for (unsigned i = 0; i < 4; ++i) {
        SourceGraphNode ln; ln.free.fill(1); ln.actor = i; ln.activity = 2;
        ss.sources.graph.push_back(ln);
        SourceNodeInformation info;
        info.kind = 0;
        ss.sources.information.push_back(info);
        ss.manager.nodes.push_back(i);
        ss.sources.roots[i][0] = i;
    }
    auto m01 = mergeOwnerSources(ss, 0, 1);
    auto m012 = mergeOwnerSources(ss, m01.root, 2);
    auto m3 = mergeOwnerSources(ss, 3, m012.root);
    bindOwnerSourceTask(ss, m3.root, 7);
    validateOwnerSourceStorage(ss, 4);
    assert(ownerSourceMembers(ss.sources.graph, m3.root, 2).size() == 4);
    AutonomousWorld aw; aw.creatures.resize(4);
    for (unsigned i = 0; i < 4; ++i) aw.creatures[i].ai.owner = 0;
    auto sp = splitOwnerSource(ss, aw, m3.root, {0, 1});
    validateOwnerSourceStorage(ss, 4);
    expect_throw<std::invalid_argument>([&] { (void)splitOwnerSource(ss, aw, sp.root, {0, 0}); });
    // splitOwnerSource already retired task 7; unbinding again throws.
    expect_throw<std::invalid_argument>([&] { unbindOwnerSourceTask(ss, 7); });
    bindOwnerSourceTask(ss, sp.root, 8);
    unbindOwnerSourceTask(ss, 8);
    // Prune inactive leaves/groups
    for (auto& n : ss.sources.graph) if (n.actor) n.activity = 0;
    auto pruned = pruneOwnerSources(ss, aw, std::nullopt, std::nullopt);
    assert(!pruned.empty());

    // owner_group_task
    AutonomousWorld gw; gw.dimensions = {32, 32, 4}; gw.creatures.resize(4);
    for (unsigned i = 0; i < 4; ++i) {
        gw.creatures[i].ai.active = 1; gw.creatures[i].ai.health = 100;
        gw.creatures[i].ai.owner = i < 2 ? 0 : 1;
        gw.creatures[i].ai.kind = i == 0 ? 0 : 1;
        gw.creatures[i].ai.position = {int(i * 4), 2, 1};
    }
    OwnerKnowledge gk;
    OwnerMemory gm; gm.memory.key = 1; gm.markedTick = 3; gm.memory.actor.slot = 2;
    gk.records[0].push_back(gm);
    OwnerGroupTask gt; gt.root = 1; gt.risk = 50;
    gt.groups.nodes.resize(3);
    gt.groups.nodes[0].parent = -1; gt.groups.nodes[0].memoryKey = -1; gt.groups.nodes[0].children = {1};
    gt.groups.nodes[1].parent = 0; gt.groups.nodes[1].memoryKey = -1; gt.groups.nodes[1].children = {2};
    gt.groups.nodes[1].position = {8, 2, 1};
    gt.groups.nodes[2].parent = 1; gt.groups.nodes[2].memoryKey = 1; gt.groups.nodes[2].position = {8, 2, 1};
    int gb = 100;
    std::vector<bool> ranged = {false, true, false, false};
    std::vector<unsigned> actTask = {0, 59, 0, 0};
    std::vector<int> spd = {50, 40, 50, 50};
    // Risk threshold abort stops orders
    auto grisk = executeOwnerSourceGroupTask(gt, gk, 3, 0, {0, 1}, gw, {100, 100}, {90, 90}, 100,
                                             {50, 50, 50, 50}, gb, true, false, true, &ranged, &actTask, &spd);
    assert(!grisk.continuing && grisk.orders[0].stop);
    gt.risk = 100;
    auto gres = executeOwnerSourceGroupTask(gt, gk, 3, 0, {0, 1}, gw, {100, 100}, {90, 90}, 100,
                                            {50, 50, 50, 50}, gb, true, false, true, &ranged, &actTask, &spd);
    assert(gres.continuing && gres.orders.size() == 2);
    // Duplicate member throws
    expect_throw<std::invalid_argument>([&] {
        (void)executeOwnerSourceGroupTask(gt, gk, 3, 0, {1, 1}, gw, {100, 100}, {90, 90}, 100,
                                          {50, 50, 50, 50}, gb);
    });
    // Commander in distress aborts without stops
    auto gdist = executeOwnerSourceGroupTask(gt, gk, 3, 0, {1}, gw, {100}, {90}, 100,
                                             {50, 50, 50, 50}, gb, true, true, true);
    assert(!gdist.continuing && !gdist.orders[0].stop);
}

void test_entangling_and_kind11_edges() {
    // Entangling invalid spell & scale 0
    expect_throw<std::invalid_argument>([] { (void)CampaignEntanglingEvaluator(static_cast<CampaignEntanglingSpell>(99)); });
    CampaignEntanglingEvaluator blob(CampaignEntanglingSpell::gooeyBlob);
    CampaignEntanglingPreparationServices prep{};
    prep.blobScale = 0;
    CampaignTaskSource src{};
    src.id = 1;
    expect_throw<std::invalid_argument>([&] { prepareCampaignEntanglingTask(blob, src, 1, prep); });

    // Entangling multi-tick budget exhaustion during approach (exercises warm SearchState reuse + endPriority update)
    blob.scan.eligible = true;
    blob.scan.caster = 1;
    blob.scan.list = 10;
    blob.scan.deadline = 100;
    blob.startScan = true;
    blob.radius = 4;
    CampaignEntanglingCandidateServices cs{};
    cs.dimensions = {16, 16, 4};
    cs.actor = [](CampaignTaskId id) {
        CampaignWizardActor a{};
        a.owner = id == 1 ? 0 : 1;
        a.position = id == 1 ? Cell{3, 0, 1} : Cell{0, 0, 1};
        return a;
    };
    cs.blobExcluded = [](CampaignTaskId) { return false; };
    cs.begin = [](CampaignTaskId) { return 0u; };
    cs.nextActor = [](CampaignTaskId, CampaignTaskId& cur) -> std::optional<CampaignTaskId> {
        return cur++ == 0 ? std::optional<CampaignTaskId>(2) : std::nullopt;
    };
    cs.nextGroup = [](CampaignTaskId, CampaignTaskId& cur) -> std::optional<CampaignTaskId> {
        return cur++ == 0 ? std::optional<CampaignTaskId>(100) : std::nullopt;
    };
    cs.groupCenter = [](CampaignTaskId) { return Cell{1, 0, 1}; };
    cs.casterContext = [](CampaignTaskId) { return 1u; };
    cs.remaining = [](const CampaignWizardBudget& b) { return b.count; };
    cs.nodeAt = [](Cell p) { return NodeId(1 + p.x + 16 * p.y + 256 * p.z); };
    cs.cellAt = [](NodeId n) { --n; return Cell{int(n % 16), int((n / 16) % 16), int(n / 256)}; };
    cs.expand = [&](CampaignTaskId, NodeId id, const MovementPayload&) {
        auto p = cs.cellAt(id);
        std::vector<Candidate> out;
        if (p.x + 1 < 4) out.push_back({40, cs.nodeAt({p.x + 1, 0, 1}), {}});
        return out;
    };
    cs.aimOnApproach = [](CampaignTaskId, Cell, const std::vector<Cell>& p, int) {
        return std::make_optional(std::make_pair(p.front(), 2));
    };
    cs.nearbyAllies = [](unsigned, Cell, int) { return 0; };
    cs.casterInEffect = [](CampaignTaskId, Cell, int) { return false; };
    cs.activeEffects = [](unsigned) { return std::vector<Cell>{}; };
    cs.blobOccupant = [](Cell) { return std::nullopt; };
    cs.findStand = [](CampaignTaskId, unsigned, Cell from, Cell, CampaignWizardBudget&, int&, bool&) {
        return std::make_optional(CampaignSphereStand{from, 5});
    };
    cs.features = [](CampaignWizardFeatureSubject, CampaignWizardFeatureSubject,
                     std::initializer_list<CampaignStatusFeature>, CampaignWizardScore&) {};
    cs.finalScore = [](CampaignTaskId, unsigned, unsigned, CampaignWizardScore) { return 0.75f; };

    CampaignWizardBudget wb{2};
    auto r1 = nextCampaignEntanglingCandidate(blob, 5, wb, cs);
    assert(!r1.has_value()); // exhausted mid-approach
    wb.count = 50;
    auto r2 = nextCampaignEntanglingCandidate(blob, 6, wb, cs);
    assert(r2.has_value() && *r2 == 0.75f);

    // Kind11 multi-tick inspectRoute resume + chooseRegion empty + execution branches
    CampaignKind11Task k11;
    k11.owner = 0; k11.source = 1; k11.prepared.eligible = true; k11.prepared.fresh = true;
    k11.prepared.deadline = 100; k11.attempts = 2;
    CampaignKind11CandidateServices k11s{};
    k11s.common.dimensions = {16, 16, 4};
    k11s.common.actorPool = [] { return std::vector<CampaignTaskId>{1}; };
    k11s.common.actor = [](CampaignTaskId) {
        CampaignCandidateActor a{}; a.owner = 0; a.position = {0, 0, 1}; a.region = 0; return a;
    };
    k11s.common.claim = [](CampaignTaskId) { return std::nullopt; };
    k11s.common.members = [](CampaignTaskId) { return std::vector<CampaignTaskId>{1}; };
    k11s.common.influence = [](CampaignTaskId, int) { return 1.f; };
    k11s.common.travel = [](CampaignTaskId, int c) { return c; };
    k11s.common.risk = [](CampaignTaskId, int) { return 5; };
    k11s.common.destinationBlocked = [](int) { return 0; };
    k11s.common.features = [](CampaignTaskId, CampaignTaskId, int, const std::array<unsigned, 67>&) {
        return std::array<int, 67>{};
    };
    k11s.common.score = [](unsigned, unsigned, const std::vector<int>&, int) { return 0.6f; };
    k11s.regionCount = [] { return 4u; };
    k11s.regionPosition = [](int r) { return Cell{r * 2, 0, 1}; };
    k11s.sight = [](CampaignTaskId) { return CampaignKind11Sight{2, 4}; };
    k11s.visible = [](Cell, Cell, std::uint32_t) { return true; };
    k11s.expand = [](CampaignTaskId, int r, const MovementPayload&) {
        std::vector<Candidate> out;
        if (r + 1 < 4) out.push_back({10, NodeId(r + 1), {}});
        if (r > 0) out.push_back({10, NodeId(r - 1), {}});
        return out;
    };
    k11s.remaining = [](const CampaignWizardBudget& b) { return b.count; };
    k11s.memberCount = [](CampaignTaskId) { return 1; };

    RandomState krng = seedRandom(42);
    CampaignWizardBudget kb{1};
    (void)nextCampaignKind11Candidate(k11, 1, kb, krng, k11s);
    kb.count = 50;
    auto kr = nextCampaignKind11Candidate(k11, 2, kb, krng, k11s);
    assert(kr.has_value() && *kr == 0.6f);
}

void test_regional_graph_and_maintenance() {
    RegionalGraphServices s{};
    s.dimensions = {8, 8, 2};
    s.boundary = 1;
    s.kind = [](Cell p) { return p.z == 0 ? 1u : 0u; };
    s.valid = [](Cell p, const CreatureMovementParameters&) { return p.z == 1; };
    s.legal = [](Cell p, const CreatureMovementParameters&) { return p.z == 1; };
    s.move = [](Cell a, Cell b, const CreatureMovementParameters&) { return a.z == 1 && b.z == 1; };
    s.line = [](Cell a, Cell b, const CreatureMovementParameters&) { return std::abs(a.x - b.x) <= 2 && std::abs(a.y - b.y) <= 2; };
    s.route = [](Cell a, Cell b, const CreatureMovementParameters&, int& budget) {
        --budget;
        return std::vector<Cell>{a, b};
    };
    s.resumeRoute = [](Cell a, Cell b, const CreatureMovementParameters&, int& budget, bool, NavigationProbeState&) {
        --budget;
        return std::vector<Cell>{a, b};
    };
    std::array<RegionalCreatureShape, 28> shapes{};
    for (auto& sh : shapes) sh = {1, 1, 0};
    shapes[1] = {2, 2, 0};
    auto nodes = buildNavigationNodes(64, s);
    assert(!nodes.empty());
    sortNavigationNodes(nodes, 64, s.dimensions);
    buildNavigationConnections(nodes, shapes, true, s);
    reconnectNavigationNode(nodes, 0, shapes, s);

    NavigationMaintenance m;
    auto sigA = navigationChangeSignature({2, 2, 1}, s);
    NavigationChangeSignature sigB = sigA; sigB.ground = 0;
    const int mode = navigationChangeMode(sigA, sigB);
    assert(mode >= 0);
    // Cover all navigationChangeMode transitions
    assert(navigationChangeMode({false, false, false}, {true, true, false}) == 0);
    assert(navigationChangeMode({false, true, false}, {true, false, false}) == 1);
    assert(navigationChangeMode({false, true, false}, {true, false, true}) == 0);
    assert(navigationChangeMode({true, true, false}, {false, false, false}) == 0);
    assert(navigationChangeMode({true, true, false}, {false, true, false}) == 2);
    assert(navigationChangeMode({true, true, false}, {false, true, true}) == 0);
    assert(navigationChangeMode({true, true, true}, {true, true, true}) == -1);
    assert(navigationChangeMode({true, true, true}, {true, true, false}) == 0);
    // enqueueNavigationRepair edge cases: invalid mode, wraparound, duplicate mode upgrade, priority swap
    expect_throw<std::invalid_argument>([&] { enqueueNavigationRepair(nodes, {2, 2, 1}, 3, s.dimensions, m); });
    enqueueNavigationRepair(nodes, {0, 0, 1}, 1, s.dimensions, m);
    enqueueNavigationRepair(nodes, {0, 0, 1}, 2, s.dimensions, m); // mode mismatch -> 0
    enqueueNavigationRepair(nodes, {2, 2, 1}, mode, s.dimensions, m);
    assert(navigationMaintenancePending(m));
    maintainNavigationGraph(nodes, shapes, m, true, s); // blocked
    // Run until maintenance queue drains
    for (int step = 0; step < 40 && navigationMaintenancePending(m); ++step)
        maintainNavigationGraph(nodes, shapes, m, false, s);
    // probeNavigationMaintenanceClearance with group 2 (water) and group 4 (flying) and budget yield
    NavigationMaintenance pm;
    int pb = 1;
    s.boundary = 2;
    s.resumeRoute = [](Cell a, Cell b, const CreatureMovementParameters&, int& budget, bool, NavigationProbeState&) {
        budget -= 2; // exhaust local budget while remaining > 0
        return std::vector<Cell>{a, b};
    };
    (void)probeNavigationMaintenanceClearance({1, 1, 1}, {5, 1, 1}, 2, 1, 0, 2, true, pb, pm, shapes, s);
    pb = 0; // unbounded
    s.resumeRoute = [](Cell a, Cell b, const CreatureMovementParameters&, int& budget, bool, NavigationProbeState&) {
        --budget;
        return std::vector<Cell>{a, b};
    };
    (void)probeNavigationMaintenanceClearance({1, 1, 1}, {5, 1, 1}, 4, 1, 0, 1, true, pb, pm, shapes, s);
    // Test connection eviction when all 14 connection slots are full + deletion when route fails
    if (nodes.size() >= 2) {
        auto& n0 = nodes[0];
        for (std::size_t k = 0; k < n0.connections.size(); ++k) {
            n0.connections[k] = {};
            n0.connections[k].cost = int(100 + k);
            n0.connections[k].destination = int((k + 1) % nodes.size());
            n0.connections[k].clearance[0] = 0; // evictable non-ground edge
        }
        NavigationMaintenance ev;
        ev.active = 0;
        ev.other = 1;
        maintainNavigationGraph(nodes, shapes, ev, false, s);
        // Deletion when unreachable
        s.legal = [](Cell, const CreatureMovementParameters&) { return false; };
        NavigationMaintenance del;
        del.active = 0;
        del.other = 1;
        maintainNavigationGraph(nodes, shapes, del, false, s);
    }
}

void test_regional_danger_edges() {
    auto g = make_grid_regions(6, 6); // 36 regions (> 32 pagination threshold!)
    Extent d{64, 64, 4};

    // regionalDangerCenter: connected multi-hop + disconnected false
    int center = -1;
    assert(regionalDangerCenter(g, 0, 35, {1, 1, 0, 0, 0, 0, 0}, d, center));
    assert(center >= 0 && center < int(g.size()));
    auto disconnected = g;
    disconnected[0].connections = {};
    assert(!regionalDangerCenter(disconnected, 0, 35, {1, 1, 0, 0, 0, 0, 0}, d, center));

    RegionalDangerInputs in;
    in.dimensions = d;
    in.tick = 50;
    in.enabled[0] = true;
    in.enabled[1] = true;
    in.commander[0] = 0;
    in.commander[1] = 10;
    in.allied[0][0] = 1; in.allied[1][1] = 1;
    in.allied[0][2] = 1; in.allied[2][0] = 1;
    in.shared[2][0] = 1; in.shared[0][2] = 1;

    // Actors: own commander (slot 0), own melee (1), own ranged+status114 (2),
    // allied shared special+block7c (slot 5 != index 3 to test fallback lookup),
    // extra own actors to hit >4 processed pagination, enemy commander (slot 10)
    auto makeActor = [](int slot, int owner, int reg, Cell pos, unsigned cls, bool ranged, bool st114, bool b7c) {
        RegionalDangerActor a;
        a.slot = slot; a.owner = owner; a.region = reg; a.position = pos;
        a.type = 1; a.typeClass = cls; a.height = 1; a.width = 1;
        a.health = 100; a.resource = 512; a.maximumResource = 10; a.inventoryResource = 64;
        a.threat = 1000; a.aging = 10; a.attackRange = 3;
        a.active = true; a.ranged = ranged; a.status114 = st114; a.block7c = b7c;
        a.estimatedResource.fill(300);
        return a;
    };
    in.actors.push_back(makeActor(0, 0, 0, g[0].position, 0, false, false, false));
    in.actors.push_back(makeActor(1, 0, 1, g[1].position, 1, false, false, false));
    in.actors.push_back(makeActor(2, 0, 2, g[2].position, 1, true, true, false));
    in.actors.push_back(makeActor(5, 2, 3, g[3].position, 0, false, false, true)); // slot != index
    in.actors.push_back(makeActor(6, 0, 4, g[4].position, 1, false, true, false));
    in.actors.push_back(makeActor(7, 0, 5, g[5].position, 1, true, false, false));
    in.actors.push_back(makeActor(10, 1, 35, g[35].position, 0, false, false, false));

    // 5 hostile memories for owner 0 (>4 record pagination):
    // broad ranged, broad animationKind==2 + status114, melee, dead (health==0), own-owner memory
    for (int k = 0; k < 5; ++k) {
        RegionalDangerMemory m;
        m.key = k * 2 + 1;
        m.observedTick = 40;
        m.actor = makeActor(20 + k, k == 4 ? 0 : 1, 10 + k, g[10 + k].position,
                            k == 0 ? 0u : 1u, k == 1, k == 1, false);
        if (k == 1) m.actor.animationKind = 2;
        if (k == 3) m.actor.health = 0; // dead skip
        in.memories[0].push_back(m);
    }
    in.observationPoints.push_back(g[10].position);
    in.firePower = 15; in.fireRange = 2; in.animationRange = 4;
    // Effects covering all deduction (0x45, 0x46, 0x5b allied) and danger (0x41, 0x46, 0x5b, 0x5c non-allied)
    in.effects.push_back({0x45, 0, 5, g[0].position});
    in.effects.push_back({0x46, 0, 5, g[0].position});
    in.effects.push_back({0x5b, 0, 5, g[0].position});
    in.effects.push_back({0x41, 1, 5, g[0].position});
    in.effects.push_back({0x46, 1, 5, g[0].position});
    in.effects.push_back({0x5b, 1, 5, g[0].position});
    in.effects.push_back({0x5c, 1, 5, g[0].position});
    in.hazards.push_back({g[0].position, 5, 12});

    RegionalDangerState st;
    updateRegionalDanger(g, st, in, true); // blocked early return
    updateRegionalDeduction(g, st, in, true);
    for (int step = 0; step < 20; ++step) {
        updateRegionalDanger(g, st, in, false);
        updateRegionalDeduction(g, st, in, false);
    }
    assert(g[0].dangerBase >= 12);
    assert(st.dangerTotals[0] > 0);
    assert(st.deductionTotals[0] > 0);

    // Validation error branches
    {
        auto bad = in; bad.dimensions.x = 0;
        expect_throw<std::invalid_argument>([&] { validateRegionalDanger(g, st, bad); });
    }
    {
        auto bad = in; bad.actors.push_back(bad.actors[0]); // duplicate actor slot
        expect_throw<std::invalid_argument>([&] { validateRegionalDanger(g, st, bad); });
    }
    {
        auto bad = in; bad.commander[0] = 99; // missing commander
        expect_throw<std::invalid_argument>([&] { validateRegionalDanger(g, st, bad); });
    }
    {
        auto bad = in; bad.commander[0] = -1; // enabled owner without commander
        expect_throw<std::invalid_argument>([&] { validateRegionalDanger(g, st, bad); });
    }
    {
        auto bad = in; bad.hazards[0].radius = -1;
        expect_throw<std::invalid_argument>([&] { validateRegionalDanger(g, st, bad); });
    }
    {
        auto bad = in; bad.memories[0][1].key = bad.memories[0][0].key; // unsorted memory
        expect_throw<std::invalid_argument>([&] { validateRegionalDanger(g, st, bad); });
    }
    {
        auto bad = in; bad.effects[0].radius = -1;
        expect_throw<std::invalid_argument>([&] { validateRegionalDanger(g, st, bad); });
    }
    {
        auto badg = g; badg[0].connections[0].cost = 10; badg[0].connections[0].destination = 999;
        expect_throw<std::invalid_argument>([&] { validateRegionalDanger(badg, st, in); });
    }
    {
        auto badst = st; badst.commander = 99;
        expect_throw<std::invalid_argument>([&] { validateRegionalDanger(g, badst, in); });
    }
}

void test_deep_planner_decision_group_probe_kind11_edges() {
    // 1. owner_planner & owner_planner_features extra validation & branch cases
    OwnerTaskSelection sel;
    sel.selected = 5;
    expect_throw<std::invalid_argument>([&] { validateOwnerTaskSelection(sel, 2); });
    sel = {};
    OwnerTaskSelectionServices psvc;
    psvc.count = 2; psvc.root = true;
    int budget = 5;
    RandomState rng = seedRandom(7);
    expect_throw<std::invalid_argument>([&] { (void)advanceOwnerTaskSelection(sel, budget, rng, psvc, 0.f, true, false); });
    psvc.prepare = [](unsigned) {};
    psvc.save = [](unsigned) {};
    psvc.finish = [] {};
    int callCount = 0;
    psvc.next = [&](unsigned, int& b) -> std::optional<float> {
        --b;
        if (callCount++ == 0) return 1.f; // rejected when rejectOne=true
        if (callCount == 2) return 0.5f;
        return std::nullopt;
    };
    // Root timedBudgetExpired immediate return
    assert(!advanceOwnerTaskSelection(sel, budget, rng, psvc, 0.f, true, true, [] { return true; }));
    // Weighted mode with save=false and value == -1 (weight 0)
    sel = {}; sel.weighted = true; sel.value = -1.f;
    budget = 10; callCount = 0;
    psvc.next = [&](unsigned i, int& b) -> std::optional<float> {
        --b;
        if (i == 0 && callCount++ == 0) return -1.f;
        if (i == 1 && callCount++ == 1) return 0.25f;
        return std::nullopt;
    };
    (void)advanceOwnerTaskSelection(sel, budget, rng, psvc, 0.f, false, false);
    // Out-of-range candidate throws
    sel = {}; budget = 10;
    psvc.next = [](unsigned, int&) -> std::optional<float> { return 2.f; };
    expect_throw<std::invalid_argument>([&] { (void)advanceOwnerTaskSelection(sel, budget, rng, psvc, 0.f, true, false); });
    // Ties bound throws
    sel = {}; sel.ties = 1000000; sel.value = 0.5f; budget = 10;
    psvc.next = [](unsigned, int&) -> std::optional<float> { return 0.5f; };
    expect_throw<std::invalid_argument>([&] { (void)advanceOwnerTaskSelection(sel, budget, rng, psvc, 0.f, true, false); });

    // owner_planner_features validation throws
    OwnerPlannerActor badA; badA.combatValue[0] = -1;
    expect_throw<std::invalid_argument>([&] { validateOwnerPlannerActor(badA); });
    badA = {}; badA.danger = -1;
    expect_throw<std::invalid_argument>([&] { validateOwnerPlannerActor(badA); });
    badA = {}; badA.speed = 20000;
    expect_throw<std::invalid_argument>([&] { validateOwnerPlannerActor(badA); });
    OwnerPlannerActor okA;
    expect_throw<std::invalid_argument>([&] { (void)hostileTaskFeatures(okA, okA, {0, 8, 2}); });
    expect_throw<std::invalid_argument>([&] { (void)hostileTaskCandidateFeatures(okA, okA, {8, 8, 2}, -1, {0, 0, 0}, false); });
    expect_throw<std::invalid_argument>([&] { (void)hostileTaskCandidateFeatures(okA, okA, {8, 8, 2}, 4, {-1, 0, 0}, false); });

    // 2. source_decision: advanceOwnerSourceDecision full stage machine
    OwnerSourceDecision sd;
    OwnerTaskSelection sq;
    OwnerSourceDecisionInputs di;
    di.members = {1, 2, 3}; di.speeds = {10, 20, 10}; di.otherMembers = {4};
    OwnerPreviousTask ot; ot.started = 0; ot.expires = 100; ot.value = 0.3f;
    di.otherTask = ot;
    OwnerSourceDecisionServices dsvc;
    int db = 1;
    expect_throw<std::invalid_argument>([&] { (void)advanceOwnerSourceDecision(sd, sq, di, db, rng, dsvc, 125); });
    bool chooseOtherCalled = false;
    dsvc.chooseOther = [&](RandomState&) { chooseOtherCalled = true; };
    dsvc.select = [&](const std::vector<unsigned>&, bool, float, const OwnerPreviousTask*, bool, int& b) {
        --b;
        sq.reset = true;
        return true;
    };
    // Yield on budget < 1 at stage 0, then resume through stages 1->2->3->4->5
    assert(!advanceOwnerSourceDecision(sd, sq, di, db, rng, dsvc, 125, true));
    db = 10;
    assert(advanceOwnerSourceDecision(sd, sq, di, db, rng, dsvc, 125, true));
    assert(chooseOtherCalled && sd.stage == 5);
    // Without chooseOther and with empty otherMembers + splitFirst=true
    sd = {}; sq = {}; di.splitFirst = true; di.otherMembers.clear(); dsvc.chooseOther = nullptr; db = 10;
    expect_throw<std::invalid_argument>([&] { (void)advanceOwnerSourceDecision(sd, sq, di, db, rng, dsvc, 125, false); });
    di.otherTask.reset();
    assert(advanceOwnerSourceDecision(sd, sq, di, db, rng, dsvc, 125, false));
    // Non-empty otherMembers without chooseOther (uses nextRandom draw) and continueToSplitAfterMerge=false
    sd = {}; sq = {}; di.splitFirst = false; di.otherMembers = {4}; db = 10;
    assert(advanceOwnerSourceDecision(sd, sq, di, db, rng, dsvc, 125, false));
    // Yield with spare budget throws
    sd = {}; sq = {}; db = 10;
    dsvc.select = [&](const std::vector<unsigned>&, bool, float, const OwnerPreviousTask*, bool, int&) {
        sq.reset = false;
        return false;
    };
    expect_throw<std::invalid_argument>([&] { (void)advanceOwnerSourceDecision(sd, sq, di, db, rng, dsvc, 125); });
    // Empty merge candidates returns nullopt
    assert(!chooseOwnerMergeCandidate({}, rng).has_value());

    // 3. owner_task_probe: addOwnerTaskPath + ownerTaskTravelTime + failure/cycle/domain paths
    assert(ownerTaskTravelTime(0, 0) == 0);
    assert(ownerTaskTravelTime(10, 0) == std::numeric_limits<int>::max());
    assert(ownerTaskTravelTime(40, 10) > 0);
    OwnerTaskPathTotals pt;
    addOwnerTaskPath(pt, 40, 10, 5, 3, 2);
    assert(pt.travel > 0 && pt.auxiliary == 5 && pt.danger == 3 && pt.risk == 2);
    expect_throw<std::invalid_argument>([&] { addOwnerTaskPath(pt, -1, 10, 0, 0, 0); });
    auto g = make_grid_regions(4, 3);
    g[11].connections = {};
    for (auto& n : g) for (auto& e : n.connections) if (e.destination == 11) e.cost = 0;
    OwnerTaskProbe pr;
    RegionalQuery rq; rq.movement = {1, 1, 0, 0, 0, 0, 0};
    RegionalServices rsvc;
    rsvc.danger = [](int) { return 0; };
    int pb = 10;
    assert(advanceOwnerTaskProbe(pr, g, 0, 11, rq, {16, 12, 4}, pb, rsvc) == OwnerTaskProbeResult::failed);
    // Already-finished probe returns cached result immediately
    assert(advanceOwnerTaskProbe(pr, g, 0, 11, rq, {16, 12, 4}, pb, rsvc) == OwnerTaskProbeResult::failed);
    // Invalid domain throws
    pb = -1;
    expect_throw<std::invalid_argument>([&] { (void)advanceOwnerTaskProbe(pr, g, 0, 11, rq, {16, 12, 4}, pb, rsvc); });

    // 4. owner_group_task: singleton executeOwnerGroupTask + wizard priority + hold/move/skip branches
    AutonomousWorld sw; sw.dimensions = {32, 32, 4}; sw.creatures.resize(2);
    for (unsigned i = 0; i < 2; ++i) {
        sw.creatures[i].ai.active = 1; sw.creatures[i].ai.health = 100;
        sw.creatures[i].ai.owner = int(i); sw.creatures[i].ai.kind = 1;
        sw.creatures[i].ai.position = {int(i * 6), 2, 1};
    }
    OwnerKnowledge sk;
    OwnerMemory sm; sm.memory.key = 1; sm.markedTick = 5; sm.memory.actor.slot = 1;
    sk.records[0].push_back(sm);
    OwnerGroupTask sgt; sgt.root = 1; sgt.risk = 100;
    sgt.groups.nodes.resize(3);
    sgt.groups.nodes[0].parent = -1; sgt.groups.nodes[0].memoryKey = -1; sgt.groups.nodes[0].children = {1};
    sgt.groups.nodes[1].parent = 0; sgt.groups.nodes[1].memoryKey = -1; sgt.groups.nodes[1].children = {2};
    sgt.groups.nodes[1].position = {6, 2, 1};
    sgt.groups.nodes[2].parent = 1; sgt.groups.nodes[2].memoryKey = 1; sgt.groups.nodes[2].position = {6, 2, 1};
    int sb = 100;
    auto so = executeOwnerGroupTask(sgt, sk, 5, 0, 0, sw, 100, 90, 100, {50, 50}, sb);
    assert(so.continuing && so.kind == OwnerHostileOrderKind::target);
    // Inactive singleton returns empty order without throwing
    sw.creatures[0].ai.active = 0;
    auto soInact = executeOwnerGroupTask(sgt, sk, 5, 0, 0, sw, 100, 90, 100, {50, 50}, sb);
    assert(!soInact.continuing);
    expect_throw<std::invalid_argument>([&] { (void)executeOwnerGroupTask(sgt, sk, 5, 0, 2, sw, 100, 90, 100, {50, 50}, sb); });

    // Multi-member wizard multipliers, spread/hold, move-order (stale leaf), activeTask!=59, engaged skip
    AutonomousWorld mw; mw.dimensions = {64, 64, 4}; mw.creatures.resize(6);
    for (unsigned i = 0; i < 6; ++i) {
        mw.creatures[i].ai.active = 1; mw.creatures[i].ai.health = 100;
        mw.creatures[i].ai.owner = i < 4 ? 0 : 1;
        mw.creatures[i].ai.kind = (i == 0 || i == 4) ? 0 : 1; // 0=own wiz, 4=enemy wiz
        mw.creatures[i].ai.physical = (i % 2 == 0) ? 0 : 1;
    }
    mw.creatures[0].ai.position = {20, 2, 1}; // own wiz near root -> wizardHold
    mw.creatures[1].ai.position = {0, 2, 1};  // far melee -> increases maxNonWizSq & spread
    mw.creatures[2].ai.position = {18, 2, 1}; // close melee -> meleeHold; also idle ranged when toggled
    mw.creatures[3].ai.position = {15, 2, 1}; // activeTask=12 -> skipped
    mw.creatures[4].ai.position = {22, 2, 1}; mw.creatures[4].ai.target = 0; // enemy wiz targeting own wiz (*4 *4)
    mw.creatures[5].ai.position = {22, 2, 1}; mw.creatures[5].ai.target = 2; // enemy targeting own busy ranged (*2)
    mw.creatures[2].ai.engaged = 0; mw.creatures[2].ai.motion = 1;
    OwnerKnowledge mk;
    OwnerMemory m1; m1.memory.key = 1; m1.markedTick = 7; m1.memory.actor.slot = 4;
    OwnerMemory m2; m2.memory.key = 2; m2.markedTick = 7; m2.memory.actor.slot = 5;
    mk.records[0].push_back(m1);
    mk.records[0].push_back(m2);
    OwnerGroupTask mgt; mgt.root = 1; mgt.risk = 100;
    mgt.groups.nodes.resize(4);
    mgt.groups.nodes[0].parent = -1; mgt.groups.nodes[0].memoryKey = -1; mgt.groups.nodes[0].children = {1};
    mgt.groups.nodes[1].parent = 0; mgt.groups.nodes[1].memoryKey = -1; mgt.groups.nodes[1].children = {2, 3};
    mgt.groups.nodes[1].position = {22, 2, 1};
    mgt.groups.nodes[2].parent = 1; mgt.groups.nodes[2].memoryKey = 1; mgt.groups.nodes[2].position = {22, 2, 1};
    mgt.groups.nodes[3].parent = 1; mgt.groups.nodes[3].memoryKey = 2; mgt.groups.nodes[3].position = {22, 2, 1};
    std::vector<bool> mranged = {false, false, true, false, false, false};
    std::vector<unsigned> mact = {0, 0, 59, 12, 0, 0};
    std::vector<int> mspd = {50, 40, 60, 50, 50, 50};
    int mb = 100;
    auto mres = executeOwnerSourceGroupTask(mgt, mk, 7, 0, {0, 1, 2, 3}, mw,
        {100, 100, 100, 100}, {90, 90, 90, 90}, 100, {50, 50, 50, 50, 50, 50},
        mb, true, false, true, &mranged, &mact, &mspd);
    assert(mres.continuing && mres.orders[0].stop); // wizardHold
    // Stale tick -> no targets -> move order + wizardMarchHold
    mw.creatures[0].ai.position = {14, 2, 1}; // distSq = 64 (> 25) < wizardStandOffSq -> wizardMarchHold
    auto mstale = executeOwnerSourceGroupTask(mgt, mk, 99, 0, {0, 1}, mw,
        {100, 100}, {90, 90}, 100, {50, 50, 50, 50, 50, 50},
        mb, true, false, true, &mranged, nullptr, &mspd);
    assert(mstale.continuing && mstale.orders[0].stop && mstale.orders[1].kind == OwnerHostileOrderKind::move);

    // 5. owner_memory_groups validation error paths
    OwnerMemoryGroups mg;
    validateOwnerMemoryGroups(mg, {32, 32, 4}); // empty is valid
    mg.nodes.resize(1);
    mg.nodes[0].parent = 0; // root must have parent == -1
    expect_throw<std::invalid_argument>([&] { validateOwnerMemoryGroups(mg, {32, 32, 4}); });
    mg.nodes.resize(2);
    mg.nodes[0].parent = -1; mg.nodes[0].memoryKey = -1; mg.nodes[0].children = {1};
    mg.nodes[1].parent = 0; mg.nodes[1].memoryKey = 1; mg.nodes[1].children = {1}; // leaf with child
    expect_throw<std::invalid_argument>([&] { validateOwnerMemoryGroups(mg, {32, 32, 4}); });
    mg.nodes[1].children.clear(); mg.nodes[1].parent = 9; // parent mismatch
    expect_throw<std::invalid_argument>([&] { validateOwnerMemoryGroups(mg, {32, 32, 4}); });
    mg.nodes.resize(3);
    mg.nodes[0].children = {1, 2};
    mg.nodes[1].parent = 0; mg.nodes[1].memoryKey = 5;
    mg.nodes[2].parent = 0; mg.nodes[2].memoryKey = 5; // duplicate key
    expect_throw<std::invalid_argument>([&] { validateOwnerMemoryGroups(mg, {32, 32, 4}); });
    expect_throw<std::out_of_range>([&] { (void)ownerGroupKeys(mg, 99); });

    // 6. owner_campaign_kind11 extra branches: empty regions, invisible, claimed, hasWizard, executeCampaignKind11Task
    CampaignKind11Task k11;
    k11.owner = 0; k11.source = 1; k11.prepared.eligible = true; k11.prepared.fresh = true;
    k11.prepared.hasWizard = true; k11.prepared.deadline = 100; k11.attempts = 2;
    CampaignKind11CandidateServices k11s{};
    k11s.common.dimensions = {16, 16, 4};
    k11s.common.actorPool = [] { return std::vector<CampaignTaskId>{1, 2}; };
    k11s.common.actor = [](CampaignTaskId id) {
        CampaignCandidateActor a{}; a.owner = id == 1 ? 0u : 1u; a.position = {0, 0, 1}; a.region = 0; return a;
    };
    bool claimed = false;
    k11s.common.claim = [&](CampaignTaskId) -> std::optional<CampaignCandidateClaim> {
        return claimed ? std::optional<CampaignCandidateClaim>(CampaignCandidateClaim{11, 0}) : std::nullopt;
    };
    k11s.common.members = [](CampaignTaskId) { return std::vector<CampaignTaskId>{1}; };
    k11s.common.influence = [](CampaignTaskId, int) { return 1.f; };
    k11s.common.travel = [](CampaignTaskId, int c) { return c; };
    k11s.common.risk = [](CampaignTaskId, int) { return 5; };
    k11s.common.destinationBlocked = [](int) { return 1; };
    k11s.common.features = [](CampaignTaskId, CampaignTaskId, int, const std::array<unsigned, 67>&) {
        return std::array<int, 67>{};
    };
    k11s.common.score = [](unsigned, unsigned, const std::vector<int>&, int) { return 0.4f; };
    unsigned regCnt = 0;
    k11s.regionCount = [&] { return regCnt; };
    k11s.regionPosition = [](int r) { return Cell{r * 2, 0, 1}; };
    k11s.sight = [](CampaignTaskId) { return CampaignKind11Sight{2, 4}; };
    bool vis = false;
    k11s.visible = [&](Cell, Cell, std::uint32_t) { return vis; };
    k11s.expand = [](CampaignTaskId, int, const MovementPayload&) { return std::vector<Candidate>{}; };
    k11s.remaining = [](const CampaignWizardBudget& b) { return b.count; };
    k11s.memberCount = [](CampaignTaskId) { return 1; };
    CampaignWizardBudget kb{50, 0, 50};
    assert(!nextCampaignKind11Candidate(k11, 1, kb, rng, k11s).has_value()); // regCnt==0
    regCnt = 1; k11.attempts = 2;
    assert(!nextCampaignKind11Candidate(k11, 1, kb, rng, k11s).has_value()); // !visible
    vis = true; claimed = true; k11.attempts = 2;
    assert(!nextCampaignKind11Candidate(k11, 1, kb, rng, k11s).has_value()); // already claimed
    claimed = false; k11.attempts = 2;
    auto kr = nextCampaignKind11Candidate(k11, 1, kb, rng, k11s); // reg 0 == start, hasWizard + destBlocked
    assert(kr.has_value());
    saveCampaignKind11Winner(k11);
    CampaignKind11ExecutionServices ex{};
    ex.common.dimensions = {16, 16, 4};
    ex.common.actors = [](CampaignTaskId) { return std::vector<CampaignTaskId>{1}; };
    ex.common.actor = [](CampaignTaskId) {
        CampaignTaskActor a{}; a.position = {4, 0, 1}; return a;
    };
    ex.common.riskRejected = [](CampaignTaskId, int) { return false; };
    ex.common.commander = [](unsigned) { return std::nullopt; };
    ex.common.distressed = [](CampaignTaskId) { return false; };
    ex.common.busy = [](CampaignTaskId) { return false; };
    ex.common.stationary = [](CampaignTaskId) { return false; };
    ex.common.retreat = [](CampaignTaskId) { return false; };
    ex.common.movementAdjustment = [](CampaignTaskId) { return false; };
    ex.common.distanceSquared = [](Cell a, Cell b) { return (a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y); };
    ex.currentTask = [](CampaignTaskId, unsigned) { return std::nullopt; };
    ex.kindOfTask = [](CampaignTaskId) { return 0u; };
    ex.motionParameter = [](CampaignTaskId) { return 5; };
    ex.stop = [](CampaignTaskId, int) {};
    ex.order = [](CampaignTaskId) { return WizardPostMove{}; };
    ex.sight = [](CampaignTaskId) { return CampaignKind11Sight{2, 4}; };
    ex.visible = [](Cell, Cell, std::uint32_t) { return false; };
    ex.movementSuppressed = [](CampaignTaskId) { return false; };
    ex.groupMovementParameter = [](CampaignTaskId) { return false; };
    bool moved = false;
    ex.move = [&](CampaignTaskId, Cell, int, bool, bool) { moved = true; };
    int exb = 20;
    assert(executeCampaignKind11Task(k11, exb, ex) && moved);
}

} // namespace

int main() {
    test_regional_navigation_edges();
    test_owner_planner_and_features();
    test_memory_groups_probe_driver_decision_lifecycle_group_task();
    test_entangling_and_kind11_edges();
    test_regional_graph_and_maintenance();
    test_regional_danger_edges();
    test_deep_planner_decision_group_probe_kind11_edges();
    std::cout << "Creature AI edge coverage tests passed.\n";
    return 0;
}
