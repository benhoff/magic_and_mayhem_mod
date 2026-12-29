#include "terrain_power_points.hpp"
#include "terrain_entity_updates.hpp"

#include <stdexcept>

namespace mnm::reconstruction {

void stampCampaignPowerPointTerrain(assets::MapAsset& map, const assets::TerrainCatalog& catalog,
                                    int x, int y, unsigned z, unsigned variant, unsigned frame) {
    // 4ecc80 uses 5e41d8 for the ring offsets and 5e4218 for the variant rows.
    constexpr std::array<std::array<int, 2>, 8> offsets{{
        {{0, -1}}, {{1, -1}}, {{1, 0}}, {{1, 1}}, {{0, 1}}, {{-1, 1}}, {{-1, 0}}, {{-1, -1}},
    }};
    constexpr std::array<std::array<unsigned, 8>, 3> rings{{
        {{242, 238, 241, 237, 244, 240, 243, 239}},
        {{250, 246, 249, 245, 252, 248, 251, 247}},
        {{258, 254, 257, 253, 260, 256, 259, 255}},
    }};
    const unsigned maxRingTile = (variant == 2u) ? 260u : 252u;
    if (variant >= rings.size() || catalog.records.size() <= maxRingTile || frame >= catalog.records.size() ||
        !map.width || map.width > 128 || !map.height || map.height > 128 ||
        map.layers < 2 || map.layers > 32 || map.cells.size() != std::size_t(map.width)*map.height*map.layers ||
        x < 0 || unsigned(x) >= map.width || y < 0 || unsigned(y) >= map.height || z >= map.layers - 1)
        throw std::invalid_argument("Invalid campaign power point terrain");
    const auto& definition = catalog.records[frame];
    if (definition[0x94] != 16 || definition[0x95] || definition[0x96] || definition[0x97])
        throw std::invalid_argument("Expected a class-16 campaign power point center");

    const auto wrap = [](int value, unsigned extent) { return unsigned((value + int(extent)) % int(extent)); };
    const auto index = [&](int cx, int cy, unsigned layer) {
        return (std::size_t(layer)*map.height + wrap(cy, map.height))*map.width + wrap(cx, map.width);
    };
    const auto write = [&](std::size_t cell, unsigned kind) {
        if (!setTerrainLinkedFrame(map, cell, catalog, kind).accepted)
            throw std::runtime_error("Campaign power point terrain frame rejected");
    };
    write(index(x, y, z), frame);
    for (unsigned i = 0; i < offsets.size(); ++i)
        write(index(x + offsets[i][0], y + offsets[i][1], z), rings[variant][i]);

    // 4ecc80 raises the artifact above a class-16 center. The 543970
    // registration clears this cell's empty bit at 543a7a. The asset-side
    // graph projection owns no runtime artifact-list handles.
    map.cells[index(x, y, z + 1)].flags8 &= 0xff7f;
}

} // namespace mnm::reconstruction
