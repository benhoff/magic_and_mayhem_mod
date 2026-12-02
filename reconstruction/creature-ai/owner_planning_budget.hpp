#pragma once

#include <stdint.h>

namespace mnm::reconstruction::combat {

enum class OwnerPlanningBudgetMode : uint32_t { count, timed };

struct OwnerPlanningBudget {
  int32_t count;
  int32_t timedAllocation = 0;
  uint32_t startTick = 0;
};

struct OwnerPlanningClock {
  OwnerPlanningBudgetMode mode = OwnerPlanningBudgetMode::count;
  bool enabled = false;
  uint32_t sampleTick = 0;
  uint32_t ticksPerUnit = 0;
};

// No-CD 0x407600. The caller supplies the low word of its counter sample.
[[nodiscard]] constexpr int32_t remainingOwnerPlanningBudget(
    OwnerPlanningBudget budget, OwnerPlanningClock clock = {}) noexcept {
  if (clock.mode == OwnerPlanningBudgetMode::count ||
      (clock.mode == OwnerPlanningBudgetMode::timed && !clock.enabled))
    return budget.count;
  if (clock.mode != OwnerPlanningBudgetMode::timed || clock.ticksPerUnit == 0)
    return 0;

  const uint32_t elapsed = clock.sampleTick - budget.startTick;
  // The original subtracts in 32 bits and tests the result as signed.
  const uint32_t remaining =
      static_cast<uint32_t>(budget.timedAllocation) - elapsed / clock.ticksPerUnit;
  return remaining <= INT32_MAX ? static_cast<int32_t>(remaining) : 0;
}

} // namespace mnm::reconstruction::combat
