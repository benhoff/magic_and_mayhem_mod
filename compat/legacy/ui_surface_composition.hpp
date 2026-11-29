#pragma once
#include "canvas_producers.hpp"

namespace mnm::legacy {
struct UiSurfaceComposition {
  render::Image surface;
  render::Image output;
};

// A bounded, closed RGB565 producer sequence for one UI surface and its final
// copy. The only external input is the encoded artwork resolver. Both images
// stay private until the entire sequence, including the copy, succeeds.
UiSurfaceComposition composeUiSurface(
    const std::vector<std::uint8_t> &packet,
    std::function<std::vector<std::uint8_t>(const std::string &)> source);

// Compose into the caller's current, exclusively owned RGB565 CPU image.
// The packet declares the destination's identity and extent and contains no
// destination fills. Only the validated copy footprint is written. Admission
// and source construction finish before the destination is changed.
void composeUiSurfaceInto(
    const std::vector<std::uint8_t> &packet,
    std::function<std::vector<std::uint8_t>(const std::string &)> source,
    std::uint32_t destinationId, render::Image &destination);
}
