#pragma once
#include "../combat-positioning/positions.hpp"

namespace mnm::game::combat_approach {
namespace positions = combat_positioning;
constexpr unsigned maxRouteWork = 4096;
enum class Verdict { reachable, blocked, pending };
struct RouteResult {
    Verdict verdict = Verdict::pending;
    unsigned work = 0;
};
struct Services {
    std::function<bool(const positions::Attacker&, const positions::Target&, positions::Cell)> standing;
    std::function<bool(const positions::Attacker&, const positions::Target&, positions::Cell)> attackReach;
    // Offer is the remaining total update allowance. Charge actual search work,
    // including unsuccessful attempts. Reachable certifies the complete route to
    // this endpoint; a useful partial route alone is not that certificate.
    std::function<RouteResult(const positions::Attacker&, const positions::Target&,
                              positions::Cell, unsigned offer)> approach;
};
struct Request {
    positions::Request positions;
    // Nonzero semantic revision of ALL provider inputs/configuration: terrain,
    // occupants/reservations, eligibility, movement/reach parameters, etc.
    // Never reuse a revision for different inputs within the same session.
    std::uint64_t environment = 0;
    unsigned routeBudget = maxRouteWork;
};
enum class Phase { holding, approaching, blocked, waitingForSpace, planning };
struct Intent {
    positions::Identity actor;
    std::uint64_t order = 0;
    Phase phase = Phase::planning;
    // Only holding/approaching have a destination. Target intent stays in Result.
    std::optional<positions::Cell> destination;
};
struct Result {
    positions::Target target;
    std::vector<Intent> intents;
    unsigned providerCalls = 0, routeWork = 0;
    bool reused = false;
};
class Controller {
public:
    // One coherent same-layer stationary-target cohort, as admitted by positions.
    // Explicit calls only: no timers, orders, engine writes or travel scheduling.
    // Exceptions and invalid provider accounting leave the previous state intact.
    Result update(const Request&, const Services&);
    void clear() noexcept;
private:
    struct State {
        Request request;
        positions::Plan plan;
        Result result;
        bool reusable = false;
    };
    std::optional<State> state_;
};
}
