#pragma once

#include "source_snapshot.hpp"
#include "../../reconstruction/rendering/kind8_random.hpp"
#include "../../reconstruction/rendering/terrain_traversal.hpp"

#include <functional>
#include <map>

namespace mnm::scene {

struct SceneSpriteBounds {
    int width = 0, height = 0, originX = 0, originY = 0;
};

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
    std::optional<assets::ResourceId> overlayResource{};
    bool isAfterimage = false;
    bool isBody = false;
    int preJitterY = 0;
    unsigned paletteIndex = 0;
    int waterSinkDelta = -30000;
    bool allowTwoPass = false;
};

using SceneSpriteBoundsLookup = std::function<std::optional<SceneSpriteBounds>(
    const assets::ResourceId&, std::uint32_t)>;

// Bodies, projected shadows, afterimages, markers, and health bars from owned cell state.
std::vector<SceneCreatureCellDraw> planCreatureCellDraws(
    const SceneSourceSnapshot&, const assets::MapAsset&, const assets::TerrainCatalog&,
    const std::vector<reconstruction::TerrainVisit>&, const reconstruction::TerrainCamera&,
    SceneVisualHistory* history = nullptr, std::vector<SceneVerticalBarDraw>* bars = nullptr,
    reconstruction::Kind8Random* rng = nullptr,
    const SceneSpriteBoundsLookup& spriteBounds = {});

}
