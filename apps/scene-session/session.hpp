#pragma once
#include "../../reconstruction/rendering/ground_picking.hpp"
#include "../../reconstruction/rendering/sprite_visibility.hpp"
#include "../../reconstruction/rendering/terrain_traversal.hpp"
#include "../../renderer/scenes/scene_renderer.hpp"
#include "creature_cell_draw.hpp"
#include "entity_map.hpp"
#include "resource_manifest.hpp"
#include <unordered_set>
namespace mnm::scene {
enum class SceneMapInputKind { runtimeFrames, assetSequences };
struct SceneSessionLimits {
  std::size_t entities = 4096, draws = 16384;
  assets::ResourceLimits resources;
  SceneAnimationLimits animations;
  render::SceneLimits rendering;
};
struct SceneFrameOptions {
  std::vector<SceneIdentity> visualTicks;
  bool flatDrawsOnly = false;
};
enum class SceneParticleRngKind { none, fly, cure, subvert };
struct SceneTrailEntry {
  std::int32_t x1 = 0, y1 = 0, x2 = 0, y2 = 0;
  std::uint32_t frame = 0;
  std::int32_t shade = 0, palette = 0;
  assets::ResourceId resource{};
};
struct SceneFrameEntry {
  render::SceneDraw draw;
  std::int32_t key = 0, kind = 0, shade = 0;
  std::optional<SceneIdentity> actor;
  std::optional<std::size_t> cell;
  bool ordinaryTerrainBody = false;
  bool rasterize = true;
  std::optional<std::size_t> particleSlot{};
  SceneParticleRngKind particleRng = SceneParticleRngKind::none;
  std::optional<SceneTrailEntry> trail{};
  // Packed sprites sort and pass visibility once, then paint in frame order.
  std::vector<render::SceneDraw> continuations{};
  template<class Paint> void forEachRaster(Paint paint) const {
    if (!rasterize) return;
    paint(draw);
    if (draw.visible)
      for (const auto& next : continuations) paint(next);
  }
  template<class Paint> void forEachRasterMove(Paint paint) {
    if (!rasterize) return;
    const bool vis = draw.visible;
    paint(std::move(draw));
    if (vis)
      for (auto& next : continuations) paint(std::move(next));
  }
  using QueueRow = std::array<int, 4>;
  QueueRow queueRow() const {
    return {key, kind == 9 ? 0 : draw.anchorX, kind == 9 ? 0 : draw.anchorY, kind};
  }
};
struct ScenePickResult {
  std::optional<reconstruction::PickedGround> ground;
  std::int32_t groundDepth = 0;
  std::optional<SceneIdentity> actor;
  std::int32_t actorDepth = 0;
  std::optional<std::uint32_t> artifactSlot;
  std::int32_t artifactDepth = 0;
  reconstruction::WorldHitClass hoverKind = reconstruction::WorldHitClass::none;
  std::vector<std::uint32_t> boxSelectedActorSlots;
};
// Immutable, thread-safe picking snapshot built during SceneSession::compose.
// Evaluates terrain, artifacts, creatures, and native box-select in exact
// traversal order at arbitrary native viewport coordinates without OpenGL calls.
struct ScenePickSnapshot {
  struct MaskFrame {
    std::uint32_t width = 0, height = 0;
    std::int32_t originX = 0, originY = 0;
    std::vector<std::uint8_t> opaque;
    bool hit(std::int32_t anchorX, std::int32_t anchorY,
             std::int32_t pointX, std::int32_t pointY) const noexcept;
    bool overlapsRect(std::int32_t anchorX, std::int32_t anchorY,
                      std::int32_t left, std::int32_t top,
                      std::int32_t right, std::int32_t bottom) const noexcept;
  };
  struct MaskBank {
    std::uint64_t revision = 0;
    std::vector<MaskFrame> frames;
  };
  enum class EntryKind : std::uint8_t { terrain = 0, artifact = 1, creature = 2 };
  struct Entry {
    EntryKind kind = EntryKind::terrain;
    bool flag = false; // artifact: isFirstInCell; creature: eligible (living or Raise Dead)
    std::uint16_t bankIndex = 0;
    std::uint32_t visit = 0;
    std::uint32_t frame0 = 0, frame1 = 0, frame2 = 0;
    std::int32_t x = 0, y = 0, depth = 0;
    std::uint32_t a = 0, b = 0, c = 0; // terrain: col/row/layer; artifact: slot; creature: slot/gen/owner
  };
  std::uint64_t epoch = 0, serial = 0, worldGeneration = 0;
  std::uint32_t mapGeneration = 0, mapWidth = 0, mapHeight = 0, mapLayers = 0;
  std::uint32_t nonWaterCount = 0;
  std::int32_t depthFloor = 0;
  reconstruction::TerrainViewport viewport{};
  std::array<int, 2> surface{};
  std::vector<std::shared_ptr<const MaskBank>> maskBanks;
  std::vector<Entry> entries;
  ScenePickResult pick(int x, int y,
                       std::optional<reconstruction::TerrainViewport> boxRect = {},
                       int proxRadius = 15) const;
};
struct SceneFramePlan {
private:
  friend class SceneSession;
  std::weak_ptr<const int> owner_;
  reconstruction::TerrainCamera camera_;
  bool flatDrawsOnly_ = false;
  assets::ResourceId queueTerrainResource_{};
  std::vector<std::uint8_t> queueSlotIsTerrain_;
  std::size_t rasterizedDrawCount_ = 0;

public:
  std::uint64_t serial = 0, epoch = 0, mapRevision = 0;
  std::vector<SceneFrameEntry> queue;
  std::vector<render::SceneDraw> draws;
  // Optional GPU post-scene draws (e.g. spell VFX, in-world fog-of-war) submitted
  // after terrain/actors without affecting queue ordering or pickDraws.
  std::vector<render::SceneDraw> postDraws;
  std::vector<SceneFrameEntry::QueueRow> presortRows;
  std::map<assets::ResourceId, std::uint64_t> resources;
  std::vector<reconstruction::VisibilityOwner> owners;
  std::shared_ptr<const ScenePickSnapshot> pickSnapshot;
  bool hasFlatDraws() const noexcept { return flatDrawsOnly_; }
  std::size_t rasterizedDrawCount() const noexcept { return rasterizedDrawCount_; }
};
// Complete application rendering owner. Simulation supplies immutable semantic
// snapshots; preparing/presenting never steps a World or movement controller.
class SceneSession {
  struct Receiver {
    assets::ResourceId resource;
    std::uint64_t revision = 0;
    bool owned = false;
    std::uint32_t sourceSequence = 0;
    bool fallback = false;
    std::uint32_t fallbackSequence = 0;
  };
  struct State {
    std::optional<game::World> lights;
    std::map<SceneIdentity, game::Handle> lightSlots;
    std::map<AnimationReceiverId, Receiver> receivers;
    std::map<AnimationReceiverId, std::uint32_t> visualTicks;
    SceneVisualHistory visualHistory;
    std::shared_ptr<EntityLighting> lighting;
    std::uint64_t epoch = 0, revision = 0, serial = 0;
    reconstruction::TerrainCameraLifecycle camera;
    SceneMinimapView minimap;
    std::vector<SceneCreatureView> creatures;
    std::vector<SceneEffectView> effects;
    std::uint64_t completedSerial = 0;
    unsigned appliedView = 0;
    bool refreshViews = false;
    std::uint32_t tick = 0;
    explicit State(std::uint32_t capacity, bool useLights = true) {
      if (useLights) lights.emplace(capacity);
    }
    State(const State &other, bool copyLighting = true);
    State &operator=(State &&) = default;
  };
  struct PickDraw {
    assets::ResourceId resource;
    std::size_t frame;
    int x, y;
    std::optional<render::Rect> clip;
    std::optional<SceneIdentity> actor;
  };
  struct VisibilityBank {
    std::uint64_t revision = 0;
    std::vector<std::optional<reconstruction::SpriteVisibilityShape>> shapes;
    std::vector<std::uint32_t> identities;
  };
  std::map<assets::ResourceId, VisibilityBank> visibilityCache_;
  std::map<assets::ResourceId, std::shared_ptr<const ScenePickSnapshot::MaskBank>> pickMaskCache_;
  std::optional<reconstruction::SpriteVisibilityGrid> visibilityGrid_;
  const void* decodedCatalogPtr_ = nullptr;
  std::size_t decodedCatalogSize_ = 0;
  std::vector<reconstruction::TerrainDefinition> decodedTerrainDefs_;
  std::vector<PickDraw> displayedPickDraws_;
  bool displayedPickDrawsFromPlan_ = false;
  struct TerrainVisitsCacheKey {
    std::uint32_t width = 0, height = 0, layers = 0;
    std::uint64_t geometryRevision = 0;
    reconstruction::TerrainCamera camera{};
    reconstruction::TerrainViewport traversalViewport{};
    bool operator==(const TerrainVisitsCacheKey &o) const {
      return width == o.width && height == o.height && layers == o.layers &&
             geometryRevision == o.geometryRevision &&
             camera.view == o.camera.view && camera.span == o.camera.span &&
             camera.diagonal == o.camera.diagonal && camera.cutLevel == o.camera.cutLevel &&
             camera.mode == o.camera.mode && camera.column == o.camera.column &&
             camera.row == o.camera.row && camera.f11 == o.camera.f11 &&
             camera.f15 == o.camera.f15 && camera.f41 == o.camera.f41 &&
             camera.f45 == o.camera.f45 && camera.f49 == o.camera.f49 &&
             camera.f4d == o.camera.f4d && camera.f51 == o.camera.f51 &&
             camera.f55 == o.camera.f55 &&
             camera.wrapColumnPriority == o.camera.wrapColumnPriority &&
             camera.wrapRowPriority == o.camera.wrapRowPriority &&
             camera.specialLayer == o.camera.specialLayer &&
             traversalViewport.left == o.traversalViewport.left &&
             traversalViewport.top == o.traversalViewport.top &&
             traversalViewport.right == o.traversalViewport.right &&
             traversalViewport.bottom == o.traversalViewport.bottom;
    }
  };
  bool cachedTerrainVisitsValid_ = false;
  TerrainVisitsCacheKey cachedTerrainVisitsKey_{};
  std::vector<reconstruction::TerrainVisit> cachedTerrainVisits_;
  struct TerrainComposeCacheKey {
    std::uint64_t terrainContentRevision = 0;
    std::uint64_t terrainResourceRevision = 0;
    const void *catalogPtr = nullptr;
    std::size_t catalogSize = 0;
    std::uint64_t ownerMapRevision = 0;
    std::uint32_t width = 0, height = 0, layers = 0;
    reconstruction::TerrainCamera camera{};
    reconstruction::TerrainViewport traversalViewport{};
    render::Rect viewport{};
    unsigned terrainPlayer = 0;
    bool forceVisible = false;
    bool fogEnabled = false;
    bool mixedCellOrder = false;
    bool hasPublishedLight = false;
    const ScenePublishedLight *publishedLightPtr = nullptr;
    int lightQuantum = 0;
    int lightLayerRamp = 0;
    bool hasTerrainTint = false;
    std::array<double, 3> terrainTint{};
    bool usesBlue = false;
    bool operator==(const TerrainComposeCacheKey &o) const {
      return terrainContentRevision == o.terrainContentRevision &&
             terrainResourceRevision == o.terrainResourceRevision &&
             catalogPtr == o.catalogPtr && catalogSize == o.catalogSize &&
             ownerMapRevision == o.ownerMapRevision &&
             width == o.width && height == o.height && layers == o.layers &&
             camera.view == o.camera.view && camera.span == o.camera.span &&
             camera.diagonal == o.camera.diagonal && camera.cutLevel == o.camera.cutLevel &&
             camera.mode == o.camera.mode && camera.column == o.camera.column &&
             camera.row == o.camera.row && camera.f11 == o.camera.f11 &&
             camera.f15 == o.camera.f15 && camera.f41 == o.camera.f41 &&
             camera.f45 == o.camera.f45 && camera.f49 == o.camera.f49 &&
             camera.f4d == o.camera.f4d && camera.f51 == o.camera.f51 &&
             camera.f55 == o.camera.f55 &&
             camera.wrapColumnPriority == o.camera.wrapColumnPriority &&
             camera.wrapRowPriority == o.camera.wrapRowPriority &&
             camera.specialLayer == o.camera.specialLayer &&
             traversalViewport.left == o.traversalViewport.left &&
             traversalViewport.top == o.traversalViewport.top &&
             traversalViewport.right == o.traversalViewport.right &&
             traversalViewport.bottom == o.traversalViewport.bottom &&
             viewport.left == o.viewport.left && viewport.top == o.viewport.top &&
             viewport.right == o.viewport.right && viewport.bottom == o.viewport.bottom &&
             terrainPlayer == o.terrainPlayer && forceVisible == o.forceVisible &&
             fogEnabled == o.fogEnabled && mixedCellOrder == o.mixedCellOrder &&
             hasPublishedLight == o.hasPublishedLight &&
             publishedLightPtr == o.publishedLightPtr &&
             lightQuantum == o.lightQuantum && lightLayerRamp == o.lightLayerRamp &&
             hasTerrainTint == o.hasTerrainTint && terrainTint == o.terrainTint &&
             usesBlue == o.usesBlue;
    }
  };
  struct CachedWaterEntry {
    std::uint32_t waterIndex = 0;
    std::uint32_t skip = 0;
  };
  struct CachedTerrainEntry {
    static constexpr std::uint8_t kHasCell = 1u << 0;
    static constexpr std::uint8_t kOrdinaryBody = 1u << 1;
    static constexpr std::uint8_t kRasterize = 1u << 2;
    static constexpr std::uint8_t kHasViewport = 1u << 3;
    render::SharedColourTable colours{};
    std::size_t cell = 0;
    std::uint32_t frame = 0;
    std::int32_t anchorX = 0;
    std::int32_t anchorY = 0;
    std::int32_t key = 0;
    std::int32_t kind = 0;
    std::int32_t shade = 0;
    std::int32_t waterIndex = -1;
    std::uint8_t flags = 0;
  };
  bool cachedTerrainComposeValid_ = false;
  TerrainComposeCacheKey cachedTerrainComposeKey_{};
  std::uint32_t cachedTerrainWaterWavePhase_ = 0;
  std::weak_ptr<const ScenePublishedLight> cachedTerrainLightWeak_;
  std::weak_ptr<const assets::TerrainCatalog> cachedTerrainCatalogWeak_;
  std::vector<reconstruction::VisibilityOwner> cachedTerrainOwners_;
  std::vector<ScenePickSnapshot::Entry> cachedTerrainPickEntries_;
  std::uint32_t cachedTerrainNonWaterCount_ = 0;
  std::vector<CachedTerrainEntry> cachedTerrainEntries_;
  std::vector<std::array<int, 16>> cachedTerrainWaterRowOffsets_;
  std::vector<CachedWaterEntry> cachedTerrainWaterEntries_;
  std::vector<reconstruction::SpriteQueueEntry> cachedTerrainQueue_;
  std::vector<std::pair<std::uint32_t, reconstruction::SpriteQueueEntry>> cachedTerrainMixedBuckets_;
  std::vector<std::uint32_t> cachedTerrainBucketCounts_;
  std::vector<reconstruction::CompactSpriteVisibilityEntry> cachedTerrainVisMeta_;
  std::uint64_t cachedTerrainVisBankRevision_ = 0;
  std::size_t cachedTerrainDrawCount_ = 0;
  bool cachedTerrainHasRasterizedDraw_ = false;
  std::vector<const render::SceneDraw *> renderDrawPtrsScratch_;
  std::vector<std::uint32_t> cellOwnerIndex_;
  std::vector<std::uint32_t> cellArtifactIndex_;
  std::vector<reconstruction::TerrainVisit> visitsScratch_;
  std::vector<reconstruction::SpriteQueueEntry> queueScratch_;
  std::vector<reconstruction::SpriteQueueEntry> mixedScratch_;
  std::vector<std::pair<std::uint32_t, reconstruction::SpriteQueueEntry>> mixedBucketsScratch_;
  std::vector<std::uint32_t> bucketCountsScratch_;
  std::vector<std::optional<std::size_t>> ownersScratch_;
  std::vector<reconstruction::CompactSpriteVisibilityEntry> visibilityScratch_;
  std::vector<std::size_t> touchedOwnerCellsScratch_;
  std::vector<std::uint32_t> touchedArtifactCellsScratch_;
  std::unordered_set<std::uint64_t> activeTokensScratch_;
  std::unordered_set<std::uint64_t> activeSlotsScratch_;
  std::vector<render::SceneDraw> renderDrawsScratch_;
  std::vector<SceneFrameEntry> unsortedEntriesScratch_;
  std::vector<std::pair<assets::ResourceId, std::uint16_t>> pickBankIndicesScratch_;
  std::vector<ScenePickSnapshot::Entry> creaturePickEntriesScratch_;
  std::vector<SceneFrameEntry> reclaimedPlanQueue_;
  assets::ResourceId reclaimedPlanTerrainResource_{};
  std::vector<std::uint8_t> reclaimedPlanSlotIsTerrain_;
  std::vector<render::SceneDraw> reclaimedPlanDraws_;
  std::vector<reconstruction::VisibilityOwner> reclaimedPlanOwners_;
  assets::AssetStore store_;
  SceneManifest manifest_;
  SceneSessionLimits limits_;
  assets::ResourceManager resources_;
  SceneAnimationBindings animations_;
  ScenePaletteBindings palettes_;
  struct StatusLutKey {
    assets::ResourceId resource;
    std::uint64_t revision = 0;
    std::uint32_t paletteIndex = 0;
    std::uint8_t colorLut = 0;
    bool blueFx = false;
    std::int32_t lightAdjuster = 0;
    bool operator<(const StatusLutKey &o) const {
      if (!(resource == o.resource))
        return resource < o.resource;
      if (revision != o.revision)
        return revision < o.revision;
      if (paletteIndex != o.paletteIndex)
        return paletteIndex < o.paletteIndex;
      if (colorLut != o.colorLut)
        return colorLut < o.colorLut;
      if (blueFx != o.blueFx)
        return blueFx < o.blueFx;
      return lightAdjuster < o.lightAdjuster;
    }
  };
  std::map<StatusLutKey, render::SharedColourTable> statusLutCache_;
  std::map<assets::ResourceId, std::array<double,3>> boundBlueTint_;
  std::unique_ptr<EntityMap> map_;
  std::unique_ptr<const EntityMap> initialMap_;
  std::shared_ptr<const int> identity_ = std::make_shared<const int>(0);
  std::unique_ptr<render::SceneRenderer> renderer_;
  std::array<int, 2> canvasExtent_{};
  std::map<assets::ResourceId, std::uint64_t> paletteRevisions_;
  State state_;
  std::thread::id thread_;
  std::shared_ptr<const SceneSourceSnapshot> source_;
  struct StagedAnimation {
    SceneAnimationBindings value;
    explicit StagedAnimation(const SceneAnimationBindings &bindings)
        : value(bindings.stage()) {}
  };
  struct ComposeContext;
  SceneFramePlan compose(const SceneSourceSnapshot &, State &,
                         std::optional<StagedAnimation> &,
                         const EntityMap &, bool flatDrawsOnly = false);
  void renderDraws(const SceneFramePlan &, std::vector<render::SceneDraw> &&,
                   std::vector<PickDraw>, render::SceneBatchBudget,
                   render::SceneStart, std::vector<render::SceneDraw> &,
                   render::GpuFrame *presentOut = nullptr);
  void renderDrawsBorrowed(const SceneFramePlan &,
                           const std::vector<const render::SceneDraw *> &,
                           bool capturePickDraws,
                           render::SceneBatchBudget,
                           render::SceneStart,
                           render::GpuFrame *presentOut = nullptr);
  void checkThread() const;
  void validatePlan(const SceneFramePlan &) const;
  const assets::VisualResource &load(const assets::ResourceId &);

public:
  SceneSession(render::GlBlitter &, assets::AssetStore, SceneManifest,
               SceneSessionLimits = {},
               std::optional<assets::MapAsset> runtimeMap = {},
               SceneMapInputKind = SceneMapInputKind::runtimeFrames,
               std::optional<std::array<int, 2>> canvasExtent = {},
               std::shared_ptr<const assets::TerrainCatalog> runtimeCatalog = {});
  SceneSession(const SceneSession &) = delete;
  SceneSession &operator=(const SceneSession &) = delete;
  SceneFramePlan prepare(SceneSourceSnapshot, SceneFrameOptions = {});
  // Eagerly decode and build palette chains for visual resources during level load
  // so mid-mission scripted deployments do not stall gameplay ticks on first appearance.
  void prewarmResources(const std::vector<assets::ResourceId> &ids);
  static SceneCreatureBodyPlacement projectCreatureBody(
      const SceneCreatureBodyPose &, game::Point mapDimensions);
  SceneFramePlan recompose();
  void setCamera(reconstruction::TerrainCamera);
  void setTerrainDetailLevel(std::uint32_t level) {
    checkThread();
    manifest_.admission.player = std::clamp(level, 1u, 3u);
  }
  std::uint32_t terrainDetailLevel() const {
    checkThread();
    return manifest_.admission.player;
  }
  // Requests are consumed after a successful render, once per frame plan.
  // Simultaneous requests retain the recovered clockwise-first priority.
  void queueCameraTurn(reconstruction::CameraTurn);
  const reconstruction::TerrainCameraLifecycle &cameraLifecycle() const {
    return state_.camera;
  }
  const SceneMinimapView &minimap() const { return state_.minimap; }
  const reconstruction::TerrainCamera &camera() const {
    return state_.camera.camera;
  }
  const EntityMap &map() const { return *map_; }
  const EntityLighting &lighting() const { return *state_.lighting; }
  const assets::ResourceManager &resources() const { return resources_; }
  render::ResourceCacheStats cacheStats() const {
    checkThread();
    return renderer_->cacheStats();
  }
  render::ColourRectangleCacheStats colourCacheStats() const {
    checkThread();
    return renderer_->colourCacheStats();
  }
  void adoptGpuCanvas(const render::GpuFrame &);
  void render(const SceneFramePlan &, render::SceneBatchBudget = {},
              bool capturePickDraws = true,
              render::SceneStart = render::SceneStart::background);
  void render(SceneFramePlan &&, render::SceneBatchBudget = {},
              bool capturePickDraws = true,
              render::SceneStart = render::SceneStart::background);
  // Render plan (preserving plan.queue/postDraws/pickSnapshot for HUD overlays
  // and tests) and resolve GpuFrame inside the same GL context activation.
  render::GpuFrame renderAndPresentGpu(
      const SceneFramePlan &, render::SceneBatchBudget = {},
      bool capturePickDraws = true,
      render::SceneStart = render::SceneStart::background);
  // Return a retired plan's heap buffers (queue/draws/owners) for reuse on the
  // next prepare() without per-frame deallocation or string reallocation.
  void reclaimPlan(SceneFramePlan &&);
  reconstruction::GroundPickingResult pickGround(const SceneFramePlan &, int x, int y) const;
  ScenePickResult pickScene(const SceneFramePlan &, int x, int y,
                            std::optional<reconstruction::TerrainViewport> boxRect = {},
                            int proxRadius = 15) const;
  // Frontmost opaque copy draw in the current rendered frame. An opaque
  // non-creature draw can cover a creature. Effects with other composites
  // do not claim the pixel.
  std::optional<SceneIdentity> pickActor(const SceneFramePlan &, int x,
                                         int y) const;
  render::Image read();
  QImage present();
  render::GpuFrame presentGpu();
  SceneAnimationSnapshot animationSnapshot(SceneIdentity id,
                                           unsigned channel) const {
    checkThread();
    return animations_.snapshot({id.token(), channel});
  }
  void retire();
};
} // namespace mnm::scene
