#include "source_decision.hpp"

#include <algorithm>
#include <cassert>
#include <limits>
#include <random>
#include <stdexcept>

namespace model = mnm::reconstruction::combat;

static std::optional<unsigned>
sortedShortlist(std::vector<model::OwnerMergeCandidate> candidates,
                model::RandomState &random) {
  if (candidates.empty())
    return {};
  std::stable_sort(candidates.begin(), candidates.end(),
                   [](const auto &a, const auto &b) { return a.distance < b.distance; });
  const auto second = std::find_if(candidates.begin(), candidates.end(),
                                   [&](const auto &c) {
                                     return c.distance != candidates.front().distance;
                                   });
  auto draw = model::nextRandom(random) & 0x7fffffffu;
  if (second != candidates.end() && (draw % 2))
    return second->source;
  return candidates.front().source;
}

int main() {
  constexpr auto maximum = std::numeric_limits<unsigned>::max();
  constexpr auto far = std::numeric_limits<int>::max();
  std::mt19937 generator(0x423590);
  for (unsigned size = 0; size <= 128; ++size) {
    for (unsigned trial = 0; trial < 64; ++trial) {
      std::vector<model::OwnerMergeCandidate> candidates;
      for (unsigned i = 0; i < size; ++i) {
        // Exercise runs of equal keys, maximum distance and arbitrary source IDs.
        const auto distance = trial % 3 == 0 ? far : int(generator() % (trial + 1));
        candidates.push_back({maximum - i * 1597334677u, distance});
      }
      std::shuffle(candidates.begin(), candidates.end(), generator);
      auto expected = model::seedRandom(trial), actual = expected;
      assert(model::chooseOwnerMergeCandidate(candidates, actual) ==
             sortedShortlist(candidates, expected));
      assert(actual == expected);
    }
  }

  const std::vector<std::vector<model::OwnerMergeCandidate>> invalid{
      {{1, 0}, {2, 5}, {1, 17}}, {{1, 0}, {2, 5}, {3, -1}},
      std::vector<model::OwnerMergeCandidate>(129)};
  for (const auto &candidates : invalid) {
    auto before = model::seedRandom(0), after = before;
    try {
      model::chooseOwnerMergeCandidate(candidates, after);
      assert(false);
    } catch (const std::invalid_argument &) {
      assert(after == before);
    }
  }
}
