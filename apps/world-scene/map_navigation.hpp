#pragma once
#include "map.hpp"
#include "creature_movement.hpp"
#include "animation.hpp"
#include "terrain_catalog.hpp"
#include <array>
#include <optional>
namespace mnm::scene {
struct MapCrop { unsigned x=0,y=0,width=8,height=8; };
struct MapNavigation {
    assets::MapAsset geometry;
    assets::Bytes frozen;
    std::vector<std::array<int,3>> standing;
    // Cells where only the navigation seal added the hidden flag.
    std::vector<std::size_t> navigationSeal;
    unsigned projectedObjects=0,projectedReferences=0,sealedCells=0;
};
// Native policy: ordinary full-source geometry, then crop all layers and seal
// its perimeter. Explicit synthetic one-cell creature profile; no entity load.
MapNavigation projectMapNavigation(const assets::MapAsset&,const assets::TerrainCatalog&,MapCrop);
// Full-map projection without the 64x64 / 65536-cell crop cap (up to 524,288
// cells, covering 40x40 sections and full 100x100x25 worlds). Leaves outer
// wrapping edges unsealed unless sealBorder is explicitly requested.
MapNavigation projectFullMapNavigation(const assets::MapAsset&,const assets::TerrainCatalog&,bool sealBorder=false);
MapNavigation projectCreatureMapNavigation(const assets::MapAsset&,const assets::TerrainCatalog&,MapCrop,const assets::CreatureMovementConfig&,const assets::Animation&);
assets::Bytes mapPayload(const assets::MapAsset&);
// Exact dimension, cell and TTD byte agreement with the owned frozen input.
// Refuse a mismatched visual map/catalog before rendering or stepping.
void validateMapGeometry(const assets::MapAsset&,const assets::TerrainCatalog&,const assets::Bytes& frozen,std::optional<std::uint64_t> fingerprint={});
}
