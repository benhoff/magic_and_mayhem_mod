#pragma once

#include "../../renderer/canvas_sequence.hpp"
#include "../../protocols/include/mnm/hud_composition_v3.h"

namespace mnm::legacy {

// The original nine-frame direct RGB565 tooltip panel. The tiled center
// defines the entire image before the four sides and four corners are drawn.
// The caller can draw text into the complete panel and publish it in order.
render::Image composeHudTooltipPanel(const std::vector<std::uint8_t>& atlas,
                                    unsigned width, unsigned height);

}
