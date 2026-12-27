#pragma once
#include "session.hpp"
#include "../../reconstruction/rendering/kind8_random.hpp"
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace mnm::scene {
namespace detail {

inline std::uint32_t capacity(std::size_t n) {
  if (!n || n > 65535)
    throw std::invalid_argument("Scene entity capacity");
  return std::uint32_t(n);
}

inline int narrow(std::int64_t n) {
  if (n < std::numeric_limits<int>::min() ||
      n > std::numeric_limits<int>::max())
    throw std::out_of_range("Scene projection arithmetic");
  return int(n);
}

inline const assets::AnimationRecord &record(const assets::VisualResource &resource,
                                             const SceneAnimationSnapshot &pose) {
  const auto &a = *resource.animation;
  if (std::uint64_t(pose.sequence) + 1 >= a.starts.size() ||
      !pose.state.forward.displayedRecord)
    throw std::invalid_argument("Scene ANI display record");
  auto at = std::uint64_t(a.starts[pose.sequence]) +
            *pose.state.forward.displayedRecord;
  if (at >= a.starts[pose.sequence + 1] || at >= a.records.size() ||
      a.records[at].opcode != 0)
    throw std::out_of_range("Scene displayed ANI bounds");
  return a.records[at];
}

inline bool sameId(const assets::ResourceId &a, const assets::ResourceId &b) {
  return a == b;
}

inline bool usesBlueTerrainPalette(const SceneManifest &manifest) {
  const auto count = manifest.shading.count;
  return manifest.blueTerrainPalette && count >= 2 && count <= 256 &&
         (count & (count - 1)) == 0;
}

inline const std::array<int, 16> &waterWaveTable() {
  // Exact Chaos.exe 0x57dbd0 x87-truncated table at 0x656640[16]
  // (confirmed in research/runtime/raster-displacement-physical-boundary.md;
  // avoids host libm rounding index 4 -> 16 or index 12 -> 0 on ARM64).
  static constexpr std::array<int, 16> table = {
      8, 11, 13, 15, 15, 15, 13, 11, 8, 5, 3, 1, 1, 1, 3, 5};
  return table;
}

inline const std::array<int, 6> &shimmerWaveTable() {
  static const auto table = [] {
    std::array<int, 6> t{};
    for (int i = 0; i < 6; ++i)
      t[std::size_t(i)] = 3 + int(3.0 * std::sin(i * 0x1.921fb52713c02p-2));
    return t;
  }();
  return table;
}

bool clipTrail3D(std::int32_t &x0, std::int32_t &y0, std::int32_t &z0,
                 std::int32_t &x1, std::int32_t &y1, std::int32_t &z1,
                 std::int32_t xmin, std::int32_t xmax, std::int32_t ymin,
                 std::int32_t ymax, std::int32_t zmin, std::int32_t zmax);

bool clipTrail2D(std::int32_t &x0, std::int32_t &y0,
                 std::int32_t &x1, std::int32_t &y1,
                 std::int32_t left, std::int32_t top,
                 std::int32_t right, std::int32_t bottom);

} // namespace detail

struct SceneSession::ComposeContext {
  enum CellPhase { terrainPhase, effectPhase, artifactPhase, creaturePhase, phaseCount };

  SceneSession &session;
  const SceneSourceSnapshot &source;
  SceneSession::State &state;
  std::optional<SceneSession::StagedAnimation> &stagedAnimation;
  const EntityMap &owner;
  const assets::MapAsset &map;
  const assets::TerrainCatalog &catalog;
  const ScenePublishedLight *published = nullptr;
  const reconstruction::TerrainCamera &camera;
  render::Rect viewport;
  SceneFramePlan plan;

  std::vector<SceneFrameEntry> &entries;
  std::vector<reconstruction::SpriteQueueEntry> &queue;
  std::vector<std::pair<std::uint32_t, reconstruction::SpriteQueueEntry>> &mixedBuckets;
  std::vector<std::uint32_t> &bucketCounts;
  std::vector<std::optional<std::size_t>> &owners;
  const std::vector<reconstruction::TerrainVisit> *visitsPtr = nullptr;
  std::vector<std::pair<assets::ResourceId, std::uint16_t>> &pickBankIndices;
  std::vector<ScenePickSnapshot::Entry> &creaturePickEntries;

  const std::vector<CachedTerrainEntry> *cachedTerrainEntriesPtr = nullptr;
  const std::vector<std::array<int, 16>> *cachedTerrainWaterRowOffsetsPtr = nullptr;
  const std::vector<reconstruction::CompactSpriteVisibilityEntry> *cachedTerrainVisMetaPtr = nullptr;
  std::size_t cachedTerrainCount = 0;

  const std::vector<reconstruction::TerrainVisit> &visits() const { return *visitsPtr; }

  std::optional<std::uint32_t> activeBucket;
  std::size_t drawCount = 0;
  std::optional<assets::ResourceId> lastResourceId;
  std::uint64_t lastResourceRevision = 0;
  std::optional<assets::ResourceId> lastLoadedResId;
  const assets::VisualResource *lastLoadedResPtr = nullptr;
  std::optional<assets::ResourceId> lastPalResId;
  ScenePaletteBindings::Resolved lastPalResolved{};
  const assets::VisualResource &loadCached(const assets::ResourceId &id);
  ScenePaletteBindings::Resolved resolvePaletteCached(const assets::ResourceId &id);
  std::shared_ptr<ScenePickSnapshot> pickSnapshot;
  std::optional<reconstruction::Kind8Random> particleRandom;
  std::vector<SceneVerticalBarDraw> verticalBars;

  ComposeContext(SceneSession &sessionIn,
                 const SceneSourceSnapshot &sourceIn,
                 SceneSession::State &stateIn,
                 std::optional<SceneSession::StagedAnimation> &stagedAnimationIn,
                 const EntityMap &ownerIn,
                 const assets::MapAsset &mapIn,
                 const assets::TerrainCatalog &catalogIn,
                 const ScenePublishedLight *publishedIn);
  ~ComposeContext();

  SceneAnimationBindings &ensureAnimation();
  void initPlan();
  const VisibilityBank &resolveVisibilityBank(const assets::ResourceId &id);
  int lightAt(unsigned x, unsigned y, unsigned z) const;
  std::optional<render::Rect> clampClip(render::Rect r) const;
  std::size_t defaultPaletteOrdinal() const;
  std::size_t resolvePaletteOrdinal(const assets::ResourceId &id,
                                    unsigned paletteIndex, int shade) const;
  void add(SceneFrameEntry entry, std::optional<std::size_t> ownerIndex);
  std::uint16_t resolvePickBank(const assets::ResourceId &id);
  bool ensureRefreshedBlue(const assets::ResourceId &id);
  void appendPrinterPasses(std::vector<render::SceneDraw> &out,
                           const assets::ResourceId &resourceId,
                           std::size_t frame, int x, int y,
                           int kind, int shade, unsigned paletteIndex,
                           render::Rect clip, bool isCreature,
                           bool useBlueTerrain);

  void refreshCameraViews();
  void composeTerrainAndArtifacts();
  void composeCreatureCells();
  void composeEntitiesAndEffects();
  void composeParticlesAndTrails();
  void finalizeVisibilityAndPlan(bool flatDrawsOnly);
};

} // namespace mnm::scene
