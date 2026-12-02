#include "owner_kind6_planning.hpp"

#include "owner_group_features.hpp"
#include "ownership_helpers.hpp"
#include "regional_danger.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace mnm::reconstruction::combat {
namespace {

constexpr int preparationWindow = 22;
constexpr unsigned primaryBrain = 0;

OwnerKind6Candidate makeCandidate(const OwnerKind6PlanningInput &in,
                                  const OwnerKind6EvaluatorState &state,
                                unsigned root, RandomState &random) {
  const auto &target = state.groups.nodes.at(root);
  std::vector<OwnerPlannerActor> enemies;
  std::vector<OwnerTask6FeatureActor> featureTargets;
  for (const int key : ownerGroupKeys(state.groups, root)) {
    const auto &records = in.knowledge.records[in.sourceOwner];
    const auto observation = std::find_if(
        records.begin(), records.end(),
        [key](const auto &row) { return row.memory.key == key; });
    if (observation == records.end() || !observation->planning)
      throw std::invalid_argument("kind-6 observation missing feature input");
    if (in.featureInputs)
      featureTargets.push_back({*observation->planning, in.featureInputs->memory.at(key)});
    else
      enemies.push_back(*observation->planning);
  }
  std::vector<std::int32_t> features;
  features.reserve(72);
  const auto endpoint = std::find_if(
      state.probe.search.records.begin(), state.probe.search.records.end(),
      [&](const auto &row) { return row.node == target.region; });
  if (endpoint == state.probe.search.records.end())
    throw std::invalid_argument("kind-6 probe missing endpoint");
  const auto movement = neighbor_movement(endpoint->movement);
  const int travel = ownerTaskTravelTime(movement.accumulated_cost, in.source.speed);
  auto nextRandom = random;
  const int duration = ownerTask6Duration(nextRandom, travel);
  const auto prefix = in.featureInputs
      ? hostileTask6FeaturePrefix({in.source, in.featureInputs->source}, featureTargets,
                                 in.dimensions, duration, in.featureInputs->world)
      : hostileTaskGroupFeatures({in.source}, enemies, in.dimensions);
  features.insert(features.end(), prefix.begin(), prefix.end());
  const auto danger = [&](int region) { return in.regionDanger.at(region); };
  features.insert(features.end(),
                  {int(std::sqrt(static_cast<long double>(target.uncertaintySquared))),
                   travel, movement.unknown_18, danger(target.region), 0});
  int risk = 0;
  for (const int region : state.probe.path)
    risk = std::max(risk, danger(region));
  const auto p = inferOwnerTask(in.model, features);
  const float score = ownerTaskValue({p[0], p[1], p[2]}, in.scoreWeights, in.scorePercent);
  random = nextRandom;
  return {root, risk, duration, std::move(features), score};
}

void validateInput(const OwnerKind6PlanningInput &in) {
  if (in.admission.brain != primaryBrain || in.admission.singletonWizardReady ||
      in.sourceOwner >= in.knowledge.records.size() ||
      (in.featureInputs && (in.featureInputs->source.mana.owner != in.sourceOwner ||
                           isWizardKind(in.featureInputs->source.mana.kind))) ||
      in.tick < 0 || in.tick > std::numeric_limits<int>::max() - preparationWindow ||
      in.regions.size() > 4096 || in.regions.size() != in.regionDanger.size() ||
      in.sourceRegion < 0 || std::size_t(in.sourceRegion) >= in.regions.size() ||
      in.model.key != 6 || in.model.dimension != 72 || in.model.layers.size() != 3)
    throw std::invalid_argument("ordinary kind-6 planning domain");
}

} // namespace

void prepareOwnerKind6Evaluator(OwnerKind6EvaluatorState &state,
                               const OwnerKind6PlanningInput &in) {
  validateInput(in);
  OwnerKind6EvaluatorState prepared;
  prepared.deadline = in.tick + preparationWindow;
  prepared.eligible = admitOwnerTask6(in.admission);
  if (prepared.eligible) {
    buildOwnerMemoryGroups(
        prepared.groups, in.knowledge, in.sourceOwner, in.tick, true, in.dimensions, in.allied,
        {[&](int a, int b, int &middle) {
           return regionalDangerCenter(in.regions, a, b, {4, 1, 1, 3, 0, 0, 0},
                                       in.dimensions, middle);
         },
         [](Cell, Cell) -> bool {
           throw std::invalid_argument("kind-6 grouping needs assigned regions");
         }});
    if (in.featureInputs) {
      for (const auto &node : prepared.groups.nodes)
        if (node.memoryKey >= 0 && !in.featureInputs->memory.count(node.memoryKey))
          throw std::invalid_argument("kind-6 missing target resource observation");
    }
    prepared.eligible = !prepared.groups.nodes.front().children.empty();
  }
  state = std::move(prepared);
}

std::optional<OwnerKind6Candidate> nextOwnerKind6Candidate(
    OwnerKind6EvaluatorState &state, const OwnerKind6PlanningInput &in,
    int &budget, RandomState &random) {
  validateInput(in);
  if (budget < 0)
    throw std::invalid_argument("kind-6 count budget");
  if (!state.eligible)
    return {};

  const auto &roots = state.groups.nodes.at(0).children;
  while (state.cursor < roots.size() && in.tick <= state.deadline) {
    const unsigned root = roots[state.cursor];
    const auto &target = state.groups.nodes.at(root);
    if (target.region < 0 || std::size_t(target.region) >= in.regions.size() ||
        !in.regions[target.region].parameter)
      throw std::invalid_argument("kind-6 target needs an assigned region");

    RegionalQuery query;
    query.movement = in.movement;
    RegionalServices lower;
    lower.danger = [&](int region) { return in.regionDanger.at(region); };
    const auto result = advanceOwnerTaskProbe(state.probe, in.regions, in.sourceRegion,
                                             target.region, query, in.dimensions,
                                             budget, lower);
    if (result == OwnerTaskProbeResult::pending)
      return {};

    if (result == OwnerTaskProbeResult::reached) {
      auto candidate = makeCandidate(in, state, root, random);
      ++state.cursor;
      state.probe = {};
      return candidate;
    }
    ++state.cursor;
    state.probe = {};
  }
  return {};
}

std::optional<OwnerKind6Install> advanceOwnerKind6Planning(
    OwnerKind6PlanningState &state, const OwnerKind6PlanningInput &in,
    const OwnerPreviousTask *previous, int &budget, RandomState &random) {
  validateInput(in);
  if (budget < 0)
    throw std::invalid_argument("kind-6 count budget");

  if (state.selection.reset) {
    state.selection.value = -2;
    state.selection.selected = -1;
    state.selection.ties = 0;
    state.winner.reset();
  }

  std::optional<OwnerKind6Candidate> candidate;
  OwnerTaskSelectionServices services;
  services.count = 1;
  services.prepare = [&](unsigned) { prepareOwnerKind6Evaluator(state.evaluator, in); };
  services.next = [&](unsigned, int &remaining) -> std::optional<float> {
    candidate = nextOwnerKind6Candidate(state.evaluator, in, remaining, random);
    if (candidate)
      return candidate->score;
    return {};
  };
  services.save = [&](unsigned) { state.winner = std::move(candidate); };
  services.finish = [] {};
  advanceOwnerTaskSelection(state.selection, budget, random, services);
  if (!state.selection.reset || !state.winner ||
      !replaceOwnerTask(state.selection.value, previous, in.tick, in.replacement))
    return {};

  if (state.winner->duration > std::numeric_limits<int>::max() - in.tick)
    throw std::invalid_argument("ordinary kind-6 expiry overflow");
  OwnerPreviousTask task;
  task.started = in.tick;
  task.expires = in.tick + state.winner->duration;
  task.value = state.selection.value;
  task.weighted = state.selection.weighted;
  return OwnerKind6Install{{state.evaluator.groups, state.winner->target, state.winner->risk},
                           state.winner->features, task};
}

} // namespace mnm::reconstruction::combat
