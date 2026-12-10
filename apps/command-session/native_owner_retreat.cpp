#include "native_owner_retreat.hpp"
#include "native_regional.hpp"
#include "../../reconstruction/creature-ai/owner_campaign_general_queue.hpp"
#include "../../reconstruction/creature-ai/owner_group_features.hpp"
#include "../../reconstruction/creature-ai/owner_task_inputs.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace mnm::command_session {
namespace {
void need(bool value, const char *message) {
  if (!value)
    throw std::invalid_argument(message);
}

template<class Queue> void remove(Queue &queue, unsigned id) {
  queue.erase(std::remove(queue.begin(), queue.end(), id), queue.end());
}

bool contains(const std::vector<unsigned> &values, unsigned value) {
  return std::find(values.begin(), values.end(), value) != values.end();
}

std::vector<unsigned> retreatMembers(const Continuation &c,
                                     unsigned root, int mode = 3) {
  const auto &storage = c.native.ownerSources->storage;
  if (!contains(storage.manager.nodes, root))
    return {};
  return model::ownerSourceMembers(storage.sources.graph, root, mode);
}

std::vector<int> origins(const Continuation &c, const std::vector<unsigned> &members) {
  std::vector<int> result;
  for (auto id : members)
    result.push_back(c.world.creatures.at(id).region);
  return result;
}

std::optional<unsigned> commander(const Continuation &c, unsigned owner) {
  const auto &a = c.native.regionalDanger->inputs;
  const int slot = a.commander.at(owner);
  if (slot < 0 || !a.enabled[owner])
    return {};
  const auto &actor = c.world.creatures.at(unsigned(slot)).ai;
  return actor.active && actor.health ? std::optional<unsigned>(slot) : std::nullopt;
}

std::pair<int, int> outcomes(const Continuation &c, unsigned owner) {
  const auto &d = c.native.regionalDanger->state;
  return {d.dangerTotals.at(owner), d.deductionTotals.at(owner)};
}

bool distressed(const Continuation &c, unsigned slot) {
  const auto &a = c.world.creatures.at(slot);
  const auto [successes, attempts] = outcomes(c, unsigned(a.ai.owner));
  return model::ownerTaskDistressed(a.ai.kind, a.block7c != 0, a.ai.health,
                                   a.ai.maximumHealth, successes, attempts);
}

int danger(const Continuation &c, unsigned slot, int region) {
  if (region < 0)
    return 0;
  return std::max(0, model::regionDanger(c.world.creatures.at(slot),
            c.native.regions.at(unsigned(region)), c.native.regionalRiskPowers, true));
}

void retire(NativeOwnerSources &s) {
  auto &r = *s.retreat;
  if (!r.active)
    return;
  model::unbindOwnerSourceTask(s.storage, r.recipient);
  remove(s.driver->execution, r.active->serial);
  ++s.retirements;
  r.active.reset();
}

void clearGeneralVisit(NativeOwnerSources &s, unsigned root) {
  remove(s.storage.pending.general, root);
  if (s.driver->phase == MNM_OWNER_QUEUE_GENERAL && s.driver->current == root) {
    s.driver->phase = 0;
    s.driver->current.reset();
  }
}
} // namespace

void prepareNativeMixedRetreat(Continuation &c, model::BrainInferenceModel inference) {
  need(c.native.ownerSources && c.native.wizards && c.native.mixedSourceSplits &&
           !c.native.ownerSources->retreat && !c.native.tick,
       "retreat requires a fresh mixed source graph");
  auto staged = c;
  auto &s = *staged.native.ownerSources;
  const auto wizard = staged.native.wizards->controllers.front().actor;
  const auto ally = staged.native.ownerPlanner->actor;
  auto &storage = s.storage;
  const auto group = model::mergeOwnerSources(storage,
      storage.sources.roots.at(wizard)[0].value(), storage.sources.roots.at(ally)[0].value());
  need(group.retiredTasks.empty(), "retreat group was already assigned work");
  for (auto &row : s.planners)
    if (row.planner && row.planner->actor == ally)
      row.planner.reset();
  auto &r = s.retreat.emplace();
  r.root = group.root;
  r.wizard = wizard;
  r.recipient = unsigned(s.planners.size());
  s.planners.push_back({r.root, {}});
  r.model = std::move(inference);
  staged.native.regionalDanger->inputs.commander.at(
      unsigned(staged.world.creatures.at(wizard).ai.owner)) = int(wizard);
  validate(staged);
  c = std::move(staged);
}

void maintainNativeOwnerRetreat(Continuation &c) {
  auto &s = *c.native.ownerSources;
  if (!s.retreat)
    return;
  auto &r = *s.retreat;
  auto &storage = s.storage;
  const auto members = retreatMembers(c, r.root);
  if (!contains(members, r.wizard)) {
    retire(s);
    r.search.reset();
    clearGeneralVisit(s, r.root);
    if (contains(storage.manager.nodes, r.root))
      model::clearSourceChildren(storage.sources.graph, r.root);
    return;
  }
  if (r.active && (r.active->members != members || r.active->complete ||
                   int(c.native.tick) >= r.active->expires))
    retire(s);
  if (r.search && (r.search->scan.group.members != members ||
                   r.search->origins != origins(c, members))) {
    r.search.reset();
    clearGeneralVisit(s, r.root);
  }
  if (!r.search && !r.active && distressed(c, r.wizard))
    model::registerSourceRoot(c.world, storage.sources, storage.pending, r.root);
}

void planNativeOwnerRetreat(Continuation &c, const NativeCreatureProfile &profile,
                            int &budget) {
  auto &s = *c.native.ownerSources;
  auto &r = *s.retreat;
  auto &storage = s.storage;
  const auto members = retreatMembers(c, r.root);
  if (!contains(members, r.wizard))
    return;
  const unsigned owner = unsigned(c.world.creatures.at(r.wizard).ai.owner);
  std::vector<model::OwnerPlannerActor> threats;
  for (const auto &memory : c.native.ownerKnowledge->records.at(owner))
    if (memory.planning)
      threats.push_back(*memory.planning);
  if (threats.empty() || std::any_of(members.begin(), members.end(),
      [&](unsigned id) { return c.world.creatures.at(id).region < 0; })) {
    r.search.reset();
    return;
  }

  NativeCreatureGeometry geometry(c, profile);
  const int tick = int(c.native.tick);
  model::CampaignTaskSource source{r.root, 0, false, false, {}};
  model::CampaignGeneralQueue queue;
  queue.evaluators = {model::CampaignGeneralSlot{12, 12}};
  queue.storage.nextSerial = s.nextSerial;
  queue.firstSpecialized.assign(storage.pending.wizard.begin(), storage.pending.wizard.end());
  queue.secondSpecialized.assign(storage.pending.other.begin(), storage.pending.other.end());
  queue.pendingRoots.insert(storage.pendingRoots.begin(), storage.pendingRoots.end());
  queue.restart = !r.search;
  if (r.search)
    queue.phase = model::CampaignGeneralPhase::primaryNext;
  else
    r.search.emplace();
  auto &search = *r.search;
  auto &task = search.task;
  auto &scan = search.scan;
  model::CampaignGeneralServices lower;
  lower.traversalMode = 3;
  lower.members = [&](unsigned id, unsigned mode) { return retreatMembers(c, id, int(mode)); };
  lower.actor = [&](unsigned id) {
    const auto &a = c.world.creatures.at(id);
    return model::CampaignGeneralActor{unsigned(a.ai.owner), a.ai.kind, a.block7c != 0};
  };
  lower.commander = [&](unsigned id) { return commander(c, id); };
  lower.distressed = [&](unsigned id) { return distressed(c, id); };

  model::CampaignTaskPreparationServices prep;
  prep.weight = [](unsigned kind, unsigned) { return kind == 12 ? 100 : 0; };
  prep.allAssigned = [&](unsigned) { return true; };
  prep.offSpecialCells = [&](unsigned) {
    const auto &points = c.native.regionalDanger->inputs.observationPoints;
    const auto d = c.world.dimensions;
    return std::none_of(points.begin(), points.end(), [&](model::Cell p) {
      need(p.x >= 0 && p.x < d.x && p.y >= 0 && p.y < d.y && p.z >= 0 && p.z < d.z,
           "retreat special cell out of bounds");
      const auto occupant = c.native.cells.at((std::size_t(p.z) * d.y + p.y) * d.x + p.x).occupant;
      return occupant != 0xffff && contains(members, occupant - 1u);
    });
  };
  prep.singletonWizardReady = [&](unsigned) { return members.size() == 1; };
  prep.hasWizard = [&](unsigned) { return true; };
  prep.commander = lower.commander;
  prep.distressed = lower.distressed;
  // These logical tokens identify the owned root whose members supply features.
  prep.beginActors = prep.prefixContext = [](unsigned root) { return root; };
  prep.deadline = [](int now, unsigned, unsigned) {
    constexpr int limit = std::numeric_limits<int>::max();
    return now + std::min(96, limit - now);
  };
  model::CampaignRetreatPreparationServices retreatPrep;
  retreatPrep.otherEligibleOwner = [&](unsigned id) {
    for (unsigned other = 0; other < c.world.human.size(); ++other)
      if (other != id && commander(c, other))
        return true;
    return false;
  };
  retreatPrep.outcomes = [&](unsigned id) {
    return outcomes(c, unsigned(c.world.creatures.at(id).ai.owner));
  };
  retreatPrep.members = [&](unsigned) { return members; };
  retreatPrep.danger = [&](unsigned id) { return danger(c, id, c.world.creatures.at(id).region); };
  lower.prepare = [&](model::CampaignGeneralSlot, unsigned, unsigned taskOwner, int now, bool) {
    task.owner = taskOwner;
    task.source = r.root;
    search.origins = origins(c, members);
    model::prepareCampaignRetreatTask(task, source, now, prep, retreatPrep);
  };

  model::CampaignRetreatCandidateServices retreat;
  retreat.movement = [&](unsigned id) { return reconstruction::creature_movement_parameters(geometry.actor(id)); };
  retreat.region = [&](int id) -> const model::NavigationRegion & { return c.native.regions.at(unsigned(id)); };
  retreat.blocked = [&](unsigned, int region) {
    return !nativeRegionalServices(c, profile, geometry, c.world.creatures.at(r.wizard))
                .legal(retreat.region(region).position);
  };
  retreat.rankRisk = [&](unsigned id, int region) { return danger(c, id, region); };
  model::CampaignCandidateServices candidate;
  candidate.dimensions = c.world.dimensions;
  candidate.members = [&](unsigned) { return members; };
  candidate.actor = [&](unsigned id) {
    const auto &a = c.world.creatures.at(id);
    model::CampaignCandidateActor result;
    result.position = a.ai.position;
    result.region = a.region;
    return result;
  };
  candidate.distanceSquared = [&](model::Cell a, model::Cell b) {
    const auto d = c.world.dimensions;
    const int dx = std::abs(a.x - b.x), dy = std::abs(a.y - b.y), dz = a.z - b.z;
    const int x = std::min(dx, d.x - dx), y = std::min(dy, d.y - dy);
    return x * x + y * y + dz * dz;
  };
  candidate.search = [&](unsigned id, int from, int to, bool retreating, int left,
                         bool reset, model::RegionalSearchState &state) {
    auto services = nativeRegionalServices(c, profile, geometry, c.world.creatures.at(id));
    services.danger = [&](int region) { return danger(c, id, region); };
    std::array<int, 50> path;
    path.fill(-1);
    const model::RegionalQuery query{retreat.movement(id), true, retreating, false};
    model::CampaignCandidatePath result;
    result.reached = model::searchNavigationRegions(c.native.regions, from, to, query,
        c.world.dimensions, path, left, reset, state, services);
    result.unspent = left;
    if (result.reached) {
      const auto record = std::find_if(state.records.begin(), state.records.end(),
          [&](const auto &v) { return v.node == to; });
      need(record != state.records.end(), "retreat route result missing");
      const auto cost = reconstruction::neighbor_movement(record->movement);
      result.cost = cost.accumulated_cost;
      result.danger = cost.unknown_18;
      result.regions.assign(path.begin(), std::find(path.begin(), path.end(), -1));
      std::reverse(result.regions.begin(), result.regions.end());
    }
    return result;
  };
  candidate.travel = [&](unsigned id, int cost) {
    return model::ownerTaskTravelTime(cost, nativeOwnerPlannerActor(c, profile, id).speed);
  };
  candidate.risk = retreat.rankRisk;
  candidate.destinationBlocked = [&](int region) { return retreat.blocked(owner, region); };
  candidate.features = [&](unsigned, unsigned, int, const auto &) {
    std::vector<model::OwnerPlannerActor> friendly;
    for (auto id : members)
      friendly.push_back(nativeOwnerPlannerActor(c, profile, id));
    return model::hostileTaskGroupFeatures(friendly, threats, c.world.dimensions);
  };
  candidate.score = [&](unsigned, unsigned, const auto &features, float) {
    const auto result = model::inferOwnerTask(r.model, features);
    return model::ownerTaskValue({result[0], result[1], result[2]}, {1, 0, 1});
  };
  lower.next = [&](model::CampaignGeneralSlot, int now, int &remaining) {
    return model::nextCampaignRetreatCandidate(task, scan, now, remaining,
                                               storage.sources.random, candidate, retreat);
  };
  lower.save = [&](model::CampaignGeneralSlot) { model::saveCampaignRetreatWinner(task); };
  lower.discard = [](model::CampaignGeneralSlot) {};
  lower.swapSnapshot = [] {};
  lower.installation.lifetime = [&](unsigned) {
    return std::max(1, model::installCampaignRetreatLifetime(task,
        [](unsigned, const auto &) { return 0; }));
  };
  lower.installation.sourceOwner = [&](unsigned, unsigned) { return owner; };
  lower.installation.outcomes = [&](unsigned id) { return std::optional(outcomes(c, id)); };
  lower.installation.factory = [](auto slot) { return std::optional(slot); };
  need(s.nextSerial < std::numeric_limits<unsigned>::max(), "retreat task serial overflow");
  const auto result = model::advanceCampaignGeneralQueue(queue, source, tick, budget, lower);
  if (result == model::CampaignGeneralResult::yielded &&
      task.prepared.eligible && !task.prepared.fresh)
    return;
  if (result == model::CampaignGeneralResult::installed) {
    const auto &installed = queue.storage.tasks.at(s.nextSerial);
    need(installed.installed && installed.expires > tick, "invalid installed retreat");
    r.active = NativeRetreatOrder{s.nextSerial, tick, installed.expires, task.winner.risk,
                                task.winner.destination, members, false};
    s.nextSerial = queue.storage.nextSerial;
    model::bindOwnerSourceTask(storage, r.root, r.recipient);
    ++r.installations;
    storage.pending.wizard.assign(queue.firstSpecialized.begin(), queue.firstSpecialized.end());
    storage.pending.other.assign(queue.secondSpecialized.begin(), queue.secondSpecialized.end());
    if (!queue.pendingRoots.count(r.root))
      remove(storage.pendingRoots, r.root);
  }
  r.search.reset();
}

bool executeNativeOwnerRetreat(Continuation &c, model::OwnedCreatureCommands &commands,
                                int &budget) {
  auto &r = *c.native.ownerSources->retreat;
  auto &order = *r.active;
  if (order.complete || int(c.native.tick) >= order.expires)
    return false;
  model::CampaignRetreatTask task;
  task.owner = unsigned(c.world.creatures.at(r.wizard).ai.owner);
  task.source = r.root;
  task.winner.risk = order.risk;
  task.winner.destination = order.destination;
  model::CampaignTaskExecutionServices lower;
  lower.actors = [&](unsigned) { return retreatMembers(c, r.root); };
  lower.actor = [&](unsigned id) {
    const auto &a = c.world.creatures.at(id);
    model::CampaignTaskActor result;
    result.movementLocked = a.block7c != 0 || a.block723 != 0;
    return result;
  };
  // Membership gives each actor exactly one task in this brain.
  lower.otherTaskKind = [](unsigned) { return std::optional<unsigned>{}; };
  lower.riskRejected = [&](unsigned id, int risk) {
    return danger(c, id, c.world.creatures.at(id).region) > risk;
  };
  lower.commander = [&](unsigned id) { return commander(c, id); };
  lower.distressed = [&](unsigned id) { return distressed(c, id); };
  lower.stationary = [&](unsigned id) { return !c.world.creatures.at(id).ai.motion; };
  lower.retreat = [](unsigned) { return false; };
  lower.stop = [&](unsigned id, bool) { commands.idle(c.world.creatures.at(id)); };
  lower.move = [&](unsigned id, model::Cell target, bool) {
    auto &actor = c.world.creatures.at(id);
    if (actor.ai.behavior != 2 || !(actor.destination == target)) {
      commands.move(actor, target);
      ++r.orders;
    }
  };
  order.complete = !model::executeCampaignRetreatTask(task, budget, lower,
      [&](unsigned) { return contains(retreatMembers(c, r.root), r.wizard); });
  return true;
}

void validateNativeOwnerRetreat(const Continuation &c) {
  const auto &s = *c.native.ownerSources;
  if (!s.retreat)
    return;
  const auto &r = *s.retreat;
  const auto &storage = s.storage;
  need(c.native.wizards && c.native.mixedSourceSplits && c.native.regionalDanger &&
           c.native.ownerKnowledge && s.driver && r.wizard < c.world.creatures.size() &&
           r.root < storage.sources.graph.size() && r.recipient < s.planners.size() &&
           s.planners[r.recipient].source == r.root && !s.planners[r.recipient].planner,
       "mixed retreat source identity");
  need(r.model.key == 12 && r.model.dimension == 71 && r.model.layers.size() == 3,
       "native retreat model identity");
  model::validateBrainInference(r.model);
  const auto members = retreatMembers(c, r.root);
  const auto &node = storage.sources.graph.at(r.root);
  const auto &info = storage.sources.information.at(r.root);
  const auto &wizard = c.world.creatures.at(r.wizard).ai;
  need(wizard.kind == 0 && wizard.type == 0 && !node.actor && !node.parent && members.size() <= 2 &&
           (members.empty() || contains(members, r.wizard)) &&
           info.recipient == (r.active ? std::optional(r.recipient) : std::nullopt) &&
           !(r.search && r.active), "mixed retreat group or binding");
  for (auto id : members)
    need(c.world.creatures.at(id).ai.owner == wizard.owner, "mixed retreat foreign group member");
  const auto region = [&](int id) { return id >= 0 && unsigned(id) < c.native.regions.size(); };
  const auto cell = [&](model::Cell p) {
    const auto d = c.world.dimensions;
    return p.x >= 0 && p.y >= 0 && p.z >= 0 && p.x < d.x && p.y < d.y && p.z < d.z;
  };
  if (r.search) {
    const auto &q = *r.search;
    const auto &scan = q.scan;
    need(!members.empty() && q.task.source == r.root && q.task.owner == unsigned(wizard.owner) &&
             q.task.prepared.eligible && !q.task.prepared.fresh &&
             q.task.prepared.hasWizard && q.task.prepared.cursor == r.root &&
             q.task.prepared.context == r.root && q.task.prepared.deadline > 0 &&
             scan.group.members == members &&
             q.origins.size() == members.size() && std::all_of(q.origins.begin(), q.origins.end(), region) &&
             scan.group.member < members.size() && scan.group.probe.remaining >= 0 &&
             scan.group.probe.remaining <= 50 && !scan.group.emitted &&
             std::all_of(scan.slots.begin(), scan.slots.end(), [](unsigned n) { return n <= 18; }) &&
             std::all_of(scan.regions.begin(), scan.regions.end(), region) &&
             (!scan.destination || (scan.regions.count(*scan.destination) && cell(scan.point))) &&
             s.driver->phase == MNM_OWNER_QUEUE_GENERAL && s.driver->current == r.root,
         "mixed retreat search continuation");
    const auto &probe = scan.group.probe;
    if (probe.started) {
      need(scan.destination && probe.search.initialized && probe.search.destination == *scan.destination &&
               probe.search.start == q.origins.at(scan.group.member) && region(probe.search.best),
           "mixed retreat regional probe identity");
      for (const auto &record : probe.search.records)
        need(region(record.node) && (record.predecessor == -1 || region(record.predecessor)),
             "mixed retreat regional probe record");
      for (const auto &entry : probe.search.open)
        need(region(entry.node), "mixed retreat regional probe frontier");
    }
  }
  if (r.active) {
    const auto &a = *r.active;
    need(r.installations && a.serial && a.serial < s.nextSerial && a.started >= 0 &&
             unsigned(a.started) <= c.native.tick && a.expires > a.started &&
             a.risk >= 0 && cell(a.destination) && !members.empty() && a.members == members,
         "native retreat order continuation");
  }
  need(r.installations < s.nextSerial, "native retreat installation count");
}
} // namespace mnm::command_session
