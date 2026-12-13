#pragma once

#include "../../protocols/include/mnm/owner_selector_v1.h"
#include <cmath>
#include <cstring>
#include <limits>

namespace mnm::reconstruction::combat {
namespace selector {
static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559 &&
              std::numeric_limits<double>::digits == 53);

inline float number(uint32_t bits) {
  float value;
  std::memcpy(&value, &bits, sizeof value);
  return value;
}

inline uint32_t bits(float value) {
  uint32_t result;
  std::memcpy(&result, &value, sizeof result);
  return result;
}

// The admitted x87 mode rounds arithmetic to 53 significand bits. Compare
// the sum before its separate binary32 spill, including around exact one.
inline MnmSelectorResult rank(const MnmSelectorInput &in) {
  const float raw = number(in.score), bias = number(in.bias);
  const float best = number(in.best), weight = number(in.weight);
  if (!std::isfinite(raw) || !std::isfinite(bias) || !std::isfinite(best) ||
      !std::isfinite(weight) || weight < 0 || in.ties >= 0x7fffffffu ||
      in.draw > 0x7fffffffu || in.save > 1 || in.reject_one > 1 || in.weighted > 1)
    return {};
  MnmSelectorResult out{SELECTOR_RANK, in.slot, 0, 0, in.score, in.best,
                        in.ties, in.weight, 0, 0};
  if (in.reject_one && raw == 1)
    return out;
  const double value = double(raw) + bias;
  if (std::abs(value) > std::numeric_limits<float>::max())
    return {};
  const float stored = float(value);
  out.score = bits(stored);
  if (in.weighted && value != 1 && best != 1) {
    const double increment = value > -1 ? 1 : 0;
    const float total = float(double(weight) + increment);
    out.weight = bits(total);
    out.consume = total != 0;
    out.save = in.save && (!out.consume || double(in.draw) * 0x1p-31 < increment / total);
    // In this branch the save callback sees the previous best.
    if (out.save && stored > best)
      out.best = out.score;
  } else if (value >= best) {
    out.ties = value > best ? 1 : in.ties + 1;
    out.consume = 1;
    if (in.draw % out.ties == 0) {
      out.best = out.score;
      out.save = in.save;
    }
  }
  return out;
}

inline MnmSelectorResult advance(const MnmSelectorInput &in) {
  if (in.count > 256 || in.slot > in.count || in.root > 1 || in.reset > 1 ||
      (in.event != SELECTOR_BEGIN && (in.reset || in.slot == in.count)))
    return {};
  if (in.event == SELECTOR_OFFER)
    return rank(in);
  MnmSelectorResult out{};
  out.slot = in.slot;
  if (in.event == SELECTOR_BEGIN) {
    if (in.reset) {
      out.slot = 0;
      out.prepare = in.count != 0;
      out.debit = in.root;
    }
    // Root reset prepares the first evaluator even when it spends the
    // last unit. A resumed evaluator may still run on a zero grant.
    if (out.debit && (in.budget - 1 == 0 || in.budget - 1 > 0x7fffffffu)) {
      out.action = SELECTOR_YIELD;
      return out;
    }
  } else if (in.event == SELECTOR_EXHAUSTED) {
    if (!in.budget || in.budget > 0x7fffffffu) {
      out.action = SELECTOR_YIELD;
      return out;
    }
    ++out.slot;
    out.prepare = out.slot < in.count;
  } else {
    return {};
  }
  out.action = out.slot == in.count ? SELECTOR_FINISH : SELECTOR_VISIT;
  return out;
}
} // namespace selector
} // namespace mnm::reconstruction::combat
