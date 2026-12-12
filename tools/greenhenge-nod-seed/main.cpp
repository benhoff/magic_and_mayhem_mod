#include "../../assets/map.hpp"
#include "../../reconstruction/creature-ai/regional_seed_graph.hpp"

#include <iomanip>
#include <iostream>
#include <stdexcept>

namespace {
namespace assets = mnm::assets;
namespace model = mnm::reconstruction::combat;

int number(const char* argument) {
    std::size_t consumed;
    const std::string text = argument;
    const auto value = std::stoi(text, &consumed);
    if (consumed != text.size()) throw std::invalid_argument("Expected a decimal placement field");
    return value;
}

std::unique_ptr<assets::AssetFile> open(const assets::AssetStore& store, const std::string& name) {
    auto result = store.open(name);
    if (const auto* error = std::get_if<assets::Error>(&result))
        throw std::runtime_error(name + ": " + error->detail);
    return std::get<std::unique_ptr<assets::AssetFile>>(std::move(result));
}

void word(std::uint32_t value) {
    for (unsigned shift = 0; shift != 32; shift += 8)
        std::cout << std::setw(2) << ((value >> shift) & 255);
}

void report(const std::vector<model::NavigationRegion>& graph) {
    std::cout << std::hex << std::setfill('0');
    for (const auto& node : graph) {
        word(node.position.x);
        word(node.position.y);
        word(node.position.z);
        for (const auto& edge : node.connections) {
            word(edge.cost);
            word(edge.destination);
            for (auto byte : edge.clearance)
                std::cout << std::setw(2) << unsigned(std::uint8_t(byte));
        }
        word(node.parameter);
        std::cout << '\n';
    }
}
} // namespace

int main(int argc, char** argv) try {
    if (argc < 10 || (argc - 6) % 4)
        throw std::invalid_argument("Usage: greenhenge-nod-seed INSTALL WIDTH HEIGHT LAYERS CAPACITY [SECTION.nod X Y ROTATION]...");
    auto configured = assets::AssetStore::create(argv[1]);
    if (const auto* error = std::get_if<assets::Error>(&configured))
        throw std::runtime_error(error->detail);
    const auto& store = std::get<assets::AssetStore>(configured);
    std::vector<assets::NodAsset> nods;
    std::vector<model::NodSectionPlacement> placements;
    nods.reserve((argc - 6) / 4);
    placements.reserve(nods.capacity());
    for (int i = 6; i < argc; i += 4) {
        const std::string name = argv[i];
        if (name.size() < 5 || name.substr(name.size() - 4) != ".nod")
            throw std::invalid_argument("Section file must have a .nod suffix");
        auto nod = assets::loadNod(*open(store, name));
        if (const auto* error = std::get_if<assets::NodError>(&nod))
            throw std::runtime_error(name + ": " + error->detail);
        const auto mapName = name.substr(0, name.size() - 4) + ".map";
        auto map = assets::loadMap(*open(store, mapName));
        if (const auto* error = std::get_if<assets::PersistenceError>(&map))
            throw std::runtime_error(mapName + ": " + error->detail);
        const auto& shape = std::get<assets::MapAsset>(map);
        nods.push_back(std::get<assets::NodAsset>(std::move(nod)));
        placements.push_back({nods.back(), int(shape.width), int(shape.height), number(argv[i+1]),
                              number(argv[i+2]), unsigned(number(argv[i+3]))});
    }
    report(model::importRegionalSeed(placements, {number(argv[2]), number(argv[3]), number(argv[4])},
                                    unsigned(number(argv[5]))));
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
