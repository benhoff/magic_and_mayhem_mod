#include "owner_campaign_summon.hpp"
#include "owner_campaign_numeric.hpp"

#include <algorithm>

namespace mnm::reconstruction::combat {
namespace {
using Id = CampaignTaskId;
using namespace campaign_detail;

constexpr unsigned owners = 8;

bool visibleTo(const CampaignSummonActor &actor, unsigned owner) {
  return owner < owners && (actor.visibleTo & (1u << owner)) != 0;
}

float clampedScore(double score) {
  if (score > 1.0)
    return 1.f;
  const auto stored = float(score);
  // The original lower bound compares after storing to binary32, with the
  // unordered case taking the lower clamp as well.
  return stored >= -1.f ? stored : -1.f;
}

double product(double left, double right) {
  // Preserve the scalar rounding before a later addition on FMA hosts.
  volatile double result = left * right;
  return result;
}

bool seenEnemy(const CampaignSummonTask &task, unsigned spell,
               const CampaignSummonCandidateServices &s) {
  for (Id id : s.actorPool()) {
    const auto actor = s.actor(id);
    if (actor.health && actor.active && actor.status == 2 && actor.species == spell &&
        s.hostile(id, *task.caster) && visibleTo(actor, s.caster(*task.caster).owner))
      return true;
  }
  return false;
}

int halfway(int tile, int caster, int extent) {
  const int delta = wrap(signedWord(std::uint32_t(caster) - std::uint32_t(tile)), extent);
  const int nearest = delta > extent / 2 ? delta - extent : delta;
  return wrap(signedWord(std::uint32_t(tile) + std::uint32_t(nearest / 2)), extent);
}

Cell midpoint(const CampaignSummonTask &task, Cell point,
              const CampaignSummonExecutionServices &s) {
  if (!s.midpoint(task.winner->spell))
    return point;
  const auto caster = wrapped(s.actor(*task.caster).position, s.dimensions);
  const auto dz = signedWord(std::uint32_t(caster.z) - std::uint32_t(point.z));
  return {halfway(point.x, caster.x, s.dimensions.x),
          halfway(point.y, caster.y, s.dimensions.y),
          signedWord(std::uint32_t(point.z) + std::uint32_t(dz / 2))};
}

Cell toFine(Cell point, const CampaignSummonExecutionServices &s) {
  const Cell offset = s.terrainCenter(point);
  return {signedWord(std::uint32_t(point.x) * 32 + std::uint32_t(offset.x)),
          signedWord(std::uint32_t(point.y) * 32 + std::uint32_t(offset.y)),
          signedWord(std::uint32_t(point.z) * 16 + std::uint32_t(offset.z))};
}

bool allowed(const CampaignSummonTask &task, Cell tile,
             const CampaignSummonExecutionServices &s) {
  const auto source = wrapped(s.actor(*task.caster).position, s.dimensions);
  return s.castAllowed(*task.caster, task.winner->spell, source, tile);
}

std::optional<Cell> actorTarget(const CampaignSummonTask &task, Id target,
                                bool useMidpoint, const CampaignSummonExecutionServices &s) {
  const auto actor = s.actor(target);
  if (!actor.health || !s.hostile(target, *task.caster) ||
      !visibleTo(actor, s.actor(*task.caster).owner))
    return {};
  Cell tile = wrapped(actor.position, s.dimensions);
  if (useMidpoint)
    tile = midpoint(task, tile, s);
  if (!s.adjust(*task.caster, tile) || !allowed(task, tile, s))
    return {};
  return toFine(tile, s);
}

std::optional<unsigned> nextOwner(CampaignSummonExecutionState &state,
                                  const CampaignSummonExecutionServices &s) {
  while (state.ownerCursor < owners) {
    const unsigned owner = state.ownerCursor++;
    if (s.ownerEnabled(owner))
      return owner;
  }
  return {};
}

std::optional<Cell> commanderTarget(const CampaignSummonTask &task,
    CampaignSummonExecutionState &state, const CampaignSummonExecutionServices &s) {
  state.ownerCursor = 0;
  std::optional<Cell> found;
  for (auto owner = nextOwner(state, s); owner && !found; owner = nextOwner(state, s)) {
    const auto commander = s.commander(*owner);
    if (commander)
      found = actorTarget(task, *commander, true, s);
  }
  return found;
}

std::optional<Cell> memoryTarget(const CampaignSummonTask &task, CampaignSummonMemory memory,
                                 const CampaignSummonExecutionServices &s) {
  if (!memory.hasMembers)
    return {};
  std::size_t cursor = 0;
  std::optional<Cell> found;
  for (auto center = s.nextMemory(memory.root, cursor); center && !found;
       center = s.nextMemory(memory.root, cursor)) {
    auto tile = midpoint(task, *center, s);
    for (int attempt = 0; attempt < 4; ++attempt) {
      if (allowed(task, tile, s)) {
        found = toFine(tile, s);
        break;
      }
      if (!s.adjust(*task.caster, tile))
        break;
    }
  }
  return found;
}

std::optional<Cell> choosePlacement(const CampaignSummonTask &task,
    const CampaignSummonActor &caster, CampaignSummonExecutionState &state,
    int tick, const CampaignSummonExecutionServices &s) {
  if (caster.castAtCaster)
    return {};
  if (caster.recentAttacker) {
    if (auto point = actorTarget(task, *caster.recentAttacker, false, s))
      return point;
  }
  if (auto point = commanderTarget(task, state, s))
    return point;
  const auto memory = s.memory(s.actor(*task.caster).owner, tick);
  std::optional<Cell> point;
  try {
    point = memoryTarget(task, memory, s);
  } catch (...) {
    s.releaseMemory(memory.root);
    throw;
  }
  s.releaseMemory(memory.root);
  return point;
}
} // namespace

std::optional<float> nextCampaignSummonCandidate(
    CampaignSummonTask &task, int tick, int &budget, const CampaignSummonCandidateServices &s) {
  if (!task.caster || task.cursor >= task.choices.size() || tick > task.deadline)
    return {};

  const auto choice = task.choices[task.cursor];
  task.candidate = choice;
  const auto temporary = s.profile(*task.caster, choice.spell);
  budget = signedWord(std::uint32_t(budget) - 2);
  const double base = s.baseScore(task, temporary);
  const auto &caster = s.caster(*task.caster);
  constexpr double capacityWeight = 0x1.999999999999ap-3;
  auto score = clampedScore(base +
      (capacityWeight - product(caster.occupied, capacityWeight) / caster.capacity));

  const auto friendly = s.friendlySpecies(task.friendly);
  if (!friendly.empty()) {
    const auto ideal = friendly.size() / task.choices.size();
    const auto matching = std::size_t(std::count(friendly.begin(), friendly.end(), temporary.species));
    const auto larger = std::max(matching, ideal);
    const unsigned imbalance = larger ? 100 - unsigned(100 * std::min(matching, ideal) / larger)
                                      : 100;
    constexpr double balanceWeight = 0x1.89374bc6a7efap-10;
    score = clampedScore(score + product(imbalance, matching > ideal ? -balanceWeight : balanceWeight));
  }
  if (seenEnemy(task, choice.spell, s))
    score = clampedScore(double(score) - 0x1p-2);

  score = s.finalScore(*task.caster, choice.spell, 1, 55.f, score);
  ++task.cursor;
  return score;
}

void saveCampaignSummonWinner(CampaignSummonTask &task) {
  task.winner = task.candidate;
}

int installCampaignSummonLifetime(CampaignSummonTask &task, RandomState &random,
    const std::function<std::array<std::uint32_t, 5>(Id)> &casterOrder) {
  if (!task.caster || !task.winner)
    throw std::invalid_argument("campaign summon lifetime needs a saved choice");
  const auto order = casterOrder(*task.caster);
  const int lifetime = truncate(exponential(random, 1) + task.winner->wait + 20);
  task.savedOrder = order;
  task.issued = false;
  return lifetime;
}

bool executeCampaignSummonTask(CampaignSummonTask &task, CampaignSummonExecutionState &state,
                              int tick, const CampaignSummonExecutionServices &s) {
  if (task.issued)
    return true;
  if (!task.caster || !task.winner)
    throw std::invalid_argument("campaign summon execution needs a saved choice");
  if (s.wait(*task.caster, task.winner->spell, 1))
    return true;

  const Id caster = *task.caster;
  const auto actor = s.actor(caster);
  if ((actor.manaFixed >> 8) < s.cost(task.winner->spell)) {
    s.useManaItem(caster);
    return true;
  }
  const auto point = choosePlacement(task, actor, state, tick, s);
  const CampaignSummonCast cast{caster, task.winner->spell, 1,
                                point.value_or(actor.finePosition)};
  s.submit(cast);
  task.issued = true;
  return true;
}
} // namespace mnm::reconstruction::combat
