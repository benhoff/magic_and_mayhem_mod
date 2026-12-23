#include "../../reconstruction/creature-ai/owner_fallback_task.hpp"
#include "../../reconstruction/creature-ai/owner_group_features.hpp"
#include "../../reconstruction/creature-ai/owner_task6_feature_inputs.hpp"
#include "../../reconstruction/pathfinding/route_neighbors.hpp"
#include "native_owner_planner.hpp"
#include "native_owner_sources.hpp"
#include "native_owner_task_inputs.hpp"
#include "native_regional.hpp"
#include <algorithm>
#include <climits>
#include <cmath>
#include <limits>
#include <queue>
#include <set>
#include <stdexcept>
namespace mnm::command_session {
namespace {
void need(bool v, const char *s) {
  if (!v)
    throw std::invalid_argument(s);
}
bool line(NativeCreatureGeometry &g, model::Cell from, model::Cell to,
          reconstruction::CreatureMovementParameters shape) {
  auto h = g.movement();
  return reconstruction::test_creature_line(
      {from.x, from.y, from.z}, {to.x, to.y, to.z}, shape,
      {h.dimensions,
       [h](auto a, auto b, const auto &p, int &category, int original) {
         return reconstruction::test_movement(a, b, p, category, original, h);
       }});
}
unsigned chebyshevDistance(model::Cell a, model::Cell b) {
  return unsigned(std::max(std::abs(a.x - b.x), std::abs(a.y - b.y)));
}
bool regionHasAdmittedConnection(
    const model::NavigationRegion &region,
    const reconstruction::CreatureMovementParameters &movement) {
  for (const auto &edge : region.connections) {
    if (edge.destination >= 0 && model::regionConnectionAdmitted(edge, movement))
      return true;
  }
  return false;
}
int nearestRegionForCell(
    const Continuation &c, model::Cell dest,
    const reconstruction::CreatureMovementParameters *movement = nullptr) {
  if (c.native.regions.empty())
    return -1;
  // Real Chaos.exe .nod graphs place regions on a 5x5 grid and include
  // air-only canopy/treetop nodes hovering directly above ground cells
  // (clearance[0..2] == 0). Matching lookupNavigationRegion (regional_navigation.cpp:58,
  // [-4..+5] neighborhood), prefer the nearest region within Chebyshev XY <= 5
  // that admits at least one connection for this creature's movement profile;
  // fall back to the globally nearest region so isolated air-only islands/water
  // targets still map to their air-only node and report unreachable for ground units.
  if (movement) {
    int bestAdmitted = -1;
    int bestAdmittedDist = std::numeric_limits<int>::max();
    for (std::size_t i = 0; i < c.native.regions.size(); ++i) {
      const auto &r = c.native.regions[i];
      if (chebyshevDistance(dest, r.position) > 5u)
        continue;
      if (!regionHasAdmittedConnection(r, *movement))
        continue;
      const int d = model::regionHeuristic(dest, r.position, c.world.dimensions);
      if (d < bestAdmittedDist) {
        bestAdmittedDist = d;
        bestAdmitted = int(i);
      }
    }
    if (bestAdmitted >= 0)
      return bestAdmitted;
  }
  int best = -1;
  int bestDist = std::numeric_limits<int>::max();
  for (std::size_t i = 0; i < c.native.regions.size(); ++i) {
    const int d = model::regionHeuristic(dest, c.native.regions[i].position,
                                         c.world.dimensions);
    if (d < bestDist) {
      bestDist = d;
      best = int(i);
    }
  }
  return best;
}
reconstruction::CreatureMovementParameters memberRegionalMovement(
    const Continuation &c, const NativeCreatureProfile &p, unsigned slot) {
  const auto &a = c.world.creatures.at(slot);
  const auto &t = p.types.at(a.ai.type);
  const reconstruction::CreatureAcceptanceState state{
      int(slot + 1u),       int(a.ai.type),
      int(a.flag104),       int(a.ai.behavior),
      std::uint8_t(a.block723), std::clamp(t.width, 0, 2),
      t.height,             t.movementKind};
  return reconstruction::creature_movement_parameters(state);
}
int campaignMemberSpeed(const Continuation &c, const NativeCreatureProfile &p,
                        unsigned slot) {
  auto out = nativeOwnerPlannerActor(c, p, slot);
  if (out.speed < 100) {
    const int scaled =
        std::max(1, out.speed) * int(std::max(1u, p.defaultScalar)) / 16;
    out.speed = std::clamp(scaled, 300, 1200);
  }
  return std::max(1, out.speed);
}
struct SingleMemberRegionalProbe {
  bool usedGraph = false;
  bool reached = false;
  bool exhausted = false;
  int travel = 0;
  int pathDanger = 0;
  int startRisk = 0;
  int maxPathRisk = 0;
};
SingleMemberRegionalProbe probeMemberRegionalPath(
    const Continuation &c, const NativeCreatureProfile &p, unsigned slot,
    model::Cell destination, bool dangerPenalty, int expansionCap) {
  SingleMemberRegionalProbe out;
  const auto &regions = c.native.regions;
  const std::size_t count = regions.size();
  if (count == 0u || count > 4096u)
    return out;
  const auto &member = c.world.creatures.at(slot);
  const auto movement = memberRegionalMovement(c, p, slot);
  const int from =
      (member.region >= 0 && unsigned(member.region) < count)
          ? member.region
          : nearestRegionForCell(c, member.ai.position, &movement);
  const int to = nearestRegionForCell(c, destination, &movement);
  if (from < 0 || to < 0)
    return out;

  out.usedGraph = true;
  const int speed = campaignMemberSpeed(c, p, slot);
  const auto riskAt = [&](int node) -> int {
    if (!c.native.regionalDanger || node < 0 || unsigned(node) >= count)
      return 0;
    return std::max(0, model::regionDanger(member, regions[unsigned(node)],
                                           c.native.regionalRiskPowers));
  };
  out.startRisk = riskAt(from);
  if (from == to) {
    out.reached = true;
    const int residualCost =
        model::regionHeuristic(member.ai.position, destination, c.world.dimensions);
    out.travel = model::ownerTaskTravelTime(std::max(0, residualCost), speed);
    out.pathDanger = riskAt(to);
    out.maxPathRisk = out.startRisk;
    return out;
  }

  const auto dims = c.world.dimensions;
  const auto destPos = regions[unsigned(to)].position;
  auto heuristic = [&](int node) -> int {
    return model::regionHeuristic(regions[unsigned(node)].position, destPos, dims);
  };

  std::vector<int> bestF(count, std::numeric_limits<int>::max());
  std::vector<int> bestG(count, std::numeric_limits<int>::max());
  std::vector<int> accCost(count, 0);
  std::vector<int> accDanger(count, 0);
  std::vector<int> parent(count, -1);

  struct OpenEntry {
    int f = 0;
    int node = -1;
    bool operator>(const OpenEntry &o) const {
      return f != o.f ? f > o.f : node > o.node;
    }
  };
  std::priority_queue<OpenEntry, std::vector<OpenEntry>, std::greater<OpenEntry>> open;
  const int hStart = heuristic(from);
  bestG[unsigned(from)] = 0;
  bestF[unsigned(from)] = hStart;
  open.push({hStart, from});

  int bestNode = from;
  int bestH = hStart;
  int remaining = std::max(1, expansionCap);
  while (!open.empty()) {
    const auto top = open.top();
    if (top.f >= bestF[unsigned(to)])
      break;
    open.pop();
    if (top.f > bestF[unsigned(top.node)])
      continue;
    if (remaining-- <= 0)
      break;
    const int curG = bestG[unsigned(top.node)];
    const int curCost = accCost[unsigned(top.node)];
    const int curDanger = accDanger[unsigned(top.node)];
    for (const auto &edge : regions[unsigned(top.node)].connections) {
      if (!model::regionConnectionAdmitted(edge, movement))
        continue;
      if (edge.destination < 0 || unsigned(edge.destination) >= count)
        continue;
      const int next = edge.destination;
      const int nodeDanger = riskAt(next);
      const std::int64_t stepCost64 =
          dangerPenalty
              ? std::int64_t(edge.cost) * (std::int64_t(nodeDanger) * 10 + 1)
              : std::int64_t(edge.cost);
      const std::int64_t nextG64 = std::int64_t(curG) + stepCost64;
      if (nextG64 >= std::numeric_limits<int>::max())
        continue;
      const int nextG = int(nextG64);
      const int nh = heuristic(next);
      const std::int64_t nextF64 = nextG64 + std::int64_t(nh);
      if (nextF64 >= std::numeric_limits<int>::max())
        continue;
      const int nextF = int(nextF64);
      if (nextF < bestF[unsigned(next)]) {
        bestG[unsigned(next)] = nextG;
        bestF[unsigned(next)] = nextF;
        accCost[unsigned(next)] =
            int(std::min<std::int64_t>(std::int64_t(curCost) + edge.cost,
                                       std::numeric_limits<int>::max() - 1));
        accDanger[unsigned(next)] =
            int(std::min<std::int64_t>(std::int64_t(curDanger) + nodeDanger,
                                       1000000));
        parent[unsigned(next)] = top.node;
        open.push({nextF, next});
        if (nh < bestH) {
          bestH = nh;
          bestNode = next;
        }
      }
    }
  }

  if (bestF[unsigned(to)] < std::numeric_limits<int>::max()) {
    out.reached = true;
    out.travel = model::ownerTaskTravelTime(accCost[unsigned(to)], speed);
    out.pathDanger = accDanger[unsigned(to)];
    int maxRisk = out.startRisk;
    int cur = to;
    for (std::size_t hops = 0; cur >= 0 && hops <= count; ++hops) {
      maxRisk = std::max(maxRisk, riskAt(cur));
      if (cur == from)
        break;
      cur = parent[unsigned(cur)];
    }
    out.maxPathRisk = maxRisk;
  } else if (open.empty()) {
    out.exhausted = true;
  } else {
    // Expansion cap hit before proving unreachable: report lower-bound detour travel.
    const int estCost =
        int(std::min<std::int64_t>(std::int64_t(accCost[unsigned(bestNode)]) + bestH,
                                   std::numeric_limits<int>::max() - 1));
    out.travel = model::ownerTaskTravelTime(estCost, speed);
    out.pathDanger = accDanger[unsigned(bestNode)];
    out.maxPathRisk = std::max(out.startRisk, riskAt(bestNode));
  }
  return out;
}
NativeStrategicOrder *findActiveStrategicOrderForMembers(
    Continuation &c, const std::vector<unsigned> &members) {
  if (!c.native.wizards || !c.native.wizards->strategic.enabled)
    return nullptr;
  auto &ws = *c.native.wizards;
  for (auto &ord : ws.strategic.orders) {
    if (ord.complete || ws.tick >= ord.expires)
      continue;
    for (unsigned m : members) {
      if (std::find(ord.members.begin(), ord.members.end(), m) !=
          ord.members.end())
        return &ord;
    }
  }
  return nullptr;
}
bool hasProtectedStrategicOrderForMembers(
    const Continuation &c, const std::vector<unsigned> &members) {
  if (!c.native.wizards || !c.native.wizards->strategic.enabled)
    return false;
  const auto &ws = *c.native.wizards;
  for (const auto &ord : ws.strategic.orders) {
    if (ord.complete || ws.tick >= ord.expires)
      continue;
    if (ord.kind != 7u && ord.kind != 8u && ord.kind != 10u &&
        ord.kind != 12u && ord.kind != 13u && ord.kind != 14u)
      continue;
    for (unsigned m : members) {
      if (std::find(ord.members.begin(), ord.members.end(), m) !=
          ord.members.end())
        return true;
    }
  }
  return false;
}
bool hasActiveStrategicOrderForMembers(const Continuation &c,
                                       const std::vector<unsigned> &members) {
  return hasProtectedStrategicOrderForMembers(c, members);
}
// Competing WZD-weighted Kind 8 (OccupyPoP) / Kind 14 (ProtectWizard) / Kind 12
// (Retreat) score floor matching Chaos.exe unified brain0 competition (0x40edb0),
// using real Brain.dat models via scoreNativeCampaignTask when loaded.
float competingStrategicFloor(const Continuation &c,
                              const NativeCreatureProfile &p, unsigned owner,
                              const std::vector<unsigned> &members,
                              model::Cell targetPos) {
  if (!c.native.wizards || !c.native.wizards->strategic.enabled || members.empty())
    return -2.0f;
  const auto &ws = *c.native.wizards;
  const NativeWizardController *wizCtrl = nullptr;
  for (const auto &ctrl : ws.controllers) {
    if (ctrl.actor >= c.world.creatures.size())
      continue;
    const auto &w = c.world.creatures[ctrl.actor].ai;
    if (w.active && w.health && w.owner == int(owner)) {
      wizCtrl = &ctrl;
      break;
    }
  }
  if (!wizCtrl || !wizCtrl->spellbook.enabled)
    return -2.0f;
  const auto &lead = c.world.creatures.at(members.front());
  const auto &sb = wizCtrl->spellbook;
  float bestFloor = -2.0f;

  // Kind 8: Occupy nearby unclaimed Power Point (Chaos.exe 0x434500 / 0x40edf2).
  // Matches Chaos.exe owner_campaign_candidates.cpp:198 (!actor.freeWizard):
  // a wizard standing on a PoP does not block a non-wizard creature from claiming it.
  if (sb.occupyPowerPoint > 0) {
    const int pct = std::clamp(sb.occupyPowerPoint, 0, 10000);
    for (const auto &pt : ws.strategic.powerPoints) {
      const unsigned dPop = chebyshevDistance(lead.ai.position, pt);
      if (dPop > 12u)
        continue;
      bool heldByFriendlyCreature = false;
      for (const auto &a : c.world.creatures) {
        if (!a.ai.active || !a.ai.health || a.ai.owner != int(owner) ||
            model::isWizardKind(a.ai.kind))
          continue;
        if (std::find(members.begin(), members.end(), a.ai.slot) != members.end())
          continue;
        if (a.ai.position.x == pt.x && a.ai.position.y == pt.y &&
            std::abs(a.ai.position.z - pt.z) <= 1) {
          heldByFriendlyCreature = true;
          break;
        }
      }
      if (heldByFriendlyCreature)
        continue;
      const auto metrics = probeNativeCampaignTailMetrics(
          c, p, owner, members, pt, false, 200);
      if (!metrics.reachable)
        continue;
      const auto brainScore = scoreNativeCampaignTask(
          c, p, 8u, owner, members, pt,
          {metrics.nearestObsRadius, metrics.obsRadius, metrics.travel,
           metrics.destDanger, metrics.startRisk, 0},
          pct);
      if (brainScore) {
        bestFloor = std::max(bestFloor, *brainScore);
      } else {
        const float raw = std::clamp(0.85f - 0.03f * float(dPop), 0.35f, 0.85f);
        bestFloor = std::max(
            bestFloor, model::ownerTaskValue({0.0f, 0.0f, raw}, {1.0f, 0.0f, 1.0f}, pct));
      }
    }
  }

  // Kind 14: Protect Wizard (Chaos.exe 0x43c610 / 0x40ee32).
  // Prevents a lone newly-summoned bodyguard from abandoning its wizard for a
  // distant cross-map attack when few other bodyguards are present.
  if (sb.protectWizard > 0) {
    const auto &wiz = c.world.creatures.at(wizCtrl->actor);
    const unsigned dWiz = chebyshevDistance(lead.ai.position, wiz.ai.position);
    const unsigned dTargetFromWiz = chebyshevDistance(targetPos, wiz.ai.position);
    if (dWiz <= 10u && dTargetFromWiz > 12u) {
      unsigned otherGuards = 0u;
      for (const auto &a : c.world.creatures) {
        if (!a.ai.active || !a.ai.health || a.ai.owner != int(owner) ||
            model::isWizardKind(a.ai.kind))
          continue;
        if (std::find(members.begin(), members.end(), a.ai.slot) != members.end())
          continue;
        if (chebyshevDistance(a.ai.position, wiz.ai.position) <= 10u)
          ++otherGuards;
      }
      if (otherGuards < 2u) {
        const int pct = std::clamp(sb.protectWizard, 0, 10000);
        const auto metrics = probeNativeCampaignTailMetrics(
            c, p, owner, members, wiz.ai.position, false, 120);
        const auto brainScore = scoreNativeCampaignTask(
            c, p, 14u, owner, members, wiz.ai.position,
            {metrics.nearestObsRadius, metrics.obsRadius, metrics.travel,
             metrics.destDanger, metrics.startRisk, 0},
            pct);
        if (brainScore) {
          bestFloor = std::max(bestFloor, *brainScore);
        } else {
          const float raw = std::clamp(0.75f - 0.03f * float(dWiz), 0.40f, 0.75f);
          bestFloor = std::max(
              bestFloor, model::ownerTaskValue({0.0f, 0.0f, raw}, {1.0f, 0.0f, 1.0f}, pct));
        }
      }
    }
  }

  // Kind 7: Cautious Attack (Chaos.exe 0x4330c0 / 0x433cd0 / 0x40ee0a).
  // When a wizard configures CautiousAttack > 0 (e.g. Medieval152.wzd), allow
  // Kind 7 to compete fairly against aggressive Kind 6 using Brain.dat model 7.
  if (sb.cautiousAttack > 0) {
    const int pct = std::clamp(sb.cautiousAttack, 0, 10000);
    const auto metrics = probeNativeCampaignTailMetrics(
        c, p, owner, members, targetPos, false, 120);
    if (metrics.reachable) {
      const auto brainScore = scoreNativeCampaignTask(
          c, p, 7u, owner, members, targetPos,
          {metrics.obsRadius, metrics.travel, metrics.destDanger,
           metrics.startRisk, 0},
          pct);
      if (brainScore) {
        bestFloor = std::max(bestFloor, *brainScore);
      }
    }
  }

  // Kind 10: Evade Detection (Chaos.exe 0x437ce0 / 0x438828 / 0x40ee06).
  if (sb.evadeDetection > 0) {
    bool detected = false;
    for (unsigned eOwner = 0u; eOwner < 8u; ++eOwner) {
      if (eOwner != owner && c.world.relation[owner][eOwner] == 0 &&
          lead.ai.visible[eOwner] > 0) {
        detected = true;
        break;
      }
    }
    if (detected) {
      const int pct = std::clamp(sb.evadeDetection, 0, 10000);
      const auto metrics = probeNativeCampaignTailMetrics(
          c, p, owner, members, lead.ai.position, true, 120);
      const auto brainScore = scoreNativeCampaignTask(
          c, p, 10u, owner, members, lead.ai.position,
          {metrics.travel, metrics.destDanger, metrics.startRisk, 0}, pct);
      if (brainScore)
        bestFloor = std::max(bestFloor, *brainScore);
    }
  }

  // Kind 12: Retreat when injured (Chaos.exe 0x439e80 / 0x40ee1a).
  if (sb.retreat > 0 && lead.ai.maximumHealth > 0u) {
    const unsigned retreatPct =
        static_cast<unsigned>(std::clamp(18 + sb.retreat / 6, 20, 60));
    if (lead.ai.health * 100u < lead.ai.maximumHealth * retreatPct) {
      const int pct = std::clamp(sb.retreat, 0, 10000);
      const auto metrics = probeNativeCampaignTailMetrics(
          c, p, owner, members, lead.ai.position, true, 120);
      const auto brainScore = scoreNativeCampaignTask(
          c, p, 12u, owner, members, lead.ai.position,
          {metrics.travel, metrics.destDanger, metrics.startRisk, 0}, pct);
      if (brainScore) {
        bestFloor = std::max(bestFloor, *brainScore);
      } else {
        bestFloor = std::max(
            bestFloor, model::ownerTaskValue({0.0f, 0.0f, 0.85f}, {1.0f, 0.0f, 1.0f}, pct));
      }
    }
  }
  return bestFloor;
}
model::OwnerPlannerActor campaignPlannerActor(const Continuation &c,
                                              const NativeCreatureProfile &p,
                                              unsigned slot) {
  auto out = nativeOwnerPlannerActor(c, p, slot);
  const auto &a = c.world.creatures.at(slot);
  const auto &type = p.types.at(a.ai.type);
  // Populate authentic Chaos.exe CreatureDef valuation fields when the session
  // profile left global ValuationEnvironment at zero defaults (e.g. realm battles):
  //   +0x5c5 = MagicResist, +0x5a9/+0x5ad = BurnTime/BurnDamage, +0x84 = power,
  //   +0x589 = speed in Chaos.exe fine-scalar units (~300..1000, Brain.dat idx 7).
  if (out.defense5c5 == 0 && type.magicResist > 0u)
    out.defense5c5 = int(type.magicResist);
  if (out.factor5a9 == 0 && (type.burnTime > 0u || type.burnDamage > 0u)) {
    out.factor5a9 = int(type.burnTime);
    out.factor5ad = int(type.burnDamage);
  }
  if (out.power == 0)
    out.power = int(std::max<unsigned>(type.magicResist, 10u));
  if (out.speed < 100) {
    const int scaled =
        std::max(1, out.speed) * int(std::max(1u, p.defaultScalar)) / 16;
    out.speed = std::clamp(scaled, 300, 1200);
  }
  const bool zeroVal =
      std::all_of(out.combatValue.begin(), out.combatValue.end(),
                  [](int v) { return v == 0; });
  if (zeroVal || out.combatValue[2] == 0) {
    auto tempActor = a;
    auto tempExec = c.execution.at(slot);
    tempExec.dirtyValue = 1;
    auto valuation = p.valuation;
    if (std::none_of(valuation.configured.begin(), valuation.configured.end(),
                     [](bool v) { return v; })) {
      valuation.configured.fill(true);
    }
    if (valuation.factor5c5 == 0)
      valuation.factor5c5 = out.defense5c5;
    if (valuation.factor5a9 == 0)
      valuation.factor5a9 = out.factor5a9;
    if (c.native.regionalDanger) {
      valuation.factor589 = type.routeCostFactor;
      valuation.factor5ad = out.factor5ad;
    }
    model::updateCreatureValue(tempActor, tempExec, valuation);
    out.combatValue = tempExec.combatValue;
  }
  return out;
}
model::OwnerTask6FeatureWorld buildNativeTaskFeatureWorld(
    const Continuation &c, const NativeCreatureProfile &p,
    unsigned observerOwner) {
  model::OwnerTask6FeatureWorld world;
  world.manaRate = 1;
  world.manaPeriod = 30;
  for (std::size_t i = 0; i < model::ownerTask6SpellCount; ++i)
    world.spells[i].weights = p.spellAiWeights[i];
  if (!c.native.wizards)
    return world;
  const auto &ws = *c.native.wizards;
  world.manaRate = ws.economy.originalRules ? int(ws.economy.manaRecovery)
                                            : int(ws.regenerationRate);
  world.manaPeriod = std::max(
      1, ws.economy.originalRules ? int(ws.economy.manaRecoveryDelay + 1u)
                                  : int(ws.regenerationPeriod));
  for (const auto &ctrl : ws.controllers) {
    if (ctrl.actor >= c.world.creatures.size())
      continue;
    const auto &w = c.world.creatures[ctrl.actor].ai;
    if (w.owner < 0 || w.owner >= 8)
      continue;
    const bool alive = w.active && w.health != 0u;
    world.producers.push_back(
        {unsigned(w.owner), w.active, alive, alive && ctrl.producing});
  }
  for (const auto &pt : ws.strategic.powerPoints) {
    if (world.points.size() >= 15u)
      break;
    int holderOwner = -1;
    bool contested = false;
    bool seenByObserver = false;
    for (const auto &a : c.world.creatures) {
      if (!a.ai.active || !a.ai.health || a.ai.owner < 0 || a.ai.owner >= 8)
        continue;
      if (a.ai.position.x == pt.x && a.ai.position.y == pt.y &&
          std::abs(a.ai.position.z - pt.z) <= 1) {
        if (holderOwner < 0)
          holderOwner = a.ai.owner;
        else if (holderOwner != a.ai.owner)
          contested = true;
        if (observerOwner < 8u &&
            (a.ai.owner == int(observerOwner) || a.ai.visible[observerOwner]))
          seenByObserver = true;
      }
    }
    const int pointOwner = contested ? -1 : holderOwner;
    if (pointOwner >= 0 && pointOwner < 8) {
      world.producers.push_back({unsigned(pointOwner), true, true, true});
    }
    world.points.push_back({pointOwner, seenByObserver});
  }
  const std::size_t spellCount =
      std::min<std::size_t>(model::ownerTask6SpellCount, ws.admission.spells.size());
  for (std::size_t i = 0; i < spellCount; ++i)
    world.spells[i].cost = ws.admission.spells[i].cost;
  return world;
}
model::OwnerTask6ResourceActor buildNativeTaskResourceActor(
    const Continuation &c, unsigned slot, unsigned observerOwner) {
  model::OwnerTask6ResourceActor out;
  const auto &a = c.world.creatures.at(slot);
  out.mana.kind = a.ai.kind;
  out.mana.owner =
      (a.ai.owner >= 0 && a.ai.owner < 8) ? unsigned(a.ai.owner) : 0u;
  out.mana.inventory = a.inventory;
  out.health = int(a.ai.health);
  out.maximumHealth = int(a.ai.maximumHealth);
  out.castingBlocked = (a.block7c != 0u);
  if (!c.native.wizards)
    return out;
  const auto &ws = *c.native.wizards;
  if (slot < ws.admission.resource.size()) {
    out.mana.value = ws.admission.resource[slot];
    out.observedMana = ws.admission.resource[slot];
  }
  for (const auto &ctrl : ws.controllers) {
    if (ctrl.actor != slot)
      continue;
    out.mana.maximum = ctrl.maximumMana;
    if (out.mana.owner == observerOwner) {
      out.knownSpells = ctrl.learned;
    } else if (observerOwner < 8u) {
      const std::size_t n = std::min<std::size_t>(
          model::ownerTask6SpellCount, ws.admission.spells.size());
      for (std::size_t i = 0; i < n; ++i) {
        out.knownSpells[i] =
            ws.admission.spells[i].observed[observerOwner][out.mana.owner] != 0u;
      }
    }
    break;
  }
  return out;
}
int campaignTaskLifetime(unsigned kind,
                         const std::vector<std::int32_t> &tailFeatures) {
  int travel = 0;
  if (kind == 7u) {
    if (tailFeatures.size() > 1u)
      travel = std::max(0, tailFeatures[1]);
  } else if (kind == 8u || kind == 13u || kind == 14u) {
    if (tailFeatures.size() > 2u)
      travel = std::max(0, tailFeatures[2]);
  } else if (!tailFeatures.empty()) {
    travel = std::max(0, tailFeatures[0]);
  }
  int lifetime = travel + 200;
  switch (kind) {
  case 7u:
    // Exact 0x0043390E: travelMax + 100.0f.
    lifetime = travel + 100;
    break;
  case 8u:
    lifetime = std::max(travel, 400);
    break;
  case 10u:
    // Exact 0x00438828: travel + 100.0f.
    lifetime = travel + 100;
    break;
  case 9u:
  case 11u:
  case 13u:
    lifetime = travel + 50;
    break;
  case 12u:
    lifetime = travel + 20;
    break;
  case 14u:
    lifetime = travel + 600;
    break;
  default:
    break;
  }
  return std::clamp(lifetime, 0, std::numeric_limits<int>::max() - 1);
}
} // namespace
NativeCampaignTailMetrics probeNativeCampaignTailMetrics(
    const Continuation &c, const NativeCreatureProfile &p, unsigned owner,
    const std::vector<unsigned> &members, model::Cell destination,
    bool dangerPenalty, int expansionCap) {
  NativeCampaignTailMetrics out;
  if (members.empty())
    return out;
  std::vector<unsigned> activeMembers;
  activeMembers.reserve(members.size());
  for (unsigned slot : members) {
    if (slot < c.world.creatures.size() && c.world.creatures[slot].ai.active &&
        c.world.creatures[slot].ai.health != 0u) {
      activeMembers.push_back(slot);
    }
  }
  if (activeMembers.empty())
    return out;

  const auto &lead = c.world.creatures.at(activeMembers.front());
  const int leadSpeed = campaignMemberSpeed(c, p, lead.ai.slot);
  const int chebCost =
      model::regionHeuristic(lead.ai.position, destination, c.world.dimensions);
  const int fallbackTravel =
      model::ownerTaskTravelTime(std::max(0, chebCost), leadSpeed);

  int probedCount = 0;
  int reachedCount = 0;
  int maxTravel = 0;
  std::int64_t dangerSum = 0;
  std::int64_t startRiskSum = 0;
  int maxPathRisk = 0;
  bool anyExhaustedUnreachable = false;

  for (unsigned slot : activeMembers) {
    const auto probe = probeMemberRegionalPath(c, p, slot, destination,
                                               dangerPenalty, expansionCap);
    if (!probe.usedGraph)
      continue;
    ++probedCount;
    if (probe.exhausted) {
      anyExhaustedUnreachable = true;
      break;
    }
    if (probe.reached)
      ++reachedCount;
    maxTravel = std::max(maxTravel, probe.travel);
    dangerSum += probe.pathDanger;
    startRiskSum += probe.startRisk;
    maxPathRisk = std::max(maxPathRisk, probe.maxPathRisk);
  }

  if (anyExhaustedUnreachable) {
    out.reachable = false;
    out.usedRegionalProbe = false;
    out.travel = fallbackTravel;
  } else if (probedCount > 0) {
    out.reachable = true;
    out.usedRegionalProbe = (reachedCount == probedCount);
    out.travel = maxTravel;
    out.destDanger = int(dangerSum / probedCount);
    out.startRisk = int(startRiskSum / probedCount);
    out.maxPathRisk = maxPathRisk;
  } else {
    out.reachable = true;
    out.usedRegionalProbe = false;
    out.travel = fallbackTravel;
    if (c.native.regionalDanger && !c.native.regions.empty()) {
      const int destReg = nearestRegionForCell(c, destination);
      if (destReg >= 0 && unsigned(destReg) < c.native.regions.size()) {
        out.destDanger = model::regionDanger(
            lead, c.native.regions[unsigned(destReg)],
            c.native.regionalRiskPowers);
      }
      if (lead.region >= 0 && unsigned(lead.region) < c.native.regions.size()) {
        out.startRisk = model::regionDanger(
            lead, c.native.regions[unsigned(lead.region)],
            c.native.regionalRiskPowers);
      }
      out.maxPathRisk = std::max(out.destDanger, out.startRisk);
    }
  }

  int nearestSq = 100;
  std::vector<model::Cell> nearEnemies;
  if (owner < 8u) {
    for (const auto &other : c.world.creatures) {
      if (!other.ai.active || !other.ai.health || other.ai.owner < 0 ||
          other.ai.owner >= 8 ||
          c.world.relation[owner][unsigned(other.ai.owner)] != 0 ||
          !other.ai.visible[owner])
        continue;
      const int dx = other.ai.position.x - destination.x;
      const int dy = other.ai.position.y - destination.y;
      const int dSq = dx * dx + dy * dy;
      if (dSq < nearestSq)
        nearestSq = dSq;
      if (dSq <= 196)
        nearEnemies.push_back(other.ai.position);
    }
  }
  out.nearestObsRadius = int(std::sqrt(double(nearestSq)));
  int maxSpreadSq = 0;
  for (std::size_t i = 0; i < nearEnemies.size(); ++i) {
    for (std::size_t j = i + 1; j < nearEnemies.size(); ++j) {
      const int dx = nearEnemies[i].x - nearEnemies[j].x;
      const int dy = nearEnemies[i].y - nearEnemies[j].y;
      maxSpreadSq = std::max(maxSpreadSq, dx * dx + dy * dy);
    }
  }
  out.obsRadius = int(std::sqrt(double(maxSpreadSq)));
  return out;
}
std::array<int, 67> buildNativeCampaignFeaturePrefix(
    const Continuation &c, const NativeCreatureProfile &p, unsigned owner,
    const std::vector<unsigned> &members, int lifetime,
    const std::vector<unsigned> &contextEnemySlots) {
  std::vector<model::OwnerPlannerActor> source;
  std::vector<model::OwnerTask6ResourceActor> sourceRes;
  source.reserve(members.size());
  sourceRes.reserve(members.size());
  for (unsigned slot : members) {
    if (slot < c.world.creatures.size() && c.world.creatures[slot].ai.active &&
        c.world.creatures[slot].ai.health != 0u) {
      source.push_back(campaignPlannerActor(c, p, slot));
      if (c.native.wizards && p.hasSpellAiWeights)
        sourceRes.push_back(buildNativeTaskResourceActor(c, slot, owner));
      if (source.size() >= 125u)
        break;
    }
  }
  std::array<int, 67> prefix{};
  if (source.empty())
    return prefix;
  std::vector<model::OwnerPlannerActor> enemy;
  std::vector<model::OwnerTask6ResourceActor> enemyRes;
  for (unsigned slot : contextEnemySlots) {
    if (slot < c.world.creatures.size() && c.world.creatures[slot].ai.active &&
        c.world.creatures[slot].ai.health != 0u) {
      enemy.push_back(campaignPlannerActor(c, p, slot));
      if (c.native.wizards && p.hasSpellAiWeights)
        enemyRes.push_back(buildNativeTaskResourceActor(c, slot, owner));
      if (enemy.size() >= 125u)
        break;
    }
  }
  if (c.native.wizards && p.hasSpellAiWeights) {
    const auto world = buildNativeTaskFeatureWorld(c, p, owner);
    std::vector<model::OwnerTask6FeatureActor> sourceFeat;
    sourceFeat.reserve(source.size());
    for (std::size_t i = 0; i < source.size(); ++i)
      sourceFeat.push_back({source[i], sourceRes[i]});
    std::vector<model::OwnerTask6FeatureActor> enemyFeat;
    enemyFeat.reserve(enemy.size());
    for (std::size_t i = 0; i < enemy.size(); ++i)
      enemyFeat.push_back({enemy[i], enemyRes[i]});
    const int clampedLife =
        std::clamp(lifetime, 0, std::numeric_limits<int>::max() - 1);
    return model::hostileTaskGroupFeaturePrefix(
        sourceFeat, enemyFeat, c.world.dimensions, clampedLife, world);
  }
  if (!enemy.empty()) {
    prefix = model::hostileTaskGroupFeatures(source, enemy, c.world.dimensions);
  } else {
    prefix = model::hostileTaskGroupFeatures(
        source, std::vector<model::OwnerPlannerActor>{source.front()},
        c.world.dimensions);
    for (unsigned i = 0; i < 67u; ++i) {
      if (model::hostileTaskFeatureIds[i] >= 59u)
        prefix[i] = 0;
    }
  }
  return prefix;
}
std::optional<float> scoreNativeCampaignTask(
    const Continuation &c, const NativeCreatureProfile &p, unsigned kind,
    unsigned owner, const std::vector<unsigned> &members,
    model::Cell destination, const std::vector<std::int32_t> &tailFeatures,
    int wzdPercent, const std::vector<unsigned> &contextEnemySlots) {
  auto it = p.brainModels.find(kind);
  // Shipped Brain.dat stores keys {6, 8, 9, 11, 12, 13, 14}; Kind 7 (CautiousAttack)
  // shares the exact 72-feature schema (67 prefix + 5 tail) of Kind 6, and Kind 10
  // (EvadeDetection) shares the 71-feature movement/danger tail schema of Kind 12.
  if (it == p.brainModels.end() && kind == 7u)
    it = p.brainModels.find(6u);
  if (it == p.brainModels.end() && kind == 10u)
    it = p.brainModels.find(12u);
  if (it == p.brainModels.end())
    return std::nullopt;
  const auto &model = it->second;
  if (model.layers.size() < 3u || 67u + tailFeatures.size() != model.dimension)
    return std::nullopt;
  bool anyActiveMember = false;
  for (unsigned slot : members) {
    if (slot < c.world.creatures.size() && c.world.creatures[slot].ai.active &&
        c.world.creatures[slot].ai.health != 0u) {
      anyActiveMember = true;
      break;
    }
  }
  if (!anyActiveMember)
    return std::nullopt;
  std::vector<unsigned> enemySlots = contextEnemySlots;
  if (enemySlots.empty() && owner < 8u) {
    for (const auto &other : c.world.creatures) {
      if (!other.ai.active || !other.ai.health || other.ai.owner < 0 ||
          other.ai.owner >= 8 ||
          c.world.relation[owner][unsigned(other.ai.owner)] != 0 ||
          !other.ai.visible[owner])
        continue;
      if (chebyshevDistance(other.ai.position, destination) <= 14u) {
        enemySlots.push_back(other.ai.slot);
        if (enemySlots.size() >= 16u)
          break;
      }
    }
  }
  const int lifetime = campaignTaskLifetime(kind, tailFeatures);
  const auto prefix = buildNativeCampaignFeaturePrefix(
      c, p, owner, members, lifetime, enemySlots);
  std::vector<std::int32_t> features;
  features.reserve(model.dimension);
  features.insert(features.end(), prefix.begin(), prefix.end());
  features.insert(features.end(), tailFeatures.begin(), tailFeatures.end());
  const auto probs = model::inferOwnerTask(model, features);
  std::array<float, 3> effective{probs[0], probs[1], probs[2]};
  // Fallback prior smoothing only when spells.cfg AI_* weights were not loaded.
  if (!p.hasSpellAiWeights && (kind == 9u || kind == 13u) &&
      effective[0] > 0.90f && effective[2] < 0.05f) {
    const float obsSum = model.layers[0].observations +
                         model.layers[1].observations +
                         model.layers[2].observations;
    if (obsSum > 0.0f) {
      for (std::size_t i = 0; i < 3u; ++i) {
        const float prior = model.layers[i].observations / obsSum;
        effective[i] = 0.5f * effective[i] + 0.5f * prior;
      }
    }
  }
  return model::ownerTaskValue(effective, {1.0f, 0.0f, 1.0f},
                               std::clamp(wzdPercent, 0, 10000));
}
void validateNativeOwnerGroupPlanner(const Continuation &c,
                                     const NativeOwnerPlanner *value) {
  const auto &s = value ? *value : *c.native.ownerPlanner;
  if (!s.grouped)
    return;
  const auto &g = *s.grouped;
  need(s.selection.reset || s.selection.evaluator != 1 ||
           !g.groups.nodes.empty() ||
           (g.replanning && g.replanning->prepared && !g.replanning->eligible),
       "group planner unprepared hostile evaluator");
  if (g.replanning) {
    const auto &r = *g.replanning;
    if (r.eventInputs) {
      const auto &roots = c.actions.segments.at(s.actor).contributionRoots;
      need(!roots[0] && !roots[1],
           "event planner has duplicate contribution roots");
      const auto &in = c.native.regionalDanger->inputs;
      const int commander = in.commander.at(s.owner);
      need(commander < 0 ||
               c.world.creatures.at(unsigned(commander)).ai.owner ==
                   int(s.owner),
           "event planner commander owner differs");
      for (auto point : in.observationPoints)
        need(point.x >= 0 && point.x < c.world.dimensions.x && point.y >= 0 &&
                 point.y < c.world.dimensions.y && point.z >= 0 &&
                 point.z < c.world.dimensions.z,
             "event planner special cell domain");
    }
    model::validateOwnerReplacementPolicy(r.policy);
    need(r.admission.brain <= 1 && r.candidateDuration >= 0 &&
             r.bestDuration >= 0,
         "group planner replanning domain");
    need(!r.eligible || r.prepared, "group planner admission phase");
    need(r.previous.has_value() == (g.active.has_value() || g.fallbackActive),
         "group planner previous task identity");
    if (r.previous) {
      model::validateOwnerPreviousTask(*r.previous);
      need(unsigned(r.previous->started) <= c.native.tick,
           "group planner task from future");
    }
  }
  need(!g.fallbackActive ||
           (c.native.ownerSources && c.native.ownerSources->driver &&
            !g.active && s.activeSerial),
       "fallback task driver identity");
  if (g.scheduler) {
    need(g.replanning.has_value(), "scheduled planner requires replanning");
    model::validateOwnerTaskScheduler(*g.scheduler, s.activeSerial);
  }
  model::validateOwnerMemoryGroups(g.groups, c.world.dimensions);
  need(g.cursor <= (g.groups.nodes.empty()
                        ? 0
                        : g.groups.nodes[0].children.size()) &&
           g.excessPercent >= 0 && g.excessPercent <= 10000 &&
           g.probe.remaining >= 0 && g.probe.remaining <= 20 &&
           unsigned(g.probe.result) <=
               unsigned(model::OwnerTaskProbeResult::reached),
       "group planner continuation");
  need(g.memberCursor < nativeOwnerSourceActors(s).size() &&
           g.paths.travel >= 0 && g.paths.auxiliary >= 0 &&
           g.paths.auxiliary <= 8000000 && g.paths.danger >= 0 &&
           g.paths.danger <= 8000000 && g.paths.risk >= 0 &&
           g.paths.risk <= 1000000 &&
           (g.perMember ||
            (!g.memberCursor && !g.paths.travel && !g.paths.auxiliary &&
             !g.paths.danger && !g.paths.risk)),
       "group member path continuation");
  need(g.observations.size() <= 125, "group planner snapshot bound");
  std::set<int> snapshots;
  for (const auto &r : g.observations) {
    const auto position = r.memory.actor.position;
    need(position.x >= 0 && position.x < c.world.dimensions.x &&
             position.y >= 0 && position.y < c.world.dimensions.y &&
             position.z >= 0 && position.z < c.world.dimensions.z,
         "group planner observation position");
    need(r.memory.actor.owner >= 0 && r.memory.actor.owner < 8 &&
             r.memory.actor.slot >= 0 &&
             unsigned(r.memory.actor.slot) < c.world.creatures.size() &&
             r.memory.actor.region >= -1 &&
             (r.memory.actor.region < 0 ||
              unsigned(r.memory.actor.region) < c.native.regions.size()),
         "group planner observation reference");
    need(r.memory.key >= 0 && snapshots.insert(r.memory.key).second &&
             r.planning.has_value() &&
             r.planning->position == r.memory.actor.position,
         "group planner snapshot identity");
    model::validateOwnerPlannerActor(*r.planning);
  }
  const auto count = c.native.regions.size();
  auto region = [&](int id) { return id >= 0 && unsigned(id) < count; };
  for (const auto &n : g.groups.nodes)
    need(n.region == -1 || region(n.region), "group planner node region");
  need(g.from == -1 || region(g.from), "group planner origin");
  need(g.to == -1 || region(g.to), "group planner destination");
  const auto &p = g.probe.search;
  if (!p.initialized)
    need(p.dirty && p.records.empty() && p.open.empty() && g.probe.path.empty(),
         "group planner empty search state");
  need(p.open.size() <= 4096 && p.records.size() <= 4096 &&
           g.probe.path.size() <= 4096,
       "group planner search bounds");
  if (p.initialized)
    need(region(p.start) && region(p.destination) && region(p.best) &&
             p.start == g.from && p.destination == g.to,
         "group planner search identity");
  std::set<int> records;
  for (const auto &r : p.records)
    need(region(r.node) && (r.predecessor == -1 || region(r.predecessor)) &&
             records.insert(r.node).second,
         "group planner search records");
  for (auto r : p.open)
    need(records.count(r.node), "group planner search queue");
  std::set<int> path;
  for (auto id : g.probe.path)
    need(region(id) && records.count(id) && path.insert(id).second,
         "group planner search path");
  if (p.initialized)
    need(records.count(p.start) && records.count(p.best),
         "group planner search roots");
  for (const auto *task : {&g.candidate, &g.best, &g.active})
    if (*task) {
      model::validateOwnerMemoryGroups((*task)->groups, c.world.dimensions);
      need((*task)->root > 0 && (*task)->root < (*task)->groups.nodes.size() &&
               (*task)->groups.nodes[(*task)->root].memoryKey < 0 &&
               (*task)->risk >= 0 && (*task)->risk <= 1000000,
           "group planner task identity");
      for (const auto &n : (*task)->groups.nodes)
        need(n.region == -1 || region(n.region), "group planner task region");
    }
  need(g.active.has_value() == s.active.has_value(),
       "group planner active identity");
  need(s.candidateReady == g.candidate.has_value(),
       "group planner candidate identity");
}
void updateNativeOwnerGroupPlanner(Continuation &c,
                                   const NativeCreatureProfile &p,
                                   model::OwnedCreatureCommands &commands,
                                   NativeOwnerProposalEvaluation *proposal,
                                   bool executeOnly,
                                   NativeOwnerTaskVisit *visit) {
  auto &primary = *c.native.ownerPlanner;
  auto &s = visit && visit->summon ? *visit->summon : primary;
  auto &g = *s.grouped;
  auto &actor = c.world.creatures.at(s.actor);
  const int tick = int(c.native.tick);
  NativeCreatureGeometry geometry(c, p);
  auto *replanning = g.replanning ? &*g.replanning : nullptr;
  updateNativeOwnerTaskInputs(c, s);
  const bool originalFallback =
      c.native.ownerSources && c.native.ownerSources->driver.has_value();
  auto execute = [&](int &budget) {
    if (g.fallbackActive)
      return model::executeOwnerFallback();
    if (g.active && (g.scheduler || !replanning ||
                     (!replanning->previous->completed &&
                      tick < replanning->previous->expires))) {
      const auto members = nativeOwnerSourceActors(s);
      if (hasActiveStrategicOrderForMembers(c, members))
        return false;
      for (auto slot : members)
        if (!c.world.creatures.at(slot).ai.active ||
            !c.world.creatures.at(slot).ai.health ||
            c.world.creatures.at(slot).ai.owner != int(s.owner))
          return false;
      std::vector<int> raw, net, threat;
      for (auto slot : members) {
        const auto &member = c.world.creatures.at(slot);
        int r = 0, n = 0;
        if (member.region >= 0) {
          const auto &region = c.native.regions.at(unsigned(member.region));
          r = model::regionDanger(member, region, c.native.regionalRiskPowers);
          n = model::regionDanger(member, region, c.native.regionalRiskPowers,
                                  true);
        }
        raw.push_back(r);
        net.push_back(n);
      }
      for (const auto &e : c.execution)
        threat.push_back(e.combatValue[5]);
      const bool verify = visit && visit->verifier && bool(*visit->verifier);
      const auto before = verify
                              ? std::optional<model::OwnerGroupTask>(*g.active)
                              : std::nullopt;
      const int initialBudget = budget;
      const bool hasRanged = std::any_of(
          c.world.creatures.begin(), c.world.creatures.end(),
          [](const auto &cr) { return cr.ai.ranged != 0; });
      std::optional<model::AutonomousWorld> groupWorld;
      if (hasRanged) {
        groupWorld = c.world;
        for (auto &cr : groupWorld->creatures)
          cr.ai.ranged = 0;
      }
      const auto &evalWorld = groupWorld ? *groupWorld : c.world;
      const auto out = model::executeOwnerSourceGroupTask(
          *g.active, *c.native.ownerKnowledge, tick, s.owner, members, evalWorld,
          raw, net, g.excessPercent, threat, budget, c.native.wizards.has_value());
      if (verify)
        (*visit->verifier)({*before, *g.active, *c.native.ownerKnowledge,
                            c.world, members, raw, net, threat, tick, s.owner,
                            g.excessPercent, initialBudget, budget, out});
      for (unsigned i = 0; i < members.size(); ++i) {
        const auto slot = members[i];
        auto &member = c.world.creatures.at(slot);
        const auto &order = out.orders[i];
        if (member.ai.action == 8)
          continue;
        if (order.stop) {
          auto stop = member.ai.position;
          if (member.ai.motion) {
            const auto &route = c.actions.segments.at(slot);
            need(route.cursor < route.count, "group task stop endpoint");
            stop = route.route.at(route.cursor).position;
          }
          if (member.ai.behavior != 2 || !(member.destination == stop)) {
            c.execution[slot].commandMode = 0;
            commands.move(member, stop);
          }
        } else if (order.kind == model::OwnerHostileOrderKind::target)
          commands.target(member, order.target);
        else if (order.kind == model::OwnerHostileOrderKind::move &&
                 (member.ai.behavior != 2 ||
                  !(member.destination == order.position))) {
          c.execution[slot].commandMode = 0;
          commands.move(member, order.position);
        }
      }
      if (!out.continuing) {
        if (replanning && !g.scheduler)
          replanning->previous->completed = true;
        else if (!g.scheduler) {
          g.active.reset();
          s.active.reset();
          s.activeSerial = 0;
        }
      } else {
        s.active->position = g.active->groups.nodes[g.active->root].position;
        if (!replanning)
          return true;
      }
      return out.continuing;
    }
    return false;
  };
  auto plan = [&](int &budget) {
    if (!actor.ai.active || !actor.ai.health || actor.ai.owner != int(s.owner))
      return;
    if (executeOnly)
      return;
    if (s.selection.reset && !proposal) {
      s.selection.value = -2;
      s.selection.ties = 0;
      s.selection.selected = -1;
      g.best.reset();
    }
    const bool mixed = c.native.wizards && c.native.wizards->mixed;
    std::vector<NativeStrategicCandidate> strategicCands;
    std::size_t strategicCursor = 0;
    std::optional<NativeStrategicCandidate> strategicLast;
    auto prepare = [&](unsigned evaluator) {
      if (evaluator == MixedCure && proposal && proposal->strategic &&
          proposal->strategic->evaluateCandidates) {
        strategicCands = proposal->strategic->evaluateCandidates(
            s.owner, nativeOwnerSourceActors(s), proposal->root);
        strategicCursor = 0;
        strategicLast.reset();
        return;
      }
      if (evaluator > MixedHostile)
        return;
      if (!evaluator) {
        s.fallbackEmitted = false;
        return;
      }
      s.hostileEmitted = false;
      s.candidateReady = false;
      s.candidate = {};
      s.features.clear();
      g.groups = {};
      g.observations = c.native.ownerKnowledge->records[s.owner];
      g.cursor = 0;
      g.probe = {};
      g.memberCursor = 0;
      g.paths.travel = g.paths.auxiliary = g.paths.danger = g.paths.risk = 0;
      g.from = g.to = -1;
      g.candidate.reset();
      if (replanning) {
        replanning->prepared = true;
        const bool hostileBlocked =
            (proposal && proposal->strategic &&
             proposal->strategic->blocksHostileKind6)
                ? proposal->strategic->blocksHostileKind6(
                      s.owner, nativeOwnerSourceActors(s))
                : hasActiveStrategicOrderForMembers(c,
                                                    nativeOwnerSourceActors(s));
        replanning->eligible =
            model::admitOwnerTask6(replanning->admission) && !hostileBlocked;
        if (!replanning->eligible)
          return;
      }
      model::OwnerMemoryGroupServices lower;
      const reconstruction::CreatureMovementParameters shape{4, 1, 1, 3,
                                                             0, 0, 0};
      lower.regional = [&](int a, int b, int &middle) {
        return model::regionalDangerCenter(c.native.regions, a, b, shape,
                                           c.world.dimensions, middle);
      };
      lower.line = [&](auto a, auto b) { return line(geometry, a, b, shape); };
      model::buildOwnerMemoryGroups(g.groups, *c.native.ownerKnowledge, s.owner,
                                    tick, true, c.world.dimensions,
                                    c.world.relation, lower);
      // 40eff0 kind6 deadline. World/cache epoch production remains a native
      //  policy even with the recovered ordinary count-mode caller enabled.
      const int duration = 20 + 2 * int(nativeOwnerSourceActors(s).size());
      need(tick <= std::numeric_limits<int>::max() - duration,
           "group planner deadline overflow");
      if (!replanning)
        (void)model::nextRandom(s.random);
      g.deadline = tick + duration;
    };
    auto next = [&](unsigned evaluator, int &budget) -> std::optional<float> {
      if (evaluator == MixedCure) {
        if (!proposal || !proposal->strategic ||
            !proposal->strategic->evaluateCandidates)
          return {};
        if (strategicCursor < strategicCands.size()) {
          strategicLast = strategicCands[strategicCursor++];
          return std::clamp(strategicLast->score, -1.0f, 1.0f);
        }
        if (!strategicCands.empty() && budget > 1)
          --budget;
        return {};
      }
      if (evaluator > MixedHostile)
        return {};
      if (!evaluator) {
        if (originalFallback) {
          model::OwnerFallbackCandidate candidate{true, s.fallbackEmitted};
          const auto value = model::nextOwnerFallback(candidate);
          s.fallbackEmitted = candidate.emitted;
          return value;
        }
        if (s.fallbackEmitted || budget < 1)
          return {};
        s.fallbackEmitted = true;
        --budget;
        return -1.f;
      }
      if (replanning && !replanning->eligible)
        return {};
      auto &roots = g.groups.nodes[0].children;
      while (g.cursor < roots.size() && tick <= g.deadline) {
        const auto root = roots[g.cursor];
        const auto &node = g.groups.nodes[root];
        const auto members = g.perMember ? nativeOwnerSourceActors(s)
                                         : std::vector<unsigned>{s.actor};
        need(g.memberCursor < members.size(), "member probe cursor");
        const auto memberSlot = members[g.memberCursor];
        const auto &member = c.world.creatures.at(memberSlot);
        if (member.region < 0 || node.region < 0) {
          ++g.cursor;
          g.memberCursor = 0;
          g.paths.travel = g.paths.auxiliary = g.paths.danger = g.paths.risk =
              0;
          g.probe = {};
          g.from = g.to = -1;
          continue;
        }
        // Native admission: restart a probe when its friendly origin changes.
        // The original task assumes its search inputs remain stable.
        if (g.from != member.region || g.to != node.region) {
          g.probe = {};
          g.from = member.region;
          g.to = node.region;
        }
        auto services = nativeRegionalServices(c, p, geometry, member);
        model::RegionalQuery query{reconstruction::creature_movement_parameters(
                                       geometry.actor(memberSlot)),
                                   true, false, false};
        const auto result = model::advanceOwnerTaskProbe(
            g.probe, c.native.regions, g.from, g.to, query, c.world.dimensions,
            budget, services);
        if (result == model::OwnerTaskProbeResult::pending)
          return {};
        if (result == model::OwnerTaskProbeResult::failed) {
          ++g.cursor;
          g.memberCursor = 0;
          g.paths.travel = g.paths.auxiliary = g.paths.danger = g.paths.risk =
              0;
          g.probe = {};
          g.from = g.to = -1;
          continue;
        }
        const auto at = std::find_if(
            g.probe.search.records.begin(), g.probe.search.records.end(),
            [&](const auto &v) { return v.node == g.to; });
        need(at != g.probe.search.records.end(), "group probe result missing");
        const auto payload = reconstruction::neighbor_movement(at->movement);
        int risk = 0;
        for (auto id : g.probe.path)
          risk = std::max(risk, services.danger(id));
        model::addOwnerTaskPath(g.paths, payload.accumulated_cost,
                                nativeOwnerPlannerActor(c, p, memberSlot).speed,
                                payload.unknown_18, services.danger(g.to),
                                risk);
        g.probe = {};
        g.from = g.to = -1;
        if (++g.memberCursor < members.size())
          continue;
        ++g.cursor;
        std::vector<model::OwnerPlannerActor> enemy;
        std::vector<unsigned> enemySlots;
        for (int key : model::ownerGroupKeys(g.groups, root)) {
          const auto &rows = g.observations;
          auto r = std::find_if(rows.begin(), rows.end(), [&](const auto &v) {
            return v.memory.key == key;
          });
          if (r == rows.end() || !r->planning) {
            enemy.clear();
            enemySlots.clear();
            break;
          }
          auto snapshot = *r->planning;
          if (r->memory.actor.region >= 0) {
            model::AutonomousCreature remembered;
            remembered.ai.owner = r->memory.actor.owner;
            remembered.ai.physical = snapshot.physical;
            remembered.ai.bravery = snapshot.bravery;
            remembered.flag104 = snapshot.flag104;
            snapshot.danger = model::regionDanger(
                remembered,
                c.native.regions.at(unsigned(r->memory.actor.region)),
                c.native.regionalRiskPowers);
          } else
            snapshot.danger = 0;
          enemy.push_back(snapshot);
          enemySlots.push_back(unsigned(r->memory.actor.slot));
        }
        if (enemy.empty()) {
          g.memberCursor = 0;
          g.paths.travel = g.paths.auxiliary = g.paths.danger = g.paths.risk =
              0;
          g.probe = {};
          g.from = g.to = -1;
          continue;
        }
        const auto sourceSlots = nativeOwnerSourceActors(s);
        std::vector<model::OwnerPlannerActor> source;
        source.reserve(sourceSlots.size());
        for (auto slot : sourceSlots)
          source.push_back(nativeOwnerPlannerActor(c, p, slot));
        if (replanning)
          replanning->candidateDuration =
              model::ownerTask6Duration(s.random, g.paths.travel);
        std::array<int, 67> prefix{};
        if (c.native.wizards && p.hasSpellAiWeights &&
            source.size() <= 125u && enemy.size() <= 125u) {
          const int lifetime = std::clamp(
              replanning ? replanning->candidateDuration
                         : (200 + g.paths.travel),
              0, std::numeric_limits<int>::max() - 1);
          const auto world = buildNativeTaskFeatureWorld(c, p, s.owner);
          std::vector<model::OwnerTask6ResourceActor> sourceRes;
          sourceRes.reserve(sourceSlots.size());
          for (auto slot : sourceSlots)
            sourceRes.push_back(buildNativeTaskResourceActor(c, slot, s.owner));
          std::vector<model::OwnerTask6FeatureActor> sourceFeat;
          sourceFeat.reserve(source.size());
          for (std::size_t i = 0; i < source.size(); ++i)
            sourceFeat.push_back({source[i], sourceRes[i]});
          std::vector<model::OwnerTask6ResourceActor> enemyRes;
          enemyRes.reserve(enemySlots.size());
          for (auto slot : enemySlots)
            enemyRes.push_back(buildNativeTaskResourceActor(c, slot, s.owner));
          std::vector<model::OwnerTask6FeatureActor> enemyFeat;
          enemyFeat.reserve(enemy.size());
          for (std::size_t i = 0; i < enemy.size(); ++i)
            enemyFeat.push_back({enemy[i], enemyRes[i]});
          prefix = model::hostileTaskGroupFeaturePrefix(
              sourceFeat, enemyFeat, c.world.dimensions, lifetime, world);
        } else {
          prefix =
              model::hostileTaskGroupFeatures(source, enemy, c.world.dimensions);
        }
        s.features.assign(prefix.begin(), prefix.end());
        const int destination = node.region;
        const auto &dest = c.native.regions.at(unsigned(destination));
        const bool covered =
            !dest.parameter &&
            !line(geometry,
                  {dest.position.x, dest.position.y, c.world.dimensions.z - 1},
                  dest.position, {1, 1, 1, 0, 0, 0, 0});
        s.features.insert(
            s.features.end(),
            {int(std::sqrt(static_cast<long double>(node.uncertaintySquared))),
             g.paths.travel, g.paths.auxiliary / int(members.size()),
             g.paths.danger / int(members.size()), int(covered)});
        const auto inference = model::inferOwnerTask(primary.model, s.features);
        s.candidateScore = model::ownerTaskValue(
            {{inference[0], inference[1], inference[2]}}, s.weights, s.percent);
        if (!(proposal && proposal->strategic &&
              proposal->strategic->evaluateCandidates)) {
          const float strategicFloor = competingStrategicFloor(
              c, p, s.owner, nativeOwnerSourceActors(s), node.position);
          if (strategicFloor >= s.candidateScore) {
            g.probe = {};
            g.from = g.to = -1;
            g.memberCursor = 0;
            g.paths.travel = g.paths.auxiliary = g.paths.danger = g.paths.risk = 0;
            continue;
          }
        }
        g.candidate = model::OwnerGroupTask{g.groups, root, g.paths.risk};
        s.candidate = {model::ownerGroupKeys(g.groups, root).front(),
                       node.position};
        s.candidateReady = true;
        g.probe = {};
        g.from = g.to = -1;
        g.memberCursor = 0;
        g.paths.travel = g.paths.auxiliary = g.paths.danger = g.paths.risk = 0;
        return s.candidateScore;
      }
      s.hostileEmitted = true;
      return {};
    };
    model::OwnerTaskSelectionServices services{
        mixed ? unsigned(MixedEvaluatorCount) : 2u,
        true,
        prepare,
        next,
        [&](unsigned i) {
          if (i == MixedHostile) {
            g.best = g.candidate;
            if (proposal && proposal->strategic &&
                proposal->strategic->bestCandidate)
              proposal->strategic->bestCandidate->reset();
            if (replanning)
              replanning->bestDuration = replanning->candidateDuration;
          } else if (i == MixedCure && proposal && proposal->strategic) {
            g.best.reset();
            if (proposal->strategic->bestCandidate)
              *proposal->strategic->bestCandidate = strategicLast;
            if (replanning && strategicLast)
              replanning->bestDuration = std::max(1, strategicLast->duration);
          } else {
            g.best.reset();
            if (proposal && proposal->strategic &&
                proposal->strategic->bestCandidate)
              proposal->strategic->bestCandidate->reset();
            if (originalFallback && replanning)
              replanning->bestDuration = model::ownerFallbackDuration();
          }
        },
        []() {}};
    if (proposal) {
      services.root = proposal->root;
      proposal->changed = model::advanceOwnerTaskReplanning(
          s.selection, budget, s.random, services, proposal->old, tick,
          replanning->policy, proposal->bias, true, proposal->rejectOne);
      return;
    }
    model::advanceOwnerTaskSelection(s.selection, budget, s.random, services);
    if (replanning && s.selection.reset && s.selection.selected == 0 &&
        model::replaceOwnerTask(s.selection.value,
                                replanning->previous ? &*replanning->previous
                                                     : nullptr,
                                tick, replanning->policy)) {
      g.active.reset();
      s.active.reset();
      s.activeSerial = 0;
      replanning->previous.reset();
      if (g.scheduler) {
        g.scheduler->pendingExecution = 0;
        g.scheduler->executionComplete = false;
      }
    }
    if (s.selection.reset && s.selection.selected == 1) {
      auto *passiveStrat =
          findActiveStrategicOrderForMembers(c, nativeOwnerSourceActors(s));
      bool stratAdmitsReplacement = true;
      if (passiveStrat) {
        if (passiveStrat->kind == 8u || passiveStrat->kind == 12u ||
            passiveStrat->kind == 13u || passiveStrat->kind == 14u) {
          stratAdmitsReplacement = false;
        } else {
          model::OwnerPreviousTask stratPrev;
          stratPrev.started = int(passiveStrat->started);
          stratPrev.expires =
              std::max(int(passiveStrat->started) + 1, int(passiveStrat->expires));
          stratPrev.value = std::clamp(passiveStrat->score, -1.0f, 1.0f);
          stratPrev.completed = passiveStrat->complete;
          const model::OwnerReplacementPolicy pol =
              replanning ? replanning->policy : model::OwnerReplacementPolicy{};
          stratAdmitsReplacement = model::replaceOwnerTask(
              std::clamp(s.selection.value, -1.0f, 1.0f), &stratPrev,
              std::max(tick, stratPrev.started), pol);
        }
      }
      if (stratAdmitsReplacement &&
          (!replanning ||
           model::replaceOwnerTask(s.selection.value,
                                   replanning->previous ? &*replanning->previous
                                                        : nullptr,
                                   tick, replanning->policy))) {
        need(g.best.has_value() &&
                 primary.nextSerial < std::numeric_limits<unsigned>::max(),
             "group planner selected task");
        if (passiveStrat)
          passiveStrat->complete = true;
        if (replanning) {
          const auto installed = model::installOwnerTask(
              primary.nextSerial, tick, replanning->bestDuration, s.selection.value,
              s.selection.weighted, replanning->policy);
          s.activeSerial = installed.serial;
          replanning->previous = installed.task;
        } else {
          s.activeSerial = primary.nextSerial++;
        }
        g.active = g.best;
        s.active = model::OwnerHostileTask{
            model::ownerGroupKeys(g.active->groups, g.active->root).front(),
            g.active->groups.nodes[g.active->root].position};
        if (g.scheduler) {
          g.scheduler->pendingExecution = 0;
          g.scheduler->executionComplete = false;
        }
      }
    }
  };
  if (proposal) {
    need(proposal->budget, "proposal budget missing");
    plan(*proposal->budget);
    return;
  }
  auto cleanup = [&] {
    if (replanning->previous &&
        model::retireOwnerTask(*replanning->previous,
                               g.scheduler->executionComplete, tick,
                               replanning->policy)) {
      g.active.reset();
      g.fallbackActive = false;
      s.active.reset();
      s.activeSerial = 0;
      replanning->previous.reset();
      g.scheduler->pendingExecution = 0;
      g.scheduler->executionComplete = false;
    }
  };
  if (visit) {
    if (visit->cleanup)
      cleanup();
    if (visit->plan) {
      need(visit->budget, "owner planning visit budget");
      plan(*visit->budget);
    }
    if (visit->execute) {
      need(visit->budget, "owner task visit budget");
      visit->continuing = execute(*visit->budget);
    }
    return;
  }
  if (g.scheduler) {
    // Authored native host allocation4, not a recovered World budget producer.
    // Only ordinary direct-root scheduling is admitted here. Pending queues for
    // specialized source controllers and multiple simultaneous tasks excluded.
    model::advanceOwnerTaskScheduler(
        *g.scheduler, tick, 4,
        {cleanup, plan,
         [&] {
           return model::OwnerScheduledTask{
               s.activeSerial,
               replanning->previous ? replanning->previous->expires : 0,
               actor.ai.active && actor.ai.health != 0};
         },
         execute});
  } else {
    int executionBudget = 8;
    const bool continuing = execute(executionBudget);
    if (continuing && !replanning)
      return;
    int planningBudget = 2;
    plan(planningBudget);
  }
}
} // namespace mnm::command_session
