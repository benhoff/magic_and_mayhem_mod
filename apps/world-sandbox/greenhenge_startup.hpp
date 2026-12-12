#pragma once

#include "../../reconstruction/creature-ai/regional_navigation.hpp"

#include <cstddef>
#include <filesystem>

namespace mnm::sandbox {

struct GreenhengeSectionPlacement {
    int section, x, y;
    unsigned rotation;
};

std::vector<reconstruction::combat::NavigationRegion> buildGreenhengeStartupGraph(
    const std::filesystem::path& installation, const std::vector<std::byte>& terrain,
    unsigned capacity, const std::array<GreenhengeSectionPlacement, 7>&);

} // namespace mnm::sandbox
