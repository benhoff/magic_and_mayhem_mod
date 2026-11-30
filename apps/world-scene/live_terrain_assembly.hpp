#pragma once

#include "live_terrain_world.hpp"

namespace mnm::scene {
struct TerrainAssemblyObservation {
    VerifiedTerrainWorld world;
    std::uint32_t visibilityMode, hiddenRows, equalDepthNeighbors, ownerWrites, mixedEqualDepthNeighbors;
    bool groundHit;
};

// A one-way shadow comparison. The companion record supplies legacy mixed
// rows and the original oracle. World body geometry is independently planned.
// The assembly record supplies caller bindings and live visibility inputs
// and records what the original consumer and terrain owners actually saw.
TerrainAssemblyObservation verifyTerrainAssemblyShadow(
    const assets::Bytes& original, const assets::Bytes& assembly,
    const assets::ResourceId&, const assets::VisualResource&);
}
