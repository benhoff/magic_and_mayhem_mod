#include "navigation/tile-search/tile_search.hpp"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>

using mnm::game::Point;
using mnm::game::TileSearch;
using mnm::game::TileSearchStatus;

namespace {

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

constexpr std::uint64_t unreachable = std::numeric_limits<std::uint64_t>::max();

// Independent reference over explicit edge pairs. It does not use the
// planner's neighbor generation, heuristic, or priority ordering.
std::vector<std::uint64_t> reference(const std::vector<Point>& cells, std::size_t start,
                                      const TileSearch::StepCost& step) {
    std::vector<std::uint64_t> distances(cells.size(), unreachable);
    std::vector<bool> settled(cells.size());
    distances[start] = 0;
    for (std::size_t i = 0; i < cells.size(); ++i) {
        auto best = cells.size();
        for (std::size_t candidate = 0; candidate < cells.size(); ++candidate) {
            if (!settled[candidate] && distances[candidate] != unreachable &&
                (best == cells.size() || distances[candidate] < distances[best])) {
                best = candidate;
            }
        }
        if (best == cells.size()) break;
        settled[best] = true;
        for (std::size_t to = 0; to < cells.size(); ++to) {
            const auto cost = step(cells[best], cells[to]);
            if (cost) distances[to] = std::min(distances[to], distances[best] + cost);
        }
    }
    return distances;
}

unsigned compareMap(Point dimensions, bool wrapXY) {
    std::vector<Point> cells;
    for (int z = 0; z < dimensions.z; ++z) {
        for (int y = 0; y < dimensions.y; ++y) {
            for (int x = 0; x < dimensions.x; ++x) cells.push_back({x, y, z});
        }
    }
    const auto weight = [=](Point from, Point to) -> std::uint32_t {
        int dx = std::abs(from.x - to.x);
        int dy = std::abs(from.y - to.y);
        if (wrapXY) {
            dx = std::min(dx, dimensions.x - dx);
            dy = std::min(dy, dimensions.y - dy);
        }
        const int dz = std::abs(from.z - to.z);
        if (from == to || dx > 1 || dy > 1 || dz > 1) return 0;
        const int source = from.x + 7 * from.y + 13 * from.z;
        const int target = to.x + 7 * to.y + 13 * to.z;
        if (target == 14 || (source + 3 * target) % 4 == 0) return 0;
        return 1 + (source + 5 * target) % 11;
    };

    unsigned tested = 0;
    for (std::size_t i = 0; i < cells.size(); ++i) {
        const auto expected = reference(cells, i, weight);
        for (std::size_t j = 0; j < cells.size(); ++j) {
            const auto start = cells[i];
            const auto goal = cells[j];
            unsigned probes = 0;
            TileSearch sliced(dimensions, wrapXY, start, goal, [&](Point from, Point to) {
                ++probes;
                return weight(from, to);
            });
            const auto first = sliced.advance(0);
            check(first.work == 0 && probes == 0, "zero slice used work");
            auto result = first;
            unsigned totalWork = 0;
            while (result.status == TileSearchStatus::pending) {
                probes = 0;
                result = sliced.advance(1);
                check(result.work == 1 && probes <= 26, "one-item slice exceeded work");
                totalWork += result.work;
                check(totalWork <= 1 + 26 * cells.size(), "sliced search did not finish");
            }
            TileSearch full(dimensions, wrapXY, start, goal, weight);
            const auto unsliced = full.advance(1 + 26 * cells.size());
            check(unsliced.status == result.status && unsliced.work == totalWork,
                  "slice partition changed result or work");
            check(sliced.advance(10).work == 0, "terminal search continued");
            if (expected[j] == unreachable) {
                check(result.status == TileSearchStatus::unreachable, "false reachable");
            } else {
                check(result.status == TileSearchStatus::reached, "missed reachable route");
                const auto route = sliced.route();
                check(route == full.route(), "slice partition changed tie-breaking");
                std::uint64_t actual = 0;
                auto from = start;
                for (const auto to : route) {
                    const auto cost = weight(from, to);
                    check(cost > 0, "route contains a blocked or nonadjacent step");
                    actual += cost;
                    from = to;
                }
                check(from == goal && actual == expected[j], "route differs from oracle optimum");
            }
            ++tested;
        }
    }
    return tested;
}

void edgeCases() {
    const auto one = [](Point, Point) { return 1U; };
    TileSearch sealed({7, 1, 1}, false, {0, 0, 0}, {6, 0, 0}, one);
    TileSearch wrapped({7, 1, 1}, true, {0, 0, 0}, {6, 0, 0}, one);
    check(sealed.advance(10).status == TileSearchStatus::reached && sealed.route().size() == 6,
          "sealed edge crossed the seam");
    check(wrapped.advance(2).status == TileSearchStatus::reached && wrapped.route().size() == 1,
          "wrapped edge did not cross the seam");

    unsigned narrowProbes = 0;
    TileSearch narrow({1, 2, 1}, true, {}, {0, 1, 0}, [&](Point from, Point to) {
        ++narrowProbes;
        check(from != to, "wrapped self edge");
        return 1U;
    });
    check(narrow.advance(1).status == TileSearchStatus::pending && narrowProbes == 1,
          "narrow wrapped axis generated duplicate edges");

    TileSearch expensive({4, 1, 1}, false, {}, {3, 0, 0}, [](Point, Point) {
        return std::numeric_limits<std::uint32_t>::max();
    });
    check(expensive.advance(10).status == TileSearchStatus::reached && expensive.route().size() == 3,
          "large step costs overflowed");

    bool refused = false;
    try {
        TileSearch invalid({0, 1, 1}, true, {}, {}, one);
    } catch (const std::invalid_argument&) {
        refused = true;
    }
    check(refused, "empty map admitted");

    bool failed = false;
    TileSearch retry({3, 3, 1}, false, {1, 1, 0}, {2, 2, 0}, [&](Point, Point to) {
        if (!failed && to == Point{1, 0, 0}) {
            failed = true;
            throw std::runtime_error("fixture interrupted");
        }
        return 1U;
    });
    bool interrupted = false;
    try {
        (void)retry.advance(1);
    } catch (const std::runtime_error&) {
        interrupted = true;
    }
    check(interrupted && failed, "provider interruption was lost");
    check(retry.advance(20).status == TileSearchStatus::reached &&
          retry.route() == std::vector<Point>{{2, 2, 0}}, "interrupted frontier did not recover");
}

}

int main() {
    try {
        edgeCases();
        const auto tested = compareMap({5, 4, 3}, false) + compareMap({5, 4, 3}, true) +
                            compareMap({2, 3, 2}, true);
        std::cout << tested << " weighted layered routes matched the independent oracle\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
