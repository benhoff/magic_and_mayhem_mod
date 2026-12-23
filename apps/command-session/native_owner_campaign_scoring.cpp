#include "native_owner_group_planner_internal.hpp"
#include "../../reconstruction/creature-ai/owner_group_features.hpp"
#include "native_owner_sources.hpp"
#include "native_regional.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <queue>

namespace mnm::command_session {
namespace {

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

namespace group_planner_detail {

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

} // namespace group_planner_detail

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
        sourceRes.push_back(
            group_planner_detail::buildNativeTaskResourceActor(c, slot, owner));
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
        enemyRes.push_back(
            group_planner_detail::buildNativeTaskResourceActor(c, slot, owner));
      if (enemy.size() >= 125u)
        break;
    }
  }
  if (c.native.wizards && p.hasSpellAiWeights) {
    const auto world =
        group_planner_detail::buildNativeTaskFeatureWorld(c, p, owner);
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

} // namespace mnm::command_session
