#pragma once
#include "../../protocols/include/mnm/world_continuous_v7.h"
#include <QFile>
#include "canvas_producers.hpp"
#include <array>
#include <atomic>
#include <cstdint>
#include <vector>
namespace mnm::legacy {
class WorldContinuousChannel final {
public:
  struct Block {
    std::uint64_t generation;
    std::vector<std::uint8_t> source, request;
    std::uint64_t sourceOrdinal=0;
  };
  static void create(const QString &, std::uint64_t nonce,
                     std::uint64_t target, bool resident = false, bool snapshot = false, bool prefixes = false);
  explicit WorldContinuousChannel(const QString &, bool replyWake = false, bool terrainSources = true,
                                  const QString &bodyAssets = {});
  // Offline decoder for a paired, bounded resident reference capture.
  struct ReferenceCapture { QString path; std::uint64_t nonce; };
  explicit WorldContinuousChannel(const ReferenceCapture&);
  qint64 saveReferenceCapture(const QString& path) const;
  bool referenceCaptureSupported() const { return !terrainMap_ || (terrainCells_ && !terrainDraws_); }
  ~WorldContinuousChannel();
  WorldContinuousChannel(const WorldContinuousChannel &) = delete;
  bool resident() const { return resident_; }
  bool snapshot() const { return snapshot_; }
  bool prefixes() const { return prefixes_; }
  bool pollSource(Block &);
  void acknowledgeSource(const Block &);
  bool cancelled() const;
  bool finished() const;
  std::uint64_t target() const;
  std::uint64_t nonce() const;
  void cancel();
  bool poll(Block &);
  CanvasProducerStream decode(const Block&, bool optimized = false, unsigned recordHint = 0);
  std::size_t terrainCacheEntries() const { return terrainEntries_.size(); }
  std::size_t terrainCacheHits() const { return terrainCacheHits_; }
  std::uint64_t directTerrainDraws() const {
    return directTerrainDraws_.load(std::memory_order_relaxed);
  }
  std::uint64_t plannedTerrainWorlds() const {
    return plannedTerrainWorlds_.load(std::memory_order_relaxed);
  }
  std::uint64_t oneWayTerrainDraws() const {
    return oneWayTerrainDraws_.load(std::memory_order_relaxed);
  }
  std::uint64_t directTerrainBlackDraws() const { return directTerrainBlackDraws_.load(std::memory_order_relaxed); }
  std::uint64_t directTerrainClippedDraws() const { return directTerrainClippedDraws_.load(std::memory_order_relaxed); }
  std::uint64_t directTerrainBlueRefreshDraws() const {
    return directTerrainBlueRefreshDraws_.load(std::memory_order_relaxed);
  }
  std::uint64_t terrainRuns() const { return terrainRuns_.load(std::memory_order_relaxed); }
  std::uint64_t terrainRunDraws() const { return terrainRunDraws_.load(std::memory_order_relaxed); }
  std::uint64_t bypassedTerrainDraws() const { return bypassedTerrainDraws_.load(std::memory_order_relaxed); }
  std::uint64_t shortTerrainPlacements() const { return shortTerrainPlacements_.load(std::memory_order_relaxed); }
  std::uint64_t forwardedTerrainWorlds() const { return forwardedTerrainWorlds_.load(std::memory_order_relaxed); }
  std::uint64_t forwardedTerrainDraws() const { return forwardedTerrainDraws_.load(std::memory_order_relaxed); }
  std::uint64_t nativeBodyAssetDraws() const { return nativeBodyAssetDraws_.load(std::memory_order_relaxed); }
  decltype(CanvasProducerStream::nativeEffectAssetDraws) nativeEffectAssetDraws() const;
  std::array<std::uint64_t,4> nativeExcaliburAssetDrawsByView() const;
  unsigned nativeBodyPalettes() const;
  unsigned nativeBodyFrames() const { return bodyFrameCount_; }
  std::array<std::uint64_t,MNM_WB_MAX_FAMILIES> nativeBodyFamilyDraws() const;
  void reply(std::uint64_t, const std::vector<std::uint8_t> &);
  bool returned(std::uint64_t, std::vector<std::uint8_t> &);
  bool returnRecords(std::uint64_t, const std::vector<std::uint8_t> &,
                     std::array<std::uint8_t, 192> &);
  void release(std::uint64_t);
  std::array<std::uint32_t, 10> ticks(std::uint64_t) const;

private:
  QFile file_, replyWake_, terrainCatalog_;
  std::uint8_t* terrainMap_ = nullptr;
  const std::uint8_t* terrainDraws_ = nullptr;
  const std::uint8_t* terrainForward_ = nullptr;
  bool terrainCells_ = false, terrainAssembled_ = false;
  unsigned terrainDrawStride_ = 0;
  struct TerrainEntry {
    std::uint32_t crc, size;
    std::shared_ptr<const std::vector<std::uint8_t>> payload;
  };
  std::map<std::uint32_t,TerrainEntry> terrainEntries_;
  std::size_t terrainCacheHits_=0;
  std::atomic<std::uint64_t> directTerrainDraws_{0},directTerrainBlackDraws_{0},directTerrainClippedDraws_{0};
  std::atomic<std::uint64_t> directTerrainBlueRefreshDraws_{0},oneWayTerrainDraws_{0},plannedTerrainWorlds_{0};
  std::atomic<std::uint64_t> terrainRuns_{0},terrainRunDraws_{0};
  std::atomic<std::uint64_t> forwardedTerrainWorlds_{0},forwardedTerrainDraws_{0};
  std::atomic<std::uint64_t> bypassedTerrainDraws_{0},shortTerrainPlacements_{0};
  QFile bodyCatalog_;
  std::uint8_t* bodyMap_ = nullptr;
  std::map<unsigned,BodyRasterAsset> bodyEntries_;
  std::array<std::uint8_t,MNM_WB_MAX_FRAMES> bodyFrameFamilies_{};
  unsigned bodyFrameCount_ = 0, bodyCatalogUsed_ = 0;
  QByteArray capturedTerrain_, capturedBody_;
  std::array<std::atomic<std::uint64_t>,MNM_WB_MAX_FAMILIES> nativeBodyFamilyDraws_{};
  std::atomic<std::uint64_t> nativeBodyAssetDraws_{0};
  std::array<std::array<std::atomic<std::uint64_t>,MNM_WB_EFFECT_ROUTES>,MNM_WB_EFFECT_SHEETS> nativeEffectAssetDraws_{};
  std::array<std::atomic<std::uint64_t>,4> nativeExcaliburAssetDrawsByView_{};
  void openBodyCatalog(const QString& path, const QString& game);
  BodyRasterAsset bodyAsset(unsigned frame, unsigned palette, unsigned size);
  void openTerrainCatalog(const QString&);
  std::shared_ptr<const std::vector<std::uint8_t>> terrainSource(
      std::uint32_t id, std::uint32_t crc, std::uint32_t frameSize);
  CanvasProducer terrainDraw(const TerrainDrawContext&, unsigned id, unsigned sequence, TerrainPlacement);
  void openReplyWake(const QString &);
  void notifyReply() noexcept;
  std::uint8_t *replyWakeMode_ = nullptr;
  std::atomic<bool> replyWakeFailed_{false};
  int replyWakeFd_ = -1;
  std::uint8_t *map_ = nullptr;
  std::uint64_t expected_ = 1, nonce_ = 0, target_ = 0;
  bool resident_ = false, snapshot_ = false, prefixes_ = false;
  std::uint64_t sourceExpected_ = 1;
  void validate() const;
  std::uint8_t *slot(std::uint64_t) const;
};
} // namespace mnm::legacy
