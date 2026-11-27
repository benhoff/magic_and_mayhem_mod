#include "tile_search.hpp"

#include <algorithm>
#include <cstdlib>
#include <limits>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace mnm::game {
namespace {

bool contains(Point dimensions, Point point) {
    return point.x >= 0 && point.x < dimensions.x &&
           point.y >= 0 && point.y < dimensions.y &&
           point.z >= 0 && point.z < dimensions.z;
}

int wrap(int value, int dimension) {
    return (value + dimension) % dimension;
}

int distance(int from, int to, int dimension, bool wraps) {
    const auto delta = std::abs(from - to);
    return wraps ? std::min(delta, dimension - delta) : delta;
}

// An axis of size one has no distinct wrapped neighbors. In size two, -1 and
// +1 reach the same cell and the provider describes one edge per cell pair.
int firstOffset(int size, bool wraps) {
    return wraps && size == 1 ? 0 : -1;
}

int lastOffset(int size, bool wraps) {
    return wraps && size <= 2 ? 0 : 1;
}

}

TileSearch::TileSearch(Point dimensions, bool wrapXY, Point start, Point goal, StepCost stepCost)
    : dimensions_(dimensions), goal_(goal), wrapXY_(wrapXY), stepCost_(std::move(stepCost)) {
    if (dimensions.x > 256 || dimensions.y > 256 || dimensions.z > 32 ||
        !contains(dimensions, start) || !contains(dimensions, goal) || !stepCost_) {
        throw std::invalid_argument("tile search dimensions, endpoints, or provider");
    }
    startCell_ = cell(start);
    goalCell_ = cell(goal);
    if (startCell_ == goalCell_) {
        status_ = TileSearchStatus::reached;
    } else {
        offer(startCell_, startCell_, start, 0);
    }
}

bool TileSearch::Later::operator()(const Entry& a, const Entry& b) const {
    return std::tie(a.estimate, a.order) > std::tie(b.estimate, b.order);
}

TileSearch::Cell TileSearch::cell(Point position) const {
    return (position.z * dimensions_.y + position.y) * dimensions_.x + position.x;
}

Point TileSearch::point(Cell position) const {
    const auto width = static_cast<Cell>(dimensions_.x);
    const auto height = static_cast<Cell>(dimensions_.y);
    return {static_cast<int>(position % width), static_cast<int>(position / width % height),
            static_cast<int>(position / width / height)};
}

std::uint64_t TileSearch::heuristic(Point from) const {
    // At most one step per axis per edge. Every legal edge costs at least one.
    return std::max({distance(from.x, goal_.x, dimensions_.x, wrapXY_),
                     distance(from.y, goal_.y, dimensions_.y, wrapXY_),
                     distance(from.z, goal_.z, dimensions_.z, false)});
}

void TileSearch::offer(Cell target, Cell parent, Point position, std::uint64_t cost) {
    auto node = nodes_.try_emplace(target, Node{std::numeric_limits<std::uint64_t>::max(), 0}).first;
    if (cost < node->second.cost) {
        frontier_.push({cost + heuristic(position), nextOrder_, cost, target});
        ++nextOrder_;
        node->second = {cost, parent};
    }
}

void TileSearch::expand(const Entry& entry) {
    const auto from = point(entry.cell);
    for (int dz = -1; dz <= 1; ++dz) {
        for (int dy = firstOffset(dimensions_.y, wrapXY_); dy <= lastOffset(dimensions_.y, wrapXY_); ++dy) {
            for (int dx = firstOffset(dimensions_.x, wrapXY_); dx <= lastOffset(dimensions_.x, wrapXY_); ++dx) {
                if (!dx && !dy && !dz) continue;
                Point to{from.x + dx, from.y + dy, from.z + dz};
                if (wrapXY_) {
                    to.x = wrap(to.x, dimensions_.x);
                    to.y = wrap(to.y, dimensions_.y);
                }
                if (!contains(dimensions_, to)) continue;
                const auto cost = stepCost_(from, to);
                if (cost) offer(cell(to), entry.cell, to, entry.cost + cost);
            }
        }
    }
}

TileSearchSlice TileSearch::advance(std::uint32_t budget) {
    if (status_ != TileSearchStatus::pending) return {status_, 0};
    std::uint32_t work = 0;
    while (!frontier_.empty() && work < budget) {
        const auto entry = frontier_.top();
        if (entry.cost == nodes_.at(entry.cell).cost) {
            if (entry.cell == goalCell_) {
                status_ = TileSearchStatus::reached;
                return {status_, work + 1};
            }
            // The consistent heuristic and FIFO ties keep this entry at the
            // front until expansion finishes, including a provider retry.
            expand(entry);
        }
        frontier_.pop();
        ++work;
    }
    if (frontier_.empty()) status_ = TileSearchStatus::unreachable;
    return {status_, work};
}

std::vector<Point> TileSearch::route() const {
    if (status_ != TileSearchStatus::reached) {
        throw std::logic_error("tile search has no completed route");
    }
    std::vector<Point> route;
    for (auto current = goalCell_; current != startCell_; current = nodes_.at(current).parent) {
        route.push_back(point(current));
    }
    std::reverse(route.begin(), route.end());
    return route;
}

}
