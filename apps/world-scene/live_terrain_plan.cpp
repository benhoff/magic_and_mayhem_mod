#include "live_terrain_plan.hpp"
#include "mnm/terrain_handoff_v1.h"
#include "../../reconstruction/rendering/published_visibility.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <unordered_map>

namespace mnm::scene {
LiveTerrainBodyPlan planLiveTerrainBodies(const LiveTerrainCache& cache,
        const LiveTerrainFrame& frame, const assets::ResourceId& terrainId,
        const assets::VisualResource& resource) {
    const auto terrain = cache.current();
    if (!terrain)
        throw std::invalid_argument("Live terrain frame requires a committed map");
    return planLiveTerrainBodies(*terrain, frame, terrainId, resource);
}

LiveTerrainBodyPlan planLiveTerrainBodies(const LiveTerrain& terrain,
        const LiveTerrainFrame& frame, const assets::ResourceId& terrainId,
        const assets::VisualResource& resource, LiveTerrainLayout* layout,
        const assets::TerrainCatalog* admittedCatalog) {
    if (!frame.worldGeneration || frame.generation != terrain.generation ||
        frame.revision != terrain.revision)
        throw std::invalid_argument("Live terrain frame does not match the committed map revision");
    const auto* sprite = std::get_if<assets::Sprite>(&resource.image);
    if (terrainId.kind != assets::ResourceKind::terrain || terrainId.name.empty() ||
        !resource.revision || frame.assetRevision != resource.revision || !resource.terrainCatalog ||
        !sprite || sprite->storage != assets::SpriteStorage::indexed8 || sprite->frames.empty() ||
        sprite->frames.size()-1 > std::numeric_limits<std::uint32_t>::max())
        throw std::invalid_argument("Live terrain frame requires its resident indexed SPR/TTD pair");

    const auto& comparisonCatalog = admittedCatalog?*admittedCatalog:*resource.terrainCatalog;
    const auto& map = terrain.geometry;
    if (!map.width || map.width>MNM_TH_MAX_XY || !map.height || map.height>MNM_TH_MAX_XY ||
        !map.layers || map.layers>MNM_TH_MAX_Z)
        throw std::invalid_argument("Unsupported committed terrain grid dimensions");
    const auto plane = std::size_t(map.width)*map.height;
    if (map.cells.size()!=plane*map.layers ||
        (!frame.liveFlags.empty() && frame.liveFlags.size()!=map.cells.size()) ||
        (!frame.liveFlags.empty() && !frame.liveFlagOverrides.empty()) ||
        frame.player > 3 || frame.shadeQuantum <= 0)
        throw std::invalid_argument("Unsupported live terrain lighting or admission state");

    const reconstruction::PublishedTerrainField visibility(
        map.width, map.height, map.layers, frame.publishedLight);
    const auto cellFlags = [&](std::size_t index) {
        if (!frame.liveFlags.empty()) return frame.liveFlags[index];
        const auto& overrides = frame.liveFlagOverrides;
        const auto found = std::lower_bound(overrides.begin(), overrides.end(), index,
            [](const auto& change, auto cell) { return change.cell<cell; });
        if (found!=overrides.end() && found->cell==index) return found->flags;
        const auto& cell = map.cells[index];
        return std::array<std::uint16_t, 2>{cell.flags8, cell.flags10};
    };
    const auto& camera = frame.camera;
    const auto visits = reconstruction::traverseTerrain(map.width, map.height, map.layers,
        camera, frame.viewport, [&](auto x, auto y, auto z) {
            return cellFlags(z*plane + y*map.width + x);
        });
    reconstruction::TerrainAdmission admission{camera.view, camera.cutLevel, frame.player,
        camera.mode, frame.lightBias, frame.forceVisible};
    const auto highestFrame = static_cast<std::uint32_t>(sprite->frames.size()-1);
    LiveTerrainBodyPlan plan{terrain.generation, terrain.revision, terrainId,
                            frame.worldGeneration, resource.revision, 0, {}, {}};
    if (layout) {
        layout->visits.clear();
        layout->rows.clear();
        layout->visits.reserve(visits.size());
    }
    plan.bodies.reserve(visits.size());
    std::vector<std::optional<reconstruction::TerrainDefinition>> definitions(terrain.catalog.records.size());
    std::unordered_map<std::uint32_t, std::uint16_t> changedFlags;
    for (std::uint32_t i = 0; i < visits.size(); ++i) {
        const auto& visit = visits[i];
        if (visit.column >= map.width || visit.row >= map.height)
            throw std::invalid_argument("Live terrain lighting at a traversal carry is unavailable");

        auto index = std::uint32_t(map.cells[visit.cell].definition);
        const auto& changes = frame.liveDefinitions;
        if (!changes.empty()) {
            const auto found = std::lower_bound(changes.begin(),changes.end(),visit.cell,
                [](const auto& change, auto cell) { return change.cell<cell; });
            if (found!=changes.end() && found->cell==visit.cell) index=found->definition;
        }
        if (index>=definitions.size())
            throw std::invalid_argument("Live terrain definition absent from the committed catalog");
        auto& definition = definitions[index];
        if (!definition) {
            const auto live = reconstruction::decodeTerrainDefinition(terrain.catalog.records[index]);
            if (index >= comparisonCatalog.records.size())
                throw std::invalid_argument("Live terrain definition absent from the resident catalog");
            const auto resident = reconstruction::decodeTerrainDefinition(
                comparisonCatalog.records[index]);
            const auto view = camera.view;
            if (live.body[view] != resident.body[view] || live.first[view] != resident.first[view] ||
                live.second[view] != resident.second[view])
                throw std::invalid_argument("Live terrain frames differ from the resident catalog");
            definition = live;
        }

        const auto changed = changedFlags.find(visit.cell);
        const auto flags = cellFlags(visit.cell);
        const auto flags8 = changed == changedFlags.end() ? flags[0] : changed->second;
        reconstruction::TerrainTile tile{static_cast<std::int32_t>(visit.row),
            static_cast<std::int32_t>(visit.column), static_cast<std::int32_t>(visit.layer),
            visit.anchorX, visit.anchorY, visit.priority, flags8, flags[1],
            visibility.at(visit.column, visit.row, visit.layer)};
        std::uint16_t palette = 0;
        if (frame.layerLightRamp) {
            palette = visit.layer < camera.specialLayer;
            // imul keeps the low 32 bits before the signed max(0, bias).
            const auto product = (camera.specialLayer-visit.layer)*std::uint32_t(*frame.layerLightRamp);
            std::int32_t bias;
            std::memcpy(&bias, &product, sizeof bias);
            admission.lightBias = std::max(0, bias);
        }
        const bool visitState=layout && layout->includeVisitState;
        const bool belowCut=visitState && reconstruction::terrainBelowConcealmentCut(tile,admission);
        auto draws = reconstruction::submitTerrain(*definition, tile, admission, highestFrame);
        for (auto draw : draws) {
            if (draw.shade != -127)
                draw.shade = (draw.shade/frame.shadeQuantum)*frame.shadeQuantum;
            const LiveTerrainBodyRow row{visit.cell, i, plan.terrainRows++, draw, palette};
            if (!draw.role && draw.kind == 33)
                plan.bodies.push_back(row);
            if (layout)
                layout->rows.push_back(row);
        }
        if (layout) layout->visits.push_back({visit.cell,plan.terrainRows});
        if (visitState) {
            const auto& refs=map.cells[visit.cell].references;
            const auto view=camera.view;
            const bool playerGate=!belowCut && camera.mode==1 && (flags8&3)>frame.player;
            const bool playerBlocked=playerGate && (definition->body[view] || refs[1]!=0xffff || refs[2]!=0xffff);
            LiveTerrainVisitState entry{flags8,tile.flags10,tile.flags8,belowCut,playerBlocked,
                                        playerGate && !definition->body[view],
                                        {},draws.empty()?0:draws.front().shade};
            if (!draws.empty()) {
                const std::array frames{definition->body[view],definition->first[view],definition->second[view]};
                for (std::size_t k=0;k<frames.size();++k)
                    if (frames[k]) entry.pickFrames[k]=frames[k]>highestFrame?0:frames[k];
            }
            layout->visitState.push_back(entry);
        }
        if (tile.flags8 != flags8) {
            changedFlags[visit.cell] = tile.flags8;
            plan.flags8.push_back({visit.cell, flags8, tile.flags8});
        }
    }
    return plan;
}
}
