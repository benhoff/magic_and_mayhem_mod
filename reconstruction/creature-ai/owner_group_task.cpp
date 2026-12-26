#include "owner_group_task.hpp"
#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <cstdint>
#include <stdexcept>
namespace mnm::reconstruction::combat {
namespace {
int norm(int x, int n) {
  x %= n;
  return x < 0 ? x + n : x;
}
int delta(int to, int from, int n) {
  const int v = norm(to - from, n);
  return v > n / 2 ? v - n : v;
}
int square(Cell a, Cell b, Extent d) {
  int x = delta(b.x, a.x, d.x), y = delta(b.y, a.y, d.y), z = b.z - a.z;
  return x * x + y * y + z * z / 4;
}
} // namespace
OwnerSourceGroupResult executeOwnerSourceGroupTask(
    OwnerGroupTask &task, const OwnerKnowledge &knowledge, int tick,
    unsigned owner, const std::vector<unsigned> &members,
    const AutonomousWorld &world, const std::vector<int> &raw,
    const std::vector<int> &net, int percent, const std::vector<int> &threat,
    int &budget, bool allowWizardBystanders, bool commanderInDistress,
    bool applyWizardPriorityMultipliers,
    const std::vector<bool> *actorRanged,
    const std::vector<unsigned> *memberActiveTaskKind,
    const std::vector<int> *actorSpeed) {
  validateOwnerMemoryGroups(task.groups, world.dimensions);
  const auto size = world.creatures.size();
  if (!size || size > 125 || members.empty() || members.size() > size ||
      raw.size() != members.size() || net.size() != members.size() ||
      threat.size() != size || owner >= 8 || task.root == 0 ||
      task.root >= task.groups.nodes.size() || percent < 0 || percent > 10000 ||
      budget < INT_MIN + 8)
    throw std::invalid_argument("owner source group task domain");
  std::array<std::uint8_t, 125> seen{};
  for (unsigned i = 0; i < members.size(); ++i) {
    auto id = members[i];
    if (id >= size || seen[id] != 0u || raw[i] < 0 ||
        raw[i] > 100000 || net[i] < -100000 || net[i] > raw[i])
      throw std::invalid_argument("owner source group member domain");
    seen[id] = 1u;
    const auto &a = world.creatures[id].ai;
    if (!a.active || !a.health || a.owner != int(owner))
      throw std::invalid_argument("owner source group inactive member");
    const bool validMemberKind =
        a.kind == 1 ||
        (allowWizardBystanders && applyWizardPriorityMultipliers && a.kind == 0);
    if (!validMemberKind || a.ranged || a.health > 46340)
      throw std::invalid_argument("owner group task ordinary source");
  }
  for (const auto &b : world.creatures)
    if ((b.ai.kind != 1 && !(allowWizardBystanders && b.ai.kind == 0)) ||
        b.ai.ranged || b.ai.health > 46340)
      throw std::invalid_argument("owner group task ordinary actor");
  budget -= 8;
  OwnerSourceGroupResult out;
  out.orders.resize(members.size());
  for (unsigned i = 0; i < members.size(); ++i)
    if (std::int64_t(percent) * (raw[i] - net[i]) / 100 < raw[i] - task.risk) {
      for (auto &order : out.orders)
        order.stop = true;
      return out;
    }
  // Exact Chaos.exe 0x004329ea (1-2KB #13 G02): commander wizard in critical
  // low health & danger (0x52a3a0) aborts TaskKind6 without issuing stops.
  if (commanderInDistress)
    return out;
  auto &root = task.groups.nodes[task.root];
  auto &nodes = task.groups.nodes;
  std::array<unsigned, 251> leaves;
  std::array<unsigned, 251> stack;
  std::size_t leafCount = 0;
  std::size_t stackTop = 0;
  stack[stackTop++] = task.root;
  while (stackTop > 0) {
    const auto id = stack[--stackTop];
    if (nodes[id].memoryKey >= 0)
      leaves[leafCount++] = id;
    else {
      for (auto it = nodes[id].children.rbegin();
           it != nodes[id].children.rend(); ++it)
        stack[stackTop++] = *it;
    }
  }
  bool usable = false;
  int count = 0;
  std::array<unsigned, 251> targets;
  std::size_t targetCount = 0;
  for (std::size_t li = 0; li < leafCount; ++li) {
    const auto id = leaves[li];
    auto &leaf = nodes[id];
    leaf.activity = 3;
    const auto &rows = knowledge.records[owner];
    auto r = std::find_if(rows.begin(), rows.end(), [&](const auto &v) {
      return v.memory.key == leaf.memoryKey;
    });
    if (r == rows.end() || r->markedTick != tick) {
      leaf.activity = 0;
      usable = true;
      continue;
    }
    if (r->memory.actor.slot < 0 ||
        unsigned(r->memory.actor.slot) >= world.creatures.size())
      throw std::invalid_argument("owner group memory slot");
    const auto &b = world.creatures[unsigned(r->memory.actor.slot)];
    const bool validTargetKind =
        b.ai.kind == 1 ||
        (allowWizardBystanders && applyWizardPriorityMultipliers && b.ai.kind == 0);
    if (!b.ai.health || !validTargetKind || b.ai.ranged || b.ai.health > 46340 ||
        b.ai.owner < 0 || b.ai.owner >= 8 || world.relation[owner][unsigned(b.ai.owner)]) {
      leaf.activity = 0;
      continue;
    }
    usable = true;
    targets[targetCount++] = unsigned(r->memory.actor.slot);
    ++count;
    root.position = {
        norm(root.position.x + (b.ai.position.x - root.position.x) / count,
             world.dimensions.x),
        norm(root.position.y + (b.ai.position.y - root.position.y) / count,
             world.dimensions.y),
        root.position.z + (b.ai.position.z - root.position.z) / count};
  }
  if (!usable)
    return out;
  unsigned activeChildren = 0;
  for (auto id : root.children)
    activeChildren += nodes[id].memoryKey < 0 || nodes[id].activity != 0;
  int minimum = INT_MAX, maximum = 0;
  int maxNonWizSq = 0;
  int minMeleeSq = INT_MAX, maxMeleeSq = 0;
  int groupMarchSpeed = 0;
  for (auto id : members) {
    const auto &cr = world.creatures[id].ai;
    const int d = square(cr.position, root.position, world.dimensions);
    minimum = std::min(minimum, d);
    maximum = std::max(maximum, d);
    const bool isWiz = (cr.kind == 0);
    const bool isRanged =
        actorRanged && id < actorRanged->size() && (*actorRanged)[id];
    if (!isWiz)
      maxNonWizSq = std::max(maxNonWizSq, d);
    if (!isWiz && !isRanged) {
      minMeleeSq = std::min(minMeleeSq, d);
      maxMeleeSq = std::max(maxMeleeSq, d);
    }
    if (actorSpeed && id < actorSpeed->size() && (*actorSpeed)[id] > 0) {
      groupMarchSpeed = groupMarchSpeed == 0
                            ? (*actorSpeed)[id]
                            : std::min(groupMarchSpeed, (*actorSpeed)[id]);
    }
  }
  if (minimum < 10 && !activeChildren)
    return out;
  const int near = int(std::sqrt(static_cast<long double>(minimum)));
  const int far = int(std::sqrt(static_cast<long double>(maximum)));
  const int maxNonWiz = int(std::sqrt(static_cast<long double>(maxNonWizSq)));
  const int spread = far - near > int(members.size()) + 1
                         ? (far + near) * (far + near) / 4
                         : 0;
  // Exact Chaos.exe 0x00432b30..0x00432bf0 (1-2KB #13 G07): wizard standoff
  // band ((maxNonWiz + 3)^2) and melee cohesion band when wizard mode is active.
  const int wizardStandOffSq =
      (applyWizardPriorityMultipliers && maxNonWizSq > 0)
          ? (maxNonWiz + 3) * (maxNonWiz + 3)
          : 0;
  int meleeHoldSq = spread;
  if (applyWizardPriorityMultipliers && minMeleeSq < INT_MAX) {
    const int minMelee = int(std::sqrt(static_cast<long double>(minMeleeSq)));
    const int maxMelee = int(std::sqrt(static_cast<long double>(maxMeleeSq)));
    meleeHoldSq = (maxMelee - minMelee > int(members.size()) + 1)
                      ? (maxMelee + minMelee) * (maxMelee + minMelee) / 4
                      : 0;
  }
  out.continuing = true;
  std::array<unsigned, 125> assigned{};
  for (unsigned i = 0; i < members.size(); ++i) {
    const auto &a = world.creatures[members[i]].ai;
    auto &order = out.orders[i];
    order.continuing = true;
    // Exact Chaos.exe 0x00432c59 (1-2KB #13 G05): skip members that hold an
    // active sub-task kind != 59 (0x3b) alongside busy/dirty checks.
    if (memberActiveTaskKind && members[i] < memberActiveTaskKind->size()) {
      const unsigned activeKind = (*memberActiveTaskKind)[members[i]];
      if (activeKind != 0u && activeKind != 59u)
        continue;
    }
    if (a.engaged || a.incoming || a.readiness || a.dirty932)
      continue;
    const bool memberRanged =
        actorRanged && members[i] < actorRanged->size() && (*actorRanged)[members[i]];
    int best = INT_MIN;
    for (std::size_t ti = 0; ti < targetCount; ++ti) {
      const auto id = targets[ti];
      const auto &b = world.creatures[id];
      std::int64_t score64 =
          std::int32_t(((unsigned(threat[id]) - assigned[id]) * 1000u) /
                       (b.ai.health * b.ai.health));
      if (!a.physical && b.ai.physical)
        score64 /= 2;
      if (applyWizardPriorityMultipliers) {
        // Exact Chaos.exe 0x00432d28..0x00432db0 (1-2KB #13 G06):
        // enemy wizard *4 (*2 if attacker is idle ranged); enemy targeting own
        // wizard *4; enemy targeting own busy ranged unit *2.
        if (b.ai.kind == 0) {
          score64 *= 4;
          if (memberRanged && !a.motion && !a.engaged)
            score64 *= 2;
        }
        if (b.ai.target >= 0 && unsigned(b.ai.target) < size) {
          const auto &tt = world.creatures[unsigned(b.ai.target)];
          if (tt.ai.active && tt.ai.health && tt.ai.owner == int(owner)) {
            const bool ttRanged =
                tt.ai.ranged != 0 ||
                (actorRanged && unsigned(b.ai.target) < actorRanged->size() &&
                 (*actorRanged)[unsigned(b.ai.target)]);
            if (tt.ai.kind == 0)
              score64 *= 4;
            else if (ttRanged && (tt.ai.engaged || tt.ai.motion))
              score64 *= 2;
          }
        }
      }
      const int score = int(std::clamp<std::int64_t>(score64, INT_MIN + 1, INT_MAX));
      if (score > best) {
        best = score;
        order.target = int(id);
      }
    }
    const int distSq = square(a.position, root.position, world.dimensions);
    if (best != INT_MIN) {
      const bool meleeHold =
          applyWizardPriorityMultipliers
              ? (!memberRanged && a.kind != 0 && distSq < meleeHoldSq)
              : (distSq < spread);
      const bool wizardHold =
          applyWizardPriorityMultipliers && a.kind == 0 && distSq < wizardStandOffSq;
      if (meleeHold || wizardHold) {
        order.stop = true;
        order.target = -1;
      } else {
        order.kind = OwnerHostileOrderKind::target;
        assigned[unsigned(order.target)] += unsigned(threat[members[i]]);
      }
    } else {
      const bool wizardMarchHold =
          applyWizardPriorityMultipliers && a.kind == 0 &&
          distSq < wizardStandOffSq && distSq > 25;
      if (distSq < spread || wizardMarchHold) {
        order.stop = true;
        order.target = -1;
      } else {
        order.kind = OwnerHostileOrderKind::move;
        order.position = root.position;
        order.groupMarchSpeed = groupMarchSpeed;
      }
    }
  }
  return out;
}
OwnerGroupOrder executeOwnerGroupTask(
    OwnerGroupTask &task, const OwnerKnowledge &knowledge, int tick,
    unsigned owner, unsigned slot, const AutonomousWorld &world, int raw,
    int net, int percent, const std::array<int, 2> &threat, int &budget) {
  if (world.creatures.size() != 2 || slot >= 2)
    throw std::invalid_argument("owner singleton group task domain");
  validateOwnerMemoryGroups(task.groups, world.dimensions);
  if (owner >= 8 || task.root == 0 || task.root >= task.groups.nodes.size() ||
      raw < 0 || raw > 100000 || net < -100000 || net > raw || percent < 0 ||
      percent > 10000 || budget < INT_MIN + 8)
    throw std::invalid_argument("owner singleton group task domain");
  for (const auto &b : world.creatures)
    if (b.ai.kind != 1 || b.ai.ranged || b.ai.health > 46340)
      throw std::invalid_argument("owner group task ordinary actor");
  const auto &a = world.creatures[slot].ai;
  // Preserve the historical singleton admission of an inactive source.
  if (!a.active || !a.health || a.owner != int(owner)) {
    if (budget < INT_MIN + 8)
      throw std::invalid_argument("owner group task budget");
    budget -= 8;
    return {};
  }
  return executeOwnerSourceGroupTask(task, knowledge, tick, owner, {slot},
                                     world, {raw}, {net}, percent,
                                     {threat[0], threat[1]}, budget)
      .orders[0];
}
} // namespace mnm::reconstruction::combat
