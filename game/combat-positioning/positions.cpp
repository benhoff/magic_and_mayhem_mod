#include "positions.hpp"
#include <algorithm>
#include <numeric>
#include <tuple>

namespace mnm::game::combat_positioning {
namespace {
int wrap(int x, int size) { x %= size; return x < 0 ? x + size : x; }
int delta(int a, int b, int size) {
    int d = a - b;
    if (d > size / 2) d -= size;
    if (d < -size / 2) d += size;
    return d;
}
bool canonical(Cell p, Footprint f, Cell d) {
    return p.x >= 0 && p.x < d.x && p.y >= 0 && p.y < d.y && p.z >= 0 &&
        f.width >= 1 && f.width <= 2 && f.height >= 1 && f.height <= 5 &&
        p.z <= d.z - int(f.height);
}
bool overlap(Cell a, Footprint af, Cell b, Footprint bf, Cell d) {
    if (a.z + int(af.height) <= b.z || b.z + int(bf.height) <= a.z) return false;
    const auto x = delta(a.x, b.x, d.x), y = delta(a.y, b.y, d.y);
    return x < int(bf.width) && x > -int(af.width) &&
        y < int(bf.width) && y > -int(af.width);
}
std::vector<Cell> perimeter(const Attacker& a, const Target& t, Cell d) {
    std::vector<Cell> cells;
    const int low = -int(a.footprint.width), high = int(t.footprint.width);
    for (int y = low; y <= high; ++y) for (int x = low; x <= high; ++x) {
        if (x != low && x != high && y != low && y != high) continue;
        Cell p{wrap(t.position.x + x, d.x), wrap(t.position.y + y, d.y), t.position.z};
        if (std::find(cells.begin(), cells.end(), p) == cells.end()) cells.push_back(p);
    }
    return cells;
}
bool contains(const std::vector<Cell>& cells, Cell p) {
    return std::find(cells.begin(), cells.end(), p) != cells.end();
}
bool compatible(const Plan* p, const Request& r) {
    if (!p || p->session != r.session || !(p->dimensions == r.dimensions) ||
        !(p->target.identity == r.target.identity) || !(p->target.position == r.target.position) ||
        !(p->target.footprint == r.target.footprint) || p->assignments.size() > maxAttackers) return false;
    for (unsigned i = 0; i < p->assignments.size(); ++i) {
        if (!p->assignments[i].actor.generation) return false;
        for (unsigned j = 0; j < i; ++j)
            if (p->assignments[i].actor.slot == p->assignments[j].actor.slot) return false;
    }
    return true;
}
void validate(const Request& r, const Services& s) {
    if (!r.session || !r.target.identity.generation || r.attackers.empty() ||
        r.attackers.size() > maxAttackers || r.providerBudget > maxProviderCalls ||
        r.dimensions.x < 4 || r.dimensions.x > 256 || r.dimensions.y < 4 ||
        r.dimensions.y > 256 || r.dimensions.z < 1 || r.dimensions.z > 32 ||
        !canonical(r.target.position, r.target.footprint, r.dimensions) ||
        !s.standing || !s.attackReach || !s.approach)
        throw std::invalid_argument("unsupported combat position request");
    for (unsigned i = 0; i < r.attackers.size(); ++i) {
        const auto& a = r.attackers[i];
        if (!a.identity.generation || !a.order || a.identity.slot == r.target.identity.slot ||
            !canonical(a.position, a.footprint, r.dimensions) ||
            (!r.crossLayerApproach && a.position.z != r.target.position.z) ||
            overlap(a.position, a.footprint, r.target.position, r.target.footprint, r.dimensions))
            throw std::invalid_argument("unsupported combat attacker snapshot");
        for (unsigned j = 0; j < i; ++j)
            if (a.identity.slot == r.attackers[j].identity.slot ||
                overlap(a.position, a.footprint, r.attackers[j].position,
                        r.attackers[j].footprint, r.dimensions))
                throw std::invalid_argument("duplicate or overlapping combat attackers");
    }
}
}
Plan allocate(const Request& r, const Services& services, const Plan* previous) {
    validate(r, services);
    Plan result{r.session, r.dimensions, r.target, {}, 0};
    const auto count = r.attackers.size();
    std::vector<std::vector<Cell>> candidates;
    // Cache each admitted candidate across holding/retention/new assignment passes.
    std::vector<std::vector<int>> admitted;
    for (const auto& a : r.attackers) {
        candidates.push_back(perimeter(a, r.target, r.dimensions));
        auto& cells = candidates.back();
        if (r.crossLayerApproach && r.largeTargetAdjacentLayers && r.target.footprint.width == 2) {
            const auto ringSize = cells.size();
            cells.reserve(3 * ringSize + 1);
            for (int dz : {-1, 1}) {
                const int z = r.target.position.z + dz;
                for (std::size_t j = 0; j < ringSize; ++j) {
                    const Cell candidate{cells[j].x, cells[j].y, z};
                    if (canonical(candidate, a.footprint, r.dimensions)) cells.push_back(candidate);
                }
            }
        }
        // Retain an already usable current contact at another height. This is
        // not a new unchecked endpoint; all standing/reach checks still apply.
        if (r.crossLayerApproach && a.position.z != r.target.position.z) {
            Cell projected{a.position.x, a.position.y, r.target.position.z};
            if (contains(cells, projected) && !contains(cells, a.position)) cells.push_back(a.position);
        }
        admitted.emplace_back(cells.size(), -1);
        result.assignments.push_back({a.identity, a.order, a.footprint, Status::waiting,
                                      WaitReason::noAdmittedPosition, {}});
    }
    std::vector<unsigned> priority(count);
    std::iota(priority.begin(), priority.end(), 0);
    std::sort(priority.begin(), priority.end(), [&](unsigned i, unsigned j) {
        const auto& a = r.attackers[i]; const auto& b = r.attackers[j];
        if (a.footprint.width != b.footprint.width) return a.footprint.width > b.footprint.width;
        if (a.footprint.height != b.footprint.height) return a.footprint.height > b.footprint.height;
        return a.identity.slot < b.identity.slot;
    });
    const auto conflict = [&](unsigned i, Cell p) {
        for (unsigned j = 0; j < count; ++j)
            if (j != i && result.assignments[j].position &&
                overlap(p, r.attackers[i].footprint, *result.assignments[j].position,
                        r.attackers[j].footprint, r.dimensions)) return true;
        return false;
    };
    const auto check = [&](unsigned i, Cell p) {
        const auto& a = r.attackers[i];
        if (!canonical(p, a.footprint, r.dimensions) || !contains(candidates[i], p)) return false;
        const auto index = std::find(candidates[i].begin(), candidates[i].end(), p) - candidates[i].begin();
        auto& cached = admitted[i][index];
        if (cached >= 0) return cached != 0;
        const auto call = [&](const auto& provider) {
            if (result.providerCalls == r.providerBudget) throw BudgetExhausted();
            ++result.providerCalls;
            return provider(a, r.target, p);
        };
        const bool accepted = call(services.standing) && call(services.attackReach) &&
            (p == a.position || call(services.approach));
        cached = accepted ? 1 : 0;
        return accepted;
    };
    const auto assign = [&](unsigned i, Cell p, Status status) {
        auto& out = result.assignments[i]; out.position = p; out.status = status; out.wait = WaitReason::none;
    };
    // An existing usable melee position outranks every planned arrival.
    for (auto i : priority) if (check(i, r.attackers[i].position))
        assign(i, r.attackers[i].position, Status::holding);
    if (compatible(previous, r)) for (auto i : priority) {
        if (result.assignments[i].position) continue;
        const auto& a = r.attackers[i];
        for (const auto& old : previous->assignments) {
            if (!(old.actor == a.identity) || old.order != a.order || !(old.footprint == a.footprint) ||
                (old.status != Status::holding && old.status != Status::retained && old.status != Status::assigned) ||
                !old.position) continue;
            if (check(i, *old.position) && !conflict(i, *old.position)) assign(i, *old.position, Status::retained);
        }
    }
    for (auto i : priority) {
        if (result.assignments[i].position) continue;
        auto cells = candidates[i];
        const auto score = [&](Cell p) {
            const auto from = r.attackers[i].position;
            const int x = delta(p.x, from.x, r.dimensions.x), y = delta(p.y, from.y, r.dimensions.y);
            const int dz = p.z - from.z;
            return std::make_tuple(p.z != r.target.position.z, x*x + y*y,
                                   dz*dz, p.y, p.x, p.z);
        };
        std::sort(cells.begin(), cells.end(), [&](Cell a, Cell b) { return score(a) < score(b); });
        for (auto p : cells) {
            if (!check(i, p)) continue;
            if (conflict(i, p)) { result.assignments[i].wait = WaitReason::assignedSpaceOccupied; continue; }
            assign(i, p, Status::assigned);
            break;
        }
    }
    return result;
}
}
