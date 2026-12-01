#pragma once
#include "live_terrain_world.hpp"
#include "palette_effects.hpp"
#include "../../reconstruction/rendering/world_generic_runs.h"
#include "mnm/world_terrain_sources_v2.h"
#include <array>
#include <map>
#include <optional>
#include <vector>

namespace mnm::scene {
class TerrainRasterSources {
public:
    TerrainRasterSources(std::uint8_t* shared, assets::Bytes encoded,
                         const assets::Sprite& sprite);
    bool settings();
    std::uint32_t prepareStyle(std::uint32_t frame, std::uint32_t style);
    std::uint32_t known(const LiveTerrainBodyRow&, bool clipped = false, bool refreshed = false) const;
    void prepare(const LiveTerrainBodyRow&, bool blackDraws = false);
private:
    void prepareVariant(const LiveTerrainBodyRow&, bool clipped, bool refreshed = false);
    assets::Bytes encoded_;
    const assets::Sprite& sprite_;
    std::uint8_t* shared_;
    std::array<std::uint8_t,MNM_TS_SETTINGS_BYTES> settings_{};
    std::optional<std::array<double,3>> blueTint_;
    std::map<std::pair<unsigned,unsigned>, reconstruction::ShadedPalette> palettes_;
    std::map<std::pair<unsigned,unsigned>,std::uint32_t> handles_;
    std::map<unsigned,std::vector<MnmWorldTerrainRun>> preparedFrames_;
};
}
