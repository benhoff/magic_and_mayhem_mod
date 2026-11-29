#include "ui_surface_composition.hpp"
#include "../../protocols/include/mnm/canvas_producers_v1.h"
#include <algorithm>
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
  case MNM_PRODUCER_RASTER:
  case MNM_PRODUCER_FADE:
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

CanvasProducerStream decodeUiSurface(const std::vector<std::uint8_t> &packet, bool ownedDestination) {
  if (packet.size() > maxPacketBytes)
    throw std::invalid_argument("UI surface packet exceeds its byte budget");
  auto stream = decodeCanvasProducers(packet, false);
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
    const bool outputFill = !ownedDestination && kind == MNM_PRODUCER_FILL && describes(*it, output);
    if (fields[4] || !uiPaint(kind) || (!describes(*it, surface) && !outputFill) ||
        (kind == MNM_PRODUCER_FILL && fields[14] > 65535) ||
        (kind == MNM_PRODUCER_FADE && (fields[7] != surface.fields[5] || fields[14])))
      throw std::invalid_argument("Invalid UI surface paint operation");
  }
  return stream;
}
}

UiSurfaceComposition composeUiSurface(
    const std::vector<std::uint8_t> &packet,
    std::function<std::vector<std::uint8_t>(const std::string &)> source) {
  const auto stream = decodeUiSurface(packet, false);
  // CanvasProducerReplay owns decoding, clipping, source-key handling and the
  // read-before-write checks for glyphs and panels. Applying in stream order is
  // required because both operations consume earlier artwork and fill pixels.
  CanvasProducerReplay replay(std::move(source));
  for (const auto &op : stream.operations)
    replay.apply(op);
  return {replay.read(stream.operations[0].fields[3]),
          replay.read(stream.operations[1].fields[3])};
}

void composeUiSurfaceInto(
    const std::vector<std::uint8_t> &packet,
    std::function<std::vector<std::uint8_t>(const std::string &)> source,
    std::uint32_t destinationId, render::Image &destination) {
  const auto stream = decodeUiSurface(packet, true);
  const auto &operations = stream.operations;
  const auto &create = operations[0].fields;
  const auto &output = operations[1].fields;
  const auto &copy = operations.back().fields;
  const auto x = copy[8], y = copy[9];
  const auto left = copy[10], top = copy[11], right = copy[12], bottom = copy[13];
  if (left >= right || top >= bottom || right > create[5] || bottom > create[6] ||
      x >= output[5] || y >= output[6] || right - left > output[5] - x ||
      bottom - top > output[6] - y)
    throw std::invalid_argument("UI copy requires a nonempty footprint within both owned images");
  const auto width = right - left;

  CanvasProducerReplay replay(std::move(source));
  replay.apply(operations.front());
  for (auto it = operations.begin() + 2; it != operations.end() - 1; ++it)
    replay.apply(*it);
  const auto tile = replay.read(create[3]);

  if (!destinationId || destinationId != output[3] ||
      destination.width <= 0 || destination.width > 2048 ||
      destination.height <= 0 || destination.height > 2048 ||
      output[5] != unsigned(destination.width) || output[6] != unsigned(destination.height) ||
      destination.pixels.size() != std::size_t(destination.width) * destination.height)
    throw std::invalid_argument("UI copy destination does not match its owned extent");

  // The caller holds the destination for the synchronous commit. Tile
  // construction and all extent checks have finished before this write pass.
  for (unsigned row = 0; row < bottom - top; ++row) {
    const auto from = tile.pixels.begin() + std::size_t(top + row) * tile.width + left;
    const auto to = destination.pixels.begin() + std::size_t(y + row) * destination.width + x;
    if (copy[14] == UINT32_MAX) {
      std::copy_n(from, width, to);
    } else {
      for (unsigned col = 0; col < width; ++col)
        if (from[col] != copy[14])
          to[col] = from[col];
    }
  }
}
}
