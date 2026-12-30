#include "pe32_dual_owner_brain.hpp"
#include "pe32_dual_owner_brain1_internal.hpp"
#include "../command-session/native_owner_group_planner_internal.hpp"
#include "encounter_profile.hpp"
#include "encounter_projectiles.hpp"
#include "strategic_ai_internal.hpp"
#include "../../reconstruction/creature-ai/owner_campaign_numeric.hpp"
#include "../../reconstruction/creature-ai/owner_campaign_summon_score.hpp"
#include "../../reconstruction/creature-ai/owner_group_features.hpp"
#include "../../reconstruction/creature-ai/owner_memory_groups.hpp"
#include "../../reconstruction/creature-ai/owner_task_inputs.hpp"
#include "../../reconstruction/creature-ai/owner_task_lifecycle.hpp"
#include "../../reconstruction/creature-ai/ownership_helpers.hpp"
#include "../../reconstruction/creature-ai/regional_danger.hpp"
#include "../../reconstruction/creature-ai/regional_navigation.hpp"
#include "../command-session/native_geometry.hpp"
#include "../command-session/native_owner_group_planner_internal.hpp"
#include "../command-session/native_owner_planner.hpp"
#include "../command-session/native_regional.hpp"
#include "../../game/simulation/pe32_terrain_placement_intel.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <unordered_set>

namespace mnm::encounter {
namespace {

namespace m = cs::model;

constexpr double kProbeScale = 0x1.99999ap-3; // Exact Chaos.exe binary32 0.2f

int wrappedDistSq(m::Extent d, m::Cell a, m::Cell b) {
  int dx = std::abs(a.x - b.x);
  int dy = std::abs(a.y - b.y);
  int dz = a.z - b.z;
  if (d.x > 0)
    dx = std::min(dx, d.x - dx);
  if (d.y > 0)
    dy = std::min(dy, d.y - dy);
  // Exact Chaos.exe 0x0040a6b0: ((dx<<5)^2 + (dy<<5)^2 + (dz<<4)^2) >> 10.
  return dx * dx + dy * dy + ((dz * dz) >> 2);
}

// Exact Chaos.exe 0x00415550 (NavigationRegion::IsSkyBlocked):
// returns false if region.parameter != 0; otherwise returns !LineOfSight from
// (x, y, dims.z - 1) down to (x, y, z) (true when under a solid roof/cave).
bool regionSkyBlocked(const cs::Continuation &c, const Profile &profile,
                      int region) {
  if (region < 0 || std::size_t(region) >= c.native.regions.size())
    return true;
  const auto &reg = c.native.regions[std::size_t(region)];
  if (reg.parameter != 0u)
    return false;
  const auto dims = c.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return false;
  const int wx = ((reg.position.x % dims.x) + dims.x) % dims.x;
  const int wy = ((reg.position.y % dims.y) + dims.y) % dims.y;
  for (int z = reg.position.z + 1; z < dims.z; ++z) {
    const std::size_t idx =
        (std::size_t(z) * std::size_t(dims.y) + std::size_t(wy)) *
            std::size_t(dims.x) +
        std::size_t(wx);
    if (idx >= c.native.cells.size())
      continue;
    const std::uint16_t kind = c.native.cells[idx].kind;
    if (kind != 0u && kind < profile.native.terrain.size()) {
      const auto &tr = profile.native.terrain[kind];
      if (tr.classification_94 == 0x10 || (tr.flags_b0 & 1u) != 0u)
        return true;
    }
  }
  return false;
}

bool actorLiving(const m::AutonomousCreature &a) {
  return a.ai.active && a.ai.health > 0u;
}

bool isWizardSpecies(unsigned kind) {
  return kind == 0u || kind == 24u || kind == 25u || kind == 26u;
}

std::uint32_t pe32SlotOf(const cs::Continuation &c, unsigned slot) {
  if (slot < c.native.pe32PhaseSlots.size() &&
      c.native.pe32PhaseSlots[slot] != UINT32_MAX) {
    return c.native.pe32PhaseSlots[slot];
  }
  return slot;
}

int livingCommanderForOwner(const cs::Continuation &c, unsigned owner) {
  if (owner >= 8u)
    return -1;
  if (c.native.wizards) {
    for (const auto &v : c.native.wizards->controllers) {
      if (v.actor < c.world.creatures.size()) {
        const auto &a = c.world.creatures[v.actor];
        if (actorLiving(a) && a.ai.owner == int(owner))
          return int(v.actor);
      }
    }
  }
  for (const auto &a : c.world.creatures) {
    if (actorLiving(a) && a.ai.owner == int(owner) &&
        isWizardSpecies(a.ai.kind) && !a.block7c) {
      return int(a.ai.slot);
    }
  }
  return -1;
}

bool creatureAdmittedToBrain(const cs::Continuation &c, int brainId,
                             unsigned slot, bool ignoreFlag704 = false) {
  if (slot >= c.world.creatures.size())
    return false;
  const auto &a = c.world.creatures[slot];
  if (!actorLiving(a))
    return false;
  if (a.ai.owner < 0 || a.ai.owner >= 8)
    return false;
  const unsigned owner = unsigned(a.ai.owner);
  if (c.world.human.at(owner))
    return false;
  if ((!ignoreFlag704 && a.ai.flag704) || a.ai.type == 22u)
    return false;
  const bool isWiz = isWizardSpecies(a.ai.kind);
  if (brainId == 1) {
    // Exact Chaos.exe 0x00416bd0..0x00416be8: Brain 1 admits non-illusion wizards only.
    if (!isWiz || a.block7c != 0u)
      return false;
  }
  const int commander = livingCommanderForOwner(c, owner);
  const bool hasFlag8e5 =
      (slot < c.execution.size() && c.execution[slot].strategyGuard != 0u) ||
      (c.native.ownerSources &&
       slot < c.native.ownerSources->storage.sources.actorFlag8e5.size() &&
       c.native.ownerSources->storage.sources.actorFlag8e5[slot] != 0u);
  if (commander < 0 && !hasFlag8e5)
    return false;
  return true;
}

int ownerWeightForKind(const cs::Continuation &c, unsigned kind, unsigned owner) {
  if (owner >= 8u || !c.native.wizards)
    return 100;
  for (const auto &v : c.native.wizards->controllers) {
    if (v.actor >= c.world.creatures.size())
      continue;
    const auto &a = c.world.creatures[v.actor];
    if (a.ai.owner != int(owner))
      continue;
    switch (kind) {
    case 6u:
      return v.spellbook.aggressiveAttack;
    case 8u:
      return v.spellbook.occupyPowerPoint;
    case 9u:
      return v.spellbook.collectMana;
    case 11u:
      return v.spellbook.scout;
    case 12u:
      return v.spellbook.retreat;
    case 13u:
      return v.spellbook.collectFood;
    case 14u:
      return v.spellbook.protectWizard;
    default:
      return 100;
    }
  }
  return 100;
}

// Exact Chaos.exe 0x0040eff0 (OwnerTask::ComputeDeadline):
// switch on taskKind (6..14) using source member count, default tick + 30.
int taskDeadlineForKind(int tick, unsigned kind, int memberCount) {
  switch (kind) {
  case 6u:
  case 7u:
    return tick + memberCount * 2 + 20;
  case 8u:
    return tick + memberCount * 2 + 40;
  case 9u:
    return tick + 15;
  case 10u:
    return tick + 10;
  case 11u:
    return tick + memberCount * 2 + 5;
  case 12u:
    return tick + memberCount * 2 + 15;
  case 13u:
    return tick + 5;
  case 14u:
    return tick + memberCount * 2 + 10;
  default:
    return tick + 30;
  }
}

int dangerForActorRegion(const cs::Continuation &c, unsigned slot, int region) {
  if (region < 0 || unsigned(region) >= c.native.regions.size())
    return 0;
  // Exact Chaos.exe 0x0042f939 / 0x00430c02 / 0x004323df / 0x00439107:
  // Creature::RegionDanger(region, subtract=0). Only safestRetreat (0x00437992)
  // passes subtract=1.
  return m::regionDanger(c.world.creatures.at(slot),
                         c.native.regions.at(unsigned(region)),
                         c.native.regionalRiskPowers, false);
}

int rankRiskForActorRegion(const cs::Continuation &c, unsigned slot, int region) {
  if (region < 0 || unsigned(region) >= c.native.regions.size())
    return 0;
  // Exact Chaos.exe 0x00437992 (safestRetreat): Creature::RegionDanger(region, subtract=1).
  return m::regionDanger(c.world.creatures.at(slot),
                         c.native.regions.at(unsigned(region)),
                         c.native.regionalRiskPowers, true);
}

std::pair<int, int> ownerOutcomes(const cs::Continuation &c, unsigned owner) {
  if (!c.native.regionalDanger || owner >= 8u)
    return {0, 0};
  const auto &d = c.native.regionalDanger->state;
  return {d.dangerTotals.at(owner), d.deductionTotals.at(owner)};
}

bool ownerDistressed(const cs::Continuation &c, unsigned commanderSlot) {
  if (commanderSlot >= c.world.creatures.size())
    return false;
  const auto &a = c.world.creatures[commanderSlot];
  if (a.ai.owner < 0 || a.ai.owner >= 8)
    return false;
  const auto [succ, att] = ownerOutcomes(c, unsigned(a.ai.owner));
  return m::ownerTaskDistressed(a.ai.kind, a.block7c != 0u, a.ai.health,
                                a.ai.maximumHealth, succ, att);
}

// Extract any R250 draws that occurred between before and after and record them.
void captureDraws(Pe32DualOwnerBrain &self, unsigned tick, int brainId,
                  unsigned rootNode, unsigned taskKind, const char *tag,
                  const m::RandomState &before, const m::RandomState &after,
                  int budgetAfter) {
  if (before == after)
    return;
  auto probe = before;
  for (int guard = 0; guard < 128 && !(probe == after); ++guard) {
    const std::uint32_t val = m::nextRandom(probe);
    self.drawLog.push_back(
        {tick, brainId, rootNode, taskKind, tag, val, budgetAfter});
    if (self.traceEnabled) {
      std::fprintf(stderr,
                   "[BRAIN-LOCKSTEP] t=%u brain=%d root=%u kind=%u tag=%s "
                   "val=0x%08x remBudget=%d\n",
                   tick, brainId, rootNode, taskKind, tag, val, budgetAfter);
    }
  }
}

// Allocate a small reusable binding slot in OwnerSourceStorage::recipientRoot
// so long-running battles (nextSerial > 4096) never exceed source_lifecycle's
// 4096 handle bound while br.nextSerial stays monotonic for Chaos.exe parity.
unsigned allocateRecipientHandle(m::OwnerSourceStorage &st) {
  auto &rr = st.sources.recipientRoot;
  for (unsigned i = 0u; i < rr.size(); ++i) {
    if (rr[i] == UINT32_MAX)
      return i;
  }
  return unsigned(rr.size());
}

// Compact pruned tombstone slots in OwnerSourceStorage when graph.size() nears
// source_lifecycle's 4096-node ceiling on multi-thousand-tick endurance battles.
// Only runs when no decision/current root is paused and preserves exact relative
// node/queue/task ordering.
void compactOwnerSourceGraphIfNeeded(Pe32DualOwnerBrain::BrainInstance &br) {
  auto &st = br.storage;
  if (st.sources.graph.size() < 3072u || br.hasDecision || br.hasOther ||
      br.driver.current.has_value())
    return;
  const unsigned oldSize = unsigned(st.sources.graph.size());
  std::vector<unsigned> remap(oldSize, UINT32_MAX);
  std::vector<m::SourceGraphNode> newGraph;
  std::vector<m::SourceNodeInformation> newInfo;
  newGraph.reserve(st.manager.nodes.size());
  newInfo.reserve(st.manager.nodes.size());
  for (unsigned oldId : st.manager.nodes) {
    if (oldId >= oldSize || remap[oldId] != UINT32_MAX)
      continue;
    const unsigned newId = unsigned(newGraph.size());
    remap[oldId] = newId;
    newGraph.push_back(std::move(st.sources.graph[oldId]));
    newInfo.push_back(st.sources.information[oldId]);
  }
  auto mapId = [&](unsigned oldId) -> unsigned {
    return (oldId < oldSize) ? remap[oldId] : UINT32_MAX;
  };
  for (auto &n : newGraph) {
    if (n.parent) {
      const unsigned p = mapId(*n.parent);
      if (p != UINT32_MAX)
        n.parent = p;
      else
        n.parent.reset();
    }
    std::vector<unsigned> mappedChildren;
    mappedChildren.reserve(n.children.size());
    for (unsigned ch : n.children) {
      const unsigned mc = mapId(ch);
      if (mc != UINT32_MAX)
        mappedChildren.push_back(mc);
    }
    n.children = std::move(mappedChildren);
  }
  st.sources.graph = std::move(newGraph);
  st.sources.information = std::move(newInfo);
  std::vector<unsigned> newNodes;
  newNodes.reserve(st.sources.graph.size());
  for (unsigned i = 0u; i < st.sources.graph.size(); ++i)
    newNodes.push_back(i);
  st.manager.nodes = std::move(newNodes);
  for (auto &ex : st.manager.excluded) {
    if (ex) {
      const unsigned m = mapId(*ex);
      if (m != UINT32_MAX)
        ex = m;
      else
        ex.reset();
    }
  }
  for (auto &pair : st.sources.roots) {
    auto &slot = pair[st.manager.kind];
    if (slot) {
      const unsigned m = mapId(*slot);
      if (m != UINT32_MAX)
        slot = m;
      else
        slot.reset();
    }
  }
  for (unsigned &rr : st.sources.recipientRoot) {
    if (rr != UINT32_MAX) {
      const unsigned m = mapId(rr);
      rr = m;
    }
  }
  auto remapQueue = [&](auto &q) {
    auto out = q;
    out.clear();
    for (unsigned id : q) {
      const unsigned m = mapId(id);
      if (m != UINT32_MAX)
        out.push_back(m);
    }
    q = std::move(out);
  };
  remapQueue(st.pending.general);
  remapQueue(st.pending.wizard);
  remapQueue(st.pending.other);
  remapQueue(st.pendingRoots);
  std::unordered_map<unsigned, unsigned> newSourceTasks;
  newSourceTasks.reserve(br.sourceTasks.size());
  for (const auto &[oldRoot, serial] : br.sourceTasks) {
    const unsigned m = mapId(oldRoot);
    if (m != UINT32_MAX)
      newSourceTasks.emplace(m, serial);
  }
  br.sourceTasks = std::move(newSourceTasks);
  for (auto &[serial, task] : br.tasks) {
    (void)serial;
    const unsigned m = mapId(task.root);
    if (m != UINT32_MAX)
      task.root = m;
    if (task.effectTask) {
      const unsigned ms = mapId(unsigned(task.effectTask->winner.source));
      if (ms != UINT32_MAX)
        task.effectTask->winner.source = ms;
    }
  }
}

void addLeafNodeToBrain(Pe32DualOwnerBrain::BrainInstance &brain,
                        const cs::Continuation &, unsigned slot,
                        bool pushGeneralQueue) {
  auto &st = brain.storage;
  const unsigned nodeId = unsigned(st.sources.graph.size());
  m::SourceGraphNode node;
  node.actor = slot;
  // Exact Chaos.exe 0x00416b57: Brain::RegisterCreature sets leaf activity = 1
  // before calling 0x00416fe0 (PushPendingQueues). Because 0x00407a02 skips
  // nodes with activity < ds:0x5d854c (3), newly registered leaves always land
  // in pending.general + pending.other (never pending.wizard) until Brain::Update
  // promotes activity to 3.
  node.activity = 1u;
  node.free.fill(1u);
  st.sources.graph.push_back(node);

  m::SourceNodeInformation info;
  info.kind = unsigned(brain.brainId);
  st.sources.information.push_back(info);

  st.manager.nodes.push_back(nodeId);
  if (slot < st.sources.roots.size())
    st.sources.roots[slot][unsigned(brain.brainId)] = nodeId;
  if (pushGeneralQueue) {
    // Exact Chaos.exe 0x00416b6f -> 0x00416fe0 (std::deque::push_front):
    // pops from .back() in FIFO registration order (ascending pe32Slot).
    st.pending.general.insert(st.pending.general.begin(), nodeId);
    st.pending.other.insert(st.pending.other.begin(), nodeId);
  }
}

reconstruction::CreatureMovementParameters actorMovementParams(
    const cs::Continuation &c, const Profile &profile, unsigned slot) {
  const auto &a = c.world.creatures.at(slot);
  const auto &t = profile.native.types.at(a.ai.type);
  const reconstruction::CreatureAcceptanceState state{
      int(slot + 1u),
      int(a.ai.type),
      int(a.flag104),
      int(a.ai.behavior),
      std::uint8_t(a.block723),
      std::clamp(t.width, 0, 2),
      t.height,
      t.movementKind};
  return reconstruction::creature_movement_parameters(state);
}

std::array<float, 3> outcomeFractionsForKind(unsigned kind) {
  // Exact Chaos.exe 0x00414090 (0x006a15a4 + kind * 12), loaded from
  // CFG/Encrypted/chaos.cfg [OUTCOME_FRACTIONS] (0x004d9015..0x004d9282).
  switch (kind) {
  case 6u:  // AggressiveAttack
    return {0.3f, 0.4f, 0.3f};
  case 7u:  // CautiousAttack
    return {0.4f, 0.3f, 0.3f};
  case 8u:  // OccupyPowerPoint
    return {0.2f, 0.3f, 0.5f};
  case 9u:  // CollectMana
    return {0.1f, 0.3f, 0.6f};
  case 10u: // EvadeDetection
    return {0.3f, 0.4f, 0.3f};
  case 11u: // Scout
    return {0.6f, 0.4f, 0.0f};
  case 12u: // Retreat
    return {0.4f, 0.6f, 0.0f};
  case 13u: // CollectFood
    return {0.2f, 0.6f, 0.2f};
  case 14u: // ProtectWizard
    return {0.2f, 0.6f, 0.2f};
  default:
    return {1.0f, 0.0f, 1.0f};
  }
}

float scoreTaskWithBrainModel(const cs::Continuation &c, const Profile &profile,
                              unsigned kind, unsigned owner,
                              const std::vector<std::int32_t> &features,
                              float influence) {
  const int w = ownerWeightForKind(c, kind, owner);
  if (w == 0)
    return -1.0f;
  // Use the exact installed BrainInferenceModel for `kind` when available.
  const auto it = profile.native.brainModels.find(kind);
  if (it == profile.native.brainModels.end() ||
      features.size() != it->second.dimension) {
    return std::clamp(0.0f + influence, -1.0f, 1.0f);
  }
  const auto probs = m::inferOwnerTask(it->second, features);
  if (probs.size() < 3u)
    return -1.0f;
  // Exact Chaos.exe 0x00414090 + 0x0040e380 (ownerTaskValue with [OUTCOME_FRACTIONS]
  // and wizard personality weight w).
  const double adjusted = m::ownerTaskValue(
      {probs[0], probs[1], probs[2]}, outcomeFractionsForKind(kind),
      std::clamp(w, 0, 10000));
  return float(std::clamp(adjusted + double(influence), -1.0, 1.0));
}

bool isActorOnPowerPoint(const cs::Continuation &c, unsigned actorSlot) {
  if (!c.native.wizards || actorSlot >= c.world.creatures.size())
    return false;
  const auto dims = c.world.dimensions;
  const std::uint16_t want = static_cast<std::uint16_t>(actorSlot + 1u);
  if (dims.x > 0 && dims.y > 0 && dims.z > 0 && !c.native.cells.empty()) {
    // Exact Chaos.exe 0x00522690 (Creature::IsOnPowerPoint): check live
    // Map::cells[popPos].occupant == creatureId rather than actor.ai.position,
    // handling 2x2 footprints and in-flight step occupancy handoffs accurately.
    for (const auto &pt : c.native.wizards->strategic.powerPoints) {
      int x = pt.x % dims.x;
      if (x < 0)
        x += dims.x;
      int y = pt.y % dims.y;
      if (y < 0)
        y += dims.y;
      if (pt.z < 0 || pt.z >= dims.z)
        continue;
      const std::size_t idx =
          (std::size_t(pt.z) * std::size_t(dims.y) + std::size_t(y)) *
              std::size_t(dims.x) +
          std::size_t(x);
      if (idx < c.native.cells.size() && c.native.cells[idx].occupant == want)
        return true;
    }
    return false;
  }
  const auto &pos = c.world.creatures[actorSlot].ai.position;
  for (const auto &pt : c.native.wizards->strategic.powerPoints) {
    if (pos.x == pt.x && pos.y == pt.y && pos.z == pt.z)
      return true;
  }
  return false;
}

// Build CampaignCandidateServices backed by live Continuation & Profile.
m::CampaignCandidateServices buildCandidateServices(
    cs::Continuation &c, const Profile &profile,
    cs::NativeCreatureGeometry &geometry,
    Pe32DualOwnerBrain::BrainInstance &brain,
    const std::vector<unsigned> &evalMembers) {
  m::CampaignCandidateServices s;
  s.dimensions = c.world.dimensions;
  s.members = [evalMembers](m::CampaignTaskId) { return evalMembers; };
  s.leaves = [&brain, evalMembers](m::CampaignTaskId source,
                                   std::optional<m::CampaignTaskId>) {
    std::vector<m::CampaignCandidateLeaf> out;
    out.reserve(evalMembers.size());
    const unsigned kindIdx = brain.storage.manager.kind;
    for (unsigned a : evalMembers) {
      m::CampaignTaskId leafNode = source;
      if (a < brain.storage.sources.roots.size() &&
          kindIdx < brain.storage.sources.roots[a].size() &&
          brain.storage.sources.roots[a][kindIdx].has_value()) {
        leafNode = *brain.storage.sources.roots[a][kindIdx];
      }
      out.push_back({leafNode, a});
    }
    return out;
  };
  s.actorPool = [&c]() {
    std::vector<m::CampaignTaskId> out;
    for (const auto &a : c.world.creatures)
      if (actorLiving(a))
        out.push_back(a.ai.slot);
    return out;
  };
  s.effectPool = [&c]() {
    std::vector<m::CampaignCandidateEffect> out;
    auto resolveRegion = [&](const m::Cell &pos) {
      int bestReg = -1;
      int bestDist = std::numeric_limits<int>::max();
      for (std::size_t r = 0; r < c.native.regions.size(); ++r) {
        const int d =
            wrappedDistSq(c.world.dimensions, pos, c.native.regions[r].position);
        if (d < bestDist) {
          bestDist = d;
          bestReg = int(r);
        }
      }
      return bestReg;
    };
    if (c.native.wizards) {
      const auto &items = c.native.wizards->strategic.items;
      for (std::size_t i = 0; i < items.size(); ++i) {
        const auto &it = items[i];
        if (!it.active)
          continue;
        m::CampaignCandidateEffect eff;
        eff.id = m::CampaignTaskId(i);
        eff.kind = (it.kind == cs::NativeMapItemKind::food) ? 0u : 19u;
        eff.active = true;
        eff.position = it.position;
        eff.region = resolveRegion(it.position);
        out.push_back(eff);
      }
    }
    for (std::size_t wi = 0; wi < c.native.worldObjects.size(); ++wi) {
      const auto &obj = c.native.worldObjects[wi];
      if (!obj.active)
        continue;
      // Exact Chaos.exe 0x00437144 (Kind 9 nearestEffect): iterates all active
      // WorldObjects via 0x544d60 and checks only objectType == 19 (including
      // dissipating Mana Sprites during their 7-tick collect animation).
      const bool isFood = obj.category == cs::NativeWorldObjectKind::food;
      const bool isManaSprite =
          obj.category == cs::NativeWorldObjectKind::manaArtifact &&
          obj.objectType == 19u;
      if (!isFood && !isManaSprite)
        continue;
      m::CampaignCandidateEffect eff;
      eff.id = m::CampaignTaskId(0x10000u + wi);
      eff.kind = isFood ? 0u : 19u;
      eff.active = true;
      eff.position = obj.position;
      // Exact Chaos.exe 0x00438ecb / 0x0052f619: use persisted WorldObject+0x7a
      // (including -1 for unreachable objects such as apples on trees); only fall
      // back to nearest-region lookup when unpopulated (-2).
      eff.region = obj.region >= -1 ? obj.region : resolveRegion(obj.position);
      out.push_back(eff);
    }
    return out;
  };
  s.actor = [&c, &profile](m::CampaignTaskId id) {
    const auto &a = c.world.creatures.at(id);
    const auto &ty = profile.native.types.at(a.ai.type);
    m::CampaignCandidateActor out;
    out.owner = a.ai.owner >= 0 ? unsigned(a.ai.owner) : 0u;
    out.kind = a.ai.kind;
    // Exact Chaos.exe CreatureDef+0x580 ArtifactUse flags (0x004f40bb..0x004f412e,
    // checked in Kind 13 nearestEffect @ 0x00438efc):
    //   bit 1 (0x2) = EAT (only when health < maximumHealth),
    //   bit 2 (0x4) = PICKUP (eligible even at full HP).
    // Native artifactUseMask: bit 0 (1) = EAT, bit 1 (2) = PICKUP, bit 2 (4) = COLLECT, bit 3 (8) = OPENCHEST.
    out.effectFlags = ((ty.artifactUseMask & 1u) ? 2u : 0u) |
                      ((ty.artifactUseMask & 2u) ? 4u : 0u);
    out.position = a.ai.position;
    out.region = a.region;
    out.health = int(a.ai.health);
    out.maximumHealth = int(a.ai.maximumHealth);
    // Exact Chaos.exe 0x00438f23: [creature + 0x7c] == 0 (illusion/block7c gate).
    out.busy = a.block7c != 0u;
    out.stationed = isActorOnPowerPoint(c, unsigned(id));
    out.freeWizard = isWizardSpecies(a.ai.kind) && a.block7c == 0u;
    return out;
  };
  s.claim = [&brain, evalMembers](m::CampaignTaskId actorId)
      -> std::optional<m::CampaignCandidateClaim> {
    // Exact Chaos.exe 0x004245d6..0x00424630 (Stage 2 merge) & 0x004245ac
    // (Stage 4 split): during merge/split evaluation, candidate members are
    // temporarily parented under a taskless merge/split node, so 0x00522770
    // walks up to that temporary root with activeTask == nullptr and returns
    // no claim for any member in evalMembers.
    if (brain.decision.stage == 2 || brain.decision.stage == 4) {
      if (std::find(evalMembers.begin(), evalMembers.end(), actorId) !=
          evalMembers.end()) {
        return std::nullopt;
      }
    }
    if (actorId >= brain.storage.sources.roots.size())
      return std::nullopt;
    auto node = brain.storage.sources.roots[actorId][unsigned(brain.brainId)];
    if (!node)
      return std::nullopt;
    unsigned root = *node;
    while (brain.storage.sources.graph.at(root).parent)
      root = *brain.storage.sources.graph.at(root).parent;
    const auto it = brain.sourceTasks.find(root);
    if (it == brain.sourceTasks.end())
      return std::nullopt;
    const auto tit = brain.tasks.find(it->second);
    if (tit == brain.tasks.end())
      return std::nullopt;
    const auto &t = tit->second;
    if (t.kind == 8u && t.cellTask)
      return m::CampaignCandidateClaim{8u, t.cellTask->winner.cell};
    if ((t.kind == 9u || t.kind == 13u) && t.effectTask)
      return m::CampaignCandidateClaim{t.kind, t.effectTask->winner.effect};
    if (t.kind == 11u && t.kind11Task)
      return m::CampaignCandidateClaim{11u, t.kind11Task->winner.cell};
    return std::nullopt;
  };
  s.distanceSquared = [&c](m::Cell a, m::Cell b) {
    return wrappedDistSq(c.world.dimensions, a, b);
  };
  s.search = [&c, &profile, &geometry, trace = brain.traceSearch](
                 m::CampaignTaskId actorId, int from, int to, bool retreating,
                 int left, bool reset, m::RegionalSearchState &state) {
    m::CampaignCandidatePath result;
    if (from < 0 || to < 0 || unsigned(from) >= c.native.regions.size() ||
        unsigned(to) >= c.native.regions.size()) {
      result.unspent = left;
      return result;
    }
    const auto &a = c.world.creatures.at(actorId);
    auto services = cs::nativeRegionalServices(c, profile.native, geometry, a);
    services.danger = [&](int region) {
      return dangerForActorRegion(c, actorId, region);
    };
    std::array<int, 50> path;
    path.fill(-1);
    const auto mov = actorMovementParams(c, profile, actorId);
    const m::RegionalQuery query{mov, true, retreating, false};
    const bool effectiveReset =
        reset || !state.initialized || state.start != from ||
        state.destination != to;
    const int leftIn = left;
    result.reached = m::searchNavigationRegions(
        c.native.regions, from, to, query, c.world.dimensions, path, left,
        effectiveReset, state, services);
    result.unspent = left;
    if (trace) {
      std::fprintf(stderr,
                   "  [SEARCH] actor=%u from=%d to=%d ret=%d reset=%d exp=%d->%d reached=%d "
                   "mov=(w=%d h=%d f104=%d mk=%d) conns=",
                   actorId, from, to, int(retreating), int(reset), leftIn, left,
                   int(result.reached), mov.type_08, mov.type_0c, mov.object_104, mov.type_44);
      int nAct = 0, nAdm = 0;
      for (const auto &e : c.native.regions[unsigned(from)].connections) {
        if (e.cost != 0) {
          ++nAct;
          if (m::regionConnectionAdmitted(e, mov))
            ++nAdm;
        }
      }
      std::fprintf(stderr, "%d/%d", nAdm, nAct);
      if (nAct > 0 && nAdm == 0) {
        for (const auto &e : c.native.regions[unsigned(from)].connections) {
          if (e.cost != 0) {
            std::fprintf(stderr, " (dst=%d cost=%d clr0..2=%d,%d,%d)",
                         e.destination, e.cost, int(e.clearance[0]),
                         int(e.clearance[1]), int(e.clearance[2]));
            break;
          }
        }
      }
      std::fprintf(stderr, "\n");
    }
    if (result.reached) {
      const auto rec = std::find_if(
          state.records.begin(), state.records.end(),
          [&](const auto &v) { return v.node == to; });
      if (rec != state.records.end()) {
        const auto cost = reconstruction::neighbor_movement(rec->movement);
        result.cost = cost.accumulated_cost;
        result.danger = cost.unknown_18;
      }
      result.regions.assign(path.begin(), std::find(path.begin(), path.end(), -1));
      if (result.regions.empty())
        result.regions.push_back(to);
      // Exact Chaos.exe 0x0053a380 -> 0x00432450: regional path vector always
      // runs from goal ([0]) back to start ([N-1]) regardless of retreating.
      std::reverse(result.regions.begin(), result.regions.end());
    }
    return result;
  };
  s.travel = [&c, &profile](m::CampaignTaskId id, int cost) {
    return m::ownerTaskTravelTime(
        cost, cs::nativeOwnerPlannerActor(c, profile.native, id).speed);
  };
  s.risk = [&c](m::CampaignTaskId id, int region) {
    return dangerForActorRegion(c, id, region);
  };
  s.influence = [](m::CampaignTaskId, int) { return 0.0f; };
  s.destinationBlocked = [&c, &profile](int region) {
    return regionSkyBlocked(c, profile, region);
  };
  s.features = [&c, &profile, &brain, evalMembers](
                   m::CampaignTaskId, m::CampaignTaskId context, int duration,
                   const std::array<unsigned, 67> &) {
    const unsigned owner =
        (!evalMembers.empty() && c.world.creatures.at(evalMembers.front()).ai.owner >= 0)
            ? unsigned(c.world.creatures.at(evalMembers.front()).ai.owner)
            : 0u;
    // Context encoding:
    //   0x80000000u: empty enemy context (Kind 8/14 newContext when no enemy group near)
    //   0x10000u + i: Kind 8 nearest enemy memory group i
    //   0x20000u + i: Kind 14 nearest enemy memory group i
    //   0u: Exact Chaos.exe 0x0040fc40 (buildAttackerContextForSource)
    if (context == 0x80000000u) {
      return cs::buildNativeCampaignFeaturePrefix(c, profile.native, owner,
                                                  evalMembers, duration, {});
    }
    if (context >= 0x20000u && context < 0x30000u) {
      const std::size_t idx = std::size_t(context - 0x20000u);
      const std::vector<unsigned> empty;
      const auto &enemies = idx < brain.evaluators.kind14Obs.size()
                                ? brain.evaluators.kind14Obs[idx].actors
                                : empty;
      return cs::buildNativeCampaignFeaturePrefix(c, profile.native, owner,
                                                  evalMembers, duration, enemies);
    }
    if (context >= 0x10000u && context < 0x20000u) {
      const std::size_t idx = std::size_t(context - 0x10000u);
      const std::vector<unsigned> empty;
      const auto &enemies = idx < brain.evaluators.kind8Obs.size()
                                ? brain.evaluators.kind8Obs[idx].actors
                                : empty;
      return cs::buildNativeCampaignFeaturePrefix(c, profile.native, owner,
                                                  evalMembers, duration, enemies);
    }
    // Exact Chaos.exe 0x0040fc40 (buildAttackerContextForSource):
    // collect all living creatures currently attacking any member of evalMembers
    // via active order kind == 3 (Attack) targeting member, OR behavior in {9, 10, 11}
    // with targetCreatureId (+0x64c = ai.target - 1) matching member.
    std::vector<unsigned> attackers;
    for (const auto &e : c.world.creatures) {
      if (!actorLiving(e))
        continue;
      const auto &ex = c.execution.at(e.ai.slot);
      const m::CreatureOrder *curOrder = nullptr;
      if (ex.orderCursor) {
        for (const auto &ord : ex.orders) {
          if (ord.serial == *ex.orderCursor) {
            curOrder = &ord;
            break;
          }
        }
      }
      if (!curOrder && !ex.orders.empty())
        curOrder = &ex.orders.front();
      const bool orderAttack = curOrder && curOrder->kind == 3u;
      const bool behAttack =
          (e.ai.behavior == 9u || e.ai.behavior == 10u || e.ai.behavior == 11u);
      if (!orderAttack && !behAttack)
        continue;
      for (unsigned mSlot : evalMembers) {
        const bool matchOrder = orderAttack && curOrder->target == int(mSlot);
        const bool matchTarget = (e.ai.target == int(mSlot));
        if (matchOrder || matchTarget) {
          attackers.push_back(e.ai.slot);
          break;
        }
      }
    }
    return cs::buildNativeCampaignFeaturePrefix(c, profile.native, owner,
                                                evalMembers, duration, attackers);
  };
  s.score = [&c, &profile](unsigned kind, unsigned owner,
                           const std::vector<std::int32_t> &features,
                           float influence) {
    return scoreTaskWithBrainModel(c, profile, kind, owner, features,
                                   influence);
  };
  return s;
}

m::CampaignTaskPreparationServices buildPrepServices(
    const cs::Continuation &c, const std::vector<unsigned> &evalMembers) {
  m::CampaignTaskPreparationServices p;
  p.weight = [&c](unsigned kind, unsigned owner) {
    return ownerWeightForKind(c, kind, owner);
  };
  p.allAssigned = [&c, evalMembers](m::CampaignTaskId) {
    if (evalMembers.empty())
      return false;
    for (unsigned id : evalMembers) {
      if (id >= c.world.creatures.size() || c.world.creatures[id].region < 0)
        return false;
    }
    return true;
  };
  p.offSpecialCells = [&c, evalMembers](m::CampaignTaskId) {
    for (unsigned id : evalMembers) {
      if (isActorOnPowerPoint(c, id))
        return false;
    }
    return true;
  };
  p.singletonWizardReady = [&c, evalMembers](m::CampaignTaskId) {
    if (evalMembers.size() != 1u)
      return false;
    const auto &a = c.world.creatures.at(evalMembers.front());
    if (!isWizardSpecies(a.ai.kind) || a.block7c != 0u)
      return false;
    // Exact Chaos.exe 0x0040a5b0..0x0040a629: singleton wizard may leave a
    // Place of Power only when [wizard + 0x8f1] (controlled non-wizard
    // creature count) > 0.
    int controlled = 0;
    for (const auto &other : c.world.creatures) {
      if (actorLiving(other) && other.ai.owner == a.ai.owner &&
          !isWizardSpecies(other.ai.kind))
        ++controlled;
    }
    return controlled > 0;
  };
  p.allReady = [&c, evalMembers](m::CampaignTaskId) {
    for (unsigned id : evalMembers) {
      const auto &a = c.world.creatures.at(id);
      if (a.block7c != 0u || a.block723 != 0u)
        return false;
    }
    return true;
  };
  p.hasWizard = [&c, evalMembers](m::CampaignTaskId) {
    for (unsigned id : evalMembers) {
      if (isWizardSpecies(c.world.creatures.at(id).ai.kind))
        return true;
    }
    return false;
  };
  p.commander = [&c](unsigned owner) -> std::optional<m::CampaignTaskId> {
    const int cmd = livingCommanderForOwner(c, owner);
    return cmd >= 0 ? std::optional<m::CampaignTaskId>(unsigned(cmd))
                    : std::nullopt;
  };
  p.distressed = [&c](m::CampaignTaskId cmd) {
    return ownerDistressed(c, cmd);
  };
  p.beginActors = [](m::CampaignTaskId) { return 0u; };
  p.prefixContext = [](m::CampaignTaskId) { return 0u; };
  p.deadline = [memberCount = int(evalMembers.size())](int tick, unsigned kind,
                                                       m::CampaignTaskId) {
    return taskDeadlineForKind(tick, kind, memberCount);
  };
  return p;
}

void prepareKind5(Pe32DualOwnerBrain::Kind5ScanState &st,
                  const Pe32DualBrainCommandBridge *bridge, int brainId,
                  const std::vector<unsigned> &members,
                  bool hasParent = false) {
  st = {};
  if (brainId != 0 || hasParent || !bridge || !bridge->canInteract ||
      !bridge->nextCandidate || members.empty())
    return;
  bool anyInteract = false;
  for (unsigned id : members) {
    if (bridge->canInteract(id)) {
      anyInteract = true;
      break;
    }
  }
  if (!anyInteract)
    return;
  st.eligible = true;
  st.fresh = true;
  st.members = members;
  st.memberIndex = 0u;
  st.eventCursor = 0u;
  st.cap = 150;
  st.probe = {};
}

std::optional<float> nextKind5(Pe32DualOwnerBrain::Kind5ScanState &st,
                               const Pe32DualBrainCommandBridge *bridge,
                               const cs::Continuation &c, int tick, int &budget,
                               const m::CampaignCandidateServices &cand) {
  if (!st.eligible || !bridge || !bridge->nextCandidate || budget < 0)
    return std::nullopt;
  if (st.fresh) {
    st.fresh = false;
    st.memberIndex = 0u;
    st.eventCursor = 0u;
    st.cap = 150;
    st.probe = {};
  }
  auto searchFn = [&](unsigned actorId, int from, int to, int left, bool reset,
                      m::RegionalSearchState &state) {
    return cand.search(actorId, from, to, false, left, reset, state);
  };
  for (; st.memberIndex < st.members.size();
       ++st.memberIndex, st.eventCursor = 0u, st.probe = {}, st.cap = 150) {
    const unsigned id = st.members[st.memberIndex];
    if (!bridge->canInteract(id))
      continue;
    if (auto res = bridge->nextCandidate(c, id, tick, budget, searchFn,
                                         st.eventCursor, st.probe, st.cap)) {
      st.candidate = *res;
      return res->score;
    }
    if (budget <= 0)
      return std::nullopt;
  }
  return std::nullopt;
}

// Exact Chaos.exe 0x00413330 (buildOwnerMemoryGroups): collect enemy memory
// groups for Kind 6, Kind 8, and Kind 14 observations.
std::vector<Pe32DualOwnerBrain::ObservationGroupEntry>
collectOwnerMemoryObservationGroups(const cs::Continuation &c,
                                    cs::NativeCreatureGeometry &geometry,
                                    unsigned owner, bool stale) {
  std::vector<Pe32DualOwnerBrain::ObservationGroupEntry> out;
  if (!c.native.ownerKnowledge || owner >= 8u)
    return out;
  m::OwnerMemoryGroups memGroups;
  m::OwnerMemoryGroupServices msvc;
  msvc.skipUnmergeablePairs = true;
  const reconstruction::CreatureMovementParameters shape{4, 1, 1, 3, 0, 0, 0};
  msvc.regional = [&](int rA, int rB, int &middle) -> bool {
    return m::regionalDangerCenter(c.native.regions, rA, rB, shape,
                                   c.world.dimensions, middle);
  };
  msvc.line = [&](m::Cell aCell, m::Cell bCell) -> bool {
    auto h = geometry.movement();
    return reconstruction::test_creature_line(
        {aCell.x, aCell.y, aCell.z}, {bCell.x, bCell.y, bCell.z}, shape,
        {h.dimensions,
         [h](auto pa, auto pb, const auto &pp, int &category, int original) {
           return reconstruction::test_movement(pa, pb, pp, category, original, h);
         }});
  };
  m::buildOwnerMemoryGroups(memGroups, *c.native.ownerKnowledge, owner,
                            int(c.native.tick), stale, c.world.dimensions,
                            c.world.relation, msvc);
  if (memGroups.nodes.empty())
    return out;
  const auto &records = c.native.ownerKnowledge->records[owner];
  for (unsigned rootNode : memGroups.nodes[0].children) {
    if (rootNode >= memGroups.nodes.size())
      continue;
    const auto &gn = memGroups.nodes[rootNode];
    std::vector<unsigned> grp;
    for (int key : m::ownerGroupKeys(memGroups, rootNode)) {
      auto it = std::find_if(records.begin(), records.end(),
                             [key](const auto &row) {
                               return row.memory.key == key;
                             });
      if (it != records.end() && it->memory.actor.slot >= 0 &&
          std::size_t(it->memory.actor.slot) < c.world.creatures.size()) {
        grp.push_back(unsigned(it->memory.actor.slot));
      }
    }
    if (grp.empty())
      continue;
    Pe32DualOwnerBrain::ObservationGroupEntry entry;
    entry.actors = std::move(grp);
    entry.position = gn.position;
    entry.uncertaintySquared = gn.uncertaintySquared;
    out.push_back(std::move(entry));
  }
  return out;
}

// Kind 6 (Aggressive Attack) stateful prepare & nextCandidate.
void prepareKind6(Pe32DualOwnerBrain::Kind6ScanState &st,
                  const cs::Continuation &c,
                  cs::NativeCreatureGeometry &geometry, int brainId, int tick,
                  unsigned owner, const std::vector<unsigned> &members,
                  bool hasParent = false) {
  st = {};
  if (brainId != 0 || hasParent || members.empty() ||
      ownerWeightForKind(c, 6u, owner) == 0)
    return;
  const int cmd = livingCommanderForOwner(c, owner);
  if (cmd < 0)
    return;
  bool hasWiz = false;
  bool allOffSpecialCells = true;
  for (unsigned id : members) {
    const auto &a = c.world.creatures.at(id);
    if (a.region < 0)
      return;
    if (isActorOnPowerPoint(c, id))
      allOffSpecialCells = false;
    if (isWizardSpecies(a.ai.kind) && a.block7c == 0u)
      hasWiz = true;
  }
  // Exact Chaos.exe 0x00431c2a..0x00431c5f (owner_task_lifecycle.cpp:9):
  // require (allOffSpecialCells || singletonWizardReady) and unconditional
  // !ownerDistressed(commander).
  if (!allOffSpecialCells) {
    bool singletonWizardReady = false;
    if (members.size() == 1u) {
      const auto &a = c.world.creatures.at(members.front());
      if (isWizardSpecies(a.ai.kind) && a.block7c == 0u) {
        int controlled = 0;
        for (const auto &other : c.world.creatures) {
          if (actorLiving(other) && other.ai.owner == a.ai.owner &&
              !isWizardSpecies(other.ai.kind))
            ++controlled;
        }
        singletonWizardReady = controlled > 0;
      }
    }
    if (!singletonWizardReady)
      return;
  }
  if (ownerDistressed(c, unsigned(cmd)))
    return;

  // Exact Chaos.exe 0x00431c7a -> 0x00413330 (buildOwnerMemoryGroups with stale=true).
  if (c.native.ownerKnowledge && owner < 8u) {
    m::OwnerMemoryGroups memGroups;
    m::OwnerMemoryGroupServices msvc;
    msvc.skipUnmergeablePairs = true;
    const reconstruction::CreatureMovementParameters shape{4, 1, 1, 3, 0, 0, 0};
    msvc.regional = [&](int rA, int rB, int &middle) -> bool {
      return m::regionalDangerCenter(c.native.regions, rA, rB, shape,
                                     c.world.dimensions, middle);
    };
    msvc.line = [&](m::Cell aCell, m::Cell bCell) -> bool {
      auto h = geometry.movement();
      return reconstruction::test_creature_line(
          {aCell.x, aCell.y, aCell.z}, {bCell.x, bCell.y, bCell.z}, shape,
          {h.dimensions,
           [h](auto pa, auto pb, const auto &pp, int &category, int original) {
             return reconstruction::test_movement(pa, pb, pp, category, original, h);
           }});
    };
    m::buildOwnerMemoryGroups(memGroups, *c.native.ownerKnowledge, owner,
                              int(c.native.tick), true, c.world.dimensions,
                              c.world.relation, msvc);
    if (!memGroups.nodes.empty()) {
      const auto &records = c.native.ownerKnowledge->records[owner];
      for (unsigned rootNode : memGroups.nodes[0].children) {
        if (rootNode >= memGroups.nodes.size())
          continue;
        const auto &gn = memGroups.nodes[rootNode];
        if (gn.region < 0 || std::size_t(gn.region) >= c.native.regions.size())
          continue;
        std::vector<unsigned> grp;
        for (int key : m::ownerGroupKeys(memGroups, rootNode)) {
          auto it = std::find_if(records.begin(), records.end(),
                                 [key](const auto &row) {
                                   return row.memory.key == key;
                                 });
          if (it != records.end() && it->memory.actor.slot >= 0 &&
              std::size_t(it->memory.actor.slot) < c.world.creatures.size()) {
            grp.push_back(unsigned(it->memory.actor.slot));
          }
        }
        if (grp.empty())
          continue;
        st.enemyGroups.push_back(std::move(grp));
        st.groupRegions.push_back(gn.region);
        st.groupCenters.push_back(gn.position);
        st.groupUncertainty.push_back(
            int(std::sqrt(static_cast<long double>(gn.uncertaintySquared))));
      }
    }
  }
  st.eligible = !st.enemyGroups.empty();
  st.fresh = true;
  st.hasWizard = hasWiz;
  st.owner = owner;
  st.members = members;
  st.deadline = taskDeadlineForKind(tick, 6u, int(members.size()));
}

std::optional<float> nextKind6(Pe32DualOwnerBrain::Kind6ScanState &st,
                               const cs::Continuation &c,
                               const Profile &profile, int tick, int &budget,
                               m::RandomState &random,
                               const m::CampaignCandidateServices &cand) {
  if (!st.eligible)
    return std::nullopt;
  if (st.fresh) {
    st.fresh = false;
    st.groupIndex = 0u;
    st.memberIndex = 0u;
    st.probe = {};
    st.travel = st.danger = st.startRisk = st.maxRisk = 0;
  }
  while (st.groupIndex < st.enemyGroups.size() && tick <= st.deadline &&
         budget >= 0) {
    const int goal = st.groupRegions[st.groupIndex];
    bool reachedAll = true;
    while (st.memberIndex < st.members.size()) {
      const unsigned actorId = st.members[st.memberIndex];
      const auto &a = c.world.creatures.at(actorId);
      if (a.region < 0)
        return std::nullopt;
      if (!st.probe.started)
        st.probe.remaining = 20; // Exact Chaos.exe 0x004324c9: Kind 6 cap = 20 (0x14).
      const int grant = std::min(budget, st.probe.remaining);
      const int expansions = int(grant / kProbeScale);
      const auto path = cand.search(actorId, a.region, goal, st.hasWizard, expansions,
                                    !st.probe.started, st.probe.search);
      const int refund = path.unspent > 0
                             ? int(std::max(1.0, path.unspent * kProbeScale))
                             : path.unspent;
      budget = budget - grant + refund;
      st.probe.remaining = st.probe.remaining - grant + refund;
      st.probe.started = true;
      if (budget <= 0)
        return std::nullopt;
      if (!path.reached) {
        reachedAll = false;
        break;
      }
      st.travel = std::max(st.travel, cand.travel(actorId, path.cost));
      st.danger += path.danger;
      if (!path.regions.empty()) {
        st.startRisk += cand.risk(actorId, path.regions.front());
        for (int r : path.regions)
          st.maxRisk = std::max(st.maxRisk, cand.risk(actorId, r));
      }
      ++st.memberIndex;
      st.probe = {};
    }
    const std::size_t finishedIdx = st.groupIndex++;
    st.memberIndex = 0u;
    st.probe = {};
    if (!reachedAll) {
      st.travel = st.danger = st.startRisk = st.maxRisk = 0;
      continue;
    }
    Pe32DualOwnerBrain::HostileGroupCandidate out;
    out.enemies = st.enemyGroups[finishedIdx];
    out.position = st.groupCenters[finishedIdx];
    out.region = goal;
    out.travel = st.travel;
    out.danger = st.danger;
    out.startRisk = st.startRisk;
    out.maxRisk = st.maxRisk;
    // Exact Chaos.exe 0x00432547: fadd ds:0x5c5a78 (600.0f), not 50.0f.
    out.duration = m::campaign_detail::truncate(
        m::campaign_detail::exponential(random, 100) + st.travel + 600);

    const std::array<int, 67> prefix = cs::buildNativeCampaignFeaturePrefix(
        c, profile.native, st.owner, st.members, out.duration, out.enemies);
    std::vector<std::int32_t> feats(prefix.begin(), prefix.end());
    const int count = std::max(1, int(st.members.size()));
    const int uncertainty = finishedIdx < st.groupUncertainty.size()
                                ? st.groupUncertainty[finishedIdx]
                                : 0;
    // Exact Chaos.exe Kind 6 feature suffix (0x0043264d..0x00432707):
    // {sqrt(uncertaintySq), travel, pathDanger / count, startRisk / count,
    //  regionSkyBlocked(goal)}.
    const int skyBlocked =
        (cand.destinationBlocked && cand.destinationBlocked(out.region)) ? 1 : 0;
    feats.insert(feats.end(), {uncertainty, out.travel, out.danger / count,
                               out.startRisk / count, skyBlocked});
    const float score =
        scoreTaskWithBrainModel(c, profile, 6u, st.owner, feats, 0.0f);
    st.candidate = std::move(out);
    st.travel = st.danger = st.startRisk = st.maxRisk = 0;
    return score;
  }
  return std::nullopt;
}

} // namespace

void Pe32DualOwnerBrain::BrainInstance::clear(int id) {
  brainId = id;
  driver = {};
  storage = {};
  storage.manager.kind = unsigned(id);
  storage.sources.mode = 3u;
  nextSerial = 0u;
  tasks.clear();
  sourceTasks.clear();
  hasDecision = false;
  decisionRoot = 0u;
  decision = {};
  selection = {};
  decisionInputs = {};
  hasOther = false;
  otherRoot = 0u;
  brain1Scan = {};
  evaluators = {};
  bestEvaluators = {};
  generalRestart = true;
  generalPhase = 0u;
  generalKind5 = {};
  generalKind12 = {};
  generalKind12Scan = {};
  generalKind14 = {};
  generalKind14Scan = {};
}

bool Pe32DualOwnerBrain::isBrain1SpellKind(unsigned kind) noexcept {
  return brain1_detail::isBrain1SpellKind(kind);
}

unsigned Pe32DualOwnerBrain::brain1SpellIdForKind(unsigned kind) noexcept {
  return brain1_detail::spellIdForBrain1Kind(kind);
}

void Pe32DualOwnerBrain::reset() {
  brains[0].clear(0);
  brains[1].clear(1);
  initialized = false;
  drawLog.clear();
}

void enablePe32DualOwnerBrain(Profile &profile, bool traceEnabled) {
  if (!profile.pe32DualOwnerBrain)
    profile.pe32DualOwnerBrain = std::make_shared<Pe32DualOwnerBrain>();
  profile.pe32DualOwnerBrain->traceEnabled = traceEnabled;
}

void Pe32DualOwnerBrain::resetFromContinuation(const cs::Continuation &c,
                                               bool) {
  brains[0].clear(0);
  brains[1].clear(1);
  drawLog.clear();
  const unsigned creatureCount = unsigned(c.world.creatures.size());
  for (int b = 0; b < 2; ++b) {
    auto &br = brains[unsigned(b)];
    // Exact Chaos.exe 0x004156b0 (OwnerBrain::Reset): brain clock always resets
    // to 0 on battle start and post-.sav LoadGame, then increments +1 per
    // OwnerBrain::Update (advanceOwnerBrainDriver).
    br.driver.clock = 0;
    br.storage.sources.roots.assign(creatureCount, {});
    br.storage.sources.actorFlag8e5.assign(creatureCount, 0u);
    if (c.native.ownerSources &&
        c.native.ownerSources->storage.sources.actorFlag8e5.size() ==
            creatureCount) {
      br.storage.sources.actorFlag8e5 =
          c.native.ownerSources->storage.sources.actorFlag8e5;
    }
    for (unsigned o = 0; o < 8u; ++o)
      br.storage.sources.controllers[o] = livingCommanderForOwner(c, o);
  }

  // Exact Chaos.exe 0x00416b80 (OwnerBrain::Reset): iterate creatures in
  // ascending CreatureManager (PE32 slot) order.
  std::vector<unsigned> order;
  order.reserve(creatureCount);
  for (unsigned slot = 0; slot < creatureCount; ++slot) {
    if (actorLiving(c.world.creatures[slot]))
      order.push_back(slot);
  }
  std::sort(order.begin(), order.end(), [&](unsigned lhs, unsigned rhs) {
    const auto lp = pe32SlotOf(c, lhs);
    const auto rp = pe32SlotOf(c, rhs);
    return (lp != rp) ? (lp < rp) : (lhs < rhs);
  });

  for (int b = 0; b < 2; ++b) {
    auto &br = brains[unsigned(b)];
    for (unsigned slot : order) {
      if (creatureAdmittedToBrain(c, b, slot))
        addLeafNodeToBrain(br, c, slot, true);
    }
    if (traceEnabled) {
      std::fprintf(stderr,
                   "[BRAIN-LOCKSTEP] reset brain=%d tick=%u nodes=%zu\n", b,
                   c.native.tick, br.storage.manager.nodes.size());
      if (b == 0) {
        if (c.native.wizards) {
          const auto &pps = c.native.wizards->strategic.powerPoints;
          const auto &pprs = c.native.wizards->strategic.powerPointRegions;
          std::fprintf(stderr, "  PoPs (%zu, regions=%zu):\n", pps.size(), pprs.size());
          for (std::size_t pi = 0; pi < pps.size(); ++pi) {
            const int r = (pi < pprs.size()) ? pprs[pi] : -1;
            const auto rp = (r >= 0 && std::size_t(r) < c.native.regions.size())
                                ? c.native.regions[std::size_t(r)].position
                                : m::Cell{-1, -1, -1};
            std::fprintf(stderr, "    pop[%zu]=(%d,%d,%d) reg=%d regPos=(%d,%d,%d)\n",
                         pi, pps[pi].x, pps[pi].y, pps[pi].z, r, rp.x, rp.y, rp.z);
          }
        }
        std::fprintf(stderr, "  ALL living creatures (%zu):\n", order.size());
        for (unsigned slot : order) {
          const auto &a = c.world.creatures[slot];
          std::fprintf(stderr,
                       "    slot=%u pe32=%u sp=%u own=%d hum=%u reg=%d f704=%u "
                       "s8e5=%u f8e5=%u pos=(%d,%d,%d) beh=%u vis=[%u,%u,%u,%u]\n",
                       slot, pe32SlotOf(c, slot), a.ai.type, a.ai.owner,
                       (a.ai.owner >= 0 && a.ai.owner < 8)
                           ? unsigned(c.world.human[unsigned(a.ai.owner)])
                           : 9u,
                       a.region, a.ai.flag704,
                       slot < c.execution.size() ? c.execution[slot].strategyGuard : 0u,
                       (c.native.ownerSources &&
                        slot < c.native.ownerSources->storage.sources.actorFlag8e5.size())
                           ? c.native.ownerSources->storage.sources.actorFlag8e5[slot]
                           : 0u,
                       a.ai.position.x, a.ai.position.y, a.ai.position.z,
                       a.ai.behavior, a.ai.visible[0], a.ai.visible[1],
                       a.ai.visible[2], a.ai.visible[3]);
        }
      }
    }
  }
  seenAliveGen.assign(creatureCount, 0u);
  seenOwner.assign(creatureCount, -1);
  seenFlag8e5.assign(creatureCount, 0u);
  for (unsigned slot = 0; slot < creatureCount; ++slot) {
    const auto &a = c.world.creatures[slot];
    if (actorLiving(a)) {
      seenAliveGen[slot] =
          (slot < c.generations.size() && c.generations[slot] != 0u)
              ? c.generations[slot]
              : 1u;
      seenOwner[slot] = static_cast<std::int8_t>(a.ai.owner);
      const bool f8e5 =
          (slot < c.execution.size() && c.execution[slot].strategyGuard != 0u) ||
          (c.native.ownerSources &&
           slot < c.native.ownerSources->storage.sources.actorFlag8e5.size() &&
           c.native.ownerSources->storage.sources.actorFlag8e5[slot] != 0u);
      seenFlag8e5[slot] = f8e5 ? 1u : 0u;
    }
  }
  initialized = true;
}

std::vector<std::uint32_t> Pe32DualOwnerBrain::activeCommandEventIds() const {
  std::vector<std::uint32_t> out;
  for (const auto &[serial, task] : brains[0].tasks) {
    (void)serial;
    if (task.kind == 5u && task.commandCand && !task.complete)
      out.push_back(task.commandCand->eventId);
  }
  return out;
}

void Pe32DualOwnerBrain::syncAdmissions(cs::Continuation &c) {
  if (!initialized || !c.native.ownerSources)
    return;
  const unsigned tick = c.native.tick;
  const unsigned creatureCount = unsigned(c.world.creatures.size());
  if (seenAliveGen.size() < creatureCount) {
    seenAliveGen.resize(creatureCount, 0u);
    seenOwner.resize(creatureCount, -1);
    seenFlag8e5.resize(creatureCount, 0u);
  }
  for (int b = 0; b < 2; ++b) {
    auto &br = brains[unsigned(b)];
    if (br.storage.sources.roots.size() < creatureCount)
      br.storage.sources.roots.resize(creatureCount);
    if (br.storage.sources.actorFlag8e5.size() < creatureCount)
      br.storage.sources.actorFlag8e5.resize(creatureCount, 0u);
    if (c.native.ownerSources->storage.sources.actorFlag8e5.size() ==
        creatureCount) {
      br.storage.sources.actorFlag8e5 =
          c.native.ownerSources->storage.sources.actorFlag8e5;
    }
    for (unsigned o = 0; o < 8u; ++o)
      br.storage.sources.controllers[o] = livingCommanderForOwner(c, o);

    std::vector<unsigned> newSlots;
    for (unsigned slot = 0; slot < creatureCount; ++slot) {
      const bool registeredInWorldSources =
          (b == 0) && c.native.ownerSources &&
          slot < c.native.ownerSources->storage.sources.roots.size() &&
          c.native.ownerSources->storage.sources.roots[slot][0].has_value();
      if (br.storage.sources.roots[slot][unsigned(b)].has_value() ||
          !creatureAdmittedToBrain(c, b, slot, registeredInWorldSources))
        continue;
      const auto &a = c.world.creatures[slot];
      const std::uint32_t curGen =
          (slot < c.generations.size() && c.generations[slot] != 0u)
              ? c.generations[slot]
              : 1u;
      const bool f8e5 =
          (slot < c.execution.size() && c.execution[slot].strategyGuard != 0u) ||
          (c.native.ownerSources &&
           slot < c.native.ownerSources->storage.sources.actorFlag8e5.size() &&
           c.native.ownerSources->storage.sources.actorFlag8e5[slot] != 0u);
      const bool alreadySeen = (seenAliveGen[slot] == curGen) &&
                               (seenOwner[slot] == static_cast<std::int8_t>(a.ai.owner)) &&
                               (!f8e5 || seenFlag8e5[slot] != 0u);
      if (alreadySeen)
        continue;
      newSlots.push_back(slot);
    }
    if (newSlots.empty())
      continue;
    std::sort(newSlots.begin(), newSlots.end(),
              [&](unsigned lhs, unsigned rhs) {
                const auto lp = pe32SlotOf(c, lhs);
                const auto rp = pe32SlotOf(c, rhs);
                return (lp != rp) ? (lp < rp) : (lhs < rhs);
              });
    for (unsigned slot : newSlots) {
      const unsigned own = unsigned(c.world.creatures[slot].ai.owner);
      if (traceEnabled) {
        std::fprintf(stderr,
                     "[BRAIN-LOCKSTEP] ADMIT t=%u brain=%d slot=%u pe32Slot=%u "
                     "own=%u sp=%u flag8e5=%u\n",
                     tick, b, slot, pe32SlotOf(c, slot), own,
                     c.world.creatures[slot].ai.type,
                     slot < br.storage.sources.actorFlag8e5.size()
                         ? br.storage.sources.actorFlag8e5[slot]
                         : 0u);
      }
      // Exact Chaos.exe 0x004166c8..0x00416b74 (Brain::RegisterCreature):
      // cs::updateNativeWorldPlannerSources(c) already consumed the 0x004166ec
      // coin-flip draw on creature spawn and recorded whether to attach to the
      // nearest same-owner Brain 0 root (odd draw or >= 20 owned roots).
      const bool attachNearest =
          (b == 0) && !isWizardSpecies(c.world.creatures[slot].ai.kind) &&
          c.native.ownerSources &&
          slot < c.native.ownerSources->actorAttachOnAdmit.size() &&
          c.native.ownerSources->actorAttachOnAdmit[slot] != 0u;
      if (attachNearest) {
        auto &st = br.storage;
        const auto &newCr = c.world.creatures[slot];
        const auto dims = c.world.dimensions;
        auto wrappedDelta = [](int a, int b, int dim) {
          int d = a - b;
          if (dim > 0) {
            if (d > dim / 2)
              d -= dim;
            else if (d < -(dim / 2))
              d += dim;
          }
          return d;
        };
        // Exact Chaos.exe 0x00416703..0x00416837: scan existing Brain 0 leaf nodes
        // belonging to the same owner and pick minimum 0x0040a6b0 distance.
        int bestDist = std::numeric_limits<int>::max();
        std::optional<unsigned> bestRoot;
        for (unsigned nid : st.manager.nodes) {
          const auto &node = st.sources.graph[nid];
          if (!node.actor || node.activity == 0u)
            continue;
          const unsigned peerSlot = *node.actor;
          if (peerSlot >= c.world.creatures.size())
            continue;
          const auto &peer = c.world.creatures[peerSlot];
          if (!peer.ai.active || peer.ai.health == 0u || peer.ai.owner != int(own))
            continue;
          const int dx = wrappedDelta(peer.ai.position.x, newCr.ai.position.x, dims.x) * 32;
          const int dy = wrappedDelta(peer.ai.position.y, newCr.ai.position.y, dims.y) * 32;
          const int dz = (peer.ai.position.z - newCr.ai.position.z) * 16;
          const int dist = int(std::uint32_t(dx * dx + dy * dy + dz * dz) >> 10);
          if (dist < bestDist) {
            bestDist = dist;
            unsigned r = nid;
            while (st.sources.graph[r].parent)
              r = *st.sources.graph[r].parent;
            bestRoot = r;
          }
        }
        // Always allocate the leaf node first (0x0041683d..0x004168d0).
        addLeafNodeToBrain(br, c, slot, false);
        const unsigned newLeaf = *st.sources.roots[slot][0];
        unsigned resultRoot = newLeaf;
        if (bestRoot) {
          const unsigned r = *bestRoot;
          if (!st.sources.graph[r].actor) {
            // Case B (0x00416a6e..0x00416ac1): bestRoot is already a group node.
            st.sources.graph[r].children.push_back(newLeaf);
            st.sources.graph[newLeaf].parent = r;
            resultRoot = r;
          } else {
            // Case A (0x004168f6..0x00416a5c): bestRoot is a leaf node.
            // Skip grouping if bestRoot is the active decision root or otherRoot.
            const bool busyRoot =
                (br.hasDecision && br.decisionRoot == r) ||
                (br.hasOther && br.otherRoot == r);
            if (!busyRoot) {
              const unsigned parentId = unsigned(st.sources.graph.size());
              m::SourceGraphNode pnode;
              pnode.activity = 3u;
              pnode.free.fill(1u);
              pnode.children = {r, newLeaf};
              st.sources.graph.push_back(pnode);
              m::SourceNodeInformation pinfo;
              pinfo.kind = 0u;
              st.sources.information.push_back(pinfo);
              st.manager.nodes.push_back(parentId);
              st.sources.graph[r].parent = parentId;
              st.sources.graph[newLeaf].parent = parentId;
              // Remove r from pending queues now that it is no longer a root.
              auto eraseRoot = [&](auto &q) {
                q.erase(std::remove(q.begin(), q.end(), r), q.end());
              };
              eraseRoot(st.pending.general);
              eraseRoot(st.pending.wizard);
              eraseRoot(st.pending.other);
              eraseRoot(st.pendingRoots);
              // Transfer any active task from r to parentId (0x00416a41..0x00416a5c).
              if (auto tit = br.sourceTasks.find(r); tit != br.sourceTasks.end()) {
                const unsigned serial = tit->second;
                br.sourceTasks.erase(tit);
                if (st.sources.information.at(r).recipient) {
                  m::unbindOwnerSourceTask(
                      st, *st.sources.information[r].recipient);
                }
                br.sourceTasks[parentId] = serial;
                m::bindOwnerSourceTask(st, parentId, allocateRecipientHandle(st));
                if (auto tk = br.tasks.find(serial); tk != br.tasks.end())
                  tk->second.root = parentId;
              }
              resultRoot = parentId;
            }
          }
        }
        // Exact 0x00416b65..0x00416b74: enqueue resulting root iff it has no active task.
        if (br.sourceTasks.find(resultRoot) == br.sourceTasks.end()) {
          auto pushFrontUnique = [](auto &q, unsigned id) {
            if (std::find(q.begin(), q.end(), id) == q.end())
              q.insert(q.begin(), id);
          };
          pushFrontUnique(st.pending.general, resultRoot);
          const auto members = m::ownerSourceMembers(st.sources.graph, resultRoot, 3);
          bool hasWiz = false;
          for (unsigned mid : members) {
            const auto &ma = c.world.creatures.at(mid);
            if (isWizardSpecies(ma.ai.kind) && ma.block7c == 0u) {
              hasWiz = true;
              break;
            }
          }
          if (hasWiz)
            pushFrontUnique(st.pending.wizard, resultRoot);
          else
            pushFrontUnique(st.pending.other, resultRoot);
        }
      } else {
        addLeafNodeToBrain(br, c, slot, true);
      }
    }
  }
  for (unsigned slot = 0; slot < creatureCount; ++slot) {
    const auto &a = c.world.creatures[slot];
    if (actorLiving(a)) {
      seenAliveGen[slot] =
          (slot < c.generations.size() && c.generations[slot] != 0u)
              ? c.generations[slot]
              : 1u;
      seenOwner[slot] = static_cast<std::int8_t>(a.ai.owner);
      const bool f8e5 =
          (slot < c.execution.size() && c.execution[slot].strategyGuard != 0u) ||
          (c.native.ownerSources &&
           slot < c.native.ownerSources->storage.sources.actorFlag8e5.size() &&
           c.native.ownerSources->storage.sources.actorFlag8e5[slot] != 0u);
      seenFlag8e5[slot] = f8e5 ? 1u : 0u;
    } else {
      seenAliveGen[slot] = 0u;
      seenOwner[slot] = -1;
      seenFlag8e5[slot] = 0u;
    }
  }
}

void Pe32DualOwnerBrain::step(cs::Continuation &c, const Profile &profile,
                              m::OwnedCreatureCommands &commands,
                              const cs::NativeConsequences &,
                              const Pe32DualBrainCastCallbacks *castCallbacks) {
  if (!c.native.ownerSources || !c.native.wizards)
    return;
  const unsigned tick = c.native.tick;
  const bool bootstrap =
      (c.native.wizards->pe32Brain1Bootstrap || tick == 1u) &&
      !continuousSavSegment;
  if (!initialized)
    resetFromContinuation(c, bootstrap);
  else
    syncAdmissions(c);

  auto &brainRng = c.native.ownerSources->storage.sources.random;
  // Exact Chaos.exe 0x0046b598..0x0046b5ea & 0x00471af0 (+0x100b0 = 1 at World::Init):
  //   bootstrap (tick 1 / post-LoadGame): 0x7fffffff (capped to 1000000 for ownerCountAllocation)
  //   steady-state: AI_timelimit / 2 = 15 (split to 7 plan / 7 exec by ownerCountAllocation)
  const int totalBudget = bootstrap ? 1000000 : 15;

  cs::NativeCreatureGeometry geometry(c, profile.native);

  for (int b = 0; b < 2; ++b) {
    auto &br = brains[unsigned(b)];
    br.traceSearch = traceEnabled;
    compactOwnerSourceGraphIfNeeded(br);
    // Note: advanceOwnerBrainDriver increments br.driver.clock at entry (0->1->2...),
    // matching Chaos.exe OwnerBrain::Update (+0x14) across both fresh starts and .sav loads.

    // Sync actor admission & leaf activity before OwnerBrain::Update.
    const unsigned creatureCount = unsigned(c.world.creatures.size());
    if (br.storage.sources.roots.size() < creatureCount)
      br.storage.sources.roots.resize(creatureCount);
    if (br.storage.sources.actorFlag8e5.size() < creatureCount)
      br.storage.sources.actorFlag8e5.resize(creatureCount, 0u);
    if (c.native.ownerSources->storage.sources.actorFlag8e5.size() ==
        creatureCount) {
      br.storage.sources.actorFlag8e5 =
          c.native.ownerSources->storage.sources.actorFlag8e5;
    }
    for (unsigned o = 0; o < 8u; ++o)
      br.storage.sources.controllers[o] = livingCommanderForOwner(c, o);

    // Exact Chaos.exe 0x00415cc0..0x00416360 (OwnerBrain::Update) +
    // 0x004168d0/0x00416b57 (Brain::RegisterCreature):
    //   - Newly registered leaves enter with activity = 1 (invisible to mode 2/3).
    //   - Unregistered/dead leaves drop 3 -> 2 (visible to active decision mode 2,
    //     hidden from mode 3) or 1 -> 0 until flushed.
    //   - Pending activity transitions (1 -> 3, 2 -> 0) flush ONLY when
    //     !br.hasDecision at tick start, or once when an active decision finishes.
    for (unsigned nid : br.storage.manager.nodes) {
      auto &node = br.storage.sources.graph[nid];
      if (!node.actor)
        continue;
      const unsigned slot = *node.actor;
      if (!creatureAdmittedToBrain(c, b, slot, /*ignoreFlag704=*/true)) {
        if (node.activity == 3u)
          node.activity = 2u;
        else if (node.activity == 1u)
          node.activity = 0u;
      }
    }
    bool flushedActivityThisTick = false;
    auto flushPendingSourceActivity = [&]() {
      if (flushedActivityThisTick)
        return;
      flushedActivityThisTick = true;
      for (unsigned nid : br.storage.manager.nodes) {
        auto &node = br.storage.sources.graph[nid];
        if (!node.actor)
          continue;
        if (node.activity == 1u)
          node.activity = 3u;
        else if (node.activity == 2u)
          node.activity = 0u;
      }
    };
    if (!br.hasDecision)
      flushPendingSourceActivity();

    auto retireTaskForRoot = [&](unsigned root) {
      const auto it = br.sourceTasks.find(root);
      if (it == br.sourceTasks.end())
        return;
      const unsigned serial = it->second;
      if (const auto tit = br.tasks.find(serial); tit != br.tasks.end()) {
        if (tit->second.kind == 5u && tit->second.commandCand &&
            !tit->second.complete && commandBridge && commandBridge->expireCommand) {
          commandBridge->expireCommand(*tit->second.commandCand);
        } else if (tit->second.brain1Spell) {
          brain1_detail::retireBrain1SpellTask(tit->second, c, commands);
        }
      }
      br.sourceTasks.erase(it);
      br.tasks.erase(serial);
      if (br.storage.sources.information.at(root).recipient)
        m::unbindOwnerSourceTask(br.storage, *br.storage.sources.information[root].recipient);
      auto &eq = br.driver.execution;
      eq.erase(std::remove(eq.begin(), eq.end(), serial), eq.end());
    };

    auto installTaskOnRoot = [&](unsigned root, unsigned owner, unsigned kind,
                                 int duration, float score, bool weighted,
                                 const EvaluatorBank &bank,
                                 std::optional<InstalledTask::Brain1SpellTask>
                                     installedBrain1Spell = std::nullopt) {
      retireTaskForRoot(root);
      const unsigned serial = br.nextSerial++;
      InstalledTask task;
      task.serial = serial;
      task.root = root;
      task.owner = owner;
      task.kind = kind;
      task.started = br.driver.clock;
      task.expires = br.driver.clock + std::max(1, duration);
      task.score = std::clamp(score, -1.0f, 1.0f);
      const auto [succ, att] = ownerOutcomes(c, owner);
      task.baseline = float(double(succ) / double(att + 1));
      task.weighted = weighted;
      if (kind == 5u && bank.kind5.winner) {
        task.commandCand = bank.kind5.winner;
        task.targetCell = bank.kind5.winner->destination;
        task.commandDelay =
            bank.kind5.winner->prePause > 0 ? -bank.kind5.winner->prePause : 0;
        task.commandLastTick = -1;
      } else if (kind == 6u && bank.kind6.winner) {
        task.targetCell = bank.kind6.winner->position;
        task.kind6Enemies = bank.kind6.winner->enemies;
        if (!bank.kind6.winner->enemies.empty())
          task.targetActor = bank.kind6.winner->enemies.front();
        task.savedRisk = bank.kind6.winner->maxRisk;
      } else if (kind == 8u) {
        task.cellTask = bank.kind8;
        const auto &wpos = bank.kind8.winner.position;
        // CampaignCellTask stores Chaos.exe 0x6c5c84 block Z (standing Z - 1).
        task.targetCell = m::Cell{wpos.x, wpos.y, wpos.z + 1};
      } else if (kind == 9u) {
        task.effectTask = bank.kind9;
      } else if (kind == 11u) {
        task.kind11Task = bank.kind11;
        task.targetCell = bank.kind11.winner.position;
      } else if (kind == 12u) {
        task.retreatTask = bank.kind12;
        task.targetCell = bank.kind12.winner.destination;
      } else if (kind == 13u) {
        task.effectTask = bank.kind13;
        const m::CampaignTaskId eid = bank.kind13.winner.effect;
        if (eid >= 0x10000u) {
          const std::size_t wi = std::size_t(eid - 0x10000u);
          if (wi < c.native.worldObjects.size())
            task.targetCell = c.native.worldObjects[wi].position;
        } else if (c.native.wizards &&
                   eid < c.native.wizards->strategic.items.size()) {
          task.targetCell = c.native.wizards->strategic.items[eid].position;
        }
      } else if (kind == 14u) {
        task.guardTask = bank.kind14;
      } else if (kind == 15u) {
        task.summonTask = bank.kind15;
        task.summonExec = {};
      } else if (brain1_detail::isBrain1SpellKind(kind)) {
        if (installedBrain1Spell) {
          task.brain1Spell = std::move(installedBrain1Spell);
        } else if (bank.brain1Winner) {
          InstalledTask::Brain1SpellTask bt;
          bt.plan = *bank.brain1Winner;
          task.brain1Spell = std::move(bt);
        }
      }
      br.tasks[serial] = std::move(task);
      br.sourceTasks[root] = serial;
      m::bindOwnerSourceTask(br.storage, root, allocateRecipientHandle(br.storage));
      if (traceEnabled) {
        std::fprintf(stderr,
                     "[BRAIN-LOCKSTEP] INSTALL t=%u clk=%d brain=%d root=%u serial=%u "
                     "kind=%u score=%.4f dur=%d exp=%d\n",
                     tick, br.driver.clock, b, root, serial, kind, double(score), duration,
                     br.driver.clock + std::max(1, duration));
      }
    };

    auto enqueueTasklessRoot = [&](unsigned r) {
      // Exact Chaos.exe 0x00416fe0: enqueue newly taskless living root into
      // pending.general AND pending.wizard / pending.other (push_front).
      if (r >= br.storage.sources.graph.size() ||
          br.storage.sources.graph[r].parent ||
          br.sourceTasks.find(r) != br.sourceTasks.end())
        return;
      const auto mem = m::ownerSourceMembers(br.storage.sources.graph, r, 3);
      if (mem.empty())
        return;
      auto pushFrontUnique = [](auto &q, unsigned id) {
        if (std::find(q.begin(), q.end(), id) == q.end())
          q.insert(q.begin(), id);
      };
      pushFrontUnique(br.storage.pending.general, r);
      bool hasWiz = false;
      for (unsigned id : mem) {
        const auto &a = c.world.creatures.at(id);
        if (isWizardSpecies(a.ai.kind) && a.block7c == 0u)
          hasWiz = true;
      }
      if (hasWiz)
        pushFrontUnique(br.storage.pending.wizard, r);
      else
        pushFrontUnique(br.storage.pending.other, r);
    };

    m::OwnerBrainDriverServices services;
    services.cleanup = [&]() {
      std::vector<unsigned> toRetire;
      for (const auto &[serial, task] : br.tasks) {
        const auto mem = m::ownerSourceMembers(br.storage.sources.graph, task.root, 3);
        m::OwnerPreviousTask prev;
        prev.started = task.started;
        prev.expires = task.expires;
        prev.value = task.score;
        prev.weighted = task.weighted;
        prev.baseline = task.baseline;
        prev.completed = task.complete;
        m::OwnerReplacementPolicy pol;
        if (mem.empty() ||
            m::retireOwnerTask(prev, task.complete, br.driver.clock, pol))
          toRetire.push_back(task.root);
      }
      for (unsigned root : toRetire) {
        retireTaskForRoot(root);
        enqueueTasklessRoot(root);
      }
      // Prune dead/empty sources when not currently referenced by active decision.
      (void)m::pruneOwnerSources(
          br.storage, c.world,
          br.hasDecision ? std::optional<unsigned>(br.decisionRoot) : std::nullopt,
          br.hasOther ? std::optional<unsigned>(br.otherRoot) : std::nullopt);
    };
    services.snapshot = [](bool) {};
    services.sources = [&]() {
      // Exact Chaos.exe 0x00415da0..0x00415e95: pendingRoots copies ALL
      // manager.nodes (including child nodes whose parent != nullptr).
      return br.storage.manager.nodes;
    };
    services.hasTask = [&](unsigned root) {
      return br.sourceTasks.find(root) != br.sourceTasks.end();
    };
    services.plan = [&](unsigned root, bool specialized, int &budget) {
      if (root >= br.storage.sources.graph.size())
        return;
      const bool hasParent = br.storage.sources.graph[root].parent.has_value();
      const auto members = m::ownerSourceMembers(br.storage.sources.graph, root, 3);
      if (members.empty())
        return;
      const unsigned owner = unsigned(c.world.creatures.at(members.front()).ai.owner);

      // Phase 1: pending.general (0x421f70). Brain 1 and child nodes return immediately.
      if (specialized) {
        if (b != 0 || hasParent)
          return;
        // Exact 0x421f70: only Kind 5 (EVT) / Kind 12 (distressed wizard) / Kind 14 (guard).
        const int cmd = livingCommanderForOwner(c, owner);
        bool hasWiz = false;
        for (unsigned id : members) {
          const auto &a = c.world.creatures.at(id);
          if (isWizardSpecies(a.ai.kind) && a.block7c == 0u)
            hasWiz = true;
        }
        if (hasWiz && cmd >= 0 && ownerDistressed(c, unsigned(cmd))) {
          auto cand = buildCandidateServices(c, profile, geometry, br, members);
          auto prep = buildPrepServices(c, members);
          m::CampaignRetreatPreparationServices rprep;
          rprep.otherEligibleOwner = [&](unsigned own) {
            for (unsigned o = 0; o < 8u; ++o)
              if (o != own && livingCommanderForOwner(c, o) >= 0)
                return true;
            return false;
          };
          rprep.outcomes = [&](m::CampaignTaskId) { return ownerOutcomes(c, owner); };
          rprep.members = [members](m::CampaignTaskId) { return members; };
          rprep.danger = [&](m::CampaignTaskId id) {
            // Exact Chaos.exe 0x00439f8c..0x00439f90: push 1 -> RegionDanger(sub=1).
            return rankRiskForActorRegion(c, id, c.world.creatures.at(id).region);
          };
          m::CampaignRetreatCandidateServices rcand;
          rcand.movement = [&](m::CampaignTaskId id) {
            return actorMovementParams(c, profile, id);
          };
          rcand.region = [&](int r) -> const m::NavigationRegion & {
            return c.native.regions.at(unsigned(r));
          };
          rcand.blocked = [&](unsigned, int r) {
            return r < 0 || unsigned(r) >= c.native.regions.size();
          };
          rcand.rankRisk = [&](m::CampaignTaskId id, int r) {
            return rankRiskForActorRegion(c, id, r);
          };
          if (br.generalRestart) {
            br.generalRestart = false;
            br.generalKind12 = {};
            br.generalKind12.owner = owner;
            br.generalKind12.source = root;
            br.generalKind12Scan = {};
            m::CampaignTaskSource src{root, 0u, false, false,
                                      members.size() == 1u
                                          ? std::optional<m::CampaignTaskId>(members.front())
                                          : std::nullopt};
            m::prepareCampaignRetreatTask(br.generalKind12, src, br.driver.clock, prep, rprep);
          }
          const auto before = brainRng;
          const auto sc = m::nextCampaignRetreatCandidate(
              br.generalKind12, br.generalKind12Scan, br.driver.clock, budget,
              brainRng, cand, rcand);
          captureDraws(*this, tick, b, root, 12u, "0x421f70_k12", before,
                       brainRng, budget);
          if (sc) {
            m::saveCampaignRetreatWinner(br.generalKind12);
            br.evaluators.kind12 = br.generalKind12;
            const int dur = m::installCampaignRetreatLifetime(
                br.evaluators.kind12, [](unsigned, const auto &) { return 0u; });
            installTaskOnRoot(root, owner, 12u, dur, *sc, false, br.evaluators);
            br.generalRestart = true;
            return;
          }
          if (budget <= 0)
            return;
          br.generalRestart = true;
        } else if (commandBridge) {
          // Exact 0x421f70 primary Kind 5 (EVT Command) when not distressed!
          auto cand = buildCandidateServices(c, profile, geometry, br, members);
          if (br.generalRestart) {
            br.generalRestart = false;
            prepareKind5(br.generalKind5, commandBridge, b, members);
          }
          const auto sc = nextKind5(br.generalKind5, commandBridge, c, int(tick),
                                    budget, cand);
          if (sc && br.generalKind5.candidate) {
            br.evaluators.kind5 = br.generalKind5;
            br.evaluators.kind5.winner = br.generalKind5.candidate;
            const int dur =
                commandBridge->installCommand
                    ? commandBridge->installCommand(*br.evaluators.kind5.winner,
                                                    int(tick), c, commands)
                    : br.evaluators.kind5.winner->duration;
            installTaskOnRoot(root, owner, 5u, dur, *sc, false, br.evaluators);
            // Exact owner_campaign_general_queue.cpp:64: installing Kind 5 in
            // 0x421f70 removes source from pending.wizard, pending.other, pendingRoots!
            auto eraseRoot = [&](auto &q) {
              q.erase(std::remove(q.begin(), q.end(), root), q.end());
            };
            eraseRoot(br.storage.pending.wizard);
            eraseRoot(br.storage.pending.other);
            eraseRoot(br.storage.pendingRoots);
            br.generalRestart = true;
            return;
          }
          if (budget <= 0)
            return;
          br.generalRestart = true;
        }
        return;
      }

      // Phase 2/3/4: 0x423590 OwnerSourceDecision -> 0x4284e0 EvaluateTasks.
      if (!br.hasDecision || br.decisionRoot != root) {
        br.hasDecision = true;
        br.decisionRoot = root;
        br.decision = {};
        br.selection = {};
        br.decisionInputs = {};
        br.decisionInputs.members = members;
        for (unsigned id : members) {
          br.decisionInputs.speeds.push_back(
              cs::nativeOwnerPlannerActor(c, profile.native, id).speed);
        }
        // Exact Chaos.exe 0x00423645..0x004238b5 (splitFirst):
        // true for a root with >=2 members when no same-owner root is larger,
        // the source has no active incomplete task, sum(RegionDanger(sub=1))<=0,
        // owner root count < AI_div_g_limit (ds:0x5d865c = 10 from chaos.cfg),
        // and pending wizard/other < AI_div_q_limit (ds:0x5d8660 = 5 from chaos.cfg).
        bool canSplitFirst = !hasParent && members.size() >= 2u &&
                             br.storage.pending.wizard.size() < 5u &&
                             br.storage.pending.other.size() < 5u;
        if (canSplitFirst) {
          if (const auto tit = br.sourceTasks.find(root);
              tit != br.sourceTasks.end() && !br.tasks.at(tit->second).complete) {
            canSplitFirst = false;
          }
        }
        if (canSplitFirst) {
          int netDanger = 0;
          for (unsigned id : members) {
            const auto &a = c.world.creatures.at(id);
            if (a.region >= 0)
              netDanger += rankRiskForActorRegion(c, id, a.region);
          }
          if (netDanger > 0)
            canSplitFirst = false;
        }
        if (canSplitFirst) {
          unsigned ownerRootCount = 0u;
          for (unsigned nid : br.storage.manager.nodes) {
            if (nid >= br.storage.sources.graph.size() ||
                br.storage.sources.graph[nid].parent)
              continue;
            const auto om = m::ownerSourceMembers(br.storage.sources.graph, nid, 3);
            if (om.empty() ||
                c.world.creatures.at(om.front()).ai.owner != int(owner))
              continue;
            ++ownerRootCount;
            if (om.size() > members.size()) {
              canSplitFirst = false;
              break;
            }
          }
          if (ownerRootCount >= 10u)
            canSplitFirst = false;
        }
        br.decisionInputs.splitFirst = canSplitFirst;
        br.decisionInputs.weighted = false;
        // Exact Chaos.exe 0x004239ff..0x00423a5c (AIRandomness):
        // in Campaign (gameMode == 0), roll once against 0x006a29d8
        // whenever an active hostile human army exists for `owner`.
        if (c.native.wizards && c.native.wizards->quickBattleRuntimes.empty() &&
            strategic_detail::hasActiveHostileHumanArmy(c, int(owner))) {
          const auto beforeAir = brainRng;
          const std::uint32_t rollWord = m::nextRandom(brainRng);
          captureDraws(*this, tick, b, root, 0u, "0x423a2b_airand", beforeAir,
                       brainRng, budget);
          br.decisionInputs.weighted = game::pe32ShouldUseRandomAiDecision(
              rollWord, static_cast<std::uint32_t>(profile.difficulty),
              profile.pe32DifficultyTable);
        }
        // Exact Chaos.exe 0x004238d6..0x004239cb: snapshot manager.nodes once at
        // decision start into brain+0x11de5 for stage-1 merge candidate iteration.
        br.decisionNodesSnapshot = br.storage.manager.nodes;
        br.hasOther = false;
        br.otherRoot = 0u;
        br.brain1Scan = {};
        br.evaluators = {};
        br.bestEvaluators = {};
      }

      m::OwnerSourceDecisionServices dsvc;
      dsvc.chooseOther = [&](m::RandomState &rng) {
        // Exact Chaos.exe 0x00423af2..0x00423b30: child nodes (parent != nullptr)
        // and wizardless armies (Army[owner].wizardSlot == -1) exit
        // OwnerSourceDecision after stage 0 without entering stage-1 merge (0x00423d84).
        if (hasParent || livingCommanderForOwner(c, owner) < 0) {
          br.hasOther = false;
          br.decisionInputs.otherMembers.clear();
          br.decisionInputs.otherTask.reset();
          return;
        }
        std::vector<m::OwnerMergeCandidate> choices;
        auto pts = [&](const std::vector<unsigned> &ms) {
          std::vector<m::Cell> out;
          for (unsigned a : ms)
            out.push_back(c.world.creatures.at(a).ai.position);
          return out;
        };
        const auto from = pts(br.decisionInputs.members);
        for (unsigned nid : br.decisionNodesSnapshot) {
          if (nid == root || nid >= br.storage.sources.graph.size() ||
              br.storage.sources.graph[nid].parent)
            continue;
          if (std::find(br.storage.manager.nodes.begin(),
                        br.storage.manager.nodes.end(),
                        nid) == br.storage.manager.nodes.end())
            continue;
          const auto om = m::ownerSourceMembers(br.storage.sources.graph, nid, 3);
          if (om.empty() ||
              c.world.creatures.at(om.front()).ai.owner != int(owner))
            continue;
          const int dist = m::ownerSourceDistance(from, pts(om),
                                                  c.world.dimensions, 125u);
          choices.push_back({nid, dist});
        }
        const auto before = rng;
        const auto pick = m::chooseOwnerMergeCandidate(std::move(choices), rng);
        captureDraws(*this, tick, b, root, 0u, "0x423d84_merge", before, rng,
                     budget);
        br.hasOther = pick.has_value();
        br.decisionInputs.otherMembers.clear();
        br.decisionInputs.otherTask.reset();
        if (pick) {
          br.otherRoot = *pick;
          br.decisionInputs.otherMembers =
              m::ownerSourceMembers(br.storage.sources.graph, *pick, 3);
          if (const auto tit = br.sourceTasks.find(*pick);
              tit != br.sourceTasks.end()) {
            const auto &ot = br.tasks.at(tit->second);
            m::OwnerPreviousTask prev;
            prev.started = ot.started;
            prev.expires = ot.expires;
            prev.value = ot.score;
            prev.weighted = ot.weighted;
            prev.baseline = ot.baseline;
            prev.completed = ot.complete;
            br.decisionInputs.otherTask = prev;
          }
        }
      };

      dsvc.select = [&](const std::vector<unsigned> &evalMembers, bool isRoot,
                        float bias, const m::OwnerPreviousTask *oldTask,
                        bool rejectOne, int &remBudget) -> bool {
        auto cand = buildCandidateServices(c, profile, geometry, br, evalMembers);
        auto prep = buildPrepServices(c, evalMembers);
        // Exact Chaos.exe 0x0044a0c2 ([source+0x5] != 0): source already has an active task.
        // During Stage 2 (merge) / Stage 4 (split), the temporary source has activeTask == nullptr.
        const bool hasActiveTask =
            (br.decision.stage != 2 && br.decision.stage != 4) &&
            br.sourceTasks.find(root) != br.sourceTasks.end();
        const m::CampaignTaskSource src{
            root, unsigned(b), hasParent, hasActiveTask,
            evalMembers.size() == 1u
                ? std::optional<m::CampaignTaskId>(evalMembers.front())
                : std::nullopt};

        m::CampaignCellPreparationServices cellPrep;
        cellPrep.sourceCenter = [&](m::CampaignTaskId) {
          std::vector<m::Cell> pts;
          for (unsigned id : evalMembers)
            pts.push_back(c.world.creatures.at(id).ai.position);
          return m::ownerSourceCenter(pts, c.world.dimensions, 125u);
        };
        cellPrep.cellPosition = [&](m::CampaignTaskId idx) {
          // Exact Chaos.exe 0x6c5c84 (Places of Power): stores terrain block Z
          // (standing Z - 1) so owner_campaign_candidates.cpp atCell() matches
          // actor.position.z == cell.z + 1.
          const auto pt = c.native.wizards->strategic.powerPoints.at(idx);
          return m::Cell{pt.x, pt.y, pt.z - 1};
        };
        cellPrep.distanceSquared = [&](m::Cell a, m::Cell bCell) {
          return wrappedDistSq(c.world.dimensions, a, bCell);
        };
        cellPrep.cellCount = [&]() {
          return unsigned(
              std::min<std::size_t>(15u, c.native.wizards->strategic.powerPoints.size()));
        };
        cellPrep.observations = [&](unsigned own, int, bool stale) {
          br.evaluators.kind8Obs =
              collectOwnerMemoryObservationGroups(c, geometry, own, stale);
          return 1u;
        };
        cellPrep.newContext = []() { return 0x80000000u; };

        m::CampaignCellCandidateServices cellCand;
        cellCand.cellPosition = cellPrep.cellPosition;
        cellCand.cellRegion = [&](m::CampaignTaskId idx) {
          if (idx < c.native.wizards->strategic.powerPointRegions.size())
            return c.native.wizards->strategic.powerPointRegions[idx];
          const auto pt = c.native.wizards->strategic.powerPoints.at(idx);
          int best = -1;
          int bestDist = std::numeric_limits<int>::max();
          for (std::size_t r = 0; r < c.native.regions.size(); ++r) {
            const int d = wrappedDistSq(c.world.dimensions, pt,
                                        c.native.regions[r].position);
            if (d < bestDist) {
              bestDist = d;
              best = int(r);
            }
          }
          return best;
        };
        // Exact Chaos.exe 0x00414eb0 (cellLost): true if any living creature of
        // a DIFFERENT allied owner is stationed on a PoP within distance <= 3
        // of PoP[idx].
        cellCand.cellLost = [&](unsigned own, m::CampaignTaskId idx) {
          if (!c.native.wizards ||
              idx >= c.native.wizards->strategic.powerPoints.size())
            return false;
          const auto popCell = cellPrep.cellPosition(idx);
          for (const auto &cr : c.world.creatures) {
            if (!actorLiving(cr) || cr.ai.owner < 0 || cr.ai.owner >= 8 ||
                unsigned(cr.ai.owner) == own)
              continue;
            if (own < 8u &&
                c.world.relation[own][unsigned(cr.ai.owner)] == 0u)
              continue;
            if (!isActorOnPowerPoint(c, cr.ai.slot))
              continue;
            if (wrappedDistSq(c.world.dimensions, cr.ai.position, popCell) <= 9)
              return true;
          }
          return false;
        };
        // Exact Chaos.exe 0x00434851 (needsSpell): NavigationRegion.danger[owner][4] > 0.
        cellCand.needsSpell = [&](unsigned own, int region) {
          if (own >= 8u || region < 0 ||
              std::size_t(region) >= c.native.regions.size())
            return false;
          return c.native.regions[std::size_t(region)].danger[own][4] > 0u;
        };
        // Exact Chaos.exe 0x0043489e -> 0x00415550: sky-blocked regions restrict
        // PoP-clearing spells to Fireball (62) instead of {34, 72, 88, 62}.
        cellCand.restrictedSpells = [&](int region) {
          return regionSkyBlocked(c, profile, region);
        };
        cellCand.spellWait = [&](m::CampaignTaskId leafSourceId, unsigned spell)
            -> std::optional<int> {
          if (!castCallbacks || !castCallbacks->wait)
            return std::nullopt;
          // Exact Chaos.exe 0x004348b0: owner_campaign_candidates.cpp passes
          // leaf.source (a SourceGraphNode id), so resolve its leaf actor slot.
          const auto leafMembers = m::ownerSourceMembers(
              br.storage.sources.graph, unsigned(leafSourceId), 3);
          if (leafMembers.empty())
            return std::nullopt;
          const unsigned actorId = leafMembers.front();
          if (actorId >= c.world.creatures.size())
            return std::nullopt;
          const auto &a = c.world.creatures[actorId];
          if (!isWizardSpecies(a.ai.kind) || a.block7c != 0u)
            return std::nullopt;
          if (!c.native.wizards)
            return std::nullopt;
          bool learned = false;
          for (const auto &ctrl : c.native.wizards->controllers) {
            if (ctrl.actor == actorId) {
              learned = spell < ctrl.learned.size() && ctrl.learned[spell];
              break;
            }
          }
          if (!learned)
            return std::nullopt;
          return castCallbacks->wait(actorId, spell, 1u);
        };
        cellCand.observations = [&](m::CampaignTaskId) {
          std::vector<m::CampaignTaskId> ids;
          ids.reserve(br.evaluators.kind8Obs.size());
          for (std::size_t i = 0; i < br.evaluators.kind8Obs.size(); ++i)
            ids.push_back(m::CampaignTaskId(0x10000u + i));
          return ids;
        };
        cellCand.observationPosition = [&](m::CampaignTaskId obsId) {
          if (obsId >= 0x10000u && (obsId - 0x10000u) < br.evaluators.kind8Obs.size())
            return br.evaluators.kind8Obs[obsId - 0x10000u].position;
          return m::Cell{};
        };
        cellCand.radiusSquared = [&](m::CampaignTaskId obsId) {
          if (obsId >= 0x10000u && (obsId - 0x10000u) < br.evaluators.kind8Obs.size())
            return br.evaluators.kind8Obs[obsId - 0x10000u].uncertaintySquared;
          return 0;
        };

        m::CampaignRetreatPreparationServices rprep;
        rprep.otherEligibleOwner = [&](unsigned own) {
          for (unsigned o = 0; o < 8u; ++o)
            if (o != own && livingCommanderForOwner(c, o) >= 0)
              return true;
          return false;
        };
        rprep.outcomes = [&](m::CampaignTaskId) { return ownerOutcomes(c, owner); };
        rprep.members = [evalMembers](m::CampaignTaskId) { return evalMembers; };
        rprep.danger = [&](m::CampaignTaskId id) {
          // Exact Chaos.exe 0x00439f8c..0x00439f90: push 1 -> RegionDanger(sub=1).
          return rankRiskForActorRegion(c, id, c.world.creatures.at(id).region);
        };
        m::CampaignRetreatCandidateServices rcand;
        rcand.movement = [&](m::CampaignTaskId id) {
          return actorMovementParams(c, profile, id);
        };
        rcand.region = [&](int r) -> const m::NavigationRegion & {
          return c.native.regions.at(unsigned(r));
        };
        rcand.blocked = [&](unsigned, int r) {
          return r < 0 || unsigned(r) >= c.native.regions.size();
        };
        rcand.rankRisk = [&](m::CampaignTaskId id, int r) {
          return rankRiskForActorRegion(c, id, r);
        };

        m::CampaignGuardPreparationServices gprep;
        gprep.singletonWizard = [&](m::CampaignTaskId) {
          return evalMembers.size() == 1u &&
                 isWizardSpecies(c.world.creatures.at(evalMembers.front()).ai.kind);
        };
        gprep.region = [&](m::CampaignTaskId id) {
          return c.world.creatures.at(id).region;
        };
        gprep.members = [evalMembers](m::CampaignTaskId) { return evalMembers; };
        gprep.actorPool = cand.actorPool;
        gprep.owner = [&](m::CampaignTaskId id) {
          const int own = c.world.creatures.at(id).ai.owner;
          return own >= 0 ? unsigned(own) : 0u;
        };
        // Exact Chaos.exe 0x0043a... (Kind 14 Guard): check ANY active task kind
        // on the actor's root source, including Kind 14 itself (not only cand.claim).
        gprep.activeTaskKind = [&](m::CampaignTaskId id) -> std::optional<unsigned> {
          if (id >= br.storage.sources.roots.size())
            return std::nullopt;
          const auto nodeOpt = br.storage.sources.roots[id][unsigned(b)];
          if (!nodeOpt)
            return std::nullopt;
          unsigned r = *nodeOpt;
          while (r < br.storage.sources.graph.size() &&
                 br.storage.sources.graph[r].parent) {
            r = *br.storage.sources.graph[r].parent;
          }
          const auto sit = br.sourceTasks.find(r);
          if (sit == br.sourceTasks.end())
            return std::nullopt;
          const auto tit = br.tasks.find(sit->second);
          if (tit == br.tasks.end())
            return std::nullopt;
          return tit->second.kind;
        };
        gprep.observations = [&](unsigned own, int, bool stale) {
          br.evaluators.kind14Obs =
              collectOwnerMemoryObservationGroups(c, geometry, own, stale);
          return 1u;
        };
        gprep.newContext = []() { return 0x80000000u; };
        const m::CampaignGuardObservations noGuardObs{
            [&](m::CampaignTaskId) {
              std::vector<m::CampaignTaskId> ids;
              ids.reserve(br.evaluators.kind14Obs.size());
              for (std::size_t i = 0; i < br.evaluators.kind14Obs.size(); ++i)
                ids.push_back(m::CampaignTaskId(0x20000u + i));
              return ids;
            },
            [&](m::CampaignTaskId obsId) {
              if (obsId >= 0x20000u && (obsId - 0x20000u) < br.evaluators.kind14Obs.size())
                return br.evaluators.kind14Obs[obsId - 0x20000u].position;
              return m::Cell{};
            },
            [&](m::CampaignTaskId obsId) {
              if (obsId >= 0x20000u && (obsId - 0x20000u) < br.evaluators.kind14Obs.size())
                return br.evaluators.kind14Obs[obsId - 0x20000u].uncertaintySquared;
              return 0;
            }};

        m::CampaignKind11PreparationServices k11prep{prep};
        m::CampaignKind11CandidateServices k11cand;
        k11cand.common = cand;
        k11cand.regionCount = [&]() { return unsigned(c.native.regions.size()); };
        k11cand.regionPosition = [&](int r) {
          return c.native.regions.at(unsigned(r)).position;
        };
        k11cand.sight = [&](m::CampaignTaskId id) {
          const auto &a = c.world.creatures.at(id);
          const auto &ty = profile.native.types.at(a.ai.type);
          std::uint32_t viewTiles = 10u;
          if (c.native.ownerVisibility &&
              id < c.native.ownerVisibility->definitions.size()) {
            viewTiles = std::uint32_t(
                std::max(1, c.native.ownerVisibility->definitions[id].range));
          }
          return m::CampaignKind11Sight{std::max(1, ty.height), viewTiles};
        };
        k11cand.visible = [&](m::Cell from, m::Cell to, std::uint32_t width) {
          // Exact Chaos.exe 0x004d47c0 (3D tile Bresenham LOS via 0x004d0a70/0x004d09a0):
          // returns true when target is NOT visible (blocked by solid/restricted tile
          // or exceeding width >> 5 tiles), false when clear line-of-sight reaches `to`.
          const auto d = c.world.dimensions;
          if (d.x <= 0 || d.y <= 0 || d.z <= 0)
            return true;
          auto wrapC = [](int v, int span) {
            v %= span;
            return v < 0 ? v + span : v;
          };
          const int fx = wrapC(from.x, d.x), fy = wrapC(from.y, d.y), fz = from.z;
          const int tx = wrapC(to.x, d.x), ty = wrapC(to.y, d.y), tz = to.z;
          int cx = fx, cy = fy, cz = fz;
          std::int32_t dist = 0;
          auto ray = game::Pe32Ray3D::init(cx, cy, cz, tx, ty, tz, d.x, d.y, 1, &dist);
          dist = 0;
          const unsigned maxDistTiles = width >> 5u;
          const int maxSteps = 4 * (d.x + d.y + std::abs(tz - fz) + 16);
          for (int step = 0; step < maxSteps; ++step) {
            if (cx == tx && cy == ty && cz == tz)
              return false; // 0x4d48e6: reached target unobstructed -> visible (reject scout)
            if (cx != fx || cy != fy || cz != fz) {
              if (cz < 0 || cz >= d.z)
                return true;
              const auto &cell = c.native.cells.at(
                  (std::size_t(cz) * std::size_t(d.y) + std::size_t(cy)) * std::size_t(d.x) +
                  std::size_t(cx));
              if (cell.kind != 0u && (cell.flags & 0x80u) == 0u)
                return true; // 0x4d48ef: blocked by solid tile -> not visible
              if ((cell.flags & 0x30u) != 0u && (cell.flags & 0x10u) == 0u)
                return true; // 0x4d48ef: blocked by restricted tile -> not visible
            }
            ray.step(cx, cy, cz, dist);
            cx = wrapC(cx, d.x);
            cy = wrapC(cy, d.y);
            // 0x4d48c4..0x4d48d8: (dist / 2) > (width >> 5) unsigned -> out of range
            if (static_cast<unsigned>(dist / 2) > maxDistTiles)
              return true;
          }
          return true;
        };
        k11cand.expand = [&](m::CampaignTaskId actorId, int reg,
                             const reconstruction::MovementPayload &prior) {
          std::vector<reconstruction::Candidate> out;
          if (reg < 0 || unsigned(reg) >= c.native.regions.size())
            return out;
          const auto mov = actorMovementParams(c, profile, actorId);
          const auto priorMov = reconstruction::neighbor_movement(prior);
          for (const auto &edge : c.native.regions[unsigned(reg)].connections) {
            if (!m::regionConnectionAdmitted(edge, mov) || edge.destination < 0)
              continue;
            reconstruction::Candidate candEdge;
            candEdge.node = reconstruction::NodeId(edge.destination);
            candEdge.edge_cost = edge.cost;
            reconstruction::NeighborMovement nextMov = priorMov;
            nextMov.accumulated_cost += edge.cost;
            nextMov.unknown_18 += dangerForActorRegion(c, actorId, edge.destination);
            candEdge.movement = reconstruction::movement_payload(nextMov);
            out.push_back(candEdge);
          }
          return out;
        };
        k11cand.remaining = [](const m::CampaignWizardBudget &wb) {
          return wb.count;
        };
        k11cand.memberCount = [evalMembers](m::CampaignTaskId) {
          return int(evalMembers.size());
        };

        // Brain 1 Kind 15 (Summon) helpers.
        auto findWizardController =
            [&](unsigned actorSlot) -> const cs::NativeWizardController * {
          if (!c.native.wizards)
            return nullptr;
          for (const auto &ctrl : c.native.wizards->controllers)
            if (ctrl.actor == actorSlot)
              return &ctrl;
          return nullptr;
        };
        auto buildKind15Caster = [&](unsigned actorSlot) {
          m::CampaignSummonCaster cc;
          const auto &a = c.world.creatures.at(actorSlot);
          cc.owner = a.ai.owner >= 0 ? unsigned(a.ai.owner) : 0u;
          cc.source = root;
          unsigned occupied = 0u;
          for (const auto &cr : c.world.creatures) {
            if (actorLiving(cr) && cr.ai.owner == a.ai.owner &&
                !isWizardSpecies(cr.ai.kind) && cr.ai.type != 22u) {
              ++occupied;
            }
          }
          cc.occupied = int(occupied);
          const auto *ctrl = findWizardController(actorSlot);
          cc.capacity = int(ctrl && ctrl->spellbook.enabled
                                ? ctrl->spellbook.controlLimit
                                : 4u);
          const auto [succ, att] = ownerOutcomes(c, cc.owner);
          cc.successes = succ;
          cc.attempts = att;
          if (ctrl) {
            for (unsigned sp = 1u; sp <= 23u; ++sp) {
              if (sp == 22u)
                continue;
              if (sp < ctrl->learned.size() && ctrl->learned[sp] &&
                  profile.dynamicSpecies.count(sp) != 0u) {
                cc.spells.push_back(sp);
              }
            }
          }
          return cc;
        };
        m::CampaignSummonPreparationServices sumPrep;
        sumPrep.caster = [&](m::CampaignTaskId) -> const m::CampaignSummonCaster & {
          return br.evaluators.kind15Caster;
        };
        sumPrep.wait = [&](m::CampaignTaskId actorId, unsigned spell,
                           unsigned count) -> int {
          if (!castCallbacks || !castCallbacks->wait)
            return std::numeric_limits<int>::max();
          const int w = castCallbacks->wait(actorId, spell, count);
          return w < 0 ? std::numeric_limits<int>::max() : w;
        };
        sumPrep.friendly = [](unsigned own) { return m::CampaignTaskId(own); };
        sumPrep.hostile = [](unsigned own) { return m::CampaignTaskId(own); };
        sumPrep.prefixContext = [](m::CampaignTaskId) { return 0u; };
        sumPrep.populationScore = [&](m::CampaignTaskId, m::CampaignTaskId,
                                      const std::array<m::CampaignSummonFeature, 6> &) {
          if (!br.evaluators.kind15.caster)
            return 0.0;
          const auto *ctrl = findWizardController(*br.evaluators.kind15.caster);
          if (!ctrl || !castCallbacks)
            return 0.0;
          strategic_detail::WizardTacticalContext ctx(
              c, profile, *ctrl, castCallbacks->wait, castCallbacks->clearShot,
              nullptr, 0);
          return game::pe32AiComputeSummonBaseScore(
              ctx.friendlyMetrics, ctx.enemyMetrics, ctx.undeadMask,
              ctx.aiSlots, ctx.strengthMods);
        };
        sumPrep.deadline = [memberCount = int(evalMembers.size())](
                               int t, unsigned kind, m::CampaignTaskId) {
          return taskDeadlineForKind(t, kind, memberCount);
        };

        m::CampaignSummonCandidateServices sumCand;
        sumCand.profile = [&](m::CampaignTaskId, unsigned spell) {
          return m::CampaignSummonProfile{spell, spell};
        };
        sumCand.baseScore = [&](const m::CampaignSummonTask &task,
                                const m::CampaignSummonProfile &prof) -> double {
          if (!task.caster)
            return 0.0;
          const auto *ctrl = findWizardController(*task.caster);
          if (!ctrl || !castCallbacks)
            return 0.0;
          const auto itSp = profile.dynamicSpecies.find(prof.species);
          if (itSp == profile.dynamicSpecies.end())
            return 0.0;
          const auto &sp = itSp->second;
          game::Pe32AiCreatureMetrics cm;
          cm.species = sp.type;
          cm.health = int(sp.maximumHealth);
          cm.maxSpeed = std::max(
              0, sp.nativeType.scalar.type_3c > 0
                     ? int(sp.nativeType.scalar.type_3c)
                     : std::max(0, sp.nativeType.routeCostFactor));
          cm.magicResist = int(sp.magicResist);
          cm.intelligence = int(sp.intelligence);
          cm.bravery = sp.bravery;
          cm.isUndead = sp.isUndead;
          cm.canFly = sp.canFly;
          cm.isWizard = false;
          cm.hthRow = sp.hth;
          cm.lrcRow = sp.lrc;
          strategic_detail::WizardTacticalContext ctx(
              c, profile, *ctrl, castCallbacks->wait, castCallbacks->clearShot,
              nullptr, 0);
          const auto brk = ctx.scoreCreatureProfile(cm, task.populationScore,
                                                    ctx.threatMetrics);
          return brk.finalScore;
        };
        sumCand.friendlySpecies = [&](m::CampaignTaskId own) {
          std::vector<unsigned> out;
          for (const auto &cr : c.world.creatures) {
            if (actorLiving(cr) && cr.ai.owner == int(own))
              out.push_back(cr.ai.type);
          }
          return out;
        };
        sumCand.caster = sumPrep.caster;
        sumCand.actorPool = cand.actorPool;
        sumCand.actor = [&](m::CampaignTaskId id) {
          const auto &a = c.world.creatures.at(id);
          m::CampaignSummonActor sa;
          sa.position = a.ai.position;
          sa.finePosition = a.finePosition;
          sa.owner = a.ai.owner >= 0 ? unsigned(a.ai.owner) : 0u;
          sa.species = a.ai.type;
          sa.status = unsigned(pe32CreatureRank(
              c, profile, game::Handle{id, c.generations[id]}));
          sa.health = a.ai.health;
          if (c.native.wizards && id < c.native.wizards->admission.resource.size())
            sa.manaFixed = c.native.wizards->admission.resource[id];
          std::uint8_t vis = 0u;
          for (unsigned o = 0u; o < 8u; ++o)
            if (a.ai.visible[o] > 0)
              vis |= std::uint8_t(1u << o);
          sa.visibleTo = vis;
          sa.active = actorLiving(a);
          return sa;
        };
        sumCand.hostile = [&](m::CampaignTaskId targetId,
                              m::CampaignTaskId casterId) {
          const int to = c.world.creatures.at(targetId).ai.owner;
          const int co = c.world.creatures.at(casterId).ai.owner;
          if (to < 0 || to >= 8 || co < 0 || co >= 8)
            return false;
          return c.world.relation[unsigned(co)][unsigned(to)] == 0;
        };
        sumCand.finalScore = [&](m::CampaignTaskId casterId, unsigned spell,
                                 unsigned count, float input,
                                 float score) -> float {
          const auto *ctrl = findWizardController(casterId);
          if (!ctrl || !castCallbacks)
            return score;
          strategic_detail::WizardTacticalContext ctx(
              c, profile, *ctrl, castCallbacks->wait, castCallbacks->clearShot,
              &brainRng, 0);
          const int w = sumPrep.wait(casterId, spell, count);
          const unsigned waitU =
              (w >= 0 && w < std::numeric_limits<int>::max()) ? unsigned(w) : 0u;
          return float(ctx.applySpellCastCostAndPrior(
              double(score), double(input), spell, waitU));
        };

        // Brain 1 Kind 59 (ManaReserve) services.
        auto makeManaActor = [&](m::CampaignTaskId id) {
          const auto &a = c.world.creatures.at(id);
          m::CampaignManaActor ma;
          ma.wizard.owner = a.ai.owner >= 0 ? unsigned(a.ai.owner) : 0u;
          ma.wizard.kind = a.ai.kind;
          ma.wizard.position = a.ai.position;
          ma.wizard.health = a.ai.health;
          ma.wizard.treatmentBlocked = a.block7c != 0u;
          if (id < c.native.wizards->admission.resource.size())
            ma.mana = c.native.wizards->admission.resource[id];
          if (id < c.native.wizards->controllers.size()) {
            ma.maximumMana = c.native.wizards->controllers[id].maximumMana;
          } else {
            for (const auto &ctrl : c.native.wizards->controllers) {
              if (ctrl.actor == id) {
                ma.maximumMana = ctrl.maximumMana;
                ma.summonLimit = int(ctrl.spellbook.controlLimit);
                break;
              }
            }
          }
          if (ma.maximumMana == 0u)
            ma.maximumMana = 50u;
          const auto [succ, att] = ownerOutcomes(c, ma.wizard.owner);
          ma.penaltyNumerator = succ;
          ma.penaltySamples = att;
          return ma;
        };
        m::CampaignManaPreparationServices manaPrep;
        manaPrep.common.allies = [](unsigned, bool) { return 0u; };
        manaPrep.common.opponentContext = [](unsigned) { return 0u; };
        manaPrep.actor = makeManaActor;
        manaPrep.casterContext = [](m::CampaignTaskId) { return 0u; };
        m::CampaignManaReserveServices manaSvc;
        manaSvc.actor = makeManaActor;
        manaSvc.producers = [&]() {
          std::vector<m::WizardManaProducer> out;
          for (const auto &ctrl : c.native.wizards->controllers) {
            if (ctrl.actor >= c.world.creatures.size())
              continue;
            const auto &a = c.world.creatures[ctrl.actor];
            if (!actorLiving(a))
              continue;
            m::WizardManaProducer pr;
            pr.active = true;
            pr.eligible = true;
            pr.producing = ctrl.producing || isActorOnPowerPoint(c, ctrl.actor);
            pr.owner = a.ai.owner >= 0 ? unsigned(a.ai.owner) : 0u;
            out.push_back(pr);
          }
          return out;
        };
        manaSvc.inventory = [](m::CampaignTaskId, unsigned) {
          return m::InventoryEntry{};
        };
        manaSvc.pressured = [&](m::CampaignTaskId id) {
          return dangerForActorRegion(c, id, c.world.creatures.at(id).region) > 0;
        };
        manaSvc.producerRate = c.native.wizards->economy.manaRecovery;

        m::OwnerTaskSelectionServices selSvc;
        selSvc.count = unsigned(kPe32OwnerTaskOrder.size());
        // Exact Chaos.exe 0x0042855b..0x00428560: child nodes (parent != nullptr)
        // skip the initial --budget decrement in 0x004284e0.
        selSvc.root = isRoot && !hasParent;
        selSvc.prepare = [&](unsigned idx) {
          const unsigned kind = kPe32OwnerTaskOrder[idx];
          auto &bank = br.evaluators;
          if (brain1_detail::isBrain1SpellKind(kind)) {
            brain1_detail::prepareBrain1Spell(br.brain1Scan, kind, c, profile,
                                              *this, b, root, br.driver.clock, src,
                                              castCallbacks);
            return;
          }
          switch (kind) {
          case 0u:
            m::prepareOwnerFallback(bank.kind0, src.hasParent);
            break;
          case 5u:
            prepareKind5(bank.kind5, commandBridge, b, evalMembers,
                         src.hasParent);
            break;
          case 6u:
            prepareKind6(bank.kind6, c, geometry, b, br.driver.clock, owner,
                         evalMembers, src.hasParent);
            break;
          case 8u:
            bank.kind8 = {};
            bank.kind8.owner = owner;
            bank.kind8.source = root;
            bank.kind8Scan = {};
            m::prepareCampaignCellTask(bank.kind8, src, br.driver.clock, prep, cellPrep);
            break;
          case 9u:
            bank.kind9 = {};
            bank.kind9.owner = owner;
            bank.kind9.source = root;
            bank.kind9Scan = {};
            m::prepareCampaignItemTask(bank.kind9, src, br.driver.clock, prep);
            break;
          case 11u:
            bank.kind11 = {};
            bank.kind11.owner = owner;
            bank.kind11.source = root;
            m::prepareCampaignKind11Task(bank.kind11, src, br.driver.clock, k11prep);
            break;
          case 12u:
            bank.kind12 = {};
            bank.kind12.owner = owner;
            bank.kind12.source = root;
            bank.kind12Scan = {};
            m::prepareCampaignRetreatTask(bank.kind12, src, br.driver.clock, prep, rprep);
            break;
          case 13u:
            bank.kind13 = {};
            bank.kind13.owner = owner;
            bank.kind13.source = root;
            bank.kind13Scan = {};
            m::prepareCampaignEffectTask(bank.kind13, src, br.driver.clock, prep);
            break;
          case 14u:
            bank.kind14 = {};
            bank.kind14.owner = owner;
            bank.kind14.source = root;
            bank.kind14.allowWizardGroup = false;
            bank.kind14Scan = {};
            m::prepareCampaignGuardTask(bank.kind14, src, br.driver.clock, prep, gprep);
            break;
          case 15u:
            bank.kind15 = {};
            bank.kind15Caster =
                src.actor ? buildKind15Caster(*src.actor) : m::CampaignSummonCaster{};
            if (b == 1 && !src.hasParent && !src.summonRestricted && src.actor) {
              // Exact Chaos.exe 0x004420d0: also requires a free creature slot.
              bool hasFreeSlot = false;
              for (const auto &member : c.world.creatures) {
                if (cs::nativeWorldSummonAvailable(c, member.ai.slot)) {
                  hasFreeSlot = true;
                  break;
                }
              }
              if (hasFreeSlot)
                m::prepareCampaignSummonTask(bank.kind15, src, br.driver.clock, sumPrep);
            }
            break;
          case 59u:
            bank.kind59 = {};
            m::prepareCampaignManaReserve(bank.kind59, src, manaPrep);
            break;
          default:
            break;
          }
        };
        selSvc.next = [&](unsigned idx, int &bLeft) -> std::optional<float> {
          const unsigned kind = kPe32OwnerTaskOrder[idx];
          auto &bank = br.evaluators;
          const auto before = brainRng;
          const int bBefore = bLeft;
          std::optional<float> res;
          if (brain1_detail::isBrain1SpellKind(kind)) {
            res = brain1_detail::nextBrain1SpellCandidate(
                br.brain1Scan, c, profile, *this, br.driver.clock, bLeft, brainRng,
                castCallbacks);
          } else {
            switch (kind) {
            case 0u:
              res = m::nextOwnerFallback(bank.kind0);
              break;
            case 5u:
              res = nextKind5(bank.kind5, commandBridge, c, int(tick), bLeft, cand);
              break;
            case 6u:
              res = nextKind6(bank.kind6, c, profile, br.driver.clock, bLeft, brainRng,
                              cand);
              break;
            case 8u:
              res = m::nextCampaignCellCandidate(bank.kind8, bank.kind8Scan, br.driver.clock,
                                                 bLeft, brainRng, cand, cellCand);
              break;
            case 9u:
              res = m::nextCampaignItemCandidate(bank.kind9, bank.kind9Scan, br.driver.clock,
                                                 bLeft, brainRng, cand);
              break;
            case 11u: {
              m::CampaignWizardBudget wb{0, 0, bLeft};
              res = m::nextCampaignKind11Candidate(bank.kind11, br.driver.clock, wb,
                                                   brainRng, k11cand);
              bLeft = wb.count;
              break;
            }
            case 12u:
              res = m::nextCampaignRetreatCandidate(bank.kind12, bank.kind12Scan,
                                                    br.driver.clock, bLeft, brainRng,
                                                    cand, rcand);
              break;
            case 13u:
              res = m::nextCampaignEffectCandidate(bank.kind13, bank.kind13Scan,
                                                   br.driver.clock, bLeft, brainRng, cand);
              break;
            case 14u:
              res = m::nextCampaignGuardCandidate(bank.kind14, bank.kind14Scan,
                                                  bLeft, brainRng, cand, noGuardObs);
              break;
            case 15u:
              res = m::nextCampaignSummonCandidate(bank.kind15, br.driver.clock, bLeft,
                                                   sumCand);
              break;
            case 59u: {
              m::CampaignWizardBudget wb{0, 0, bLeft};
              res = m::nextCampaignManaReserveCandidate(bank.kind59, wb, manaSvc);
              bLeft = wb.count;
              break;
            }
            default:
              break;
            }
          }
          if (traceEnabled && (bLeft != bBefore || res.has_value())) {
            std::fprintf(stderr,
                         "[BRAIN-EVAL] t=%u brain=%d root=%u kind=%u b=%d->%d score=%s\n",
                         tick, b, root, kind, bBefore, bLeft,
                         res ? std::to_string(*res).c_str() : "none");
          }
          captureDraws(*this, tick, b, root, kind, "next_cand", before,
                       brainRng, bLeft);
          return res;
        };
        selSvc.save = [&](unsigned idx) {
          const unsigned kind = kPe32OwnerTaskOrder[idx];
          auto &bank = br.evaluators;
          bank.winningKind = kind;
          bank.winningMembers = evalMembers;
          if (brain1_detail::isBrain1SpellKind(kind)) {
            brain1_detail::saveBrain1SpellWinner(br.brain1Scan, bank.brain1Winner);
          } else {
            switch (kind) {
            case 5u:
              bank.kind5.winner = bank.kind5.candidate;
              break;
            case 6u:
              bank.kind6.winner = bank.kind6.candidate;
              break;
            case 8u:
              m::saveCampaignCellWinner(bank.kind8);
              break;
            case 9u:
              m::saveCampaignItemWinner(bank.kind9);
              break;
            case 11u:
              m::saveCampaignKind11Winner(bank.kind11);
              break;
            case 12u:
              m::saveCampaignRetreatWinner(bank.kind12);
              break;
            case 13u:
              m::saveCampaignEffectWinner(bank.kind13);
              break;
            case 14u:
              m::saveCampaignGuardWinner(bank.kind14);
              break;
            case 15u:
              m::saveCampaignSummonWinner(bank.kind15);
              break;
            default:
              break;
            }
          }
          br.bestEvaluators = bank;
        };
        selSvc.finish = []() {};

        std::function<bool(float)> acceptCandidate;
        if (oldTask) {
          m::OwnerReplacementPolicy selPol;
          if (c.native.regionalDanger && owner < 8u) {
            selPol.ownerAvailable = true;
            selPol.ownerNumerator = std::clamp(
                c.native.regionalDanger->state.dangerTotals.at(owner), 0,
                1000000);
            selPol.ownerDenominator = std::max(
                0, c.native.regionalDanger->state.deductionTotals.at(owner));
          }
          const int brainClock = br.driver.clock;
          acceptCandidate = [oldTask, brainClock, selPol](float score) {
            return m::replaceOwnerSourceTask(score, oldTask, brainClock, selPol);
          };
        }
        const auto beforeSel = brainRng;
        const bool changed = m::advanceOwnerTaskSelection(
            br.selection, remBudget, brainRng, selSvc, bias, true, rejectOne,
            {}, acceptCandidate);
        captureDraws(*this, tick, b, root,
                     br.selection.evaluator < kPe32OwnerTaskOrder.size()
                         ? kPe32OwnerTaskOrder[br.selection.evaluator]
                         : 0u,
                     "0x42888a_sel", beforeSel, brainRng, remBudget);
        return changed;
      };

      // Exact Chaos.exe 0x00423e16 / 0x00423e27: Stage 1/2 never falls through
      // into Stage 3/4 (Split is only entered via splitFirst at 0x004239e0).
      const bool done = m::advanceOwnerSourceDecision(
          br.decision, br.selection, br.decisionInputs, budget, brainRng, dsvc,
          125u, false);
      if (!done)
        return;

      // Commit winning task if it passes replaceOwnerSourceTask.
      const int winnerStage = br.decision.winner;
      const float unbiasedScore = br.selection.value - br.decision.winningBias;
      std::optional<m::OwnerPreviousTask> prevTask;
      if (const auto tit = br.sourceTasks.find(root); tit != br.sourceTasks.end()) {
        const auto &pt = br.tasks.at(tit->second);
        m::OwnerPreviousTask prev;
        prev.started = pt.started;
        prev.expires = pt.expires;
        prev.value = pt.score;
        prev.weighted = pt.weighted;
        prev.baseline = pt.baseline;
        prev.completed = pt.complete;
        prevTask = prev;
      }
      m::OwnerReplacementPolicy policy;
      if (c.native.regionalDanger && owner < 8u) {
        policy.ownerAvailable = true;
        policy.ownerNumerator = std::clamp(
            c.native.regionalDanger->state.dangerTotals.at(owner), 0, 1000000);
        policy.ownerDenominator =
            std::max(0, c.native.regionalDanger->state.deductionTotals.at(owner));
      }
      if (winnerStage >= 0 &&
          m::replaceOwnerSourceTask(unbiasedScore,
                                    prevTask ? &*prevTask : nullptr,
                                    br.driver.clock, policy)) {
        auto &winBank = br.bestEvaluators;
        const unsigned winKind = winBank.winningKind;
        int duration = m::ownerFallbackDuration();
        std::optional<InstalledTask::Brain1SpellTask> installedBrain1Spell;
        const m::CampaignFeatureRegistration noReg = [](unsigned, const auto &) {
          return 0u;
        };
        if (brain1_detail::isBrain1SpellKind(winKind) && winBank.brain1Winner) {
          InstalledTask::Brain1SpellTask bt;
          bt.plan = *winBank.brain1Winner;
          duration =
              brain1_detail::installBrain1SpellLifetime(bt, c, profile, commands);
          installedBrain1Spell = std::move(bt);
        } else {
          switch (winKind) {
          case 0u:
            duration = m::ownerFallbackDuration();
            break;
          case 5u:
            if (winBank.kind5.winner && commandBridge &&
                commandBridge->installCommand) {
              duration = commandBridge->installCommand(
                  *winBank.kind5.winner, int(tick), c, commands);
            } else {
              duration = winBank.kind5.winner
                             ? std::max(1, winBank.kind5.winner->duration)
                             : 75;
            }
            break;
          case 6u:
            duration = winBank.kind6.winner
                           ? std::max(1, winBank.kind6.winner->duration)
                           : 50;
            break;
          case 8u:
            duration = m::installCampaignCellLifetime(winBank.kind8, noReg);
            break;
          case 9u:
            duration = m::installCampaignItemLifetime(winBank.kind9, noReg);
            break;
          case 11u:
            duration = m::installCampaignKind11Lifetime(winBank.kind11, noReg);
            break;
          case 12u:
            duration = m::installCampaignRetreatLifetime(winBank.kind12, noReg);
            break;
          case 13u:
            duration = m::installCampaignEffectLifetime(winBank.kind13, noReg);
            break;
          case 14u:
            duration = m::installCampaignGuardLifetime(winBank.kind14, noReg);
            break;
          case 15u: {
            const auto beforeInst = brainRng;
            duration = m::installCampaignSummonLifetime(
                winBank.kind15, brainRng,
                [](m::CampaignTaskId) { return std::array<std::uint32_t, 5>{}; });
            captureDraws(*this, tick, b, root, 15u, "0x40b3fb_k15_inst",
                         beforeInst, brainRng, budget);
            break;
          }
          case 59u:
            duration = m::installCampaignManaReserveLifetime();
            break;
          default:
            break;
          }
        }
        unsigned installRoot = root;
        std::optional<unsigned> detachedSplitRoot;
        if (winnerStage == 2 && br.hasOther && br.otherRoot != root &&
            root < br.storage.sources.graph.size() &&
            br.otherRoot < br.storage.sources.graph.size() &&
            !br.storage.sources.graph[root].parent &&
            !br.storage.sources.graph[br.otherRoot].parent) {
          retireTaskForRoot(root);
          retireTaskForRoot(br.otherRoot);
          // Exact Chaos.exe source_lifecycle.cpp::mergeOwnerSources (0x00424660):
          // unqueue(br.otherRoot) removes `otherRoot` from all 4 pending queues,
          // while `root` is only popped from the current phase's queue by
          // OwnerBrainDriver (remaining in pendingRoots as a child node whose
          // Pass-2 visit draws 0x00423a2b and exits with hasParent == true).
          const auto change =
              m::mergeOwnerSources(br.storage, root, br.otherRoot);
          installRoot = change.root;
        } else if (winnerStage == 4 &&
                   root < br.storage.sources.graph.size() &&
                   !br.storage.sources.graph[root].actor &&
                   !br.storage.sources.graph[root].parent) {
          const auto retained =
              m::ownerSourceSplitMembers(br.decisionInputs, 125u);
          const auto liveAll =
              m::ownerSourceMembers(br.storage.sources.graph, root, 2);
          std::vector<unsigned> moved;
          for (unsigned nid : br.storage.manager.nodes) {
            const auto &node = br.storage.sources.graph[nid];
            const auto act = node.actor;
            if (!act || !node.parent || node.activity < 2u)
              continue;
            unsigned anc = *node.parent;
            while (anc < br.storage.sources.graph.size() &&
                   br.storage.sources.graph[anc].parent) {
              anc = *br.storage.sources.graph[anc].parent;
            }
            if (anc != root)
              continue;
            if (std::find(liveAll.begin(), liveAll.end(), *act) ==
                liveAll.end())
              continue;
            if (std::find(br.decisionInputs.members.begin(),
                          br.decisionInputs.members.end(),
                          *act) != br.decisionInputs.members.end() &&
                std::find(retained.begin(), retained.end(), *act) ==
                    retained.end()) {
              moved.push_back(nid);
            }
          }
          if (!moved.empty() && moved.size() < liveAll.size()) {
            retireTaskForRoot(root);
            const auto change =
                m::splitOwnerSource(br.storage, c.world, root, moved);
            detachedSplitRoot = change.root;
          }
        }
        installTaskOnRoot(installRoot, owner, winKind, duration, unbiasedScore,
                          br.decisionInputs.weighted, winBank,
                          std::move(installedBrain1Spell));
        if (detachedSplitRoot)
          enqueueTasklessRoot(*detachedSplitRoot);
      }
      br.hasDecision = false;
      br.hasOther = false;
      flushPendingSourceActivity();
    };

    services.tasks = [&]() {
      std::vector<unsigned> serials;
      serials.reserve(br.tasks.size());
      for (const auto &[serial, _] : br.tasks)
        serials.push_back(serial);
      return serials;
    };

    services.execute = [&](unsigned serial, int &budget) {
      const auto it = br.tasks.find(serial);
      if (it == br.tasks.end())
        return;
      auto &task = it->second;
      if (task.complete || br.driver.clock >= task.expires)
        return;
      const auto members = m::ownerSourceMembers(br.storage.sources.graph, task.root, 3);
      if (members.empty()) {
        task.complete = true;
        return;
      }
      // Exact Chaos.exe competing Brain-1 task gate (owner_campaign_interaction.cpp:126):
      // Brain 0 movement/combat tasks (Kind 6/8/9/11/13/14) do not override a
      // non-transformed wizard while Brain 1 has a non-ManaReserve task active.
      auto wizardBlockedByBrain1 = [&](const cs::model::AutonomousCreature &a) -> bool {
        if (!isWizardSpecies(a.ai.kind) || a.block7c != 0u)
          return false;
        const unsigned slot = a.ai.slot;
        const auto &b1 = brains[1];
        if (slot >= b1.storage.sources.roots.size() ||
            !b1.storage.sources.roots[slot][1].has_value())
          return false;
        unsigned r1 = *b1.storage.sources.roots[slot][1];
        while (r1 < b1.storage.sources.graph.size() &&
               b1.storage.sources.graph[r1].parent) {
          r1 = *b1.storage.sources.graph[r1].parent;
        }
        const auto tit = b1.sourceTasks.find(r1);
        if (tit == b1.sourceTasks.end())
          return false;
        const auto kit = b1.tasks.find(tit->second);
        if (kit == b1.tasks.end())
          return false;
        const auto &bt = kit->second;
        return !bt.complete && b1.driver.clock < bt.expires && bt.kind != 59u;
      };
      // Exact Chaos.exe 0x00432c5f..0x00432c91 / 0x00437749..0x0043777b /
      // 0x00438ae8..0x00438b16: all Brain-0 movement/attack executors skip
      // creatures with dirty932 (+0x932) != 0, and non-wizards with
      // 0x51e470 (engaged | incoming | readiness) != 0.
      auto actorOrderLocked = [&](const cs::model::AutonomousCreature &a) -> bool {
        if (a.ai.dirty932 != 0u)
          return true;
        if (!isWizardSpecies(a.ai.kind) &&
            (a.ai.engaged != 0u || a.ai.incoming != 0u || a.ai.readiness != 0u))
          return true;
        return false;
      };
      if (brain1_detail::isBrain1SpellKind(task.kind)) {
        brain1_detail::executeBrain1SpellTask(task, c, profile, commands,
                                              castCallbacks, scriptCastBridge);
        return;
      }
      // Exact Chaos.exe 0x0050fd50 -> 0x00520790 (GetCurrentOrder): returns
      // true iff the creature's current effective order is already Move(2) to
      // `dst` (for beh=2/11 destination, beh=13 displacementDestination, or
      // beh in {1,7,9,10} destination when within 20 tiles else position).
      auto alreadyHasMoveOrder = [&](const m::AutonomousCreature &a,
                                     const m::Cell &dst) -> bool {
        const unsigned beh = a.ai.pending != 0u ? a.ai.pending : a.ai.behavior;
        if (beh == 2u || beh == 11u)
          return a.destination == dst;
        if (beh == 13u) {
          const auto &disp = a.ai.slot < c.execution.size()
                                 ? c.execution[a.ai.slot].displacementDestination
                                 : a.destination;
          return disp == dst;
        }
        if (beh == 1u || beh == 7u || beh == 9u || beh == 10u) {
          const int dsq = wrappedDistSq(c.world.dimensions, a.ai.position, a.destination);
          const m::Cell cur = (dsq <= 400) ? a.destination : a.ai.position;
          return cur == dst;
        }
        return false;
      };
      // Exact Chaos.exe 0x0050fef0 (HoldPosition) -> 0x0050fd50: moves to the
      // next waypoint when in motion, otherwise current cell (no-oping via
      // 0x00520790 when already moving to that exact cell, e.g. beh=13).
      auto holdPosition = [&](m::AutonomousCreature &a) {
        if (a.ai.pending == 8u)
          return;
        m::Cell stop = a.ai.position;
        if (a.ai.motion && a.ai.slot < c.actions.segments.size()) {
          const auto &route = c.actions.segments[a.ai.slot];
          if (route.cursor < route.count)
            stop = route.route[route.cursor].position;
        }
        if (!alreadyHasMoveOrder(a, stop)) {
          if (a.ai.slot < c.execution.size())
            c.execution[a.ai.slot].commandMode = 0;
          commands.move(a, stop);
        }
      };
      auto issueMoveOrder = [&](m::AutonomousCreature &a, const m::Cell &dst) {
        if (a.ai.pending == 8u)
          return;
        if (!alreadyHasMoveOrder(a, dst)) {
          if (a.ai.slot < c.execution.size())
            c.execution[a.ai.slot].commandMode = 0;
          commands.move(a, dst);
        }
      };
      switch (task.kind) {
      case 0u:
        // Kind 0 Fallback execution costs 0 budget and always continues until expiry.
        break;
      case 5u:
        // Exact Chaos.exe 0x00441780 (owner_campaign_interaction.cpp): Kind 5 execution
        // does not charge the 8-unit movement-group execution penalty.
        if (task.commandCand && commandBridge && commandBridge->executeCommand) {
          const bool keep = commandBridge->executeCommand(
              *task.commandCand, int(tick), task.commandDelay,
              task.commandLastTick, c, commands);
          if (!keep)
            task.complete = true;
        } else {
          task.complete = true;
        }
        break;
      case 59u:
        // Kind 59 ManaReserve execution costs 0 budget and continues for 40 ticks.
        break;
      case 15u:
        if (task.summonTask && castCallbacks && castCallbacks->castSpell) {
          m::CampaignSummonExecutionServices sumExec;
          sumExec.dimensions = c.world.dimensions;
          sumExec.actor = [&](m::CampaignTaskId id) {
            const auto &a = c.world.creatures.at(id);
            m::CampaignSummonActor sa;
            sa.position = a.ai.position;
            sa.finePosition = a.finePosition;
            sa.owner = a.ai.owner >= 0 ? unsigned(a.ai.owner) : 0u;
            sa.species = a.ai.type;
            sa.health = a.ai.health;
            if (c.native.wizards && id < c.native.wizards->admission.resource.size())
              sa.manaFixed = c.native.wizards->admission.resource[id];
            std::uint8_t visMask = 0u;
            for (unsigned o = 0u; o < 8u; ++o) {
              if (a.ai.visible[o] > 0)
                visMask |= static_cast<std::uint8_t>(1u << o);
            }
            sa.visibleTo = visMask;
            // Exact Chaos.exe 0x0044275e (Creature+0x668): cast at caster only when
            // incoming melee attackers > 0.
            sa.castAtCaster = (a.ai.incoming != 0u);
            if (a.ai.recent > 0u && (a.ai.recent - 1u) < c.world.creatures.size())
              sa.recentAttacker = a.ai.recent - 1u;
            sa.active = actorLiving(a);
            return sa;
          };
          sumExec.wait = [&](m::CampaignTaskId actorId, unsigned spell,
                             unsigned count) {
            const int ready = castCallbacks->wait(actorId, spell, count);
            return ready ? ready : castCallbacks->prepare(actorId, spell, actorId);
          };
          sumExec.cost = [&](unsigned spell) {
            return castCallbacks->spellCost(spell);
          };
          sumExec.useManaItem = [&](m::CampaignTaskId actorId) {
            castCallbacks->useMana(actorId);
          };
          sumExec.hostile = [&](m::CampaignTaskId targetId,
                                m::CampaignTaskId casterId) {
            const int to = c.world.creatures.at(targetId).ai.owner;
            const int co = c.world.creatures.at(casterId).ai.owner;
            return to >= 0 && co >= 0 && to < 8 && co < 8 &&
                   c.world.relation[unsigned(co)][unsigned(to)] == 0u;
          };
          // Exact Chaos.exe 0x00442a2a / 0x00442c6f: CreatureDef[spell]+0x34 (FireRange > 0).
          sumExec.midpoint = [&](unsigned spell) {
            return spell < profile.native.types.size() &&
                   profile.native.types[spell].headerWords[13] > 0;
          };
          sumExec.ownerEnabled = [&](unsigned own) {
            return own < 8u && livingCommanderForOwner(c, own) >= 0;
          };
          sumExec.commander = [&](unsigned own) -> std::optional<m::CampaignTaskId> {
            const int wiz = livingCommanderForOwner(c, own);
            return wiz >= 0 ? std::optional<m::CampaignTaskId>(unsigned(wiz))
                            : std::nullopt;
          };
          // Exact Chaos.exe 0x00417350: step (x, y) 1 cell toward caster, then
          // probe z-1..z+1 for an unblocked, unoccupied air cell.
          sumExec.adjust = [&](m::CampaignTaskId casterId, m::Cell &tile) -> bool {
            const auto dims = c.world.dimensions;
            if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
              return false;
            const auto &casterPos = c.world.creatures.at(casterId).ai.position;
            int dx = casterPos.x - tile.x;
            int dy = casterPos.y - tile.y;
            if (std::abs(dx) > dims.x / 2)
              dx = -dx;
            if (std::abs(dy) > dims.y / 2)
              dy = -dy;
            if (dx > 0)
              tile.x = (tile.x + 1) % dims.x;
            else if (dx < 0)
              tile.x = (tile.x + dims.x - 1) % dims.x;
            if (dy > 0)
              tile.y = (tile.y + 1) % dims.y;
            else if (dy < 0)
              tile.y = (tile.y + dims.y - 1) % dims.y;
            tile.z -= 1;
            for (int attempt = 0; attempt < 3; ++attempt) {
              if (tile.z > 0 && tile.z < dims.z) {
                const std::size_t idx =
                    (std::size_t(tile.z) * std::size_t(dims.y) +
                     std::size_t(tile.y)) *
                        std::size_t(dims.x) +
                    std::size_t(tile.x);
                if (idx < c.native.cells.size()) {
                  const auto &cell = c.native.cells[idx];
                  if ((cell.flags & 0x4000u) == 0u) {
                    const bool notSolid =
                        cell.kind >= profile.native.terrain.size() ||
                        profile.native.terrain[cell.kind].classification_94 != 0x10;
                    if (notSolid && cell.occupant == 0xffffu && cell.kind == 0u)
                      return true;
                  }
                }
                if (tile.z >= dims.z - 1)
                  return false;
              }
              tile.z += 1;
            }
            return false;
          };
          sumExec.castAllowed = [&](m::CampaignTaskId casterId, unsigned spell,
                                    m::Cell, m::Cell targetTile) {
            return checkPe32CastAdmissible(c, profile, casterId, spell,
                                           std::nullopt, targetTile,
                                           std::nullopt) == 0;
          };
          // Exact Chaos.exe 0x00442de9..0x00442e29: BlockDef[kind] +0xb8/+0xbc/+0xc0.
          sumExec.terrainCenter = [&](m::Cell tile) -> m::Cell {
            const auto dims = c.world.dimensions;
            std::uint16_t kind = 0u;
            if (dims.x > 0 && dims.y > 0 && dims.z > 0 &&
                tile.z >= 0 && tile.z < dims.z) {
              const int wx = ((tile.x % dims.x) + dims.x) % dims.x;
              const int wy = ((tile.y % dims.y) + dims.y) % dims.y;
              const std::size_t idx =
                  (std::size_t(tile.z) * std::size_t(dims.y) + std::size_t(wy)) *
                      std::size_t(dims.x) +
                  std::size_t(wx);
              if (idx < c.native.cells.size())
                kind = c.native.cells[idx].kind;
            }
            if (kind < profile.native.terrain.size()) {
              const auto &b1 = profile.native.terrain[kind].unknown_b1;
              auto rdI32 = [&](std::size_t off) -> int {
                std::int32_t v = 0;
                std::memcpy(&v, b1.data() + off, 4u);
                return int(v);
              };
              return {rdI32(0xb8u - 0xb1u), rdI32(0xbcu - 0xb1u),
                      rdI32(0xc0u - 0xb1u)};
            }
            return {16, 16, 8};
          };
          m::OwnerMemoryGroups memGroups;
          sumExec.memory = [&](unsigned own, int) -> m::CampaignSummonMemory {
            memGroups = {};
            if (!c.native.ownerKnowledge)
              return {0u, false};
            m::OwnerMemoryGroupServices msvc;
            msvc.skipUnmergeablePairs = true;
            const reconstruction::CreatureMovementParameters shape{4, 1, 1, 3, 0, 0, 0};
            msvc.regional = [&](int rA, int rB, int &middle) -> bool {
              return m::regionalDangerCenter(c.native.regions, rA, rB, shape,
                                             c.world.dimensions, middle);
            };
            msvc.line = [&](m::Cell aCell, m::Cell bCell) -> bool {
              auto h = geometry.movement();
              return reconstruction::test_creature_line(
                  {aCell.x, aCell.y, aCell.z}, {bCell.x, bCell.y, bCell.z}, shape,
                  {h.dimensions,
                   [h](auto pa, auto pb, const auto &pp, int &category, int original) {
                     return reconstruction::test_movement(pa, pb, pp, category, original, h);
                   }});
            };
            m::buildOwnerMemoryGroups(memGroups, *c.native.ownerKnowledge, own,
                                      int(c.native.tick), false,
                                      c.world.dimensions, c.world.relation, msvc);
            const bool has = !memGroups.nodes.empty() &&
                             !memGroups.nodes[0].children.empty();
            return {0u, has};
          };
          sumExec.nextMemory = [&](m::CampaignTaskId,
                                   std::size_t &cursor) -> std::optional<m::Cell> {
            if (memGroups.nodes.empty() ||
                cursor >= memGroups.nodes[0].children.size())
              return std::nullopt;
            const unsigned child = memGroups.nodes[0].children[cursor++];
            if (child >= memGroups.nodes.size())
              return std::nullopt;
            return memGroups.nodes[child].position;
          };
          sumExec.releaseMemory = [&](m::CampaignTaskId) { memGroups = {}; };
          sumExec.submit = [&](const m::CampaignSummonCast &cast) {
            const auto dims = c.world.dimensions;
            const int ax = dims.x > 0
                               ? ((cast.finePosition.x / 32) % dims.x + dims.x) % dims.x
                               : (cast.finePosition.x / 32);
            const int ay = dims.y > 0
                               ? ((cast.finePosition.y / 32) % dims.y + dims.y) % dims.y
                               : (cast.finePosition.y / 32);
            const int az = std::clamp(cast.finePosition.z / 16, 0,
                                      std::max(0, dims.z - 1));
            castCallbacks->castSpell(cast.caster, cast.spell, cast.caster,
                                     m::Cell{ax, ay, az}, cast.finePosition);
          };
          (void)m::executeCampaignSummonTask(*task.summonTask, task.summonExec,
                                             int(tick), sumExec);
        }
        break;
      case 6u: {
        // Exact Chaos.exe 0x00432900..0x00432f82 (Kind 6 AggressiveAttack Execute):
        // 1) Charge 8 budget; danger-abort via 0x0052a430 (raw > savedRisk with
        //    AI_danger_excess_limit == 0) holding all members (0x0043295e..0x004329ca);
        //    abort if commander wizard is in distress (0x004329ea).
        // 2) Refresh visible hostile enemies from the target group and update
        //    the running-average target center (0x00407c10).
        // 3) Compute cohesionMidSq, wizardStandOffSq, and meleeHoldSq envelopes
        //    (0x00432a31..0x00432bf0) and complete on arrival with no enemies.
        // 4) Score visible enemies with exact threat-allocation and wizard/ranged
        //    multipliers (0x00432cc2..0x00432dc2); hold via 0x0050fef0 when inside
        //    standoff/cohesion bands, else attack (0x0050af10) or march (0x0050fd50).
        budget -= 8;
        bool dangerAborted = false;
        for (unsigned id : members) {
          const auto &a = c.world.creatures[id];
          if (a.region >= 0 &&
              dangerForActorRegion(c, id, a.region) > task.savedRisk) {
            dangerAborted = true;
            break;
          }
        }
        if (dangerAborted) {
          for (unsigned id : members)
            holdPosition(c.world.creatures[id]);
          task.complete = true;
          break;
        }
        if (const int cmd = livingCommanderForOwner(c, task.owner);
            cmd >= 0 && ownerDistressed(c, unsigned(cmd))) {
          task.complete = true;
          break;
        }
        auto hasRangedAttack = [&](const m::AutonomousCreature &a) -> bool {
          return a.ai.type < profile.native.types.size() &&
                 profile.native.types[a.ai.type].headerWords[13] > 0;
        };
        auto isMeleeUnit = [&](const m::AutonomousCreature &a) -> bool {
          if (a.ai.type == 18u && a.form != 0u)
            return true;
          return !hasRangedAttack(a);
        };
        auto threatOf = [&](unsigned slot) -> std::uint32_t {
          if (slot < c.execution.size() && c.execution[slot].combatValue[5] > 0)
            return std::uint32_t(c.execution[slot].combatValue[5]);
          if (slot < c.world.creatures.size())
            return std::max(1u, c.world.creatures[slot].ai.maximumHealth);
          return 1u;
        };

        std::vector<unsigned> visibleEnemies;
        bool anyHostileAlive = false;
        m::Cell center = task.targetCell.value_or(m::Cell{});
        int visCount = 0;
        const auto dims = c.world.dimensions;
        auto wrapCoord = [](int v, int n) {
          if (n <= 0)
            return v;
          int r = v % n;
          return r < 0 ? r + n : r;
        };
        for (unsigned eid : task.kind6Enemies) {
          if (eid >= c.world.creatures.size())
            continue;
          const auto &e = c.world.creatures[eid];
          if (!actorLiving(e))
            continue;
          if (e.ai.owner < 0 || e.ai.owner >= 8 || task.owner >= 8u ||
              c.world.relation[task.owner][unsigned(e.ai.owner)] != 0u)
            continue;
          anyHostileAlive = true;
          if (e.ai.visible[task.owner] > 0u) {
            visibleEnemies.push_back(eid);
            ++visCount;
            if (!task.targetCell && visCount == 1) {
              center = e.ai.position;
            } else {
              center = {
                  wrapCoord(center.x + (e.ai.position.x - center.x) / visCount, dims.x),
                  wrapCoord(center.y + (e.ai.position.y - center.y) / visCount, dims.y),
                  center.z + (e.ai.position.z - center.z) / visCount};
            }
          }
        }
        if (!anyHostileAlive && !task.targetCell) {
          task.complete = true;
          break;
        }
        task.targetCell = center;

        int minAllSq = std::numeric_limits<int>::max();
        int maxNonWizSq = 0;
        int minMeleeSq = std::numeric_limits<int>::max();
        int maxMeleeSq = 0;
        for (unsigned id : members) {
          const auto &a = c.world.creatures[id];
          const int dsq = wrappedDistSq(dims, a.ai.position, center);
          minAllSq = std::min(minAllSq, dsq);
          const bool isWiz = isWizardSpecies(a.ai.kind);
          if (!isWiz)
            maxNonWizSq = std::max(maxNonWizSq, dsq);
          if (isMeleeUnit(a)) {
            minMeleeSq = std::min(minMeleeSq, dsq);
            maxMeleeSq = std::max(maxMeleeSq, dsq);
          }
        }
        const int nPlus1 = int(members.size()) + 1;
        const int minAll = int(std::sqrt(double(std::max(0, minAllSq))));
        const int maxNonWiz = int(std::sqrt(double(std::max(0, maxNonWizSq))));
        const int cohesionMidSq =
            (maxNonWiz - minAll > nPlus1)
                ? ((maxNonWiz + minAll) * (maxNonWiz + minAll)) / 4
                : 0;
        const int wizardStandOffSq =
            maxNonWizSq > 0 ? (maxNonWiz + 3) * (maxNonWiz + 3) : 0;
        int meleeHoldSq = 0;
        if (minMeleeSq < std::numeric_limits<int>::max()) {
          const int minMelee = int(std::sqrt(double(std::max(0, minMeleeSq))));
          const int maxMelee = int(std::sqrt(double(std::max(0, maxMeleeSq))));
          if (maxMelee - minMelee > nPlus1)
            meleeHoldSq = ((maxMelee + minMelee) * (maxMelee + minMelee)) / 4;
        }
        if (minAllSq <= 9 && visibleEnemies.empty()) {
          task.complete = true;
          break;
        }

        std::array<std::uint32_t, 125> assignedThreat{};
        for (unsigned id : members) {
          auto &a = c.world.creatures[id];
          if (wizardBlockedByBrain1(a) || actorOrderLocked(a))
            continue;
          int bestPrio = std::numeric_limits<int>::min();
          std::optional<unsigned> bestTarget;
          const bool aBusy =
              (a.ai.engaged != 0u || a.ai.incoming != 0u || a.ai.readiness != 0u);
          const bool aRanged = hasRangedAttack(a);
          for (unsigned eid : visibleEnemies) {
            const auto &e = c.world.creatures[eid];
            const std::uint32_t hp = std::max(1u, e.ai.health);
            const std::uint32_t hpSq = hp * hp;
            const std::uint32_t eThreat = threatOf(eid);
            const std::uint32_t ass = eid < assignedThreat.size() ? assignedThreat[eid] : 0u;
            std::int32_t prio = std::int32_t(((eThreat - ass) * 1000u) / hpSq);
            if (!a.ai.physical && e.ai.physical)
              prio /= 2;
            if (isWizardSpecies(e.ai.kind)) {
              prio *= 4;
              if (!aBusy && aRanged)
                prio *= 2;
            }
            if (e.ai.target >= 0 && unsigned(e.ai.target) < c.world.creatures.size()) {
              const auto &tt = c.world.creatures[unsigned(e.ai.target)];
              if (actorLiving(tt) && tt.ai.owner == int(task.owner)) {
                if (isWizardSpecies(tt.ai.kind))
                  prio *= 4;
                const bool ttBusy =
                    (tt.ai.engaged != 0u || tt.ai.incoming != 0u || tt.ai.readiness != 0u);
                if (ttBusy && hasRangedAttack(tt))
                  prio *= 2;
              }
            }
            if (prio > bestPrio) {
              bestPrio = prio;
              bestTarget = eid;
            }
          }
          const int dsq = wrappedDistSq(dims, a.ai.position, center);
          const bool isWiz = isWizardSpecies(a.ai.kind);
          if (bestTarget) {
            if (isMeleeUnit(a) && dsq < meleeHoldSq) {
              holdPosition(a);
            } else if (isWiz && dsq < wizardStandOffSq) {
              holdPosition(a);
            } else {
              if (*bestTarget < assignedThreat.size())
                assignedThreat[*bestTarget] += threatOf(id);
              if (a.ai.behavior != 3u || a.ai.target != int(*bestTarget))
                commands.target(a, int(*bestTarget));
            }
          } else {
            if (dsq < cohesionMidSq) {
              holdPosition(a);
            } else if (isWiz && dsq < wizardStandOffSq && dsq > 25) {
              holdPosition(a);
            } else {
              issueMoveOrder(a, center);
            }
          }
        }
        break;
      }
      case 8u: {
        budget -= 8;
        if (task.targetCell) {
          const auto &popCell = *task.targetCell;
          // Exact Chaos.exe 0x00435d80..0x00436760 (Kind 8 Execute):
          // 1) Pick a single occupant preferring creatures within 5 tiles of PoP
          //    and non-wizards over wizards (0x00435e32).
          // 2) Compute group formation hold thresholds (0x0043631b..0x00436523):
          //    wizards closer than (maxNonWizDist + 3) and > 5 tiles from PoP
          //    hold position (do not move ahead of their escort).
          unsigned bestOccupant = members.front();
          bool haveClose = false;
          int bestScore = -1;
          int bestTie = std::numeric_limits<int>::max();
          int minDistSq = std::numeric_limits<int>::max();
          int maxNonWizDistSq = 0;
          for (unsigned id : members) {
            const auto &a = c.world.creatures[id];
            const int dsq = wrappedDistSq(c.world.dimensions, a.ai.position, popCell);
            minDistSq = std::min(minDistSq, dsq);
            const bool isWiz = isWizardSpecies(a.ai.kind);
            if (!isWiz)
              maxNonWizDistSq = std::max(maxNonWizDistSq, dsq);
            if (wizardBlockedByBrain1(a) || actorOrderLocked(a) || a.block7c != 0u)
              continue;
            const bool close = dsq <= 25;
            if (close && !haveClose) {
              haveClose = true;
              bestScore = 0;
              bestTie = std::numeric_limits<int>::max();
            } else if (!close && haveClose) {
              continue;
            }
            const int sc = isWiz ? 0 : 1;
            const int tie = isWiz ? 0x7ffffffe : int(a.ai.maximumHealth);
            if (sc > bestScore || (bestScore == 0 && tie < bestTie)) {
              bestScore = sc;
              bestTie = tie;
              bestOccupant = id;
            }
          }
          const int minDist = int(std::sqrt(double(std::max(0, minDistSq))));
          const int maxNonWizDist = int(std::sqrt(double(std::max(0, maxNonWizDistSq))));
          const int nPlus1 = int(members.size()) + 1;
          int minHoldDistSq = 0;
          if (minDist > 2 * nPlus1 && (maxNonWizDist - minDist) > nPlus1) {
            const int avg = minDist + maxNonWizDist;
            minHoldDistSq = (avg * avg) / 4;
          }
          const int wizHoldDistSq =
              maxNonWizDistSq > 0 ? (maxNonWizDist + 3) * (maxNonWizDist + 3) : 0;

          // Exact Chaos.exe 0x00517a50 (Creature::FindFormationSlot):
          // scatters non-occupant members around the PoP over the 16-entry
          // 0x5e53c8 spiral checking legal (0x414940), ground (0x414890),
          // and line (0x517db0) at z / z-1 / z+1.
          static constexpr std::array<std::pair<int, int>, 16> kFormSpiral{{
              {1, -1},  {1, 1},   {-1, 1},  {-1, -1}, // 1..4:  0x5e53c8[1..4]
              {0, -2},  {2, 0},   {0, 2},   {-2, 0},  // 5..8:  0x5e53c8[5..8] * 2
              {2, -2},  {2, 2},   {-2, 2},  {-2, -2}, // 9..12: 0x5e53c8[1..4] * 2
              {0, -4},  {4, 0},   {0, 4},   {-4, 0},  // 13..16:0x5e53c8[5..8] * 4
          }};
          int formSlot = 0;
          bool formReset = true;
          auto findFormationSlot = [&](const m::AutonomousCreature &a,
                                       const m::Cell &anchor) -> m::Cell {
            if (formReset) {
              formSlot = 0;
              formReset = false;
            }
            const auto d = c.world.dimensions;
            while (formSlot <= 16) {
              if (formSlot == 0) {
                ++formSlot;
                return anchor;
              }
              const auto [dx, dy] = kFormSpiral[std::size_t(formSlot - 1)];
              ++formSlot;
              const int cx = ((anchor.x + dx) % d.x + d.x) % d.x;
              const int cy = ((anchor.y + dy) % d.y + d.y) % d.y;
              m::Cell cand{cx, cy, anchor.z};
              if (geometry.legal(a, cand)) {
                if (geometry.ground(a, cand)) {
                  if (geometry.line(a, anchor, cand))
                    return cand;
                } else if (cand.z > 1) {
                  --cand.z;
                  if (geometry.legal(a, cand) && geometry.ground(a, cand) &&
                      geometry.line(a, anchor, cand))
                    return cand;
                }
              } else if (cand.z + 1 < d.z) {
                ++cand.z;
                if (geometry.legal(a, cand) && geometry.ground(a, cand) &&
                    geometry.line(a, anchor, cand))
                  return cand;
              }
            }
            return anchor;
          };

          auto memberHolds = [&](const m::AutonomousCreature &a) -> bool {
            const int dsq = wrappedDistSq(c.world.dimensions, a.ai.position, popCell);
            const bool isWiz = isWizardSpecies(a.ai.kind);
            return (dsq < minHoldDistSq) ||
                   (isWiz && dsq < wizHoldDistSq && dsq > 25);
          };

          // Exact Chaos.exe 0x00436550..0x004365ec: move bestOccupant first
          // with reset=1 so it claims slot 0 (exact popCell) and advances
          // formSlot to 1 for trailing escorts.
          if (bestOccupant < c.world.creatures.size()) {
            auto &occ = c.world.creatures[bestOccupant];
            if (!wizardBlockedByBrain1(occ) && !actorOrderLocked(occ)) {
              if (memberHolds(occ)) {
                holdPosition(occ);
              } else {
                const m::Cell dst = findFormationSlot(occ, popCell);
                if (!(occ.ai.position == dst))
                  issueMoveOrder(occ, dst);
              }
            }
          }
          // Exact Chaos.exe 0x004365ec..0x0043675f: remaining members holding
          // invoke 0x0050fef0; non-holding members beyond 5 tiles of PoP advance
          // to spread formation slots around PoP.
          for (unsigned id : members) {
            if (id == bestOccupant)
              continue;
            auto &a = c.world.creatures[id];
            if (wizardBlockedByBrain1(a) || actorOrderLocked(a))
              continue;
            if (memberHolds(a)) {
              holdPosition(a);
              continue;
            }
            const int dsq = wrappedDistSq(c.world.dimensions, a.ai.position, popCell);
            if (dsq <= 25)
              continue;
            const m::Cell dst = findFormationSlot(a, popCell);
            if (!(a.ai.position == dst))
              issueMoveOrder(a, dst);
          }
        }
        break;
      }
      case 11u:
      case 12u:
        budget -= 8;
        if (task.targetCell) {
          for (unsigned id : members) {
            auto &a = c.world.creatures[id];
            if ((task.kind != 12u && wizardBlockedByBrain1(a)) ||
                actorOrderLocked(a))
              continue;
            if (!(a.ai.position == *task.targetCell) &&
                !(a.ai.behavior == 2u && a.destination == *task.targetCell)) {
              commands.move(a, *task.targetCell);
            }
          }
        }
        break;
      case 9u:
      case 13u:
        budget -= 8;
        if (const int cmd = livingCommanderForOwner(c, task.owner);
            cmd >= 0 && ownerDistressed(c, unsigned(cmd))) {
          task.complete = true;
          break;
        }
        if (task.effectTask) {
          const m::CampaignTaskId eid = task.effectTask->winner.effect;
          bool active = false;
          m::Cell pos{};
          if (eid >= 0x10000u) {
            const std::size_t wi = std::size_t(eid - 0x10000u);
            if (wi < c.native.worldObjects.size() &&
                c.native.worldObjects[wi].active) {
              active = true;
              pos = c.native.worldObjects[wi].position;
            }
          } else if (c.native.wizards &&
                     eid < c.native.wizards->strategic.items.size() &&
                     c.native.wizards->strategic.items[eid].active) {
            active = true;
            pos = c.native.wizards->strategic.items[eid].position;
          }
          // Exact Chaos.exe 0x004376e8 (Kind 9) & 0x0043c428 (Kind 13):
          // both check WorldObject::active (+0x04) and complete if inactive.
          // Leader moves to item pos; non-leader followers check
          // 0x419920 inRange(member->dest, leader->pos, 5) and only move to
          // leader->pos when outside range 5 (0x43772a..0x43789a, 0x43c46a..0x43c5da).
          if (!active) {
            task.complete = true;
          } else if (!members.empty()) {
            // Exact Chaos.exe 0x004376ca..0x0043772a (Kind 9) &
            // 0x0043c3d3..0x0043c46a (Kind 13): [ebx+0x173] is the winning
            // leaf source node (`effectTask->winner.source`), whose single
            // actor is the leader (not `members.front()`).
            unsigned leaderId = members.front();
            const auto winMembers = m::ownerSourceMembers(
                br.storage.sources.graph,
                unsigned(task.effectTask->winner.source), 3);
            if (!winMembers.empty() &&
                std::find(members.begin(), members.end(), winMembers.front()) !=
                    members.end()) {
              leaderId = winMembers.front();
            }
            const auto &leader = c.world.creatures[leaderId];
            const auto dims = c.world.dimensions;
            const bool wrapXY = profile.navigationSeal.empty() && dims.x > 0 && dims.y > 0;
            auto inRange5 = [&](m::Cell p0, m::Cell p1) -> bool {
              int dx = p1.x - p0.x;
              int dy = p1.y - p0.y;
              if (wrapXY) {
                if (dx > dims.x / 2) dx -= dims.x;
                else if (dx < -(dims.x / 2)) dx += dims.x;
                if (dy > dims.y / 2) dy -= dims.y;
                else if (dy < -(dims.y / 2)) dy += dims.y;
              }
              const int dz = p1.z - p0.z;
              const std::uint32_t dsq =
                  (std::uint32_t((dx * 32) * (dx * 32)) +
                   std::uint32_t((dy * 32) * (dy * 32)) +
                   std::uint32_t((dz * 16) * (dz * 16))) >>
                  10u;
              return dsq <= 25u;
            };
            for (unsigned id : members) {
              auto &a = c.world.creatures[id];
              if (id == leaderId) {
                if (wizardBlockedByBrain1(a) || actorOrderLocked(a))
                  continue;
                if (!(a.ai.position == pos) &&
                    !(a.ai.behavior == 2u && a.destination == pos)) {
                  commands.move(a, pos);
                }
              } else {
                if (actorOrderLocked(a))
                  continue;
                if (inRange5(a.destination, leader.ai.position))
                  continue;
                commands.move(a, leader.ai.position);
              }
            }
          }
        }
        break;
      case 14u:
        // Exact Chaos.exe 0x0043d498: Kind 14 ProtectWizard Execute charges 8 budget.
        budget -= 8;
        break;
      default:
        --budget;
        break;
      }
    };

    (void)m::advanceOwnerBrainDriver(br.driver, br.storage, totalBudget, services);
  }
  if (c.native.ownerSources->driver)
    c.native.ownerSources->driver->clock = int(tick);
}

} // namespace mnm::encounter
