#include "pe32_dual_owner_brain.hpp"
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
                             unsigned slot) {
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
  if (a.ai.flag704 || a.ai.type == 22u)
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

void addLeafNodeToBrain(Pe32DualOwnerBrain::BrainInstance &brain,
                        const cs::Continuation &c, unsigned slot,
                        bool pushGeneralQueue) {
  auto &st = brain.storage;
  const unsigned nodeId = unsigned(st.sources.graph.size());
  m::SourceGraphNode node;
  node.actor = slot;
  node.activity = 3u;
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
    const auto &a = c.world.creatures.at(slot);
    if (isWizardSpecies(a.ai.kind) && a.block7c == 0u)
      st.pending.wizard.insert(st.pending.wizard.begin(), nodeId);
    else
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

bool isActorOnPowerPoint(const cs::Continuation &c, const m::Cell &pos) {
  if (!c.native.wizards)
    return false;
  // c.native.wizards->strategic.powerPoints stores the standing tile (x, y, z)
  // of each Place of Power (type 61 world object), matching actor.ai.position.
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
  s.leaves = [evalMembers](m::CampaignTaskId source,
                           std::optional<m::CampaignTaskId>) {
    std::vector<m::CampaignCandidateLeaf> out;
    out.reserve(evalMembers.size());
    for (unsigned a : evalMembers)
      out.push_back({source, a});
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
    out.stationed = isActorOnPowerPoint(c, a.ai.position);
    out.freeWizard = isWizardSpecies(a.ai.kind) && a.block7c == 0u;
    return out;
  };
  s.claim = [&brain](m::CampaignTaskId actorId)
      -> std::optional<m::CampaignCandidateClaim> {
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
      if (retreating)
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
  s.features = [&c, &profile, evalMembers](
                   m::CampaignTaskId, m::CampaignTaskId, int duration,
                   const std::array<unsigned, 67> &) {
    const unsigned owner =
        (!evalMembers.empty() && c.world.creatures.at(evalMembers.front()).ai.owner >= 0)
            ? unsigned(c.world.creatures.at(evalMembers.front()).ai.owner)
            : 0u;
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
    return scoreTaskWithBrainModel(c, profile, kind, owner, features, influence);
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
      if (isActorOnPowerPoint(c, c.world.creatures.at(id).ai.position))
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
                  const std::vector<unsigned> &members) {
  st = {};
  if (brainId != 0 || !bridge || !bridge->canInteract || !bridge->nextCandidate ||
      members.empty())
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

// Kind 6 (Aggressive Attack) stateful prepare & nextCandidate.
void prepareKind6(Pe32DualOwnerBrain::Kind6ScanState &st,
                  const cs::Continuation &c,
                  cs::NativeCreatureGeometry &geometry, int brainId, int tick,
                  unsigned owner, const std::vector<unsigned> &members) {
  st = {};
  if (brainId != 0 || members.empty() || ownerWeightForKind(c, 6u, owner) == 0)
    return;
  const int cmd = livingCommanderForOwner(c, owner);
  if (cmd < 0)
    return;
  bool hasWiz = false;
  for (unsigned id : members) {
    const auto &a = c.world.creatures.at(id);
    if (a.region < 0)
      return;
    if (isWizardSpecies(a.ai.kind))
      hasWiz = true;
  }
  if (hasWiz && ownerDistressed(c, unsigned(cmd)))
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
    m::buildOwnerMemoryGroups(memGroups, *c.native.ownerKnowledge, owner, tick,
                              true, c.world.dimensions, c.world.relation, msvc);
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
    out.duration = m::campaign_detail::truncate(
        m::campaign_detail::exponential(random, 100) + st.travel + 50);

    const std::array<int, 67> prefix = cs::buildNativeCampaignFeaturePrefix(
        c, profile.native, st.owner, st.members, out.duration, out.enemies);
    std::vector<std::int32_t> feats(prefix.begin(), prefix.end());
    const int count = std::max(1, int(st.members.size()));
    int goalDangerSum = 0;
    for (unsigned id : st.members)
      goalDangerSum += cand.risk(id, out.region);
    const int uncertainty = finishedIdx < st.groupUncertainty.size()
                                ? st.groupUncertainty[finishedIdx]
                                : 0;
    // Exact Chaos.exe Kind 6 feature suffix (72 features = 67 group + 5 suffix,
    // see owner_kind6_planning.cpp:53-55 / owner_task6_features.hpp:23):
    // {uncertainty, travel, pathDanger, goalDanger, 0}.
    feats.insert(feats.end(), {uncertainty, out.travel, out.danger / count,
                               goalDangerSum / count, 0});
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
  nextSerial = 1u;
  tasks.clear();
  sourceTasks.clear();
  hasDecision = false;
  decisionRoot = 0u;
  decision = {};
  selection = {};
  decisionInputs = {};
  hasOther = false;
  otherRoot = 0u;
  evaluators = {};
  generalRestart = true;
  generalPhase = 0u;
  generalKind5 = {};
  generalKind12 = {};
  generalKind12Scan = {};
  generalKind14 = {};
  generalKind14Scan = {};
}

void Pe32DualOwnerBrain::reset() {
  brains[0].clear(0);
  brains[1].clear(1);
  initialized = false;
  drawLog.clear();
}

void Pe32DualOwnerBrain::resetFromContinuation(const cs::Continuation &c,
                                               bool) {
  brains[0].clear(0);
  brains[1].clear(1);
  drawLog.clear();
  const unsigned creatureCount = unsigned(c.world.creatures.size());
  for (int b = 0; b < 2; ++b) {
    auto &br = brains[unsigned(b)];
    br.driver.clock = int(c.native.tick);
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
      if (br.storage.sources.roots[slot][unsigned(b)].has_value() ||
          !creatureAdmittedToBrain(c, b, slot))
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
          const int dx = wrappedDelta(peer.ai.position.x, newCr.ai.position.x, dims.x) << 5;
          const int dy = wrappedDelta(peer.ai.position.y, newCr.ai.position.y, dims.y) << 5;
          const int dz = (peer.ai.position.z - newCr.ai.position.z) << 4;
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
                m::bindOwnerSourceTask(st, parentId, serial);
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
  if (!initialized)
    resetFromContinuation(c, c.native.wizards->pe32Brain1Bootstrap);
  else
    syncAdmissions(c);

  auto &brainRng = c.native.ownerSources->storage.sources.random;
  const unsigned tick = c.native.tick;
  const bool bootstrap =
      c.native.wizards->pe32Brain1Bootstrap && !continuousSavSegment;
  // Exact Chaos.exe 0x0046b598..0x0046b5ea:
  //   bootstrap (tick 1 / post-LoadGame): 0x7fffffff (capped to 1000000 for ownerCountAllocation)
  //   steady-state: AI_timelimit / 2 = 15 (split to 7 plan / 7 exec by ownerCountAllocation)
  const int totalBudget = bootstrap ? 1000000 : 15;

  cs::NativeCreatureGeometry geometry(c, profile.native);

  for (int b = 0; b < 2; ++b) {
    auto &br = brains[unsigned(b)];
    br.traceSearch = traceEnabled;
    br.driver.clock = int(tick > 0u ? tick - 1u : 0u);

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

    for (unsigned nid : br.storage.manager.nodes) {
      auto &node = br.storage.sources.graph[nid];
      if (!node.actor)
        continue;
      const unsigned slot = *node.actor;
      node.activity = creatureAdmittedToBrain(c, b, slot) ? 3u : 0u;
    }

    auto retireTaskForRoot = [&](unsigned root) {
      const auto it = br.sourceTasks.find(root);
      if (it == br.sourceTasks.end())
        return;
      const unsigned serial = it->second;
      if (const auto tit = br.tasks.find(serial); tit != br.tasks.end()) {
        if (tit->second.kind == 5u && tit->second.commandCand &&
            !tit->second.complete && commandBridge && commandBridge->expireCommand) {
          commandBridge->expireCommand(*tit->second.commandCand);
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
                                 const EvaluatorBank &bank) {
      retireTaskForRoot(root);
      const unsigned serial = br.nextSerial++;
      InstalledTask task;
      task.serial = serial;
      task.root = root;
      task.owner = owner;
      task.kind = kind;
      task.started = int(tick);
      task.expires = int(tick) + std::max(1, duration);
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
      } else if (kind == 14u) {
        task.guardTask = bank.kind14;
      } else if (kind == 15u) {
        task.summonTask = bank.kind15;
        task.summonExec = {};
      } else if (kind == 39u || kind == 51u || kind == 52u || kind == 53u) {
        const auto &sp =
            kind == 39u ? bank.kind39
            : kind == 51u ? bank.kind51
            : kind == 52u ? bank.kind52
                          : bank.kind53;
        if (sp.winnerTarget) {
          task.brain1Spell = InstalledTask::Brain1SpellTask{
              kind, sp.spellId, sp.caster, *sp.winnerTarget, sp.wait, false};
        }
      }
      br.tasks[serial] = std::move(task);
      br.sourceTasks[root] = serial;
      m::bindOwnerSourceTask(br.storage, root, serial);
      if (traceEnabled) {
        std::fprintf(stderr,
                     "[BRAIN-LOCKSTEP] INSTALL t=%u brain=%d root=%u serial=%u "
                     "kind=%u score=%.4f dur=%d exp=%d\n",
                     tick, b, root, serial, kind, double(score), duration,
                     int(tick) + std::max(1, duration));
      }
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
        if (mem.empty() || m::retireOwnerTask(prev, task.complete, int(tick), pol))
          toRetire.push_back(task.root);
      }
      for (unsigned root : toRetire) {
        retireTaskForRoot(root);
        // Exact Chaos.exe 0x00416fe0: re-enqueue newly taskless living root into
        // pending.general AND pending.wizard / pending.other (push_front).
        const auto mem = m::ownerSourceMembers(br.storage.sources.graph, root, 3);
        if (!mem.empty()) {
          auto pushFrontUnique = [](auto &q, unsigned id) {
            if (std::find(q.begin(), q.end(), id) == q.end())
              q.insert(q.begin(), id);
          };
          pushFrontUnique(br.storage.pending.general, root);
          bool hasWiz = false;
          for (unsigned id : mem) {
            const auto &a = c.world.creatures.at(id);
            if (isWizardSpecies(a.ai.kind) && a.block7c == 0u)
              hasWiz = true;
          }
          if (hasWiz)
            pushFrontUnique(br.storage.pending.wizard, root);
          else
            pushFrontUnique(br.storage.pending.other, root);
        }
      }
      // Prune dead/empty sources when not currently referenced by active decision.
      (void)m::pruneOwnerSources(
          br.storage, c.world,
          br.hasDecision ? std::optional<unsigned>(br.decisionRoot) : std::nullopt,
          br.hasOther ? std::optional<unsigned>(br.otherRoot) : std::nullopt);
    };
    services.snapshot = [](bool) {};
    services.sources = [&]() {
      std::vector<unsigned> roots;
      for (unsigned nid : br.storage.manager.nodes) {
        if (!br.storage.sources.graph[nid].parent)
          roots.push_back(nid);
      }
      return roots;
    };
    services.hasTask = [&](unsigned root) {
      return br.sourceTasks.find(root) != br.sourceTasks.end();
    };
    services.plan = [&](unsigned root, bool specialized, int &budget) {
      if (root >= br.storage.sources.graph.size() ||
          br.storage.sources.graph[root].parent)
        return;
      const auto members = m::ownerSourceMembers(br.storage.sources.graph, root, 3);
      if (members.empty())
        return;
      const unsigned owner = unsigned(c.world.creatures.at(members.front()).ai.owner);

      // Phase 1: pending.general (0x421f70). Brain 1 returns immediately (0x421fd5).
      if (specialized) {
        if (b != 0)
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
            return dangerForActorRegion(c, id, c.world.creatures.at(id).region);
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
            m::prepareCampaignRetreatTask(br.generalKind12, src, int(tick), prep, rprep);
          }
          const auto before = brainRng;
          const auto sc = m::nextCampaignRetreatCandidate(
              br.generalKind12, br.generalKind12Scan, int(tick), budget,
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
        br.decisionInputs.splitFirst = false;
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
        br.evaluators = {};
        br.bestEvaluators = {};
      }

      m::OwnerSourceDecisionServices dsvc;
      dsvc.chooseOther = [&](m::RandomState &rng) {
        // Exact Chaos.exe 0x00423b0c..0x00423b30: wizardless armies
        // (Army[owner].wizardSlot == -1) exit OwnerSourceDecision after stage 0
        // without entering stage-1 merge candidate selection (0x00423d84).
        if (livingCommanderForOwner(c, owner) < 0) {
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
                        float bias, const m::OwnerPreviousTask *, bool rejectOne,
                        int &remBudget) -> bool {
        auto cand = buildCandidateServices(c, profile, geometry, br, evalMembers);
        auto prep = buildPrepServices(c, evalMembers);
        // Exact Chaos.exe 0x0044a0c2 ([source+0x5] != 0): source already has an active task.
        const bool hasActiveTask = br.sourceTasks.find(root) != br.sourceTasks.end();
        const m::CampaignTaskSource src{
            root, unsigned(b), false, hasActiveTask,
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
        cellPrep.observations = [](unsigned, int, bool) { return 0u; };
        cellPrep.newContext = []() { return 0u; };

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
            if (!isActorOnPowerPoint(c, cr.ai.position))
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
        cellCand.spellWait = [&](m::CampaignTaskId actorId, unsigned spell)
            -> std::optional<int> {
          if (!castCallbacks || !castCallbacks->wait ||
              actorId >= c.world.creatures.size())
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
        cellCand.observations = [](m::CampaignTaskId) {
          return std::vector<m::CampaignTaskId>{};
        };
        cellCand.observationPosition = [](m::CampaignTaskId) { return m::Cell{}; };
        cellCand.radiusSquared = [](m::CampaignTaskId) { return 0; };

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
          return dangerForActorRegion(c, id, c.world.creatures.at(id).region);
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
        gprep.activeTaskKind = [&](m::CampaignTaskId id) -> std::optional<unsigned> {
          if (const auto cl = cand.claim(id))
            return cl->kind;
          return std::nullopt;
        };
        gprep.observations = [](unsigned, int, bool) { return 0u; };
        gprep.newContext = []() { return 0u; };
        const m::CampaignGuardObservations noGuardObs{
            [](m::CampaignTaskId) { return std::vector<m::CampaignTaskId>{}; },
            [](m::CampaignTaskId) { return m::Cell{}; },
            [](m::CampaignTaskId) { return 0; }};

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
            pr.producing = ctrl.producing || isActorOnPowerPoint(c, a.ai.position);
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

        // Brain 1 targeted ally-buff & self-haste helpers (Kinds 39, 51, 52, 53).
        auto prepareBrain1AllySpell = [&](Pe32DualOwnerBrain::Brain1SpellScanState &st,
                                          unsigned kindId, unsigned spellId) {
          st = {};
          if (b != 1 || src.hasParent || src.summonRestricted || !src.actor ||
              !castCallbacks || !castCallbacks->wait || !c.native.wizards)
            return;
          const unsigned casterId = *src.actor;
          const auto &caster = c.world.creatures.at(casterId);
          if (!actorLiving(caster) || !isWizardSpecies(caster.ai.kind) ||
              caster.block7c != 0u)
            return;
          const auto *ctrl = findWizardController(casterId);
          if (!ctrl || spellId >= ctrl->learned.size() || !ctrl->learned[spellId])
            return;
          if (kindId == 53u) {
            if (c.maintenance.at(casterId).status778 != 0u)
              return;
            if (!strategic_detail::isPe32MoveOrderBehavior(caster.ai.behavior) ||
                caster.destination == caster.ai.position)
              return;
          }
          const int w = castCallbacks->wait(casterId, spellId, 1u);
          if (w < 0 || w == std::numeric_limits<int>::max())
            return;
          st.kind = kindId;
          st.spellId = spellId;
          st.caster = casterId;
          st.wait = w;
          st.deadline = taskDeadlineForKind(int(tick), kindId, 1);
          if (kindId == 53u) {
            st.targets.push_back(casterId);
          } else {
            const int co = caster.ai.owner;
            for (const auto &cr : c.world.creatures) {
              if (!actorLiving(cr) || cr.ai.owner < 0 || cr.ai.owner >= 8)
                continue;
              const bool okOwner =
                  (cr.ai.owner == co) ||
                  (ctrl->canCastOnAllies && co >= 0 && co < 8 &&
                   c.world.relation[unsigned(co)][unsigned(cr.ai.owner)] != 0u);
              if (okOwner)
                st.targets.push_back(cr.ai.slot);
            }
          }
          st.eligible = !st.targets.empty();
        };

        auto nextBrain1AllySpell = [&](Pe32DualOwnerBrain::Brain1SpellScanState &st)
            -> std::optional<float> {
          if (!st.eligible || int(tick) > st.deadline || !castCallbacks)
            return std::nullopt;
          const auto *ctrl = findWizardController(st.caster);
          if (!ctrl)
            return std::nullopt;
          const auto &sWiz = *c.native.wizards;
          const auto dims = c.world.dimensions;
          const bool wrapToroidal = profile.navigationSeal.empty();
          const unsigned obsRange = strategic_detail::pe32ObservedAttackRange(sWiz);
          while (st.cursor < st.targets.size()) {
            const unsigned tid = st.targets[st.cursor++];
            const auto &a = c.world.creatures.at(tid);
            if (!actorLiving(a) || a.block7c != 0u)
              continue;
            const auto &am = c.maintenance.at(tid);
            const auto &ae = c.execution.at(tid);
            if (st.kind == 39u && ae.mitigation90 != 0u)
              continue;
            if (st.kind == 51u &&
                (am.status78c != 0u || a.ai.behavior != 2u || a.specialVision != 0u))
              continue;
            if (st.kind == 52u &&
                (!isCombatCreature(a.ai.type) || am.timer94 != 0u))
              continue;
            if (st.kind == 53u) {
              if (am.status778 != 0u ||
                  !strategic_detail::isPe32MoveOrderBehavior(a.ai.behavior) ||
                  a.destination == a.ai.position)
                continue;
            } else {
              if (checkPe32CastAdmissible(c, profile, st.caster, st.spellId, tid,
                                          a.ai.position, std::nullopt) != 0)
                continue;
            }
            strategic_detail::WizardTacticalContext ctx(
                c, profile, *ctrl, castCallbacks->wait, castCallbacks->clearShot,
                &brainRng, 0);
            const auto areaAllies = ctx.collectPe32ObsGroup(
                ctx.allies, a.ai.position, obsRange,
                game::pe32AiObsFilterForStrictOwnedIn3DRange());
            const auto areaEnemies = ctx.collectPe32ObsGroup(
                ctx.enemies, a.ai.position, obsRange,
                game::pe32AiObsFilterForHostilesIn3DRange());
            if (st.kind == 53u) {
              const std::int32_t travel = strategic_detail::pe32WrappedTravelMetric(
                  a.ai.position, a.destination, dims, wrapToroidal);
              const std::int32_t excess = travel - std::int32_t(obsRange);
              if (excess <= 0)
                continue;
              // Active Brain-0 task kind on caster (1 or 12 adds urgency bonus).
              unsigned activeKind = 0u;
              const auto &b0 = brains[0];
              if (st.caster < b0.storage.sources.roots.size() &&
                  b0.storage.sources.roots[st.caster][0].has_value()) {
                unsigned r0 = *b0.storage.sources.roots[st.caster][0];
                while (r0 < b0.storage.sources.graph.size() &&
                       b0.storage.sources.graph[r0].parent)
                  r0 = *b0.storage.sources.graph[r0].parent;
                if (const auto tit = b0.sourceTasks.find(r0);
                    tit != b0.sourceTasks.end()) {
                  if (const auto kit = b0.tasks.find(tit->second);
                      kit != b0.tasks.end())
                    activeKind = kit->second.kind;
                }
              }
              const std::int32_t bonuses =
                  std::int32_t(activeKind == 1u || activeKind == 12u) +
                  std::int32_t(a.ai.incoming != 0u || a.ai.engaged != 0u);
              game::Pe32AiHasteInput hi;
              hi.isSelfMoveHaste = true;
              hi.travelDistance = excess;
              hi.bonusCount = bonuses;
              hi.targetGroup = areaAllies.empty()
                                   ? std::vector<game::Pe32AiCreatureMetrics>{ctx.metricsOf(tid)}
                                   : areaAllies;
              hi.enemyGroup = areaEnemies;
              hi.ctx = ctx.groupCtx;
              hi.cast = ctx.makeCastCommon(82u, 0u, 0);
              const auto ev = game::pe32AiScoreHaste(hi, ctx.aiSlots);
              if (ev.admissible) {
                st.candidateTarget = tid;
                return float(ev.finalScore);
              }
              continue;
            }
            if (st.kind == 39u && areaEnemies.empty())
              continue;
            game::Pe32AiAllyBuffInput bi;
            bi.target = ctx.metricsOf(tid);
            bi.targetIsCaster = (tid == st.caster);
            bi.regionalDanger = ctx.dangerForActor(a);
            bi.threats = ctx.threatsForAlly(tid, 6u);
            bi.areaAllies = areaAllies;
            bi.areaEnemies = areaEnemies;
            const double ironDur =
                (sWiz.spells.size() > 74u && sWiz.spells[74].duration > 0)
                    ? double(sWiz.spells[74].duration)
                    : 0.0;
            const double hasteDur =
                (sWiz.spells.size() > 82u && sWiz.spells[82].duration > 0)
                    ? double(sWiz.spells[82].duration)
                    : 0.0;
            bi.defenseRemainingRatio =
                ae.mitigation90 > 0u
                    ? (ironDur > 0.0 ? std::clamp(double(ae.mitigation90) / ironDur, 0.0, 1.0) : 0.5)
                    : 0.0;
            bi.secondaryRemainingRatio =
                am.status778 > 0u
                    ? (hasteDur > 0.0 ? std::clamp(double(am.status778) / hasteDur, 0.0, 1.0) : 0.5)
                    : 0.0;
            if (st.kind == 52u) {
              unsigned activeKind = 0u;
              const auto &b0 = brains[0];
              if (st.caster < b0.storage.sources.roots.size() &&
                  b0.storage.sources.roots[st.caster][0].has_value()) {
                unsigned r0 = *b0.storage.sources.roots[st.caster][0];
                while (r0 < b0.storage.sources.graph.size() &&
                       b0.storage.sources.graph[r0].parent)
                  r0 = *b0.storage.sources.graph[r0].parent;
                if (const auto tit = b0.sourceTasks.find(r0);
                    tit != b0.sourceTasks.end()) {
                  if (const auto kit = b0.tasks.find(tit->second);
                      kit != b0.tasks.end())
                    activeKind = kit->second.kind;
                }
              }
              bi.attackTaskActive = (activeKind == 6u);
            }
            bi.ctx = ctx.groupCtx;
            bi.cast = ctx.makeCastCommon(st.spellId, 0u, 0);
            const auto ev =
                st.kind == 39u   ? game::pe32AiScoreIronSkin(bi, ctx.aiSlots)
                : st.kind == 51u ? game::pe32AiScoreInvisibility(bi, ctx.aiSlots)
                                 : game::pe32AiScoreBloodLust(bi, ctx.aiSlots);
            if (ev.admissible) {
              st.candidateTarget = tid;
              return float(ev.finalScore);
            }
          }
          return std::nullopt;
        };

        m::OwnerTaskSelectionServices selSvc;
        selSvc.count = unsigned(kPe32OwnerTaskOrder.size());
        selSvc.root = isRoot;
        selSvc.prepare = [&](unsigned idx) {
          const unsigned kind = kPe32OwnerTaskOrder[idx];
          auto &bank = br.evaluators;
          switch (kind) {
          case 0u:
            m::prepareOwnerFallback(bank.kind0, false);
            break;
          case 5u:
            prepareKind5(bank.kind5, commandBridge, b, evalMembers);
            break;
          case 6u:
            prepareKind6(bank.kind6, c, geometry, b, int(tick), owner, evalMembers);
            break;
          case 8u:
            bank.kind8 = {};
            bank.kind8.owner = owner;
            bank.kind8.source = root;
            bank.kind8Scan = {};
            m::prepareCampaignCellTask(bank.kind8, src, int(tick), prep, cellPrep);
            break;
          case 9u:
            bank.kind9 = {};
            bank.kind9.owner = owner;
            bank.kind9.source = root;
            bank.kind9Scan = {};
            m::prepareCampaignItemTask(bank.kind9, src, int(tick), prep);
            break;
          case 11u:
            bank.kind11 = {};
            bank.kind11.owner = owner;
            bank.kind11.source = root;
            m::prepareCampaignKind11Task(bank.kind11, src, int(tick), k11prep);
            break;
          case 12u:
            bank.kind12 = {};
            bank.kind12.owner = owner;
            bank.kind12.source = root;
            bank.kind12Scan = {};
            m::prepareCampaignRetreatTask(bank.kind12, src, int(tick), prep, rprep);
            break;
          case 13u:
            bank.kind13 = {};
            bank.kind13.owner = owner;
            bank.kind13.source = root;
            bank.kind13Scan = {};
            m::prepareCampaignEffectTask(bank.kind13, src, int(tick), prep);
            break;
          case 14u:
            bank.kind14 = {};
            bank.kind14.owner = owner;
            bank.kind14.source = root;
            bank.kind14.allowWizardGroup = false;
            bank.kind14Scan = {};
            m::prepareCampaignGuardTask(bank.kind14, src, int(tick), prep, gprep);
            break;
          case 15u:
            bank.kind15 = {};
            bank.kind15Caster =
                src.actor ? buildKind15Caster(*src.actor) : m::CampaignSummonCaster{};
            if (b == 1 && !src.summonRestricted && src.actor) {
              // Exact Chaos.exe 0x004420d0: also requires a free creature slot.
              bool hasFreeSlot = false;
              for (const auto &member : c.world.creatures) {
                if (cs::nativeWorldSummonAvailable(c, member.ai.slot)) {
                  hasFreeSlot = true;
                  break;
                }
              }
              if (hasFreeSlot)
                m::prepareCampaignSummonTask(bank.kind15, src, int(tick), sumPrep);
            }
            break;
          case 39u:
            prepareBrain1AllySpell(bank.kind39, 39u, 74u);
            break;
          case 51u:
            prepareBrain1AllySpell(bank.kind51, 51u, 85u);
            break;
          case 52u:
            prepareBrain1AllySpell(bank.kind52, 52u, 42u);
            break;
          case 53u:
            prepareBrain1AllySpell(bank.kind53, 53u, 82u);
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
          switch (kind) {
          case 0u:
            res = m::nextOwnerFallback(bank.kind0);
            break;
          case 5u:
            res = nextKind5(bank.kind5, commandBridge, c, int(tick), bLeft, cand);
            break;
          case 6u:
            res = nextKind6(bank.kind6, c, profile, int(tick), bLeft, brainRng,
                            cand);
            break;
          case 8u:
            res = m::nextCampaignCellCandidate(bank.kind8, bank.kind8Scan, int(tick),
                                               bLeft, brainRng, cand, cellCand);
            break;
          case 9u:
            res = m::nextCampaignItemCandidate(bank.kind9, bank.kind9Scan, int(tick),
                                               bLeft, brainRng, cand);
            break;
          case 11u: {
            m::CampaignWizardBudget wb{0, 0, bLeft};
            res = m::nextCampaignKind11Candidate(bank.kind11, int(tick), wb,
                                                 brainRng, k11cand);
            bLeft = wb.count;
            break;
          }
          case 12u:
            res = m::nextCampaignRetreatCandidate(bank.kind12, bank.kind12Scan,
                                                  int(tick), bLeft, brainRng,
                                                  cand, rcand);
            break;
          case 13u:
            res = m::nextCampaignEffectCandidate(bank.kind13, bank.kind13Scan,
                                                 int(tick), bLeft, brainRng, cand);
            break;
          case 14u:
            res = m::nextCampaignGuardCandidate(bank.kind14, bank.kind14Scan,
                                                bLeft, brainRng, cand, noGuardObs);
            break;
          case 15u:
            res = m::nextCampaignSummonCandidate(bank.kind15, int(tick), bLeft,
                                                 sumCand);
            break;
          case 39u:
            res = nextBrain1AllySpell(bank.kind39);
            break;
          case 51u:
            res = nextBrain1AllySpell(bank.kind51);
            break;
          case 52u:
            res = nextBrain1AllySpell(bank.kind52);
            break;
          case 53u:
            res = nextBrain1AllySpell(bank.kind53);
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
          case 39u:
            bank.kind39.winnerTarget = bank.kind39.candidateTarget;
            break;
          case 51u:
            bank.kind51.winnerTarget = bank.kind51.candidateTarget;
            break;
          case 52u:
            bank.kind52.winnerTarget = bank.kind52.candidateTarget;
            break;
          case 53u:
            bank.kind53.winnerTarget = bank.kind53.candidateTarget;
            break;
          default:
            break;
          }
          br.bestEvaluators = bank;
        };
        selSvc.finish = []() {};

        const auto beforeSel = brainRng;
        const bool changed = m::advanceOwnerTaskSelection(
            br.selection, remBudget, brainRng, selSvc, bias, true, rejectOne);
        captureDraws(*this, tick, b, root,
                     br.selection.evaluator < kPe32OwnerTaskOrder.size()
                         ? kPe32OwnerTaskOrder[br.selection.evaluator]
                         : 0u,
                     "0x42888a_sel", beforeSel, brainRng, remBudget);
        return changed;
      };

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
                                    prevTask ? &*prevTask : nullptr, int(tick),
                                    policy)) {
        auto &winBank = br.bestEvaluators;
        const unsigned winKind = winBank.winningKind;
        int duration = m::ownerFallbackDuration();
        const m::CampaignFeatureRegistration noReg = [](unsigned, const auto &) {
          return 0u;
        };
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
        case 39u:
        case 51u:
        case 52u:
        case 53u: {
          const auto &sp =
              winKind == 39u ? winBank.kind39
              : winKind == 51u ? winBank.kind51
              : winKind == 52u ? winBank.kind52
                               : winBank.kind53;
          const int base = (winKind == 39u) ? 8 : 5;
          int delay = 2;
          if (sp.winnerTarget && *sp.winnerTarget < c.world.creatures.size()) {
            const auto &ta = c.world.creatures[*sp.winnerTarget];
            // Exact Chaos.exe 0x0045d7ba..0x0045d7fd:
            // ((CreatureDef+0x19c [aimZ] - finePosition.z + dims.z * 16) / 12)
            // + (IndirectSpellParticlePeriod [ds:0x5e147c = 20] / 2).
            const int aimZ = ta.aimZ > 0 ? ta.aimZ : int(ta.height) * 8;
            delay = int((std::uint32_t(aimZ) - std::uint32_t(ta.finePosition.z) +
                         std::uint32_t(c.world.dimensions.z) * 16u) / 12u) +
                    10;
          }
          duration = std::max(1, sp.wait + base + delay);
          break;
        }
        case 59u:
          duration = m::installCampaignManaReserveLifetime();
          break;
        default:
          break;
        }
        installTaskOnRoot(root, owner, winKind, duration, unbiasedScore,
                          br.decisionInputs.weighted, winBank);
      }
      br.hasDecision = false;
      br.hasOther = false;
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
      if (task.complete || int(tick) >= task.expires)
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
        return !bt.complete && int(tick) < bt.expires && bt.kind != 59u;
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
      case 39u:
      case 51u:
      case 52u:
      case 53u:
        if (task.brain1Spell && castCallbacks && castCallbacks->castSpell) {
          auto &st = *task.brain1Spell;
          if (st.caster >= c.world.creatures.size() ||
              st.target >= c.world.creatures.size() ||
              !actorLiving(c.world.creatures[st.caster]) ||
              !actorLiving(c.world.creatures[st.target])) {
            task.complete = true;
            break;
          }
          const auto &casterA = c.world.creatures[st.caster];
          const auto &targetA = c.world.creatures[st.target];
          const auto &tm = c.maintenance.at(st.target);
          const auto &te = c.execution.at(st.target);
          const bool alreadyApplied =
              (st.kind == 39u && te.mitigation90 != 0u) ||
              (st.kind == 51u && targetA.specialVision != 0u) ||
              (st.kind == 52u && tm.timer94 != 0u) ||
              (st.kind == 53u && tm.status778 != 0u);
          if (alreadyApplied) {
            task.complete = true;
            break;
          }
          if (!st.issued && castCallbacks->wait &&
              castCallbacks->wait(st.caster, st.spellId, 1u) == 0) {
            const unsigned manaNow =
                (c.native.wizards &&
                 st.caster < c.native.wizards->admission.resource.size())
                    ? (c.native.wizards->admission.resource[st.caster] >> 8u)
                    : 0u;
            if (castCallbacks->spellCost &&
                manaNow < castCallbacks->spellCost(st.spellId)) {
              if (castCallbacks->useMana)
                castCallbacks->useMana(st.caster);
            } else {
              const bool moveOk =
                  st.kind != 53u ||
                  (strategic_detail::isPe32MoveOrderBehavior(casterA.ai.behavior) &&
                   !(casterA.destination == casterA.ai.position));
              if (moveOk) {
                castCallbacks->castSpell(st.caster, st.spellId, st.target,
                                         targetA.ai.position, std::nullopt);
                st.issued = true;
              }
            }
          }
        }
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
          sumExec.memory = [&](unsigned own, int curTick) -> m::CampaignSummonMemory {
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
                                      curTick, false, c.world.dimensions,
                                      c.world.relation, msvc);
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
      case 6u:
        budget -= 8;
        if (const int cmd = livingCommanderForOwner(c, task.owner);
            cmd >= 0 && ownerDistressed(c, unsigned(cmd))) {
          task.complete = true;
          break;
        }
        if (task.targetActor && *task.targetActor < c.world.creatures.size() &&
            actorLiving(c.world.creatures[*task.targetActor])) {
          for (unsigned id : members) {
            auto &a = c.world.creatures[id];
            if (wizardBlockedByBrain1(a) || actorOrderLocked(a))
              continue;
            if (a.ai.behavior != 3u || a.ai.target != int(*task.targetActor))
              commands.target(a, int(*task.targetActor));
          }
        } else if (task.targetCell) {
          for (unsigned id : members) {
            auto &a = c.world.creatures[id];
            if (wizardBlockedByBrain1(a) || actorOrderLocked(a))
              continue;
            if (!(a.ai.position == *task.targetCell) &&
                !(a.ai.behavior == 2u && a.destination == *task.targetCell)) {
              commands.move(a, *task.targetCell);
            }
          }
        }
        break;
      case 8u:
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
          if (!active) {
            task.complete = true;
          } else {
            for (unsigned id : members) {
              auto &a = c.world.creatures[id];
              if (wizardBlockedByBrain1(a) || actorOrderLocked(a))
                continue;
              if (!(a.ai.position == pos) &&
                  !(a.ai.behavior == 2u && a.destination == pos)) {
                commands.move(a, pos);
              }
            }
          }
        }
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
