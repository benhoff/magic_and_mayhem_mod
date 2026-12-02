#include "owner_campaign_ally_effect.hpp"
#include "owner_campaign_wizard_detail.hpp"

#include <algorithm>
#include <new>

namespace mnm::reconstruction::combat {
namespace {

using campaign_detail::signedWord;
using campaign_detail::wizardKind;
using campaign_detail::wrapped;
using Source = CampaignWizardFeatureSource;

unsigned taskKind(CampaignAllyEffectSpell spell) {
  switch (spell) {
  case CampaignAllyEffectSpell::spell74:
    return 39;
  case CampaignAllyEffectSpell::spell85:
    return 51;
  }
  throw std::invalid_argument("campaign ally effect spell");
}

struct AreaLists {
  CampaignTaskId allies, opponents;
};

AreaLists areaLists(CampaignTaskId caster, CampaignTaskId target,
                    const CampaignStatusCandidateServices &s) {
  const auto range93 = s.observationRange(93);
  const auto range94 = s.observationRange(94);
  const auto range95 = s.observationRange(95);
  const auto range = std::max({range93, range94, range95});
  const auto first = wrapped(s.actor(target).wizard.position, s.dimensions);
  const auto opponents = s.nearbyOpponents(s.actor(caster).wizard.owner, first, range);
  const auto latest = wrapped(s.actor(target).wizard.position, s.dimensions);
  const auto allies = s.nearbyAllies(s.actor(caster).wizard.owner, latest, range);
  return {allies, opponents};
}

std::optional<CampaignWizardScore> scoreSpell74(CampaignTaskId caster, CampaignTaskId target,
                                               const CampaignStatusCandidateServices &s) {
  const CampaignWizardFeatureSubject subject{Source::target, target, s.targetFeatureFlag};
  const auto list = s.featureList(subject);
  CampaignWizardScore score;
  if (s.count(list) > 0 && wizardKind(s.actor(target).wizard.kind))
    score = {1.0f, 2.0f};
  s.features(subject, {Source::opponentList, list},
             {{12, 2}, {2, 2}, {6, 2}, {7, 2}, {-59, 2}, {-60, 2}, {64, 2}, {65, 2}}, score);
  const auto area = areaLists(caster, target, s);
  if (s.count(area.opponents) <= 0)
    return std::nullopt;
  s.features({Source::alliedList, area.allies}, {Source::opponentList, area.opponents},
             {{-1, 1}, {-2, 1}, {-6, 1}, {-7, 1}, {59, 1}, {60, 1}, {64, 1}, {65, 1}}, score);
  return score;
}

CampaignWizardScore scoreSpell85(CampaignTaskId caster, CampaignTaskId target,
                                const CampaignAllyEffectCandidateServices &s) {
  const auto &common = s.common;
  CampaignWizardScore score;
  if (target == caster)
    score = {0.5f, 2.0f};
  s.addMetric(55, s.regionalMetric(target, 0), 2.0f, score);
  const CampaignWizardFeatureSubject subject{Source::target, target, common.targetFeatureFlag};
  const auto list = common.featureList(subject);
  common.features(subject, {Source::opponentList, list}, {{2, 5}, {6, 2}, {7, 2}}, score);
  if (common.count(list) == 0) {
    const auto area = areaLists(caster, target, common);
    common.features({Source::alliedList, area.allies}, {Source::opponentList, area.opponents},
                    {{-12, 1}, {-1, 1}, {2, 2}, {7, 1}, {70, 1}, {59, 2}, {60, 2}, {64, 1}, {65, 2}},
                    score);
  }
  return score;
}

bool targetAllowed(const CampaignAllyEffectEvaluator &task, CampaignTaskId target,
                   const CampaignAllyEffectCandidateServices &s) {
  const auto &common = s.common;
  const auto actor = common.actor(target);
  if (actor.wizard.treatmentBlocked)
    return false;
  const bool spell74 = task.spell == CampaignAllyEffectSpell::spell74;
  if (spell74 ? actor.wizard.defended : (actor.wizard.treatmentExcluded || actor.stance != 2))
    return false;
  const auto from = wrapped(common.actor(task.scan.caster).wizard.position, common.dimensions);
  return common.canCast(task.scan.caster, static_cast<unsigned>(task.spell), from, target) &&
         (spell74 || !s.hasSpell85(target));
}

} // namespace

CampaignAllyEffectEvaluator::CampaignAllyEffectEvaluator(CampaignAllyEffectSpell selected)
    : spell(selected), execution{static_cast<unsigned>(selected), 0, 0, false} {
  static_cast<void>(taskKind(spell));
}

std::unique_ptr<CampaignAllyEffectEvaluator> makeCampaignAllyEffectEvaluator(CampaignAllyEffectSpell spell) {
  return std::unique_ptr<CampaignAllyEffectEvaluator>(new (std::nothrow) CampaignAllyEffectEvaluator(spell));
}

void prepareCampaignAllyEffectTask(CampaignAllyEffectEvaluator &task, const CampaignTaskSource &source,
                                   int tick, const CampaignWizardPreparationServices &s) {
  campaign_detail::prepareWizardAllies(task.scan, source, taskKind(task.spell),
                                       static_cast<unsigned>(task.spell), tick, s);
}

std::optional<float> nextCampaignAllyEffectCandidate(CampaignAllyEffectEvaluator &task, int tick,
                                                     const CampaignAllyEffectCandidateServices &s) {
  auto &scan = task.scan;
  if (!scan.eligible)
    return std::nullopt;
  const auto &common = s.common;
  task.candidate = common.next(scan.list, scan.cursor);
  while (task.candidate && tick <= scan.deadline) {
    const auto target = *task.candidate;
    if (targetAllowed(task, target, s)) {
      const auto score = task.spell == CampaignAllyEffectSpell::spell74
          ? scoreSpell74(scan.caster, target, common)
          : std::optional<CampaignWizardScore>(scoreSpell85(scan.caster, target, s));
      if (score)
        return common.finalScore(scan.caster, static_cast<unsigned>(task.spell), 1, *score);
    }
    task.candidate = common.next(scan.list, scan.cursor);
  }
  return std::nullopt;
}

void saveCampaignAllyEffectWinner(CampaignAllyEffectEvaluator &task) {
  task.winner = task.candidate;
}

int installCampaignAllyEffectLifetime(CampaignAllyEffectEvaluator &task,
                                     const CampaignCureLifetimeServices &s) {
  task.execution = {static_cast<unsigned>(task.spell), task.scan.caster, task.winner.value(), false};
  if (task.spell == CampaignAllyEffectSpell::spell85 || s.mode == 3) {
    const auto delay = campaign_detail::wizardHeightDelay(s.actor(task.execution.target), s.mapLevels, s.effectDelay);
    const auto base = task.spell == CampaignAllyEffectSpell::spell74 ? 8u : 5u;
    return signedWord(std::uint32_t(task.scan.wait) + base + delay);
  }
  if (s.mode != 0)
    throw std::invalid_argument("unresolved campaign spell 74 lifetime mode");
  std::uint32_t delay = 0;
  if (s.beginPropagation()) {
    do {
      ++delay;
    } while (!s.stepPropagation());
  }
  return signedWord(std::uint32_t(task.scan.wait) + 8u + delay);
}

} // namespace mnm::reconstruction::combat
