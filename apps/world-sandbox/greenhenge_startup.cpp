#include "greenhenge_startup.hpp"

#include "../command-session/native_regional_graph.hpp"
#include "../../assets/map.hpp"
#include "../../assets/mps.hpp"
#include "../../reconstruction/creature-ai/regional_seed_graph.hpp"
#include "../../reconstruction/creature-ai/regional_startup_graph.hpp"
#include "../../reconstruction/motion/creature_profile.hpp"

#include <stdexcept>

namespace mnm::sandbox {
namespace {
namespace a = assets;
namespace cs = command_session;
namespace m = reconstruction::combat;
namespace r = reconstruction;
constexpr m::Extent dimensions{80, 80, 23};

template<class T, class E>
T unpack(std::variant<T, E> result, const std::string& path) {
    if (const auto* error = std::get_if<E>(&result))
        throw std::runtime_error(path + " " + error->detail);
    return std::get<T>(std::move(result));
}

auto open(const a::AssetStore& store, const std::string& file) {
    return unpack(store.open(file), file);
}

std::uint16_t word(const std::byte* p) {
    return std::uint16_t(std::to_integer<unsigned>(p[0]) | (std::to_integer<unsigned>(p[1]) << 8));
}

void projectTerrain(const r::RouteWorldSnapshot& terrain, cs::Continuation& world,
                    cs::NativeCreatureProfile& profile) {
    const auto d = terrain.dimensions;
    if (d.x != dimensions.x || d.y != dimensions.y || d.z != dimensions.z || terrain.boundary != 0 ||
        terrain.cells.size() != unsigned(d.x*d.y*d.z))
        throw std::runtime_error("Unexpected Greenhenge startup terrain extent");
    for (int y = 0; y < d.y; ++y)
        if (terrain.rows.at(y) != y*d.x)
            throw std::runtime_error("Unexpected Greenhenge startup terrain row stride");
    for (int z = 0; z < d.z; ++z)
        if (terrain.layers.at(z) != z*d.x*d.y)
            throw std::runtime_error("Unexpected Greenhenge startup terrain layer stride");

    world.world.dimensions = dimensions;
    profile.boundary = terrain.boundary;
    profile.terrain = terrain.terrain;
    world.native.cells.reserve(terrain.cells.size());
    for (const auto& raw : terrain.cells) {
        cs::NativeGeometryCell cell{word(raw.unknown_00.data()), raw.occupant_04,
            std::uint16_t(raw.flags_0a | (std::to_integer<unsigned>(raw.unknown_0b) << 8)),
            word(raw.unknown_06.data() + 2)};
        if (cell.kind >= profile.terrain.size() || (cell.occupant != 0xffff && (cell.flags & 3)))
            throw std::runtime_error("Expected occupancy-free Greenhenge startup terrain");
        world.native.cells.push_back(cell);
    }
}

m::Cell powerPoint(const a::MpsPlacement& point, const GreenhengeSectionPlacement& section, int w, int h) {
    const auto [x, y, z] = point.position;
    if (x < 0 || x >= w || y < 0 || y >= h || z < 0 || z >= dimensions.z - 1)
        throw std::runtime_error("Greenhenge power point outside its section");
    const std::array<std::pair<int, int>, 4> rotated{{{x, y}, {h-1-y, x}, {w-1-x, h-1-y}, {y, w-1-x}}};
    const auto [u, v] = rotated.at(section.rotation);
    // This startup fixture raises authored power-point nodes above their support.
    return {section.x + u, section.y + v, z + 1};
}

} // namespace

std::vector<m::NavigationRegion> buildGreenhengeStartupGraph(
    const std::filesystem::path& installation, const std::vector<std::byte>& bytes,
    unsigned capacity, const std::array<GreenhengeSectionPlacement, 7>& placements) {
    const auto store = unpack(a::AssetStore::create(installation), installation.string());
    std::array<a::NodAsset, 7> files;
    std::vector<m::NodSectionPlacement> seed;
    std::vector<m::RegionalStartupSection> bounds;
    std::vector<m::Cell> points;
    for (unsigned i = 0; i < placements.size(); ++i) {
        const auto& p = placements[i];
        if (p.section < 0 || p.section > 99 || p.x < 0 || p.x >= dimensions.x ||
            p.y < 0 || p.y >= dimensions.y || p.rotation > 3)
            throw std::runtime_error("Invalid Greenhenge section placement");
        const auto name = std::string("Realms/Celtic/Plains/CPsec") +
                          (p.section < 10 ? "0" : "") + std::to_string(p.section);
        const auto nodPath = name + ".nod", mapPath = name + ".map", mpsPath = name + ".mps";
        files[i] = unpack(a::loadNod(*open(store, nodPath)), nodPath);
        const auto map = unpack(a::loadMap(*open(store, mapPath)), mapPath);
        const auto mps = unpack(a::loadMps(*open(store, mpsPath)), mpsPath);
        const int w = map.width, h = map.height;
        seed.push_back({files[i], w, h, p.x, p.y, p.rotation});
        bounds.push_back({p.x, p.y, p.rotation % 2 ? h : w, p.rotation % 2 ? w : h, p.rotation});
        for (const auto& placement : mps.placements)
            if (placement.kind == a::MpsKind::artifact &&
                placement.parameters[0] == 61 && placement.parameters[1] == 100)
                points.push_back(powerPoint(placement, p, w, h));
    }

    const std::string cfgPath = "CFG/Encrypted/creature.cfg";
    const auto cfg = unpack(a::loadConfig(*open(store, cfgPath), true), cfgPath);
    std::array<m::RegionalCreatureShape, 28> shapes{};
    for (unsigned i = 0; i < shapes.size(); ++i) {
        const auto shape = r::normalizeCreatureMovementConfig(a::creatureMovementConfig(cfg, i));
        shapes[i] = {shape.height, shape.width, shape.swimming};
    }

    cs::Continuation world;
    cs::NativeCreatureProfile profile;
    projectTerrain(*r::decode_route_world(bytes), world, profile);
    cs::NativeCreatureGeometry geometry(world, profile);
    const auto services = cs::nativeRegionalGraphServices(world, profile, geometry);
    auto graph = m::importRegionalSeed(seed, dimensions, capacity);
    m::NavigationMaintenance maintenance;
    m::finalizeRegionalGraph(graph, capacity, bounds, points, shapes, maintenance, services);
    return graph;
}

} // namespace mnm::sandbox
