#pragma once

#include "owner_planning_budget.hpp"
#include "../../protocols/include/mnm/owner_count_slice_v1.h"

namespace mnm::reconstruction::combat {

constexpr uint32_t ownerCountQueueBit(uint32_t phase) noexcept {
  return 1u << (phase - 1);
}

constexpr uint32_t ownerCountNextPhase(uint32_t held, uint32_t queues) noexcept {
  for (uint32_t phase = MNM_OWNER_QUEUE_GENERAL; phase < MNM_OWNER_QUEUE_ROOT;
       ++phase) {
    if (held <= phase && (queues & ownerCountQueueBit(phase)))
      return phase;
  }
  return queues & ownerCountQueueBit(MNM_OWNER_QUEUE_ROOT)
             ? MNM_OWNER_QUEUE_ROOT
             : 0;
}

constexpr bool ownerCountShouldPlan(bool general, bool installed) noexcept {
  return !general || !installed;
}

constexpr bool ownerCountRetains(int32_t remaining) noexcept {
  return remainingOwnerPlanningBudget({remaining}) <= 0;
}

struct OwnerBrainBudget {
  int planning = 0, execution = 0;
};

constexpr OwnerBrainBudget ownerCountAllocation(int total) noexcept {
  return {total / 2, total - total / 2};
}

// Indices are two Boolean operands with the first in the high bit. A mask
// bit gives the decision for those operands. No later worker reply is needed
// once the guest has accepted the full program.
constexpr MnmOwnerCountProgramV1 ownerCountRules() noexcept {
  MnmOwnerCountProgramV1 result{};
  for (uint32_t phase = 0; phase < MNM_OWNER_QUEUE_PHASES; ++phase)
    for (uint32_t queues = 0; queues < MNM_OWNER_QUEUE_MASKS; ++queues)
      result.next_phase[phase][queues] = ownerCountNextPhase(phase, queues);

  for (uint32_t index = 0; index < 4; ++index) {
    const bool first = (index & 2) != 0;
    const bool second = (index & 1) != 0;
    result.plan_mask |= uint32_t(ownerCountShouldPlan(first, second)) << index;
    result.retain_mask |= uint32_t(first && ownerCountRetains(second ? 1 : 0)) << index;
    result.refill_mask |= uint32_t(first || second) << index;
    result.visit_mask |= uint32_t(first && second) << index;
    result.execute_mask |= uint32_t(first && second) << index;
  }
  return result;
}

inline constexpr auto ownerCountRuleTable = ownerCountRules();

constexpr MnmOwnerCountProgramV1 ownerCountProgram(uint32_t total,
                                                  uint32_t held) noexcept {
  auto result = ownerCountRuleTable;
  const auto budget = ownerCountAllocation(static_cast<int>(total));
  result.planning = static_cast<uint32_t>(budget.planning);
  result.execution = static_cast<uint32_t>(budget.execution);
  result.restore_snapshot = held != 0;
  return result;
}

} // namespace mnm::reconstruction::combat
