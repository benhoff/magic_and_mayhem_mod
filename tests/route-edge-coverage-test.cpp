#include "route_boundary.hpp"
#include "route_cell.hpp"
#include "route_cell_support.hpp"
#include "route_cell_validity.hpp"
#include "route_clearance.hpp"
#include "route_creature_acceptance.hpp"
#include "route_footprint_height.hpp"
#include "route_line.hpp"
#include "route_movement.hpp"
#include "route_occupancy.hpp"
#include "route_record_query.hpp"
#include "route_request.hpp"
#include "route_scalar.hpp"
#include "route_validity.hpp"
#include "route_world.hpp"

#include <cassert>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

using namespace mnm::reconstruction;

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

template <class T>
void write_bytes(void* base, std::size_t offset, T value) {
    std::memcpy(static_cast<std::byte*>(base) + offset, &value, sizeof(value));
}

void test_route_scalar_edges() {
    CreatureScalarState s{};
    s.type_3c = 0;
    s.type_10 = 400;
    s.default_scalar = 720;
    s.slope_global = 1.0F;
    for (unsigned i = 0; i < 48; ++i) s.type_d8[i] = 50 + (i % 12);

    // category 1..3 with type_3c == 0 returns default_scalar
    assert(base_movement_scalar(1, {1, 0, 0}, s) == 720);
    assert(base_movement_scalar(2, {1, 0, 0}, s) == 720);
    assert(base_movement_scalar(3, {1, 0, 0}, s) == 720);
    // category 1..3 with type_3c != 0 uses banks 2/3 and 0/1
    s.type_3c = 1;
    assert(base_movement_scalar(1, {1, 0, 0}, s) > 0);
    assert(base_movement_scalar(2, {1, 1, 0}, s) > 0);
    assert(base_movement_scalar(3, {0, 0, 1}, s) > 0);
    // category outside 0..4 gives 0
    assert(base_movement_scalar(-1, {1, 0, 0}, s) == 0);
    assert(base_movement_scalar(5, {1, 0, 0}, s) == 0);
    // invalid XY delta throws
    expect_throw<std::invalid_argument>([&] { (void)base_movement_scalar(0, {-2, 0, 0}, s); });
    expect_throw<std::invalid_argument>([&] { (void)base_movement_scalar(0, {2, 0, 0}, s); });
    expect_throw<std::invalid_argument>([&] { (void)base_movement_scalar(0, {0, -2, 0}, s); });
    expect_throw<std::invalid_argument>([&] { (void)base_movement_scalar(0, {0, 2, 0}, s); });

    // creature_movement_scalar: object_778/77c modifiers, argument==0, d.z==+1/-1/0,
    // category==4 vs !=4, acceleration >=0 and <0, clamping and non-clamping, discriminant <= 0, ftol bounds
    expect_throw<std::domain_error>([&] {
        (void)creature_movement_scalar(0, 0, {1, 0, 0}, 100, s);
    });
    s.object_778 = 1;
    s.object_77c = 1;
    auto up = creature_movement_scalar(4, 0, {1, 0, 1}, 0, s);
    auto dn = creature_movement_scalar(4, 0, {1, 0, -1}, 0, s);
    auto swim = creature_movement_scalar(4, 4, {1, 0, 1}, 0, s);
    assert(up.scalar > 0 && dn.scalar > 0 && swim.scalar > 0);

    // Acceleration < 0 (decelerating: prior > target), clamping vs non-clamping and negative discriminant
    s.object_778 = 0;
    s.object_77c = 0;
    s.type_10 = 10;
    auto decel_above = creature_movement_scalar(4, 0, {1, 0, 0}, 5000, s);
    assert(decel_above.scalar > 0);
    s.type_10 = 50000;
    auto decel_clamp = creature_movement_scalar(4, 0, {1, 0, 0}, 5000, s);
    assert(decel_clamp.scalar > 0);
    // Positive acceleration not reaching target (value < target)
    s.type_10 = 1;
    auto accel_partial = creature_movement_scalar(4, 0, {1, 0, 0}, 10, s);
    assert(accel_partial.scalar >= 10);
    // ftol non-finite / out-of-range branches
    s.slope_global = std::numeric_limits<float>::infinity();
    (void)creature_movement_scalar(4, 0, {1, 0, 1}, 10, s);
    s.slope_global = -1e30F;
    (void)creature_movement_scalar(4, 0, {1, 0, -1}, 10, s);
    s.slope_global = 1e30F;
    (void)creature_movement_scalar(4, 0, {1, 0, -1}, 10, s);

    // with_creature_scalar null provider guard
    NeighborHelpers nh;
    nh.dimensions = {8, 8, 4};
    expect_throw<std::invalid_argument>([&] { (void)with_creature_scalar(nh, {}); });
}

void test_footprint_height_and_route_line() {
    expect_throw<std::invalid_argument>([&] {
        (void)large_footprint_height({1, 1, 1, 1}, {});
    });
    assert(large_footprint_height({1, 0, 1, 1}, [](std::uint16_t) { return 8; }) == 0);
    assert(large_footprint_height({1, 2, 3, 4}, [](std::uint16_t k) {
        return k == 3 ? 0 : 10;
    }) == 0);
    assert(large_footprint_height({1, 2, 3, 4}, [](std::uint16_t k) {
        return k == 2 ? 6 : 20;
    }) == 6);

    CreatureMovementParameters p{1, 1, 1, 0, 0, 0, 0};
    CreatureLineServices svc{{8, 8, 4}, {}};
    expect_throw<std::invalid_argument>([&] { (void)test_creature_line({0, 0, 0}, {1, 0, 0}, p, svc); });
    svc.movement = [](Coordinates, Coordinates, const CreatureMovementParameters&, std::int32_t& cat, std::int32_t) {
        cat = 0;
        return true;
    };
    expect_throw<std::invalid_argument>([&] {
        (void)test_creature_line({-1, 0, 0}, {1, 0, 0}, p, svc);
    });
    expect_throw<std::invalid_argument>([&] {
        (void)test_creature_line({0, 0, 0}, {8, 0, 0}, p, svc);
    });
    expect_throw<std::invalid_argument>([&] {
        (void)test_creature_line({0, -1, 0}, {0, 0, 0}, p, svc);
    });
    expect_throw<std::invalid_argument>([&] {
        (void)test_creature_line({0, 8, 0}, {0, 0, 0}, p, svc);
    });
    expect_throw<std::invalid_argument>([&] {
        (void)test_creature_line({0, 0, -1}, {0, 0, 0}, p, svc);
    });
    expect_throw<std::invalid_argument>([&] {
        (void)test_creature_line({0, 0, 4}, {0, 0, 0}, p, svc);
    });
    for (MapDimensions bd : std::array<MapDimensions, 6>{{{0, 8, 4}, {4097, 8, 4}, {8, 0, 4}, {8, 4097, 4}, {8, 8, 0}, {8, 8, 257}}}) {
        CreatureLineServices bad_dim{bd, svc.movement};
        expect_throw<std::invalid_argument>([&] {
            (void)test_creature_line({0, 0, 0}, {0, 0, 0}, p, bad_dim);
        });
    }
    // Wrapping straight line across X/Y seams (both low and high wraps, and multi-step with previous check)
    assert(test_creature_line({0, 0, 0}, {7, 7, 3}, p, svc));
    assert(test_creature_line({7, 7, 3}, {1, 1, 3}, p, svc));
    // Non-flying blocked target (object_104 == 0) and top-layer flying target (z+1 == d.z)
    CreatureMovementParameters p_walk = p;
    p_walk.object_104 = 0;
    svc.movement = [](Coordinates from, Coordinates to, const CreatureMovementParameters&, std::int32_t& cat, std::int32_t) {
        cat = 0;
        if (from.x == 0 && to.x == 1 && from.z == to.z) return false;
        return true;
    };
    assert(!test_creature_line({0, 0, 1}, {1, 0, 1}, p_walk, svc));
    assert(!test_creature_line({0, 0, 3}, {1, 0, 3}, p, svc)); // z+1 == d.z cannot step over
    // Flying step-over target fallback (object_104 == 1): both step-up fails and step-down fails and success
    assert(test_creature_line({0, 0, 1}, {1, 0, 1}, p, svc));
    svc.movement = [](Coordinates from, Coordinates to, const CreatureMovementParameters&, std::int32_t& cat, std::int32_t) {
        cat = 0;
        if (to.z == 1) return false; // step down fails
        return true;
    };
    assert(!test_creature_line({0, 0, 1}, {1, 0, 1}, p, svc));
    // Blocked line returns false
    svc.movement = [](Coordinates, Coordinates, const CreatureMovementParameters&, std::int32_t&, std::int32_t) {
        return false;
    };
    assert(!test_creature_line({0, 0, 1}, {2, 0, 1}, p, svc));
}

std::vector<std::byte> serialize_snapshot(const char magic[8], const RouteWorldSnapshot& s,
                                          bool terrain_ref = false, std::uint32_t seq = 1,
                                          std::uint32_t ref_count = 2) {
    const std::uint32_t row_bytes = static_cast<std::uint32_t>(s.rows.size() * 4);
    const std::uint32_t layer_bytes = static_cast<std::uint32_t>(s.layers.size() * 4);
    const std::uint32_t cell_bytes = static_cast<std::uint32_t>(s.cells.size() * 12);
    const std::uint32_t terrain_bytes = terrain_ref ? 8u : static_cast<std::uint32_t>(s.terrain.size() * 0x164);
    const std::uint32_t obj_bytes = sizeof(s.object);
    const std::uint32_t scalar_bytes = static_cast<std::uint32_t>(s.scalar_type.size());
    const std::uint32_t gen_bytes = static_cast<std::uint32_t>(s.generator_type.size());
    std::vector<std::byte> out(92 + row_bytes + layer_bytes + cell_bytes + terrain_bytes +
                               obj_bytes + scalar_bytes + gen_bytes);
    std::memcpy(out.data(), magic, 8);
    const auto put_u = [&](unsigned idx, std::uint32_t v) { write_bytes(out.data(), 8 + idx * 4, v); };
    const auto put_i = [&](unsigned idx, std::int32_t v) { write_bytes(out.data(), 8 + idx * 4, v); };
    put_u(0, s.object_token);
    put_i(1, s.dimensions.x); put_i(2, s.dimensions.y); put_i(3, s.dimensions.z);
    put_i(4, s.plane_stride); put_i(5, s.boundary); put_i(6, s.budget);
    put_u(7, s.unknown_argument);
    put_i(8, s.target.x); put_i(9, s.target.y); put_i(10, s.target.z);
    put_u(11, s.default_scalar);
    write_bytes(out.data(), 8 + 12 * 4, s.slope_global);
    put_u(13, s.cell_base);
    put_u(14, row_bytes); put_u(15, layer_bytes); put_u(16, cell_bytes);
    put_u(17, terrain_bytes); put_u(18, obj_bytes); put_u(19, scalar_bytes); put_u(20, gen_bytes);
    std::size_t cur = 92;
    auto push = [&](const void* src, std::size_t n) {
        std::memcpy(out.data() + cur, src, n);
        cur += n;
    };
    push(s.rows.data(), row_bytes);
    push(s.layers.data(), layer_bytes);
    push(s.cells.data(), cell_bytes);
    if (terrain_ref) {
        write_bytes(out.data(), cur, seq);
        write_bytes(out.data(), cur + 4, ref_count);
        cur += 8;
    } else {
        push(s.terrain.data(), terrain_bytes);
    }
    push(&s.object, obj_bytes);
    push(s.scalar_type.data(), scalar_bytes);
    push(s.generator_type.data(), gen_bytes);
    assert(cur == out.size());
    return out;
}

RouteWorldSnapshot make_small_snapshot() {
    RouteWorldSnapshot s;
    s.dimensions = {4, 4, 2};
    s.plane_stride = 16;
    s.boundary = 1;
    s.budget = 10;
    s.object_token = 0x1200000;
    s.cell_base = 0x1000000;
    s.default_scalar = 720;
    s.slope_global = 0.969F;
    s.target = {2, 1, 1};
    s.rows = {0, 4, 8, 12};
    s.layers = {0, 16};
    s.cells.resize(32);
    s.terrain.resize(2);
    s.terrain[1].classification_94 = 16;
    s.terrain[1].flags_b0 = 8;
    for (int i = 0; i < 16; ++i) write_bytes(&s.cells[i], 0, std::uint16_t(1));
    write_bytes(&s.object, 8, 1);
    write_bytes(&s.object, 12, 1);
    write_bytes(&s.object, 16, 1);
    write_bytes(s.scalar_type.data(), 8, 1);
    write_bytes(s.scalar_type.data(), 12, 1);
    write_bytes(s.scalar_type.data(), 16, 500);
    for (unsigned i = 0; i < 48; ++i) write_bytes(s.scalar_type.data(), 0xd8 + i * 4, std::uint32_t(50));
    write_bytes(s.generator_type.data(), 0x589, 720);
    return s;
}

void test_route_world_edges() {
    // Missing file
    expect_throw<std::invalid_argument>([] { (void)read_route_world("/nonexistent/path/mnm_snapshot.bin"); });
    // Too small / bad magic
    std::vector<std::byte> tiny(10);
    expect_throw<std::invalid_argument>([&] { (void)decode_route_world(tiny); });
    std::vector<std::byte> bad_magic(92);
    expect_throw<std::invalid_argument>([&] { (void)decode_route_world(bad_magic); });

    // Valid MNMWLD01 + decode_route_world_into with terrain_sequence != nullptr (clears to 0)
    const auto base = make_small_snapshot();
    const auto bytes01 = serialize_snapshot("MNMWLD01", base);
    RouteWorldSnapshot dst;
    std::uint32_t seq = 99;
    decode_route_world_into(bytes01.data(), bytes01.size(), dst, &seq);
    assert(seq == 0 && dst.dimensions.x == 4);

    // Trailing bytes rejected
    auto trailing = bytes01;
    trailing.push_back(std::byte{0});
    expect_throw<std::invalid_argument>([&] { (void)decode_route_world(trailing); });

    // Compact MNMWLD02 (100x100x24, window side 41)
    RouteWorldSnapshot compact;
    compact.dimensions = {100, 100, 24};
    compact.plane_stride = 10000;
    compact.boundary = 1;
    compact.budget = 2;
    compact.object_token = 0x1200000;
    compact.cell_base = 0x1000000;
    compact.default_scalar = 720;
    compact.target = {12, 10, 1};
    compact.rows.resize(100);
    for (int y = 0; y < 100; ++y) compact.rows[y] = y * 100;
    compact.layers.resize(24);
    for (int z = 0; z < 24; ++z) compact.layers[z] = z * 10000;
    compact.cells.resize(41 * 41 * 24);
    compact.terrain.resize(2);
    compact.terrain[1].classification_94 = 16;
    write_bytes(&compact.object, 8, 10);
    write_bytes(&compact.object, 12, 10);
    write_bytes(&compact.object, 16, 1);
    write_bytes(compact.scalar_type.data(), 8, 1);
    write_bytes(compact.scalar_type.data(), 12, 1);
    write_bytes(compact.generator_type.data(), 0x589, 720);

    const auto bytes02 = serialize_snapshot("MNMWLD02", compact);
    auto dec02 = decode_route_world(bytes02);
    assert(dec02->window.side == 41);
    // Compact MNMWLD03 terrain reference
    const auto bytes03 = serialize_snapshot("MNMWLD03", compact, true, 7, 2);
    RouteWorldSnapshot dst03;
    std::uint32_t out_seq = 0;
    decode_route_world_into(bytes03.data(), bytes03.size(), dst03, &out_seq);
    assert(out_seq == 7 && dst03.terrain.size() == 2 && dst03.window.side == 41);
    // Invalid MNMWLD03 terrain reference (seq == 0)
    const auto bad03 = serialize_snapshot("MNMWLD03", compact, true, 0, 2);
    expect_throw<std::invalid_argument>([&] {
        decode_route_world_into(bad03.data(), bad03.size(), dst03, &out_seq);
    });
    // Compact window with invalid origin (x == -1)
    auto bad_origin = compact;
    write_bytes(&bad_origin.object, 8, -1);
    const auto bad02 = serialize_snapshot("MNMWLD02", bad_origin);
    expect_throw<std::invalid_argument>([&] { (void)decode_route_world(bad02); });

    // Non-canonical row/layer table triggers inverse coordinate map in snapshot_neighbors
    auto noncanon = std::make_shared<RouteWorldSnapshot>(base);
    std::swap(noncanon->rows[0], noncanon->rows[1]);
    auto nh_nc = snapshot_neighbors(noncanon);
    const auto tok = nh_nc.node_at({2, 0, 1});
    const auto pos = nh_nc.coordinates(tok);
    assert(pos.x == 2 && pos.y == 0 && pos.z == 1);
    // Canonical snapshot_neighbors error checks
    auto canon = std::make_shared<RouteWorldSnapshot>(base);
    auto nh = snapshot_neighbors(canon);
    expect_throw<std::invalid_argument>([&] { (void)nh.node_at({-1, 0, 0}); });
    expect_throw<std::invalid_argument>([&] { (void)nh.node_at({4, 0, 0}); });
    expect_throw<std::out_of_range>([&] { (void)nh.coordinates(canon->cell_base - 12); });
    expect_throw<std::out_of_range>([&] { (void)nh.coordinates(canon->cell_base + 1); });
    expect_throw<std::out_of_range>([&] { (void)nh.coordinates(canon->cell_base + 32 * 12); });
    expect_throw<std::invalid_argument>([&] { (void)nh.cell(canon->cell_base - 12); });
    expect_throw<std::invalid_argument>([&] { (void)nh.cell(canon->cell_base + 1); });
    (void)nh.cell(canon->cell_base);
    NeighborDescriptor bad_desc;
    bad_desc.mode = 1;
    bad_desc.object = canon->object_token;
    expect_throw<std::invalid_argument>([&] { (void)nh.record(bad_desc, {1, 1, 1}); });
    bad_desc.mode = 0;
    bad_desc.object = 999;
    expect_throw<std::invalid_argument>([&] { (void)nh.record(bad_desc, {1, 1, 1}); });
    expect_throw<std::invalid_argument>([&] { (void)nh.object_d03(999); });

    // validate() failure branches via snapshot_neighbors
    {
        auto s = std::make_shared<RouteWorldSnapshot>(base); s->dimensions.x = 0;
        expect_throw<std::invalid_argument>([&] { (void)snapshot_neighbors(s); });
        s = std::make_shared<RouteWorldSnapshot>(base); s->plane_stride = 0;
        expect_throw<std::invalid_argument>([&] { (void)snapshot_neighbors(s); });
        s = std::make_shared<RouteWorldSnapshot>(base); s->object_token = 0;
        expect_throw<std::invalid_argument>([&] { (void)snapshot_neighbors(s); });
        s = std::make_shared<RouteWorldSnapshot>(base); s->cell_base = 0xfffffff0u;
        expect_throw<std::invalid_argument>([&] { (void)snapshot_neighbors(s); });
        s = std::make_shared<RouteWorldSnapshot>(base);
        write_bytes(&s->cells[0], 0, std::uint16_t(99));
        expect_throw<std::invalid_argument>([&] { (void)snapshot_neighbors(s); });
    }

    // replay_decoded_route_sequence_call & all mismatch reasons
    RouteSequenceReplay replay;
    expect_throw<std::invalid_argument>([&] {
        (void)replay_decoded_route_sequence_call(replay, 0, 1, canon);
    });
    auto s1 = std::make_shared<RouteWorldSnapshot>(base);
    s1->budget = 1;
    auto r1 = replay_decoded_route_sequence_call(replay, 10, 1, s1);
    assert(r1.replayed && r1.search.stop == SearchStop::budget_exhausted);
    auto s_diff_dim = std::make_shared<RouteWorldSnapshot>(*s1);
    s_diff_dim->dimensions.z = 1; s_diff_dim->layers.resize(1);
    auto r_map = replay_decoded_route_sequence_call(replay, 10, 0, s_diff_dim);
    assert(!r_map.replayed && r_map.reason == "map_identity_changed");
    auto r_prior = replay_decoded_route_sequence_call(replay, 10, 0, s1);
    assert(!r_prior.replayed && r_prior.reason == "prior_failure");
    assert(replay_decoded_route_sequence_call(replay, 10, 1, s1).replayed);
    auto s_diff_req = std::make_shared<RouteWorldSnapshot>(*s1);
    s_diff_req->unknown_argument = 77;
    auto r_req = replay_decoded_route_sequence_call(replay, 10, 0, s_diff_req);
    assert(!r_req.replayed && r_req.reason == "request_identity_changed");
    assert(replay_decoded_route_sequence_call(replay, 10, 1, s1).replayed);
    auto s_diff_pos = std::make_shared<RouteWorldSnapshot>(*s1);
    write_bytes(&s_diff_pos->object, 8, 2);
    assert(replay_decoded_route_sequence_call(replay, 10, 0, s_diff_pos).reason == "request_identity_changed");
}

void test_component_guards() {
    // route_request guards
    ObjectPrefix obj{};
    EngineState eng{0, 8, 10, {}};
    SearchBackend dummy{[](RouteContextPrefix&, ObjectPrefix&, std::uint32_t,
                           std::int32_t, std::int32_t, std::int32_t, std::int32_t&, void*) {}, nullptr};
    expect_throw<std::invalid_argument>([&] { (void)route_request(obj, eng, 0, 0, 0, 0, dummy); });
    eng.x_dimension = 8; eng.y_dimension = 0;
    expect_throw<std::invalid_argument>([&] { (void)route_request(obj, eng, 0, 0, 0, 0, dummy); });

    // route_boundary guards (mode 1 missing support, mode 2 with valid previous)
    CreatureMovementParameters p{1, 1, 0, 2, 0, 0, 0};
    expect_throw<std::invalid_argument>([&] { (void)test_boundary({0, 0, 0}, p, {}); });
    {
        CreatureMovementParameters p_m1 = p; p_m1.type_44 = 1; p_m1.type_0c = 2;
        expect_throw<std::invalid_argument>([&] {
            (void)test_boundary({0, 0, 1}, p_m1, {[] { return 2; }, {}, {}});
        });
    }
    expect_throw<std::invalid_argument>([&] {
        (void)test_boundary({0, 0, 1}, p, {[] { return 2; }, {}, {}});
    });
    expect_throw<std::invalid_argument>([&] {
        (void)test_boundary({0, 0, 1}, p, {[] { return 2; }, [](Coordinates, const CreatureMovementParameters&) { return 1u; }, {}});
    });
    MovementHelpers mh_empty;
    mh_empty.dimensions = {4, 4, 2};
    mh_empty.boundary = [] { return 2; };
    mh_empty.record = [](Coordinates, const CreatureMovementParameters&) { return 1u; };
    auto mh_b = with_boundary_test(mh_empty);
    expect_throw<std::invalid_argument>([&] { (void)mh_b.check(MovementCheck::check_41a0, {0, 0, 1}, p); });
    expect_throw<std::invalid_argument>([&] { (void)mh_b.check(MovementCheck::check_46b0, {0, 0, 1}, p); });
    mh_empty.check = [](MovementCheck, Coordinates, const CreatureMovementParameters&) { return true; };
    auto mh_b_valid = with_boundary_test(mh_empty);
    assert(!mh_b_valid.check(MovementCheck::check_41a0, {0, 0, 1}, p));

    // route_cell guards
    expect_throw<std::invalid_argument>([&] { (void)test_cell({0, 0, 0}, 0, p, {{4, 4, 2}, {}}); });
    expect_throw<std::invalid_argument>([&] {
        (void)test_cell({0, 0, 0}, 0, p, {{0, 4, 2}, [](Coordinates, std::int32_t, const CreatureMovementParameters&) { return true; }});
    });
    expect_throw<std::invalid_argument>([&] {
        (void)test_cell({0, 0, 0}, 0, p, {{4, 0, 2}, [](Coordinates, std::int32_t, const CreatureMovementParameters&) { return true; }});
    });
    CreatureAcceptanceHelpers cah; cah.dimensions = {4, 4, 2};
    expect_throw<std::invalid_argument>([&] { (void)with_cell_test(cah, {{4, 5, 2}, {}}); });
    expect_throw<std::invalid_argument>([&] { (void)with_cell_test(cah, {{4, 4, 3}, {}}); });

    // route_creature_acceptance guards
    std::int32_t cat = 0;
    expect_throw<std::invalid_argument>([&] { (void)test_creature_cell(1, {0, 0, 0}, cah); });
    cah.object_state = [](std::uint32_t) { return CreatureAcceptanceState{}; };
    expect_throw<std::invalid_argument>([&] { (void)test_creature_cell(1, {0, 0, 0}, cah); });
    expect_throw<std::invalid_argument>([&] { (void)accept_creature_move(1, {0, 0, 0}, {1, 0, 0}, false, cat, cah); });
    NeighborHelpers nh; nh.dimensions = {4, 4, 2};
    expect_throw<std::invalid_argument>([&] { (void)with_creature_acceptance(nh, {{5, 4, 2}, {}, {}, {}}); });
    expect_throw<std::invalid_argument>([&] { (void)with_creature_acceptance(nh, {{4, 5, 2}, {}, {}, {}}); });
    expect_throw<std::invalid_argument>([&] { (void)with_creature_acceptance(nh, {{4, 4, 3}, {}, {}, {}}); });
    auto nh_ca = with_creature_acceptance(nh, cah);
    NeighborDescriptor md; md.mode = 1;
    expect_throw<std::invalid_argument>([&] {
        (void)nh_ca.accept(md, {0, 0, 0}, {1, 0, 0}, {}, false, cat);
    });

    // route_movement guards
    expect_throw<std::invalid_argument>([&] { (void)test_movement({0, 0, 0}, {1, 0, 0}, p, cat, -1, {}); });
    MovementHelpers mh_part;
    mh_part.dimensions = {4, 4, 2};
    mh_part.check = [](MovementCheck, Coordinates, const CreatureMovementParameters&) { return true; };
    expect_throw<std::invalid_argument>([&] { (void)test_movement({0, 0, 0}, {1, 0, 0}, p, cat, -1, mh_part); });
    mh_part.record = [](Coordinates, const CreatureMovementParameters&) { return 1u; };
    expect_throw<std::invalid_argument>([&] { (void)test_movement({0, 0, 0}, {1, 0, 0}, p, cat, -1, mh_part); });
    mh_part.boundary = [] { return 1; };
    expect_throw<std::invalid_argument>([&] { (void)test_movement({0, 0, 0}, {1, 0, 0}, p, cat, -1, mh_part); });
    expect_throw<std::invalid_argument>([&] { (void)with_movement_test({{5, 4, 2}, {}, {}, {}}, mh_part); });
    expect_throw<std::invalid_argument>([&] { (void)with_movement_test({{4, 5, 2}, {}, {}, {}}, mh_part); });
    expect_throw<std::invalid_argument>([&] { (void)with_movement_test({{4, 4, 3}, {}, {}, {}}, mh_part); });
    expect_throw<std::invalid_argument>([&] { (void)with_standard_movement_test(nh, {{5, 4, 2}, {}, {}, {}, {}}); });
    auto nh_sm = with_standard_movement_test(nh, mh_part);
    md.mode = 0;
    expect_throw<std::invalid_argument>([&] {
        (void)nh_sm.accept(md, {0, 0, 0}, {1, 0, 0}, {}, false, cat);
    });
    // Non-null creature_path delegation in with_standard_movement_test
    NeighborHelpers nh_chain = nh;
    nh_chain.accept = [](const NeighborDescriptor&, Coordinates, Coordinates,
                         const NeighborRecord&, bool, std::int32_t& out) { out = 2; return true; };
    auto nh_sm2 = with_standard_movement_test(nh_chain, mh_part);
    assert(nh_sm2.accept(md, {0, 0, 0}, {1, 0, 0}, {}, false, cat) && cat == 2);

    // route_validity, route_record_query, route_occupancy, route_cell_validity, route_cell_support, route_clearance guards
    expect_throw<std::invalid_argument>([&] { (void)test_validity({0, 0, 0}, p, {{4, 4, 2}, {}}); });
    expect_throw<std::invalid_argument>([&] { (void)with_validity_test(mh_part, {{4, 5, 2}, {}}); });
    expect_throw<std::invalid_argument>([&] { (void)with_validity_test(mh_part, {{4, 4, 3}, {}}); });
    auto mh_v = with_validity_test({{4, 4, 2}, {}, {}, {}, {}}, {{4, 4, 2}, [](Coordinates, const CreatureMovementParameters&) { return true; }});
    expect_throw<std::invalid_argument>([&] { (void)mh_v.check(MovementCheck::check_41a0, {0, 0, 0}, p); });

    RecordQueryHelpers rq; rq.dimensions = {4, 4, 2};
    CreatureMovementParameters p2 = p;
    p2.type_08 = 2;
    expect_throw<std::invalid_argument>([&] { (void)query_record({0, 0, 0}, p2, rq); });
    rq.query = [](Coordinates, const CreatureMovementParameters&) { return 0u; };
    rq.dimensions = {0, 4, 2};
    expect_throw<std::invalid_argument>([&] { (void)query_record({0, 0, 0}, p2, rq); });
    rq.dimensions = {4, 0, 2};
    expect_throw<std::invalid_argument>([&] { (void)query_record({0, 0, 0}, p2, rq); });
    rq.dimensions = {4, 4, 2};
    expect_throw<std::invalid_argument>([&] { (void)query_record({0, 0, 0}, p2, rq); }); // missing boundary
    expect_throw<std::invalid_argument>([&] { (void)with_record_query(mh_part, {{5, 4, 2}, {}, {}}); });
    expect_throw<std::invalid_argument>([&] { (void)with_record_query(mh_part, {{4, 5, 2}, {}, {}}); });
    expect_throw<std::invalid_argument>([&] { (void)with_record_query(mh_part, {{4, 4, 3}, {}, {}}); });

    std::vector<OccupancyCell> cells(32);
    std::vector<std::int32_t> rows{0, 4, 8, 12}, layers{0, 16};
    std::vector<TerrainValidityRecord> terrain(2);
    OccupancyMapView good_map{{4, 4, 2}, cells.data(), cells.size(), rows.data(), rows.size(), layers.data(), layers.size(), 16, 2, {}};
    CellValidityMapView good_view{good_map, terrain.data(), terrain.size()};

    // route_occupancy guards (including invalid dimensions on windowed map)
    for (MapDimensions bd : std::array<MapDimensions, 3>{{{0, 4, 2}, {4, 0, 2}, {4, 4, 0}}}) {
        OccupancyMapView wm = good_map;
        wm.dimensions = bd;
        wm.window = {0, 0, 2};
        expect_throw<std::invalid_argument>([&] { (void)occupancy_cell(wm, 0); });
    }
    expect_throw<std::out_of_range>([&] { (void)occupancy_cell({{4, 4, 2}, nullptr, 0, rows.data(), 4, layers.data(), 2, 16, 2, {}}, 0); });
    expect_throw<std::out_of_range>([&] { (void)occupancy_cell(good_map, 999); });
    expect_throw<std::invalid_argument>([&] { (void)test_occupancy({0, -1, 0}, 0, p, good_map); });
    expect_throw<std::invalid_argument>([&] { (void)test_occupancy({0, 0, -1}, 0, p, good_map); });
    expect_throw<std::invalid_argument>([&] { (void)test_occupancy({0, 9, 0}, 0, p, good_map); });
    expect_throw<std::invalid_argument>([&] { (void)test_occupancy({0, 0, 9}, 0, p, good_map); });
    expect_throw<std::invalid_argument>([&] {
        OccupancyMapView m = good_map; m.row_offsets = nullptr;
        (void)test_occupancy({0, 0, 0}, 0, p, m);
    });
    expect_throw<std::invalid_argument>([&] {
        OccupancyMapView m = good_map; m.layer_offsets = nullptr;
        (void)test_occupancy({0, 0, 0}, 0, p, m);
    });
    expect_throw<std::invalid_argument>([&] { (void)with_occupancy_test({{5, 4, 2}, {}}, good_map); });
    expect_throw<std::invalid_argument>([&] { (void)with_occupancy_test({{4, 5, 2}, {}}, good_map); });
    expect_throw<std::invalid_argument>([&] { (void)with_occupancy_test({{4, 4, 3}, {}}, good_map); });

    // route_cell_support & route_cell_validity & route_clearance guards
    write_bytes(&cells[0], 0, std::uint16_t(1));
    CellValidityMapView no_terrain{good_map, nullptr, 0};
    CellValidityMapView short_terrain{good_map, terrain.data(), 1};
    expect_throw<std::out_of_range>([&] { (void)test_cell_support({0, 0, 0}, p, no_terrain); });
    expect_throw<std::out_of_range>([&] { (void)test_cell_support({0, 0, 0}, p, short_terrain); });
    expect_throw<std::invalid_argument>([&] { (void)test_cell_support({0, -1, 0}, p, good_view); });
    expect_throw<std::invalid_argument>([&] { (void)test_cell_support({0, 0, -1}, p, good_view); });
    expect_throw<std::invalid_argument>([&] { (void)test_cell_support({0, 9, 0}, p, good_view); });
    expect_throw<std::invalid_argument>([&] { (void)test_cell_support({0, 0, 9}, p, good_view); });
    {
        CellValidityMapView m = good_view; m.map.row_offsets = nullptr;
        expect_throw<std::invalid_argument>([&] { (void)test_cell_support({0, 0, 0}, p, m); });
        m = good_view; m.map.layer_offsets = nullptr;
        expect_throw<std::invalid_argument>([&] { (void)test_cell_support({0, 0, 0}, p, m); });
    }
    expect_throw<std::invalid_argument>([&] { (void)with_cell_support({{5, 4, 2}, {}, {}}, good_view); });
    expect_throw<std::invalid_argument>([&] { (void)with_cell_support({{4, 5, 2}, {}, {}}, good_view); });
    expect_throw<std::invalid_argument>([&] { (void)with_cell_support({{4, 4, 3}, {}, {}}, good_view); });

    expect_throw<std::out_of_range>([&] { (void)test_cell_validity({0, 0, 0}, p, no_terrain); });
    expect_throw<std::out_of_range>([&] { (void)test_cell_validity({0, 0, 0}, p, short_terrain); });
    expect_throw<std::invalid_argument>([&] { (void)test_cell_validity({0, -1, 0}, p, good_view); });
    expect_throw<std::invalid_argument>([&] { (void)test_cell_validity({0, 0, -1}, p, good_view); });
    expect_throw<std::invalid_argument>([&] { (void)test_cell_validity({0, 9, 0}, p, good_view); });
    expect_throw<std::invalid_argument>([&] { (void)test_cell_validity({0, 0, 9}, p, good_view); });
    {
        CellValidityMapView m = good_view; m.map.row_offsets = nullptr;
        expect_throw<std::invalid_argument>([&] { (void)test_cell_validity({0, 0, 0}, p, m); });
        m = good_view; m.map.layer_offsets = nullptr;
        expect_throw<std::invalid_argument>([&] { (void)test_cell_validity({0, 0, 0}, p, m); });
    }
    expect_throw<std::invalid_argument>([&] { (void)with_cell_validity_test({{5, 4, 2}, {}}, good_view); });
    expect_throw<std::invalid_argument>([&] { (void)with_cell_validity_test({{4, 5, 2}, {}}, good_view); });
    expect_throw<std::invalid_argument>([&] { (void)with_cell_validity_test({{4, 4, 3}, {}}, good_view); });

    expect_throw<std::out_of_range>([&] { (void)test_tall_terrain({0, 0, 0}, p, no_terrain); });
    expect_throw<std::out_of_range>([&] { (void)test_tall_terrain({0, 0, 0}, p, short_terrain); });
    expect_throw<std::invalid_argument>([&] { (void)test_any_terrain({0, -1, 0}, p, good_view); });
    expect_throw<std::invalid_argument>([&] { (void)test_any_terrain({0, 0, -1}, p, good_view); });
    expect_throw<std::invalid_argument>([&] { (void)test_any_terrain({0, 9, 0}, p, good_view); });
    expect_throw<std::invalid_argument>([&] { (void)test_any_terrain({0, 0, 9}, p, good_view); });
    {
        CellValidityMapView m = good_view; m.map.row_offsets = nullptr;
        expect_throw<std::invalid_argument>([&] { (void)test_any_terrain({0, 0, 0}, p, m); });
        m = good_view; m.map.layer_offsets = nullptr;
        expect_throw<std::invalid_argument>([&] { (void)test_any_terrain({0, 0, 0}, p, m); });
        m = good_view; m.map.row_count = 0;
        expect_throw<std::invalid_argument>([&] { (void)test_any_terrain({0, 0, 0}, p, m); });
    }
    {
        CellValidityMapView bad_dim = good_view; bad_dim.map.dimensions.x = 0;
        expect_throw<std::invalid_argument>([&] { (void)test_any_terrain({0, 0, 0}, p, bad_dim); });
        bad_dim = good_view; bad_dim.map.dimensions.y = 0;
        expect_throw<std::invalid_argument>([&] { (void)test_any_terrain({0, 0, 0}, p, bad_dim); });
    }
    expect_throw<std::invalid_argument>([&] { (void)with_clearance_tests({{5, 4, 2}, {}, {}, {}, {}}, good_view); });
    expect_throw<std::invalid_argument>([&] { (void)with_clearance_tests({{4, 5, 2}, {}, {}, {}, {}}, good_view); });
    expect_throw<std::invalid_argument>([&] { (void)with_clearance_tests({{4, 4, 3}, {}, {}, {}, {}}, good_view); });
    auto mh_cl = with_clearance_tests({{4, 4, 2}, {}, {}, {}, {}}, good_view);
    expect_throw<std::invalid_argument>([&] { (void)mh_cl.check(MovementCheck::check_41a0, {0, 0, 0}, p); });
}

} // namespace

int main() {
    test_route_scalar_edges();
    test_footprint_height_and_route_line();
    test_route_world_edges();
    test_component_guards();
    std::cout << "Pathfinding edge coverage tests passed.\n";
    return 0;
}
