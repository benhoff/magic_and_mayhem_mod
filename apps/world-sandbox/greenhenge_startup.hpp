#pragma once

#include "../../reconstruction/creature-ai/regional_navigation.hpp"

#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>

namespace mnm::sandbox {

struct GreenhengeSectionPlacement {
    int section, x, y;
    unsigned rotation;
};

using GreenhengeTerrainObserver = std::function<void(const std::vector<std::byte>&)>;

struct GreenhengeCropPlacement {
    reconstruction::combat::Cell regus, destination, cornelius;
};

struct GreenhengeStartupGraph {
    std::vector<reconstruction::combat::NavigationRegion> regions;
    reconstruction::combat::RegionalServices lookup;
    std::vector<std::byte> movementCrop;
};

// An empty retained terrain payload selects the installed section assembly.
GreenhengeStartupGraph buildGreenhengeStartupGraph(
    const std::filesystem::path& installation, const std::vector<std::byte>& terrain,
    unsigned capacity, const std::array<GreenhengeSectionPlacement, 7>&,
    const GreenhengeTerrainObserver& observeTerrain,
    const std::optional<reconstruction::CreatureMovementParameters>& lookupMovement,
    const std::optional<GreenhengeCropPlacement>& crop);

} // namespace mnm::sandbox
