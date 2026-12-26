#include "owner_brain_driver.hpp"
#include <algorithm>
#include <array>
#include <climits>
#include <stdexcept>
namespace mnm::reconstruction::combat {
void validateOwnerBrainDriver(const OwnerBrainDriver &s) {
  if (s.clock < 0 || s.phase > 4 || bool(s.phase) != s.current.has_value() ||
      s.execution.size() > 128)
    throw std::invalid_argument("owner brain driver continuation");
  if (s.execution.size() > 1u) {
    std::array<unsigned, 128> sorted{};
    std::copy(s.execution.begin(), s.execution.end(), sorted.begin());
    const auto end = sorted.begin() + std::ptrdiff_t(s.execution.size());
    std::sort(sorted.begin(), end);
    if (std::adjacent_find(sorted.begin(), end) != end)
      throw std::invalid_argument("owner brain driver continuation");
  }
}
int ownerWorldBrainAllocation(int total) {
  if (total < 0 || total > 1000000)
    throw std::invalid_argument("owner World count allocation");
  return total / 2;
}
OwnerBrainBudget advanceOwnerBrainDriver(
    OwnerBrainDriver &s, OwnerSourceStorage &v, int total,
    const OwnerBrainDriverServices &p, bool disabled) {
  validateOwnerBrainDriver(s);
  if (total < 0 || total > 1000000 || s.clock == INT_MAX || !p.cleanup ||
      !p.snapshot || !p.sources || !p.hasTask || !p.plan || !p.tasks ||
      !p.execute)
    throw std::invalid_argument("owner brain driver services/allocation");
  ++s.clock;
  OwnerBrainBudget out = ownerCountAllocation(total);
  if (disabled)
    return out;
  bool fresh = !s.phase;
  if (fresh)
    p.cleanup();
  p.snapshot(fresh);
  // Exact Chaos.exe 0x00415d3b (G04): [esi+0x18] skip-planning flag runs cleanup
  // (0x00428b40) and jumps directly to the execution pass at 0x00416384.
  if (s.skipPlanning) {
    if (!fresh)
      p.cleanup();
  } else {
    if (v.pendingRoots.empty())
      v.pendingRoots = p.sources();
    while (true) {
      if (!s.phase) {
        const uint32_t queues =
            (v.pending.general.empty() ? 0 : ownerCountQueueBit(MNM_OWNER_QUEUE_GENERAL)) |
            (v.pending.wizard.empty() ? 0 : ownerCountQueueBit(MNM_OWNER_QUEUE_WIZARD)) |
            (v.pending.other.empty() ? 0 : ownerCountQueueBit(MNM_OWNER_QUEUE_OTHER)) |
            (v.pendingRoots.empty() ? 0 : ownerCountQueueBit(MNM_OWNER_QUEUE_ROOT));
        s.phase = ownerCountNextPhase(0, queues);
        if (!s.phase)
          break;
        s.current = s.phase == 1   ? v.pending.general.back()
                    : s.phase == 2 ? v.pending.wizard.back()
                    : s.phase == 3 ? v.pending.other.back()
                                   : v.pendingRoots.back();
      }
      const unsigned root = *s.current;
      const bool general = s.phase == MNM_OWNER_QUEUE_GENERAL;
      const bool planned = ownerCountShouldPlan(general, general && p.hasTask(root));
      if (planned)
        p.plan(root, general, out.planning);
      // An already-installed general-queue source skips both planning and the
      // budget check in415c40; it is removed even when planning has zero units.
      if (planned && ownerCountRetains(out.planning))
        break;
      // A plan may remove its own root from a queue (a merge or421f70 install).
      auto erase = [&](auto &q) {
        q.erase(std::remove(q.begin(), q.end(), root), q.end());
      };
      if (s.phase == 1)
        erase(v.pending.general);
      else if (s.phase == 2)
        erase(v.pending.wizard);
      else if (s.phase == 3)
        erase(v.pending.other);
      else
        erase(v.pendingRoots);
      s.phase = 0;
      s.current.reset();
      if (!fresh) {
        p.snapshot(false);
        p.cleanup();
        p.snapshot(true);
        fresh = true;
      }
    }
  }
  if (s.execution.empty())
    s.execution = p.tasks();
  // Exact Chaos.exe 0x00416418 (G07): execution timing mode switch:
  //   mode 0 = count budget (out.execution > 0)
  //   mode 1 = timed/rdtsc budget (timedBudgetRemaining())
  //   other  = exit execution loop immediately
  if (s.executionTimingMode == 0u) {
    while (out.execution > 0 && !s.execution.empty()) {
      unsigned task = s.execution.front();
      p.execute(task, out.execution);
      s.execution.erase(s.execution.begin());
    }
  } else if (s.executionTimingMode == 1u && p.timedBudgetRemaining) {
    while (p.timedBudgetRemaining() && !s.execution.empty()) {
      unsigned task = s.execution.front();
      p.execute(task, out.execution);
      s.execution.erase(s.execution.begin());
    }
  }
  validateOwnerBrainDriver(s);
  return out;
}
} // namespace mnm::reconstruction::combat
