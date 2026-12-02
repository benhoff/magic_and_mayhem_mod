#include "../protocols/include/mnm/owner_kind6_v1.h"
#include "../reconstruction/creature-ai/owner_kind6_planning.hpp"
#include "summon_worker_transport.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace m = mnm::reconstruction::combat;
namespace {
using Clock = std::chrono::steady_clock;

int signedWord(std::uint32_t value) {
  return value <= 0x7fffffffu ? int(value) : -1 - int(~value);
}

float number(std::uint32_t value) {
  static_assert(sizeof(float) == sizeof(value) && std::numeric_limits<float>::is_iec559);
  float result;
  std::memcpy(&result, &value, sizeof(result));
  return result;
}

void require(bool valid) {
  if (!valid)
    throw std::invalid_argument("invalid kind-6 input");
}

m::Cell cell(const std::uint32_t (&xyz)[3]) {
  return {signedWord(xyz[0]), signedWord(xyz[1]), signedWord(xyz[2])};
}

m::OwnerPlannerActor actorStats(const MnmKind6Actor &actor) {
  m::OwnerPlannerActor result;
  result.position = cell(actor.xyz);
  result.speed = signedWord(actor.speed);
  result.power = signedWord(actor.power);
  result.bravery = signedWord(actor.bravery);
  result.defense5c5 = signedWord(actor.defense);
  result.factor5a9 = signedWord(actor.factor_a);
  result.factor5ad = signedWord(actor.factor_b);
  result.danger = signedWord(actor.danger);
  std::transform(std::begin(actor.values), std::end(actor.values), result.combatValue.begin(), signedWord);
  result.flag104 = actor.obscured != 0;
  result.physical = actor.grounded != 0;
  return result;
}

m::OwnerTask6ResourceActor actorResources(const MnmKind6Actor &actor) {
  m::OwnerTask6ResourceActor result;
  result.mana.kind = actor.kind;
  result.mana.owner = actor.owner;
  result.mana.value = actor.mana;
  result.mana.maximum = actor.max_mana;
  result.observedMana = actor.observed_mana;
  result.castingBlocked = actor.blocked != 0;
  result.health = signedWord(actor.health);
  result.maximumHealth = signedWord(actor.max_health);
  for (unsigned i = 0; i < result.mana.inventory.size(); ++i)
    if (actor.items[i])
      result.mana.inventory[i] = {0x13, actor.items[i], 0, 1};
  for (unsigned i = 0; i < result.knownSpells.size(); ++i)
    result.knownSpells[i] = actor.observed_spells[i] != 0;
  return result;
}

m::OwnerTask6FeatureWorld collectResources(const MnmKind6Resources &input) {
  m::OwnerTask6FeatureWorld world;
  world.manaRate = signedWord(input.rate);
  world.manaPeriod = signedWord(input.period);
  require(input.point_count <= MNM_KIND6_POINTS);
  for (unsigned i = 0; i < input.point_count; ++i)
    world.points.push_back({signedWord(input.points[i][0]), input.points[i][1] != 0});
  for (unsigned i = 0; i < 8; ++i) {
    require(input.producers[i] <= 125 - world.producers.size());
    for (unsigned j = 0; j < input.producers[i]; ++j)
      world.producers.push_back({i, true, true, true});
  }
  for (unsigned i = 0; i < world.spells.size(); ++i) {
    world.spells[i].cost = input.spells[i][0];
    std::transform(input.spells[i] + 1, input.spells[i] + 1 + MNM_KIND6_WEIGHTS,
                   world.spells[i].weights.begin(), signedWord);
  }
  return world;
}

m::BrainInferenceModel collectModel(const MnmKind6Request &input) {
  m::BrainInferenceModel model{6, MNM_KIND6_FEATURES, {}};
  for (const auto &source : input.layers) {
    m::BrainInferenceLayer layer;
    layer.observations = number(source.observations);
    layer.outside = number(source.outside);
    layer.nodes.resize(MNM_KIND6_FEATURES);
    layer.matrix.resize(MNM_KIND6_FEATURES * MNM_KIND6_FEATURES);
    for (unsigned i = 0; i < MNM_KIND6_FEATURES; ++i) {
      std::transform(std::begin(source.nodes[i]), std::end(source.nodes[i]), layer.nodes[i].begin(), number);
      std::transform(std::begin(source.matrix[i]), std::end(source.matrix[i]),
                     layer.matrix.begin() + i * MNM_KIND6_FEATURES, number);
    }
    model.layers.push_back(std::move(layer));
  }
  return model;
}

void collectRegions(const MnmKind6Request &input, std::vector<m::NavigationRegion> &graph,
                    std::vector<int> &danger) {
  for (unsigned i = 0; i < graph.size(); ++i) {
    const auto &source = input.regions[i];
    auto &region = graph[i];
    region.position = cell(source.xyz);
    region.parameter = source.parameter;
    danger[i] = signedWord(source.danger);
    for (unsigned j = 0; j < MNM_KIND6_EDGES; ++j) {
      const auto &edge = source.edges[j];
      auto &target = region.connections[j];
      target.cost = signedWord(edge.cost);
      target.destination = signedWord(edge.destination);
      require(!edge.cost || (target.cost > 0 && edge.destination < graph.size()));
      for (unsigned k = 0; k < target.clearance.size(); ++k) {
        const int byte = (edge.clearance[k / 4] >> (8 * (k % 4))) & 255;
        target.clearance[k] = std::int8_t(byte < 128 ? byte : byte - 256);
      }
    }
  }
}

std::uint32_t elapsed(Clock::time_point begin, Clock::time_point end) {
  using namespace std::chrono;
  const auto value = duration_cast<nanoseconds>(end - begin).count();
  return std::uint32_t(std::min<std::int64_t>(value, UINT32_MAX));
}

MnmKind6Reply evaluate(const MnmKind6Request &input, std::uint32_t ordinal) {
  const auto begin = Clock::now();
  MnmKind6Reply reply{};
  reply.ordinal = ordinal;
  require(input.owner < 8 && input.actor_count > 1 && input.actor_count <= MNM_KIND6_ACTORS &&
          input.region_count && input.region_count <= MNM_KIND6_REGIONS &&
          input.source_region < input.region_count && input.target_region < input.region_count &&
          input.uncertainty <= INT32_MAX && input.tick <= input.deadline && input.deadline <= INT32_MAX &&
          input.budget && input.budget <= INT32_MAX && input.random.left < MNM_KIND6_RANDOM &&
          input.random.right < MNM_KIND6_RANDOM && input.movement[4] <= 255 && input.movement[6] <= 1);
  for (auto size : input.dimensions)
    require(size && size <= 1024);
  std::vector<m::NavigationRegion> graph(input.region_count);
  std::vector<int> danger(input.region_count);
  collectRegions(input, graph, danger);
  const auto model = collectModel(input);
  const auto world = collectResources(input.resources);
  m::OwnerKind6ResourceInputs resources{world, actorResources(input.actors[0]), {}};
  m::OwnerKnowledge knowledge;
  m::OwnerKind6EvaluatorState state;
  state.eligible = true;
  state.deadline = signedWord(input.deadline);
  state.groups.nodes.resize(input.actor_count + 1);
  state.groups.nodes[0].children = {1};
  auto &target = state.groups.nodes[1];
  target.parent = 0;
  target.region = int(input.target_region);
  target.uncertaintySquared = signedWord(input.uncertainty);
  for (unsigned i = 1; i < input.actor_count; ++i) {
    require(input.actors[i].owner < 8);
    m::OwnerMemory row;
    row.memory.key = int(i);
    row.planning = actorStats(input.actors[i]);
    knowledge.records[input.owner].push_back(row);
    resources.memory.emplace(int(i), actorResources(input.actors[i]));
    state.groups.nodes[i+1].memoryKey = int(i);
    state.groups.nodes[i+1].parent = 1;
    target.children.push_back(i+1);
  }
  const auto &move = input.movement;
  const m::OwnerKind6PlanningInput snapshot{
      signedWord(input.tick), {int(input.dimensions[0]), int(input.dimensions[1]), int(input.dimensions[2])},
      {}, actorStats(input.actors[0]), int(input.source_region),
      {signedWord(move[0]), signedWord(move[1]), signedWord(move[2]), signedWord(move[3]),
       std::uint8_t(move[4]), signedWord(move[5]), std::uint8_t(move[6])},
      knowledge, graph, danger, {}, model,
      {number(input.score_weights[0]), number(input.score_weights[1]), number(input.score_weights[2])},
      signedWord(input.score_percent), {}, input.owner, &resources};
  m::RandomState random{};
  random.left = input.random.left;
  random.right = input.random.right;
  std::copy(std::begin(input.random.words), std::end(input.random.words), random.words.begin());
  int budget = signedWord(input.budget);
  const auto decoded = Clock::now();
  const auto candidate = m::nextOwnerKind6Candidate(state, snapshot, budget, random);
  const auto done = Clock::now();
  reply.decode_ns = elapsed(begin, decoded);
  reply.evaluate_ns = elapsed(decoded, done);
  // A yield or missed target leaves the engine's route containers entirely in
  // the original domain. Only a completed fresh target can be committed.
  if (!candidate || budget <= 0 || candidate->features.size() != MNM_KIND6_FEATURES)
    return reply;
  reply.accepted = MNM_KIND6_CANDIDATE;
  reply.budget = std::uint32_t(budget);
  reply.remaining = 20;
  reply.risk = std::uint32_t(candidate->risk);
  reply.lifetime = std::uint32_t(candidate->duration);
  static_assert(sizeof(reply.score) == sizeof(candidate->score));
  std::memcpy(&reply.score, &candidate->score, sizeof(reply.score));
  std::copy(candidate->features.begin(), candidate->features.end(), reply.features);
  reply.random.left = random.left;
  reply.random.right = random.right;
  std::copy(random.words.begin(), random.words.end(), std::begin(reply.random.words));
  return reply;
}
} // namespace

int main(int argc, char **argv) {
  return runSummonWorker<MnmKind6Channel>(argc, argv, MNM_KIND6_MAGIC, MNM_KIND6_VERSION,
      MNM_KIND6_REQUEST_LIMIT, [](MnmKind6Channel &wire, std::uint32_t ordinal) {
        try {
          wire.output = evaluate(wire.input, ordinal);
        } catch (const std::exception &) {
          wire.output = {};
          wire.output.ordinal = ordinal;
        }
      });
}
