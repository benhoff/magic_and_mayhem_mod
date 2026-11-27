#pragma once

#include "navigation/tile-movement/tile_movement.hpp"

namespace mnm::sandbox {

// Terrain and graph changes run on the owning session's thread. The caller
// binds the same terrain to tile legality, which remains authoritative.
class FrozenRegionalRouting final : public game::RegionalCorridors {
public:
    explicit FrozenRegionalRouting(const std::vector<std::byte>&);
    ~FrozenRegionalRouting() override;
    std::uint64_t revision() const override;
    std::vector<game::Point> corridor(game::Point from,game::Point to) const override;
    void replaceTerrain(const std::vector<std::byte>&);
    bool repairPending() const;
    void repairSlice();
private:
    struct Graph;
    std::unique_ptr<Graph> graph_;
};
}
