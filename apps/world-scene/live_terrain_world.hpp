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
    const assets::ResourceId&, const assets::VisualResource&, LiveTerrainLayout* layout = nullptr);
LiveTerrainBodyPlan planLiveTerrainWorld(const LiveTerrain&, LiveTerrainFrame, std::uint32_t frameCount,
    const assets::ResourceId&, const assets::VisualResource&, LiveTerrainLayout* layout = nullptr);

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

using TerrainWorldQueueRow = std::array<std::uint32_t, 9>;
using TerrainWorldBodyBinding = std::array<std::uint32_t, 4>;

struct TerrainWorldBodySlot {
    std::uint32_t slot;
    TerrainWorldBodyBinding binding;
};

struct TerrainWorldMixedQueue {
    std::vector<TerrainWorldQueueRow> entries;
    std::vector<std::uint32_t> drawOrder;
};

// Legacy input reserves an empty slot for each native body. Each binding
// supplies asset and cell identities, caller markers, and the opaque row tail.
// The native plan supplies every rendering value in those slots.
TerrainWorldMixedQueue assembleWorldTerrainQueue(std::vector<TerrainWorldQueueRow> legacy,
    const std::vector<LiveTerrainBodyRow>& bodies, const std::vector<TerrainWorldBodySlot>& slots);

struct VerifiedTerrainWorld {
    std::uint32_t world, mapGeneration, mapRevision, tick, queueSize;
    TerrainWorldOwners owners;
    TerrainWorldPicking picking;
    std::vector<PlacedTerrainBody> bodies;
    std::vector<LiveTerrainFlagChange> flagWrites;
    std::vector<TerrainWorldQueueRow> sortedQueue;
    std::vector<std::uint32_t> drawOrder;
};

struct VerifiedTerrainLayout {
    VerifiedTerrainWorld world;
    std::uint32_t visits, rows, linkedRows, kind31Rows, emptyVisits;
};

// Rebuilds pre-sort slots from committed traversal and compact legacy rows
// grouped by visit. The original rows are used only for comparison.
VerifiedTerrainLayout verifyTerrainWorldLayout(const assets::Bytes& original,
    const assets::Bytes& layout, const assets::ResourceId&, const assets::VisualResource&);

// Live layout requests carry the same pre-sort row witness and post-traversal
// flags. Submission positions, row bindings and order come from the layout.
VerifiedTerrainLayout prepareTerrainWorldLayoutOrder(const assets::Bytes& request,
    const LiveTerrainWorldInput&, const assets::Bytes& layout, const assets::ResourceId&,
    const assets::VisualResource&);

LiveTerrainWorldInput decodeTerrainQueueShadowInput(const std::uint8_t* prefix,std::size_t bytes,
    const LiveTerrain& committed,std::uint32_t revision,std::uint32_t tick,const std::uint8_t* light);
VerifiedTerrainLayout assembleTerrainQueueShadow(const std::uint8_t* suffix,std::size_t bytes,
    const LiveTerrainWorldInput&,LiveTerrainBodyPlan,const LiveTerrainLayout&,assets::Bytes& assembly);

VerifiedTerrainLayout assembleTerrainQueueOrder(const std::uint8_t* suffix,std::size_t bytes,
    const LiveTerrainWorldInput&,LiveTerrainBodyPlan,const LiveTerrainLayout&);

// Verifies the same bodies and traversal flag writes using the bounded
// pre-sort request. The result describes the entire mixed queue permutation.
VerifiedTerrainWorld prepareTerrainWorldOrder(const assets::Bytes&, const LiveTerrainWorldInput&,
    const assets::ResourceId&, const assets::VisualResource&);

// Compares a complete World observation against the native terrain plan and
// the recovered mixed queue sort. Returns native bodies only after all checks
// pass. The comparison does not apply writes to the original World or cache.
VerifiedTerrainWorld verifyLiveTerrainWorld(const assets::Bytes&,
    const assets::ResourceId&, const assets::VisualResource&,
    const std::vector<TerrainWorldBodyBinding>& bindings = {});

}
