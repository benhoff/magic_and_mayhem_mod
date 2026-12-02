#pragma once

#include "live_world_source.hpp"
#include "session.hpp"
#include "../world-scene/live_terrain_plan.hpp"
#include <stdexcept>

namespace mnm::scene {

enum class LiveSceneRefusalReason {
    publication, unsupportedVisual, missingProfile, footprint, profileLayers,
    ambiguousProfile, spriteCatalog, ambiguousSpriteCatalog, render, count
};

class LiveSceneRefusal : public std::invalid_argument {
public:
    LiveSceneRefusal(LiveSceneRefusalReason, const LiveSceneEntity&);
    LiveSceneRefusalReason reason;
    LiveSceneEntity entity;
};

const char* liveSceneRefusalName(LiveSceneRefusalReason);

struct LiveScenePixelComparison {
    std::uint64_t pixels=0, different=0;
};

// Owner-thread adapter. The resident producer retains its legacy frame until
// this candidate is complete. Only the World viewport is replaced.
class LiveSceneWorldPlayer {
public:
    LiveSceneWorldPlayer(render::GlBlitter&,assets::AssetStore,SceneManifest);
    ~LiveSceneWorldPlayer();
    render::GpuFrame draw(const LiveSceneWorldInput&,render::SurfaceId legacy,LiveScenePixelComparison* comparison=nullptr);
    LiveTerrainBodyPlan prepareTerrain(const LiveSceneWorldInput&);
    std::pair<const std::uint8_t*,std::size_t> terrainFrame(std::size_t frame) const;
    void retire();
private:
    using Fingerprint=std::array<std::uint32_t,2>;
    struct ArtRevision {std::uint32_t hash; std::vector<Fingerprint> frames;};
    const ArtRevision& fingerprints(const std::string&);
    bool prepareResources(const LiveSceneWorldInput&, bool terrainOnly);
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
