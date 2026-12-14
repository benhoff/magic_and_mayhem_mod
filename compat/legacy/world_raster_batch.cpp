#include "../../protocols/include/mnm/canvas_producers_v3.h"
#include "../../protocols/include/mnm/world_effect_raster_v1.h"
#include "../../reconstruction/rendering/effect_raster_return.hpp"
#include "world_raster_batch.hpp"
#include "../../protocols/include/mnm/world_continuous_checksum.h"
#include "../../protocols/include/mnm/world_raster_batch_v3.h"
#include "../../protocols/include/mnm/world_raster_descriptor_crc.h"
#include <algorithm>
#include <cstring>
#include <limits>
#include <unordered_map>
namespace mnm::legacy {
namespace {
unsigned littleWord(const std::uint8_t *p) {
  return p[0] | unsigned(p[1]) << 8 | unsigned(p[2]) << 16 |
         unsigned(p[3]) << 24;
}
unsigned word(const std::vector<std::uint8_t> &b, std::size_t at) {
  if (at > b.size() || b.size() - at < 4)
    throw std::invalid_argument("Truncated World batch word");
  return littleWord(b.data() + at);
}
bool admitted(unsigned entry, unsigned backend) {
  constexpr unsigned entries[][2] = {
      {0x595677, 0}, {0x5947b2, 0x59521a}, {0x595b47, 0x59603e},
      {0x57de00, 0}, {0x57ec90, 0},      {0x57f0f0, 0},
      {0x57f5f0, 0}, {0x5806f0, 0},      {0x597086, 0x596cb8},
      {0x596490, 0x5968a4}, {0x57e540, 0}, {0, 0}, {0, 0},
      {0x580a90, 0}, {0x57fe10, 0},      {0x581200, 0},
      {0x580260, 0}};
  return entry && backend < std::size(entries) &&
         (entry == entries[backend][0] || entry == entries[backend][1]);
}
std::uint32_t batchHash(const std::uint8_t *data, std::size_t size) {
  std::uint32_t hash = 2166136261u;
  for (std::size_t i = 0; i < size; ++i)
    hash = (hash ^ data[i]) * 16777619u;
  return hash;
}
#if defined(__aarch64__) && defined(__linux__) && \
    __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
constexpr unsigned payloadLaneBytes = 512;
constexpr unsigned advanceCrcBit(unsigned state) {
  return (state >> 1) ^ (0x82f63b78u & (0u - (state & 1u)));
}
constexpr auto makePayloadLaneAdvance() {
  std::array<std::array<unsigned, 256>, 4> table{};
  std::array<unsigned, 32> columns{};
  unsigned state = 1u << 31;
  for (unsigned shift = 0; shift < payloadLaneBytes * 8; ++shift)
    state = advanceCrcBit(state);
  for (unsigned bit = 32; bit > 0; --bit) {
    columns[bit - 1] = state;
    state = advanceCrcBit(state);
  }
  for (unsigned byte = 0; byte < table.size(); ++byte) {
    for (unsigned value = 1; value < table[byte].size(); ++value)
      for (unsigned bit = 0; bit < 8; ++bit)
        if (value & (1u << bit))
          table[byte][value] ^= columns[byte * 8 + bit];
  }
  return table;
}
constexpr auto payloadLaneAdvance = makePayloadLaneAdvance();

unsigned advancePayloadLane(unsigned state) {
  return payloadLaneAdvance[0][state & 255] ^
         payloadLaneAdvance[1][(state >> 8) & 255] ^
         payloadLaneAdvance[2][(state >> 16) & 255] ^
         payloadLaneAdvance[3][state >> 24];
}

__attribute__((target("+crc")))
unsigned rasterPayloadCrcArm64(const unsigned char *p, unsigned n) {
  // Most World sprite sources are smaller than the transport CRC's 6 KiB block.
  if (n < 3 * payloadLaneBytes || n >= 3 * MNM_CRC32C_LANE_BYTES)
    return mnm_cont_crc32c_arm64(p, n);
  unsigned head = ~0u;
  while (n >= 3 * payloadLaneBytes) {
    unsigned middle = 0, tail = 0;
    for (unsigned offset = 0; offset < payloadLaneBytes; offset += 8) {
      std::uint64_t first, second, third;
      std::memcpy(&first, p + offset, sizeof(first));
      std::memcpy(&second, p + offset + payloadLaneBytes, sizeof(second));
      std::memcpy(&third, p + offset + 2 * payloadLaneBytes, sizeof(third));
      head = __crc32cd(head, first);
      middle = __crc32cd(middle, second);
      tail = __crc32cd(tail, third);
    }
    head = advancePayloadLane(advancePayloadLane(head) ^ middle) ^ tail;
    p += 3 * payloadLaneBytes;
    n -= 3 * payloadLaneBytes;
  }
  while (n >= 8) {
    std::uint64_t value;
    std::memcpy(&value, p, sizeof(value));
    head = __crc32cd(head, value);
    p += 8;
    n -= 8;
  }
  while (n--)
    head = __crc32cb(head, *p++);
  return ~head;
}

__attribute__((target("+crc")))
unsigned descriptorCrcArm64(const unsigned *fields, unsigned payloadCrc) {
  // The canonical words already have the required little-endian layout.
  unsigned crc = ~0u;
  for (unsigned i = 0; i < 24; i += 2) {
    std::uint64_t pair;
    std::memcpy(&pair, fields + i, sizeof(pair));
    crc = __crc32cd(crc, pair);
  }
  return ~__crc32cw(crc, payloadCrc);
}
#endif
} // namespace
std::uint32_t worldBatchHash(const std::vector<std::uint8_t> &b) {
  return batchHash(b.data(), b.size());
}
std::uint32_t worldRasterSourceHash(const CanvasProducer &c) {
  std::uint32_t h = 2166136261u;
  for (auto w : c.fields)
    for (unsigned k = 0; k < 4; ++k)
      h = (h ^ std::uint8_t(w >> (k * 8))) * 16777619u;
  for (auto byte : c.bytes())
    h = (h ^ byte) * 16777619u;
  return h;
}
unsigned worldRasterAX(const CanvasProducer &c) {
  const auto &r = c.fields;
  const auto &p = c.bytes();
  if (r[2] != 9 || p.size() < 40 || r[19] < 40 || r[18] != p.size() ||
      r[0] != 96 + p.size() || r[23])
    throw std::invalid_argument("Unclosed batch raster");
  const auto width = word(p, 4), height = word(p, 8);
  if(r[14]>=8){
    if(!mnm_world_effect_raster(r[14],r[15],r[17],height,r[20]))
      throw std::invalid_argument("Unclosed effect return domain");
    return mnm::reconstruction::effectRasterReturn(r[15]);
  }
  const auto left =
      std::int64_t(std::int32_t(r[8])) - std::int32_t(word(p, 12));
  return (r[15] == 0 || r[15] == 9) && width && height &&
         (left < std::int32_t(r[10]) || left + width >= std::int32_t(r[12]));
}
WorldRasterBatch validateWorldRasterBatch(
    const std::vector<std::uint8_t> &request, unsigned ordinal, unsigned queue,
    unsigned sequence, unsigned canvas, unsigned width, unsigned height,
    unsigned priorRasters, const std::vector<const CanvasProducer *> &rasters,
    WorldBatchSourcePolicy policy) {
  if (request.size() < 64 ||
      std::memcmp(request.data(), MNM_WORLD_BATCH_REQUEST, 8))
    throw std::invalid_argument("World batch magic/extent");
  WorldRasterBatch b;
  for (unsigned i = 0; i < 16; ++i)
    b.header[i] = word(request, i * 4);
  const auto &h = b.header;
  const bool canonical = policy == WorldBatchSourcePolicy::canonicalV3;
  const bool descriptorCrc = h[2] == MNM_WORLD_BATCH_DESCRIPTOR_CRC_V6;
  const bool sceneBypass = !canonical &&
      (h[13] == MNM_WORLD_BATCH_SCENE_BYPASS || h[13] == MNM_WORLD_BATCH_FULL_SCENE_BYPASS);
  if ((canonical ? h[2] != 3 : h[2] != 5 && !descriptorCrc) ||
      h[3] != 64 || h[4] != ordinal || h[5] != queue || h[6] != sequence ||
      h[7] != canvas || h[8] != width || h[9] != height || h[10] != width ||
      !mnm_world_batch_extent(width, height, h[10]) ||
      (!sceneBypass && h[13] != 1) ||
      (sceneBypass ? h[14] != 0 : !h[14]) ||
      h[14] > MNM_WORLD_BATCH_MAX || h[14] != rasters.size() ||
      h[15] != priorRasters + h[14] || h[11] != h[14] * 16 ||
      request.size() != 64 + h[11])
    throw std::invalid_argument("World batch identity/count/guard");
  const auto *descriptorBytes = request.data() + MNM_WORLD_BATCH_HEADER;
  if (batchHash(descriptorBytes, h[11]) != h[12])
    throw std::invalid_argument("World batch descriptor checksum");
  const bool indexed = policy == WorldBatchSourcePolicy::indexedV5;
  if (indexed && sequence > MNM_PRODUCER_V3_MAX_RECORDS)
    throw std::invalid_argument("World batch source index extent");
  struct PayloadDigest {
    const std::vector<std::uint8_t> *source = nullptr;
    std::uint32_t crc = 0;
  };
  std::vector<PayloadDigest> indexedHashes(indexed ? sequence : 0);
  std::unordered_map<const std::vector<std::uint8_t> *, std::uint32_t> payloadHashes;
  auto crcDescriptor = mnm_world_descriptor_crc32c;
  auto payloadCrc = mnm_cont_crc32c;
#if defined(__aarch64__) && defined(__linux__) && \
    __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
  if (!canonical && mnm_cont_crc32c_accelerated()) {
    crcDescriptor = descriptorCrcArm64;
    payloadCrc = rasterPayloadCrcArm64;
  }
#endif
  auto sourceHash = [&](const CanvasProducer &c) {
    if (canonical)
      return worldRasterSourceHash(c);
    const auto *source = &c.bytes();
    const auto compute = [&] {
      return payloadCrc(source->data(), unsigned(source->size()));
    };
    std::uint32_t crc;
    if (c.nativeSourceCrc) {
      crc = *c.nativeSourceCrc;
    } else if (indexed && c.sourceSequence) {
      // The decoder checked that this is an earlier definition in this packet.
      if (!c.ownedPayload || c.sourceSequence >= c.fields[1])
        throw std::invalid_argument("World batch raster source index");
      auto &cached = indexedHashes[c.sourceSequence - 1];
      if (!cached.source)
        cached = {source, compute()};
      if (cached.source != source)
        throw std::invalid_argument("World batch raster source changed");
      crc = cached.crc;
    } else if (indexed) {
      crc = compute(); // Inline payloads belong to just this draw.
    } else {
      auto found = payloadHashes.find(source);
      if (found == payloadHashes.end())
        found = payloadHashes.emplace(source, compute()).first;
      crc = found->second;
    }
    if (descriptorCrc)
      return crcDescriptor(c.fields.data(), crc);
    std::uint32_t h = 2166136261u;
    for (auto w : c.fields)
      for (unsigned k = 0; k < 4; ++k)
        h = (h ^ std::uint8_t(w >> (k * 8))) * 16777619u;
    for (unsigned k = 0; k < 4; ++k)
      h = (h ^ std::uint8_t(crc >> (k * 8))) * 16777619u;
    return h;
  };
  b.descriptors.reserve(h[14]);
  unsigned previous = 0;
  for (unsigned i = 0; i < h[14]; ++i) {
    const auto *descriptor = descriptorBytes + i * MNM_WORLD_BATCH_DESCRIPTOR;
    const std::array<unsigned, 4> d = {littleWord(descriptor), littleWord(descriptor + 4),
                                      littleWord(descriptor + 8), littleWord(descriptor + 12)};
    const auto &c = *rasters[i];
    const auto &r = c.fields;
    if (d[0] <= previous || d[0] != r[1] || d[0] > sequence || r[3] != canvas ||
        r[5] != width || r[6] != height || !admitted(d[1], r[15]) || d[2] > 1 ||
        d[2] != r[21] || d[2] != worldRasterAX(c) || d[3] != sourceHash(c))
      throw std::invalid_argument(
          "World batch raster source/entry/AX/sequence");
    previous = d[0];
    b.descriptors.push_back(d);
  }
  return b;
}
std::vector<std::uint8_t>
worldRasterBatchReply(const WorldRasterBatch &b,
                      const std::vector<std::uint16_t> &pixels) {
  if (pixels.size() != std::size_t(b.header[8]) * b.header[9])
    throw std::invalid_argument("World batch completion extent");
  std::vector<std::uint8_t> out(64 + pixels.size() * 2);
  std::uint32_t hash = 2166136261u;
  std::size_t at = 64;
  for (auto pixel : pixels) {
    const auto low = std::uint8_t(pixel), high = std::uint8_t(pixel >> 8);
    out[at++] = low;
    out[at++] = high;
    if (b.header[2] != 5)
      hash = ((hash ^ low) * 16777619u ^ high) * 16777619u;
  }
  if (b.header[2] == 5 || b.header[2] == MNM_WORLD_BATCH_DESCRIPTOR_CRC_V6)
    hash = mnm_cont_crc32c(out.data() + 64, unsigned(out.size() - 64));
  auto h = b.header;
  std::memcpy(h.data(), MNM_WORLD_BATCH_REPLY, 8);
  h[11] = unsigned(out.size() - 64);
  h[12] = hash;
  h[13] = 1;
  for (unsigned i = 0; i < 16; ++i)
    for (unsigned k = 0; k < 4; ++k)
      out[i * 4 + k] = std::uint8_t(h[i] >> (k * 8));
  return out;
}
} // namespace mnm::legacy
