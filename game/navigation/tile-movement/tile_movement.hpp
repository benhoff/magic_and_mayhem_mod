#pragma once

#include "simulation/movement.hpp"

namespace mnm::game {

// Opt-in, sealed-boundary ground planner for MovementSession. Allocate a
// separate instance for each session. The World owns the committed progress.
std::shared_ptr<const MovementPlanner> makeTileMovementPlanner();

}
