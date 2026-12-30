#include "source_decision.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
namespace mnm::reconstruction::combat {
void validateOwnerSourceDecision(const OwnerSourceDecision &s) {
  if (s.stage > 5 ||
      (s.winner != -1 && s.winner != 0 && s.winner != 2 && s.winner != 4) ||
      !std::isfinite(s.bias) || s.bias < -2 || s.bias > 0 ||
      !std::isfinite(s.winningBias) || s.winningBias < -2 || s.winningBias > 0)
    throw std::invalid_argument("source decision state");
}
std::vector<unsigned>
ownerSourceSplitMembers(const OwnerSourceDecisionInputs &i,
                        unsigned maxMembers) {
  const unsigned cap = std::clamp(maxMembers, 3u, 125u);
  if (i.members.size() < 2 || i.members.size() > cap ||
      i.speeds.size() != i.members.size())
    throw std::invalid_argument("source decision partition domain");
  // 423590 inserts speed->traversal-index into a unique-key tree. Equal
  // speeds retain the first inserted actor, rather than another rank entry.
  std::array<unsigned, 125> order{};
  std::array<int, 125> keys{};
  std::size_t count = 0;
  for (unsigned j = 0; j < i.members.size(); ++j) {
    const int spd = i.speeds[j];
    if (std::find(keys.begin(), keys.begin() + std::ptrdiff_t(count), spd) ==
        keys.begin() + std::ptrdiff_t(count)) {
      keys[count] = spd;
      order[count] = j;
      ++count;
    }
  }
  const auto orderEnd = order.begin() + std::ptrdiff_t(count);
  std::stable_sort(order.begin(), orderEnd, [&](unsigned a, unsigned b) {
    return i.speeds[a] > i.speeds[b];
  });
  const std::size_t half = (count + 1u) / 2u;
  std::sort(order.begin(), order.begin() + std::ptrdiff_t(half));
  std::vector<unsigned> out;
  out.reserve(half);
  for (std::size_t k = 0; k < half; ++k)
    out.push_back(i.members[order[k]]);
  return out;
}
void validateOwnerSourceDecisionInputs(const OwnerSourceDecisionInputs &i,
                                       unsigned maxMembers) {
  const unsigned cap = std::clamp(maxMembers, 3u, 125u);
  const std::size_t total = i.members.size() + i.otherMembers.size();
  if (i.members.empty() || total > cap || i.members.size() != i.speeds.size() ||
      (i.otherTask && i.otherMembers.empty()))
    throw std::invalid_argument("source decision input domain");
  if (total > 1u) {
    std::array<unsigned, 125> unique{};
    auto pos = std::copy(i.members.begin(), i.members.end(), unique.begin());
    pos = std::copy(i.otherMembers.begin(), i.otherMembers.end(), pos);
    std::sort(unique.begin(), pos);
    if (std::adjacent_find(unique.begin(), pos) != pos)
      throw std::invalid_argument("source decision input domain");
  }
  if (i.otherTask)
    validateOwnerPreviousTask(*i.otherTask);
}
Cell ownerSourceCenter(const std::vector<Cell> &points, Extent d,
                       unsigned maxMembers) {
  const unsigned cap = std::clamp(maxMembers, 3u, 125u);
  if (points.empty() || points.size() > cap || d.x < 1 || d.y < 1 || d.z < 1 ||
      d.x > 1024 || d.y > 1024 || d.z > 1024)
    throw std::invalid_argument("source center domain");
  Cell out{};
  int count = 0;
  for (auto p : points) {
    if (p.x < 0 || p.x >= d.x || p.y < 0 || p.y >= d.y || p.z < 0 || p.z >= d.z)
      throw std::invalid_argument("source center position");
    ++count;
    out.x += (p.x - out.x) / count;
    out.y += (p.y - out.y) / count;
    out.z += (p.z - out.z) / count;
  }
  return out;
}
int ownerSourceDistance(const std::vector<Cell> &a, const std::vector<Cell> &b,
                        Extent d, unsigned maxMembers) {
  const auto x = ownerSourceCenter(a, d, maxMembers),
             y = ownerSourceCenter(b, d, maxMembers);
  int dx = std::abs(x.x - y.x), dy = std::abs(x.y - y.y), dz = x.z - y.z;
  dx = std::min(dx, d.x - dx);
  dy = std::min(dy, d.y - dy);
  return dx * dx + dy * dy + dz * dz;
}
bool replaceOwnerSourceTask(float candidate, const OwnerPreviousTask *old,
                            int tick, const OwnerReplacementPolicy &policy) {
  if (candidate <= 1)
    return replaceOwnerTask(candidate, old, tick, policy);
  validateOwnerReplacementPolicy(policy);
  if (!std::isfinite(candidate) || candidate > 3 || tick < 0)
    throw std::invalid_argument("source commit value");
  if (!old)
    return true;
  validateOwnerPreviousTask(*old);
  if (tick < old->started)
    throw std::invalid_argument("source commit time");
  if (old->completed)
    return true;
  if (old->weighted)
    return false;
  const long double denominator =
      1.L - static_cast<long double>(candidate) * old->value;
  if (denominator > 0 &&
      (static_cast<long double>(candidate) - old->value) / denominator >
          policy.improvement)
    return true;
  if (old->value >= 1)
    return false;
  const double age = double(static_cast<long double>(tick - old->started) /
                            (old->expires - old->started));
  return std::pow(double(ownerTaskProgress(*old, policy)), age) < policy.expiry;
}
std::optional<unsigned>
chooseOwnerMergeCandidate(std::vector<OwnerMergeCandidate> candidates,
                          RandomState &random) {
  if (candidates.size() > 128)
    throw std::invalid_argument("source merge candidate bound");
  std::array<unsigned, 128> seen;
  auto next = seen.begin();
  // Exact Chaos.exe 0x004c0446 (_Multi = 1, std::multimap<int, Source*>) +
  // 0x00423ce0..0x00423d20: preserve insertion order across equal distances and
  // keep the first two multimap entries (including equal-distance ties).
  const OwnerMergeCandidate *nearest = nullptr, *second = nullptr;
  for (const auto &candidate : candidates) {
    if (candidate.distance < 0 ||
        std::find(seen.begin(), next, candidate.source) != next)
      throw std::invalid_argument("source merge candidate domain");
    *next++ = candidate.source;
    if (!nearest || candidate.distance < nearest->distance) {
      second = nearest;
      nearest = &candidate;
    } else if (!second || candidate.distance < second->distance) {
      second = &candidate;
    }
  }
  if (!nearest)
    return {};
  const auto draw = nextRandom(random) & 0x7fffffffu;
  return second && (draw & 1u) ? second->source : nearest->source;
}

bool advanceOwnerSourceDecision(OwnerSourceDecision &s, OwnerTaskSelection &q,
                                const OwnerSourceDecisionInputs &i, int &budget,
                                RandomState &random,
                                const OwnerSourceDecisionServices &services,
                                unsigned maxMembers,
                                bool continueToSplitAfterMerge) {
  validateOwnerSourceDecision(s);
  validateOwnerSourceDecisionInputs(i, maxMembers);
  if (!services.select || budget < 0)
    throw std::invalid_argument("source decision services/budget");
  if (s.reset) {
    s = {};
    s.reset = false;
    s.stage = i.splitFirst && i.members.size() >= 2 ? 3 : 0;
    q = {};
    q.weighted = i.weighted;
  }
  while (s.stage < 5) {
    if (s.stage == 1) {
      if (services.chooseOther)
        services.chooseOther(random);
      if (i.otherMembers.empty()) {
        s.stage = (continueToSplitAfterMerge && i.members.size() >= 2) ? 3 : 5;
        continue;
      }
      // Partial shuffle consumes one draw even for the sole merge candidate.
      if (!services.chooseOther)
        (void)nextRandom(random);
      s.bias = -(i.otherTask ? i.otherTask->value + 1.f : 0.f);
      s.stage = 2;
    }
    if (s.stage == 3) {
      if (i.members.size() < 2) {
        s.stage = 5;
        continue;
      }
      s.bias = 0;
      s.stage = 4;
    }
    auto members = i.members;
    const OwnerPreviousTask *old = nullptr;
    if (s.stage == 2) {
      members.insert(members.end(), i.otherMembers.begin(),
                     i.otherMembers.end());
      old = i.otherTask ? &*i.otherTask : nullptr;
    } else if (s.stage == 4)
      members = ownerSourceSplitMembers(i, maxMembers);
    const bool changed =
        services.select(members, true, s.bias, old, s.stage == 2, budget);
    if (changed) {
      s.winner = int(s.stage);
      s.winningBias = s.bias;
    }
    // 423590 tests budget before moving its stage cursor, even if the
    // evaluator sweep just completed on the last unit.
    if (budget < 1)
      return false;
    if (!q.reset)
      throw std::invalid_argument("source evaluator yielded with spare budget");
    if (s.stage == 0)
      s.stage = 1;
    else if (s.stage == 2)
      s.stage = (continueToSplitAfterMerge && i.members.size() >= 2) ? 3 : 5;
    else
      s.stage = 5;
  }
  return true;
}
} // namespace mnm::reconstruction::combat
