#pragma once

#include "../combat/control.hpp"
#include "../combat/melee.hpp"
#include <cmath>
#include <limits>
#include <stdexcept>

namespace mnm::reconstruction::combat::campaign_detail {

inline int signedWord(std::uint32_t word) {
  if (word <= std::uint32_t(std::numeric_limits<std::int32_t>::max()))
    return int(word);
  return -1 - int(~word);
}

inline int wrap(int coordinate, int extent) {
  if (extent <= 0)
    throw std::invalid_argument("campaign task map dimensions");
  const int remainder = coordinate % extent;
  return remainder < 0 ? remainder + extent : remainder;
}

inline Cell wrapped(Cell point, Extent dimensions) {
  return {wrap(point.x, dimensions.x), wrap(point.y, dimensions.y), point.z};
}

inline bool wizardKind(unsigned kind) {
  return kind == 0 || kind == 24 || kind == 25 || kind == 26;
}

inline double exponential(RandomState &random, double mean) {
  const auto word = nextRandom(random) & 0x7fffffffu;
  if (!word)
    throw std::invalid_argument("campaign task zero exponential draw");
  return -mean * std::log(double(word) * 0x1p-31);
}

inline int truncate(double value) {
  if (!std::isfinite(value) || value < double(std::numeric_limits<std::int32_t>::min()) ||
      value >= 1.0 + double(std::numeric_limits<std::int32_t>::max()))
    throw std::invalid_argument("campaign task integer range");
  return int(value);
}

} // namespace mnm::reconstruction::combat::campaign_detail
