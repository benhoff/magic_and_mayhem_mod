#pragma once

#include "navigation/tile-movement/tile_movement.hpp"
#include "../../reconstruction/creature-ai/regional_navigation.hpp"

namespace mnm::reconstruction { struct RouteWorldSnapshot; }

namespace mnm::sandbox {

// Bind endpoint lookup to occupancy-free geometry with the specified map extent
// and boundary. The callbacks own the immutable terrain they read.
reconstruction::combat::RegionalServices bindFrozenRegionalLookup(
    const std::vector<std::byte>&, reconstruction::combat::Extent, int boundary,
    const reconstruction::CreatureMovementParameters&);
// Use the same endpoint rules on an owned, canonical full-grid terrain projection.
reconstruction::combat::RegionalServices bindOwnedRegionalLookup(
    std::shared_ptr<const reconstruction::RouteWorldSnapshot>,
    const reconstruction::CreatureMovementParameters&);


struct FrozenRegionalBinding {
    std::shared_ptr<const game::Navigation> navigation;
    std::shared_ptr<const game::MovementPlanner> planner;
};
FrozenRegionalBinding bindFrozenRegionalRouting(const std::vector<std::byte>&,
    const std::optional<game::AnimationBinding>& animation={});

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
