#pragma once

#include "live_terrain_cache.hpp"
#include "../../assets/resources/resource_manager.hpp"
#include "../../reconstruction/rendering/terrain_traversal.hpp"
#include <optional>

namespace mnm::scene {
struct LiveTerrainDefinitionChange {
    std::uint32_t cell, definition;
};

struct LiveTerrainFlagOverride {
    std::uint32_t cell;
    std::array<std::uint16_t, 2> flags;
};

// All values come from a single committed World input. Light is the published
// signed field in paired-layer, row, column order. Asset revisions belong to
// the resource manager used by the consumer.
struct LiveTerrainFrame {
    std::uint32_t generation = 0, revision = 0;
    std::uint64_t worldGeneration = 0, assetRevision = 0;
    reconstruction::TerrainCamera camera;
    reconstruction::TerrainViewport viewport;
    std::uint32_t player = 1;
    std::int32_t lightBias = 0, shadeQuantum = 1;
    bool forceVisible = false;
    std::vector<std::int8_t> publishedLight;
    // Original World traversal derives its palette and light bias per layer.
    std::optional<std::int32_t> layerLightRamp;
    // The revision-reference request supplies current traversal and visibility
    // flags. A diagnostic preimage already carries these in its owned map.
    std::vector<std::array<std::uint16_t, 2>> liveFlags;
    std::vector<LiveTerrainDefinitionChange> liveDefinitions;
    std::vector<LiveTerrainFlagOverride> liveFlagOverrides;
};

struct LiveTerrainBodyRow {
    std::uint32_t cell, visit, terrainRow;
    reconstruction::TerrainDraw draw;
    std::uint16_t palette = 0;
};

struct LiveTerrainVisitLayout {
    std::uint32_t cell, terrainEnd;
};

struct LiveTerrainVisitState {
    std::uint16_t beforeFlags8, beforeFlags10, afterFlags8;
    bool belowCut, playerBlocked, liveLinkGate;
    std::array<std::optional<std::uint32_t>,3> pickFrames;
    std::int32_t rawShade;
};

struct LiveTerrainLayout {
    std::vector<LiveTerrainVisitLayout> visits;
    std::vector<LiveTerrainBodyRow> rows;
    bool includeVisitState = false;
    std::vector<LiveTerrainVisitState> visitState;
};

struct LiveTerrainFlagChange {
    std::uint32_t cell;
    std::uint16_t before, after;
};

struct LiveTerrainBodyPlan {
    std::uint32_t generation, revision;
    assets::ResourceId terrain;
    std::uint64_t worldGeneration, assetRevision;
    std::uint32_t terrainRows = 0;
    std::vector<LiveTerrainBodyRow> bodies;
    std::vector<LiveTerrainFlagChange> flags8;
};

// Plan ordinary indexed kind 33 bodies in submission order. terrainRow counts
// all ordinary terrain submissions, including omitted kinds and child roles.
// Mixed World queue positions, picking and the commit of flag writes are the
// live caller's responsibility. The cached map and assets are read-only.
// A resident adopter that validates every emitted frame against its original
// draw may supply its admitted runtime catalog for definition comparison.
LiveTerrainBodyPlan planLiveTerrainBodies(const LiveTerrainCache&,
    const LiveTerrainFrame&, const assets::ResourceId&, const assets::VisualResource&);
LiveTerrainBodyPlan planLiveTerrainBodies(const LiveTerrain&,
    const LiveTerrainFrame&, const assets::ResourceId&, const assets::VisualResource&,
    LiveTerrainLayout* layout = nullptr,
    const assets::TerrainCatalog* admittedCatalog = nullptr);
}
