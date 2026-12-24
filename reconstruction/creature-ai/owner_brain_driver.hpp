#pragma once
#include "owner_count_schedule.hpp"
#include "source_lifecycle.hpp"
#include <functional>
namespace mnm::reconstruction::combat {
// 415c40 count mode. Indices and serials replace original pointers/map keys.
// Snapshot, source maintenance, task bodies and421f70 are explicit services.
struct OwnerBrainDriver {
  int clock = 0;
  unsigned phase = 0;
  std::optional<unsigned> current;
  std::vector<unsigned> execution;
  // Exact Chaos.exe 0x00415d3b ([esi+0x18], G04): skip-planning cleanup-only bypass.
  bool skipPlanning = false;
  // Exact Chaos.exe 0x00416418 ([0x6e1f64], G07): execution timing mode (0=count, 1=timed/rdtsc).
  unsigned executionTimingMode = 0u;
};
struct OwnerBrainDriverServices {
  std::function<void()> cleanup;
  std::function<void(bool)> snapshot; // true=fresh, false=restore
  std::function<std::vector<unsigned>()> sources;
  std::function<bool(unsigned)> hasTask;
  std::function<void(unsigned, bool, int &)> plan; // specialized general queue
  std::function<std::vector<unsigned>()> tasks; // ascending installed map keys
  std::function<void(unsigned, int &)> execute;
  // Optional timed/rdtsc budget probe used when executionTimingMode == 1 (0x00416418).
  std::function<bool()> timedBudgetRemaining;
};
void validateOwnerBrainDriver(const OwnerBrainDriver &);
// World46b5be..46b5e8 supplies floor(allocation/2) independently to each
// brain. Odd remainders are discarded at this World boundary.
int ownerWorldBrainAllocation(int total);
OwnerBrainBudget advanceOwnerBrainDriver(OwnerBrainDriver &,
                                         OwnerSourceStorage &, int total,
                                         const OwnerBrainDriverServices &,
                                         bool disabled = false);
} // namespace mnm::reconstruction::combat
