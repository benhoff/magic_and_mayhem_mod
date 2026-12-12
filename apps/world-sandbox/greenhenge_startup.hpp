#pragma once

#include "../../reconstruction/creature-ai/regional_navigation.hpp"

#include <cstddef>
#include <filesystem>
#include <functional>

namespace mnm::sandbox {

struct GreenhengeSectionPlacement {
    int section, x, y;
    unsigned rotation;
};

using GreenhengeTerrainObserver = std::function<void(const std::vector<std::byte>&)>;

// An empty retained terrain payload selects the installed section assembly.
std::vector<reconstruction::combat::NavigationRegion> buildGreenhengeStartupGraph(
    const std::filesystem::path& installation, const std::vector<std::byte>& terrain,
    unsigned capacity, const std::array<GreenhengeSectionPlacement, 7>&,
    const GreenhengeTerrainObserver& observeTerrain = {});

} // namespace mnm::sandbox
