#pragma once

#include "regional_maintenance.hpp"

namespace mnm::reconstruction::combat {

struct RegionalStartupSection {
    int x, y, width, height; // World bounds of the rotated section.
    unsigned rotation;
};

// Exact Chaos.exe 0x0053f7b3: Place-of-Power nodes step up by +1 Z iff the
// tile's terrain classification_94 == 0x10 (solid block).
inline Cell adjustStartupPowerPointCell(Cell base, unsigned terrainClass94, int maxZ) {
    if (terrainClass94 == 0x10u && base.z + 1 < maxZ)
        return {base.x, base.y, base.z + 1};
    return base;
}

// The graph-producing stages of No-CD 53f710. Power points are in authored
// order with their startup elevation adjustment already applied. Section
// bounds use exclusive ends and cover all regions and relocation candidates.
// When outPowerPointRegions is provided, runs the 0x0053f8be post-finalization
// lookupNavigationRegion ({h=4, w=1, movementKind=1}) pass for each power point.
// When skipOnFullCapacity is true, honors 0x0053f7ee (skip append when full or
// duplicate instead of throwing).
void finalizeRegionalGraph(std::vector<NavigationRegion>& graph, unsigned capacity,
                           const std::vector<RegionalStartupSection>& sections,
                           const std::vector<Cell>& powerPoints,
                           const std::array<RegionalCreatureShape, 28>& shapes,
                           NavigationMaintenance& maintenance,
                           const RegionalGraphServices& services,
                           std::vector<int>* outPowerPointRegions = nullptr,
                           bool skipOnFullCapacity = false);

} // namespace mnm::reconstruction::combat
