#pragma once
#include "../../renderer/canvas_sequence.hpp"
#include "../../protocols/include/mnm/world_body_assets_v2.h"
#include <array>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
namespace mnm::legacy {
// Host-side identity retained from an already validated one-way placement.
struct OneWayTerrainPlacement {
  std::uint32_t cell, frame, style;
  std::array<std::uint32_t, 2> translation;
};
struct OrdinaryBodyAssetReference {
  unsigned family, frame, kind;
};
struct CanvasProducer {
  std::array<std::uint32_t, 24> fields;
  std::vector<std::uint8_t> payload;
  std::shared_ptr<const std::vector<std::uint8_t>> ownedPayload = {};
  // Packet-local definition checked by the owned World decoder.
  unsigned sourceSequence = 0;
  bool nativeTerrainSource = false;
  std::optional<std::uint32_t> nativeSourceCrc = {};
  std::optional<OneWayTerrainPlacement> oneWayTerrain = {};
  std::optional<OrdinaryBodyAssetReference> ordinaryBody = {};
  const std::vector<std::uint8_t> &bytes() const { return ownedPayload ? *ownedPayload : payload; }
};
struct CanvasProducerStream {
  unsigned queues;
  std::vector<CanvasProducer> operations;
  unsigned version = 0;
  std::map<unsigned, CanvasProducer> ownedPayloads = {};
  std::size_t ownedPayloadBytes = 0;
  std::size_t nativeTerrainDraws = 0, nativeTerrainDefinitions = 0, inlineRasterSourceBytes = 0;
  std::size_t nativeTerrainDirectDraws = 0, nativeTerrainDirectBytes = 0;
  std::size_t nativeTerrainOneWayDraws = 0;
  std::size_t nativeTerrainRuns = 0, nativeTerrainRunDraws = 0;
  std::size_t nativeTerrainBypassedDraws = 0, nativeTerrainShortPlacements = 0;
  std::size_t nativeTerrainBlueRefreshDraws = 0;
  std::array<std::uint64_t,MNM_WB_MAX_FAMILIES> nativeBodyFamilyDraws{};
  std::size_t nativeBodyAssetDraws = 0;
  std::array<std::array<std::uint64_t,MNM_WB_EFFECT_ROUTES>,MNM_WB_EFFECT_SHEETS> nativeEffectAssetDraws{};
  std::array<std::uint64_t,4> nativeExcaliburAssetDrawsByView{};
};
void appendCanvasProducers(CanvasProducerStream &, const std::vector<std::uint8_t> &, bool complete = false);
using TerrainSourceResolver = std::function<std::shared_ptr<const std::vector<std::uint8_t>>(
    std::uint32_t id, std::uint32_t crc, std::uint32_t frameSize)>;
struct TerrainDrawContext {
  std::uint32_t turn, canvas;
  std::array<std::uint32_t,3> extent;
  std::array<std::uint32_t,4> clip;
  std::array<std::uint32_t,2> translation;
  unsigned grid=0, start=0, cell=0;
};
enum class TerrainPlacement { ordinary, clipped, blueRefresh };
using TerrainDrawResolver = std::function<CanvasProducer(const TerrainDrawContext&,
                                                          unsigned id, unsigned sequence, TerrainPlacement)>;
using TerrainOrderResolver = std::function<unsigned(std::uint32_t turn, unsigned rank)>;
struct BodyRasterAsset {
  std::shared_ptr<const std::vector<std::uint8_t>> payload;
  std::uint32_t crc;
  unsigned family;
  unsigned frame = 0;
};
using BodyAssetResolver = std::function<BodyRasterAsset(unsigned frame, unsigned palette, unsigned size)>;
CanvasProducerStream decodeCanvasProducers(const std::vector<std::uint8_t> &, bool complete = true,
                                           const TerrainSourceResolver& = {}, const TerrainDrawResolver& = {},
                                           const BodyAssetResolver& = {}, const TerrainOrderResolver& = {});
// Single V3 envelope with packet-local source definitions. The result is
// consumed as one handoff and does not build an incremental source map.
CanvasProducerStream decodeOwnedWorldSources(const std::vector<std::uint8_t> &, unsigned recordHint,
                                              const TerrainSourceResolver& = {}, const TerrainDrawResolver& = {},
                                           const BodyAssetResolver& = {}, const TerrainOrderResolver& = {});
struct CanvasFrameCacheLimits {
  std::size_t frames = 4096, bytes = 64 * 1024 * 1024;
};
struct CanvasFrameCacheStats {
  std::size_t decodes = 0, hits = 0, evictions = 0, bypasses = 0,
              frames = 0, bytes = 0;
};
// Exact closed frame bytes and storage tag; colour/effect tables remain per draw.
// The byte bound includes owned encoded and decoded vector capacities, excluding
// map/list/shared_ptr/object overhead. Returned immutable frames survive eviction.
class CanvasFrameCache final {
public:
  explicit CanvasFrameCache(CanvasFrameCacheLimits limits = {});
  std::shared_ptr<const assets::SpriteFrame> frame(const CanvasProducer &, bool indexed);
  CanvasFrameCacheStats stats() const { return stats_; }
  CanvasFrameCache(const CanvasFrameCache &) = delete;
  CanvasFrameCache &operator=(const CanvasFrameCache &) = delete;

private:
  struct View { bool indexed; const std::uint8_t *data; std::size_t size; };
  struct Key {
    bool indexed;
    std::vector<std::uint8_t> encoded;
    operator View() const { return {indexed, encoded.data(), encoded.size()}; }
  };
  struct Less {
    using is_transparent = void;
    bool operator()(View, View) const;
  };
  struct Entry {
    std::shared_ptr<const assets::SpriteFrame> frame;
    std::size_t bytes;
    std::list<const Key *>::iterator recent;
  };
  CanvasFrameCacheLimits limits_;
  CanvasFrameCacheStats stats_;
  std::map<Key, Entry, Less> entries_;
  std::list<const Key *> recent_;
};
// The source callback accepts encoded source assets only. Destination oracles
// have no path through this adapter or the native canvas service.
class CanvasProducerReplay {
public:
  explicit CanvasProducerReplay(
      std::function<std::vector<std::uint8_t>(const std::string &)> source,
      render::CanvasMirror *mirror = nullptr, bool deferCopyValidity = false)
      : canvases_(mirror, deferCopyValidity), mirrored_(mirror != nullptr), source_(std::move(source)) {}
  void apply(const CanvasProducer &);
  void publishWrites() { canvases_.publishWrites(); }
  void invalidateWorld(const CanvasProducer &);
  void discardCpuWorld(std::uint32_t id) { canvases_.discardCpu(id); }
  CanvasFrameCacheStats frameCacheStats() const { return frames_.stats(); }
  std::uint64_t copyRectRefusals() const { return copyRectRefusals_; }
  mnm::render::Image read(std::uint32_t id) const { return canvases_.read(id); }
  void commitNativeWorld(std::uint32_t id, const mnm::render::Image &image) {
    const auto prior = canvases_.read(id);
    if (prior.width != image.width || prior.height != image.height)
      throw std::invalid_argument("Native World completion changed producer extent");
    canvases_.update(id, 0, 0, image);
  }

private:
  mnm::render::CanvasSequence canvases_;
  CanvasFrameCache frames_;
  std::uint64_t copyRectRefusals_=0;
  bool mirrored_ = false, invalidate_ = false;
  std::function<std::vector<std::uint8_t>(const std::string &)> source_;
};
} // namespace mnm::legacy
