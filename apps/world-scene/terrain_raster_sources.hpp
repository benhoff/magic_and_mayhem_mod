#pragma once
#include "live_terrain_world.hpp"
#include "palette_effects.hpp"
#include "mnm/world_terrain_sources_v1.h"
#include <array>
#include <map>

namespace mnm::scene {
class TerrainRasterSources {
public:
    TerrainRasterSources(std::uint8_t* shared, assets::Bytes encoded,
                         const assets::Sprite& sprite);
    void settings(const std::uint8_t* bytes);
    std::uint32_t known(const LiveTerrainBodyRow&) const;
    void prepare(const LiveTerrainBodyRow&);
private:
    assets::Bytes encoded_;
    const assets::Sprite& sprite_;
    std::uint8_t* shared_;
    std::array<std::uint8_t,MNM_TS_SETTINGS_BYTES> settings_{};
    std::map<std::pair<unsigned,unsigned>, reconstruction::ShadedPalette> palettes_;
    std::map<std::pair<unsigned,unsigned>,std::uint32_t> handles_;
};
}
