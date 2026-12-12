#include "../../apps/command-session/native_regional_graph.hpp"
#include "../../assets/persistence.hpp"
#include "../../reconstruction/motion/creature_profile.hpp"
#include "../../reconstruction/pathfinding/route_world.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace {
namespace cs = mnm::command_session;
namespace model = cs::model;
namespace r = mnm::reconstruction;
namespace assets = mnm::assets;
constexpr model::Extent dimensions{80, 80, 23};

template<class T> T field(const std::byte* bytes, std::size_t offset) {
    T value;
    std::memcpy(&value, bytes + offset, sizeof(value));
    return value;
}

std::array<model::RegionalCreatureShape, 28> readShapes(const char* path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("Missing installed creature.cfg");
    const assets::Bytes packed((std::istreambuf_iterator<char>(in)), {});
    const auto container = std::get<assets::PackedContainer>(assets::decodePackedContainer(packed));
    const auto cfg = std::get<assets::Config>(assets::decodeConfig(container.decoded));
    std::array<model::RegionalCreatureShape, 28> shapes;
    for (unsigned i = 0; i < shapes.size(); ++i) {
        const auto shape = r::normalizeCreatureMovementConfig(assets::creatureMovementConfig(cfg, i));
        shapes[i] = {shape.height, shape.width, shape.swimming};
    }
    return shapes;
}

bool onMap(model::Cell p) {
    return p.x >= 0 && p.x < dimensions.x && p.y >= 0 && p.y < dimensions.y &&
           p.z >= 0 && p.z < dimensions.z;
}

void projectTerrain(const r::RouteWorldSnapshot& terrain, cs::Continuation& world,
                    cs::NativeCreatureProfile& profile) {
    const auto d = terrain.dimensions;
    if (d.x != dimensions.x || d.y != dimensions.y || d.z != dimensions.z ||
        terrain.boundary != 0 || terrain.cells.size() != unsigned(d.x * d.y * d.z) ||
        terrain.rows.size() != unsigned(d.y) || terrain.layers.size() != unsigned(d.z))
        throw std::runtime_error("Expected the full Greenhenge terrain");
    for (int y = 0; y < d.y; ++y)
        if (terrain.rows[y] != y * d.x) throw std::runtime_error("Unexpected Greenhenge row stride");
    for (int z = 0; z < d.z; ++z)
        if (terrain.layers[z] != z * d.x * d.y) throw std::runtime_error("Unexpected Greenhenge layer stride");
    world.world.dimensions = dimensions;
    profile.boundary = terrain.boundary;
    profile.terrain = terrain.terrain;
    world.native.cells.reserve(terrain.cells.size());
    for (const auto& cell : terrain.cells) {
        const auto kind = field<std::uint16_t>(cell.unknown_00.data(), 0);
        if (kind >= profile.terrain.size() || (cell.occupant_04 != 0xffff && (cell.flags_0a & 3)))
            throw std::runtime_error("Expected occupancy-free Greenhenge terrain");
        cs::NativeGeometryCell native;
        native.kind = kind;
        native.flags = cell.flags_0a | (std::to_integer<unsigned>(cell.unknown_0b) << 8);
        native.links = field<std::uint16_t>(cell.unknown_06.data(), 2);
        native.occupant = cell.occupant_04;
        world.native.cells.push_back(native);
    }
}

std::vector<model::NavigationRegion> readPositions(const char* path, unsigned capacity) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("Missing captured node positions");
    std::vector<model::NavigationRegion> graph;
    while (in >> std::ws && in.peek() != std::istream::traits_type::eof()) {
        model::NavigationRegion region;
        auto& p = region.position;
        if (!(in >> p.x >> p.y >> p.z) || !onMap(p) || graph.size() == capacity)
            throw std::runtime_error("Invalid captured node position");
        graph.push_back(region);
    }
    if (graph.empty()) throw std::runtime_error("Empty captured graph");
    return graph;
}

void report(const std::vector<model::NavigationRegion>& graph, const r::RouteWorldSnapshot& terrain,
            const model::RegionalGraphServices& services) {
    const auto* actor = terrain.object.unknown_000.data();
    const auto* type = terrain.scalar_type.data();
    const model::Cell origin{field<int>(actor, 8), field<int>(actor, 12), field<int>(actor, 16)};
    const model::Cell goal{terrain.target.x, terrain.target.y, terrain.target.z};
    if (!onMap(origin) || !onMap(goal)) throw std::runtime_error("Invalid Regus endpoints");
    const r::CreatureMovementParameters movement{
        field<int>(type, 12), field<int>(type, 8), field<int>(actor, 0x104),
        field<int>(type, 0x44), 0, field<int>(actor, 0xa8), 0};
    const model::RegionalQuery query{movement, false, false, false};
    const model::RegionalServices lookup{
        [&](auto p) { return services.legal(p, movement); },
        [&](auto a, auto b) { return services.line(a, b, movement); },
        [&](auto a, auto b) {
            int budget = 12;
            const auto path = services.route(a, b, movement, budget);
            return !path.empty() && path.back() == b;
        }, {}};
    const auto start = model::lookupNavigationRegion(graph, origin, query, dimensions, services.boundary, 0, 0, lookup);
    const auto end = model::lookupNavigationRegion(graph, goal, query, dimensions, services.boundary, 0, 0, lookup);
    auto searchGraph = graph;
    std::array<int, 50> path;
    path.fill(-1);
    model::RegionalSearchState state;
    int budget = 150;
    int cost = -1;
    if (start >= 0 && end >= 0 &&
        model::searchNavigationRegions(searchGraph, start, end, query, dimensions, path, budget, true, state, lookup)) {
        const auto row = std::find_if(state.records.begin(), state.records.end(),
                                      [&](const auto& v) { return v.node == end; });
        if (row == state.records.end()) throw std::runtime_error("Missing reached target record");
        cost = r::neighbor_movement(row->movement).accumulated_cost;
    }
    std::cout << graph.size() << ' ' << start << ' ' << end << ' ' << cost;
    if (cost >= 0)
        for (const auto region : path) {
            if (region < 0) break;
            std::cout << ' ' << region;
        }
    std::cout << '\n';
    for (const auto& node : graph) {
        std::cout << node.position.x << ' ' << node.position.y << ' ' << node.position.z;
        for (const auto& edge : node.connections) {
            if (!edge.cost) continue;
            std::cout << ' ' << edge.cost << ' ' << edge.destination;
            for (const auto byte : edge.clearance) std::cout << ' ' << int(byte);
        }
        std::cout << '\n';
    }
}
} // namespace

int main(int argc, char** argv) try {
    if (argc != 4 && argc != 5)
        throw std::runtime_error("Usage: greenhenge-regional-graph TERRAIN CREATURE_CFG CAPACITY [POSITIONS]");
    const auto terrain = r::read_route_world(argv[1]);
    std::size_t consumed;
    const auto capacity = std::stoul(argv[3], &consumed);
    if (consumed != std::strlen(argv[3]) || capacity == 0 || capacity > 4096)
        throw std::runtime_error("Invalid graph capacity");
    cs::Continuation world;
    cs::NativeCreatureProfile profile;
    projectTerrain(*terrain, world, profile);
    const auto shapes = readShapes(argv[2]);
    cs::NativeCreatureGeometry geometry(world, profile);
    const auto services = cs::nativeRegionalGraphServices(world, profile, geometry);
    auto graph = argc == 5 ? readPositions(argv[4], capacity) : model::buildNavigationNodes(capacity, services);
    if (argc == 4) model::sortNavigationNodes(graph, capacity, dimensions);
    model::buildNavigationConnections(graph, shapes, true, services);
    report(graph, *terrain, services);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
