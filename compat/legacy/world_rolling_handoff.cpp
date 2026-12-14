#include "world_rolling_handoff.hpp"
#include "../../protocols/include/mnm/world_raster_batch_v3.h"
#include <algorithm>
namespace mnm::legacy {
static RollingHandoff prepareHandoff(const CanvasProducerStream &stream,
                                     std::size_t cursor,
                                     const std::vector<std::uint8_t> &request,
                                     unsigned ordinal, unsigned priorRasters,
                                     WorldBatchSourcePolicy policy,
                                     bool encode, std::vector<CanvasProducer> *ownedOperations) {
  if (stream.version != 3 || ordinal < 1 || ordinal > 32 ||
      cursor >= stream.operations.size())
    throw std::invalid_argument(
        "Rolling handoff requires an unreturned finite V3 queue");
  std::vector<CanvasProducer> operations;
  std::vector<const CanvasProducer *> rasters;
  const CanvasProducer *entry = nullptr;
  std::size_t entryIndex = 0;
  unsigned lastOracle = 0;
  for (std::size_t i = 0; i < cursor; ++i) {
    const auto &r = stream.operations[i].fields;
    if (r[2] == 10)
      lastOracle = std::max(lastOracle, r[14]);
  }
  for (std::size_t i = cursor; i < stream.operations.size(); ++i) {
    const auto &c = stream.operations[i];
    const auto &r = c.fields;
    if (r[2] == 11) {
      if (entry || r[14] != ordinal)
        throw std::invalid_argument("Rolling handoff queue identity");
      entry = &c;
      entryIndex = i;
    } else if (r[2] == 12 || r[2] == 13)
      throw std::invalid_argument(
          "Rolling handoff already returned or refused");
    else if (entry) {
      if (r[2] == 9)
        rasters.push_back(&c);
      else if (r[2] != 4 && r[2] != 25 && !(policy!=WorldBatchSourcePolicy::canonicalV3 && (r[2]==14 || r[2]==26) && r[3]==entry->fields[3]))
        throw std::invalid_argument("Rolling handoff unexpected World writer");
    }
    if (r[2] == 10)
      lastOracle = std::max(lastOracle, r[14]);
    if (!ownedOperations) {
      operations.push_back(c);
      // Preserve original checkpoint identity independently of packet-local order.
      if (r[2] == 10)
        operations.back().fields[16] = r[1];
    }
  }
  // Finite captures name four-digit oracle files. Owned V5 checkpoints have
  // no such files: their identifiers count checkpoints within this bounded
  // packet, including native menu work preceding the next World entry.
  const bool exhaustedOracle = policy != WorldBatchSourcePolicy::canonicalV3
                                   ? lastOracle > stream.operations.size()
                                   : lastOracle >= 9999;
  if (!entry || exhaustedOracle || stream.operations.size() > 131070)
    throw std::invalid_argument(
        "Rolling handoff missing entry or exhausted closing identities");
  RollingHandoff result;
  const auto &e = entry->fields;
  result.batch = validateWorldRasterBatch(
      request, ordinal, ordinal, unsigned(stream.operations.size()), e[3], e[5],
      e[6], priorRasters, rasters, policy);
  CanvasProducer checkpoint{};
  checkpoint.fields[0] = 96;
  checkpoint.fields[1] = unsigned(stream.operations.size() + 1);
  checkpoint.fields[2] = 10;
  checkpoint.fields[3] = e[3];
  checkpoint.fields[5] = e[5];
  checkpoint.fields[6] = e[6];
  checkpoint.fields[7] = e[7];
  checkpoint.fields[14] = lastOracle + 1;
  checkpoint.fields[15] = 4;
  checkpoint.fields[16] = checkpoint.fields[1];
  result.checkpointSequence = checkpoint.fields[1];
  result.checkpointOracle = checkpoint.fields[14];
  if (ownedOperations) {
    operations = std::move(*ownedOperations);
    // Admission above already excludes checkpoints inside the open World.
    for (std::size_t i = 0; i < entryIndex; ++i) {
      auto &fields = operations[i].fields;
      if (fields[2] == 10)
        fields[16] = fields[1];
    }
  }
  operations.push_back(checkpoint);
  CanvasProducer returned{};
  returned.fields = checkpoint.fields;
  returned.fields[1]++;
  returned.fields[2] = 12;
  returned.fields[14] = 1;
  returned.fields[15] = result.batch.header[15];
  returned.fields[16] = 0;
  returned.fields[17] = ordinal;
  returned.fields[19] = rasters.size();
  returned.fields[20] =
      result.batch.header[13] == MNM_WORLD_BATCH_FULL_SCENE_BYPASS
          ? MNM_WORLD_RETURN_FULL_SCENE_BYPASS
          : result.batch.header[13] == MNM_WORLD_BATCH_SCENE_BYPASS
                ? MNM_WORLD_RETURN_SCENE_BYPASS
                : 1u;
  operations.push_back(returned);
  if (encode)
    result.packet = encodeRollingQueue(operations);
  else {
    result.stream.version = 3;
    result.stream.queues = 1;
    // One-way terrain is decoded only for complete, owned World batches.
    if (!cursor) result.stream.nativeTerrainOneWayDraws=stream.nativeTerrainOneWayDraws;
    result.stream.operations = std::move(operations);
    validateRollingQueue(result.stream);
  }
  return result;
}
RollingHandoff prepareRollingHandoff(const CanvasProducerStream &stream, std::size_t cursor,
                                     const std::vector<std::uint8_t> &request, unsigned ordinal,
                                     unsigned priorRasters, WorldBatchSourcePolicy policy, bool encode) {
  return prepareHandoff(stream, cursor, request, ordinal, priorRasters, policy, encode, nullptr);
}
RollingHandoff prepareOwnedRollingHandoff(CanvasProducerStream &&stream,
                                         const std::vector<std::uint8_t> &request,
                                         bool indexSourceChecksums) {
  const auto policy = indexSourceChecksums ? WorldBatchSourcePolicy::indexedV5
                                          : WorldBatchSourcePolicy::ownedV5;
  return prepareHandoff(stream, 0, request, 1, 0, policy, false, &stream.operations);
}
std::vector<std::uint8_t>
rollingHandoffReply(const RollingHandoff &handoff,
                    const RollingCompletion &completion) {
  const auto &h = handoff.batch.header;
  const auto &image = completion.image;
  if (completion.sequence != h[4] || image.width != int(h[8]) ||
      image.height != int(h[9]) ||
      image.pixels.size() != std::size_t(h[8]) * h[9] ||
      std::any_of(image.pixels.begin(), image.pixels.end(),
                  [](auto p) { return p > 65535; }))
    throw std::invalid_argument(
        "Rolling handoff stale reply or requested extent changed");
  return worldRasterBatchReply(handoff.batch,
                               {image.pixels.begin(), image.pixels.end()});
}
void verifyRollingHandoffReturn(const RollingHandoff &handoff,
                                const CanvasProducer &checkpoint,
                                const CanvasProducer &returned, bool resident) {
  const auto &h = handoff.batch.header;
  const auto &c = checkpoint.fields;
  const auto &r = returned.fields;
  const unsigned expectedMode =
      h[13] == MNM_WORLD_BATCH_FULL_SCENE_BYPASS
          ? MNM_WORLD_RETURN_FULL_SCENE_BYPASS
          : h[13] == MNM_WORLD_BATCH_SCENE_BYPASS
                ? MNM_WORLD_RETURN_SCENE_BYPASS
                : (resident ? 2u : 1u);
  if (c[2] != 10 || c[1] != handoff.checkpointSequence ||
      c[14] != handoff.checkpointOracle || c[3] != h[7] || c[5] != h[8] ||
      c[6] != h[9] || c[7] != h[10] || c[15] != 4 || c[16] != h[5] ||
      r[2] != 12 || r[1] != c[1] + 1 || r[3] != h[7] || r[5] != h[8] ||
      r[6] != h[9] || r[7] != h[10] || r[14] != h[5] || r[15] != h[15] ||
      r[17] != h[4] || r[19] != h[14] || r[20] != expectedMode)
    throw std::invalid_argument(
        "Original guarded World did not acknowledge the rolling handoff");
}
} // namespace mnm::legacy
