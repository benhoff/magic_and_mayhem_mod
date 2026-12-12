#pragma once

#include "regional_maintenance.hpp"

namespace mnm::reconstruction::combat {

struct RegionalStartupSection {
    int x, y, width, height; // World bounds of the rotated section.
    unsigned rotation;
};

// The graph-producing stages of No-CD 53f710. Power points are in authored
// order with their startup elevation adjustment already applied. Section
// bounds use exclusive ends and cover all regions and relocation candidates.
void finalizeRegionalGraph(std::vector<NavigationRegion>& graph, unsigned capacity,
                           const std::vector<RegionalStartupSection>& sections,
                           const std::vector<Cell>& powerPoints,
                           const std::array<RegionalCreatureShape, 28>& shapes,
                           NavigationMaintenance& maintenance,
                           const RegionalGraphServices& services);

} // namespace mnm::reconstruction::combat
