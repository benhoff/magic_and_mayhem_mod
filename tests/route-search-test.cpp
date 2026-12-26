#include "route_search.hpp"
#include <cassert>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace mnm::reconstruction;

template<class T> void put(void* base, std::size_t offset, T value) {
    std::memcpy(static_cast<std::byte*>(base) + offset, &value, sizeof(value));
}
Waypoint waypoint(const RouteContextPrefix& context, std::size_t index) {
    Waypoint result;
    std::memcpy(&result, context.route.unknown_14.data() + index * sizeof(result), sizeof(result));
    return result;
}

struct Graph {
    MapDimensions dimensions{80,80,8};
    std::map<NodeId, std::vector<Candidate>> edges;
    std::vector<NodeId> expanded;
    NodeId node(Coordinates p) const {
        return 0x1000U + 12U * static_cast<NodeId>(p.x + dimensions.x * (p.y + dimensions.y * p.z));
    }
    Coordinates position(NodeId node_id) const {
        const auto index = (node_id - 0x1000U) / 12;
        return {static_cast<std::int32_t>(index % dimensions.x),
                static_cast<std::int32_t>((index / dimensions.x) % dimensions.y),
                static_cast<std::int32_t>(index / (dimensions.x * dimensions.y))};
    }
    void edge(Coordinates from, Coordinates to, std::int32_t cost = 80, std::int32_t category = 1) {
        MovementPayload movement;
        movement.category = category;
        movement.unknown_04.fill(std::byte{0x7e});
        edges[node(from)].push_back({cost, node(to), movement});
    }
    SearchWorld world() {
        return {dimensions, [this](Coordinates p) { return node(p); },
            [this](NodeId id) { return position(id); },
            [this](NodeId id, const MovementPayload&, const ObjectPrefix&, std::uint32_t unknown) {
                assert(unknown == 42);
                expanded.push_back(id);
                return edges[id];
            }};
    }
};
struct Fixture {
    Graph graph;
    ObjectPrefix object{};
    RouteContextPrefix context{};
    SearchState state;
    std::int32_t budget = 300;
    Fixture() {
        object.route.unknown_14.fill(std::byte{0xa5});
        put(&object, 0x608, std::int32_t{6});
        context.unknown_route_flag = 1;
    }
    SearchResult run(Coordinates target) {
        return route_search(context, object, 42, target, budget, state, graph.world());
    }
};

void test_metric_and_heuristic() {
    assert(distance_metric(1,0,0) == 2);
    assert(distance_metric(1,1,0) == 3);
    assert(distance_metric(1,1,1) == 4);
    // Independent absolute-value/order enumeration of the six assembly branches.
    for (int x = -9; x <= 9; ++x) for (int y = -9; y <= 9; ++y) for (int z = -9; z <= 9; ++z) {
        const int a = x < 0 ? -x : x, b = y < 0 ? -y : y, c = z < 0 ? -z : z;
        const auto maximum = a >= b && a >= c ? a : (b >= c ? b : c);
        assert(distance_metric(x,y,z) == a + b + c + maximum);
    }
    assert(distance_metric(std::numeric_limits<std::int32_t>::max(),0,0) == -2);
    assert(distance_metric(std::numeric_limits<std::int32_t>::min(),0,0) == std::numeric_limits<std::int32_t>::min());
    assert(wrapped_difference(0,79,80) == 1);
    assert(wrapped_difference(79,0,80) == -1);
    assert(wrapped_difference(0,40,80) == 40);
    assert(wrapped_difference(0,3,7) == -3);
    assert(route_heuristic({0,0,0},{1,0,0},{80,80,8}) == 80);
    assert(route_heuristic({0,0,0},{1,1,0},{80,80,8}) == 120);
    assert(route_heuristic({0,0,0},{0,0,1},{80,80,8}) == 40);
    assert(route_heuristic({0,0,0},{79,79,1},{80,80,8}) == 140);
    const auto cells = adjacent_cells({0,0,1},{80,80,3});
    assert(cells.size() == 26);
    assert(cells[0].x == 0 && cells[0].y == 79 && cells[0].z == 1);
    assert(cells[8].x == 0 && cells[8].y == 0 && cells[8].z == 2);
    assert(cells[17].x == 0 && cells[17].y == 0 && cells[17].z == 0);
    assert(adjacent_cells({0,0,0},{80,80,3}).size() == 17);
    // Do not deduplicate on narrow wrapping maps; the engine iterates offsets.
    assert(adjacent_cells({0,0,0},{1,1,1}).size() == 8);
}

void test_routes_and_output() {
    Fixture f;
    f.graph.edge({0,0,0},{1,0,0});
    f.graph.edge({1,0,0},{1,0,1},40,5);
    const auto result = f.run({1,0,1});
    assert(result.stop == SearchStop::target_bound && result.expansions == 2);
    assert(f.budget == 298 && result.path.size() == 3);
    assert(f.context.unknown_route_flag == 1 && f.context.route.waypoint_count == 2);
    const auto first = waypoint(f.context,0), second = waypoint(f.context,1);
    assert(first.x == 1 && first.direction == 2 && first.vertical_delta == 0);
    assert(first.category == 1 && first.category_is_1_to_3 == 1);
    assert(second.z == 1 && second.direction == 2 && second.vertical_delta == 1);
    assert(second.category == 5 && second.category_is_1_to_3 == 0);
    // Only emitted slots changed. All unused route bytes came from the object.
    for (std::size_t i = 56; i < f.context.route.unknown_14.size(); ++i)
        assert(f.context.route.unknown_14[i] == std::byte{0xa5});
    assert(f.state.records.at(f.graph.node({1,0,1})).movement.unknown_04[23] == std::byte{0x7e});
    assert(f.state.records.at(f.graph.node({1,0,1})).priority == 20); // 120 - h(start=100)

    Fixture seam;
    seam.graph.edge({0,0,0},{79,0,0});
    seam.run({79,0,0});
    assert(waypoint(seam.context,0).direction == 6);

    Fixture truncated;
    for (int x = 0; x < 20; ++x) truncated.graph.edge({x,0,0},{x+1,0,0});
    const auto long_route = truncated.run({20,0,0});
    assert(long_route.path.size() == 21 && truncated.context.route.waypoint_count == 16);
    assert(waypoint(truncated.context,15).x == 16);
    for (std::size_t i = 16 * 28; i < truncated.context.route.unknown_14.size(); ++i)
        assert(truncated.context.route.unknown_14[i] == std::byte{0xa5});
}

void test_budget_and_continuation() {
    Fixture f;
    for (int x = 0; x < 3; ++x) f.graph.edge({x,0,0},{x+1,0,0});
    f.budget = 1;
    auto result = f.run({3,0,0});
    assert(result.stop == SearchStop::budget_exhausted && result.expansions == 1);
    assert(f.context.unknown_route_flag == 0 && f.context.route.waypoint_count == 0);
    assert(f.state.open.size() == 1 && f.state.open.begin()->second == f.graph.node({0,0,0}));
    assert(f.state.records.count(f.graph.node({1,0,0})) == 0); // discarded final candidates
    f.budget = 2;
    result = f.run({3,0,0});
    assert(result.stop == SearchStop::budget_exhausted && f.context.route.waypoint_count == 1);
    assert(f.state.open.begin()->second == f.graph.node({1,0,0}));
    f.budget = 3;
    result = f.run({3,0,0});
    assert(result.stop == SearchStop::target_bound && f.context.route.waypoint_count == 3);
    assert(f.budget == 1 && f.context.unknown_route_flag == 1);

    Fixture zero;
    zero.budget = 0;
    assert(zero.run({1,0,0}).stop == SearchStop::budget_exhausted);
    assert(zero.graph.expanded.empty() && zero.budget == 0);
    Fixture blocked;
    assert(blocked.run({1,0,0}).stop == SearchStop::queue_empty);
    assert(blocked.context.route.waypoint_count == 0 && blocked.context.unknown_route_flag == 1);
    Fixture same;
    assert(same.run({0,0,0}).stop == SearchStop::target_bound);
    assert(same.graph.expanded.empty() && same.budget == 300);
}

void test_duplicates_improvements_and_partial_path() {
    Fixture f;
    f.graph.edge({0,0,0},{1,0,0},200,5);
    f.graph.edge({0,0,0},{0,1,0},50,2);
    f.graph.edge({0,1,0},{1,0,0},20,3);
    const auto result = f.run({4,0,0});
    assert(result.stop == SearchStop::queue_empty && result.expansions == 4);
    assert(f.graph.expanded[2] == f.graph.node({1,0,0}));
    assert(f.graph.expanded[3] == f.graph.node({1,0,0})); // stale entry is expanded too
    assert(result.path.size() == 3 && result.path[1] == f.graph.node({0,1,0}));
    assert(f.context.route.target_x == 4 && f.context.route.waypoint_count == 2);
    assert(waypoint(f.context,1).category == 3);
    assert(f.state.best_node == f.graph.node({1,0,0}));

    Fixture ties;
    ties.graph.edge({0,0,0},{1,0,0},40);
    ties.graph.edge({0,0,0},{0,1,0},40);
    // Both priorities are zero for target (4,4). First candidate remains first.
    ties.run({4,4,0});
    assert(ties.graph.expanded[1] == ties.graph.node({1,0,0}));
    assert(ties.graph.expanded[2] == ties.graph.node({0,1,0}));
}

void test_request_bridge_and_guards() {
    Fixture f;
    f.graph.edge({0,0,0},{1,0,0});
    ReconstructedSearch search{{}, f.graph.world()};
    EngineState engine{80,80,300,{}};
    assert(route_request(f.object,engine,81,0,0,42,search_backend(search)));
    assert(f.object.route.target_x == 1 && f.object.route.waypoint_count == 1);
    assert(f.object.route_present == 1 && f.object.unknown_d03 == 0 && engine.node_budget == 300);
    Fixture invalid;
    invalid.context.unknown_route_flag = 0;
    try { invalid.run({1,0,0}); assert(false); } catch (const std::invalid_argument&) {}
    assert(invalid.graph.expanded.empty());
    invalid.context.unknown_route_flag = 1;
    try { invalid.run({1,0,-1}); assert(false); } catch (const std::invalid_argument&) {}

    const auto expect_invalid = [](auto&& fn) {
        bool threw = false;
        try { fn(); } catch (const std::invalid_argument&) { threw = true; }
        assert(threw);
    };
    // wrapped_difference domain guards
    expect_invalid([] { (void)wrapped_difference(0, 0, 0); });
    expect_invalid([] { (void)wrapped_difference(-1, 0, 8); });
    expect_invalid([] { (void)wrapped_difference(8, 0, 8); });
    expect_invalid([] { (void)wrapped_difference(0, -1, 8); });
    expect_invalid([] { (void)wrapped_difference(0, 8, 8); });
    // validate_dimensions and validate_coordinates domain guards
    expect_invalid([] { (void)adjacent_cells({0,0,0}, {0,8,8}); });
    expect_invalid([] { (void)adjacent_cells({0,0,0}, {8,0,8}); });
    expect_invalid([] { (void)adjacent_cells({0,0,0}, {8,8,0}); });
    expect_invalid([] { (void)adjacent_cells({-1,0,0}, {8,8,8}); });
    expect_invalid([] { (void)adjacent_cells({8,0,0}, {8,8,8}); });
    expect_invalid([] { (void)adjacent_cells({0,-1,0}, {8,8,8}); });
    expect_invalid([] { (void)adjacent_cells({0,8,0}, {8,8,8}); });
    expect_invalid([] { (void)adjacent_cells({0,0,-1}, {8,8,8}); });
    expect_invalid([] { (void)adjacent_cells({0,0,8}, {8,8,8}); });

    // Missing SearchWorld callbacks
    {
        auto w = f.graph.world(); w.node_at = {};
        expect_invalid([&] { route_search(f.context, f.object, 42, {1,0,0}, f.budget, f.state, w); });
        w = f.graph.world(); w.coordinates = {};
        expect_invalid([&] { route_search(f.context, f.object, 42, {1,0,0}, f.budget, f.state, w); });
        w = f.graph.world(); w.expand = {}; w.expand_into = {};
        expect_invalid([&] { route_search(f.context, f.object, 42, {1,0,0}, f.budget, f.state, w); });
    }
    // Zero start / destination / candidate node tokens
    {
        Fixture z;
        auto w = z.graph.world();
        w.node_at = [](Coordinates) { return NodeId{0}; };
        expect_invalid([&] { route_search(z.context, z.object, 42, {1,0,0}, z.budget, z.state, w); });
        w.node_at = [&](Coordinates p) { return p.x == 0 ? z.graph.node(p) : NodeId{0}; };
        expect_invalid([&] { route_search(z.context, z.object, 42, {1,0,0}, z.budget, z.state, w); });
        w = z.graph.world();
        w.expand = [](NodeId, const MovementPayload&, const ObjectPrefix&, std::uint32_t) {
            return std::vector<Candidate>{{40, 0, {}}};
        };
        expect_invalid([&] { route_search(z.context, z.object, 42, {1,0,0}, z.budget, z.state, w); });
    }
    // expand_into direct path, tag match, and tag mismatch fallback
    {
        Fixture direct;
        direct.graph.edge({0,0,0}, {1,0,0}, 40, 2);
        auto w = direct.graph.world();
        w.expand = {};
        int into_calls = 0;
        w.expand_into = [&](NodeId id, const MovementPayload&, const ObjectPrefix&, std::uint32_t,
                            std::vector<Candidate>& out) {
            ++into_calls;
            for (const auto& c : direct.graph.edges[id]) out.push_back(c);
        };
        auto r = route_search(direct.context, direct.object, 42, {1,0,0}, direct.budget, direct.state, w);
        assert(r.stop == SearchStop::target_bound && into_calls == 1);

        // If expand_into_tag disagrees with expand.target_type(), route_search must call expand.
        Fixture override_case;
        override_case.graph.edge({0,0,0}, {1,0,0}, 40, 1);
        auto w2 = override_case.graph.world();
        int fallback_calls = 0, skipped_into_calls = 0;
        w2.expand_into = [&](NodeId, const MovementPayload&, const ObjectPrefix&, std::uint32_t,
                             std::vector<Candidate>&) { ++skipped_into_calls; };
        w2.expand_into_tag = &typeid(int); // intentionally mismatches w2.expand.target_type()
        w2.expand = [&](NodeId id, const MovementPayload&, const ObjectPrefix&, std::uint32_t) {
            ++fallback_calls;
            return override_case.graph.edges[id];
        };
        auto r2 = route_search(override_case.context, override_case.object, 42, {1,0,0},
                               override_case.budget, override_case.state, w2);
        assert(r2.stop == SearchStop::target_bound && fallback_calls == 1 && skipped_into_calls == 0);

        // If both expand and expand_into are set with expand_into_tag == nullptr, prefer expand_into.
        Fixture untagged;
        untagged.graph.edge({0,0,0}, {1,0,0}, 40, 1);
        auto w3 = untagged.graph.world();
        int untagged_into = 0;
        w3.expand_into = [&](NodeId id, const MovementPayload&, const ObjectPrefix&, std::uint32_t,
                             std::vector<Candidate>& out) {
            ++untagged_into;
            for (const auto& c : untagged.graph.edges[id]) out.push_back(c);
        };
        w3.expand_into_tag = nullptr;
        auto r3 = route_search(untagged.context, untagged.object, 42, {1,0,0},
                               untagged.budget, untagged.state, w3);
        assert(r3.stop == SearchStop::target_bound && untagged_into == 1);
    }
    // Continuation with empty open queue
    {
        Fixture cont;
        cont.state.initialized = true;
        cont.state.best_node = cont.graph.node({0,0,0});
        cont.state.records[cont.state.best_node].priority = 0;
        cont.context.unknown_route_flag = 0;
        auto r = cont.run({1,0,0});
        assert(r.stop == SearchStop::queue_empty && r.expansions == 0);
    }
    // Cyclic and null predecessor chains throw runtime_error
    {
        Fixture bad;
        bad.state.initialized = true;
        const auto s_node = bad.graph.node({0,0,0});
        const auto a_node = bad.graph.node({1,0,0});
        bad.state.best_node = a_node;
        bad.state.records[s_node].priority = 0;
        bad.state.records[a_node].priority = 10;
        bad.state.records[a_node].predecessor = 0; // null predecessor before start
        bad.context.unknown_route_flag = 0;
        bool threw = false;
        try { bad.run({2,0,0}); } catch (const std::runtime_error&) { threw = true; }
        assert(threw);

        bad.state.records[a_node].predecessor = a_node; // cycle
        bad.context.unknown_route_flag = 0;
        threw = false;
        try { bad.run({2,0,0}); } catch (const std::runtime_error&) { threw = true; }
        assert(threw);
    }
    // Non-adjacent waypoint (|dx|>1 or |dy|>1) throws invalid_argument
    {
        for (Coordinates jump : std::array<Coordinates, 4>{{{2,0,0}, {78,0,0}, {0,2,0}, {0,78,0}}}) {
            Fixture nonadj;
            nonadj.graph.edge({0,0,0}, jump, 40, 1);
            expect_invalid([&] { nonadj.run(jump); });
        }
    }
    // Large candidate burst (> 1024) exercises ScratchCandidates capacity cap
    {
        Fixture burst;
        auto w = burst.graph.world();
        w.expand_into = [&](NodeId id, const MovementPayload&, const ObjectPrefix&, std::uint32_t,
                            std::vector<Candidate>& out) {
            if (id != burst.graph.node({0,0,0})) return;
            for (int i = 0; i < 1100; ++i) {
                out.push_back({40 + i, burst.graph.node({1,0,0}), {}});
            }
        };
        w.expand = {};
        auto r = route_search(burst.context, burst.object, 42, {1,0,0}, burst.budget, burst.state, w);
        assert(r.stop == SearchStop::target_bound);
    }
}

void test_containers_and_fifo() {
    // SearchOpenQueue: FIFO tie-breaking, sort_tail on iteration, pop, erase(begin/mid), clear, reserve
    SearchOpenQueue q;
    assert(q.empty() && q.size() == 0);
    q.reserve(8);
    q.emplace(20, 100);
    q.emplace(10, 200);
    q.emplace(10, 201);
    q.emplace(15, 300);
    q.emplace(10, 202);
    assert(!q.empty() && q.size() == 5);
    assert(q.top().first == 10 && q.top().second == 200);
    std::vector<std::pair<std::int32_t, NodeId>> items;
    for (auto it = q.begin(); it != q.end(); it++) {
        items.push_back(*it);
    }
    assert(items.size() == 5);
    assert(items[0].first == 10 && items[0].second == 200);
    assert(items[1].first == 10 && items[1].second == 201);
    assert(items[2].first == 10 && items[2].second == 202);
    assert(items[3].first == 15 && items[3].second == 300);
    assert(items[4].first == 20 && items[4].second == 100);
    // Erase non-front element (both sorted and unsorted paths)
    auto second_it = q.begin();
    ++second_it;
    q.erase(second_it);
    assert(q.size() == 4);
    q.emplace(5, 50); // breaks sorted_ flag
    auto mid_it = q.begin();
    ++mid_it;
    q.erase(mid_it);
    assert(q.size() == 4 && q.top().first == 5 && q.top().second == 50);
    q.erase(q.begin());
    assert(q.size() == 3);
    q.erase(q.end()); // no-op out-of-range iterator
    assert(q.size() == 3);
    q.pop(); q.pop(); q.pop();
    assert(q.empty());
    q.clear();
    assert(q.empty());

    // SearchRecordMap: fresh emplace without prior reserve, smaller reserve no-op, rehash, collisions
    SearchRecordMap fresh;
    fresh.emplace(7, NodeRecord{12, 0, {}});
    fresh.reserve(2); // needed <= buckets_.size()
    assert(fresh.at(7).priority == 12);

    // SearchRecordMap: empty queries, reserve(0/grow), rehash, linear probing, duplicate emplace, const/non-const at, clear
    SearchRecordMap m;
    assert(m.empty() && m.size() == 0 && m.count(1) == 0);
    m.clear(); // clear on empty
    m.reserve(0);
    m.reserve(4);
    bool threw = false;
    try { (void)m.at(1); } catch (const std::out_of_range&) { threw = true; }
    assert(threw);
    const SearchRecordMap& cm = m;
    threw = false;
    try { (void)cm.at(1); } catch (const std::out_of_range&) { threw = true; }
    assert(threw);

    // Insert enough keys to force multiple rehashes and bucket probe collisions
    for (NodeId k = 1; k <= 200; ++k) {
        NodeRecord rec;
        rec.priority = static_cast<std::int32_t>(k * 3);
        auto [it, inserted] = m.emplace(k, rec);
        assert(inserted && it->first == k && it->second.priority == static_cast<std::int32_t>(k * 3));
    }
    // Duplicate emplace must not overwrite
    {
        NodeRecord other;
        other.priority = -999;
        auto [it, inserted] = m.emplace(42, other);
        assert(!inserted && it->second.priority == 126);
    }
    // Exercise operator[] grow/rehash path as well
    for (NodeId k = 201; k <= 500; ++k) {
        m[k].priority = static_cast<std::int32_t>(k);
    }
    assert(m.size() == 500 && m.count(42) == 1 && m.count(9999) == 0);
    assert(m.at(42).priority == 126 && cm.at(500).priority == 500);
    m.reserve(600);
    std::size_t visited = 0;
    for (const auto& [k, rec] : cm) { (void)k; (void)rec; ++visited; }
    assert(visited == 500);
    m.clear();
    assert(m.empty() && m.size() == 0 && m.count(42) == 0);

    // ScopedSearchState: pool reuse, nested re-entrancy, and clean reset
    {
        ScopedSearchState outer;
        outer.state.open.emplace(10, 1);
        outer.state.records[1].priority = 10;
        outer.state.best_node = 1;
        outer.state.best_heuristic = 5;
        outer.state.initialized = true;
        {
            ScopedSearchState inner;
            assert(inner.state.open.empty() && inner.state.records.empty() && !inner.state.initialized);
            inner.state.open.emplace(20, 2);
            inner.state.records[2].priority = 20;
        }
        assert(outer.state.open.size() == 1 && outer.state.records.size() == 1);
    }
    {
        ScopedSearchState reused;
        assert(reused.state.open.empty() && reused.state.records.empty() && !reused.state.initialized);
        assert(reused.state.open.capacity() > 0 && reused.state.records.capacity() > 0);
    }
}

int main() {
    test_metric_and_heuristic();
    test_routes_and_output();
    test_budget_and_continuation();
    test_duplicates_improvements_and_partial_path();
    test_request_bridge_and_guards();
    test_containers_and_fifo();
    std::cout << "Search reconstruction tests passed.\n";
}
