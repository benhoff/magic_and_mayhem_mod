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
}
