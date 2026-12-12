#include "regional_seed_graph.hpp"

#include <limits>
#include <stdexcept>

namespace mnm::reconstruction::combat {
namespace {
Cell place(const NodSectionPlacement& section, const assets::NodNode& node, Extent world) {
    const auto [x, y, z] = node.position;
    if (x < 0 || x >= section.width || y < 0 || y >= section.height || z < 0 || z >= world.z)
        throw std::invalid_argument("NOD position outside section or world");

    Cell result{x, y, z};
    switch (section.rotation) {
    case 1: result = {section.height - 1 - y, x, z}; break;
    case 2: result = {section.width - 1 - x, section.height - 1 - y, z}; break;
    case 3: result = {y, section.width - 1 - x, z}; break;
    }
    result.x = (result.x + section.x) % world.x;
    result.y = (result.y + section.y) % world.y;
    return result;
}

std::int8_t clearanceByte(std::uint8_t byte) {
    return static_cast<std::int8_t>(byte < 128 ? int(byte) : int(byte) - 256);
}
} // namespace

std::vector<NavigationRegion> importRegionalSeed(const std::vector<NodSectionPlacement>& sections,
                                                 Extent world, unsigned capacity) {
    if (world.x <= 0 || world.x > 128 || world.y <= 0 || world.y > 128 ||
        world.z <= 0 || world.z > 32 || !capacity || capacity > 4096)
        throw std::invalid_argument("Invalid regional seed bounds");

    std::vector<NavigationRegion> graph;
    for (const auto& section : sections) {
        const bool transposed = section.rotation % 2;
        const int width = transposed ? section.height : section.width;
        const int height = transposed ? section.width : section.height;
        if (width <= 0 || width > world.x || height <= 0 ||
            height > world.y || section.x < 0 || section.x >= world.x ||
            section.y < 0 || section.y >= world.y || section.rotation > 3)
            throw std::invalid_argument("Invalid NOD section placement");
        const auto base = static_cast<int>(graph.size());
        const auto count = section.asset.nodes.size();
        if (!count || count >= capacity - graph.size())
            throw std::invalid_argument("NOD section requires an active prefix and one spare graph slot");

        for (const auto& source : section.asset.nodes) {
            if (source.state != 1)
                throw std::invalid_argument("NOD section contains an inactive node");
            NavigationRegion node;
            node.position = place(section, source, world);
            node.parameter = source.tailWords[2]; // File +478 to runtime +524.
            for (std::size_t i = 0; i < source.connections.size(); ++i) {
                const auto& input = source.connections[i];
                auto& edge = node.connections[i];
                if (input.value > std::uint32_t(std::numeric_limits<int>::max()) ||
                    (input.value && (input.target < 0 || std::size_t(input.target) >= count)))
                    throw std::invalid_argument("NOD connection outside its section or cost range");
                edge.cost = static_cast<int>(input.value);
                edge.destination = input.value ? base + input.target : input.target;
                for (std::size_t j = 0; j < input.metadata.size(); ++j)
                    edge.clearance[j] = clearanceByte(input.metadata[j]);
            }
            graph.push_back(node);
        }
    }
    return graph;
}

} // namespace mnm::reconstruction::combat
