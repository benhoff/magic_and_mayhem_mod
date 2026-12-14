#pragma once

#include "live_world_source.hpp"
#include "session.hpp"
#include "../world-scene/live_terrain_plan.hpp"
#include <stdexcept>

namespace mnm::scene {

enum class LiveSceneRefusalReason {
    publication, unsupportedVisual, missingProfile, footprint, profileLayers,
    ambiguousProfile, spriteCatalog, ambiguousSpriteCatalog, render, forestScope, pixelMismatch, count
};

class LiveSceneRefusal : public std::invalid_argument {
public:
    LiveSceneRefusal(LiveSceneRefusalReason, const LiveSceneEntity&);
    LiveSceneRefusalReason reason;
    LiveSceneEntity entity;
};

const char* liveSceneRefusalName(LiveSceneRefusalReason);

struct LiveSceneQueueKindComparison {
    std::size_t plannedRows=0, referenceRows=0;
    std::size_t matchingPlacements=0, matchingRows=0;
    std::size_t matchingOrdinals=0, matchingKindOrdinals=0;
};

std::map<int,LiveSceneQueueKindComparison> compareLiveSceneQueueMembership(
    const std::vector<LiveSceneQueueWitness::Row>& planned,
    const std::vector<LiveSceneQueueWitness::Row>& reference);

struct LiveSceneQueueComparison {
    std::size_t plannedRows=0, referenceRows=0, differingRows=0;
    std::size_t plannedHidden=0, referenceHidden=0;
    std::size_t referenceTies=0, differingTieRows=0;
    std::size_t terrainRows=0, creatureRows=0, effectRows=0, ownerIconRows=0;
    std::optional<std::size_t> firstDifference;
    std::optional<LiveSceneQueueWitness::Row> plannedRow, referenceRow;
    struct Presort {
        std::size_t plannedRows=0, referenceRows=0, differingRows=0;
        std::optional<std::size_t> firstDifference;
        std::optional<LiveSceneQueueWitness::Row> plannedRow, referenceRow;
    };
    std::optional<Presort> presort;
    std::map<int,LiveSceneQueueKindComparison> membership;
    game::Point plannedGround, referenceGround;
    int plannedDepth=0, referenceDepth=0;
    bool groundMatches=false;
};

struct LiveSceneComparison {
    std::uint64_t pixels=0, different=0;
    std::uint64_t outsidePixels=0, differentOutside=0;
    std::optional<LiveSceneQueueComparison> queue;
};

// Owner-thread adapter. The resident producer retains its legacy frame until
// this candidate is complete. Only the World viewport is replaced.
class LiveSceneWorldPlayer {
public:
    LiveSceneWorldPlayer(render::GlBlitter&,assets::AssetStore,SceneManifest);
    ~LiveSceneWorldPlayer();
    render::GpuFrame draw(const LiveSceneWorldInput&,render::SurfaceId legacy,
                          LiveSceneComparison* comparison=nullptr,bool compareComposition=false);
    render::GpuFrame drawScene(const LiveSceneWorldInput&);
    using ReferenceReader = std::function<render::Image()>;
    render::GpuFrame drawComposed(const LiveSceneWorldInput&,const ReferenceReader&,
                                  LiveSceneComparison&);
    using RasterObserver = std::function<void(const SceneFramePlan&, const assets::ResourceManager&,
                                               const render::Image&)>;
    LiveSceneComparison compare(const LiveSceneWorldInput&,const render::Image& reference,
                                const RasterObserver& rasterObserver={});
    LiveTerrainBodyPlan prepareTerrain(const LiveSceneWorldInput&);
    std::pair<const std::uint8_t*,std::size_t> terrainFrame(std::size_t frame) const;
    void retire();
private:
    using Fingerprint=std::array<std::uint32_t,2>;
    struct ArtRevision {std::uint32_t hash; std::vector<Fingerprint> frames;};
    const ArtRevision& fingerprints(const std::string&);
    bool prepareResources(const LiveSceneWorldInput&, bool terrainOnly);
    render::GpuFrame draw(const LiveSceneWorldInput&,render::SurfaceId,
                          const ReferenceReader*,LiveSceneComparison*,bool);
    SceneFramePlan prepare(const LiveSceneWorldInput&);
    SceneLayerSource bind(const LiveSceneEntity&);
    render::GlBlitter& gl_;
    assets::AssetStore store_;
    SceneManifest profile_;
    std::map<std::string,ArtRevision> art_;
    std::unique_ptr<SceneSession> scene_;
    assets::Bytes terrainBytes_;
    render::SurfaceId candidate_=0, combined_=0;
    std::uint32_t map_=0, tick_=0, terrainArt_=0;
    std::uint64_t epoch_=0, world_=0;
    std::array<int,2> surface_{};
    reconstruction::TerrainViewport viewport_;
};
}
