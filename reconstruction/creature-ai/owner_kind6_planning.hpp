#pragma once

#include "brain_inference.hpp"
#include "owner_group_task.hpp"
#include "owner_task_lifecycle.hpp"
#include "owner_task6_feature_inputs.hpp"

#include <map>
#include "owner_task_probe.hpp"

namespace mnm::reconstruction::combat {

struct OwnerKind6ResourceInputs {
  const OwnerTask6FeatureWorld &world;
  OwnerTask6ResourceActor source;
  std::map<int, OwnerTask6ResourceActor> memory;
};

// Bounded ordinary singleton source with assigned regions. The optional
// feature snapshot binds resource values and casting targets for frozen memories.
struct OwnerKind6PlanningInput {
  int tick;
  Extent dimensions;
  OwnerTask6Admission admission;
  OwnerPlannerActor source;
  int sourceRegion;
  CreatureMovementParameters movement;
  const OwnerKnowledge &knowledge;
  // The shared search API permits traffic updates. With traffic penalties
  // disabled here, the region records are only read.
  std::vector<NavigationRegion> &regions;
  const std::vector<int> &regionDanger;
  std::array<std::array<std::uint8_t, 8>, 8> allied;
  const BrainInferenceModel &model;
  std::array<float, 3> scoreWeights;
  int scorePercent;
  OwnerReplacementPolicy replacement;
  unsigned sourceOwner = 0; // World owner row, independent of the primary brain ID.
  const OwnerKind6ResourceInputs *featureInputs = nullptr;
};

struct OwnerKind6EvaluatorState {
  OwnerMemoryGroups groups;
  OwnerTaskProbe probe;
  std::size_t cursor = 0;
  int deadline = 0;
  bool eligible = false;
};

struct OwnerKind6Candidate {
  // Index into the prepared evaluator's logical group forest.
  unsigned target;
  int risk, duration;
  std::vector<std::int32_t> features;
  float score;
};

void prepareOwnerKind6Evaluator(OwnerKind6EvaluatorState &,
                               const OwnerKind6PlanningInput &);
// A yield preserves the candidate cursor and probe. The caller owns the count
// budget and RNG shared by the enclosing evaluator selector.
std::optional<OwnerKind6Candidate> nextOwnerKind6Candidate(
    OwnerKind6EvaluatorState &, const OwnerKind6PlanningInput &, int &budget,
    RandomState &);

struct OwnerKind6PlanningState {
  OwnerTaskSelection selection;
  OwnerKind6EvaluatorState evaluator;
  std::optional<OwnerKind6Candidate> winner;
};

struct OwnerKind6Install {
  OwnerGroupTask target;
  std::vector<std::int32_t> savedFeatures;
  OwnerPreviousTask task;
};

// Single-evaluator direct-root composition. The returned install intent uses
// logical values. The caller registers the task, budget, RNG and continuation.
std::optional<OwnerKind6Install> advanceOwnerKind6Planning(
    OwnerKind6PlanningState &, const OwnerKind6PlanningInput &,
    const OwnerPreviousTask *, int &budget, RandomState &);

} // namespace mnm::reconstruction::combat
