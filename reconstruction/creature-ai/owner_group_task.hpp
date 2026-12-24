#pragma once
#include "owner_hostile_task.hpp"
#include "owner_memory_groups.hpp"
namespace mnm::reconstruction::combat {
struct OwnerGroupTask {
  OwnerMemoryGroups groups;
  unsigned root = 0;
  int risk = 0;
};
struct OwnerGroupOrder {
  bool continuing = false, stop = false;
  OwnerHostileOrderKind kind = OwnerHostileOrderKind::none;
  int target = -1;
  Cell position;
  // Exact Chaos.exe 0x0040ac70 (1-2KB #13 G07): slowest positive movement speed
  // across the marching source group (0 when unspecified / non-march).
  int groupMarchSpeed = 0;
};
struct OwnerSourceGroupResult {
  bool continuing = false;
  // Same order as the supplied mode3 source traversal, including no-order rows.
  std::vector<OwnerGroupOrder> orders;
};
// Ordinary nonranged class1 source members; shared eight-unit charge, danger
// stop, target refresh, spread gates and per-target assigned-threat counters.
// Optional wizard multipliers, sub-task != 59 filter (G05), wizard standoff &
// 0x40ac70 group-speed march (G07) enabled via trailing arguments.
OwnerSourceGroupResult executeOwnerSourceGroupTask(
    OwnerGroupTask &, const OwnerKnowledge &, int tick, unsigned owner,
    const std::vector<unsigned> &members, const AutonomousWorld &,
    const std::vector<int> &rawDanger, const std::vector<int> &netDanger,
    int excessPercent, const std::vector<int> &threat, int &budget,
    bool allowWizardBystanders = false,
    bool commanderInDistress = false,
    bool applyWizardPriorityMultipliers = false,
    const std::vector<bool> *actorRanged = nullptr,
    const std::vector<unsigned> *memberActiveTaskKind = nullptr,
    const std::vector<int> *actorSpeed = nullptr);
// One ordinary nonranged friendly actor, two live pool slots; anonymous memory
// leaves may resolve repeatedly to the enemy slot. No opposite task assignment.
OwnerGroupOrder executeOwnerGroupTask(OwnerGroupTask &, const OwnerKnowledge &,
                                      int tick, unsigned owner, unsigned actor,
                                      const AutonomousWorld &, int rawDanger,
                                      int netDanger, int excessPercent,
                                      const std::array<int, 2> &threat,
                                      int &budget);
} // namespace mnm::reconstruction::combat
