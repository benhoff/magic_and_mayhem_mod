#include "owner_task_probe.hpp"
#include <algorithm>
#include <array>
#include <climits>
#include <cstdint>
#include <stdexcept>
namespace mnm::reconstruction::combat {
namespace {
struct ProbeIndexScratch {
  std::array<std::uint32_t, 4096> recStamp{};
  std::array<int, 4096> pred{};
  std::array<std::uint32_t, 4096> seenStamp{};
  std::uint32_t gen = 0;
};
} // namespace
OwnerTaskProbeResult
advanceOwnerTaskProbe(OwnerTaskProbe &s, std::vector<NavigationRegion> &g,
                      int from, int to, const RegionalQuery &q, Extent d,
                      int &budget, const RegionalServices &services) {
  if (budget < 0 || s.remaining < 0 || s.remaining > 20 || g.size() > 4096 ||
      q.trafficPenalty)
    throw std::invalid_argument("owner task probe domain");
  if (s.result != OwnerTaskProbeResult::pending)
    return s.result;
  const int granted = std::min(budget, s.remaining);
  budget -= granted;
  s.remaining -= granted;
  // Pinned binary32 0.2; preserving its value avoids i386 constant folding.
  constexpr long double factor = 0x1.99999ap-3L;
  int expansions = int(static_cast<long double>(granted) / factor);
  std::array<int, 50> ignored{};
  const bool reached = searchNavigationRegions(
      g, from, to, q, d, ignored, expansions, false, s.search, services);
  s.path.clear();
  s.path.reserve(std::min<std::size_t>(s.search.records.size(), 64u));
  thread_local ProbeIndexScratch scratch;
  if (++scratch.gen == 0u) {
    scratch.recStamp.fill(0u);
    scratch.seenStamp.fill(0u);
    scratch.gen = 1u;
  }
  const std::uint32_t gen = scratch.gen;
  for (const auto &r : s.search.records) {
    if (r.node >= 0 && r.node < 4096 &&
        scratch.recStamp[std::size_t(r.node)] != gen) {
      scratch.recStamp[std::size_t(r.node)] = gen;
      scratch.pred[std::size_t(r.node)] = r.predecessor;
    }
  }
  for (int node = s.search.best;;) {
    if (node >= 0 && node < 4096) {
      if (scratch.seenStamp[std::size_t(node)] == gen)
        throw std::invalid_argument("owner probe predecessor cycle");
      scratch.seenStamp[std::size_t(node)] = gen;
    } else if (std::find(s.path.begin(), s.path.end(), node) != s.path.end()) {
      throw std::invalid_argument("owner probe predecessor cycle");
    }
    s.path.push_back(node);
    if (node == from)
      break;
    if (node >= 0 && node < 4096 &&
        scratch.recStamp[std::size_t(node)] == gen) {
      node = scratch.pred[std::size_t(node)];
    } else {
      const auto at =
          std::find_if(s.search.records.begin(), s.search.records.end(),
                       [&](const auto &r) { return r.node == node; });
      if (at == s.search.records.end())
        throw std::invalid_argument("owner probe missing predecessor");
      node = at->predecessor;
    }
  }
  const int refund =
      expansions > 0
          ? int(std::max(1.L, static_cast<long double>(expansions) * factor))
          : expansions;
  budget += refund;
  s.remaining += refund;
  if (budget > 0)
    s.result = reached && expansions > 0 ? OwnerTaskProbeResult::reached
                                         : OwnerTaskProbeResult::failed;
  return s.result;
}
void addOwnerTaskPath(OwnerTaskPathTotals &s, int cost, int speed,
                      int auxiliary, int danger, int risk) {
  const int travel = ownerTaskTravelTime(cost, speed);
  if (cost < 0 || travel == INT_MAX || auxiliary < 0 || danger < 0 ||
      risk < 0 || auxiliary > 100000000 || danger > 100000000 ||
      risk > 100000000 || s.travel < 0 || s.auxiliary < 0 || s.danger < 0 ||
      s.risk < 0 || s.auxiliary > INT_MAX - auxiliary ||
      s.danger > INT_MAX - danger)
    throw std::invalid_argument("owner member path accumulation domain");
  s.travel = std::max(s.travel, travel);
  s.auxiliary += auxiliary;
  s.danger += danger;
  s.risk = std::max(s.risk, risk);
}
int ownerTaskTravelTime(int cost, int speed) {
  const auto v = unsigned(cost);
  return speed > 0 ? int((((v >> 2) * 9u & 0xffffffu) << 7) / unsigned(speed))
                   : (cost ? INT_MAX : 0);
}
} // namespace mnm::reconstruction::combat
