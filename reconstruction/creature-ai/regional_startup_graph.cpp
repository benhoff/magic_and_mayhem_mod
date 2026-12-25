#include "regional_startup_graph.hpp"

#include <algorithm>
#include <cstdlib>
#include <map>
#include <stdexcept>
#include <set>
#include <tuple>

namespace mnm::reconstruction::combat {
namespace {

auto positionKey(Cell p) { return std::make_tuple(p.x, p.y, p.z); }

int wrap(int coordinate, int extent) {
    return (coordinate + extent) % extent;
}

int sectionEnd(int start, int span, int extent) {
    int end = start + span;
    if (end > extent)
        end -= extent;
    return end;
}

const RegionalStartupSection& sectionAt(Cell p, const std::vector<RegionalStartupSection>& sections,
                                        Extent d) {
    for (const auto& s : sections) {
        const int x1 = sectionEnd(s.x, s.width, d.x);
        const int y1 = sectionEnd(s.y, s.height, d.y);
        const bool inX = (s.width == d.x)
            ? true
            : (s.x <= x1 ? (p.x >= s.x && p.x < x1) : (p.x >= s.x || p.x < x1));
        const bool inY = (s.height == d.y)
            ? true
            : (s.y <= y1 ? (p.y >= s.y && p.y < y1) : (p.y >= s.y || p.y < y1));
        if (inX && inY)
            return s;
    }
    throw std::invalid_argument("Regional node outside the supplied section bounds");
}

bool onInnerBoundary(Cell p, const RegionalStartupSection& s, Extent d) {
    const int x1 = sectionEnd(s.x, s.width, d.x);
    const int y1 = sectionEnd(s.y, s.height, d.y);
    const int x = (s.rotation == 1 || s.rotation == 2) ? s.x : x1 - 1;
    const int y = (s.rotation == 2 || s.rotation == 3) ? s.y : y1 - 1;
    return p.x == x || p.y == y;
}

void reorderRegions(std::vector<NavigationRegion>& graph, unsigned capacity, Extent bounds) {
    std::vector<Cell> formerPositions;
    formerPositions.reserve(graph.size());
    for (const auto& node : graph)
        formerPositions.push_back(node.position);
    sortNavigationNodes(graph, capacity, bounds);

    std::map<std::tuple<int, int, int>, int> byPosition;
    for (unsigned i = 0; i < graph.size(); ++i)
        byPosition.emplace(positionKey(graph[i].position), i);
    for (auto& node : graph)
        for (auto& edge : node.connections)
            if (edge.cost)
                edge.destination = byPosition.at(positionKey(formerPositions.at(edge.destination)));
}

bool hasClearance(const NavigationRegion& node, unsigned category, bool wide) {
    return std::any_of(node.connections.begin(), node.connections.end(), [&](const auto& c) {
        return c.cost && c.clearance[category] && (!wide || c.clearance[category + 2]);
    });
}

bool hasPoint(const std::vector<NavigationRegion>& graph, Cell p) {
    // The original starts at the X lower-bound helper even during in-place
    // relocation, then stops on the first center beyond x+2.
    for (unsigned i = regionLowerBound(graph, p.x); i < graph.size(); ++i) {
        const auto center = graph[i].position;
        if (center.x > p.x + 2)
            break;
        if (center == p)
            return true;
    }
    return false;
}

void relocateRegionalNodes(std::vector<NavigationRegion>& graph,
                           const std::vector<RegionalStartupSection>& sections,
                           const RegionalGraphServices& services) {
    constexpr CreatureMovementParameters groundWide{1, 2, 0, 0, 1, 0, 0};
    constexpr CreatureMovementParameters groundNarrow{1, 1, 0, 0, 1, 0, 0};
    const auto bounds = services.dimensions;
    for (auto& node : graph) {
        const auto p = node.position;
        const bool free = !hasClearance(node, 0, false);
        if (!hasClearance(node, free ? 3 : 0, true))
            continue;
        const CreatureMovementParameters wide{1, 2, free, 0, 1, 0, 0};
        const CreatureMovementParameters narrow{1, 1, free, 0, 1, 0, 0};
        if (services.legal(p, wide))
            continue;

        const auto rotation = sectionAt(p, sections, bounds).rotation;
        const int x = p.x - (rotation == 1 || rotation == 2);
        const int y = p.y - (rotation == 2 || rotation == 3);
        // A successful replacement ends this node's Z/X/Y scan immediately.
        for (int z = std::max(1, p.z - 1); z <= p.z + 1 && z < bounds.z && node.position == p; ++z)
            for (int dx = 0; dx < 2 && node.position == p; ++dx)
                for (int dy = 0; dy < 2; ++dy) {
                    const Cell q{wrap(x + dx, bounds.x), wrap(y + dy, bounds.y), z};
                    if (!services.legal(q, wide) || (free && services.legal(q, groundWide)) ||
                        !services.legal(q, narrow) || (free && services.legal(q, groundNarrow)) ||
                        hasPoint(graph, q))
                        continue;
                    node.position = q;
                    break;
                }
    }
}

RegionConnection* connectionSlot(NavigationRegion& node, unsigned to) {
    auto existing = std::find_if(node.connections.begin(), node.connections.end(), [=](const auto& e) {
        return e.cost && e.destination == int(to);
    });
    if (existing != node.connections.end())
        return &*existing;
    auto empty = std::find_if(node.connections.begin(), node.connections.end(),
                              [](const auto& e) { return e.cost == 0; });
    return empty == node.connections.end() ? nullptr : &*empty;
}

void reconnectRegionalBoundaries(std::vector<NavigationRegion>& graph,
                                 const std::vector<RegionalStartupSection>& sections,
                                 const std::array<RegionalCreatureShape, 28>& shapes,
                                 const RegionalGraphServices& services) {
    constexpr CreatureMovementParameters sameSection{1, 2, 1, 3, 1, 0, 0};
    const auto d = services.dimensions;
    std::vector<const RegionalStartupSection*> membership;
    membership.reserve(graph.size());
    for (const auto& node : graph)
        membership.push_back(&sectionAt(node.position, sections, d));

    // 53bb40(1,1) preserves the graph and probes a subset of pairs. Use the
    // existing 53bb40 descriptor calculation on each admitted pair in ID order.
    std::vector<NavigationRegion> pair(2);
    for (unsigned i = 0; i < graph.size(); ++i)
        for (unsigned j = i + 1; j < graph.size(); ++j) {
            const auto a = graph[i].position, b = graph[j].position;
            const int x = std::abs(wrapped_difference(a.x, b.x, d.x));
            const int y = std::abs(wrapped_difference(a.y, b.y, d.y));
            if ((2 * std::max(x, y) + std::min(x, y)) / 2 >= 9)
                continue;
            const auto& section = *membership[i];
            if (membership[i] == membership[j] &&
                ((!onInnerBoundary(a, section, d) && !onInnerBoundary(b, section, d)) ||
                 !regionEdgeDistance(graph, i, j) ||
                 !services.legal(a, sameSection) || !services.legal(b, sameSection)))
                continue;

            pair[0].position = a;
            pair[1].position = b;
            buildNavigationConnections(pair, shapes, true, services);
            auto edge = pair[0].connections[0];
            if (!edge.cost)
                continue;
            auto* first = connectionSlot(graph[i], j);
            auto* second = connectionSlot(graph[j], i);
            if (first && second) {
                edge.destination = j;
                *first = edge;
                edge.destination = i;
                *second = edge;
            }
        }
}

} // namespace

void finalizeRegionalGraph(std::vector<NavigationRegion>& graph, unsigned capacity,
                           const std::vector<RegionalStartupSection>& sections,
                           const std::vector<Cell>& powerPoints,
                           const std::array<RegionalCreatureShape, 28>& shapes,
                           NavigationMaintenance& maintenance,
                           const RegionalGraphServices& services,
                           std::vector<int>* outPowerPointRegions,
                           bool skipOnFullCapacity) {
    const auto d = services.dimensions;
    if (graph.empty() || d.x < 2 || d.x > 128 || d.y < 2 || d.y > 128 ||
        d.z < 2 || d.z > 32 || d.z > d.x || capacity > 4096 || graph.size() > capacity ||
        (!skipOnFullCapacity && powerPoints.size() > capacity - graph.size()) ||
        !services.legal || !services.move || !services.route || !services.resumeRoute)
        throw std::invalid_argument("Invalid regional startup extent or capacity");
    for (const auto& section : sections)
        if (section.x < 0 || section.x >= d.x || section.y < 0 || section.y >= d.y ||
            section.width <= 0 || section.width > d.x ||
            section.height <= 0 || section.height > d.y || section.rotation > 3)
            throw std::invalid_argument("Invalid regional startup section");

    std::set<std::tuple<int, int, int>> positions;
    const auto validatePosition = [&](Cell p) {
        if (p.z < 0 || p.z >= d.z || !positions.emplace(positionKey(p)).second)
            throw std::invalid_argument("Invalid or repeated regional startup position");
        sectionAt(p, sections, d);
    };
    for (const auto& node : graph) {
        if (skipOnFullCapacity) {
            if (node.position.z < 0 || node.position.z >= d.z)
                throw std::invalid_argument("Invalid regional startup position");
            sectionAt(node.position, sections, d);
            positions.emplace(positionKey(node.position));
        } else {
            validatePosition(node.position);
        }
        for (const auto& edge : node.connections)
            if (edge.cost < 0 || (edge.cost && (edge.destination < 0 || unsigned(edge.destination) >= graph.size())))
                throw std::invalid_argument("Invalid regional startup connection");
    }
    std::vector<Cell> appendPoints;
    appendPoints.reserve(powerPoints.size());
    for (const auto p : powerPoints) {
        if (skipOnFullCapacity) {
            if (p.z < 0 || p.z >= d.z)
                continue;
            sectionAt(p, sections, d);
            if (positions.emplace(positionKey(p)).second)
                appendPoints.push_back(p);
        } else {
            validatePosition(p);
            appendPoints.push_back(p);
        }
    }

    auto staged = graph;
    auto pending = maintenance;
    for (const auto p : appendPoints) {
        // Exact Chaos.exe 0x0053f7ee: skip append when count >= capacity.
        if (staged.size() >= capacity)
            break;
        NavigationRegion node;
        node.position = p;
        for (auto& edge : node.connections)
            edge.destination = 0;
        staged.push_back(node);
        reconnectNavigationNode(staged, staged.size() - 1, shapes, services);
    }
    reorderRegions(staged, capacity, d);
    relocateRegionalNodes(staged, sections, services);
    reconnectRegionalBoundaries(staged, sections, shapes, services);
    while (navigationMaintenancePending(pending))
        maintainNavigationGraph(staged, shapes, pending, false, services);

    // Exact Chaos.exe 0x0053f8be: bind each Place of Power's post-finalization
    // region ID via lookupNavigationRegion (0x53d7d0, {h=4, w=1, movementKind=1}).
    if (outPowerPointRegions) {
        outPowerPointRegions->clear();
        outPowerPointRegions->reserve(powerPoints.size());
        const RegionalQuery query{{4, 1, 0, 1, 0, 0, 0}, false, false, false};
        RegionalServices lookupServices;
        lookupServices.legal = [&](Cell q) { return services.legal(q, query.movement); };
        lookupServices.line = [&](Cell a, Cell b) {
            return services.line ? services.line(a, b, query.movement) : false;
        };
        lookupServices.boundedRoute = [&](Cell a, Cell b) {
            int budget = 12;
            const auto path = services.route(a, b, query.movement, budget);
            return !path.empty() && path.back() == b;
        };
        lookupServices.danger = [](int) { return 0; };
        for (const auto p : powerPoints) {
            outPowerPointRegions->push_back(
                lookupNavigationRegion(staged, p, query, d, services.boundary, 0, 0,
                                       lookupServices));
        }
    }

    maintenance = std::move(pending);
    graph = std::move(staged);
}

} // namespace mnm::reconstruction::combat
