#include "../reconstruction/creature-ai/owner_planning_budget.hpp"

#ifdef MNM_PLANNING_BUDGET_REFERENCE
extern "C" {
void map_budget_reference();
int32_t read_budget_reference(int32_t, uint32_t, int32_t, uint32_t, uint32_t,
                              uint32_t);
void verify_budget_reference();
void report_budget_samples(const char *, unsigned);
[[noreturn]] void fail_budget_case(unsigned);
int main();
}
#define assert(condition) ((condition) ? (void)0 : fail_budget_case(__LINE__))
#else
#include <cassert>
#include <cstdio>
#endif

namespace {
using namespace mnm::reconstruction::combat;
using Mode = OwnerPlanningBudgetMode;

constexpr struct BudgetCase {
  OwnerPlanningBudget budget;
  OwnerPlanningClock clock;
  int32_t expected;
} cases[] = {
    {{17}, {}, 17},
    {{0}, {}, 0},
    {{-9}, {}, -9},
    {{INT32_MIN}, {}, INT32_MIN},
    {{INT32_MAX}, {Mode::count, true, UINT32_MAX, 0}, INT32_MAX},
    {{-12, 9, 100}, {Mode::timed, false, 200, 0}, -12},
    {{12, 9, 100}, {Mode::timed, false, 200, 10}, 12},
    {{8}, {static_cast<Mode>(2), true, 0, 0}, 0},
    {{8}, {static_cast<Mode>(UINT32_MAX), false, 0, 1}, 0},
    {{8, 10, 100}, {Mode::timed, true, 110, 0}, 0},
    {{8, 3, 100}, {Mode::timed, true, 109, 10}, 3},
    {{8, 3, 100}, {Mode::timed, true, 110, 10}, 2},
    {{8, 3, 100}, {Mode::timed, true, 129, 10}, 1},
    {{8, 3, 100}, {Mode::timed, true, 130, 10}, 0},
    {{8, 3, 100}, {Mode::timed, true, 140, 10}, 0},
    {{8, 3, UINT32_MAX - 3u}, {Mode::timed, true, 5, 10}, 3},
    {{8, 3, UINT32_MAX - 3u}, {Mode::timed, true, 6, 10}, 2},
    {{8, INT32_MIN, 100}, {Mode::timed, true, 100, 1}, 0},
    {{8, INT32_MIN, 100}, {Mode::timed, true, 101, 1}, INT32_MAX},
    {{8, INT32_MAX, 0}, {Mode::timed, true, UINT32_MAX, 1}, 0},
    {{8, 0, 0}, {Mode::timed, true, UINT32_MAX, 1}, 1},
    {{8, -1, 0}, {Mode::timed, true, UINT32_MAX, 1}, 0},
};

#ifdef MNM_PLANNING_BUDGET_REFERENCE
int32_t runOriginal(OwnerPlanningBudget budget, OwnerPlanningClock clock) {
  return read_budget_reference(budget.timedAllocation, budget.startTick,
                               budget.count, static_cast<uint32_t>(clock.mode),
                               clock.enabled, clock.ticksPerUnit);
}

uint32_t counterSample() {
  uint32_t low, high;
  asm volatile("lfence; rdtsc; lfence" : "=a"(low), "=d"(high) : : "memory");
  return low;
}

void compareTimed(int32_t allocation, uint32_t units) {
  constexpr uint32_t divisor = 1u << 26;
  OwnerPlanningClock clock{Mode::timed, true, 0, divisor};
  for (int attempt = 0; attempt < 8; ++attempt) {
    const OwnerPlanningBudget budget{
        99, allocation, counterSample() - units * divisor - divisor / 2};
    const uint32_t before = counterSample();
    const int32_t original = runOriginal(budget, clock);
    const uint32_t after = counterSample();
    const uint32_t elapsedBefore = before - budget.startTick;
    const uint32_t elapsedAfter = after - budget.startTick;
    if (elapsedBefore / divisor != units || elapsedAfter < elapsedBefore ||
        elapsedAfter / divisor != units)
      continue;
    clock.sampleTick = before;
    assert(remainingOwnerPlanningBudget(budget, clock) == original);
    return;
  }
  assert(false && "could not bracket an original division result");
}
#endif
} // namespace

int main() {
#ifdef MNM_PLANNING_BUDGET_REFERENCE
  map_budget_reference();
  unsigned deterministic = 0;
#endif
  for (const auto &test : cases) {
    assert(remainingOwnerPlanningBudget(test.budget, test.clock) ==
           test.expected);
#ifdef MNM_PLANNING_BUDGET_REFERENCE
    if (test.clock.mode != Mode::timed || !test.clock.enabled) {
      assert(runOriginal(test.budget, test.clock) == test.expected);
      ++deterministic;
    }
#endif
  }
  const auto controlled = unsigned(sizeof(cases) / sizeof(cases[0]));
#ifdef MNM_PLANNING_BUDGET_REFERENCE
  report_budget_samples("controlled samples %u\n", controlled);
  constexpr int32_t allocations[] = {INT32_MIN, -1, 0, 1, 7, 60, INT32_MAX};
  constexpr uint32_t elapsedUnits[] = {0, 1, 7, 31, 63};
  unsigned timed = 0;
  for (int32_t allocation : allocations) {
    for (uint32_t units : elapsedUnits) {
      compareTimed(allocation, units);
      ++timed;
    }
  }
  verify_budget_reference();
  report_budget_samples("original deterministic samples %u\n", deterministic);
  report_budget_samples("original timed samples %u\n", timed);
#else
  std::printf("controlled samples %u\n", controlled);
#endif
  return 0;
}
