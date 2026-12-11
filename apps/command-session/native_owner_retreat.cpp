#include "native_owner_retreat.hpp"
#include "native_regional.hpp"
#include "../../reconstruction/creature-ai/owner_campaign_general_queue.hpp"
#include "../../reconstruction/creature-ai/owner_campaign_interaction.hpp"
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

int squaredDistance(model::Extent d, model::Cell a, model::Cell b) {
  const int dx = std::abs(a.x - b.x), dy = std::abs(a.y - b.y), dz = a.z - b.z;
  const int x = std::min(dx, d.x - dx), y = std::min(dy, d.y - dy);
  return x * x + y * y + dz * dz;
}

const model::CampaignGuardObservations noGuardObservations{
    [](unsigned) { return std::vector<unsigned>{}; }, {}, [](unsigned) { return 0; }};

std::vector<unsigned> defenceMembers(const Continuation &c,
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

model::CampaignInteractionBook interactionBook(const NativeOwnerDefence &r) {
  model::CampaignInteractionBook book;
  if (r.interaction) {
    const auto &script = *r.interaction;
    auto &record = book.records.emplace_back();
    record.enabled = true;
    record.trigger = 1;
    record.actorName = "scout";
    record.state = unsigned(script.state);
    record.goal = model::CampaignInteractionGoal::coordinate;
    record.score = 1.0f;
    book.bindings.push_back({true, record.actorName, script.actor});
  }
  return book;
}

model::CampaignInteractionActor nativeInteractionActor(const Continuation &c,
    const NativeOwnerDefence &r, unsigned id) {
  const auto &a = c.world.creatures.at(id);
  model::CampaignInteractionActor result;
  result.canInteract = a.ai.active && a.ai.health && !a.block7c &&
      (a.ai.kind == 0 || (r.interaction && id == r.interaction->actor));
  result.kind = a.ai.kind;
  result.action = a.ai.action;
  result.position = a.ai.position;
  result.region = a.region;
  result.queued = a.ai.behavior == 2 ? a.destination : a.ai.position;
  result.source = c.native.ownerSources->storage.sources.roots.at(id)[0].value_or(r.root);
  result.busy = a.ai.engaged != 0;
  result.actionLocked = a.block7c != 0;
  result.movementLocked = a.block7c != 0 || a.block723 != 0;
  result.wizardTransformed = a.block7c != 0;
  // This encounter uses grounded command movement.
  return result;
}

bool issueMove(model::OwnedCreatureCommands &commands, model::AutonomousCreature &actor,
               model::Cell target) {
  const auto hasOrder = [&] {
    return actor.destination == target && (actor.ai.behavior == 2 || actor.ai.pending == 2);
  };
  if (hasOrder())
    return false;
  commands.move(actor, target);
  return hasOrder();
}

model::CampaignInteractionExecutionServices interactionCommands(Continuation &c,
    NativeOwnerDefence &r, model::OwnedCreatureCommands &commands) {
  model::CampaignInteractionExecutionServices services;
  services.dimensions = c.world.dimensions;
  services.members = [&](unsigned root) { return defenceMembers(c, root); };
  services.actor = [&](unsigned id) { return nativeInteractionActor(c, r, id); };
  services.shouldRememberDestination = [](unsigned) { return false; };
  services.movementDistance = [&](auto a, auto b) { return model::creatureDistance(a, b, c.world.dimensions); };
  services.distanceSquared = [&](auto a, auto b) { return squaredDistance(c.world.dimensions, a, b); };
  services.competingKind = [](unsigned) { return std::optional<unsigned>{}; };
  services.move = [&](unsigned id, model::Cell target) {
    if (issueMove(commands, c.world.creatures.at(id), target) && id == r.interaction->actor)
      ++r.orders;
  };
  services.stop = [&](unsigned id) { commands.idle(c.world.creatures.at(id)); };
  return services;
}

void retire(NativeOwnerSources &s) {
  auto &r = *s.defence;
  if (!r.active)
    return;
  model::unbindOwnerSourceTask(s.storage, r.recipient);
  remove(s.driver->execution, r.active->serial);
  ++s.retirements;
  r.active.reset();
  if (r.bank)
    r.bank->activeKind = 0;
  if (r.interaction && r.interaction->task) {
    auto book = interactionBook(r);
    model::expireCampaignInteractionTask(*r.interaction->task, book);
    r.interaction->state = NativeInteraction::State(book.records.front().state);
    r.interaction->task.reset();
  }
}

void clearGeneralVisit(NativeOwnerSources &s, unsigned root) {
  remove(s.storage.pending.general, root);
  if (s.driver->phase == MNM_OWNER_QUEUE_GENERAL && s.driver->current == root) {
    s.driver->phase = 0;
    s.driver->current.reset();
  }
}
} // namespace

void prepareNativeMixedDefence(Continuation &c, model::BrainInferenceModel inference,
                               std::optional<model::Cell> interactionTarget,
                               std::optional<model::BrainInferenceModel> guardModel) {
  need(c.native.ownerSources && c.native.wizards && c.native.mixedSourceSplits &&
           !c.native.ownerSources->defence && !c.native.tick,
       "defence requires a fresh mixed source graph");
  auto staged = c;
  auto &s = *staged.native.ownerSources;
  const auto wizard = staged.native.wizards->controllers.front().actor;
  const auto ally = staged.native.ownerPlanner->actor;
  auto &storage = s.storage;
  const auto group = model::mergeOwnerSources(storage,
      storage.sources.roots.at(wizard)[0].value(), storage.sources.roots.at(ally)[0].value());
  need(group.retiredTasks.empty(), "defence group was already assigned work");
  if (inference.key == 14) {
    const auto second = model::mergeOwnerSources(storage,
        group.root, storage.sources.roots.at(2)[0].value());
    need(second.root == group.root && second.retiredTasks.empty(),
         "guard group was already assigned work");
  }
  const auto members = defenceMembers(staged, group.root);
  for (auto &row : s.planners)
    if (row.planner && contains(members, row.planner->actor))
      row.planner.reset();
  auto &r = s.defence.emplace();
  r.root = group.root;
  r.wizard = wizard;
  r.recipient = unsigned(s.planners.size());
  s.planners.push_back({r.root, {}});
  r.model = std::move(inference);
  if (guardModel)
    r.bank = NativeGeneralBank{std::move(*guardModel)};
  if (interactionTarget) {
    auto &script = r.interaction.emplace();
    script.actor = ally;
    script.target = *interactionTarget;
  }
  staged.native.regionalDanger->inputs.commander.at(
      unsigned(staged.world.creatures.at(wizard).ai.owner)) = int(wizard);
  validate(staged);
  c = std::move(staged);
}

void maintainNativeOwnerDefence(Continuation &c) {
  auto &s = *c.native.ownerSources;
  if (!s.defence)
    return;
  auto &r = *s.defence;
  auto &storage = s.storage;
  const auto members = defenceMembers(c, r.root);
  if (!contains(members, r.wizard) || (r.guarding() && members.size() < 2)) {
    retire(s);
    r.search.reset();
    r.guardSearch.reset();
    if (r.interaction)
      r.interaction->search.reset();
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
  const auto &wizard = c.world.creatures.at(r.wizard);
  if (r.bank) {
    auto &script = *r.interaction;
    const bool alarm = distressed(c, r.wizard);
    const bool healthy = !alarm && !wizard.block7c;
    const bool guardReady = healthy && members.size() > 1;
    const bool scriptReady = healthy && contains(members, script.actor) &&
        script.state == NativeInteraction::State::idle;
    if (script.search && (!scriptReady || script.search->members != members ||
        script.search->probe.search.start != c.world.creatures.at(script.actor).region)) {
      script.search.reset();
      clearGeneralVisit(s, r.root);
    }
    if (r.guardSearch && (!guardReady || r.guardSearch->scan.members != members ||
        r.guardSearch->origins != origins(c, members))) {
      r.guardSearch.reset();
      clearGeneralVisit(s, r.root);
    }
    if (r.search && !alarm) {
      r.search.reset();
      clearGeneralVisit(s, r.root);
    }
    if (!r.active && !script.search && !r.guardSearch && !r.search &&
        (alarm || guardReady || scriptReady))
      model::registerSourceRoot(c.world, storage.sources, storage.pending, r.root);
    return;
  }
  if (r.interaction) {
    auto &script = *r.interaction;
    const bool ready = contains(members, script.actor) && !wizard.block7c &&
        !distressed(c, r.wizard) && script.state == NativeInteraction::State::idle;
    if (!ready || (script.search &&
        (script.search->members != members ||
         script.search->probe.search.start != c.world.creatures.at(script.actor).region))) {
      script.search.reset();
      clearGeneralVisit(s, r.root);
    }
    if (ready && !script.search && !r.active)
      model::registerSourceRoot(c.world, storage.sources, storage.pending, r.root);
    return;
  }
  const bool ready = r.guarding() ? !wizard.block7c && !distressed(c, r.wizard)
                                   : distressed(c, r.wizard);
  if (r.guarding() && (!ready || (r.guardSearch &&
      (r.guardSearch->scan.members != members ||
       r.guardSearch->origins != origins(c, members))))) {
    r.guardSearch.reset();
    clearGeneralVisit(s, r.root);
  }
  if (!r.search && !r.guardSearch && !r.active && ready)
    model::registerSourceRoot(c.world, storage.sources, storage.pending, r.root);
}

void planNativeOwnerDefence(Continuation &c, const NativeCreatureProfile &profile,
                            model::OwnedCreatureCommands &commands, int &budget) {
  auto &s = *c.native.ownerSources;
  auto &r = *s.defence;
  auto &storage = s.storage;
  const auto members = defenceMembers(c, r.root);
  if (!contains(members, r.wizard))
    return;
  const unsigned owner = unsigned(c.world.creatures.at(r.wizard).ai.owner);
  const bool guarding = r.guarding();
  const bool scripted = r.interaction.has_value();
  std::vector<model::OwnerPlannerActor> threats;
  for (const auto &memory : c.native.ownerKnowledge->records.at(owner))
    if (memory.planning)
      threats.push_back(*memory.planning);
  if ((!scripted && threats.empty()) || std::any_of(members.begin(), members.end(),
      [&](unsigned id) { return c.world.creatures.at(id).region < 0; })) {
    r.search.reset();
    r.guardSearch.reset();
    if (scripted)
      r.interaction->search.reset();
    return;
  }

  NativeCreatureGeometry geometry(c, profile);
  const int tick = int(c.native.tick);
  model::CampaignTaskSource source{r.root, 0, false, false, {}};
  model::CampaignGeneralQueue queue;
  if (r.bank)
    queue.evaluators = {model::CampaignGeneralSlot{5, 5}, model::CampaignGeneralSlot{12, 12},
                        model::CampaignGeneralSlot{14, 14}};
  else if (scripted)
    queue.evaluators = {model::CampaignGeneralSlot{5, 5}};
  else if (guarding)
    queue.evaluators = {model::CampaignGeneralSlot{5, 5}, model::CampaignGeneralSlot{14, 14}};
  else
    queue.evaluators = {model::CampaignGeneralSlot{12, 12}};
  queue.storage.nextSerial = s.nextSerial;
  queue.firstSpecialized.assign(storage.pending.wizard.begin(), storage.pending.wizard.end());
  queue.secondSpecialized.assign(storage.pending.other.begin(), storage.pending.other.end());
  queue.pendingRoots.insert(storage.pendingRoots.begin(), storage.pendingRoots.end());
  queue.restart = !r.search && !r.guardSearch && !(scripted && r.interaction->search);
  if (r.guardSearch) {
    queue.selected = r.bank ? 2 : 1;
    queue.phase = model::CampaignGeneralPhase::secondaryNext;
  } else if (!queue.restart) {
    queue.selected = r.bank && r.search ? 1 : 0;
    queue.phase = model::CampaignGeneralPhase::primaryNext;
  }
  model::CampaignGeneralServices lower;
  lower.traversalMode = 3;
  lower.members = [&](unsigned id, unsigned mode) { return defenceMembers(c, id, int(mode)); };
  lower.actor = [&](unsigned id) {
    const auto &a = c.world.creatures.at(id);
    return model::CampaignGeneralActor{unsigned(a.ai.owner), a.ai.kind, a.block7c != 0};
  };
  lower.commander = [&](unsigned id) { return commander(c, id); };
  lower.distressed = [&](unsigned id) { return distressed(c, id); };

  model::CampaignTaskPreparationServices prep;
  prep.weight = [&](unsigned kind, unsigned) {
    return !threats.empty() && (kind == r.model.key || (r.bank && kind == 14)) ? 100 : 0;
  };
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
  model::CampaignInteractionTask interaction;
  model::CampaignInteractionScan interactionScan;
  auto book = interactionBook(r);
  if (scripted && r.interaction->search) {
    interaction.source = interaction.cursor = r.root;
    interaction.eligible = true;
    interactionScan = *r.interaction->search;
  }
  const auto interactionActor = [&](unsigned id) {
    auto result = nativeInteractionActor(c, r, id);
    if (scripted && id == r.interaction->actor)
      result.travelSpeed = unsigned(nativeOwnerPlannerActor(c, profile, id).speed);
    return result;
  };
  model::CampaignGuardPreparationServices guardPrep;
  guardPrep.singletonWizard = [&](unsigned) { return members.size() == 1; };
  guardPrep.region = [&](unsigned id) { return c.world.creatures.at(id).region; };
  guardPrep.members = [&](unsigned) { return members; };
  guardPrep.actorPool = [&] { return members; };
  guardPrep.owner = [&](unsigned id) { return unsigned(c.world.creatures.at(id).ai.owner); };
  guardPrep.activeTaskKind = [](unsigned) { return std::optional<unsigned>{}; };
  guardPrep.observations = [](unsigned, int, bool) { return 0u; };
  guardPrep.newContext = [&] { return r.root; };
  lower.prepare = [&](model::CampaignGeneralSlot slot, unsigned, unsigned taskOwner, int now,
                      bool allowWizard) {
    if (slot.kind == 5) {
      model::prepareCampaignInteractionTask(interaction, source,
          {false, [&](unsigned) { return members; }, interactionActor, prep.beginActors});
    } else if (slot.kind == 14) {
      auto &search = r.guardSearch.emplace();
      search.origins = origins(c, members);
      search.task.owner = taskOwner;
      search.task.source = r.root;
      search.task.allowWizardGroup = allowWizard;
      model::prepareCampaignGuardTask(search.task, source, now, prep, guardPrep);
    } else {
      auto &search = r.search.emplace();
      search.origins = origins(c, members);
      search.task.owner = taskOwner;
      search.task.source = r.root;
      model::prepareCampaignRetreatTask(search.task, source, now, prep, retreatPrep);
    }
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
  candidate.distanceSquared = [&](auto a, auto b) { return squaredDistance(c.world.dimensions, a, b); };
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
      if (retreating)
        std::reverse(result.regions.begin(), result.regions.end());
    }
    return result;
  };
  candidate.travel = [&](unsigned id, int cost) {
    return model::ownerTaskTravelTime(cost, nativeOwnerPlannerActor(c, profile, id).speed);
  };
  candidate.risk = retreat.rankRisk;
  candidate.influence = [](unsigned, int) { return 0.f; };
  candidate.destinationBlocked = [&](int region) { return retreat.blocked(owner, region); };
  candidate.features = [&](unsigned, unsigned, int, const auto &) {
    std::vector<model::OwnerPlannerActor> friendly;
    for (auto id : members)
      friendly.push_back(nativeOwnerPlannerActor(c, profile, id));
    return model::hostileTaskGroupFeatures(friendly, threats, c.world.dimensions);
  };
  candidate.score = [&](unsigned kind, unsigned, const auto &features, float) {
    const auto &inference = r.bank && kind == 14 ? r.bank->guardModel : r.model;
    const auto result = model::inferOwnerTask(inference, features);
    return model::ownerTaskValue({result[0], result[1], result[2]}, {1, 0, 1});
  };
  lower.next = [&](model::CampaignGeneralSlot slot, int now, int &remaining) {
    if (slot.kind == 5) {
      model::CampaignInteractionCandidateServices services;
      services.dimensions = c.world.dimensions;
      services.members = [&](unsigned, unsigned) { return members; };
      services.actor = interactionActor;
      if (scripted) {
        services.matches = [](unsigned, unsigned) { return true; };
        services.pointTarget = [&](auto, unsigned) { return std::optional(r.interaction->target); };
        services.passable = [&](unsigned id, model::Cell point) {
          return geometry.legal(c.world.creatures.at(id), point);
        };
        services.adjustStand = [&](unsigned id, model::Cell point) {
          const auto &a = c.world.creatures.at(id);
          nativeRegionalAdjust(c, geometry, a, point, profile.boundary);
          return point;
        };
        services.regionAt = [&](unsigned id, model::Cell point) {
          const auto &a = c.world.creatures.at(id);
          const auto query = nativeRegionalQuery(geometry, a, {id, a.ai.owner, 0, 0});
          return model::lookupNavigationRegion(c.native.regions, point, query,
              c.world.dimensions, profile.boundary, 0, 0, nativeRegionalServices(c, profile, geometry, a));
        };
        services.search = [&](unsigned id, int from, int to, int left, bool reset,
                              model::RegionalSearchState &state) {
          return candidate.search(id, from, to, false, left,
              reset || state.destination != to, state);
        };
      }
      return model::nextCampaignInteractionCandidate(interaction, interactionScan, remaining,
                                                      book, services);
    }
    if (slot.kind == 14) {
      auto &search = *r.guardSearch;
      return model::nextCampaignGuardCandidate(search.task, search.scan, remaining,
          storage.sources.random, candidate, noGuardObservations);
    }
    auto &search = *r.search;
    return model::nextCampaignRetreatCandidate(search.task, search.scan, now, remaining,
                                               storage.sources.random, candidate, retreat);
  };
  lower.save = [&](model::CampaignGeneralSlot slot) {
    if (slot.kind == 5)
      model::saveCampaignInteractionWinner(interaction);
    else if (slot.kind == 14)
      model::saveCampaignGuardWinner(r.guardSearch->task);
    else
      model::saveCampaignRetreatWinner(r.search->task);
  };
  lower.discard = [&](model::CampaignGeneralSlot slot) {
    if (slot.kind == 5) {
      need(interaction.eligible && interactionScan.member == members.size(),
           "incomplete interaction visit");
      ++r.completedInteractionVisits;
      if (scripted)
        r.interaction->search.reset();
    }
  };
  lower.swapSnapshot = [] {};
  lower.installation.lifetime = [&](unsigned kind) {
    if (kind == 5)
      return model::installCampaignInteractionLifetime(interaction, book,
          interactionCommands(c, r, commands));
    const model::CampaignFeatureRegistration registration = [](unsigned, const auto &) { return 0; };
    return std::max(1, kind == 14 ? model::installCampaignGuardLifetime(r.guardSearch->task, registration)
                                 : model::installCampaignRetreatLifetime(r.search->task, registration));
  };
  lower.installation.sourceOwner = [&](unsigned, unsigned) { return owner; };
  lower.installation.outcomes = [&](unsigned id) { return std::optional(outcomes(c, id)); };
  lower.installation.factory = [](auto slot) { return std::optional(slot); };
  need(s.nextSerial < std::numeric_limits<unsigned>::max(), "defence task serial overflow");
  const auto result = model::advanceCampaignGeneralQueue(queue, source, tick, budget, lower);
  if (result == model::CampaignGeneralResult::yielded) {
    if (scripted && queue.evaluators.at(queue.selected)->kind == 5 &&
        interactionScan.probe.started) {
      r.interaction->search = std::move(interactionScan);
      return;
    }
    if (r.guardSearch && r.guardSearch->task.prepared.eligible && !r.guardSearch->task.prepared.fresh)
      return;
    if (r.search && r.search->task.prepared.eligible && !r.search->task.prepared.fresh)
      return;
  }
  if (result == model::CampaignGeneralResult::installed) {
    const auto &installed = queue.storage.tasks.at(s.nextSerial);
    const auto kind = installed.slot.kind;
    need(installed.expires > tick && (kind == 5
             ? scripted && !installed.installed &&
                 book.records.front().state == unsigned(NativeInteraction::State::active)
             : installed.installed),
         "invalid installed mixed general task");
    NativeDefenceOrder order{s.nextSerial, tick, installed.expires, 0, {}, members, false};
    if (kind == 5) {
      order.destination = interaction.winner->destination;
      r.interaction->task = std::move(interaction);
      r.interaction->state = NativeInteraction::State::active;
    } else if (kind == 14) {
      order.risk = r.guardSearch->task.winner.risk;
      order.destination = c.world.creatures.at(r.wizard).ai.position;
    } else {
      order.risk = r.search->task.winner.risk;
      order.destination = r.search->task.winner.destination;
    }
    r.active = std::move(order);
    if (r.bank)
      r.bank->activeKind = kind;
    s.nextSerial = queue.storage.nextSerial;
    model::bindOwnerSourceTask(storage, r.root, r.recipient);
    ++r.installations;
    storage.pending.wizard.assign(queue.firstSpecialized.begin(), queue.firstSpecialized.end());
    storage.pending.other.assign(queue.secondSpecialized.begin(), queue.secondSpecialized.end());
    if (!queue.pendingRoots.count(r.root))
      remove(storage.pendingRoots, r.root);
  }
  r.search.reset();
  r.guardSearch.reset();
  if (scripted)
    r.interaction->search.reset();
}

bool executeNativeOwnerDefence(Continuation &c, model::OwnedCreatureCommands &commands,
                                int &budget) {
  auto &r = *c.native.ownerSources->defence;
  auto &order = *r.active;
  if (order.complete || int(c.native.tick) >= order.expires)
    return false;
  const auto kind = r.activeKind();
  if (kind == 5) {
    auto book = interactionBook(r);
    --budget;
    order.complete = !model::executeCampaignInteractionTask(*r.interaction->task,
        int(c.native.tick), c.native.tick, book, interactionCommands(c, r, commands));
    r.interaction->state = NativeInteraction::State(book.records.front().state);
    return true;
  }
  model::CampaignRetreatTask task;
  task.owner = unsigned(c.world.creatures.at(r.wizard).ai.owner);
  task.source = r.root;
  task.winner.risk = order.risk;
  task.winner.destination = order.destination;
  model::CampaignTaskExecutionServices lower;
  lower.actors = [&](unsigned) { return defenceMembers(c, r.root); };
  lower.actor = [&](unsigned id) {
    const auto &a = c.world.creatures.at(id);
    model::CampaignTaskActor result;
    result.kind = a.ai.kind;
    result.position = a.ai.position;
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
    if (issueMove(commands, c.world.creatures.at(id), target))
      ++r.orders;
  };
  if (kind == 14) {
    model::CampaignGuardTask guardTask;
    guardTask.source = task.source;
    guardTask.owner = task.owner;
    guardTask.commander = r.wizard;
    guardTask.installed = true;
    lower.dimensions = c.world.dimensions;
    lower.busy = [&](unsigned id) { return lower.actor(id).movementLocked; };
    lower.distanceSquared = [&](auto a, auto b) { return squaredDistance(c.world.dimensions, a, b); };
    model::CampaignGuardExecutionServices guard;
    guard.hasWizard = [&](unsigned) { return true; };
    guard.guardable = [&](unsigned id) {
      return commander(c, task.owner) == id && !distressed(c, id) &&
             !c.world.creatures.at(id).block7c;
    };
    guard.count = [&](unsigned) { return int(order.members.size()); };
    guard.observations = [](unsigned, int, bool) { return 0u; };
    guard.observation = noGuardObservations;
    guard.release = [](unsigned) {};
    guard.moveOrder = [&](unsigned id) -> std::optional<model::Cell> {
      const auto &a = c.world.creatures.at(id);
      return a.ai.behavior == 2 ? std::optional(a.destination) : std::nullopt;
    };
    guard.move = [&](unsigned id, model::Cell target) {
      if (!(c.world.creatures.at(id).ai.position == target))
        lower.move(id, target, false);
    };
    order.complete = !model::executeCampaignGuardTask(guardTask, int(c.native.tick), budget, lower, guard);
  } else {
    order.complete = !model::executeCampaignRetreatTask(task, budget, lower,
        [&](unsigned) { return contains(defenceMembers(c, r.root), r.wizard); });
  }
  return true;
}

void validateNativeOwnerDefence(const Continuation &c) {
  const auto &s = *c.native.ownerSources;
  if (!s.defence)
    return;
  const auto &r = *s.defence;
  const auto &storage = s.storage;
  need(c.native.wizards && c.native.mixedSourceSplits && c.native.regionalDanger &&
           c.native.ownerKnowledge && s.driver && r.wizard < c.world.creatures.size() &&
           r.root < storage.sources.graph.size() && r.recipient < s.planners.size() &&
           s.planners[r.recipient].source == r.root && !s.planners[r.recipient].planner,
       "mixed defence source identity");
  if (r.interaction && !r.bank) {
    need(!r.model.key && !r.model.dimension && r.model.layers.empty(),
         "scripted interaction has no inference model");
  } else {
    need(((r.model.key == 12 && r.model.dimension == 71) ||
          (r.guarding() && r.model.dimension == 73)) && r.model.layers.size() == 3,
         "native defence model identity");
    model::validateBrainInference(r.model);
  }
  if (r.bank) {
    const auto &bank = *r.bank;
    need(r.interaction && r.model.key == 12 && bank.guardModel.key == 14 &&
             bank.guardModel.dimension == 73 && bank.guardModel.layers.size() == 3 &&
             (r.active ? bank.activeKind == 5 || bank.activeKind == 12 || bank.activeKind == 14
                       : bank.activeKind == 0),
         "mixed general evaluator bank identity");
    model::validateBrainInference(bank.guardModel);
  }
  const auto members = defenceMembers(c, r.root);
  const auto &node = storage.sources.graph.at(r.root);
  const auto &info = storage.sources.information.at(r.root);
  const auto &wizard = c.world.creatures.at(r.wizard).ai;
  need(wizard.kind == 0 && wizard.type == 0 && !node.actor && !node.parent &&
           members.size() <= (r.guarding() ? 3u : 2u) &&
           (members.empty() || contains(members, r.wizard)) &&
           info.recipient == (r.active ? std::optional(r.recipient) : std::nullopt) &&
           !(r.active && (r.search || r.guardSearch)) &&
           (r.bank || (r.guarding() ? !r.search : !r.guardSearch && !r.completedInteractionVisits)) &&
           !(r.search && r.guardSearch),
       "mixed defence group or binding");
  for (auto id : members)
    need(c.world.creatures.at(id).ai.owner == wizard.owner, "mixed defence foreign group member");
  const auto region = [&](int id) { return id >= 0 && unsigned(id) < c.native.regions.size(); };
  const auto cell = [&](model::Cell p) {
    const auto d = c.world.dimensions;
    return p.x >= 0 && p.y >= 0 && p.z >= 0 && p.x < d.x && p.y < d.y && p.z < d.z;
  };
  const auto validRegionalProbe = [&](const auto &probe, int start,
                                      std::optional<int> destination, int limit) {
    need(probe.remaining >= 0 && probe.remaining <= limit, "mixed general probe continuation");
    if (!probe.started)
      return;
    need(destination && region(*destination) && region(start) && probe.search.initialized &&
             probe.search.destination == *destination && probe.search.start == start &&
             region(probe.search.best),
         "mixed general regional probe identity");
    for (const auto &record : probe.search.records)
      need(region(record.node) && (record.predecessor == -1 || region(record.predecessor)),
           "mixed general regional probe record");
    for (const auto &entry : probe.search.open)
      need(region(entry.node), "mixed general regional probe frontier");
  };
  const auto validProbe = [&](const auto &scan, const std::vector<int> &start,
                              std::optional<int> destination, int limit) {
    need(scan.member < members.size() && !scan.emitted, "mixed defence member continuation");
    validRegionalProbe(scan.probe, start.at(scan.member), destination, limit);
  };
  const auto generalVisit = [&] {
    const auto &pending = storage.pending.general;
    return s.driver->phase == MNM_OWNER_QUEUE_GENERAL && s.driver->current == r.root &&
           std::find(pending.begin(), pending.end(), r.root) != pending.end();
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
             std::all_of(scan.slots.begin(), scan.slots.end(), [](unsigned n) { return n <= 18; }) &&
             std::all_of(scan.regions.begin(), scan.regions.end(), region) &&
             (!scan.destination || (scan.regions.count(*scan.destination) && cell(scan.point))) &&
             generalVisit(),
         "mixed retreat search continuation");
    validProbe(scan.group, q.origins, scan.destination, 50);
  }
  if (r.guardSearch) {
    const auto &q = *r.guardSearch;
    const auto &task = q.task;
    need(r.completedInteractionVisits && members.size() >= 2 && task.commander == r.wizard &&
             task.source == r.root && task.owner == unsigned(wizard.owner) &&
             task.prepared.eligible && !task.prepared.fresh && task.prepared.context == r.root &&
             task.prepared.deadline > 0 && !task.observations && q.scan.members == members &&
             q.origins.size() == members.size() && std::all_of(q.origins.begin(), q.origins.end(), region) &&
             generalVisit(),
         "mixed guard search continuation");
    validProbe(q.scan, q.origins, q.origins.front(), 20);
  }
  if (r.interaction) {
    const auto &script = *r.interaction;
    using State = NativeInteraction::State;
    need((r.bank || (!r.search && !r.guardSearch)) && script.actor < c.world.creatures.size() &&
             c.world.creatures.at(script.actor).ai.type == 17 &&
             c.world.creatures.at(script.actor).ai.owner == wizard.owner && cell(script.target) &&
             bool(script.task) == (r.activeKind() == 5) &&
             !(script.search && (r.active || r.search || r.guardSearch)) &&
             (script.state == State::idle || script.state == State::active ||
              script.state == State::finished) &&
             (script.state != State::active || (script.task && !r.active->complete)) &&
             (script.state != State::idle || !script.task) &&
             (script.state != State::finished || (r.installations && (!script.task || r.active->complete))),
         "mixed scripted interaction identity");
    if (script.search) {
      const auto &scan = *script.search;
      need(script.state == State::idle && generalVisit() && scan.members == members &&
               scan.member < members.size() && scan.members.at(scan.member) == script.actor &&
               scan.interaction == 0 && scan.cap == 150 && scan.probe.started,
           "mixed interaction search continuation");
      validRegionalProbe(scan.probe, scan.probe.search.start, scan.probe.search.destination, 150);
    }
    if (script.task) {
      const auto &task = *script.task;
      need(task.source == r.root && task.cursor == r.root && task.eligible && !task.fresh &&
               task.winner && task.winner->interaction == 0 && task.winner->actor == script.actor &&
               storage.sources.roots.at(script.actor)[0] == task.winner->actorSource &&
               task.winner->duration > 0 && task.winner->destination == r.active->destination &&
               task.delay >= 0 && task.delay <= 1 && task.lastTick >= -1 &&
               task.lastTick <= int(c.native.tick),
           "mixed interaction task continuation");
    }
  }
  if (r.active) {
    const auto &a = *r.active;
    need(r.installations && a.serial && a.serial < s.nextSerial && a.started >= 0 &&
             unsigned(a.started) <= c.native.tick && a.expires > a.started &&
             a.risk >= 0 && cell(a.destination) && !members.empty() && a.members == members,
         "native defence order continuation");
  }
  need(r.installations < s.nextSerial &&
           (!r.guarding() || r.installations <= r.completedInteractionVisits),
       "native defence installation count");
}
} // namespace mnm::command_session
