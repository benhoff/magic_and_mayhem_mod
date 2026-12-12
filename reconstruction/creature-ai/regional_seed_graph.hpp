#pragma once

#include "../../assets/nod.hpp"
#include "regional_navigation.hpp"

namespace mnm::reconstruction::combat {

struct NodSectionPlacement {
    const assets::NodAsset& asset;
    int width, height;
    int x, y;
    unsigned rotation;
};

// Assemble the active prefix of a freshly allocated graph in section load
// order. Implements the coordinate, connection and parameter copies of the
// No-CD 53eaa0 reader. Section selection and startup finalization are separate.
std::vector<NavigationRegion> importRegionalSeed(
    const std::vector<NodSectionPlacement>& sections, Extent world, unsigned capacity);

} // namespace mnm::reconstruction::combat
