#include "live_world_player.hpp"
#include "../../protocols/include/mnm/live_scene_world_v1.h"
#include <algorithm>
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

template<class T,class E> T decoded(std::variant<T,E> result) {
    if (const auto* e=std::get_if<E>(&result)) throw std::invalid_argument(e->detail);
    return std::get<T>(std::move(result));
}
bool sameViewport(reconstruction::TerrainViewport a,reconstruction::TerrainViewport b) {
    return a.left==b.left && a.top==b.top && a.right==b.right && a.bottom==b.bottom;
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
    const auto pick=scene.pickGround(plan,reference.mouseX,reference.mouseY);
    result.plannedGround=pick.ground
        ? game::Point{int(pick.ground->column),int(pick.ground->row),int(pick.ground->layer)}
        : game::Point{-1,-1,-1};
    result.referenceGround=reference.ground;
    result.plannedDepth=pick.terrainDepth;
    result.referenceDepth=reference.groundDepth;
    result.groundMatches=result.plannedDepth==result.referenceDepth &&
        (pick.ground ? result.plannedGround==result.referenceGround : result.referenceGround.x==-1);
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
        for (int x=left;x<right;++x)
            different+=candidate.pixels[offset+x]!=reference.pixels[offset+x];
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
        if (!binding)
            throw LiveSceneRefusal(LiveSceneRefusalReason::spriteCatalog,entity);
        SceneLayerSource layer{};
        layer.channel=isCreature?0u:3u;
        layer.animation.resource=binding->id;
        layer.animation.fixedFrame=entity.frame;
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
        scene_=std::make_unique<SceneSession>(gl_,store_,std::move(manifest),SceneSessionLimits{},
            std::move(base),SceneMapInputKind::runtimeFrames,input.surface,catalog);
        map_=terrain.generation;
        terrainArt_=input.terrainArt;
        surface_=input.surface;
        viewport_=input.viewport;
        epoch_=1;
    }

    if (scene_->resources().resident(profile_.terrain).frameCount()!=input.terrainFrames)
        throw std::invalid_argument("Live scene terrain frame count differs from the original bag");
    return rebind;
}

SceneFramePlan LiveSceneWorldPlayer::prepare(const LiveSceneWorldInput& input) {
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
    source.terrain=raw;
    source.terrainCatalog={input.terrain,&input.terrain->catalog};
    for (const auto& edit:input.edits) {
        auto& cell=source.terrain->cells.at(edit.cell);
        cell.definition=std::uint16_t(edit.definition);
        cell.flags8=std::uint16_t(edit.flags);
        cell.flags10=std::uint16_t(edit.flags>>16);
        if (edit.occupant) cell.references[1]=*edit.occupant;
    }
    source.terrainPlayer=input.player;
    source.publishedLight=input.light;
    source.creatureCells=input.creatureCells;
    source.artifactLightThreshold=input.artifactLightThreshold;
    for (const auto& item:input.artifacts) {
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
        auto pose=item.pose;
        pose.resource=binding->id;
        source.artifacts.push_back(std::move(pose));
    }
    source.particles=input.particles;
    source.mixedCellOrder=input.mixedCellOrder;
    source.shadowClipLayer=input.shadowClipLayer;
    source.terrainTint=input.terrainTint;
    source.effectBlendEnabled=input.effectBlendEnabled;
    if (source.particles && source.particles->flies.frames) {
        const auto binding=std::find_if(profile_.assets.begin(),profile_.assets.end(),
            [](const auto& asset) {return asset.id==flyParticles;});
        if (binding==profile_.assets.end() || binding->recipe.format!=assets::ResourceImageFormat::sprite)
            throw std::invalid_argument("Live scene fly particle binding");
        auto& flies=source.particles->flies;
        const auto& art=fingerprints(binding->recipe.image);
        if (art.hash!=flies.art || art.frames.size()!=flies.frames)
            throw std::invalid_argument("Live scene fly particle art differs from the original bag");
        flies.resource=flyParticles;
        source.specialCatalog.push_back(flyParticles);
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
        entity.effectCellOrder=entry.effectCellOrder;
        entity.effectDraw=entry.effectDraw;
        if (entry.effectDraw) entity.projectEffectFromCell=true;
        if (entry.display==LiveSceneDisplay::frame) {
            auto layer=bind(entry);
            if (entry.effectDraw) {
                const auto kind=entry.effectDraw->kind;
                switch (kind) {
                    case 0:
                    case 2:
                    case 31: layer.composite.mode=render::CompositeMode::copy; break;
                    case 3: layer.composite.mode=render::CompositeMode::quarterSource; break;
                    case 4: layer.composite.mode=render::CompositeMode::half; break;
                    case 5: layer.composite.mode=render::CompositeMode::quarterDestination; break;
                    default:
                        throw LiveSceneRefusal(LiveSceneRefusalReason::unsupportedVisual,entry);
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
    scene_->setCamera(input.camera);
    return scene_->prepare(std::move(source));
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
        LiveSceneComparison* comparison,bool compareComposition) {
    return draw(input,legacy,nullptr,comparison,compareComposition);
}

render::GpuFrame LiveSceneWorldPlayer::drawScene(const LiveSceneWorldInput& input) {
    const auto plan=prepare(input);
    scene_->render(plan);
    auto result=scene_->presentGpu();
    epoch_=plan.epoch;
    world_=input.world;
    tick_=input.tick;
    return result;
}

render::GpuFrame LiveSceneWorldPlayer::drawComposed(const LiveSceneWorldInput& input,
        const ReferenceReader& readReference,LiveSceneComparison& comparison) {
    return draw(input,0,&readReference,&comparison,true);
}

render::GpuFrame LiveSceneWorldPlayer::draw(const LiveSceneWorldInput& input,render::SurfaceId legacy,
        const ReferenceReader* readReference,LiveSceneComparison* comparison,bool compareComposition) {
    const auto [width,height]=input.surface;
    if (!readReference && (!legacy || gl_.dimensions(legacy)!=QSize(width,height)))
        throw std::invalid_argument("Live scene completed World destination");
    const auto& v=input.viewport;
    const bool partial=v.left!=0 || v.top!=0 || v.right!=width || v.bottom!=height;
    const auto plan=prepare(input);
    LiveSceneComparison sample;
    if (comparison && input.reference)
        sample.queue=compareQueue(*scene_,plan,*input.reference);
    if (partial && !candidate_) {
        candidate_=gl_.allocate(width,height,{16,{0xf800,0x07e0,0x001f}});
        combined_=gl_.allocate(width,height,{16,{0xf800,0x07e0,0x001f}});
    }
    scene_->render(plan);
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

    auto result=scene_->presentGpu();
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
    if (comparison && compareComposition) {
        const auto composed=partial?gl_.read(combined_):scene_->read();
        if (reference) comparePixels(sample,composed,*reference,v,true);
        else comparePixels(sample,composed,gl_.read(legacy),v,true);
    }
    if (comparison)
        *comparison=std::move(sample);
    epoch_=plan.epoch;
    world_=input.world;
    tick_=input.tick;
    return result;
}

LiveSceneComparison LiveSceneWorldPlayer::compare(const LiveSceneWorldInput& input,
        const render::Image& reference,const RasterObserver& rasterObserver) {
    const auto plan=prepare(input);
    LiveSceneComparison sample;
    if (input.reference) sample.queue=compareQueue(*scene_,plan,*input.reference);
    scene_->render(plan);
    const auto candidate=scene_->read();
    comparePixels(sample,candidate,reference,input.viewport);
    if (rasterObserver) rasterObserver(plan,scene_->resources(),candidate);
    epoch_=plan.epoch;
    world_=input.world;
    tick_=input.tick;
    return sample;
}

void LiveSceneWorldPlayer::retire() {
    scene_.reset();
    if (candidate_) gl_.destroy(std::exchange(candidate_,0));
    if (combined_) gl_.destroy(std::exchange(combined_,0));
    art_.clear();
    terrainBytes_.clear();
}
}
