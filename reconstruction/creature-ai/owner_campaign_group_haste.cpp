#include "owner_campaign_group_haste.hpp"
#include "owner_campaign_area_detail.hpp"
#include "owner_campaign_wizard_detail.hpp"

#include <algorithm>

namespace mnm::reconstruction::combat {
namespace {

using campaign_detail::signedWord;
using campaign_detail::wrapped;
using FeatureSource = CampaignWizardFeatureSource;

int groupTravelDistance(Cell from, Cell to, Extent dimensions) {
  from = wrapped(from, dimensions);
  to = wrapped(to, dimensions);
  const auto dx = std::uint32_t(wrapped_difference(from.x, to.x, dimensions.x)) * 2u;
  const auto dy = std::uint32_t(wrapped_difference(from.y, to.y, dimensions.y)) * 2u;
  return distance_metric(signedWord(dx), signedWord(dy), signedWord(std::uint32_t(to.z) - std::uint32_t(from.z)));
}

bool availableMember(const CampaignGroupHasteActor &actor, unsigned owner) {
  return actor.active && actor.wizard.health != 0 && actor.wizard.owner == owner;
}

std::optional<float> scoreGroup(CampaignGroupHasteTask &task, CampaignTaskId group,
                                const CampaignGroupHasteCandidateServices &s) {
  const auto caster = task.scan.caster;
  const auto wizard = s.population.actor(caster).wizard;
  const auto from = wrapped(wizard.position, s.common.dimensions);
  bool includesCaster = false;
  std::uint32_t travel = 0, alreadyHurried = 0, count = 0;
  for (const auto id : s.population.actors(group)) {
    const auto member = s.population.actor(id);
    if (!availableMember(member, wizard.owner) || member.restrictedForProposal)
      continue;
    if (member.hurried) {
      ++alreadyHurried;
      continue;
    }
    const auto order = s.order(id);
    if (order.command != 2 || order.destination == wizard.position ||
        !s.common.canCast(caster, task.spell, from, id))
      return std::nullopt;
    includesCaster |= id == caster;
    ++count;
    travel += std::uint32_t(groupTravelDistance(wrapped(member.wizard.position, s.common.dimensions),
                                                order.destination, s.common.dimensions));
  }
  if (count == 0 || (includesCaster && count == 1))
    return std::nullopt;
  const auto range = *std::max_element(s.ranges.begin(), s.ranges.end());
  const auto measurement = signedWord(travel - range) / signedWord(count * 4u);
  if (measurement <= 0)
    return std::nullopt;
  CampaignWizardScore score{float(double(alreadyHurried) / (alreadyHurried + count) - 0.5), 2};
  s.metric(128, measurement, 4, score);
  s.common.features({FeatureSource::alliedList, group}, {FeatureSource::opponentContext, task.opponents},
                    {{2,2.5f},{4,2},{5,2},{8,1},{13,1},{61,2}}, score);
  return s.common.finalScore(caster, task.spell, count, score);
}

} // namespace

void prepareCampaignGroupHasteTask(CampaignGroupHasteTask &task, const CampaignTaskSource &source, int tick,
                                    const CampaignGroupHastePreparationServices &s) {
  auto &scan = task.scan;
  if (!campaign_detail::prepareWizard(scan, source, task.spell, s.common))
    return;
  if (!s.prototype)
    task.sources = s.sources();
  task.opponents = s.common.opponentContext(s.common.actor(scan.caster).owner);
  scan.eligible = true;
  scan.deadline = s.common.deadline(tick, task.kind, source.id);
}

std::optional<float> nextCampaignGroupHasteCandidate(CampaignGroupHasteTask &task, int tick,
                                                       const CampaignGroupHasteCandidateServices &s) {
  while (task.scan.eligible && tick <= task.scan.deadline && !task.sources.empty()) {
    const auto group = task.sources.back();
    task.candidate = group;
    task.sources.pop_back();
    if (s.availableSource(group, 3) && s.isRoot(group)) {
      if (const auto score = scoreGroup(task, group, s))
        return score;
    }
  }
  return std::nullopt;
}

void saveCampaignGroupHasteWinner(CampaignGroupHasteTask &task, const CampaignGroupHastePopulation &s) {
  const auto group = task.candidate.value();
  const auto actors = s.actors(group);
  const auto owner = s.actor(task.scan.caster).wizard.owner;
  std::deque<CampaignTaskId> targets;
  for (const auto id : actors) {
    const auto actor = s.actor(id);
    if (availableMember(actor, owner) && !actor.hurried)
      targets.push_back(id);
  }
  task.cooldown = 0;
  task.targets = std::move(targets);
}

int installCampaignGroupHasteLifetime(CampaignGroupHasteTask &task, const CampaignCureLifetimeServices &s) {
  task.issued = false;
  std::uint32_t delay = 0;
  if (s.mode == 3) {
    delay = campaign_detail::wizardHeightDelay(s.actor(task.scan.caster), s.mapLevels, s.effectDelay);
  } else if (s.mode == 0) {
    if (s.beginPropagation()) {
      do {
        ++delay;
      } while (!s.stepPropagation());
    }
  } else {
    throw std::invalid_argument("unresolved campaign group Haste lifetime mode");
  }
  return signedWord(std::uint32_t(task.scan.wait) + std::uint32_t(task.targets.size()) * 10u + 5u + delay);
}

bool executeCampaignGroupHasteTask(CampaignGroupHasteTask &task, const CampaignGroupHasteExecutionServices &s) {
  if (task.cooldown != 0) {
    --task.cooldown;
    return true;
  }
  const auto &world = s.common;
  const auto caster = task.scan.caster;
  if (world.wait(caster, task.spell, 1) != 0 || task.targets.empty())
    return true;
  if ((world.mana(caster) >> 8) < world.manaCost) {
    world.useMana(caster);
    return true;
  }
  const auto target = task.targets.front();
  task.targets.pop_front();
  const auto from = wrapped(world.actor(caster).position, world.dimensions);
  if (!world.canCast(caster, task.spell, from, target)) {
    task.targets.push_back(target);
  } else if (!s.hurried(target) && world.actor(target).health != 0) {
    world.cast(caster, task.spell, target);
    task.issued = true;
    task.cooldown = 10;
  }
  return true;
}

} // namespace mnm::reconstruction::combat
