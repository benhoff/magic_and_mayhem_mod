#include "../reconstruction/creature-ai/brain_inference.hpp"
#include "../reconstruction/creature-ai/owner_campaign_tasks.hpp"
#include "../reconstruction/creature-ai/owner_planner.hpp"

#include <algorithm>
#include <array>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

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
  return x * x + y * y + z * z;
}

CampaignTaskPreparationServices preparation() {
  return {
      [](unsigned, unsigned) { return -1; },
      [](Id) { return true; },
      [](Id) { return true; },
      [](Id) { return false; },
      [](Id) { return true; },
      [](Id) { return true; },
      [](unsigned) -> std::optional<Id> { return 42; },
      [](Id) { return false; },
      [](Id id) { return id + 10; },
      [](Id id) { return id + 20; },
      [](int tick, unsigned kind, Id) { return tick + int(kind); },
  };
}

void preparationAndSave() {
  const CampaignTaskSource source{4, 0, false, false, {}};
  auto services = preparation();
  CampaignCellTask cellTask;
  unsigned count = 8;
  CampaignCellPreparationServices cells{
      [](Id) -> Cell { return {}; },
      [](Id) -> Cell { return {}; },
      distance,
      [&] { return count; },
      [](unsigned, int tick, bool force) {
        check(tick == 20 && force, "kind 8 force-refresh");
        return Id(13);
      },
      [] { return Id(14); },
  };
  prepareCampaignCellTask(cellTask, source, 20, services, cells);
  check(cellTask.prepared.eligible && cellTask.prepared.hasWizard &&
            cellTask.prepared.fresh && cellTask.prepared.deadline == 28 &&
            cellTask.prepared.context == 14 && cellTask.observations == 13 &&
            cellTask.cellIndex == -1,
        "kind 8 successful preparation");
  check(cellTask.cellOrder == std::vector<Id>{1, 2, 3, 4, 5, 6, 7, 0},
        "kind 8 pinned shortsort equality permutation");
  count = 9;
  prepareCampaignCellTask(cellTask, source, 20, services, cells);
  check(cellTask.cellOrder == std::vector<Id>{4, 1, 2, 3, 0, 5, 6, 7, 8},
        "kind 8 pinned quicksort equality permutation");
  cells.cellPosition = [](Id id) {
    return Cell{int((id * 3) % 7), int(id % 2), 0};
  };
  for (count = 0; count <= 15; ++count) {
    prepareCampaignCellTask(cellTask, source, 20, services, cells);
    check(std::is_sorted(cellTask.cellOrder.begin(), cellTask.cellOrder.end(),
                         [&](Id a, Id b) {
      return distance(cells.cellPosition(a), {}) < distance(cells.cellPosition(b), {});
    }), "kind 8 cell distance ordering");
  }
  cellTask.candidate = {2, {-1, 3, 6}, 17, 88, {123, -99}};
  saveCampaignCellWinner(cellTask);
  cellTask.candidate.features.clear();
  check(cellTask.winner.cell == 2 && cellTask.winner.position == Cell{-1, 3, 6} &&
            cellTask.winner.risk == 17 && cellTask.winner.duration == 88 &&
            cellTask.winner.features == std::vector<int>{123, -99},
        "kind 8 winner independent of scratch");

  CampaignEffectTask itemTask;
  prepareCampaignItemTask(itemTask, source, 20, services);
  check(itemTask.prepared.eligible && itemTask.prepared.fresh &&
            itemTask.prepared.deadline == 29 && itemTask.prepared.cursor == 14 &&
            itemTask.prepared.context == 24, "kind 9 successful preparation");
  itemTask.candidate = {17, 42, -6, 100, {1, 2, 3}};
  saveCampaignItemWinner(itemTask);
  itemTask.candidate = {};
  check(itemTask.winner.source == 17 && itemTask.winner.effect == 42 &&
            itemTask.winner.risk == -6 && itemTask.winner.duration == 100 &&
            itemTask.winner.features == std::vector<int>{1, 2, 3}, "kind 9 winner");
  services.hasWizard = [](Id) { return false; };
  prepareCampaignItemTask(itemTask, source, 30, services);
  check(!itemTask.prepared.eligible && itemTask.prepared.deadline == 29,
        "kind 9 needs a wizard and preserves setup on refusal");

  count = 15;
  services.distressed = [](Id) { return true; };
  prepareCampaignCellTask(cellTask, source, 20, services, cells);
  check(cellTask.prepared.eligible && !cellTask.prepared.hasWizard,
        "kind 8 ordinary source bypasses wizard distress");
  prepareCampaignItemTask(itemTask, source, 30, services);
  check(!itemTask.prepared.eligible, "kind 9 still refuses");
}

void cellOrderingSignature() {
  CampaignCellTask task;
  auto services = preparation();
  const CampaignTaskSource source{4, 0, false, false, {}};
  unsigned count = 0, seed = 0;
  CampaignCellPreparationServices cells{
      [](Id) -> Cell { return {}; },
      [&](Id id) -> Cell { return {int((id * (seed + 3) + id * id + seed) % 11), 0, 0}; },
      distance,
      [&] { return count; },
      [](unsigned, int, bool) { return Id(13); },
      [] { return Id(14); },
  };
  std::uint32_t signature = 2166136261u;
  for (; seed < 32; ++seed) {
    for (count = 0; count <= 15; ++count) {
      prepareCampaignCellTask(task, source, 20, services, cells);
      for (Id id : task.cellOrder)
        signature = (signature ^ id) * 16777619u;
    }
  }
  std::cout << "cell ordering signature " << signature << '\n';
}

void effectWinnerAcrossSlices() {
  const CampaignTaskSource source{7, 0, false, false, {}};
  CampaignEffectTask task;
  auto services = preparation();
  services.hasWizard = [](Id) { return false; };
  services.offSpecialCells = [](Id) { return false; };
  services.singletonWizardReady = [](Id) { return true; };

  OwnerTaskSelection selection;
  RandomState random = seedRandom(7);
  unsigned cursor = 0, prepares = 0, completions = 0;
  OwnerTaskSelectionServices selector{
      1, true,
      [&](unsigned) {
        ++prepares;
        prepareCampaignEffectTask(task, source, 20, services);
      },
      [&](unsigned, int &budget) -> std::optional<float> {
        if (!task.prepared.eligible || budget < 1 || cursor == 2)
          return {};
        task.candidate = cursor == 0
            ? CampaignEffectCandidate{9, 31, 8, 74, {7, 12, 17}}
            : CampaignEffectCandidate{8, 41, 9, 33, {9}};
        --budget;
        return cursor++ == 0 ? 0.8f : 0.3f;
      },
      [&](unsigned) { saveCampaignEffectWinner(task); },
      [&] { ++completions; },
  };
  int budget = 2;
  check(advanceOwnerTaskSelection(selection, budget, random, selector) &&
            !selection.reset && budget == 0, "kind 13 save before budget yield");
  budget = 2;
  check(!advanceOwnerTaskSelection(selection, budget, random, selector) &&
            selection.reset && prepares == 1 && completions == 1,
        "kind 13 weaker resumed candidate leaves winner");
  check(task.prepared.eligible && !task.prepared.hasWizard && task.prepared.fresh &&
            task.prepared.cursor == 17 && task.prepared.context == 27 &&
            task.prepared.deadline == 33 && task.winner.source == 9 &&
            task.winner.effect == 31 && task.winner.risk == 8 &&
            task.candidate.effect == 41, "kind 13 saved setup and selection");
  const auto lifetime = installCampaignEffectLifetime(task, [&](unsigned kind, const auto &features) {
    check(kind == 13 && features == std::vector<int>{7, 12, 17},
          "kind 13 registers winner features");
    return Id(115);
  });
  check(lifetime == 74 && task.featureRegistration == 115, "kind 13 returns winner lifetime");
}

struct Command {
  const char *name;
  Id actor;
  Cell pos;
  bool flag;
};

struct World {
  std::array<CampaignTaskActor, 4> actors{};
  std::vector<Command> commands;
  bool danger = false, distress = false, competing = false, live = true;

  CampaignTaskExecutionServices services() {
    CampaignTaskExecutionServices s;
    s.dimensions = {64, 64, 64};
    s.actors = [](Id src) {
      return src == 3 ? std::vector<Id>{0} : std::vector<Id>{0, 1, 2};
    };
    s.actor = [&](Id id) { return actors.at(id); };
    s.otherTaskKind = [&](Id id) -> std::optional<unsigned> {
      return id == 0 && competing ? 6 : 59;
    };
    s.busy = [](Id) { return false; };
    s.stationary = [](Id id) { return id == 2; };
    s.retreat = [](Id) { return true; };
    s.riskRejected = [&](Id, int) { return danger; };
    s.commander = [](unsigned) -> std::optional<Id> { return 3; };
    s.distressed = [&](Id) { return distress; };
    s.distanceSquared = distance;
    s.movementAdjustment = [](Id) { return true; };
    s.stop = [&](Id id, bool flag) { commands.push_back({"stop", id, {}, flag}); };
    s.move = [&](Id id, Cell pos, bool flag) { commands.push_back({"move", id, pos, flag}); };
    return s;
  }
};

void itemExecution() {
  World world;
  world.actors[0].position = {8, 7, 6};
  world.actors[1].queued = {13, 7, 6};
  auto services = world.services();
  CampaignEffectTask task;
  task.source = 1;
  task.winner = {3, 5, 99, 10, {}};
  const auto effect = [&](Id id) {
    check(id == 5, "kind 9 effect identity");
    return CampaignTaskEffect{world.live, {-1, 65, -3}};
  };
  int budget = 4;
  check(executeCampaignItemTask(task, budget, services, effect) && budget == -4 &&
            world.commands.size() == 2 && world.commands[0].actor == 0 &&
            world.commands[0].pos == Cell{63, 1, -3} && world.commands[0].flag &&
            world.commands[1].actor == 2 && world.commands[1].pos == Cell{8, 7, 6},
        "kind 9 wrapped target, follower, inclusive near test and budget");
  world.commands.clear();
  world.competing = true;
  world.actors[2].movementLocked = true;
  check(executeCampaignItemTask(task, budget, services, effect) && world.commands.empty(),
        "kind 9 competing leader and locked follower");
  world.distress = true;
  check(!executeCampaignItemTask(task, budget, services, effect) && world.commands.empty(),
        "kind 9 distress returns without stop");
  world.distress = false;
  world.live = false;
  check(!executeCampaignItemTask(task, budget, services, effect) &&
            world.commands.size() == 1 && world.commands[0].actor == 0 &&
            world.commands[0].flag && std::string(world.commands[0].name) == "stop",
        "kind 9 expired target stops its saved leader");
}

void cellExecution() {
  World world;
  world.actors[0].position = {12, 12, 1};
  world.actors[1].position = {31, 31, 1};
  world.actors[2].position = {32, 32, 1};
  world.actors[0].kind = 3;
  world.actors[0].power = 100;
  world.actors[0].priority = 1;
  auto services = world.services();
  bool lost = true, observation = false;
  unsigned releases = 0;
  std::vector<bool> placement;
  CampaignCellExecutionServices cell;
  cell.cellLost = [&](unsigned, Id id) { return id == 9 && lost; };
  cell.hasWizard = [](Id) { return true; };
  cell.allReady = [](Id) { return true; };
  cell.observations = [](unsigned, int, bool force) {
    check(!force, "kind 8 execution uses cached observations");
    return Id(77);
  };
  cell.observationsInOrder = [&](Id) {
    return observation ? std::vector<Id>{12, 11} : std::vector<Id>{};
  };
  cell.observationPosition = [](Id) { return Cell{10, 10, 0}; };
  cell.refreshObservation = [](Id id) { check(id == 12, "kind 8 observation ties keep first"); };
  cell.releaseObservations = [&](Id id) {
    check(id == 77, "kind 8 cached observation release");
    ++releases;
  };
  cell.observationHasMembers = [](Id) { return true; };
  cell.sourceLeaves = services.actors;
  cell.leafCount = [](Id) { return 3; };
  cell.availableRangedActions = [](Id) { return 0; };
  cell.relatedActor = [](Id) -> std::optional<Id> { return {}; };
  cell.adjustStand = [&](Id, Cell pos, bool first) {
    placement.push_back(first);
    return pos;
  };
  cell.follow = [&](Id actor, Id target) {
    world.commands.push_back({"follow", actor, {int(target), 0, 0}, false});
  };
  CampaignCellTask task;
  task.source = 1;
  task.winner = {9, {10, 10, 0}, 9, 10, {}};
  int budget = 35;
  check(!executeCampaignCellTask(task, 23, budget, services, cell) &&
            budget == 27 && world.commands.size() == 3 &&
            world.commands[0].flag && !world.commands[2].flag,
        "kind 8 lost cell stops whole source, stationary stop differs");
  lost = false;
  world.commands.clear();
  check(executeCampaignCellTask(task, 23, budget, services, cell) && budget == 19 &&
            world.commands.size() == 3 && placement == std::vector<bool>{true, false, false} &&
            world.commands.front().actor == 0 && world.commands.front().pos == Cell{10, 10, 1} &&
            releases == 1, "kind 8 loose placement and first-move latch");
  world.commands.clear();
  placement.clear();
  observation = true;
  check(executeCampaignCellTask(task, 23, budget, services, cell) && budget == 11 &&
            world.commands.size() == 3 && world.commands.front().actor == 0 &&
            std::string(world.commands[1].name) == "follow" &&
            std::string(world.commands[2].name) == "follow" && releases == 2,
        "kind 8 observation formation orders");
}

void summonPreparation() {
  CampaignSummonTask task;
  const CampaignTaskSource source{5, 1, false, false, 8};
  CampaignSummonCaster wizard{3, 5, 7, 1, 4, 12, {0, 21, 22, 23, 24, 7, 21}};
  std::vector<unsigned> queried;
  CampaignSummonPreparationServices s{
      [&](Id id) -> const CampaignSummonCaster & {
        if (id != 8)
          throw std::runtime_error("kind 15 caster identity");
        return wizard;
      },
      [&](Id, unsigned spell, unsigned count) {
        check(count == 1, "kind 15 readiness count");
        queried.push_back(spell);
        return spell == 7 ? std::numeric_limits<int>::max() : int(spell) - 6;
      },
      [](unsigned owner) { return Id(owner + 10); },
      [](unsigned owner) { return Id(owner + 20); },
      [](Id root) { return root + 30; },
      [](Id friendly, Id hostile, const auto &features) {
        check(friendly == 13 && hostile == 23 && features[0].feature == -1 &&
                  features[0].weight == 4 && features[5].feature == 63 &&
                  features[5].weight == 2, "kind 15 original population feature arguments");
        return 0.75f;
      },
      [](int tick, unsigned kind, Id id) { return tick + int(kind + id); },
  };
  task.cursor = 12;
  prepareCampaignSummonTask(task, source, 100, s);
  check(queried == wizard.spells && task.caster == 8 && task.cursor == 0 &&
            task.context == 42 && task.deadline == 120 && task.populationScore == 0.75f &&
            task.choices.size() == 3 && task.choices[0].spell == 21 &&
            task.choices[1].spell == 23 && task.choices[1].wait == 17 &&
            task.choices[2].spell == 21,
        "kind 15 equality threshold, readiness order, species filter and duplicate retention");
  wizard.successes = 0;
  queried.clear();
  prepareCampaignSummonTask(task, source, 200, s);
  check(queried.empty() && task.choices.empty() && task.cursor == 0 &&
            task.deadline == 120, "kind 15 near-capacity refusal preserves deadline");
}

void upperBandPlannerTimedAndBrainInferenceStore() {
  // 1-2KB #39 G02 (0x0042857c): advanceOwnerTaskSelection timedBudgetExpired yield
  {
    OwnerTaskSelection sel;
    RandomState rng = seedRandom(11);
    std::array<unsigned, 2> perEvalCalls{0u, 0u};
    unsigned finishes = 0, saves = 0;
    OwnerTaskSelectionServices svc{
        2, true,
        [](unsigned) {},
        [&](unsigned idx, int &budget) -> std::optional<float> {
          if (perEvalCalls[idx] >= 1u)
            return {};
          --budget;
          ++perEvalCalls[idx];
          return idx == 0u ? 0.4f : 0.7f;
        },
        [&](unsigned) { ++saves; },
        [&] { ++finishes; },
    };
    int budget = 100; // plenty of count budget, but timed callback expires after evaluator 0
    unsigned timerChecks = 0;
    const bool saved1 = advanceOwnerTaskSelection(
        sel, budget, rng, svc, 0.0f, true, false,
        [&]() { return ++timerChecks >= 2u; });
    check(saved1 && !sel.reset && sel.evaluator == 0u && perEvalCalls[0] == 1u &&
              perEvalCalls[1] == 0u && saves == 1u && finishes == 0u,
          "0x0042857c timed budget yield interrupts sweep before evaluator 1");
    // Resume with non-expiring timer evaluates evaluator 1 and finishes cleanly
    const bool saved2 = advanceOwnerTaskSelection(
        sel, budget, rng, svc, 0.0f, true, false, []() { return false; });
    check(saved2 && sel.reset && perEvalCalls[1] == 1u && saves == 2u && finishes == 1u,
          "0x0042857c resumed timed sweep completes remaining evaluator");
  }

  // 1-2KB #47 G01/G02 (0x004766b0): Brain::Infer lazy insert + dimension mismatch rebuild
  {
    std::map<unsigned, BrainInferenceModel> store;
    const std::vector<std::int32_t> f3{10, 20, 30};
    const auto lazy = inferOwnerTaskWithModelStore(42u, f3, store, 3u);
    check(lazy.lazyInserted && !lazy.rebuiltOnDimensionMismatch &&
              lazy.probabilities.size() == 3u && store.count(42u) == 1u &&
              store.at(42u).dimension == 3u,
          "0x004767c2 lazily inserts default untrained model for missing key");

    const auto hit = inferOwnerTaskWithModelStore(42u, f3, store, 3u);
    check(!hit.lazyInserted && !hit.rebuiltOnDimensionMismatch &&
              hit.probabilities.size() == 3u,
          "0x004766b0 reuses matching-dimension model without rebuild");

    const std::vector<std::int32_t> f5{1, 2, 3, 4, 5};
    const auto rebuilt = inferOwnerTaskWithModelStore(42u, f5, store, 3u);
    check(!rebuilt.lazyInserted && rebuilt.rebuiltOnDimensionMismatch &&
              rebuilt.probabilities.size() == 3u && store.at(42u).dimension == 5u,
          "0x0047674c rebuilds model in-place when feature dimension changes");
  }

  // Compiled sparse BrainInferenceModel must match inferOwnerTask bit-for-bit.
  {
    BrainInferenceModel m;
    m.key = 6u;
    m.dimension = 6u;
    m.layers.resize(3u);
    for (unsigned li = 0u; li < 3u; ++li) {
      auto &l = m.layers[li];
      l.observations = 10.0f + float(li) * 5.0f;
      l.outside = 0.5f;
      l.nodes.resize(m.dimension);
      for (unsigned i = 0u; i < m.dimension; ++i) {
        l.nodes[i].fill(0.0f);
        l.nodes[i][0] = 0.0f;
        l.nodes[i][1] = 10.0f;
        for (unsigned b = 0u; b < 10u; ++b)
          l.nodes[i][b + 2u] = (i == 2u && b == 0u) ? 0.0f : (0.1f * float(b + 1u) - 0.35f * float(li));
      }
      l.matrix.assign(m.dimension * m.dimension, 0.0f);
      for (unsigned r = 0u; r < m.dimension; ++r)
        for (unsigned c = 0u; c < m.dimension; ++c)
          if ((r + c + li) % 2u == 0u)
            l.matrix[r * m.dimension + c] = 0.25f * float(int(r) - int(c) + 1) * (li == 1u ? -1.0f : 1.0f);
    }
    const auto compiled = compileBrainInference(m);
    const std::vector<std::int32_t> feats{0, 4, 0, 9, 15, -2};
    const auto ref = inferOwnerTask(m, feats);
    const auto fast = inferOwnerTaskCompiled(compiled, feats.data(), feats.size());
    check(ref == fast, "compiled sparse brain inference matches reference bit-for-bit");
  }
}
} // namespace

int main() try {
  preparationAndSave();
  cellOrderingSignature();
  effectWinnerAcrossSlices();
  itemExecution();
  cellExecution();
  summonPreparation();
  upperBandPlannerTimedAndBrainInferenceStore();
  std::cout << "owner campaign tasks: " << checks << " checks\n";
} catch (const std::exception &e) {
  std::cerr << e.what() << '\n';
  return 1;
}
