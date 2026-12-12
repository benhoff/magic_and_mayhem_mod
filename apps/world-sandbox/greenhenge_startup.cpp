#include "greenhenge_startup.hpp"
#include "frozen_regional_routing.hpp"

#include "../command-session/native_regional_graph.hpp"
#include "../../assets/animation.hpp"
#include "../../assets/map.hpp"
#include "../../assets/mps.hpp"
#include "../../reconstruction/creature-ai/regional_seed_graph.hpp"
#include "../../reconstruction/creature-ai/regional_startup_graph.hpp"
#include "../../reconstruction/motion/creature_profile.hpp"
#include "../../reconstruction/rendering/terrain_map.hpp"
#include "../../reconstruction/rendering/terrain_power_points.hpp"
#include "../../reconstruction/rendering/terrain_sections.hpp"

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <string_view>

namespace mnm::sandbox {
namespace {
namespace a = assets;
namespace cs = command_session;
namespace m = reconstruction::combat;
namespace r = reconstruction;
constexpr m::Extent dimensions{80, 80, 23};
constexpr unsigned cellCount = dimensions.x * dimensions.y * dimensions.z;
struct AuthoredPowerPoint { m::Cell ground; int variant; };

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
    return {section.x + u, section.y + v, z};
}

unsigned powerPointFrame(const a::AssetStore& store) {
    const std::string path = "Realms/Celtic/Plains/terrain.ani";
    const auto animation = unpack(a::loadAnimation(*open(store, path)), path);
    constexpr unsigned sequence = 16;
    const auto start = animation.starts.at(sequence);
    if (start == animation.starts.at(sequence + 1))
        throw std::runtime_error("Empty Greenhenge power point animation");
    const auto& first = animation.records.at(start);
    if (first.opcode != 0 || first.argument <= 0)
        throw std::runtime_error("Missing initial Greenhenge power point frame");
    return unsigned(first.argument);
}

r::TerrainValidityRecord validity(const std::array<std::uint8_t, 356>& record) {
    const std::uint32_t classification = std::uint32_t(record[0x94]) |
        (std::uint32_t(record[0x95]) << 8) | (std::uint32_t(record[0x96]) << 16) |
        (std::uint32_t(record[0x97]) << 24);
    r::TerrainValidityRecord result;
    result.classification_94 = classification <= 0x7fffffff ? int(classification) : -1 - int(~classification);
    result.flags_b0 = record[0xb0];
    return result;
}

void assembleTerrain(const a::AssetStore& store, const a::TerrainCatalog& catalog,
                     const std::array<a::MapAsset, 7>& maps,
                     const std::array<GreenhengeSectionPlacement, 7>& placements,
                     const std::vector<AuthoredPowerPoint>& points, cs::Continuation& world,
                     cs::NativeCreatureProfile& profile) {
    a::MapAsset map;
    map.width = dimensions.x;
    map.height = dimensions.y;
    map.layers = dimensions.z;
    map.cells.resize(cellCount);
    for (auto& cell : map.cells)
        cell.references.fill(0xffff);
    std::array<bool, dimensions.x * dimensions.y> filled{};
    for (unsigned i = 0; i < placements.size(); ++i) {
        const auto& p = placements[i];
        const auto& source = maps[i];
        if (source.width != source.height || source.width > unsigned(dimensions.x - p.x) ||
            source.height > unsigned(dimensions.y - p.y))
            throw std::runtime_error("Greenhenge section leaves the startup grid");
        for (unsigned y = 0; y < source.height; ++y)
            for (unsigned x = 0; x < source.width; ++x) {
                auto& covered = filled[(unsigned(p.y) + y)*map.width + unsigned(p.x) + x];
                if (covered)
                    throw std::runtime_error("Greenhenge startup sections overlap");
                covered = true;
            }
        r::copyTerrainSection(map, source, catalog, source.width, 0, 0, p.x, p.y, p.rotation);
    }
    if (std::find(filled.begin(), filled.end(), false) != filled.end())
        throw std::runtime_error("Incomplete Greenhenge startup grid");
    map = r::prepareTerrainGeometry(map, catalog).map;
    const unsigned frame = powerPointFrame(store);
    for (const auto& point : points)
        r::stampCampaignPowerPointTerrain(map, catalog, point.ground.x, point.ground.y,
                                          point.ground.z, unsigned(point.variant), frame);

    world.world.dimensions = dimensions;
    profile.boundary = 0;
    profile.terrain.reserve(catalog.records.size());
    for (const auto& record : catalog.records)
        profile.terrain.push_back(validity(record));
    world.native.cells.reserve(map.cells.size());
    for (const auto& cell : map.cells)
        world.native.cells.push_back({cell.definition, cell.references[1], cell.flags10, cell.flags8});
}

std::vector<std::byte> terrainProjection(const cs::Continuation& world,
                                         const cs::NativeCreatureProfile& profile) {
    // Explicit LE words in cell order, followed by the used validity prefix.
    std::vector<std::byte> projection;
    projection.reserve(world.native.cells.size() * 8 + profile.terrain.size() * 8);
    const auto append = [&](std::uint32_t value, unsigned bytes) {
        for (unsigned i = 0; i < bytes; ++i)
            projection.push_back(std::byte(std::uint8_t(value >> (8*i))));
    };
    unsigned highest = 0;
    for (const auto& cell : world.native.cells) {
        highest = std::max(highest, unsigned(cell.kind));
        append(cell.kind, 2);
        append(cell.occupant, 2);
        append(cell.links, 2);
        append(cell.flags, 2);
    }
    for (unsigned i = 0; i <= highest; ++i) {
        const auto& record = profile.terrain.at(i);
        append(record.classification_94, 4);
        append(record.flags_b0, 4);
    }
    return projection;
}

std::shared_ptr<const r::RouteWorldSnapshot> lookupTerrain(const cs::Continuation& world,
                                                            const cs::NativeCreatureProfile& profile) {
    auto terrain = std::make_shared<r::RouteWorldSnapshot>();
    const auto d = world.world.dimensions;
    terrain->dimensions = {d.x, d.y, d.z};
    terrain->plane_stride = d.x*d.y;
    terrain->boundary = profile.boundary;
    for (int y = 0; y < d.y; ++y)
        terrain->rows.push_back(y*d.x);
    for (int z = 0; z < d.z; ++z)
        terrain->layers.push_back(z*terrain->plane_stride);
    terrain->terrain = profile.terrain;
    terrain->cells.reserve(world.native.cells.size());
    for (const auto& cell : world.native.cells) {
        r::OccupancyCell projected{};
        // The route validity helpers read the kind as an in-memory word.
        std::memcpy(projected.unknown_00.data(), &cell.kind, sizeof(cell.kind));
        projected.occupant_04 = cell.occupant;
        projected.unknown_06[2] = std::byte(std::uint8_t(cell.links));
        projected.unknown_06[3] = std::byte(std::uint8_t(cell.links >> 8));
        projected.flags_0a = std::uint8_t(cell.flags);
        projected.unknown_0b = std::byte(std::uint8_t(cell.flags >> 8));
        terrain->cells.push_back(projected);
    }
    return terrain;
}

void putWord(std::vector<std::byte>& data, std::size_t offset, std::uint32_t value, unsigned length = 4) {
    for (unsigned index = 0; index < length; ++index)
        data.at(offset + index) = std::byte(std::uint8_t(value >> (8 * index)));
}

void appendWord(std::vector<std::byte>& data, std::uint32_t value, unsigned length = 4) {
    const auto offset = data.size();
    data.resize(offset + length);
    putWord(data, offset, value, length);
}

std::vector<std::byte> movementCrop(const a::AssetStore& store, const a::TerrainCatalog& catalog,
                                    const cs::Continuation& world, const a::CreatureMovementConfig& unicorn,
                                    const GreenhengeCropPlacement& places) {
    constexpr m::Cell origin{8, 23, 0};
    constexpr m::Extent extent{20, 12, 16};
    constexpr unsigned plane = extent.x * extent.y;
    constexpr std::uint16_t blocked = 0x4000;
    const std::string animation = "Creatures/unicorn.ani";
    const auto samples = r::groundMovementSamples(unpack(a::loadAnimation(*open(store, animation)), animation));
    const auto maximum = r::groundMovementMaximum(samples);
    if (unicorn.type != 7 || unicorn.width != 2 || unicorn.height != 3 || unicorn.canFly ||
        unicorn.swimming != 1 || maximum != 742)
        throw std::runtime_error("Unexpected installed Greenhenge Unicorn movement profile");

    std::array<std::vector<std::byte>, 7> blocks;
    auto& [rows, layers, cells, definitions, object, scalarType, generator] = blocks;
    for (int y = 0; y < extent.y; ++y)
        appendWord(rows, y * extent.x);
    for (int z = 0; z < extent.z; ++z)
        appendWord(layers, z * plane);

    cells.reserve(plane * extent.z * 12);
    unsigned highest = 0;
    for (int z = 0; z < extent.z; ++z)
        for (int y = 0; y < extent.y; ++y)
            for (int x = 0; x < extent.x; ++x) {
                const auto& cell = world.native.cells.at((z * dimensions.y + origin.y + y) * dimensions.x + origin.x + x);
                highest = std::max(highest, unsigned(cell.kind));
                std::uint16_t flags = cell.flags;
                const bool edge = x == 0 || y == 0 || x == extent.x - 1 || y == extent.y - 1;
                const bool wizard = origin.x + x == places.cornelius.x && origin.y + y == places.cornelius.y &&
                    z >= places.cornelius.z && z < places.cornelius.z + 4;
                if (edge || wizard)
                    flags |= blocked;
                appendWord(cells, cell.kind, 2);
                // The installed crop owns terrain and reserves actors in the native World.
                for (unsigned i = 0; i < 3; ++i)
                    appendWord(cells, 0xffff, 2);
                appendWord(cells, cell.links, 2);
                appendWord(cells, flags, 2);
            }
    definitions.reserve((highest + 1) * 356);
    for (unsigned index = 0; index <= highest; ++index)
        for (auto byte : catalog.records.at(index))
            definitions.push_back(std::byte(byte));

    object.resize(0xd07);
    putWord(object, 0, 1);
    putWord(object, 8, places.regus.x - origin.x);
    putWord(object, 12, places.regus.y - origin.y);
    putWord(object, 16, places.regus.z);
    putWord(object, 0xa8, unicorn.type);
    scalarType.resize(0x198);
    putWord(scalarType, 8, unicorn.width);
    putWord(scalarType, 12, unicorn.height);
    putWord(scalarType, 16, unicorn.acceleration);
    putWord(scalarType, 0x44, unicorn.swimming);
    for (unsigned i = 0; i < samples.size(); ++i)
        putWord(scalarType, 0xd8 + i * 4, samples[i]);
    generator.resize(0x5c9);
    putWord(generator, 8, unicorn.width);
    putWord(generator, 0x589, maximum);

    // Serialize the established bounded navigation adapter's input layout.
    std::vector<std::byte> result;
    for (char c : std::string_view("MNMWLD01"))
        result.push_back(std::byte(c));
    const float slope = 0.969F;
    std::uint32_t slopeBits;
    std::memcpy(&slopeBits, &slope, sizeof(slopeBits));
    for (auto field : std::array<std::uint32_t, 14>{1, extent.x, extent.y, extent.z, plane, 0, 300, 0,
            unsigned(places.destination.x - origin.x), unsigned(places.destination.y - origin.y),
            unsigned(places.destination.z), 400, slopeBits, 0x1000000})
        appendWord(result, field);
    for (const auto& block : blocks)
        appendWord(result, block.size());
    for (const auto& block : blocks)
        result.insert(result.end(), block.begin(), block.end());
    return result;
}

} // namespace

GreenhengeStartupGraph buildGreenhengeStartupGraph(
    const std::filesystem::path& installation, const std::vector<std::byte>& bytes,
    unsigned capacity, const std::array<GreenhengeSectionPlacement, 7>& placements,
    const GreenhengeTerrainObserver& observeTerrain,
    const std::optional<r::CreatureMovementParameters>& lookupMovement,
    const std::optional<GreenhengeCropPlacement>& crop) {
    const auto store = unpack(a::AssetStore::create(installation), installation.string());
    std::array<a::NodAsset, 7> files;
    std::array<a::MapAsset, 7> maps;
    std::vector<m::NodSectionPlacement> seed;
    std::vector<m::RegionalStartupSection> bounds;
    std::vector<m::Cell> points;
    std::vector<AuthoredPowerPoint> authored;
    for (unsigned i = 0; i < placements.size(); ++i) {
        const auto& p = placements[i];
        if (p.section < 0 || p.section > 99 || p.x < 0 || p.x >= dimensions.x ||
            p.y < 0 || p.y >= dimensions.y || p.rotation > 3)
            throw std::runtime_error("Invalid Greenhenge section placement");
        const auto name = std::string("Realms/Celtic/Plains/CPsec") +
                          (p.section < 10 ? "0" : "") + std::to_string(p.section);
        const auto nodPath = name + ".nod", mapPath = name + ".map", mpsPath = name + ".mps";
        files[i] = unpack(a::loadNod(*open(store, nodPath)), nodPath);
        maps[i] = unpack(a::loadMap(*open(store, mapPath)), mapPath);
        const auto mps = unpack(a::loadMps(*open(store, mpsPath)), mpsPath);
        const int w = maps[i].width, h = maps[i].height;
        seed.push_back({files[i], w, h, p.x, p.y, p.rotation});
        bounds.push_back({p.x, p.y, p.rotation % 2 ? h : w, p.rotation % 2 ? w : h, p.rotation});
        for (const auto& placement : mps.placements)
            if (placement.kind == a::MpsKind::artifact &&
                placement.parameters[0] == 61 && placement.parameters[1] == 100) {
                const auto ground = powerPoint(placement, p, w, h);
                authored.push_back({ground, placement.parameters[2]});
                // The installed point's class-16 terrain places the node above it.
                points.push_back({ground.x, ground.y, ground.z + 1});
            }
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
    std::vector<std::byte> movement;
    if (bytes.empty()) {
        const std::string path = "Realms/Celtic/Plains/Terrain.ttd";
        const auto catalog = unpack(a::loadTerrainCatalog(*open(store, path)), path);
        assembleTerrain(store, catalog, maps, placements, authored, world, profile);
        if (crop)
            movement = movementCrop(store, catalog, world,
                r::normalizeCreatureMovementConfig(a::creatureMovementConfig(cfg, 7)), *crop);
    } else {
        projectTerrain(*r::decode_route_world(bytes), world, profile);
    }
    if (observeTerrain)
        observeTerrain(terrainProjection(world, profile));
    cs::NativeCreatureGeometry geometry(world, profile);
    const auto services = cs::nativeRegionalGraphServices(world, profile, geometry);
    auto graph = m::importRegionalSeed(seed, dimensions, capacity);
    m::NavigationMaintenance maintenance;
    m::finalizeRegionalGraph(graph, capacity, bounds, points, shapes, maintenance, services);
    m::RegionalServices lookup;
    if (lookupMovement)
        lookup = bindOwnedRegionalLookup(lookupTerrain(world, profile), *lookupMovement);
    return {std::move(graph), std::move(lookup), std::move(movement)};
}

} // namespace mnm::sandbox
