#include "../reconstruction/creature-ai/owner_campaign_candidates.hpp"
#include "../reconstruction/creature-ai/owner_campaign_summon.hpp"
#include "../reconstruction/creature-ai/owner_planner.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace mnm::reconstruction::combat;

namespace {
using Id = CampaignTaskId;
unsigned checks = 0;

void check(bool pass, const char *description) {
  if (!pass)
    throw std::runtime_error(description);
  ++checks;
}

int distance(Cell a, Cell b) {
  const int x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
  return x*x + y*y + z*z;
}

CampaignTaskPreparationServices preparation() {
  return {
    [](unsigned, unsigned) { return 1; },
    [](Id) { return true; }, [](Id) { return true; },
    [](Id) { return false; }, [](Id) { return true; },
    [](Id) { return true; },
    [](unsigned) -> std::optional<Id> { return 5; },
    [](Id) { return false; },
    [](Id) { return Id(3); }, [](Id) { return Id(7); },
    [](int tick, unsigned, Id) { return tick + 10; },
  };
}

struct CandidateWorld {
  std::array<CampaignCandidateActor, 3> actors{};
  std::vector<CampaignCandidateEffect> effects;
  std::optional<CampaignCandidateClaim> firstClaim, competitor;
  std::vector<NavigationRegion> graph = std::vector<NavigationRegion>(17);
  unsigned probes = 0, resets = 0;

  CandidateWorld() {
    actors[0] = {1, 0, 4, {0, 0, 0}, 0, 70, 90};
    actors[1] = {1, 0, 2, {14, 0, 0}, 9, 40, 90};
    actors[2] = {1, 0, 4, {15, 0, 0}, 15, 50, 90};
    effects = {{11, 0, true, {8, 0, 0}, 8}, {12, 6, true, {8, 0, 0}, 8},
               {22, 2, true, {16, 0, 0}, 16}};
    for (unsigned i = 0; i < graph.size(); ++i) {
      graph[i].position = {int(i), 0, 0};
      if (i + 1 < graph.size()) {
        auto &link = graph[i].connections[0];
        link.cost = 16;
        link.destination = int(i + 1);
        link.clearance[0] = 4;
      }
    }
  }

  CampaignCandidateServices services() {
    CampaignCandidateServices out;
    out.dimensions = {64, 64, 16};
    out.members = [](Id id) {
      return id == 10 ? std::vector<Id>{0} : id == 20 ? std::vector<Id>{1}
                                                     : std::vector<Id>{0, 1};
    };
    out.leaves = [](Id, std::optional<Id> cursor) {
      check(!cursor || *cursor == 3, "prepared leaf cursor");
      return std::vector<CampaignCandidateLeaf>{{10, 0}, {20, 1}};
    };
    out.actorPool = [] { return std::vector<Id>{0, 1, 2}; };
    out.effectPool = [&] { return effects; };
    out.actor = [&](Id id) { return actors.at(id); };
    out.claim = [&](Id id) -> std::optional<CampaignCandidateClaim> {
      return id == 0 ? firstClaim : id == 2 ? competitor : std::nullopt;
    };
    out.distanceSquared = distance;
    out.search = [&](Id, int start, int goal, bool wizard, int expansions,
                     bool reset, RegionalSearchState &state) {
      check(wizard, "candidate passes wizard search mode");
      ++probes;
      resets += reset;
      RegionalQuery query;
      query.creature = false;
      std::array<int, 50> path;
      path.fill(-1);
      const auto reached =
          searchNavigationRegions(graph, start, goal, query, {64, 64, 16},
                                  path, expansions, reset, state, {});
      std::vector<int> regions(path.begin(), std::find(path.begin(), path.end(), -1));
      std::reverse(regions.begin(), regions.end());
      int cost = 0;
      for (std::size_t i = 1; i < regions.size(); ++i)
        cost += regionEdgeDistance(graph, regions[i], regions[i-1]);
      return CampaignCandidatePath{reached, expansions, cost, 7, regions};
    };
    out.travel = [](Id, int raw) { return raw / 4; };
    out.risk = [](Id, int region) { return region; };
    out.influence = [](Id, int) { return 0.5f; };
    out.destinationBlocked = [](int region) { return region == 8; };
    out.features = [](Id source, Id context, int life, const auto &ids) {
      check(source == 1 && context != 0 && life > 0, "prefix source, context and lifetime");
      std::array<int, 67> features{};
      std::copy(ids.begin(), ids.end(), features.begin());
      return features;
    };
    out.score = [](unsigned kind, unsigned owner, const auto &features, float influence) {
      check(owner == 1 && influence == 0, "model key owner and influence");
      check(features.front() == 28 && features[66] == 112, "original prefix order");
      check(features.size() == (kind == 9 ? 71u : 73u), "task-specific feature count");
      return kind == 13 && features[67] == 40 ? 0.25f : 0.75f;
    };
    return out;
  }
};

void effectJourney() {
  CandidateWorld world;
  world.firstClaim = CampaignCandidateClaim{13, 11};
  world.competitor = CampaignCandidateClaim{13, 11};
  auto s = world.services();
  CampaignEffectTask task;
  task.owner = 1;
  task.source = 1;
  CampaignEffectScan scan;
  OwnerTaskSelection selector;
  RandomState random = seedRandom(78);
  int completed = 0;
  OwnerTaskSelectionServices service{
    1, true,
    [&](unsigned) {
      prepareCampaignEffectTask(task, {1, 0, false, false, {}}, 10, preparation());
    },
    [&](unsigned, int &budget) {
      return nextCampaignEffectCandidate(task, scan, 20, budget, random, s);
    },
    [&](unsigned) { saveCampaignEffectWinner(task); },
    [&] { ++completed; },
  };
  int budget = 2;
  check(!advanceOwnerTaskSelection(selector, budget, random, service) &&
            budget == 0 && scan.probe.started && scan.probe.remaining == 19 &&
            scan.index == 0 && scan.target->id == 11 &&
            scan.probe.search.records.size() > 1,
        "kind 13 yields in an actual regional search and keeps first tied effect");
  budget = 2;
  check(advanceOwnerTaskSelection(selector, budget, random, service) &&
            budget == 0 && task.winner.effect == 11 && scan.target->id == 22 &&
            scan.probe.started,
        "kind 13 saves the first completed candidate and yields on the next leaf");
  budget = 10;
  check(!advanceOwnerTaskSelection(selector, budget, random, service) &&
            completed == 1 && selector.reset && world.resets == 2 && world.probes == 4 &&
            task.winner.source == 10 && task.winner.effect == 11 &&
            task.candidate.source == 20 && task.candidate.effect == 22,
        "kind 13 losing candidate stays in scratch");
  check(task.winner.risk == 8 &&
            std::vector<int>(task.winner.features.begin()+67, task.winner.features.end()) ==
                std::vector<int>{70, 90, 32, 7, 8, 1},
        "kind 13 feature suffix and path risk");
  check(installCampaignEffectLifetime(task, [](unsigned kind, const auto &features) {
            check(kind == 13 && features[67] == 70, "kind 13 installed saved features");
            return Id(5);
          }) == task.winner.duration && task.featureRegistration == 5,
        "kind 13 saved lifetime survives scratch replacement");

  CampaignTaskExecutionServices execution;
  execution.dimensions = s.dimensions;
  execution.actors = s.members;
  execution.actor = [&](Id id) {
    CampaignTaskActor actor;
    actor.kind = 0;
    actor.position = world.actors.at(id).position;
    return actor;
  };
  execution.otherTaskKind = [](Id) -> std::optional<unsigned> { return 59; };
  execution.busy = [](Id) { return false; };
  execution.retreat = [](Id) { return true; };
  bool risk = false;
  execution.riskRejected = [&](Id leader, int value) {
    check(leader == 0 && value == 8, "kind 13 evaluates saved leader and risk");
    return risk;
  };
  execution.commander = [](unsigned) -> std::optional<Id> { return {}; };
  execution.movementAdjustment = [](Id) { return true; };
  execution.distanceSquared = distance;
  int moves = 0, stops = 0;
  execution.move = [&](Id leader, Cell point, bool adjust) {
    check(leader == 0 && point == Cell{8, 0, 0} && adjust,
          "kind 13 first order uses the saved effect");
    ++moves;
  };
  execution.stop = [&](Id leader, bool forced) {
    check(leader == 0 && forced, "kind 13 forced stop uses saved leader");
    ++stops;
  };
  const auto effect = [&](Id id) {
    check(id == 11, "kind 13 execution reads only winning effect");
    return CampaignTaskEffect{true, {8, 0, 0}};
  };
  budget = 6;
  check(executeCampaignEffectTask(task, budget, execution, effect) &&
            budget == -2 && moves == 1,
        "kind 13 installed execution debits independent budget");
  risk = true;
  check(!executeCampaignEffectTask(task, budget, execution, effect) &&
            budget == -10 && moves == 1 && stops == 1,
        "kind 13 risk stop terminates before orders");
}

void itemAndCell() {
  CandidateWorld world;
  world.effects = {{40, 19, true, {8, 0, 0}, 8}, {42, 19, false, {0, 0, 0}, 0}};
  auto s = world.services();
  CampaignEffectTask item;
  item.source = item.owner = 1;
  RandomState random = seedRandom(2);
  CampaignEffectScan scan;
  prepareCampaignItemTask(item, {1, 0, false, false, {}}, 10, preparation());
  int budget = 151;
  check(nextCampaignItemCandidate(item, scan, 20, budget, random, s) == 0.75f &&
            item.candidate.effect == 40 && item.candidate.source == 10 &&
            item.candidate.features.size() == 71 &&
            item.candidate.features.back() == 1 &&
            scan.probe.remaining > 100,
        "kind 9 target kind, active gate, 150 cap and feature suffix");
  saveCampaignItemWinner(item);
  check(installCampaignItemLifetime(item, [](unsigned kind, const auto &features) {
            check(kind == 9 && features[68] == 7, "kind 9 lifetime registration");
            return Id(45);
          }) == item.winner.duration && item.featureRegistration == 45,
        "kind 9 installation keeps method-specific key");

  s.members = [](Id) { return std::vector<Id>{0}; };
  CampaignCellTask cell;
  cell.owner = cell.source = 1;
  const auto position = [](Id id) { return Cell{int(id)+6, 0, 0}; };
  prepareCampaignCellTask(cell, {1, 0, false, false, {}}, 10, preparation(), {
      [](Id) { return Cell{}; }, position, distance, [] { return 3u; },
      [](unsigned, int, bool) { return Id(26); }, [] { return Id(19); }});
  CampaignCellCandidateServices c;
  c.cellPosition = position;
  c.cellRegion = [](Id id) { return id == 0 ? -1 : int(id) + 6; };
  c.cellLost = [](unsigned, Id) { return false; };
  c.needsSpell = [](unsigned, int) { return true; };
  c.restrictedSpells = [](int) { return true; };
  unsigned waits = 0;
  c.spellWait = [&](Id leaf, unsigned spell) -> std::optional<int> {
    ++waits;
    check(spell == 62, "kind 8 restricted cells only query spell 62");
    return leaf == 10 && waits == 3 ? 2 : std::numeric_limits<int>::max();
  };
  c.observations = [](Id root) {
    check(root == 26, "kind 8 uses prepared observation pool");
    return std::vector<Id>{30, 31};
  };
  c.observationPosition = [](Id id) { return id == 30 ? Cell{7,0,0} : Cell{9,0,0}; };
  c.radiusSquared = [](Id id) {
    check(id == 30, "kind 8 equal-distance context keeps first");
    return 16;
  };
  CampaignCellScan cellScan;
  budget = 150;
  check(nextCampaignCellCandidate(cell, cellScan, 20, budget, random, s, c) == 0.75f &&
            cell.candidate.cell == 2 && cell.candidate.risk == 8 &&
            cell.candidate.duration >= 400 &&
            std::vector<int>(cell.candidate.features.begin()+67, cell.candidate.features.end()) ==
                std::vector<int>{1, 4, 32, 7, 8, 1},
        "kind 8 rejects absent region and missing spell before emitting a cell");
  saveCampaignCellWinner(cell);
  check(installCampaignCellLifetime(cell, [](unsigned kind, const auto &features) {
      check(kind == 8 && features.size() == 73, "kind 8 lifetime registration");
      return Id(46);
    }) == cell.candidate.duration && cell.featureRegistration == 46,
    "kind 8 installation uses its saved feature vector and lifetime");
}

void summon() {
  CampaignSummonTask task;
  CampaignSummonCaster caster;
  caster.owner = 1;
  caster.occupied = 2;
  caster.capacity = 4;
  caster.successes = 1;
  caster.spells = {3, 4};
  prepareCampaignSummonTask(task, {20, 1, false, false, Id(0)}, 12, {
      [&](Id) -> const CampaignSummonCaster & { return caster; },
      [](Id, unsigned spell, unsigned) { return int(spell) + 2; },
      [](unsigned) { return Id(81); }, [](unsigned) { return Id(91); },
      [](Id) { return Id(101); },
      [](Id, Id, const auto &) { return 0.25f; },
      [](int, unsigned, Id) { return 15; }});
  std::array<CampaignSummonActor, 3> actors;
  actors[0].owner = 1;
  actors[0].position = {1, 1, 0};
  actors[0].finePosition = {64, 64, 5};
  actors[0].recentAttacker = 1;
  actors[1].health = actors[2].health = 5;
  actors[1].status = actors[2].status = 2;
  actors[1].active = actors[2].active = true;
  actors[1].visibleTo = actors[2].visibleTo = 2;
  actors[1].species = 3;
  actors[1].position = {63, 5, 2};
  actors[2].position = {61, 5, 2};
  CampaignSummonCandidateServices s{
      [](Id casterId, unsigned spell) {
        check(casterId == 0, "summon profile caster");
        return CampaignSummonProfile{spell, 2};
      },
      [](const CampaignSummonTask &t, const CampaignSummonProfile &profile) {
        check(t.candidate->spell == profile.species && t.hostile == 91,
              "summon base score uses the current choice and prepared context");
        return 0.5;
      },
      [](Id root) {
        check(root == 81, "summon friendly group identity");
        return std::vector<unsigned>{3, 3, 3, 4};
      },
      [&](Id) -> const CampaignSummonCaster & { return caster; },
      [] { return std::vector<Id>{1, 2}; },
      [&](Id id) { return actors.at(id); },
      [](Id target, Id casterId) { return target != casterId; },
      [](Id id, unsigned, unsigned count, float input, float score) {
        check(id == 0 && input == 55 && count == 1, "summon lower final scorer inputs");
        return score;
      }};
  int budget = 1;
  check(!nextCampaignSummonCandidate(task, 16, budget, s) &&
            budget == 1 && task.cursor == 0, "summon deadline beyond equality");
  auto score = nextCampaignSummonCandidate(task, 15, budget, s);
  check(score && std::abs(*score - 0.299f) < 1e-6f && budget == -1 &&
            task.candidate->spell == 3 && task.candidate->wait == 5 && task.cursor == 1,
        "summon capacity, surplus, visible-hostile penalty, deadline equality and count debit");
  saveCampaignSummonWinner(task);
  score = nextCampaignSummonCandidate(task, 15, budget, s);
  check(score && std::abs(*score - 0.675f) < 1e-6f && budget == -3 && task.winner->spell == 3 &&
            task.candidate->spell == 4 && task.cursor == 2,
        "summon deficit bonus and independent saved choice");
  auto random = seedRandom(919);
  task.issued = true;
  const int lifetime = installCampaignSummonLifetime(task, random, [](Id id) {
    check(id == 0, "summon saves current caster order");
    return std::array<std::uint32_t, 5>{5, 6, 7, 8, 9};
  });
  check(lifetime >= 25 && lifetime < 50 && !task.issued &&
            task.savedOrder == std::array<std::uint32_t, 5>{5, 6, 7, 8, 9},
        "summon installs lifetime, order and cleared latch");

  CampaignSummonExecutionState state;
  CampaignSummonExecutionServices x;
  x.dimensions = {64, 64, 16};
  x.actor = [&](Id id) { return actors.at(id); };
  int wait = 1, items = 0, submits = 0, queries = 0, adjusts = 0, memoryReads = 0, releases = 0;
  unsigned branch = 0;
  Cell chosen;
  x.wait = [&](Id id, unsigned spell, unsigned count) {
    check(id == 0 && spell == 3 && count == 1, "summon uses saved choice for readiness");
    return wait;
  };
  x.cost = [](unsigned) { return 10u; };
  x.useManaItem = [&](Id) { ++items; };
  x.hostile = s.hostile;
  x.midpoint = [](unsigned) { return true; };
  x.ownerEnabled = [](unsigned owner) { return owner == 3 || owner == 5; };
  x.commander = [](unsigned owner) -> std::optional<Id> {
    return owner == 3 ? std::optional<Id>(2) : std::nullopt;
  };
  x.adjust = [&](Id, Cell &point) { ++adjusts; point.x = (point.x + 1) % 64; return true; };
  x.castAllowed = [&](Id id, unsigned spell, Cell from, Cell to) {
    check(id == 0 && spell == 3 && from == Cell{1, 1, 0}, "summon cast query fields");
    ++queries;
    if (branch == 1)
      return to == Cell{3, 7, 0};
    if (branch == 2)
      return to == Cell{0, 3, 1};
    return to == Cell{0, 5, 2};
  };
  x.terrainCenter = [](Cell) { return Cell{5,6,7}; };
  x.memory = [](unsigned owner, int tick) {
    check(owner == 1 && tick == 18, "summon memory receives owner and tick");
    return CampaignSummonMemory{52, true};
  };
  x.nextMemory = [&](Id root, std::size_t &cursor) -> std::optional<Cell> {
    check(root == 52, "summon uses acquired memory root");
    ++memoryReads;
    if (cursor++ == 0)
      return Cell{1, 13, 0};
    return std::nullopt;
  };
  x.releaseMemory = [&](Id root) { check(root == 52, "summon releases memory root"); ++releases; };
  x.submit = [&](const CampaignSummonCast &cast) {
    check(!task.issued && cast.caster == 0 && cast.spell == 3 && cast.count == 1,
          "summon submits the winning spell before setting issued");
    chosen = cast.finePosition;
    ++submits;
  };
  check(executeCampaignSummonTask(task, state, 18, x) && items == 0 && submits == 0,
        "summon waits before using an item");
  wait = 0;
  check(executeCampaignSummonTask(task, state, 18, x) && items == 1 && submits == 0,
        "summon consumes mana item and yields");
  actors[0].manaFixed = 10 * 256;
  check(executeCampaignSummonTask(task, state, 18, x) && task.issued &&
            chosen == Cell{5,166,39} && submits == 1 && queries == 1,
        "summon recent hostile placement and terrain center translation");
  check(executeCampaignSummonTask(task, state, 18, x) && submits == 1,
        "summon issued latch suppresses repeat cast");
  task.issued = false;
  actors[0].recentAttacker.reset();
  branch = 2;
  check(executeCampaignSummonTask(task, state, 18, x) && state.ownerCursor == 6 &&
            chosen == Cell{5,102,23} && submits == 2 && memoryReads == 0,
        "summon wraps commander midpoint and fetches next enabled owner");
  task.issued = false;
  branch = 1;
  check(executeCampaignSummonTask(task, state, 18, x) && submits == 3 && releases == 1 &&
            memoryReads == 2 && chosen == Cell{101,230,7},
        "summon retries memory tile, advances once after success and releases memory");
  task.issued = false;
  branch = 3;
  check(executeCampaignSummonTask(task, state, 18, x) && submits == 4 &&
            releases == 2 && chosen == actors[0].finePosition,
        "summon falls back to caster fine position after all probes miss");
}
} // namespace

int main() try {
  effectJourney();
  itemAndCell();
  summon();
  std::cout << "portable campaign continuation: " << checks << " checks\n";
  return 0;
} catch (const std::exception &error) {
  std::cerr << error.what() << '\n';
  return 1;
}
