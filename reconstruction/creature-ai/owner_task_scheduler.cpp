#include "owner_task_scheduler.hpp"
#include <cmath>
#include <stdexcept>
namespace mnm::reconstruction::combat {
void validateOwnerTaskScheduler(const OwnerTaskScheduler &s, unsigned active) {
  if ((s.pendingExecution && s.pendingExecution != active) ||
      (s.executionComplete && !active))
    throw std::invalid_argument("owner scheduler task identity");
}
bool retireOwnerTask(const OwnerPreviousTask &task, bool complete, int tick,
                     const OwnerReplacementPolicy &policy) {
  return evaluateOwnerTaskRetirement(task, complete, tick, policy).retired;
}

OwnerTaskRetirementOutcome evaluateOwnerTaskRetirement(
    const OwnerPreviousTask &task, bool complete, int tick,
    const OwnerReplacementPolicy &policy, bool sourceEnabled,
    bool brainForcedRetire, bool singlePlayer, int inferenceSlot) {
  validateOwnerPreviousTask(task);
  validateOwnerReplacementPolicy(policy);
  if (tick < task.started)
    throw std::invalid_argument("owner scheduler retirement time");
  OwnerTaskRetirementOutcome out{};
  const float progress = ownerTaskProgress(task, policy);
  // G02/G03 (0x00428b6e / 0x00428c15): low-progress early retirement when enabled & value < 1.
  if (sourceEnabled && task.value < 1.0f) {
    const double age = double(static_cast<long double>(tick - task.started) /
                              (task.expires - task.started));
    if (std::pow(double(progress), age) < policy.expiry) {
      out.retired = true;
    }
  }
  if (!out.retired) {
    // G04 (0x00428c25): forced multiplayer/skirmish retirement ([ebp+0x18] && ![0x6e1f0c]).
    if (brainForcedRetire && !singlePlayer) {
      out.retired = true;
    } else if (tick >= task.expires) {
      // G05 (0x00428c2f): tick >= expires invokes expiry virtual vtable+0x18.
      out.retired = true;
      out.invokeExpiryVirtual = true;
    } else if (complete) {
      out.retired = true;
    }
  }
  // G06 (0x00428c67..0x00428cf7): 0x477040 {0.58f, 1.71f} 3-bucket training feedback.
  if (out.retired && sourceEnabled && inferenceSlot >= 0) {
    out.emitTrainingFeedback = true;
    unsigned bucket = 0u;
    constexpr float kThresholds[2] = {0.58f, 1.71f};
    for (float th : kThresholds) {
      if (progress <= th)
        break;
      ++bucket;
    }
    out.feedbackBucket = bucket;
  }
  return out;
}
OwnerTaskSchedulerResult
advanceOwnerTaskScheduler(OwnerTaskScheduler &s, int tick, int total,
                          const OwnerTaskSchedulerServices &p, bool disabled) {
  if (tick < 0 || total < 0 || total > 1000000 || !p.cleanup || !p.plan ||
      !p.active || !p.execute)
    throw std::invalid_argument("owner scheduler input domain");
  validateOwnerTaskScheduler(s, p.active().serial);
  OwnerTaskSchedulerResult out{total / 2, total - total / 2, false};
  if (disabled)
    return out;
  const bool resumed = s.planningPending;
  if (!resumed)
    p.cleanup();
  // 415f/4162: the driver calls the root before testing remaining budget.
  p.plan(out.planningBudget);
  s.planningPending = out.planningBudget < 1;
  if (resumed && !s.planningPending)
    p.cleanup();
  const auto task = p.active();
  if (!s.pendingExecution)
    s.pendingExecution = task.serial;
  if (s.pendingExecution && out.executionBudget > 0) {
    if (s.pendingExecution == task.serial && tick < task.expires &&
        !s.executionComplete && task.sourceAvailable) {
      s.executionComplete = !p.execute(out.executionBudget);
      out.executed = true;
    }
    s.pendingExecution = 0;
  }
  validateOwnerTaskScheduler(s, p.active().serial);
  return out;
}
} // namespace mnm::reconstruction::combat
