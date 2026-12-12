#pragma once

#include "source_snapshot.hpp"
#include "../../reconstruction/rendering/terrain_traversal.hpp"

namespace mnm::scene {

struct SceneCreatureCellDraw {
    std::size_t entity;
    int kind, x, y, depth, shade;
    std::optional<std::uint32_t> ownerIconFrame{};
    std::size_t visit = 0;
    std::optional<int> rasterClipOffset{};
};

// View-zero bodies, projected shadows, and owner icons from owned cell state.
std::vector<SceneCreatureCellDraw> planCreatureCellDraws(
    const SceneSourceSnapshot&, const assets::MapAsset&, const assets::TerrainCatalog&,
    const std::vector<reconstruction::TerrainVisit>&, const reconstruction::TerrainCamera&);

}
