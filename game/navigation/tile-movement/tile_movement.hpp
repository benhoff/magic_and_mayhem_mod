#pragma once

#include "simulation/movement.hpp"

namespace mnm::game {

// A regional view is an optional route hint for the same sealed terrain.
// Its revision identifies the exact view, including changes in availability.
class RegionalCorridors {
public:
    virtual ~RegionalCorridors()=default;
    virtual std::uint64_t revision() const=0;
    virtual std::vector<Point> corridor(Point from,Point to) const=0;
};

// Opt-in, sealed-boundary ground planner for MovementSession. Allocate a
// separate instance for each session. The World owns the committed progress.
std::shared_ptr<const MovementPlanner> makeTileMovementPlanner();
std::shared_ptr<const MovementPlanner> makeTileMovementPlanner(std::shared_ptr<const RegionalCorridors>);

}
