#include "particle_cell_draw.hpp"
#include "../../reconstruction/rendering/particle_publication.hpp"
#include <algorithm>
#include <stdexcept>

namespace mnm::scene {

std::vector<SceneParticleCellDraw> planParticleCellDraws(
        const SceneParticles& particles,const assets::MapAsset& map,
        const reconstruction::TerrainCamera& camera,unsigned player) {
    const auto& clip=particles.clip;
    if (camera.view>3 || !map.width || !map.height || !map.layers || player>3 ||
        clip.left>=clip.right || clip.top>=clip.bottom)
        throw std::invalid_argument("Particle World projection requires valid camera view, geometry and clip");
    const reconstruction::ParticleCamera pose{
        camera.view,int(map.width),int(map.height),camera.column,camera.row,camera.f41,
        camera.f45,camera.f49,camera.f4d,camera.f11,camera.f15,camera.f51,camera.f55,
        int(camera.diagonal)};
    std::vector<SceneParticleCellDraw> rows;
    for (auto cursor=particles.objects.size();cursor;) {
        const auto& particle=particles.objects[--cursor];
        const auto& fine=particle.fine;
        const int x=fine.x/32,y=fine.y/32,z=fine.z/16;
        if (fine.x<0 || fine.y<0 || fine.z<0 || unsigned(x)>=map.width || unsigned(y)>=map.height)
            throw std::invalid_argument("Particle World position outside map");
        if ((map.cell(unsigned(x),unsigned(y),std::min(unsigned(z),map.layers-1)).flags8&3u)>player)
            continue;
        reconstruction::ParticleObject position{};
        position.put(4,fine.x);
        position.put(8,fine.y);
        position.put(12,fine.z);
        const auto anchor=reconstruction::projectOriginalParticle(pose,position);
        if (std::int64_t(anchor[0])+particle.width<clip.left || anchor[0]>=clip.right ||
            std::int64_t(anchor[1])+particle.height<clip.top || anchor[1]>=clip.bottom)
            continue;
        const int priority=reconstruction::particlePublicationPriority(pose,x,y);
        const auto depth=reconstruction::spriteDepthKey({x*32+16,y*32+16,z*16+1,priority},camera.view);
        rows.push_back({cursor,anchor[0],anchor[1],depth});
    }
    return rows;
}

}
