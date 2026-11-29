#include "ui_surface_composition.hpp"
#include "../../protocols/include/mnm/canvas_producers_v1.h"
#include <utility>

namespace mnm::legacy {
namespace {
constexpr unsigned maxOperations = 512;
constexpr unsigned maxPacketBytes = 4 * 1024 * 1024;

bool uiPaint(unsigned kind) {
  switch (kind) {
  case MNM_PRODUCER_FILL:
  case MNM_PRODUCER_BMP:
  case MNM_PRODUCER_DIB:
  case MNM_PRODUCER_PCX:
  case MNM_PRODUCER_JPEG:
  case MNM_PRODUCER_FONT:
  case MNM_PRODUCER_BEVEL:
  case MNM_PRODUCER_HALO:
  case MNM_PRODUCER_WASH:
    return true;
  default:
    return false;
  }
}

bool describes(const CanvasProducer &op, const CanvasProducer &creation) {
  return op.fields[3] == creation.fields[3] &&
         op.fields[5] == creation.fields[5] &&
         op.fields[6] == creation.fields[6];
}
}

UiSurfaceComposition composeUiSurface(
    const std::vector<std::uint8_t> &packet,
    std::function<std::vector<std::uint8_t>(const std::string &)> source) {
  if (packet.size() > maxPacketBytes)
    throw std::invalid_argument("UI surface packet exceeds its byte budget");
  const auto stream = decodeCanvasProducers(packet, false);
  const auto &operations = stream.operations;
  if (stream.version != 1 || stream.queues != 1 || operations.size() < 4 ||
      operations.size() > maxOperations)
    throw std::invalid_argument("Invalid closed UI surface packet");

  const auto &surface = operations[0];
  const auto &output = operations[1];
  const auto &copy = operations.back();
  const auto surfaceId = surface.fields[3];
  const auto outputId = output.fields[3];
  if (surface.fields[2] != MNM_PRODUCER_CREATE || output.fields[2] != MNM_PRODUCER_CREATE ||
      !surfaceId || !outputId || surfaceId == outputId || surface.fields[4] || output.fields[4] ||
      copy.fields[2] != MNM_PRODUCER_COPY || !describes(copy, output) ||
      copy.fields[4] != surfaceId || (copy.fields[14] > 65535 && copy.fields[14] != UINT32_MAX))
    throw std::invalid_argument("UI surface packet requires two distinct canvases and one final copy");

  for (auto it = operations.begin() + 2; it != operations.end() - 1; ++it) {
    const auto &fields = it->fields;
    const auto kind = fields[2];
    if (fields[4] || !uiPaint(kind) ||
        (!describes(*it, surface) && !(kind == MNM_PRODUCER_FILL && describes(*it, output))) ||
        (kind == MNM_PRODUCER_FILL && fields[14] > 65535))
      throw std::invalid_argument("Invalid UI surface paint operation");
  }

  // CanvasProducerReplay owns decoding, clipping, source-key handling and the
  // read-before-write checks for glyphs and panels. Applying in stream order is
  // required because both operations consume earlier artwork and fill pixels.
  CanvasProducerReplay replay(std::move(source));
  for (const auto &op : operations)
    replay.apply(op);
  return {replay.read(surfaceId), replay.read(outputId)};
}
}
