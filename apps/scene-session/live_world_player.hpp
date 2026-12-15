#pragma once

#include "live_world_source.hpp"
#include "session.hpp"
#include "../world-scene/live_terrain_plan.hpp"
#include <stdexcept>
#include <unordered_map>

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
    std::optional<SceneIdentity> plannedActor;
    int plannedActorDepth=0;
    std::optional<std::uint32_t> plannedArtifact;
    int plannedArtifactDepth=0;
    reconstruction::WorldHitClass plannedHoverKind=reconstruction::WorldHitClass::none;
};

struct LiveSceneDiffPixel {
    int x=0, y=0;
    std::uint32_t candidate=0, reference=0;
    int minX=0, minY=0, maxX=0, maxY=0;
};

struct LiveSceneComparison {
    std::uint64_t pixels=0, different=0;
    std::uint64_t outsidePixels=0, differentOutside=0;
    std::optional<LiveSceneDiffPixel> firstDiff;
    std::optional<LiveSceneQueueComparison> queue;
};

struct LiveSceneDrawProfile {
    bool optimized=true;
    std::uint64_t frames=0;
    double prepareMs=0.0, renderMs=0.0, presentMs=0.0;
    render::ResourceCacheStats cache{};
};

struct LiveSceneHostPickOverride {
    bool active=false;
    std::optional<std::uint32_t> hoverActorSlot;
    std::optional<std::uint32_t> hoverArtifactSlot;
    std::optional<reconstruction::TerrainViewport> boxSelectRect;
};

// Owner-thread adapter. The resident producer retains its legacy frame until
// this candidate is complete. Only the World viewport is replaced.
class LiveSceneWorldPlayer {
public:
    LiveSceneWorldPlayer(render::GlBlitter&,assets::AssetStore,SceneManifest);
    ~LiveSceneWorldPlayer();
    // Optional native target surface/viewport override for wide or 4K/HiDPI rendering.
    // Ignored during shadow-witness comparison runs.
    void setTargetViewport(std::optional<std::array<int,2>> surface,
                           std::optional<reconstruction::TerrainViewport> viewport={});
    render::GpuFrame draw(const LiveSceneWorldInput&,render::SurfaceId legacy,
                          LiveSceneComparison* comparison=nullptr,bool compareComposition=false,
                          const render::GpuFrame* priorCanvas=nullptr);
    render::GpuFrame drawScene(const LiveSceneWorldInput&,const render::GpuFrame* priorCanvas=nullptr,
                               const LiveSceneHostPickOverride* hostPick=nullptr);
    std::shared_ptr<const ScenePickSnapshot> lastPickSnapshot() const {return lastPickSnapshot_;}
    std::optional<ScenePickResult> pickScene(int x,int y,
        std::optional<reconstruction::TerrainViewport> boxRect={}) const;
    LiveSceneDrawProfile drawProfile() const;
    using ReferenceReader = std::function<render::Image()>;
    using RasterObserver = std::function<void(const SceneFramePlan&, const assets::ResourceManager&,
                                               const render::Image&)>;
    render::GpuFrame drawComposed(const LiveSceneWorldInput&,const ReferenceReader&,
                                  LiveSceneComparison&,const RasterObserver& observer={},
                                  const render::GpuFrame* priorCanvas=nullptr);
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
                          const ReferenceReader*,LiveSceneComparison*,bool,
                          const RasterObserver& observer={},
                          const render::GpuFrame* priorCanvas=nullptr);
    SceneFramePlan prepare(const LiveSceneWorldInput&, bool capturePresort=false,
                           bool flatDrawsOnly=false,
                           const LiveSceneHostPickOverride* hostPick=nullptr);
    SceneLayerSource bind(const LiveSceneEntity&);
    struct BindKey {
        std::uint8_t family=0, width=0, flags=0;
        std::int32_t owner=0;
        std::uint32_t type=0, art=0, frames=0, frame=0, bytes=0, hash=0;
        bool operator==(const BindKey& o) const noexcept {
            return family==o.family && width==o.width && flags==o.flags &&
                owner==o.owner && type==o.type && art==o.art && frames==o.frames &&
                frame==o.frame && bytes==o.bytes && hash==o.hash;
        }
    };
    struct BindKeyHash {
        std::size_t operator()(const BindKey& k) const noexcept {
            std::size_t h=2166136261u;
            const auto mix=[&](std::uint64_t v){h=(h^std::size_t(v))*16777619u;};
            mix((std::uint64_t(k.family)<<16)|(std::uint64_t(k.width)<<8)|k.flags);
            mix(std::uint32_t(k.owner));
            mix(k.type); mix(k.art); mix(k.frames); mix(k.frame); mix(k.bytes); mix(k.hash);
            return h;
        }
    };
    struct ArtifactBindKey {
        std::uint32_t art=0, frames=0, frame=0, bytes=0, hash=0;
        bool operator==(const ArtifactBindKey& o) const noexcept {
            return art==o.art && frames==o.frames && frame==o.frame &&
                bytes==o.bytes && hash==o.hash;
        }
    };
    struct ArtifactBindKeyHash {
        std::size_t operator()(const ArtifactBindKey& k) const noexcept {
            std::size_t h=2166136261u;
            const auto mix=[&](std::uint32_t v){h=(h^v)*16777619u;};
            mix(k.art); mix(k.frames); mix(k.frame); mix(k.bytes); mix(k.hash);
            return h;
        }
    };
    struct SavedTerrainCell {
        std::uint32_t cell=0;
        assets::MapCell previous{};
    };
    render::GlBlitter& gl_;
    assets::AssetStore store_;
    SceneManifest profile_;
    bool optBaseline_=false;
    std::map<std::string,ArtRevision> art_;
    std::unordered_map<BindKey,SceneLayerSource,BindKeyHash> bindCache_;
    std::unordered_map<ArtifactBindKey,assets::ResourceId,ArtifactBindKeyHash> artifactBindCache_;
    std::string terrainPath_;
    std::unique_ptr<SceneSession> scene_;
    assets::Bytes terrainBytes_;
    const assets::MapAsset* liveTerrainBase_=nullptr;
    std::array<std::shared_ptr<assets::MapAsset>,2> liveTerrain_;
    std::array<std::vector<SavedTerrainCell>,2> liveTerrainSaved_;
    std::size_t liveTerrainSlot_=0;
    render::SurfaceId candidate_=0, combined_=0;
    std::uint32_t map_=0, tick_=0, terrainArt_=0;
    std::uint64_t epoch_=0, world_=0;
    std::array<int,2> surface_{};
    reconstruction::TerrainViewport viewport_;
    std::optional<std::array<int,2>> targetSurface_;
    std::optional<reconstruction::TerrainViewport> targetViewport_;
    reconstruction::TerrainCamera lastCamera_{};
    bool hasCamera_=false;
    LiveSceneDrawProfile drawProfile_{};
    render::ResourceCacheStats retiredCacheStats_{};
    std::shared_ptr<const ScenePickSnapshot> lastPickSnapshot_;
};
}
