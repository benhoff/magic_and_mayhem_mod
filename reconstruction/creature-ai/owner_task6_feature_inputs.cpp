#include "owner_task6_feature_inputs.hpp"

#include "owner_group_features.hpp"
#include "ownership_helpers.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace mnm::reconstruction::combat {
namespace {

constexpr unsigned manaPotion = 0x13;
constexpr unsigned manaScale = 256;
constexpr int never = std::numeric_limits<int>::max();

int signedWord(std::uint32_t word) {
  return word <= std::uint32_t(never) ? int(word) : -1 - int(~word);
}

std::uint32_t availableMana(const WizardMana &mana) {
  auto total = mana.value;
  for (const auto &item : mana.inventory)
    if (item.available && item.kind == manaPotion)
      total += item.magnitude * manaScale;
  return total;
}

struct FeatureExtras {
  std::uint32_t resources = 0;
  std::uint32_t cast = 0, blocked = 0;
  std::array<std::uint32_t, ownerTask6SpellWeightCount> spellWeights{};
};

int observedSpellWait(const OwnerTask6ResourceActor &actor,
                      unsigned cost, unsigned points, const OwnerTask6FeatureWorld &world) {
  const int deficit = signedWord(cost * manaScale - actor.observedMana);
  // Observed mana already at the cost is ready even if the recorded maximum
  // is lower. The same-owner wait checks maximum mana before inventory.
  if (deficit <= 0)
    return 0;
  const int income = signedWord(points * unsigned(world.manaRate) * manaScale);
  if (income <= 0 || cost > actor.mana.maximum)
    return never;
  const int rounded = signedWord(unsigned(deficit) + unsigned(income) - 1);
  return signedWord(unsigned(rounded / income) * unsigned(world.manaPeriod));
}

void accumulate(FeatureExtras &out, const OwnerTask6ResourceActor &actor,
                unsigned peer, int lifetime, const OwnerTask6FeatureWorld &world, bool enemy) {
  if (actor.mana.owner >= 8)
    throw std::invalid_argument("kind-6 feature owner");
  const bool sameOwner = actor.mana.owner == peer;
  const auto owner = int(actor.mana.owner);
  unsigned points = 0, seenPoints = 0;
  for (const auto &point : world.points) {
    if (point.owner == owner) {
      ++points;
      seenPoints += point.seen;
    }
  }

  const int available = signedWord(sameOwner ? availableMana(actor.mana) : actor.observedMana);
  const int pointIncome = world.points.empty()
      ? 0 : signedWord(unsigned(world.manaRate) * 1000u) / world.manaPeriod;
  const auto forecast = signedWord(seenPoints * unsigned(pointIncome) * unsigned(lifetime)) / 1000;
  out.resources += unsigned(std::max(0, available) / int(manaScale)) + unsigned(forecast);
  out.blocked += 100u * actor.castingBlocked;

  if (!isWizardKind(actor.mana.kind))
    return;
  // The source's blocked flag is part of the casting feature. A blocked
  // caster's observed spells still contribute to the lifetime weights.
  out.cast |= enemy || !actor.castingBlocked;
  for (std::size_t i = 0; i < world.spells.size(); ++i) {
    const auto &spell = world.spells[i];
    if (!actor.knownSpells[i] ||
        std::none_of(spell.weights.begin(), spell.weights.end(), [](int weight) { return weight > 0; }))
      continue;
    const int wait = sameOwner
        ? wizardSpellWait(actor.mana, spell.cost, 1, world.producers, world.manaRate, world.manaPeriod)
        : observedSpellWait(actor, spell.cost, points, world);
    if (wait <= lifetime)
      for (std::size_t j = 0; j < spell.weights.size(); ++j)
        if (spell.weights[j] > 0)
          out.spellWeights[j] += unsigned(spell.weights[j]);
  }
}

int wizardHealth(const OwnerTask6ResourceActor &source) {
  if (!isWizardKind(source.mana.kind) || source.castingBlocked)
    return 100;
  const int percent = signedWord(100u * unsigned(source.health));
  return source.maximumHealth > 0 ? percent / source.maximumHealth : percent;
}

} // namespace

std::array<int, 67> hostileTaskGroupFeaturePrefix(
    const std::vector<OwnerTask6FeatureActor> &sources,
    const std::vector<OwnerTask6FeatureActor> &targets,
    Extent dimensions, int lifetime, const OwnerTask6FeatureWorld &world) {
  if (sources.empty() || sources.size() > 125 || targets.size() > 125 ||
      sources.front().resources.mana.owner >= 8 ||
      world.points.size() > 15 || lifetime < 0 || lifetime == never ||
      (!world.points.empty() && world.manaPeriod <= 0))
    throw std::invalid_argument("kind-6 feature snapshot");
  auto inMap = [&](Cell p) {
    return p.x >= 0 && p.x < dimensions.x && p.y >= 0 && p.y < dimensions.y &&
           p.z >= 0 && p.z < dimensions.z;
  };
  std::vector<OwnerPlannerActor> sourceStats;
  sourceStats.reserve(sources.size());
  FeatureExtras friendly{}, enemy{};
  const auto peer = sources.front().resources.mana.owner;
  int friendlyWizHealth = 100;
  for (const auto &src : sources) {
    if (!inMap(src.stats.position))
      throw std::invalid_argument("kind-6 source feature position");
    // Exact Chaos.exe 0x0040BB33/0x0040BB57/0x0040BB97: +0x7C (illusion/blocked)
    // halves each creature's individual OG_GENERAL_COMBAT (28), OG_ANTI_UNDEAD (29),
    // and OG_RANGED_COMBAT (30) contribution before summing across the group
    // (OG_DEFENCE [31] at combatValue[4] is NOT halved at 0x0040BBBB).
    OwnerPlannerActor stats = src.stats;
    if (src.resources.castingBlocked) {
      for (unsigned k = 0; k < 4; ++k)
        stats.combatValue[k] /= 2;
    }
    sourceStats.push_back(stats);
    accumulate(friendly, src.resources, peer, lifetime, world, false);
    if (isWizardKind(src.resources.mana.kind))
      friendlyWizHealth = wizardHealth(src.resources);
  }
  std::vector<OwnerPlannerActor> targetStats;
  targetStats.reserve(targets.size());
  for (const auto &target : targets) {
    if (!inMap(target.stats.position))
      throw std::invalid_argument("kind-6 target feature position");
    targetStats.push_back(target.stats);
    accumulate(enemy, target.resources, peer, lifetime, world, true);
  }
  std::array<int, 67> prefix{};
  if (!targetStats.empty()) {
    prefix = hostileTaskGroupFeatures(sourceStats, targetStats, dimensions);
  } else {
    prefix = hostileTaskGroupFeatures(
        sourceStats, std::vector<OwnerPlannerActor>{sourceStats.front()},
        dimensions);
    for (std::size_t i = 0; i < prefix.size(); ++i)
      if (hostileTaskFeatureIds[i] >= 59u)
        prefix[i] = 0;
  }
  for (std::size_t i = 0; i < prefix.size(); ++i) {
    const unsigned originalId = hostileTaskFeatureIds[i];
    const bool target = originalId >= 59;
    if (target && targetStats.empty())
      continue;
    const unsigned id = target ? originalId - 58 : originalId;
    const auto &extras = target ? enemy : friendly;
    if (id == 35)
      prefix[i] = signedWord(extras.resources);
    else if (id == 36)
      prefix[i] = int(extras.cast);
    else if (id >= 37 && id <= 54)
      prefix[i] = signedWord(extras.spellWeights[id - 37]);
    else if (id == 57)
      prefix[i] = signedWord(extras.blocked) /
                  int(target ? targetStats.size() : sourceStats.size());
    else if (id == 58)
      prefix[i] = friendlyWizHealth;
  }
  return prefix;
}

std::array<int, 67> hostileTask6FeaturePrefix(
    OwnerTask6FeatureActor source, const std::vector<OwnerTask6FeatureActor> &targets,
    Extent dimensions, int lifetime, const OwnerTask6FeatureWorld &world) {
  if (targets.empty())
    throw std::invalid_argument("kind-6 feature snapshot");
  return hostileTaskGroupFeaturePrefix({source}, targets, dimensions, lifetime, world);
}

} // namespace mnm::reconstruction::combat
