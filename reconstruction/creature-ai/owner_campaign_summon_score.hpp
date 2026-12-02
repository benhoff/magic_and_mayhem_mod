#pragma once

#include <algorithm>
#include <cstddef>

namespace mnm::reconstruction::combat::campaign_summon {

inline float clampScore(double score) {
  if (score > 1.0)
    return 1.f;
  const auto stored = float(score);
  // The lower bound compares the binary32 store and also clamps unordered values.
  return stored >= -1.f ? stored : -1.f;
}

inline double scoreProduct(double left, double right) {
  // Preserve the scalar rounding before addition on FMA hosts.
  volatile double rounded = left * right;
  return rounded;
}

inline float groupScore(float score, std::size_t members, std::size_t matching,
                        std::size_t choices) {
  if (!members)
    return score;
  const auto ideal = members / choices;
  const auto larger = std::max(matching, ideal);
  const auto imbalance = larger ? 100 - (100 * std::min(matching, ideal) / larger) : 100;
  constexpr double weight = 0x1.89374bc6a7efap-10;
  return clampScore(score + scoreProduct(imbalance, matching > ideal ? -weight : weight));
}

inline float enemyPenalty(float score) {
  return clampScore(double(score) - 0x1p-2);
}

} // namespace mnm::reconstruction::combat::campaign_summon
