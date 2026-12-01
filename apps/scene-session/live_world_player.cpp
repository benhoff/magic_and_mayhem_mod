#include "live_world_player.hpp"
#include "../../protocols/include/mnm/live_scene_world_v1.h"
#include <algorithm>
#include <limits>
#include <stdexcept>

namespace mnm::scene {
namespace {
template<class T,class E> T decoded(std::variant<T,E> result) {
    if (const auto* e=std::get_if<E>(&result)) throw std::invalid_argument(e->detail);
    return std::get<T>(std::move(result));
}
bool sameViewport(reconstruction::TerrainViewport a,reconstruction::TerrainViewport b) {
    return a.left==b.left && a.top==b.top && a.right==b.right && a.bottom==b.bottom;
}
} // namespace

LiveSceneWorldPlayer::LiveSceneWorldPlayer(render::GlBlitter& gl,assets::AssetStore store,SceneManifest profile)
    :gl_(gl),store_(std::move(store)),profile_(std::move(profile)) {}
LiveSceneWorldPlayer::~LiveSceneWorldPlayer() {try{retire();}catch(...){}}

const LiveSceneWorldPlayer::ArtRevision& LiveSceneWorldPlayer::fingerprints(const std::string& path) {
    if (const auto it=art_.find(path);it!=art_.end()) return it->second;
    auto file=decoded(store_.open(path));
    auto bytes=decoded(assets::readWhole(*file,32*1024*1024));
    const auto sprite=decoded(assets::decodeSprite(bytes));
    if (sprite.version!=4) throw std::invalid_argument("Live scene requires SPR version 4");
    ArtRevision result{2166136261u,{}};
    result.frames.reserve(sprite.frames.size());
    for (const auto& frame:sprite.frames) {
        const auto hash=mnm_lsw_frame_hash(bytes.data()+frame.sourceOffset,frame.encodedSize);
        result.frames.push_back({frame.encodedSize,hash});
        result.hash=(result.hash^frame.encodedSize)*16777619u;
        result.hash=(result.hash^hash)*16777619u;
    }
    return art_.emplace(path,std::move(result)).first->second;
}

SceneLayerSource LiveSceneWorldPlayer::bind(const LiveSceneEntity& entity) {
    const SceneTypeProfile *exact=nullptr,*fallback=nullptr;
    for (const auto& p:profile_.types) {
        if (p.family!=entity.identity.family || p.type!=entity.type) continue;
        if (p.owner && *p.owner!=std::uint32_t(entity.owner)) continue;
        auto*& match=p.owner?exact:fallback;
        if (match) throw std::invalid_argument("Ambiguous live scene asset profile");
        match=&p;
    }
    const auto* profile=exact?exact:fallback;
    if (!profile || profile->width!=entity.width || profile->layers.size()!=1 ||
        profile->layers.front().attachment)
        throw std::invalid_argument("Missing live scene body/effect profile");
    auto layer=profile->layers.front();
    const auto& requested=layer.animation.resource;
    const auto matches=[&](const SceneAssetBinding& asset) {
        if (asset.id.kind!=requested.kind || asset.recipe.format!=assets::ResourceImageFormat::sprite)
            return false;
        const auto& revision=fingerprints(asset.recipe.image);
        return revision.hash==entity.art && revision.frames.size()==entity.frames &&
            entity.frame<revision.frames.size() && revision.frames[entity.frame]==Fingerprint{entity.bytes,entity.hash};
    };
    const SceneAssetBinding* binding=nullptr;
    for (const auto& asset:profile_.assets) {
        if (asset.id==requested && matches(asset)) {binding=&asset;break;}
    }
    if (!binding) {
        for (const auto& asset:profile_.assets) {
            if (!matches(asset)) continue;
            if (binding) throw std::invalid_argument("Ambiguous live scene sprite catalog revision");
            binding=&asset;
        }
    }
    if (!binding)
        throw std::invalid_argument("Unbound live scene sprite catalog for entity type "+std::to_string(entity.type));
    layer.animation=SceneAnimationSource{};
    layer.animation.resource=binding->id;
    layer.animation.fixedFrame=entity.frame;
    layer.animation.fixedFrameOffset=entity.offset;
    return layer;
}

render::GpuFrame LiveSceneWorldPlayer::draw(const LiveSceneWorldInput& input,render::SurfaceId legacy) {
    const auto [width,height]=input.surface;
    if (!input.terrain || !legacy || gl_.dimensions(legacy)!=QSize(width,height) || input.world<=world_)
        throw std::invalid_argument("Live scene completed World destination/order");
    if (std::any_of(input.entities.begin(),input.entities.end(),
            [](const auto& entity){return entity.display==LiveSceneDisplay::unsupported;}))
        throw std::invalid_argument("Live scene entity requires unsupported visual composition");
    const auto& terrain=*input.terrain;
    const auto& raw=terrain.geometry;
    const auto& v=input.viewport;
    const bool partial=v.left!=0 || v.top!=0 || v.right!=width || v.bottom!=height;
    const std::shared_ptr<const assets::TerrainCatalog> catalog(input.terrain,&terrain.catalog);
    const bool rebind=!scene_ || map_!=terrain.generation || terrainArt_!=input.terrainArt ||
        surface_!=input.surface || !sameViewport(viewport_,input.viewport);
    if (rebind) {
        retire();
        auto manifest=profile_;
        auto binding=std::find_if(manifest.assets.begin(),manifest.assets.end(),
            [&](const auto& asset){return asset.id==manifest.terrain;});
        if (binding==manifest.assets.end() || terrain.mapLabel.empty())
            throw std::invalid_argument("Live scene terrain binding");
        binding->recipe.image=terrain.mapLabel+"/Terrain.spr";
        binding->recipe.terrainCatalog=terrain.mapLabel+"/Terrain.ttd";
        const auto& art=fingerprints(binding->recipe.image);
        if (art.frames.size()!=input.terrainFrames || art.hash!=input.terrainArt)
            throw std::invalid_argument("Live scene terrain art revision differs from the original bag");
        manifest.map.reset();
        manifest.mps.reset();
        manifest.terrainAnimation.reset();
        manifest.useLighting=false;
        manifest.camera=input.camera;
        manifest.autoFocus=false;
        manifest.viewport=input.viewport;
        manifest.lightPlayer=int(input.player);
        // The original owner publishes resolved definitions, including animated
        // terrain. The source always supplies that map, so no linked controller ticks.
        auto base=raw;
        for (auto& cell:base.cells) cell.flags10&=~8u;
        scene_=std::make_unique<SceneSession>(gl_,store_,std::move(manifest),SceneSessionLimits{},
            std::move(base),SceneMapInputKind::runtimeFrames,input.surface,catalog);
        if (partial) {
            candidate_=gl_.allocate(width,height,{16,{0xf800,0x07e0,0x001f}});
            combined_=gl_.allocate(width,height,{16,{0xf800,0x07e0,0x001f}});
        }
        map_=terrain.generation;
        terrainArt_=input.terrainArt;
        surface_=input.surface;
        viewport_=input.viewport;
        epoch_=1;
    }

    SceneSourceSnapshot source;
    // The PE32 simulation owns animation poses and the light publication.
    // On a skipped tick, rebuild scene-local state from these complete inputs.
    // Equal ticks can carry camera, viewport or resource changes.
    source.epoch=epoch_+(!rebind && std::uint32_t(input.tick-tick_)>1);
    if (!source.epoch) throw std::overflow_error("Live scene epoch exhausted");
    source.revision=input.world;
    source.tick=input.tick;
    source.dimensions={int(raw.width),int(raw.height),int(raw.layers)};
    source.sourceView=input.camera.view;
    source.traversalViewport=input.traversalViewport;
    source.terrain=raw;
    source.terrainCatalog=catalog;
    for (const auto& edit:input.edits) {
        auto& cell=source.terrain->cells[edit.cell];
        cell.definition=std::uint16_t(edit.definition);
        cell.flags8=std::uint16_t(edit.flags);
        cell.flags10=std::uint16_t(edit.flags>>16);
    }
    source.publishedLight=input.light;
    for (const auto& entry:input.entities) {
        if (entry.display==LiveSceneDisplay::absent) continue;
        SceneEntitySource entity;
        entity.identity=entry.identity;
        entity.type=entry.type;
        entity.owner=entry.owner;
        entity.health=entry.health;
        entity.cell=entry.cell;
        entity.fine=entry.fine;
        entity.width=entry.width;
        entity.layers.push_back(bind(entry));
        source.entities.push_back(std::move(entity));
    }
    const auto epoch=source.epoch;
    scene_->setCamera(input.camera);
    scene_->render(scene_->prepare(std::move(source)));

    auto result=scene_->presentGpu();
    if (partial) {
        gl_.importGpu565(candidate_,result);
        // Preserve untouched pixels on the producer context. The legacy
        // presentation lease can already belong to the command consumer.
        gl_.restoreSurface(legacy,combined_);
        gl_.copy(candidate_,combined_,{v.left,v.top,v.right,v.bottom},v.left,v.top);
        result=gl_.presentGpu(combined_);
    }
    epoch_=epoch;
    world_=input.world;
    tick_=input.tick;
    return result;
}
void LiveSceneWorldPlayer::retire() {
    scene_.reset();
    if (candidate_) gl_.destroy(std::exchange(candidate_,0));
    if (combined_) gl_.destroy(std::exchange(combined_,0));
    art_.clear();
}
}
