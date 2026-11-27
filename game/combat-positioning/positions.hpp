#pragma once
#include <cstdint>
#include <functional>
#include <optional>
#include <stdexcept>
#include <vector>

namespace mnm::game::combat_positioning {
// Intentional offline policy; these are values, never engine/wire layouts.
constexpr unsigned maxAttackers = 32;
constexpr unsigned maxProviderCalls = 2048;
struct Cell {
    int x = 0, y = 0, z = 0;
    bool operator==(const Cell& b) const { return x == b.x && y == b.y && z == b.z; }
    bool operator!=(const Cell& b) const { return !(*this == b); }
};
struct Identity {
    std::uint32_t slot = 0, generation = 0;
    bool operator==(const Identity& b) const { return slot == b.slot && generation == b.generation; }
};
struct Footprint {
    unsigned width = 1, height = 1;
    bool operator==(const Footprint& b) const { return width == b.width && height == b.height; }
};
struct Target { Identity identity; Cell position; Footprint footprint; };
struct Attacker {
    Identity identity;
    std::uint64_t order = 0;
    Cell position;
    Footprint footprint;
};
enum class Status { holding, retained, assigned, waiting };
enum class WaitReason { none, noAdmittedPosition, assignedSpaceOccupied };
struct Assignment {
    Identity actor;
    std::uint64_t order = 0;
    Footprint footprint;
    Status status = Status::waiting;
    WaitReason wait = WaitReason::noAdmittedPosition;
    // Waiting has no destination: it is not a move or a waiting-area allocation.
    std::optional<Cell> position;
};
struct Request {
    std::uint64_t session = 0;
    Cell dimensions{64, 64, 8};
    Target target;
    std::vector<Attacker> attackers;
    unsigned providerBudget = maxProviderCalls;
    // Explicit extension: starts may differ in Z; new endpoints use target Z.
    bool crossLayerApproach = false;
    // With cross-layer approaches, try the neighboring layers of a wide target
    // when the base layer has no certified destination.
    bool largeTargetAdjacentLayers = false;
};
struct Plan {
    std::uint64_t session = 0;
    Cell dimensions;
    Target target;
    // Same order as Request::attackers, even though assignment priority is stable.
    std::vector<Assignment> assignments;
    unsigned providerCalls = 0;
};
struct Services {
    // Pure, deterministic checks over one immutable snapshot. standing checks the
    // whole footprint against terrain/fixed occupants; attackReach binds actual
    // reach; approach certifies the route from this actor to the candidate.
    // No route is inferred here. approach is unnecessary at the current position.
    std::function<bool(const Attacker&, const Target&, Cell)> standing;
    std::function<bool(const Attacker&, const Target&, Cell)> attackReach;
    std::function<bool(const Attacker&, const Target&, Cell)> approach;
};
class BudgetExhausted : public std::runtime_error {
public:
    BudgetExhausted() : std::runtime_error("combat position provider budget exhausted") {}
};
// Stationary ground snapshots: same layer by default; XY wraps, Z never wraps.
// Invalid inputs, exhausted budgets and provider exceptions return no partial
// plan. Prior output is read-only; stale lifetime/order/geometry bindings expire.
Plan allocate(const Request&, const Services&, const Plan* previous = nullptr);
}
