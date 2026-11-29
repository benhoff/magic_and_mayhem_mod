#pragma once

#include "live_terrain_plan.hpp"

namespace mnm::scene {

enum class TerrainWorldOwner {
    nativePlanner,
    originalWorldTraversal,
    originalWorldVisibilityAndDraw
};

struct TerrainWorldOwners {
    TerrainWorldOwner bodyPlan = TerrainWorldOwner::nativePlanner;
    TerrainWorldOwner picking = TerrainWorldOwner::originalWorldTraversal;
    TerrainWorldOwner drawHistory = TerrainWorldOwner::originalWorldVisibilityAndDraw;
    TerrainWorldOwner callerWrites = TerrainWorldOwner::originalWorldTraversal;
};

struct TerrainWorldPicking {
    std::int32_t column, row, layer;
    std::uint32_t submissionSlot;
    std::int32_t depth;
};

struct PlacedTerrainBody {
    LiveTerrainBodyRow body;
    std::uint32_t submissionSlot, sortedSlot;
};

struct VerifiedTerrainWorld {
    std::uint32_t world, mapGeneration, mapRevision, tick, queueSize;
    TerrainWorldOwners owners;
    TerrainWorldPicking picking;
    std::vector<PlacedTerrainBody> bodies;
    std::vector<LiveTerrainFlagChange> flagWrites;
};

// Compares a complete World observation against the native terrain plan and
// the recovered mixed queue sort. Returns native bodies only after all checks
// pass. The comparison does not apply writes to the original World or cache.
VerifiedTerrainWorld verifyLiveTerrainWorld(const assets::Bytes&,
    const assets::ResourceId&, const assets::VisualResource&);

}
