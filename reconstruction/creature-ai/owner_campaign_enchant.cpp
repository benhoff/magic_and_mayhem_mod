#include "owner_campaign_enchant.hpp"
#include "owner_campaign_wizard_detail.hpp"
#include "../pathfinding/route_search.hpp"

#include <algorithm>
#include <new>

namespace mnm::reconstruction::combat {
namespace {

using campaign_detail::signedWord;
using campaign_detail::wizardKind;
using campaign_detail::wrapped;
using Source = CampaignWizardFeatureSource;

bool targetAllowed(CampaignEnchantSpell spell, CampaignTaskId target,
                   const CampaignEnchantActor &actor, const CampaignSpell79Services &s) {
  if (actor.wizard.treatmentBlocked)
    return false;
  if (spell == CampaignEnchantSpell::spell42)
    return !actor.spell42Excluded;
  return !wizardKind(actor.wizard.kind) && !actor.spell79Excluded &&
         !actor.wizard.treatmentExcluded && actor.stance != 8 && actor.stance != 6 &&
         !s.hasMotionStatus(target);
}

std::uint32_t collateralDamage(const CampaignEnchantActor &actor, std::uint32_t damage,
                               const CampaignSpell79Services &s) {
  const auto health = std::uint32_t(actor.wizard.health);
  const bool wizard = wizardKind(actor.wizard.kind);
  if (actor.defenseTicks != 0)
    damage = ((100u - s.defensePercent) * damage) / 100u;
  if (actor.protection == 1)
    damage = wizard || signedWord(damage) < s.protectionThreshold ? 0u : health;
  if (damage > health)
    damage = health * 2u;
  return wizard ? damage * 2u : damage;
}

int spell79Damage(CampaignTaskId caster, CampaignTaskId target, const CampaignEnchantCandidateServices &s) {
  const auto &spell = s.spell79;
  if (spell.falloff == 0)
    throw std::invalid_argument("campaign spell 79 damage falloff");
  const auto primary = s.actor(target).wizard;
  const auto center = wrapped(primary.position, s.dimensions);
  const auto health = std::uint32_t(primary.health);
  auto damage = spell.baseDamage + health * spell.healthScale;
  auto net = 0u - health;
  if (signedWord(damage) > 150) {
    net += 150u - damage;
    damage = 150u;
  }
  const int radius = signedWord(damage / spell.falloff);
  for (const auto other : spell.worldActors()) {
    const auto actor = s.actor(other);
    if (!actor.active || actor.wizard.health == 0 || other == target)
      continue;
    const auto position = wrapped(actor.wizard.position, s.dimensions);
    const auto dx = wrapped_difference(position.x, center.x, s.dimensions.x);
    const auto dy = wrapped_difference(position.y, center.y, s.dimensions.y);
    const auto dz = signedWord(std::uint32_t(position.z) - std::uint32_t(center.z));
    const int distance = distance_metric(signedWord(std::uint32_t(dx) * 2),
                                         signedWord(std::uint32_t(dy) * 2), dz) / 4;
    if (distance >= radius || !spell.connected(target, other))
      continue;
    const auto falloffDamage = damage - std::uint32_t(distance) * spell.falloff;
    const auto effect = collateralDamage(actor, falloffDamage, spell);
    if (spell.opponent(other, caster))
      net += effect;
    else
      net -= effect;
  }
  return signedWord(net);
}

std::optional<CampaignWizardScore> scoreSpell79(CampaignTaskId caster, CampaignTaskId target,
                                               const CampaignEnchantCandidateServices &s) {
  const int net = spell79Damage(caster, target, s);
  if (net <= 0)
    return std::nullopt;
  const CampaignWizardFeatureSubject subject{Source::target, target, s.targetFeatureFlag};
  const auto list = s.featureList(subject);
  CampaignWizardScore score;
  if (s.count(list) > 0) {
    s.features(subject, CampaignWizardFeatureSubject{Source::opponentList, list},
               {{-1, 1}, {59, 1}, {2, 1}, {60, 1}, {-6, 1}, {-7, 1}, {64, 1}, {65, 1}, {70, 1}, {-12, 1}}, score);
  }
  s.addMetric(129, net, 1, score);
  return score;
}

CampaignWizardScore scoreSpell42(CampaignTaskId caster, CampaignTaskId target,
                                const CampaignEnchantCandidateServices &s) {
  const auto &spell = s.spell42;
  const CampaignWizardFeatureSubject subject{Source::target, target, s.targetFeatureFlag};
  const auto list = s.featureList(subject);
  CampaignWizardScore score{0, 4};
  if (s.count(list) > 0) {
    const auto actor = s.actor(target);
    const double defense = double(actor.defenseTicks) * 0.5 / spell.defenseDuration;
    const double secondary = double(actor.secondaryStatusTicks) * 0.5 / spell.secondaryStatusDuration;
    score.value = float((defense - 0.25) + secondary);
    s.features(subject, CampaignWizardFeatureSubject{Source::opponentList, list},
               {{12, 2}, {6, 1}, {70, 2}, {-59, 1}, {60, 2}, {64, 2}}, score);
  } else {
    score.value = spell.activeTaskKind(caster) == 6u ? 0.6f : -0.6f;
  }
  if (!wizardKind(s.actor(target).wizard.kind))
    s.features(subject, std::nullopt, {{2, 2}, {4, 2}, {-5, 1}, {113, 1}}, score);
  s.addMetric(55, spell.regionalMetric(target, 1), 2, score);
  const auto range = *std::max_element(spell.observationRanges.begin(), spell.observationRanges.end());
  const auto opponents = spell.nearbyOpponents(caster, wrapped(s.actor(target).wizard.position, s.dimensions), range);
  const auto allies = spell.nearbyAllies(caster, wrapped(s.actor(target).wizard.position, s.dimensions), range);
  s.features({Source::alliedList, allies}, CampaignWizardFeatureSubject{Source::opponentList, opponents},
             {{-1, 1}, {-2, 1}, {-6, 1}, {-7, 1}, {70, 1}, {59, 1}, {60, 1}, {64, 1}, {65, 1}}, score);
  return score;
}

} // namespace

CampaignEnchantEvaluator::CampaignEnchantEvaluator(CampaignEnchantSpell selected)
    : spell(selected), execution{static_cast<unsigned>(selected), 0, 0, false} {
  if (spell != CampaignEnchantSpell::spell79 && spell != CampaignEnchantSpell::spell42)
    throw std::invalid_argument("campaign enchantment spell");
}

std::unique_ptr<CampaignEnchantEvaluator> makeCampaignEnchantEvaluator(CampaignEnchantSpell spell) {
  return std::unique_ptr<CampaignEnchantEvaluator>(new (std::nothrow) CampaignEnchantEvaluator(spell));
}

void prepareCampaignEnchantTask(CampaignEnchantEvaluator &task, const CampaignTaskSource &source, int tick,
                                const CampaignWizardPreparationServices &s) {
  auto &scan = task.scan;
  if (task.spell == CampaignEnchantSpell::spell42) {
    campaign_detail::prepareWizardAllies(scan, source, 52, 42, tick, s);
    return;
  }
  if (!campaign_detail::prepareWizard(scan, source, 79, s))
    return;
  scan.list = s.allies(s.actor(scan.caster).owner, false);
  if (campaign_detail::beginWizardScan(scan, s))
    scan.deadline = s.deadline(tick, 44, source.id);
}

std::optional<float> nextCampaignEnchantCandidate(CampaignEnchantEvaluator &task, int tick,
                                                  const CampaignEnchantCandidateServices &s) {
  auto &scan = task.scan;
  if (!scan.eligible)
    return std::nullopt;
  const auto spell = static_cast<unsigned>(task.spell);
  task.candidate = s.next(scan.list, scan.cursor);
  while (task.candidate && tick <= scan.deadline) {
    const auto target = *task.candidate;
    if (targetAllowed(task.spell, target, s.actor(target), s.spell79) &&
        s.canCast(scan.caster, spell, wrapped(s.actor(scan.caster).wizard.position, s.dimensions), target)) {
      const auto score = task.spell == CampaignEnchantSpell::spell79
          ? scoreSpell79(scan.caster, target, s)
          : std::optional<CampaignWizardScore>(scoreSpell42(scan.caster, target, s));
      if (score)
        return s.finalScore(scan.caster, spell, 1, *score);
    }
    task.candidate = s.next(scan.list, scan.cursor);
  }
  return std::nullopt;
}

void saveCampaignEnchantWinner(CampaignEnchantEvaluator &task) {
  task.winner = task.candidate;
}

int installCampaignEnchantLifetime(CampaignEnchantEvaluator &task, const CampaignCureLifetimeServices &s) {
  task.execution = {static_cast<unsigned>(task.spell), task.scan.caster, task.winner.value(), false};
  std::uint32_t delay = 0;
  if (s.mode == 3) {
    delay = campaign_detail::wizardHeightDelay(s.actor(task.execution.target), s.mapLevels, s.effectDelay);
  } else if (s.mode == 0) {
    if (s.beginPropagation()) {
      do {
        ++delay;
      } while (!s.stepPropagation());
    }
  } else {
    throw std::invalid_argument("unresolved campaign enchantment lifetime mode");
  }
  return signedWord(std::uint32_t(task.scan.wait) + 5u + delay);
}

} // namespace mnm::reconstruction::combat
