#pragma once

#include "map.hpp"
#include "terrain_catalog.hpp"
#include <memory>
#include <string>

namespace mnm::scene {
struct LiveTerrain {
    std::uint32_t generation, revision;
    std::string mapLabel;
    assets::MapAsset geometry;
    assets::TerrainCatalog catalog;
    std::vector<std::uint32_t> rows, layers;
};
struct TerrainHandoffResult {
    std::uint32_t kind, sequence, generation, revision, tick;
    std::size_t cells, changedCells, precedingTerrainDrift;
    std::string mapLabel;
};

// A single ordered original-session stream. Published readers hold immutable
// committed input snapshots. Region graphs and live occupants have other owners.
class LiveTerrainCache {
public:
    TerrainHandoffResult apply(const assets::Bytes& record);
    // For read-only consumers borrowing a sequence already admitted by the ring owner.
    static std::shared_ptr<const LiveTerrain> readPublished(const assets::Bytes&, std::uint32_t sequence);
    std::shared_ptr<const LiveTerrain> current() const { return current_; }

private:
    TerrainHandoffResult decode(const assets::Bytes&, bool published);
    std::uint32_t sequence_ = 0;
    std::uint32_t lastGeneration_ = 0;
    std::uint32_t pendingGeneration_ = 0;
    std::shared_ptr<const LiveTerrain> current_;
};
}
