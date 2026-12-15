#pragma once

#include "source_snapshot.hpp"
#include "../world-scene/live_terrain_cache.hpp"
#include <memory>

namespace mnm::scene {

enum class LiveSceneDisplay { frame, absent, unsupported };

struct LiveSceneEntity {
    SceneIdentity identity;
    std::uint32_t type, health;
    int owner;
    game::Point cell, fine;
    unsigned width;
    std::uint32_t frame, bytes, hash, art, frames;
    reconstruction::AnimationOffset offset;
    LiveSceneDisplay display;
    std::optional<SceneCreatureDrawState> creatureDraw{};
    std::optional<std::uint32_t> effectCellOrder{};
    std::optional<SceneEffectDrawState> effectDraw{};
};

struct LiveSceneQueueWitness {
    using Row=std::array<int,4>;
    std::vector<Row> rows;
    int mouseX, mouseY;
    game::Point ground;
    int groundDepth;
    std::optional<std::vector<Row>> presort{};
};

struct LiveSceneWorldInput {
    std::uint64_t world;
    bool committedTerrainOnly=false, creaturePublication=false, terrainDeltaPublication=false;
    bool mixedCellOrder=false;
    std::optional<unsigned> shadowClipLayer;
    std::optional<std::array<double,3>> terrainTint;
    bool effectBlendEnabled=true;
    std::optional<bool> runVisibility;
    unsigned clipPadX=0, clipPadY=0;
    bool highRes=true;
    std::optional<reconstruction::TerrainViewport> boxSelectRect;
    std::uint32_t tick, terrainFrames, terrainArt;
    std::size_t wireBytes=0;
    std::shared_ptr<const LiveTerrain> terrain;
    std::vector<LiveSceneEntity> entities;
    struct CreatureBody {
        std::uint32_t sequence, family, frame, kind;
        SceneCreatureBodyPose pose;
        SceneCreatureBodyPlacement reference;
        std::array<std::uint32_t,2> rasterDelta;
        bool terrainTie;
    };
    std::vector<CreatureBody> creatureBodies;
    std::array<int,2> surface;
    reconstruction::TerrainViewport viewport, traversalViewport;
    reconstruction::TerrainCamera camera;
    unsigned player;
    ScenePublishedLight light;
    struct Edit {
        std::uint32_t cell, definition, flags;
        std::optional<std::uint16_t> occupant{};
    };
    std::vector<Edit> edits;
    std::optional<SceneCreatureCells> creatureCells;
    std::optional<SceneParticles> particles;
    std::optional<SceneTrails> trails;
    struct Artifact {
        SceneArtifact pose;
        std::uint32_t bytes, hash, art, frames;
    };
    std::vector<Artifact> artifacts;
    struct CreatureOverlay {
        std::uint32_t slot, art, frames, frame, bytes, hash;
        std::int32_t offsetX, offsetY, priorityDelta;
        int kind;
        bool noWrap, afterOwner, emitShadow;
    };
    std::vector<CreatureOverlay> creatureOverlays;
    int artifactLightThreshold = -129;
    std::optional<LiveSceneQueueWitness> reference;
};

class LiveSceneWorldSource {
public:
    LiveSceneWorldSource(const std::string& path,std::uint64_t session,
                         bool shadow=false,bool cellCreatures=false,bool ownerIcons=false,
                         bool particles=false,bool mixed=false,bool shadowClip=false,bool forestPresent=false);
    ~LiveSceneWorldSource();
    // The V5 source owner takes this lease before acknowledging the World.
    std::shared_ptr<const LiveSceneWorldInput> capture(std::uint64_t world);
    bool mapRetired(std::uint32_t generation) const;
private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

LiveSceneWorldInput decodeLiveSceneWorld(const assets::Bytes&,std::uint64_t session,
    std::uint64_t world,std::shared_ptr<const LiveTerrain>,std::vector<std::int8_t> light);

// Compute wider span, diagonal, and traversalViewport natively from the target
// viewport dimensions (clamped safely to map bounds), allowing wide/4K rendering
// without black borders outside PE32's 640x480/800x600 traversal window.
void expandLiveSceneCameraWindow(LiveSceneWorldInput& input,
    std::array<int,2> targetSurface,
    std::optional<reconstruction::TerrainViewport> targetViewport={});
}
