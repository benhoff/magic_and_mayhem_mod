#include "live_world_player.hpp"
#include "../../protocols/include/mnm/live_scene_world_v1.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace mnm::scene {
std::map<int,LiveSceneQueueKindComparison> compareLiveSceneQueueMembership(
        const std::vector<LiveSceneQueueWitness::Row>& planned,
        const std::vector<LiveSceneQueueWitness::Row>& reference) {
    // One bucket per dispatch kind and normalized anchor. Repeated draws
    // at one anchor match at most once apiece, including equal depth rows.
    using Placement=std::array<int,3>;
    struct Depths { std::vector<int> planned, reference; };
    std::map<Placement,Depths> placements;
    std::map<int,std::vector<LiveSceneQueueWitness::Row>> referenceKinds;
    std::map<int,LiveSceneQueueKindComparison> result;
    for (const auto& row:reference) {
        placements[{row[3],row[1],row[2]}].reference.push_back(row[0]);
        ++result[row[3]].referenceRows;
        referenceKinds[row[3]].push_back(row);
    }
    for (const auto& row:planned) {
        placements[{row[3],row[1],row[2]}].planned.push_back(row[0]);
        auto& counts=result[row[3]];
        const auto ordinal=counts.plannedRows++;
        const auto original=referenceKinds.find(row[3]);
        if (original!=referenceKinds.end() && ordinal<original->second.size() &&
                row==original->second[ordinal])
            ++counts.matchingKindOrdinals;
    }
    for (auto& [placement,depths]:placements) {
        auto& counts=result.at(placement[0]);
        counts.matchingPlacements+=std::min(depths.planned.size(),depths.reference.size());
        std::sort(depths.planned.begin(),depths.planned.end());
        std::sort(depths.reference.begin(),depths.reference.end());
        auto candidate=depths.planned.begin(), original=depths.reference.begin();
        while (candidate!=depths.planned.end() && original!=depths.reference.end()) {
            if (*candidate<*original) ++candidate;
            else if (*original<*candidate) ++original;
            else {
                ++candidate;
                ++original;
                ++counts.matchingRows;
            }
        }
    }
    for (std::size_t i=0;i<std::min(planned.size(),reference.size());++i)
        if (planned[i]==reference[i]) ++result.at(planned[i][3]).matchingOrdinals;
    return result;
}

namespace {
const assets::ResourceId ownerMarkers{assets::ResourceKind::ui,"owner-markers"};
const assets::ResourceId flyParticles{assets::ResourceKind::ui,"fly-particles"};
const assets::ResourceId cureParticles{assets::ResourceKind::ui,"cure-particles"};
const assets::ResourceId subvertParticles{assets::ResourceKind::ui,"subvert-particles"};
const assets::ResourceId trailLines{assets::ResourceKind::ui,"trail-lines"};

bool isSupportedEffectPrinter(std::uint32_t kind) {
    return kind == 0 || (kind >= 2 && kind <= 7) || (kind >= 10 && kind <= 32) || kind == 34;
}

template<class T,class E> T decoded(std::variant<T,E> result) {
    if (const auto* e=std::get_if<E>(&result)) throw std::invalid_argument(e->detail);
    return std::get<T>(std::move(result));
}
bool sameViewport(reconstruction::TerrainViewport a,reconstruction::TerrainViewport b) {
    return a.left==b.left && a.top==b.top && a.right==b.right && a.bottom==b.bottom;
}
bool sameCamera(const reconstruction::TerrainCamera& a,const reconstruction::TerrainCamera& b) {
    return a.view==b.view && a.span==b.span && a.diagonal==b.diagonal &&
        a.cutLevel==b.cutLevel && a.mode==b.mode &&
        a.column==b.column && a.row==b.row &&
        a.f11==b.f11 && a.f15==b.f15 && a.f41==b.f41 && a.f45==b.f45 &&
        a.f49==b.f49 && a.f4d==b.f4d && a.f51==b.f51 && a.f55==b.f55 &&
        a.wrapColumnPriority==b.wrapColumnPriority &&
        a.wrapRowPriority==b.wrapRowPriority &&
        a.specialLayer==b.specialLayer;
}
bool optBaselineRequested() {
    const auto* value=std::getenv("MNM_LIVE_SCENE_OPT_BASELINE");
    return value && std::strcmp(value,"1")==0;
}

LiveSceneQueueComparison compareQueue(const SceneSession& scene,const SceneFramePlan& plan,
        const LiveSceneQueueWitness& reference) {
    LiveSceneQueueComparison result;
    result.plannedRows=plan.queue.size();
    result.referenceRows=reference.rows.size();
    using Row=LiveSceneQueueWitness::Row;
    std::vector<Row> planned;
    planned.reserve(result.plannedRows);
    for (std::size_t i=0;i<std::max(result.plannedRows,result.referenceRows);++i) {
        std::optional<Row> candidate, original;
        if (i<result.plannedRows) {
            const auto& entry=plan.queue[i];
            candidate=entry.queueRow();
            planned.push_back(*candidate);
            result.plannedHidden+=!entry.draw.visible;
            result.terrainRows+=entry.cell.has_value();
            result.creatureRows+=entry.actor && entry.actor->family==game::Family::creature;
            result.effectRows+=entry.actor && entry.actor->family==game::Family::missileEffect;
            result.ownerIconRows+=entry.draw.resource==ownerMarkers;
        }
        bool tied=false;
        if (i<result.referenceRows) {
            original=reference.rows[i];
            result.referenceHidden+=(*original)[3]==-2;
            const auto depth=(*original)[0];
            const bool precedingTie=i && reference.rows[i-1][0]==depth;
            tied=precedingTie || (i+1<result.referenceRows && reference.rows[i+1][0]==depth);
            result.referenceTies+=precedingTie;
        }
        if (candidate==original) continue;
        ++result.differingRows;
        result.differingTieRows+=tied;
        if (!result.firstDifference) {
            result.firstDifference=i;
            result.plannedRow=candidate;
            result.referenceRow=original;
        }
    }
    result.membership=compareLiveSceneQueueMembership(planned,reference.rows);
    if (reference.presort) {
        auto& presort=result.presort.emplace();
        presort.plannedRows=plan.presortRows.size();
        presort.referenceRows=reference.presort->size();
        for (std::size_t i=0;i<std::max(presort.plannedRows,presort.referenceRows);++i) {
            const auto candidate=i<presort.plannedRows?std::optional<Row>(plan.presortRows[i]):std::nullopt;
            const auto original=i<presort.referenceRows?std::optional<Row>((*reference.presort)[i]):std::nullopt;
            if (candidate==original) continue;
            ++presort.differingRows;
            if (!presort.firstDifference) {
                presort.firstDifference=i;
                presort.plannedRow=candidate;
                presort.referenceRow=original;
            }
        }
    }
    const auto pick=scene.pickScene(plan,reference.mouseX,reference.mouseY);
    result.plannedGround=pick.ground
        ? game::Point{int(pick.ground->column),int(pick.ground->row),int(pick.ground->layer)}
        : game::Point{-1,-1,-1};
    result.referenceGround=reference.ground;
    result.plannedDepth=pick.groundDepth;
    result.referenceDepth=reference.groundDepth;
    result.groundMatches=result.plannedDepth==result.referenceDepth &&
        (pick.ground ? result.plannedGround==result.referenceGround : result.referenceGround.x==-1);
    result.plannedActor=pick.actor;
    result.plannedActorDepth=pick.actorDepth;
    result.plannedArtifact=pick.artifactSlot;
    result.plannedArtifactDepth=pick.artifactDepth;
    result.plannedHoverKind=pick.hoverKind;
    return result;
}

void comparePixels(LiveSceneComparison& sample,const render::Image& candidate,
        const render::Image& reference,reconstruction::TerrainViewport viewport,bool composition=false) {
    if (candidate.width!=reference.width || candidate.height!=reference.height ||
        candidate.pixels.size()!=reference.pixels.size())
        throw std::invalid_argument("Live scene reference image extent");
    const auto compareRow=[&](int y,int left,int right,bool outside) {
        const auto offset=std::size_t(y)*reference.width;
        auto& pixels=outside?sample.outsidePixels:sample.pixels;
        auto& different=outside?sample.differentOutside:sample.different;
        pixels+=right-left;
        for (int x=left;x<right;++x) {
            const auto c=candidate.pixels[offset+x], r=reference.pixels[offset+x];
            if (c==r) continue;
            ++different;
            if (!sample.firstDiff) {
                sample.firstDiff=LiveSceneDiffPixel{x,y,c,r,x,y,x,y};
            } else {
                sample.firstDiff->minX=std::min(sample.firstDiff->minX,x);
                sample.firstDiff->minY=std::min(sample.firstDiff->minY,y);
                sample.firstDiff->maxX=std::max(sample.firstDiff->maxX,x);
                sample.firstDiff->maxY=std::max(sample.firstDiff->maxY,y);
            }
        }
    };
    for (int y=viewport.top;y<viewport.bottom;++y)
        compareRow(y,viewport.left,viewport.right,false);
    if (composition) {
        for (int y=0;y<int(reference.height);++y) {
            if (y<viewport.top || y>=viewport.bottom) {
                compareRow(y,0,reference.width,true);
            } else {
                compareRow(y,0,viewport.left,true);
                compareRow(y,viewport.right,reference.width,true);
            }
        }
    }
}
} // namespace

const char* liveSceneRefusalName(LiveSceneRefusalReason reason) {
    constexpr std::array names{
        "publication_unavailable", "unsupported_visual", "missing_profile",
        "footprint_mismatch", "profile_layers", "ambiguous_profile",
        "sprite_catalog_unbound", "sprite_catalog_ambiguous", "scene_render",
        "forest_presentation_scope", "presentation_pixel_mismatch"
    };
    static_assert(names.size()==std::size_t(LiveSceneRefusalReason::count));
    return names.at(std::size_t(reason));
}

LiveSceneRefusal::LiveSceneRefusal(LiveSceneRefusalReason reason,const LiveSceneEntity& entity)
    :std::invalid_argument(liveSceneRefusalName(reason)),reason(reason),entity(entity) {}

LiveSceneWorldPlayer::LiveSceneWorldPlayer(render::GlBlitter& gl,assets::AssetStore store,SceneManifest profile)
    :gl_(gl),store_(std::move(store)),profile_(std::move(profile)),optBaseline_(optBaselineRequested()) {
    drawProfile_.optimized=!optBaseline_;
}
LiveSceneWorldPlayer::~LiveSceneWorldPlayer() {try{retire();}catch(...){}}

void LiveSceneWorldPlayer::setTargetViewport(std::optional<std::array<int,2>> surface,
        std::optional<reconstruction::TerrainViewport> viewport) {
    targetSurface_=surface;
    targetViewport_=surface?viewport:std::nullopt;
}

LiveSceneDrawProfile LiveSceneWorldPlayer::drawProfile() const {
    auto out=drawProfile_;
    out.cache=retiredCacheStats_;
    if (scene_) {
        const auto cur=scene_->cacheStats();
        out.cache.frames=cur.frames;
        out.cache.surfaces=cur.surfaces;
        out.cache.pixels=cur.pixels;
        out.cache.hits+=cur.hits;
        out.cache.uploads+=cur.uploads;
        out.cache.evictions+=cur.evictions;
    }
    return out;
}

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
    BindKey cacheKey{};
    if (!optBaseline_) {
        cacheKey={std::uint8_t(entity.identity.family),std::uint8_t(entity.width),
            std::uint8_t((entity.creatureDraw?1u:0u)|(entity.effectDraw?2u:0u)),
            std::int32_t(entity.owner),entity.type,entity.art,entity.frames,
            entity.frame,entity.bytes,entity.hash};
        if (const auto it=bindCache_.find(cacheKey);it!=bindCache_.end()) {
            auto layer=it->second;
            layer.animation.fixedFrameOffset=entity.offset;
            return layer;
        }
    }
    const SceneTypeProfile *exact=nullptr,*fallback=nullptr;
    for (const auto& p:profile_.types) {
        if (p.family!=entity.identity.family || p.type!=entity.type) continue;
        if (p.owner && *p.owner!=std::uint32_t(entity.owner)) continue;
        auto*& match=p.owner?exact:fallback;
        if (match) throw LiveSceneRefusal(LiveSceneRefusalReason::ambiguousProfile,entity);
        match=&p;
    }
    const auto* profile=exact?exact:fallback;
    const auto matchesKind=[&](const SceneAssetBinding& asset,assets::ResourceKind kind) {
        if (asset.id.kind!=kind || asset.recipe.format!=assets::ResourceImageFormat::sprite)
            return false;
        const auto& revision=fingerprints(asset.recipe.image);
        return revision.hash==entity.art && revision.frames.size()==entity.frames &&
            entity.frame<revision.frames.size() && revision.frames[entity.frame]==Fingerprint{entity.bytes,entity.hash};
    };
    if (!profile) {
        // Descriptor-backed creatures/effects resolve their sprite bank directly
        // by catalog hash without requiring a hardcoded per-type profile table.
        if (!entity.creatureDraw && !entity.effectDraw)
            throw LiveSceneRefusal(LiveSceneRefusalReason::missingProfile,entity);
        const bool isCreature=entity.identity.family==game::Family::creature;
        if (entity.width!=1 && (!isCreature || entity.width!=2))
            throw LiveSceneRefusal(LiveSceneRefusalReason::footprint,entity);
        const auto kind=isCreature?assets::ResourceKind::creature:assets::ResourceKind::effect;
        const SceneAssetBinding* binding=nullptr;
        for (const auto& asset:profile_.assets) {
            if (!matchesKind(asset,kind)) continue;
            if (binding) throw LiveSceneRefusal(LiveSceneRefusalReason::ambiguousSpriteCatalog,entity);
            binding=&asset;
        }
        // Special effect type 0x17 renders a falling terrain block from Terrain.spr.
        if (!binding && !isCreature && entity.type==0x17u && !terrainPath_.empty()) {
            const auto& revision=fingerprints(terrainPath_);
            if (revision.hash==entity.art && revision.frames.size()==entity.frames &&
                entity.frame<revision.frames.size() &&
                revision.frames[entity.frame]==Fingerprint{entity.bytes,entity.hash}) {
                SceneLayerSource layer{};
                layer.channel=3u;
                layer.animation.resource=profile_.terrain;
                layer.animation.fixedFrame=entity.frame;
                layer.animation.fixedFrameOffset=entity.offset;
                return layer;
            }
        }
        // Special effect type 0x21 renders a totem/guardian marker from markers.spr.
        if (!binding && !isCreature && entity.type==0x21u) {
            for (const auto& asset:profile_.assets) {
                if (asset.id==ownerMarkers && matchesKind(asset,assets::ResourceKind::ui)) {
                    binding=&asset;
                    break;
                }
            }
        }
        if (!binding)
            throw LiveSceneRefusal(LiveSceneRefusalReason::spriteCatalog,entity);
        SceneLayerSource layer{};
        layer.channel=isCreature?0u:3u;
        layer.animation.resource=binding->id;
        layer.animation.fixedFrame=entity.frame;
        if (!optBaseline_ && bindCache_.size()<4096) bindCache_.emplace(cacheKey,layer);
        layer.animation.fixedFrameOffset=entity.offset;
        return layer;
    }
    if (profile->width!=entity.width)
        throw LiveSceneRefusal(LiveSceneRefusalReason::footprint,entity);
    if (profile->layers.size()!=1 || profile->layers.front().attachment)
        throw LiveSceneRefusal(LiveSceneRefusalReason::profileLayers,entity);
    auto layer=profile->layers.front();
    const auto& requested=layer.animation.resource;
    const auto matches=[&](const SceneAssetBinding& asset) {
        return matchesKind(asset,requested.kind);
    };
    const SceneAssetBinding* binding=nullptr;
    for (const auto& asset:profile_.assets) {
        if (asset.id==requested && matches(asset)) {binding=&asset;break;}
    }
    if (!binding) {
        for (const auto& asset:profile_.assets) {
            if (!matches(asset)) continue;
            if (binding) throw LiveSceneRefusal(LiveSceneRefusalReason::ambiguousSpriteCatalog,entity);
            binding=&asset;
        }
    }
    if (!binding)
        throw LiveSceneRefusal(LiveSceneRefusalReason::spriteCatalog,entity);
    layer.animation=SceneAnimationSource{};
    layer.animation.resource=binding->id;
    layer.animation.fixedFrame=entity.frame;
    if (!optBaseline_ && bindCache_.size()<4096) bindCache_.emplace(cacheKey,layer);
    layer.animation.fixedFrameOffset=entity.offset;
    return layer;
}

bool LiveSceneWorldPlayer::prepareResources(const LiveSceneWorldInput& input,bool terrainOnly) {
    if (!input.terrain || input.world<=world_ || (input.committedTerrainOnly && !terrainOnly))
        throw std::invalid_argument("Live scene World source/order");
    const auto unsupported=std::find_if(input.entities.begin(),input.entities.end(),
        [](const auto& entity){return entity.display==LiveSceneDisplay::unsupported;});
    if (!terrainOnly && unsupported!=input.entities.end() &&
        (!input.creatureCells || unsupported->identity.family!=game::Family::creature))
        throw LiveSceneRefusal(LiveSceneRefusalReason::unsupportedVisual,*unsupported);
    const auto& terrain=*input.terrain;
    const auto& raw=terrain.geometry;
    const std::shared_ptr<const assets::TerrainCatalog> catalog(input.terrain,&terrain.catalog);
    const bool rebind=!scene_ || map_!=terrain.generation || terrainArt_!=input.terrainArt ||
        surface_!=input.surface || !sameViewport(viewport_,input.viewport) ||
        terrainOnly!=!terrainBytes_.empty();
    if (rebind) {
        retire();
        auto manifest=profile_;
        auto binding=std::find_if(manifest.assets.begin(),manifest.assets.end(),
            [&](const auto& asset){return asset.id==manifest.terrain;});
        if (binding==manifest.assets.end() || terrain.mapLabel.empty())
            throw std::invalid_argument("Live scene terrain binding");
        auto realm=terrain.mapLabel;
        std::replace(realm.begin(),realm.end(),'\\','/');
        binding->recipe.image=realm+"/Terrain.spr";
        binding->recipe.terrainCatalog=realm+"/Terrain.ttd";
        terrainPath_=binding->recipe.image;
        if (!input.committedTerrainOnly) {
            const auto& art=fingerprints(binding->recipe.image);
            if (art.frames.size()!=input.terrainFrames || art.hash!=input.terrainArt)
                throw std::invalid_argument("Live scene terrain art revision differs from the original bag");
        }
        if (terrainOnly) {
            terrainBytes_=decoded(assets::readWhole(*decoded(store_.open(binding->recipe.image)),32*1024*1024));
            // The one-way consumer supplies the actual visibility and exact palette.
            manifest.visibility=false;
            manifest.paletteModes.clear();
            manifest.paletteOrdinal.reset();
        }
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
        SceneSessionLimits limits{};
        if (!optBaseline_) {
            limits.draws=65536u;
            limits.rendering.draws=65536u;
            limits.rendering.cache.indexedAtlas=true;
            limits.rendering.cache.atlasFrames=4096;
            limits.rendering.cacheColourRectangles=true;
            limits.rendering.batchSmallColourRectangles=true;
            limits.rendering.batchSmallSprites=true;
            limits.rendering.batchAdditiveSprites=true;
            limits.rendering.maxAdditiveSprites=512;
            limits.rendering.batchAdditiveRectangles=true;
            limits.rendering.maxAdditiveRectangles=512;
            limits.rendering.batchDisplacements=true;
        }
        scene_=std::make_unique<SceneSession>(gl_,store_,std::move(manifest),limits,
            std::move(base),SceneMapInputKind::runtimeFrames,input.surface,catalog);
        map_=terrain.generation;
        terrainArt_=input.terrainArt;
        surface_=input.surface;
        viewport_=input.viewport;
        lastCamera_=input.camera;
        hasCamera_=true;
        epoch_=1;
    }

    if (scene_->resources().resident(profile_.terrain).frameCount()!=input.terrainFrames)
        throw std::invalid_argument("Live scene terrain frame count differs from the original bag");
    return rebind;
}

SceneFramePlan LiveSceneWorldPlayer::prepare(const LiveSceneWorldInput& input,bool capturePresort,
        bool flatDrawsOnly,const LiveSceneHostPickOverride* hostPick) {
    const bool rebind=prepareResources(input,false);
    const auto& raw=input.terrain->geometry;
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
    source.terrainCatalog={input.terrain,&input.terrain->catalog};
    if (optBaseline_) {
        source.terrain=raw;
        for (const auto& edit:input.edits) {
            auto& cell=source.terrain->cells.at(edit.cell);
            cell.definition=std::uint16_t(edit.definition);
            cell.flags8=std::uint16_t(edit.flags);
            cell.flags10=std::uint16_t(edit.flags>>16);
            if (edit.occupant) cell.references[1]=*edit.occupant;
        }
    } else if (input.edits.empty()) {
        source.committedTerrain=std::shared_ptr<const assets::MapAsset>(input.terrain,&raw);
    } else {
        if (liveTerrainBase_!=&raw) {
            liveTerrainBase_=&raw;
            liveTerrain_[0].reset();
            liveTerrain_[1].reset();
            liveTerrainSaved_[0].clear();
            liveTerrainSaved_[1].clear();
            liveTerrainSlot_=0;
        }
        const auto slot=liveTerrainSlot_^1u;
        if (!liveTerrain_[slot] || liveTerrain_[slot].use_count()!=1) {
            liveTerrain_[slot]=std::make_shared<assets::MapAsset>(raw);
            liveTerrainSaved_[slot].clear();
        } else {
            auto& cells=liveTerrain_[slot]->cells;
            for (auto it=liveTerrainSaved_[slot].rbegin();it!=liveTerrainSaved_[slot].rend();++it)
                cells[it->cell]=it->previous;
            liveTerrainSaved_[slot].clear();
        }
        auto& cells=liveTerrain_[slot]->cells;
        auto& saved=liveTerrainSaved_[slot];
        saved.reserve(input.edits.size());
        for (const auto& edit:input.edits) {
            auto& cell=cells.at(edit.cell);
            saved.push_back({edit.cell,cell});
            cell.definition=std::uint16_t(edit.definition);
            cell.flags8=std::uint16_t(edit.flags);
            cell.flags10=std::uint16_t(edit.flags>>16);
            if (edit.occupant) cell.references[1]=*edit.occupant;
        }
        liveTerrainSlot_=slot;
        source.committedTerrain=liveTerrain_[slot];
    }
    source.capturePresortRows=optBaseline_ || capturePresort || (input.reference && input.reference->presort);
    source.terrainPlayer=input.player;
    source.publishedLight=input.light;
    source.creatureCells=input.creatureCells;
    source.artifactLightThreshold=input.artifactLightThreshold;
    for (const auto& item:input.artifacts) {
        std::optional<assets::ResourceId> resolved;
        ArtifactBindKey artKey{item.art,item.frames,std::uint32_t(item.pose.frame),item.bytes,item.hash};
        if (!optBaseline_) {
            if (const auto it=artifactBindCache_.find(artKey);it!=artifactBindCache_.end())
                resolved=it->second;
        }
        if (!resolved) {
            const SceneAssetBinding* binding=nullptr;
            for (const auto& asset:profile_.assets) {
                if (asset.id.kind!=assets::ResourceKind::effect ||
                    asset.recipe.format!=assets::ResourceImageFormat::sprite) continue;
                const auto& revision=fingerprints(asset.recipe.image);
                if (revision.hash!=item.art || revision.frames.size()!=item.frames ||
                    item.pose.frame>=revision.frames.size() ||
                    !(revision.frames[item.pose.frame]==Fingerprint{item.bytes,item.hash})) continue;
                if (binding) throw std::invalid_argument("Ambiguous live artifact sprite");
                binding=&asset;
            }
            if (!binding) throw std::invalid_argument("Live artifact differs from the registered sprite banks");
            resolved=binding->id;
            if (!optBaseline_ && artifactBindCache_.size()<4096)
                artifactBindCache_.emplace(artKey,*resolved);
        }
        auto pose=item.pose;
        pose.resource=*resolved;
        if (hostPick && hostPick->active)
            pose.pointerHit=hostPick->hoverArtifactSlot && *hostPick->hoverArtifactSlot==pose.slot;
        source.artifacts.push_back(std::move(pose));
    }
    source.particles=input.particles;
    source.trails=input.trails;
    source.mixedCellOrder=input.mixedCellOrder;
    source.shadowClipLayer=input.shadowClipLayer;
    source.terrainTint=input.terrainTint;
    source.effectBlendEnabled=input.effectBlendEnabled;
    source.runVisibility=input.runVisibility;
    source.clipPadX=input.clipPadX;
    source.clipPadY=input.clipPadY;
    source.highRes=input.highRes;
    source.boxSelectRect=(hostPick && hostPick->active)?hostPick->boxSelectRect:input.boxSelectRect;
    const auto bindSpriteBank=[&](const assets::ResourceId& id,std::uint32_t artHash,
                                  std::uint32_t frameCount,const char* label) {
        const auto binding=std::find_if(profile_.assets.begin(),profile_.assets.end(),
            [&](const auto& asset) {return asset.id==id;});
        if (binding==profile_.assets.end() || binding->recipe.format!=assets::ResourceImageFormat::sprite)
            throw std::invalid_argument(std::string("Live scene ")+label+" binding");
        const auto& art=fingerprints(binding->recipe.image);
        if (art.hash!=artHash || art.frames.size()!=frameCount)
            throw std::invalid_argument(std::string("Live scene ")+label+" art differs from the original bag");
        source.specialCatalog.push_back(id);
    };
    if (source.particles) {
        if (source.particles->flies.frames) {
            bindSpriteBank(flyParticles,source.particles->flies.art,source.particles->flies.frames,"fly particle");
            source.particles->flies.resource=flyParticles;
        }
        if (source.particles->cure.frames) {
            bindSpriteBank(cureParticles,source.particles->cure.art,source.particles->cure.frames,"cure particle");
            source.particles->cure.resource=cureParticles;
        }
        if (source.particles->subvert.frames) {
            bindSpriteBank(subvertParticles,source.particles->subvert.art,source.particles->subvert.frames,"subvert particle");
            source.particles->subvert.resource=subvertParticles;
        }
        for (auto& particle:source.particles->objects) {
            if (particle.raster!=SceneParticleRaster::fadingGib || !particle.gib) continue;
            auto& gib=*particle.gib;
            const SceneAssetBinding* binding=nullptr;
            for (const auto& asset:profile_.assets) {
                if ((asset.id.kind!=assets::ResourceKind::ui &&
                     asset.id.kind!=assets::ResourceKind::effect &&
                     asset.id.kind!=assets::ResourceKind::creature) ||
                    asset.recipe.format!=assets::ResourceImageFormat::sprite) continue;
                const auto& revision=fingerprints(asset.recipe.image);
                if (revision.hash!=gib.art || revision.frames.size()!=gib.frames ||
                    gib.frame>=revision.frames.size() ||
                    !(revision.frames[gib.frame]==Fingerprint{gib.bytes,gib.hash})) continue;
                if (binding) throw std::invalid_argument("Ambiguous live fading gib sprite");
                binding=&asset;
            }
            if (!binding) throw std::invalid_argument("Live fading gib differs from registered sprite banks");
            gib.resource=binding->id;
            if (std::find(source.specialCatalog.begin(),source.specialCatalog.end(),binding->id)==source.specialCatalog.end())
                source.specialCatalog.push_back(binding->id);
        }
    }
    if (source.trails && source.trails->frames) {
        bindSpriteBank(trailLines,source.trails->art,source.trails->frames,"trail lines");
        source.trails->resource=trailLines;
    }
    if (source.creatureCells && source.creatureCells->ownerIcons) {
        const auto binding=std::find_if(profile_.assets.begin(),profile_.assets.end(),
            [](const auto& asset) {return asset.id==ownerMarkers;});
        auto& rules=*source.creatureCells->ownerIcons;
        if (binding==profile_.assets.end() || binding->recipe.format!=assets::ResourceImageFormat::sprite)
            throw std::invalid_argument("Live scene owner marker binding");
        const auto& art=fingerprints(binding->recipe.image);
        if (art.hash!=rules.art || art.frames.size()!=rules.frames)
            throw std::invalid_argument("Live scene owner marker art differs from the original bag");
        rules.resource=ownerMarkers;
        source.specialCatalog.push_back(ownerMarkers);
    }
    for (const auto& entry:input.entities) {
        if (entry.display==LiveSceneDisplay::absent && !entry.creatureDraw && !entry.effectDraw) continue;
        if (entry.display==LiveSceneDisplay::unsupported && !entry.creatureDraw)
            throw LiveSceneRefusal(LiveSceneRefusalReason::unsupportedVisual,entry);
        SceneEntitySource entity;
        entity.identity=entry.identity;
        entity.type=entry.type;
        entity.owner=entry.owner;
        entity.health=entry.health;
        entity.cell=entry.cell;
        entity.fine=entry.fine;
        entity.width=entry.width;
        entity.creatureDraw=entry.creatureDraw;
        if (hostPick && hostPick->active && entity.creatureDraw) {
            entity.creatureDraw->pointerHit=!hostPick->boxSelectRect &&
                hostPick->hoverActorSlot && *hostPick->hoverActorSlot==entry.identity.slot;
        }
        entity.effectCellOrder=entry.effectCellOrder;
        entity.effectDraw=entry.effectDraw;
        if (entry.effectDraw) entity.projectEffectFromCell=true;
        if (entry.display==LiveSceneDisplay::frame) {
            auto layer=bind(entry);
            if (entry.effectDraw) {
                const auto kind=entry.effectDraw->kind;
                if (!isSupportedEffectPrinter(kind))
                    throw LiveSceneRefusal(LiveSceneRefusalReason::unsupportedVisual,entry);
                switch (kind) {
                    case 3: layer.composite.mode=render::CompositeMode::quarterSource; break;
                    case 4: layer.composite.mode=render::CompositeMode::half; break;
                    case 5: layer.composite.mode=render::CompositeMode::quarterDestination; break;
                    case 10: layer.composite.mode=render::CompositeMode::additive; break;
                    default: layer.composite.mode=render::CompositeMode::copy; break;
                }
                layer.kind=int(kind);
                layer.priority=7;
                layer.lit=entry.effectDraw->lit;
            } else {
                const bool projectile=(entry.type==4 && entry.owner==0) || entry.type==5;
                const bool packed=entry.type==2 || entry.type==8 || entry.type==13;
                entity.projectEffectFromCell=entry.identity.family==game::Family::missileEffect &&
                    ((entry.type==19 && layer.kind==4) || (projectile && layer.kind==31) ||
                     (packed && layer.kind==2));
            }
            entity.layers.push_back(std::move(layer));
        }
        source.entities.push_back(std::move(entity));
    }
    if (!input.creatureOverlays.empty()) {
        std::map<std::uint32_t,std::size_t> creatureIndex;
        for (std::size_t i=0;i<source.entities.size();++i) {
            if (source.entities[i].identity.family==game::Family::creature && source.entities[i].creatureDraw)
                creatureIndex[source.entities[i].identity.slot]=i;
        }
        for (const auto& ov:input.creatureOverlays) {
            const auto at=creatureIndex.find(ov.slot);
            if (at==creatureIndex.end()) continue;
            std::optional<assets::ResourceId> resolved;
            ArtifactBindKey artKey{ov.art,ov.frames,ov.frame,ov.bytes,ov.hash};
            if (!optBaseline_) {
                if (const auto it=artifactBindCache_.find(artKey);it!=artifactBindCache_.end())
                    resolved=it->second;
            }
            if (!resolved) {
                const SceneAssetBinding* binding=nullptr;
                for (const auto& asset:profile_.assets) {
                    if ((asset.id.kind!=assets::ResourceKind::effect &&
                         asset.id.kind!=assets::ResourceKind::creature) ||
                        asset.recipe.format!=assets::ResourceImageFormat::sprite) continue;
                    const auto& revision=fingerprints(asset.recipe.image);
                    if (revision.hash!=ov.art || revision.frames.size()!=ov.frames ||
                        ov.frame>=revision.frames.size() ||
                        !(revision.frames[ov.frame]==Fingerprint{ov.bytes,ov.hash})) continue;
                    if (binding) throw std::invalid_argument("Ambiguous live creature overlay sprite");
                    binding=&asset;
                }
                if (!binding) throw std::invalid_argument("Live creature overlay differs from registered sprite banks");
                resolved=binding->id;
                if (!optBaseline_ && artifactBindCache_.size()<4096)
                    artifactBindCache_.emplace(artKey,*resolved);
            }
            if (std::find(source.specialCatalog.begin(),source.specialCatalog.end(),*resolved)==source.specialCatalog.end())
                source.specialCatalog.push_back(*resolved);
            source.entities[at->second].creatureDraw->overlays.push_back({
                *resolved,ov.frame,ov.offsetX,ov.offsetY,ov.priorityDelta,ov.kind,
                ov.noWrap,ov.afterOwner,ov.emitShadow
            });
        }
    }
    if (optBaseline_ || rebind || !hasCamera_ || !sameCamera(lastCamera_,input.camera)) {
        scene_->setCamera(input.camera);
        lastCamera_=input.camera;
        hasCamera_=true;
    }
    SceneFrameOptions options{};
    options.flatDrawsOnly=flatDrawsOnly;
    auto plan=scene_->prepare(std::move(source),std::move(options));
    if (plan.pickSnapshot) {
        auto annotated=std::const_pointer_cast<ScenePickSnapshot>(plan.pickSnapshot);
        annotated->worldGeneration=input.world;
        annotated->mapGeneration=input.terrain?input.terrain->generation:0u;
        lastPickSnapshot_=plan.pickSnapshot;
    }
    return plan;
}

LiveTerrainBodyPlan LiveSceneWorldPlayer::prepareTerrain(const LiveSceneWorldInput& input) {
    if (input.camera.view>3 || (input.committedTerrainOnly && !input.terrainDeltaPublication && !input.edits.empty()) ||
        input.light.layerRamp < -0x10000 || input.light.layerRamp > 0x10000)
        throw std::invalid_argument("Scene terrain batch requires a valid camera view and terrain snapshot");
    prepareResources(input,true);
    const auto& terrain=*input.terrain;
    const auto& resource=scene_->resources().resident(profile_.terrain);
    LiveTerrainFrame frame;
    frame.generation=terrain.generation;
    frame.revision=terrain.revision;
    frame.worldGeneration=input.world;
    frame.assetRevision=resource.revision;
    frame.camera=input.camera;
    frame.viewport=input.traversalViewport;
    frame.player=input.player;
    frame.layerLightRamp=input.light.layerRamp;
    frame.shadeQuantum=input.light.quantum;
    frame.forceVisible=input.light.forceVisible;
    frame.publishedLight=input.light.samples;
    frame.liveDefinitions.reserve(input.edits.size());
    frame.liveFlagOverrides.reserve(input.edits.size());
    for (const auto& edit:input.edits) {
        frame.liveDefinitions.push_back({edit.cell,edit.definition});
        frame.liveFlagOverrides.push_back({edit.cell,{std::uint16_t(edit.flags),std::uint16_t(edit.flags>>16)}});
    }
    // Resident placement validation supplies exact frame bytes and palette
    // after this plan. The committed terrain owns runtime definitions.
    auto plan=planLiveTerrainBodies(terrain,frame,profile_.terrain,resource,nullptr,&terrain.catalog);
    world_=input.world;
    return plan;
}

std::pair<const std::uint8_t*,std::size_t> LiveSceneWorldPlayer::terrainFrame(std::size_t frame) const {
    if (!scene_ || terrainBytes_.empty())
        throw std::invalid_argument("Scene terrain batch is unavailable");
    const auto& sprite=std::get<assets::Sprite>(scene_->resources().resident(profile_.terrain).image);
    const auto& art=sprite.frames.at(frame);
    if (art.sourceOffset>terrainBytes_.size() || art.encodedSize>terrainBytes_.size()-art.sourceOffset)
        throw std::invalid_argument("Scene terrain frame outside encoded asset");
    return {terrainBytes_.data()+art.sourceOffset,art.encodedSize};
}

render::GpuFrame LiveSceneWorldPlayer::draw(const LiveSceneWorldInput& input,render::SurfaceId legacy,
        LiveSceneComparison* comparison,bool compareComposition,const render::GpuFrame* priorCanvas) {
    return draw(input,legacy,nullptr,comparison,compareComposition,{},priorCanvas);
}

std::optional<ScenePickResult> LiveSceneWorldPlayer::pickScene(int x,int y,
        std::optional<reconstruction::TerrainViewport> boxRect) const {
    if (!lastPickSnapshot_) return std::nullopt;
    return lastPickSnapshot_->pick(x,y,boxRect);
}

render::GpuFrame LiveSceneWorldPlayer::drawScene(const LiveSceneWorldInput& rawInput,
        const render::GpuFrame* priorCanvas,
        const LiveSceneHostPickOverride* hostPick) {
    std::optional<LiveSceneWorldInput> expanded;
    if (targetSurface_ && !rawInput.reference) {
        expanded=rawInput;
        expandLiveSceneCameraWindow(*expanded,*targetSurface_,targetViewport_);
    }
    const auto& input=expanded?*expanded:rawInput;
    using Clock=std::chrono::steady_clock;
    const auto t0=Clock::now();
    auto plan=prepare(input,false,!optBaseline_,hostPick);
    const auto planEpoch=plan.epoch;
    const auto t1=Clock::now();
    const render::SceneBatchBudget budget=optBaseline_
        ? render::SceneBatchBudget{}
        : render::SceneBatchBudget{65536u,32u*1024u*1024u,std::chrono::hours(1)};
    if (priorCanvas && priorCanvas->valid()) {
        scene_->adoptGpuCanvas(*priorCanvas);
        scene_->render(std::move(plan),budget,optBaseline_,render::SceneStart::retainedCanvas);
    } else {
        scene_->render(std::move(plan),budget,optBaseline_);
    }
    const auto t2=Clock::now();
    auto result=scene_->presentGpu();
    const auto t3=Clock::now();
    drawProfile_.prepareMs+=std::chrono::duration<double,std::milli>(t1-t0).count();
    drawProfile_.renderMs+=std::chrono::duration<double,std::milli>(t2-t1).count();
    drawProfile_.presentMs+=std::chrono::duration<double,std::milli>(t3-t2).count();
    ++drawProfile_.frames;
    epoch_=planEpoch;
    world_=input.world;
    tick_=input.tick;
    return result;
}

render::GpuFrame LiveSceneWorldPlayer::drawComposed(const LiveSceneWorldInput& input,
        const ReferenceReader& readReference,LiveSceneComparison& comparison,
        const RasterObserver& observer,const render::GpuFrame* priorCanvas) {
    return draw(input,0,&readReference,&comparison,true,observer,priorCanvas);
}

render::GpuFrame LiveSceneWorldPlayer::draw(const LiveSceneWorldInput& input,render::SurfaceId legacy,
        const ReferenceReader* readReference,LiveSceneComparison* comparison,bool compareComposition,
        const RasterObserver& observer,const render::GpuFrame* priorCanvas) {
    const auto [width,height]=input.surface;
    if (!readReference && (!legacy || gl_.dimensions(legacy)!=QSize(width,height)))
        throw std::invalid_argument("Live scene completed World destination");
    const auto& v=input.viewport;
    const bool partial=v.left!=0 || v.top!=0 || v.right!=width || v.bottom!=height;
    const bool useFlatDraws=!optBaseline_ && !(comparison && input.reference) && !observer;
    auto plan=prepare(input,false,useFlatDraws);
    const auto planEpoch=plan.epoch;
    LiveSceneComparison sample;
    if (comparison && input.reference)
        sample.queue=compareQueue(*scene_,plan,*input.reference);
    if (partial && !candidate_) {
        candidate_=gl_.allocate(width,height,{16,{0xf800,0x07e0,0x001f}});
        combined_=gl_.allocate(width,height,{16,{0xf800,0x07e0,0x001f}});
    }
    const render::SceneBatchBudget budget=optBaseline_
        ? render::SceneBatchBudget{}
        : render::SceneBatchBudget{65536u,32u*1024u*1024u,std::chrono::hours(1)};
    gl_.batch([&]{
        if (priorCanvas && priorCanvas->valid()) {
            scene_->adoptGpuCanvas(*priorCanvas);
            if (useFlatDraws) scene_->render(std::move(plan),budget,optBaseline_,render::SceneStart::retainedCanvas);
            else scene_->render(plan,budget,optBaseline_,render::SceneStart::retainedCanvas);
        } else {
            if (useFlatDraws) scene_->render(std::move(plan),budget,optBaseline_);
            else scene_->render(plan,budget,optBaseline_);
        }
    });
    std::optional<render::Image> reference;
    if (readReference) {
        reference=(*readReference)();
        if (reference->width!=width || reference->height!=height ||
                reference->pixels.size()!=std::size_t(width)*height)
            throw std::invalid_argument("Live scene reference image extent");
    }

    if (comparison && !compareComposition) {
        comparePixels(sample,scene_->read(),gl_.read(legacy),v);
    }

    render::GpuFrame result;
    std::optional<render::Image> composedImage;
    gl_.batch([&]{
        result=scene_->presentGpu();
        if (partial) {
            gl_.importGpu565(candidate_,result);
            if (reference) {
                gl_.update(combined_,0,0,*reference);
            } else {
                // The legacy presentation lease can already belong to the command consumer.
                gl_.restoreSurface(legacy,combined_);
            }
            gl_.copy(candidate_,combined_,{v.left,v.top,v.right,v.bottom},v.left,v.top);
            result=gl_.presentGpu(combined_);
        }
        if (comparison && compareComposition)
            composedImage=partial?gl_.read(combined_):scene_->read();
    });
    if (comparison && compareComposition) {
        const auto& composed=*composedImage;
        if (reference) comparePixels(sample,composed,*reference,v,true);
        else comparePixels(sample,composed,gl_.read(legacy),v,true);
        *comparison=sample;
        if (observer && (sample.different || sample.differentOutside))
            observer(plan,scene_->resources(),composed);
    }
    if (comparison)
        *comparison=std::move(sample);
    epoch_=planEpoch;
    world_=input.world;
    tick_=input.tick;
    return result;
}

LiveSceneComparison LiveSceneWorldPlayer::compare(const LiveSceneWorldInput& input,
        const render::Image& reference,const RasterObserver& rasterObserver) {
    const auto plan=prepare(input,bool(rasterObserver));
    LiveSceneComparison sample;
    if (input.reference) sample.queue=compareQueue(*scene_,plan,*input.reference);
    const render::SceneBatchBudget budget=optBaseline_
        ? render::SceneBatchBudget{}
        : render::SceneBatchBudget{65536u,32u*1024u*1024u,std::chrono::hours(1)};
    scene_->render(plan,budget,optBaseline_);
    const auto candidate=scene_->read();
    comparePixels(sample,candidate,reference,input.viewport);
    if (rasterObserver) rasterObserver(plan,scene_->resources(),candidate);
    epoch_=plan.epoch;
    world_=input.world;
    tick_=input.tick;
    return sample;
}

void LiveSceneWorldPlayer::retire() {
    if (scene_) {
        const auto cur=scene_->cacheStats();
        retiredCacheStats_.hits+=cur.hits;
        retiredCacheStats_.uploads+=cur.uploads;
        retiredCacheStats_.evictions+=cur.evictions;
    }
    scene_.reset();
    if (candidate_) gl_.destroy(std::exchange(candidate_,0));
    if (combined_) gl_.destroy(std::exchange(combined_,0));
    art_.clear();
    bindCache_.clear();
    artifactBindCache_.clear();
    liveTerrainBase_=nullptr;
    liveTerrain_[0].reset();
    liveTerrain_[1].reset();
    liveTerrainSaved_[0].clear();
    liveTerrainSaved_[1].clear();
    liveTerrainSlot_=0;
    hasCamera_=false;
    terrainPath_.clear();
    terrainBytes_.clear();
    lastPickSnapshot_.reset();
}
}
