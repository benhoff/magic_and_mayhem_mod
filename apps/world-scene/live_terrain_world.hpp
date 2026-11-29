#pragma once

#include "live_terrain_plan.hpp"

namespace mnm::scene {

struct LiveTerrainWorldInput {
    LiveTerrain map;
    LiveTerrainFrame frame;
    std::uint32_t tick, frameCount;
};

// Reads the common committed pre-traversal prefix. The diagnostic verifier
// additionally checks the completed queue and trailer.
LiveTerrainWorldInput decodeLiveTerrainWorldInput(const assets::Bytes&);
LiveTerrainFrame decodeLiveTerrainWorldReference(const std::uint8_t*, std::size_t,
    const LiveTerrain&, std::uint32_t sequence,
        const std::uint8_t* sharedLight = nullptr);
LiveTerrainBodyPlan planLiveTerrainWorld(const LiveTerrainWorldInput&,
    const assets::ResourceId&, const assets::VisualResource&);
LiveTerrainBodyPlan planLiveTerrainWorld(const LiveTerrain&, LiveTerrainFrame, std::uint32_t frameCount,
    const assets::ResourceId&, const assets::VisualResource&);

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
