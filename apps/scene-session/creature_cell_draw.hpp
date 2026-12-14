#pragma once

#include "source_snapshot.hpp"
#include "../../reconstruction/rendering/terrain_traversal.hpp"

#include <map>

namespace mnm::scene {

struct SceneVisualHistoryEntry {
    int x = 0, y = 0;
    std::uint32_t frame = 0;
    bool valid = false;
};

struct SceneVisualHistorySlot {
    std::uint32_t generation = 0;
    std::uint32_t lastTick = 0;
    bool hasTick = false;
    std::array<SceneVisualHistoryEntry, 3> entries{};
};

using SceneVisualHistory = std::map<std::uint32_t, SceneVisualHistorySlot>;

struct SceneVerticalBarDraw {
    std::size_t entity = 0;
    int x = 0, y = 0;
    SceneVerticalBar bar{};
};

struct SceneCreatureCellDraw {
    std::size_t entity;
    int kind, x, y, depth, shade;
    std::optional<std::uint32_t> ownerIconFrame{};
    std::size_t visit = 0;
    std::optional<int> rasterClipOffset{};
    std::optional<std::uint32_t> bodyFrameOverride{};
    bool isAfterimage = false;
};

// Bodies, projected shadows, afterimages, markers, and health bars from owned cell state.
std::vector<SceneCreatureCellDraw> planCreatureCellDraws(
    const SceneSourceSnapshot&, const assets::MapAsset&, const assets::TerrainCatalog&,
    const std::vector<reconstruction::TerrainVisit>&, const reconstruction::TerrainCamera&,
    SceneVisualHistory* history = nullptr, std::vector<SceneVerticalBarDraw>* bars = nullptr);

}
