#pragma once

#include "map_navigation.hpp"
#include <memory>
#include <mutex>

namespace mnm::scene {
struct TerrainSource {
    std::string mapPath;
    std::string catalogPath;
    MapCrop crop;
};

struct PreparedTerrain {
    TerrainSource source;
    std::uint64_t revision;
    std::shared_ptr<const assets::TerrainCatalog> catalog;
    MapNavigation projection;
};

struct TerrainEdit {
    unsigned x, y, z; // Coordinates in the source MAP, before cropping.
    std::uint16_t definition, flags8, flags10;
};

// One active map per owner. Readers retain immutable snapshots. An edit batch
// replaces the source and both projections only after successful preparation.
class TerrainPreparation {
public:
    TerrainPreparation(TerrainSource, const assets::Bytes& map,
                       const assets::Bytes& catalog);
    std::shared_ptr<const PreparedTerrain> current() const;
    std::shared_ptr<const PreparedTerrain> commit(
        const std::shared_ptr<const PreparedTerrain>& expected,
        const std::vector<TerrainEdit>& edits);

private:
    mutable std::mutex mutex_;
    assets::MapAsset source_;
    std::shared_ptr<const PreparedTerrain> current_;
};
}
