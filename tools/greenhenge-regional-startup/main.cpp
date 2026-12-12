#include "../../apps/command-session/native_regional_graph.hpp"
#include "../../assets/map.hpp"
#include "../../assets/mps.hpp"
#include "../../reconstruction/creature-ai/regional_startup_graph.hpp"
#include "../../reconstruction/motion/creature_profile.hpp"
#include "../../reconstruction/pathfinding/route_world.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace {
namespace a = mnm::assets;
namespace cs = mnm::command_session;
namespace m = mnm::reconstruction::combat;
namespace r = mnm::reconstruction;
constexpr m::Extent dimensions{80, 80, 23};
constexpr unsigned recordSize = 520;

unsigned word(const std::uint8_t* p) {
    return unsigned(p[0]) | (unsigned(p[1]) << 8) | (unsigned(p[2]) << 16) | (unsigned(p[3]) << 24);
}

int signedWord(unsigned value) {
    return value <= 0x7fffffffu ? int(value) : -1 - int(~value);
}

a::Bytes fileBytes(const char* path) {
    std::ifstream in(path, std::ios::binary);
    if (!in)
        throw std::runtime_error(std::string("Could not read ") + path);
    return {std::istreambuf_iterator<char>(in), {}};
}

int number(const char* input) {
    std::size_t end;
    const auto value = std::stoi(input, &end);
    if (end != std::strlen(input))
        throw std::invalid_argument("Expected an integer startup argument");
    return value;
}

std::vector<m::NavigationRegion> readSeed(const char* path, unsigned capacity) {
    const auto bytes = fileBytes(path);
    if (bytes.empty() || bytes.size() % recordSize || bytes.size() / recordSize > capacity)
        throw std::invalid_argument("Invalid regional seed stream size");
    std::vector<m::NavigationRegion> graph;
    graph.reserve(bytes.size() / recordSize);
    for (std::size_t i = 0; i < bytes.size(); i += recordSize) {
        const auto* p = bytes.data() + i;
        m::NavigationRegion node;
        node.position = {signedWord(word(p)), signedWord(word(p + 4)), signedWord(word(p + 8))};
        p += 12;
        for (auto& edge : node.connections) {
            edge.cost = signedWord(word(p));
            edge.destination = signedWord(word(p + 4));
            for (unsigned j = 0; j < edge.clearance.size(); ++j)
                edge.clearance[j] = p[8 + j] <= 127 ? int(p[8 + j]) : int(p[8 + j]) - 256;
            p += 28;
        }
        node.parameter = word(p);
        graph.push_back(node);
    }
    return graph;
}

void writeGraph(const char* path, const std::vector<m::NavigationRegion>& graph) {
    std::ofstream out(path, std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    const auto writeWord = [&](unsigned value) {
        for (unsigned shift = 0; shift < 32; shift += 8)
            out.put(char(std::uint8_t(value >> shift)));
    };
    for (const auto& node : graph) {
        writeWord(node.position.x);
        writeWord(node.position.y);
        writeWord(node.position.z);
        for (const auto& edge : node.connections) {
            writeWord(edge.cost);
            writeWord(edge.destination);
            for (auto byte : edge.clearance)
                out.put(char(byte));
        }
        writeWord(node.parameter);
    }
    out.close();
}

std::unique_ptr<a::AssetFile> asset(const a::AssetStore& store, const std::string& path) {
    auto input = store.open(path);
    if (const auto* error = std::get_if<a::Error>(&input))
        throw std::runtime_error(path + " " + error->detail);
    return std::get<std::unique_ptr<a::AssetFile>>(std::move(input));
}

m::Cell transformPoint(const a::MpsPlacement& point, int x, int y, int w, int h, unsigned rotation) {
    const auto [u, v, z] = point.position;
    if (u < 0 || u >= w || v < 0 || v >= h || z < 0 || z >= dimensions.z - 1)
        throw std::invalid_argument("Power point outside its section");
    const std::array<std::pair<int, int>, 4> rotated{{{u, v}, {h-1-v, u}, {w-1-u, h-1-v}, {v, w-1-u}}};
    // The Greenhenge startup world carries the terrain-16 power point support.
    return {x + rotated.at(rotation).first, y + rotated.at(rotation).second, z + 1};
}

std::array<m::RegionalCreatureShape, 28> readShapes(const char* path) {
    const auto container = std::get<a::PackedContainer>(a::decodePackedContainer(fileBytes(path)));
    const auto config = std::get<a::Config>(a::decodeConfig(container.decoded));
    std::array<m::RegionalCreatureShape, 28> shapes{};
    for (unsigned i = 0; i < shapes.size(); ++i) {
        const auto p = r::normalizeCreatureMovementConfig(a::creatureMovementConfig(config, i));
        shapes[i] = {p.height, p.width, p.swimming};
    }
    return shapes;
}

void loadGeometry(const r::RouteWorldSnapshot& snapshot, cs::Continuation& world,
                  cs::NativeCreatureProfile& profile) {
    const auto d = snapshot.dimensions;
    if (d.x != dimensions.x || d.y != dimensions.y || d.z != dimensions.z || snapshot.boundary != 0 ||
        snapshot.cells.size() != unsigned(d.x*d.y*d.z))
        throw std::invalid_argument("Expected a Greenhenge startup geometry snapshot");
    for (int y = 0; y < d.y; ++y)
        if (snapshot.rows.at(y) != y*d.x)
            throw std::invalid_argument("Unexpected startup row stride");
    for (int z = 0; z < d.z; ++z)
        if (snapshot.layers.at(z) != z*d.x*d.y)
            throw std::invalid_argument("Unexpected startup layer stride");

    world.world.dimensions = dimensions;
    profile.boundary = snapshot.boundary;
    profile.terrain = snapshot.terrain;
    world.native.cells.reserve(snapshot.cells.size());
    for (const auto& cell : snapshot.cells) {
        cs::NativeGeometryCell native;
        const auto word16 = [](const std::byte* p) {
            return std::to_integer<unsigned>(p[0]) | (std::to_integer<unsigned>(p[1]) << 8);
        };
        native.kind = word16(cell.unknown_00.data());
        native.links = word16(cell.unknown_06.data() + 2);
        native.flags = cell.flags_0a | (std::to_integer<unsigned>(cell.unknown_0b) << 8);
        native.occupant = cell.occupant_04;
        if (native.kind >= profile.terrain.size() || (native.occupant != 0xffff && (native.flags & 3)))
            throw std::invalid_argument("Expected occupancy-free Greenhenge startup geometry");
        world.native.cells.push_back(native);
    }
}

template<class T> int field(const T& bytes, std::size_t offset) {
    return signedWord(word(reinterpret_cast<const std::uint8_t*>(bytes.data() + offset)));
}

void reportRoute(std::vector<m::NavigationRegion> graph, const r::RouteWorldSnapshot& terrain,
                 const m::RegionalGraphServices& services) {
    const auto& actor = terrain.object.unknown_000;
    const auto& type = terrain.scalar_type;
    const m::Cell origin{field(actor, 8), field(actor, 12), field(actor, 16)};
    const m::Cell goal{terrain.target.x, terrain.target.y, terrain.target.z};
    const r::CreatureMovementParameters movement{
        field(type, 12), field(type, 8), field(actor, 0x104), field(type, 0x44), 0, field(actor, 0xa8), 0};
    const m::RegionalQuery query{movement, false, false, false};
    const m::RegionalServices lookup{
        [&](auto p) { return services.legal(p, movement); },
        [&](auto from, auto to) { return services.line(from, to, movement); },
        [&](auto from, auto to) {
            int budget = 12;
            const auto path = services.route(from, to, movement, budget);
            return !path.empty() && path.back() == to;
        }, {}};
    const auto start = m::lookupNavigationRegion(graph, origin, query, dimensions, services.boundary, 0, 0, lookup);
    const auto end = m::lookupNavigationRegion(graph, goal, query, dimensions, services.boundary, 0, 0, lookup);
    m::RegionalSearchState state;
    std::array<int, 50> path;
    path.fill(-1);
    int budget = 150;
    if (start < 0 || end < 0 ||
        !m::searchNavigationRegions(graph, start, end, query, dimensions, path, budget, true, state, lookup))
        throw std::runtime_error("Could not reproduce the regional planning query");
    const auto result = std::find_if(state.records.begin(), state.records.end(),
                                      [&](const auto& row) { return row.node == end; });
    if (result == state.records.end())
        throw std::runtime_error("Missing the reached destination");
    const auto cost = r::neighbor_movement(result->movement).accumulated_cost;
    std::cout << start << ' ' << end << ' ' << cost;
    for (const auto id : path) {
        if (id < 0) break;
        std::cout << ' ' << id;
    }
    std::cout << '\n';
}

} // namespace

int main(int argc, char** argv) try {
    if (argc < 11 || (argc - 7) % 4)
        throw std::invalid_argument("Usage: greenhenge-regional-startup INSTALL GRID CREATURE_CFG CAPACITY SEED OUTPUT [SECTION X Y ROTATION]...");
    const auto store = std::get<a::AssetStore>(a::AssetStore::create(argv[1]));
    const auto snapshot = r::read_route_world(argv[2]);
    const auto shapes = readShapes(argv[3]);
    const unsigned capacity = number(argv[4]);
    if (!capacity || capacity > 4096)
        throw std::invalid_argument("Invalid startup capacity");
    auto graph = readSeed(argv[5], capacity);
    cs::Continuation world;
    cs::NativeCreatureProfile profile;
    loadGeometry(*snapshot, world, profile);
    cs::NativeCreatureGeometry geometry(world, profile);
    const auto services = cs::nativeRegionalGraphServices(world, profile, geometry);

    std::vector<m::RegionalStartupSection> sections;
    std::vector<m::Cell> points;
    for (int i = 7; i < argc; i += 4) {
        const std::string stem = argv[i];
        const int x = number(argv[i+1]), y = number(argv[i+2]);
        const unsigned rotation = number(argv[i+3]);
        const auto map = std::get<a::MapAsset>(a::loadMap(*asset(store, stem + ".map")));
        const auto mps = std::get<a::MpsAsset>(a::loadMps(*asset(store, stem + ".mps")));
        const int width = map.width, height = map.height;
        if (rotation > 3 || x < 0 || x >= dimensions.x || y < 0 || y >= dimensions.y)
            throw std::invalid_argument("Invalid startup section origin or rotation");
        sections.push_back({x, y, rotation % 2 ? height : width, rotation % 2 ? width : height, rotation});
        for (const auto& point : mps.placements)
            if (point.kind == a::MpsKind::artifact && point.parameters[0] == 61 && point.parameters[1] == 100)
                points.push_back(transformPoint(point, x, y, width, height, rotation));
    }

    m::NavigationMaintenance maintenance;
    m::finalizeRegionalGraph(graph, capacity, sections, points, shapes, maintenance, services);
    reportRoute(graph, *snapshot, services);
    writeGraph(argv[6], graph);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
