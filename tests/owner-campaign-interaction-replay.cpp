#include "../reconstruction/creature-ai/owner_campaign_general_queue.hpp"
#include "../reconstruction/creature-ai/owner_campaign_interaction.hpp"

#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace mnm::reconstruction::combat;

namespace {
using Id = CampaignTaskId;

void need(bool condition, const char *message) {
  if (!condition)
    throw std::runtime_error(message);
}

struct Input {
  CampaignInteractionRecord event;
  CampaignInteractionActor actor;
  Extent dimensions{};
  Cell goal{}, destination{};
  Id eventId = 0, actorId = 0;
  unsigned owner = 0;
  int routeCost = 0, candidateDuration = 0, installTick = 0, completionTick = 0;
  unsigned installedState = 0, completeState = 0;
  int completeRepeats = 0, completeRemaining = 0;
};

Input load(std::istream &data) {
  Input c;
  auto &event = c.event;
  auto &actor = c.actor;
  std::string magic;
  std::uint32_t scoreBits;
  data >> magic >> c.eventId >> event.actorName >> c.actorId >> c.owner
       >> actor.kind >> c.dimensions.x >> c.dimensions.y >> c.goal.x >> c.goal.y >> c.goal.z
       >> actor.position.x >> actor.position.y >> actor.position.z >> actor.travelSpeed
       >> event.enabled >> event.trigger >> event.state >> event.repeats >> event.startDelay
       >> event.nextDelay >> event.nextSecondaryDelay >> event.remainingStartDelay
       >> event.remainingDelay >> event.remainingSecondaryDelay >> event.activeCounter
       >> scoreBits >> event.requiresIdle >> event.markActor >> event.deferredCompletion >> event.notifyOnCompletion
       >> c.destination.x >> c.destination.y >> c.destination.z >> c.routeCost >> c.candidateDuration
       >> c.installTick >> c.installedState >> c.completionTick >> c.completeState
       >> c.completeRepeats >> c.completeRemaining;
  need(bool(data) && magic == "KIND5CASE1" && c.eventId < 4096 && c.actorId < 1024 &&
       c.owner < 8 && c.dimensions.x > 0 && c.dimensions.y > 0 && actor.travelSpeed &&
       event.enabled && event.trigger == 1 && !event.state && c.routeCost >= 0 &&
       c.completionTick >= c.installTick && actor.position == c.goal && !c.routeCost,
       "invalid captured same-cell interaction input");
  data >> std::ws;
  need(data.eof(), "extra capture input");
  static_assert(sizeof(float) == sizeof(scoreBits));
  std::memcpy(&event.score, &scoreBits, sizeof(scoreBits));
  event.goal = CampaignInteractionGoal::coordinate;
  actor.canInteract = true;
  actor.region = 0;
  actor.source = c.actorId;
  return c;
}

struct Replay {
  CampaignGeneralQueue queue;
  CampaignInteractionTask task;
  CampaignInteractionScan scan;
};

void save(std::ostream &out, const Replay &r) {
  const auto &probe = r.scan.probe;
  need(!r.queue.restart && r.queue.phase == CampaignGeneralPhase::primaryNext &&
       r.queue.selected == 0 && r.queue.storage.tasks.empty() && r.scan.members.size() == 1 &&
       r.task.eligible && !r.task.fresh && !r.task.candidate && !r.task.winner &&
       probe.started && probe.search.initialized && probe.search.dirty &&
       probe.search.open.size() == 1 && probe.search.records.size() == 1 &&
       probe.search.open.front().node == 0 && !probe.search.open.front().priority &&
       probe.search.records.front().node == 0 && !probe.search.records.front().priority &&
       probe.search.records.front().predecessor == -1, "checkpoint requires the suspended one-record replay");
  out << "KIND5PENDING1 " << r.task.source << ' ' << r.task.cursor << ' '
      << r.scan.members.front() << ' ' << r.scan.member << ' ' << r.scan.interaction << ' '
      << r.scan.cap << ' ' << probe.remaining << ' ' << probe.search.start << ' '
      << probe.search.destination << '\n';
  need(bool(out), "cannot write pending interaction");
}

void restore(std::istream &in, Replay &r, const Input &c) {
  auto &probe = r.scan.probe;
  std::string magic;
  Id actor;
  in >> magic >> r.task.source >> r.task.cursor >> actor >> r.scan.member >> r.scan.interaction
     >> r.scan.cap >> probe.remaining >> probe.search.start >> probe.search.destination;
  need(bool(in) && magic == "KIND5PENDING1" && r.task.source == c.actorId &&
       r.task.cursor == c.actorId && actor == c.actorId && !r.scan.member &&
       r.scan.interaction == c.eventId && r.scan.cap == 150 && probe.remaining == 150 &&
       probe.search.start == 0 && probe.search.destination == 0, "invalid saved interaction probe");
  in >> std::ws;
  need(in.eof(), "extra checkpoint input");
  r.task.eligible = true;
  r.task.fresh = false;
  r.scan.members.push_back(actor);
  probe.started = true;
  probe.search.initialized = true;
  probe.search.dirty = true;
  probe.search.best = 0;
  probe.search.open.push_back({0, 0});
  probe.search.records.push_back({0, 0, -1, {}});
  r.queue.phase = CampaignGeneralPhase::primaryNext;
  r.queue.restart = false;
}

void replay(Input c, const char *mode, const char *checkpoint) {
  Replay r;
  r.queue.evaluators = {CampaignGeneralSlot{5, 5}, CampaignGeneralSlot{12, 12},
                        CampaignGeneralSlot{14, 14}};
  CampaignTaskSource source{c.actorId, 0, false, false, {}};
  CampaignInteractionBook book;
  book.records.resize(c.eventId + 1);
  book.records[c.eventId] = c.event;
  book.bindings.push_back({true, c.event.actorName, c.actorId});

  auto members = [&](Id id) {
    need(id == source.id, "wrong source selected");
    return std::vector<Id>{c.actorId};
  };
  auto actor = [&](Id id) {
    need(id == c.actorId, "wrong actor selected");
    return c.actor;
  };
  CampaignInteractionPreparationServices preparation{false, members, actor,
      [](Id id) { return id; }};

  CampaignInteractionCandidateServices inputs;
  inputs.dimensions = c.dimensions;
  inputs.members = [&](Id id, Id cursor) {
    need(id == cursor, "wrong interaction cursor");
    return members(id);
  };
  inputs.actor = actor;
  inputs.matches = [&](Id event, Id id) { return event == c.eventId && id == c.actorId; };
  inputs.pointTarget = [&](CampaignInteractionGoal type, Id) -> std::optional<Cell> {
    need(type == CampaignInteractionGoal::coordinate, "wrong input target mode");
    return c.goal;
  };
  inputs.passable = [&](Id, Cell point) { return point == c.goal; };
  inputs.regionAt = [](Id, Cell) { return 0; };
  std::vector<NavigationRegion> regions(1);
  regions.front().position = c.goal;
  const RegionalQuery query{};
  const RegionalServices regional{};
  inputs.search = [&](Id id, int start, int end, int expansions, bool reset, RegionalSearchState &state) {
    need(id == c.actorId && start == 0 && end == 0 &&
         (reset ? !state.initialized : state.initialized && state.start == start && state.destination == end),
         "invalid probe continuation");
    std::array<int, 50> path{};
    const bool reached = searchNavigationRegions(regions, start, end, query, c.dimensions,
                                                  path, expansions, reset, state, regional);
    need(path[0] == 0 && path[1] == -1, "unexpected same-region path");
    const auto movement = neighbor_movement(state.records.front().movement);
    return CampaignCandidatePath{reached, expansions, movement.accumulated_cost, 0, {path[0]}};
  };

  unsigned moves = 0;
  Cell ordered{};
  CampaignInteractionExecutionServices execution;
  execution.dimensions = c.dimensions;
  execution.members = members;
  execution.actor = actor;
  execution.move = [&](Id id, Cell point) {
    need(id == c.actorId, "movement sent to another actor");
    ++moves;
    ordered = point;
  };
  execution.mark = [](Id) {};
  execution.stop = [](Id) {};
  execution.shouldRememberDestination = [](Id) { return false; };

  CampaignGeneralServices general;
  general.members = [&](Id id, unsigned) { return members(id); };
  general.actor = [&](Id id) { return CampaignGeneralActor{c.owner, actor(id).kind, false}; };
  general.commander = [&](unsigned) { return std::optional<Id>(c.actorId); };
  general.distressed = [](Id) { return false; };
  general.prepare = [&](CampaignGeneralSlot slot, Id id, unsigned, int, bool) {
    need(slot.kind == 5 && id == source.id, "wrong general evaluator");
    prepareCampaignInteractionTask(r.task, source, preparation);
  };
  general.next = [&](CampaignGeneralSlot, int, int &budget) {
    return nextCampaignInteractionCandidate(r.task, r.scan, budget, book, inputs);
  };
  general.save = [&](CampaignGeneralSlot) { saveCampaignInteractionWinner(r.task); };
  general.swapSnapshot = [] {};
  general.installation.lifetime = [&](Id) { return installCampaignInteractionLifetime(r.task, book, execution); };
  general.installation.sourceOwner = [&](Id, unsigned) { return c.owner; };
  general.installation.outcomes = [](unsigned) { return std::optional<std::pair<int,int>>{}; };
  general.installation.factory = [](CampaignGeneralSlot slot) { return std::optional<CampaignGeneralSlot>{slot}; };

  const std::string run(mode);
  if (run == "resume") {
    std::ifstream in(checkpoint);
    restore(in, r, c);
  } else {
    int budget = 0;
    need(advanceCampaignGeneralQueue(r.queue, source, c.installTick, budget, general) ==
         CampaignGeneralResult::yielded, "expected suspended original-input search");
    if (run == "save") {
      std::ofstream out(checkpoint);
      save(out, r);
      return;
    }
    need(run == "full", "unknown replay mode");
  }

  int budget = 2;
  need(advanceCampaignGeneralQueue(r.queue, source, c.installTick, budget, general) ==
       CampaignGeneralResult::installed, "captured command did not install");
  need(r.task.winner && r.task.winner->actor == c.actorId &&
       r.task.winner->interaction == c.eventId && r.task.winner->destination == c.destination &&
       r.task.winner->duration == c.candidateDuration && r.queue.storage.tasks.at(0).slot.kind == 5 &&
       book.records[c.eventId].state == c.installedState && moves == 1 && ordered == c.destination,
       "portable selection or installation differs from the original");

  const auto worldTick = unsigned(c.completionTick);
  executeCampaignInteractionTask(r.task, c.completionTick, worldTick, book, execution);
  const auto &result = book.records[c.eventId];
  need(result.state == c.completeState && result.repeats == c.completeRepeats &&
       result.remainingDelay == c.completeRemaining, "portable completion differs from the original");
  std::cout << c.eventId << ' ' << r.task.winner->actor << ' ' << ordered.x << ' '
            << ordered.y << ' ' << ordered.z << ' ' << r.task.winner->duration << ' '
            << result.state << ' ' << result.repeats << ' ' << result.remainingDelay << '\n';
}
} // namespace

int main(int argc, char **argv) {
  try {
    need(argc == 4, "usage: kind5-replay CASE full|save|resume CHECKPOINT");
    std::ifstream input(argv[1]);
    replay(load(input), argv[2], argv[3]);
    return 0;
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
