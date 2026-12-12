#pragma once

#include "../../assets/map.hpp"
#include "../../assets/terrain_catalog.hpp"

namespace mnm::reconstruction {

// Install the terrain of a Celtic campaign power point after base geometry.
// The caller has selected an authored point and resolved its ANI display frame.
void stampCampaignPowerPointTerrain(assets::MapAsset&, const assets::TerrainCatalog&,
                                    int x, int y, unsigned z, unsigned variant, unsigned frame);

} // namespace mnm::reconstruction
