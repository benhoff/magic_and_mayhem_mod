#include "owner_campaign_movement_spells.hpp"
#include "owner_campaign_wizard_detail.hpp"
#include "../pathfinding/route_search.hpp"

#include <algorithm>
#include <new>

namespace mnm::reconstruction::combat {
namespace {

using campaign_detail::signedWord;
using campaign_detail::wrapped;
using FeatureSource = CampaignWizardFeatureSource;

struct AreaContext {
  CampaignTaskId allies, opponents;
  std::uint32_t range;
};

AreaContext observeArea(CampaignTaskId caster, CampaignTaskId center,
                        const CampaignStatusCandidateServices &s) {
  const auto first = s.observationRange(93);
  const auto second = s.observationRange(94);
  const auto third = s.observationRange(95);
  const auto range = std::max({first, second, third});
  const auto position = wrapped(s.actor(center).wizard.position, s.dimensions);
  const auto opponents = s.nearbyOpponents(s.actor(caster).wizard.owner, position, range);
  const auto latest = wrapped(s.actor(center).wizard.position, s.dimensions);
  const auto allies = s.nearbyAllies(s.actor(caster).wizard.owner, latest, range);
  return {allies, opponents, range};
}

int travelDistance(Cell position, Cell destination, Extent dimensions) {
  position = wrapped(position, dimensions);
  destination = wrapped(destination, dimensions);
  const auto dx = wrapped_difference(position.x, destination.x, dimensions.x);
  const auto dy = wrapped_difference(position.y, destination.y, dimensions.y);
  const auto dz = signedWord(std::uint32_t(position.z) - std::uint32_t(destination.z));
  return distance_metric(signedWord(std::uint32_t(dx) * 2u),
                         signedWord(std::uint32_t(dy) * 2u), dz);
}

CampaignWizardScore scoreExcalibur(CampaignTaskId caster, CampaignTaskId target,
                                  const CampaignStatusCandidateServices &s) {
  const CampaignWizardFeatureSubject subject{FeatureSource::target, target, s.targetFeatureFlag};
  const auto context = s.featureList(subject);
  CampaignWizardScore score;
  if (s.count(context) > 0) {
    if (campaign_detail::wizardKind(s.actor(target).wizard.kind))
      score = {1.0f, 2.0f};
    s.features(subject, {FeatureSource::opponentList, context},
               {{12, 2}, {2, 2}, {7, 1}, {-6, 1}, {70, 2}, {-59, 1}, {60, 2}, {64, 2}}, score);
  }
  const auto area = observeArea(caster, target, s);
  if (s.count(area.opponents) > 0) {
    s.features({FeatureSource::alliedList, area.allies}, {FeatureSource::opponentList, area.opponents},
               {{-1, 1}, {2, 1}, {-6, 1}, {7, 1}, {70, 1}, {-59, 1}, {60, 1}, {64, 1}}, score);
  }
  return score;
}

} // namespace

std::unique_ptr<CampaignExcaliburEvaluator> makeCampaignExcaliburEvaluator() {
  return std::unique_ptr<CampaignExcaliburEvaluator>(new (std::nothrow) CampaignExcaliburEvaluator);
}

void prepareCampaignExcalibur(CampaignExcaliburEvaluator &task, const CampaignTaskSource &source, int tick,
                              const CampaignWizardPreparationServices &s) {
  campaign_detail::prepareWizardAllies(task.scan, source, task.kind, task.spell, tick, s);
}

std::optional<float> nextCampaignExcaliburCandidate(CampaignExcaliburEvaluator &task, int tick,
                                                    const CampaignStatusCandidateServices &s) {
  auto &scan = task.scan;
  if (!scan.eligible)
    return std::nullopt;
  task.candidate = s.next(scan.list, scan.cursor);
  while (task.candidate && tick <= scan.deadline) {
    const auto target = *task.candidate;
    if (!s.hasMotionStatus(target)) {
      const auto actor = s.actor(target).wizard;
      if (!actor.treatmentBlocked && !actor.treatmentExcluded &&
          s.canCast(scan.caster, task.spell, wrapped(s.actor(scan.caster).wizard.position, s.dimensions), target)) {
        return s.finalScore(scan.caster, task.spell, 1, scoreExcalibur(scan.caster, target, s));
      }
    }
    task.candidate = s.next(scan.list, scan.cursor);
  }
  return std::nullopt;
}

void saveCampaignExcaliburWinner(CampaignExcaliburEvaluator &task) {
  task.winner = task.candidate;
}

int installCampaignExcaliburLifetime(CampaignExcaliburEvaluator &task, unsigned mode,
                                     const CampaignStatusLifetimeServices &s) {
  if (mode != 3)
    throw std::invalid_argument("unresolved campaign Excalibur lifetime mode");
  task.execution = {task.spell, task.scan.caster, task.winner.value(), false};
  const auto delay = campaign_detail::wizardHeightDelay(s.actor(task.execution.target), s.mapLevels, s.effectDelay);
  return signedWord(std::uint32_t(task.scan.wait) + 5u + delay);
}

std::unique_ptr<CampaignHasteEvaluator> makeCampaignHasteEvaluator() {
  return std::unique_ptr<CampaignHasteEvaluator>(new (std::nothrow) CampaignHasteEvaluator);
}

void prepareCampaignHaste(CampaignHasteEvaluator &task, const CampaignTaskSource &source, int tick,
                          const CampaignHastePreparationServices &s) {
  task.eligible = false;
  const auto caster = s.firstMember(source.id);
  if (!caster)
    return;
  task.caster = *caster;
  if (s.active(*caster))
    return;
  task.order = s.order(*caster);
  if (task.order.command != 2 || task.order.destination == s.common.actor(*caster).position ||
      source.brain != 1 || source.hasParent || source.summonRestricted)
    return;
  const auto wait = s.common.availability(source.id, task.spell);
  if (!wait)
    return;
  task.wait = *wait;
  if (task.wait == std::numeric_limits<int>::max())
    return;
  task.eligible = true;
  task.deadline = s.common.deadline(tick, task.kind, source.id);
}

std::optional<float> nextCampaignHasteCandidate(CampaignHasteEvaluator &task,
                                                const CampaignHasteCandidateServices &s) {
  if (!task.eligible || s.active(task.caster))
    return std::nullopt;
  const auto activeKind = s.activeTaskKind(task.caster);
  const int bonuses = int(activeKind == 1u || activeKind == 12u) + int(s.urgent(task.caster));
  CampaignWizardScore score{-0.25f + 0.25f * bonuses, 1.0f + bonuses};
  const auto &common = s.common;
  const auto area = observeArea(task.caster, task.caster, common);
  const auto position = common.actor(task.caster).wizard.position;
  const auto distance = travelDistance(position, task.order.destination, common.dimensions);
  const int excess = signedWord(std::uint32_t(distance) - area.range);
  task.eligible = false;
  if (excess <= 0)
    return std::nullopt;
  if (common.count(area.opponents) > 0) {
    common.features({FeatureSource::alliedList, area.allies}, {FeatureSource::opponentList, area.opponents},
                    {{-1, 1}, {-123, 1}, {-6, 1}, {-7, 2}, {59, 1}, {60, 1}, {64, 1}, {65, 2}}, score);
  }
  s.addMetric(128, excess / 4, 1, score);
  return common.finalScore(task.caster, task.spell, 1, score);
}

int installCampaignHasteLifetime(CampaignHasteEvaluator &task, const CampaignCureLifetimeServices &s) {
  task.issued = false;
  std::uint32_t delay = 0;
  if (s.mode == 3) {
    delay = campaign_detail::wizardHeightDelay(s.actor(task.caster), s.mapLevels, s.effectDelay);
  } else if (s.mode == 0) {
    if (s.beginPropagation()) {
      do {
        ++delay;
      } while (!s.stepPropagation());
    }
  } else {
    throw std::invalid_argument("unresolved campaign Haste lifetime mode");
  }
  return signedWord(std::uint32_t(task.wait) + 5u + delay);
}

bool executeCampaignHaste(CampaignHasteEvaluator &task, const CampaignHasteExecutionServices &s) {
  if (s.active(task.caster))
    return false;
  if (task.issued || s.wait(task.caster, task.spell, 1) != 0)
    return true;
  if ((s.mana(task.caster) >> 8) < s.manaCost) {
    s.useMana(task.caster);
    return true;
  }
  task.order = s.order(task.caster);
  if (task.order.command == 2 && !(task.order.destination == s.position(task.caster))) {
    s.cast(task.caster, task.spell, task.caster);
    task.issued = true;
  }
  return true;
}

} // namespace mnm::reconstruction::combat
