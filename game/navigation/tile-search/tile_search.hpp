#pragma once

#include "simulation/world.hpp"
#include <queue>
#include <unordered_map>

namespace mnm::game {

enum class TileSearchStatus { pending, reached, unreachable };

struct TileSearchSlice {
    TileSearchStatus status;
    // Frontier entries consumed this slice, including obsolete entries.
    std::uint32_t work;
};

// An owned search over a fixed terrain/profile view. The provider supplies the
// full step legality and positive cost, or zero for a blocked directed step.
// It must keep the same answers across slices. Replace the search when that
// view changes. The planner retains coordinates and costs, not world pointers.
class TileSearch {
public:
    using StepCost = std::function<std::uint32_t(Point from, Point to)>;

    TileSearch(Point dimensions, bool wrapXY, Point start, Point goal, StepCost stepCost);
    TileSearchSlice advance(std::uint32_t budget);
    // The complete route after reaching the goal, excluding the start cell.
    std::vector<Point> route() const;

private:
    using Cell = std::uint32_t;
    struct Node {
        std::uint64_t cost;
        Cell parent;
    };
    struct Entry {
        std::uint64_t estimate, order, cost;
        Cell cell;
    };
    struct Later {
        bool operator()(const Entry& a, const Entry& b) const;
    };

    Cell cell(Point point) const;
    Point point(Cell cell) const;
    std::uint64_t heuristic(Point from) const;
    void expand(const Entry& entry);
    void offer(Cell cell, Cell parent, Point position, std::uint64_t cost);

    Point dimensions_, goal_;
    bool wrapXY_;
    StepCost stepCost_;
    Cell startCell_, goalCell_;
    std::uint64_t nextOrder_ = 0;
    TileSearchStatus status_ = TileSearchStatus::pending;
    std::unordered_map<Cell, Node> nodes_;
    std::priority_queue<Entry, std::vector<Entry>, Later> frontier_;
};

}
