#pragma once

#include "source_snapshot.hpp"
#include "../../reconstruction/rendering/terrain_traversal.hpp"

namespace mnm::scene {

struct SceneCreatureCellDraw {
    std::size_t entity;
    int kind, x, y, depth, shade;
};

// View-zero ordinary bodies and their projected shadows from owned cell state.
std::vector<SceneCreatureCellDraw> planCreatureCellDraws(
    const SceneSourceSnapshot&, const assets::MapAsset&, const assets::TerrainCatalog&,
    const std::vector<reconstruction::TerrainVisit>&, const reconstruction::TerrainCamera&);

}
