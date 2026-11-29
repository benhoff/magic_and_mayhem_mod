#include "live_terrain_world.hpp"
#include "mnm/world_terrain_snapshot_v1.h"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace mnm;
std::uint32_t word(const std::uint8_t* p) {
    return p[0] | std::uint32_t(p[1])<<8 | std::uint32_t(p[2])<<16 |
           std::uint32_t(p[3])<<24;
}

assets::VisualResource loadTerrain(const char* path, const std::string& name) {
    using File = std::unique_ptr<assets::AssetFile>;
    auto root = assets::AssetStore::create(path);
    auto* store = std::get_if<assets::AssetStore>(&root);
    if (!store)
        throw std::runtime_error("Cannot open terrain asset root");
    auto art = store->open(name+"/Terrain.spr");
    auto definitions = store->open(name+"/Terrain.ttd");
    if (!std::holds_alternative<File>(art) || !std::holds_alternative<File>(definitions))
        throw std::runtime_error("Cannot open terrain SPR/TTD pair");
    auto sprite = assets::loadSprite(*std::get<File>(art));
    auto catalog = assets::loadTerrainCatalog(*std::get<File>(definitions));
    if (!std::holds_alternative<assets::Sprite>(sprite) ||
        !std::holds_alternative<assets::TerrainCatalog>(catalog))
        throw std::runtime_error("Cannot decode terrain SPR/TTD pair");
    assets::VisualResource resource;
    resource.revision = 1;
    resource.image = std::move(std::get<assets::Sprite>(sprite));
    resource.terrainCatalog = std::move(std::get<assets::TerrainCatalog>(catalog));
    return resource;
}

void verify(const char* path, const assets::ResourceId& id, const assets::VisualResource& resource) {
    std::ifstream input(path,std::ios::binary);
    if (!input)
        throw std::runtime_error("Cannot open World terrain journal");
    std::size_t count=0, bodies=0;
    std::uint32_t generation=0, revision=0;
    for (;;) {
        assets::Bytes record(MNM_WT_HEADER);
        input.read(reinterpret_cast<char*>(record.data()), record.size());
        if (input.eof() && !input.gcount())
            break;
        if (!input || ++count>MNM_WT_MAX_FRAMES)
            throw std::runtime_error("Truncated or over-limit World terrain journal");
        const auto size=word(record.data()+MNM_WT_SIZE);
        if (size<MNM_WT_HEADER+MNM_WT_TRAILER || size>MNM_WT_MAX_RECORD)
            throw std::runtime_error("World terrain journal record extent");
        record.resize(size);
        if (!input.read(reinterpret_cast<char*>(record.data()+MNM_WT_HEADER), size-MNM_WT_HEADER))
            throw std::runtime_error("Truncated World terrain journal payload");
        const auto result = scene::verifyLiveTerrainWorld(record, id, resource);
        if (result.world!=count || result.mapGeneration<generation ||
            (result.mapGeneration==generation && result.mapRevision<=revision))
            throw std::runtime_error("World terrain journal sequence or map revision");
        generation=result.mapGeneration;
        revision=result.mapRevision;
        bodies+=result.bodies.size();
        const auto reordered=std::count_if(result.bodies.begin(),result.bodies.end(),
            [](const auto& row){return row.submissionSlot!=row.sortedSlot;});
        std::cout << "World " << result.world << " map " << generation << " revision " << revision
                  << " tick " << result.tick << " bodies " << result.bodies.size() << " of "
                  << result.queueSize << " moved " << reordered << " absent-layer writes "
                  << result.flagWrites.size() << " original ground candidate "
                  << result.picking.column << ',' << result.picking.row << ',' << result.picking.layer << '\n';
    }
    if (!input.eof() || !bodies)
        throw std::runtime_error("No verified indexed terrain bodies");
}
}

int main(int argc, char** argv) try {
    if (argc!=4)
        throw std::invalid_argument("Usage: mnm-verify-live-terrain-world JOURNAL ASSET_ROOT TERRAIN_DIRECTORY");
    const mnm::assets::ResourceId id{mnm::assets::ResourceKind::terrain, argv[3]};
    verify(argv[1], id, loadTerrain(argv[2], id.name));
    return 0;
} catch (const std::exception& failure) {
    std::cerr << failure.what() << '\n';
    return 1;
}
