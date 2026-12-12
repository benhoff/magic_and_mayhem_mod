#pragma once

#include "source_snapshot.hpp"
#include "../../reconstruction/rendering/terrain_traversal.hpp"

namespace mnm::scene {

struct SceneParticleCellDraw {
    std::size_t slot;
    int x, y, depth;
};

std::vector<SceneParticleCellDraw> planParticleCellDraws(
    const SceneParticles&,const assets::MapAsset&,const reconstruction::TerrainCamera&,unsigned player);

}
