#include "../reconstruction/creature-ai/owner_campaign_general_queue.hpp"
#include "../reconstruction/creature-ai/owner_campaign_interaction.hpp"

#ifdef MNM_KIND5_NATIVE_WORLD
#include "campaign_location_save.hpp"
#include "frozen_navigation.hpp"
#endif

#include <algorithm>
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

struct Pose {
  int tick = 0;
  Cell position{}, queued{};
  unsigned action = 0, motion = 0;
};

std::istream &operator>>(std::istream &in, Cell &cell) {
  return in >> cell.x >> cell.y >> cell.z;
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
  std::vector<NavigationRegion> regions;
  RegionalQuery query{};
  int start = 0, end = 0;
  std::vector<Pose> poses;

  bool moving() const { return !poses.empty(); }
  bool node(int id) const { return id >= 0 && unsigned(id) < regions.size(); }
};

void loadMoving(std::istream &data, Input &c) {
  unsigned count = 0, poseCount = 0;
  auto &movement = c.query.movement;
  data >> count >> c.start >> c.end >> movement.type_0c >> movement.type_08
       >> movement.object_104 >> movement.type_44 >> poseCount;
  need(bool(data) && count && count <= 4096 && poseCount > 1 && poseCount <= 512 &&
       c.start != c.end && movement.type_08 >= 0 && movement.type_08 <= 2 &&
       movement.type_44 >= 0 && movement.type_44 <= 3, "invalid moving replay header");
  c.regions.resize(count);
  need(c.node(c.start) && c.node(c.end), "invalid replay endpoints");
  for (auto &region : c.regions) {
    unsigned edges = 0;
    data >> region.position >> edges;
    need(bool(data) && edges <= region.connections.size(), "invalid captured region");
    for (unsigned i = 0; i < edges; ++i) {
      auto &edge = region.connections[i];
      data >> edge.cost >> edge.destination;
      need(bool(data) && edge.cost > 0 && c.node(edge.destination), "invalid captured edge");
      for (auto &limit : edge.clearance) {
        int value = 0;
        data >> value;
        need(bool(data) && value >= -128 && value <= 127, "invalid captured clearance");
        limit = static_cast<std::int8_t>(value);
      }
    }
  }
  c.poses.resize(poseCount);
  int previous = c.installTick - 1;
  for (auto &pose : c.poses) {
    data >> pose.tick >> pose.position >> pose.queued >> pose.action >> pose.motion;
    need(bool(data) && pose.tick > previous && pose.queued == c.destination, "invalid actor pose sequence");
    previous = pose.tick;
  }
  need(c.poses.front().tick == c.installTick && c.poses.front().position == c.actor.position &&
       c.poses.back().tick == c.completionTick && c.poses.back().position == c.destination &&
       !(c.actor.position == c.destination) && c.routeCost > 0, "independent movement and arrival required");
  // Regus uses the unweighted cost domain exercised by this captured case.
  c.query.creature = false;
}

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
  need(bool(data) && (magic == "KIND5CASE1" || magic == "KIND5CASE2") &&
       c.eventId < 4096 && c.actorId < 1024 &&
       c.owner < 8 && c.dimensions.x > 0 && c.dimensions.y > 0 && actor.travelSpeed &&
       event.enabled && event.trigger == 1 && !event.state && c.routeCost >= 0 &&
       c.completionTick >= c.installTick, "invalid captured interaction input");
  if (magic == "KIND5CASE2") {
    loadMoving(data, c);
  } else {
    need(actor.position == c.goal && !c.routeCost, "invalid captured same-cell interaction input");
    c.regions.resize(1);
    c.regions.front().position = c.goal;
  }
  data >> std::ws;
  need(data.eof(), "extra capture input");
  static_assert(sizeof(float) == sizeof(scoreBits));
  std::memcpy(&event.score, &scoreBits, sizeof(scoreBits));
  event.goal = CampaignInteractionGoal::coordinate;
  actor.canInteract = true;
  actor.region = c.start;
  actor.queued = actor.position;
  actor.source = c.actorId;
  return c;
}

struct Replay {
  CampaignGeneralQueue queue;
  CampaignInteractionTask task;
  CampaignInteractionScan scan;
};

void save(std::ostream &out, const Replay &r, const Input &c) {
  const auto &probe = r.scan.probe;
  const auto &search = probe.search;
  need(!r.queue.restart && r.queue.phase == CampaignGeneralPhase::primaryNext &&
       r.queue.selected == 0 && r.queue.storage.tasks.empty() && r.scan.members.size() == 1 &&
       r.task.eligible && !r.task.fresh && !r.task.candidate && !r.task.winner &&
       probe.started && search.initialized && !search.open.empty(), "checkpoint requires a suspended probe");
  if (c.moving())
    need(!search.dirty && search.records.size() > 1, "moving checkpoint requires progress in the regional search");
  out << (c.moving() ? "KIND5PENDING2 " : "KIND5PENDING1 ") << r.task.source << ' ' << r.task.cursor << ' '
      << r.scan.members.front() << ' ' << r.scan.member << ' ' << r.scan.interaction << ' '
      << r.scan.cap << ' ' << probe.remaining << ' ' << search.start << ' ' << search.destination << '\n';
  if (c.moving()) {
    out << search.best << ' ' << search.bestHeuristic << ' ' << search.open.size()
        << ' ' << search.records.size() << '\n';
    for (const auto &node : search.open)
      out << node.priority << ' ' << node.node << '\n';
    for (const auto &node : search.records) {
      const auto movement = neighbor_movement(node.movement);
      out << node.node << ' ' << node.priority << ' ' << node.predecessor << ' '
          << movement.accumulated_cost << ' ' << movement.unknown_18 << '\n';
    }
  }
  need(bool(out), "cannot write pending interaction");
}

void restoreGraph(std::istream &in, RegionalSearchState &search, const Input &c) {
  unsigned open = 0, records = 0;
  in >> search.best >> search.bestHeuristic >> open >> records;
  need(bool(in) && c.node(search.best) && open && open <= 18*c.regions.size() &&
       records > 1 && records <= c.regions.size(), "invalid saved regional frontier");
  search.open.resize(open);
  search.records.resize(records);
  for (auto &node : search.open) {
    in >> node.priority >> node.node;
    need(bool(in) && c.node(node.node), "invalid pending region");
  }
  std::vector<bool> seen(c.regions.size());
  for (auto &node : search.records) {
    mnm::reconstruction::NeighborMovement movement;
    in >> node.node >> node.priority >> node.predecessor >> movement.accumulated_cost >> movement.unknown_18;
    need(bool(in) && c.node(node.node) && !seen[node.node] &&
         (node.predecessor == -1 || c.node(node.predecessor)), "invalid saved regional record");
    seen[node.node] = true;
    node.movement = movement_payload(movement);
  }
  need(seen[c.start] && seen[search.best] &&
       std::all_of(search.open.begin(), search.open.end(), [&](const auto &node) { return seen[node.node]; }),
       "saved frontier references missing records");
}

void restore(std::istream &in, Replay &r, const Input &c) {
  auto &probe = r.scan.probe;
  auto &search = probe.search;
  std::string magic;
  Id actor;
  in >> magic >> r.task.source >> r.task.cursor >> actor >> r.scan.member >> r.scan.interaction
     >> r.scan.cap >> probe.remaining >> search.start >> search.destination;
  need(bool(in) && magic == (c.moving() ? "KIND5PENDING2" : "KIND5PENDING1") &&
       r.task.source == c.actorId && r.task.cursor == c.actorId && actor == c.actorId &&
       !r.scan.member && r.scan.interaction == c.eventId && r.scan.cap == 150 &&
       probe.remaining > 0 && probe.remaining <= r.scan.cap &&
       search.start == c.start && search.destination == c.end, "invalid saved interaction probe");
  r.task.eligible = true;
  r.task.fresh = false;
  r.scan.members.push_back(actor);
  probe.started = true;
  search.initialized = true;
  search.dirty = !c.moving();
  if (c.moving()) {
    restoreGraph(in, search, c);
  } else {
    search.best = 0;
    search.open.push_back({0, 0});
    search.records.push_back({0, 0, -1, {}});
  }
  in >> std::ws;
  need(in.eof(), "extra checkpoint input");
  r.queue.phase = CampaignGeneralPhase::primaryNext;
  r.queue.restart = false;
}

#ifdef MNM_KIND5_NATIVE_WORLD
// The crop has its own bounded coordinates. The planner and trace retain
// original World coordinates throughout.
class WorldMovement {
  Cell origin;
  mnm::game::MovementSession session;
  mnm::game::Handle handle;

  static mnm::game::MovementSession create(const char *map, mnm::game::Point start,
                                           const std::string &mapId) {
    auto navigation = mnm::sandbox::loadFrozenNavigation(map, {}, true);
    navigation->validateSpawnPosition(start);
    mnm::game::World world(1);
    auto state = world.state();
    state.map = mapId.empty() ? map : mapId;
    state.navigation = navigation->binding();
    world.restore(std::move(state));
    return mnm::game::MovementSession(std::move(world), std::move(navigation));
  }

  mnm::game::Point local(Cell p) const {
    return {p.x - origin.x, p.y - origin.y, p.z};
  }

public:
  WorldMovement(const char *map, Cell offset, Cell start, const std::string &mapId = {})
      : origin(offset), session(create(map, local(start), mapId)) {
    const auto position = local(start);
    mnm::game::Entity actor;
    actor.type = 7;
    actor.x = position.x;
    actor.y = position.y;
    actor.z = position.z;
    handle = session.spawn(actor, true, true, true);
  }

  WorldMovement(mnm::sandbox::RestoredCampaignLocation &saved, Cell offset)
      : origin(offset), session(std::move(saved.movement)), handle(saved.actor) {}

  const mnm::game::Entity &entity() const { return *session.world().find(handle); }
  const mnm::game::State &state() const { return session.world().state(); }

  void saveCampaign(const char *path, const mnm::sandbox::CampaignLocationBinding &binding,
                    const CampaignInteractionTask &task, const CampaignInteractionRecord &record) const {
    const auto result = mnm::sandbox::saveCampaignLocation(path, binding, session, handle, task, record);
    if (!result.durable)
      throw std::runtime_error(result.detail);
  }

  void move(Cell target) { session.move(handle, local(target)); }

  bool arrived() const { return entity().motion->action == mnm::game::Action::arrived; }

  void observe(CampaignInteractionActor &actor, Cell destination) const {
    const auto &e = entity();
    const auto &motion = *e.motion;
    need(motion.action == mnm::game::Action::moving || arrived(),
         "native World blocked or failed to plan the interaction order");
    need(motion.destination == local(destination), "native World queued a different destination");
    actor.position = {e.x + origin.x, e.y + origin.y, e.z};
    actor.queued = destination;
    actor.action = arrived() ? 1 : 2;
    actor.motion = arrived() ? 1 : 2;
  }

  unsigned step(CampaignInteractionActor &actor, Cell destination) {
    session.step();
    observe(actor, destination);
    return state().tick;
  }
};

namespace gs = mnm::game;
namespace ss = mnm::sandbox;
enum class CampaignRun { full, save, load };
struct CampaignReplay {
  CampaignRun mode;
  ss::CampaignLocationBinding binding;
  unsigned splitTick;
  std::ofstream trace;
  std::optional<ss::RestoredCampaignLocation> loaded;
};

ss::CampaignLocationBinding campaignBinding(const Input &c, Cell crop) {
  gs::CampaignState campaign;
  campaign.identity = {"celtic-greenhenge", "regus-location8-crop-v1"};
  campaign.difficulty = 1;
  campaign.transition = 1;
  campaign.player = "cornelius";
  campaign.realm = "celtic";
  campaign.region = "greenhenge";
  campaign.wizards.push_back({"cornelius", 0, {}, {}, {}});
  campaign.realms.push_back({"celtic", {{"greenhenge", {}, false}}});
  campaign.battle = gs::CampaignBattle{"celtic", "greenhenge", "greenhenge-regus-crop-v1",
                                      {"cornelius"}, 1};
  return {std::move(campaign), c.event,
          {c.destination, c.candidateDuration, c.actorId, c.eventId, c.actorId},
          {crop.x, crop.y, crop.z}, c.actor.kind, c.installTick};
}

void campaignTrace(CampaignReplay &campaign, const WorldMovement &world,
                   const CampaignInteractionTask &task, const CampaignInteractionRecord &record,
                   bool active) {
  const auto bytes = gs::encodeSnapshot(world.state());
  const std::array<std::uint32_t, 5> header{
      std::uint32_t(bytes.size()), std::uint32_t(task.lastTick), std::uint32_t(task.delay),
      record.state, std::uint32_t(active)};
  for (const auto word : header)
    for (unsigned i = 0; i < 4; ++i)
      campaign.trace.put(char(std::uint8_t(word >> (8 * i))));
  campaign.trace.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
  need(bool(campaign.trace), "cannot write native campaign comparison trace");
}
#endif

void replay(Input c, const char *mode, const char *checkpoint
#ifdef MNM_KIND5_NATIVE_WORLD
            , WorldMovement *world, CampaignReplay *campaign
#endif
) {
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
  inputs.regionAt = [&](Id, Cell) { return c.end; };
  const RegionalServices regional{};
  int selectedCost = -1;
  std::vector<int> selectedPath;
  inputs.search = [&](Id id, int start, int end, int expansions, bool reset, RegionalSearchState &state) {
    need(id == c.actorId && start == c.start && end == c.end &&
         (reset ? !state.initialized : state.initialized && state.start == start && state.destination == end),
         "invalid probe continuation");
    // Leave one committed expansion and the remaining frontier for cold resume.
    if (c.moving() && reset)
      expansions = std::min(expansions, 2);
    std::array<int, 50> path{};
    const bool reached = searchNavigationRegions(c.regions, start, end, c.query, c.dimensions,
                                                path, expansions, reset, state, regional);
    const auto last = std::find(path.begin(), path.end(), -1);
    need(path[0] == start && last != path.begin() && (!reached || last[-1] == end),
         "unexpected regional path");
    const auto record = std::find_if(state.records.begin(), state.records.end(),
                                    [&](const auto &row) { return row.node == last[-1]; });
    need(record != state.records.end(), "missing regional route cost");
    const auto movement = neighbor_movement(record->movement);
    if (reached) {
      selectedPath.assign(path.begin(), last);
      selectedCost = movement.accumulated_cost;
    }
    return CampaignCandidatePath{reached, expansions, movement.accumulated_cost, 0,
                                std::vector<int>(path.begin(), last)};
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
    c.actor.queued = point;
#ifdef MNM_KIND5_NATIVE_WORLD
    if (world)
      world->move(point);
#endif
  };
  execution.mark = [](Id) {};
  execution.stop = [](Id) {};
  execution.movementDistance = [&](Cell a, Cell b) {
    return regionHeuristic(a,b,c.dimensions) / 4;
  };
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

#ifdef MNM_KIND5_NATIVE_WORLD
  const bool loaded = campaign && campaign->loaded;
  if (loaded) {
    r.task = campaign->loaded->task;
    book.records[c.eventId] = campaign->loaded->record;
    ordered = r.task.winner->destination;
    world->observe(c.actor, ordered);
  } else
#endif
  {
    const std::string run(mode);
    if (run == "resume") {
      std::ifstream in(checkpoint);
      restore(in, r, c);
    } else {
      int budget = c.moving() ? 1 : 0;
      need(advanceCampaignGeneralQueue(r.queue, source, c.installTick, budget, general) ==
           CampaignGeneralResult::yielded, "expected suspended original-input search");
      if (run == "save") {
        std::ofstream out(checkpoint);
        save(out, r, c);
        return;
      }
#ifdef MNM_KIND5_NATIVE_WORLD
      need(run == "full" || campaign, "unknown replay mode");
#else
      need(run == "full", "unknown replay mode");
#endif
    }

    int budget = c.moving() ? 149 : 2;
    need(advanceCampaignGeneralQueue(r.queue, source, c.installTick, budget, general) ==
         CampaignGeneralResult::installed, "captured command did not install");
    need(r.task.winner && r.task.winner->actor == c.actorId &&
         r.task.winner->interaction == c.eventId && r.task.winner->destination == c.destination &&
         r.task.winner->duration == c.candidateDuration && selectedCost == c.routeCost &&
         r.queue.storage.tasks.at(0).slot.kind == 5 &&
         book.records[c.eventId].state == c.installedState && moves == 1 && ordered == c.destination,
         "portable selection or installation differs from the original");
  }

  int completionTick = c.completionTick;
#ifdef MNM_KIND5_NATIVE_WORLD
  if (world) {
    need(c.moving(), "native World replay requires the observed moving command");
    auto &record = book.records[c.eventId];
    bool active = true;
    if (loaded) {
      need(world->state().tick == campaign->splitTick, "checkpoint is at a different split");
      campaignTrace(*campaign, *world, r.task, record, active);
    } else {
      // The order is installed during the planner visit. The first World
      // step consumes the queued order on the following update.
      active = executeCampaignInteractionTask(r.task, c.installTick,
                                               unsigned(c.installTick), book, execution);
      need(active, "moving interaction completed on installation");
    }
    unsigned completions = 0;
    for (unsigned steps = 0; steps < 512 && active; ++steps) {
      const auto before = c.actor.position;
      const auto tick = world->step(c.actor, ordered);
      completionTick = c.installTick + int(tick);
      if (!(before == c.actor.position))
        std::cout << "step " << completionTick << ' ' << c.actor.position.x << ' '
                  << c.actor.position.y << ' ' << c.actor.position.z << '\n';
      active = executeCampaignInteractionTask(r.task, completionTick, unsigned(completionTick), book, execution);
      need(active != world->arrived(), "interaction completion differs from native World arrival");
      if (!active)
        ++completions;
      if (campaign && tick >= campaign->splitTick)
        campaignTrace(*campaign, *world, r.task, record, active);
      if (campaign && tick == campaign->splitTick && campaign->mode == CampaignRun::save) {
        const auto &mover = world->entity();
        const auto &motion = mover.motion.value();
        need(active && motion.next > 0 && motion.fine && motion.segmentTicks > 0 &&
             (motion.fine->fine.x != mover.x*32 || motion.fine->fine.y != mover.y*32),
             "campaign split must be between cells on an active route");
        world->saveCampaign(checkpoint, campaign->binding, r.task, record);
        std::cout << "campaign-saved " << completionTick << ' ' << motion.next << ' '
                  << motion.segmentTicks << ' ' << motion.fine->progress << '\n';
        return;
      }
    }
    need(!active && world->arrived() && c.actor.position == c.destination && moves == (loaded ? 0u : 1u),
         "native World did not fulfill the interaction order");
    if (campaign) {
      need(campaign->mode != CampaignRun::save, "campaign finished before its save tick");
      // An exhausted task is absent from further executor visits. Advance
      // the World after completion to check that no second move was queued.
      for (unsigned i = 0; i < 3; ++i) {
        world->step(c.actor, ordered);
        campaignTrace(*campaign, *world, r.task, record, false);
      }
      need(record.state == c.completeState && record.repeats == c.completeRepeats &&
           record.remainingDelay == c.completeRemaining && completions == 1,
           "campaign location did not complete exactly once");
      std::cout << "campaign-arrival " << completionTick << ' ' << c.actor.position.x << ' '
                << c.actor.position.y << ' ' << c.actor.position.z << ' '
                << record.state << ' ' << completions << ' ' << moves << '\n';
      return;
    }
  } else
#endif
  if (c.moving()) {
    for (const auto &pose : c.poses) {
      need(c.actor.queued == pose.queued, "original queued order diverged");
      c.actor.position = pose.position;
      c.actor.action = pose.action;
      c.actor.motion = pose.motion;
      const bool active = executeCampaignInteractionTask(r.task, pose.tick, unsigned(pose.tick), book, execution);
      need(active == (pose.tick < c.completionTick), "original completion tick diverged");
    }
    need(moves == 1 && selectedPath.size() > 1, "moving replay must use the planned route and one order");
  } else {
    executeCampaignInteractionTask(r.task, c.completionTick, unsigned(c.completionTick), book, execution);
  }
  const auto &result = book.records[c.eventId];
  need(result.state == c.completeState && result.repeats == c.completeRepeats &&
       result.remainingDelay == c.completeRemaining, "portable completion differs from the original");
  std::cout << c.eventId << ' ' << r.task.winner->actor << ' ' << ordered.x << ' '
            << ordered.y << ' ' << ordered.z << ' ' << r.task.winner->duration << ' '
            << result.state << ' ' << result.repeats << ' ' << result.remainingDelay << '\n';
  if (c.moving()) {
    std::cout << "arrival " << completionTick << " cost " << selectedCost << " route";
    for (int node : selectedPath)
      std::cout << ' ' << node;
    std::cout << '\n';
  }
}
} // namespace

int main(int argc, char **argv) {
  try {
#ifdef MNM_KIND5_NATIVE_WORLD
    need(argc == 4 || argc == 7 || argc == 9,
         "usage: kind5-replay CASE MODE CHECKPOINT [TERRAIN ORIGIN_X ORIGIN_Y [SPLIT_TICK TRACE]]");
#else
    need(argc == 4, "usage: kind5-replay CASE full|save|resume CHECKPOINT");
#endif
    std::ifstream input(argv[1]);
    auto scenario = load(input);
#ifdef MNM_KIND5_NATIVE_WORLD
    std::optional<WorldMovement> world;
    std::optional<CampaignReplay> campaign;
    if (argc >= 7 && std::string(argv[2]) != "save") {
      const Cell origin{std::stoi(argv[5]), std::stoi(argv[6]), 0};
      if (argc == 9) {
        const std::string mode(argv[2]);
        const int split = std::stoi(argv[7]);
        need(scenario.moving() && split > 0 && split < scenario.completionTick - scenario.installTick &&
             (mode == "campaign-full" || mode == "campaign-save" || mode == "campaign-load"),
             "invalid native campaign checkpoint replay");
        const auto run = mode == "campaign-full" ? CampaignRun::full :
                         mode == "campaign-save" ? CampaignRun::save : CampaignRun::load;
        campaign.emplace(CampaignReplay{run, campaignBinding(scenario, origin), unsigned(split),
                                         std::ofstream(argv[8], std::ios::binary), {}});
        need(bool(campaign->trace), "cannot open campaign comparison trace");
        if (run == CampaignRun::load) {
          auto navigation = mnm::sandbox::loadFrozenNavigation(argv[4], {}, true);
          campaign->loaded = ss::loadCampaignLocation(argv[3], campaign->binding, std::move(navigation));
          world.emplace(*campaign->loaded, origin);
        } else {
          world.emplace(argv[4], origin, scenario.actor.position, campaign->binding.campaign.battle->map);
        }
      } else {
        world.emplace(argv[4], origin, scenario.actor.position);
      }
    }
    replay(std::move(scenario), argv[2], argv[3], world ? &*world : nullptr,
           campaign ? &*campaign : nullptr);
#else
    replay(std::move(scenario), argv[2], argv[3]);
#endif
    return 0;
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
