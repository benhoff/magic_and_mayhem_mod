#include "owner_campaign_status.hpp"
#include "owner_campaign_wizard_detail.hpp"

#include <algorithm>
#include <new>

namespace mnm::reconstruction::combat {
namespace {

using campaign_detail::signedWord;
using campaign_detail::wizardKind;
using campaign_detail::wrapped;
using Source = CampaignWizardFeatureSource;

unsigned taskKind(CampaignStatusSpell spell) {
  switch (spell) {
  case CampaignStatusSpell::spell78:
    return 43;
  case CampaignStatusSpell::spell84:
    return 48;
  }
  throw std::invalid_argument("campaign status spell");
}

bool hasClearOverhead(CampaignTaskId target, const CampaignStatusCandidateServices &s) {
  auto above = s.actor(target).wizard.position;
  above.z = signedWord(std::uint32_t(above.z) + 1u);
  if (above.z >= s.dimensions.z)
    return false;
  const auto tile = s.tile(above);
  return !tile.blocked && (!tile.occupant || *tile.occupant == target);
}

bool statusTargetAllowed(const CampaignStatusEvaluator &task, CampaignTaskId target,
                         bool spell84, const CampaignStatusCandidateServices &s) {
  if (s.hasMotionStatus(target))
    return false;
  const auto actor = s.actor(target);
  if (actor.wizard.treatmentBlocked || actor.wizard.treatmentExcluded ||
      (spell84 && (actor.status84Excluded || actor.profileIndex == 22 ||
                   (actor.stance != 2 && target != task.scan.caster))))
    return false;
  const auto from = wrapped(s.actor(task.scan.caster).wizard.position, s.dimensions);
  if (!s.canCast(task.scan.caster, static_cast<unsigned>(task.spell), from, target))
    return false;
  return !spell84 || hasClearOverhead(target, s);
}

CampaignWizardScore scoreStatusTarget(CampaignTaskId caster, CampaignTaskId target, bool spell84,
                                      const CampaignStatusCandidateServices &s) {
  const CampaignWizardFeatureSubject subject{Source::target, target, s.targetFeatureFlag};
  const auto list = s.featureList(subject);
  CampaignWizardScore score;
  if (spell84 && target == caster)
    score = {0.5f, 2.0f};
  if (s.count(list) <= 0)
    return score;
  if (spell84) {
    s.features(subject, {Source::opponentList, list},
               {{-12, 1}, {2, 8}, {-6, 1}, {7, 2}, {60, 1}, {-65, 1}, {64, 1}}, score);
  } else {
    if (wizardKind(s.actor(target).wizard.kind))
      score = {1.0f, 2.0f};
    s.features(subject, {Source::opponentList, list},
               {{12, 1}, {2, 1}, {6, 1}, {-7, 1}, {70, 1}, {-59, 1}, {60, 1}, {-64, 1}}, score);
  }
  return score;
}

void scoreStatusArea(CampaignTaskId caster, CampaignTaskId target, bool spell84,
                     const CampaignStatusCandidateServices &s, CampaignWizardScore &score) {
  const auto range93 = s.observationRange(93);
  const auto range94 = s.observationRange(94);
  const auto range95 = s.observationRange(95);
  auto range = std::max({range93, range94, range95});
  if (!spell84)
    range = std::max(range, s.observationRange(78));
  const auto first = wrapped(s.actor(target).wizard.position, s.dimensions);
  const auto opponents = s.nearbyOpponents(s.actor(caster).wizard.owner, first, range);
  const auto latest = wrapped(s.actor(target).wizard.position, s.dimensions);
  const auto allies = s.nearbyAllies(s.actor(caster).wizard.owner, latest, range);
  if (s.count(opponents) <= 0)
    return;
  const CampaignWizardFeatureSubject friendly{Source::alliedList, allies};
  const CampaignWizardFeatureSubject hostile{Source::opponentList, opponents};
  if (spell84) {
    s.features(friendly, hostile,
               {{12, 1}, {-1, 1}, {2, 2}, {7, 1}, {70, 1}, {59, 2}, {60, 2}, {64, 1}, {-65, 2}}, score);
  } else {
    s.features(friendly, hostile,
               {{-1, 1}, {2, 2}, {6, 1}, {-7, 1}, {70, 2}, {-59, 1}, {60, 2}}, score);
  }
}

} // namespace

CampaignStatusEvaluator::CampaignStatusEvaluator(CampaignStatusSpell selected)
    : spell(selected), execution{static_cast<unsigned>(selected), 0, 0, false} {
  static_cast<void>(taskKind(spell));
}

std::unique_ptr<CampaignStatusEvaluator> makeCampaignStatusEvaluator(CampaignStatusSpell spell) {
  return std::unique_ptr<CampaignStatusEvaluator>(new (std::nothrow) CampaignStatusEvaluator(spell));
}

void prepareCampaignStatusTask(CampaignStatusEvaluator &task, const CampaignTaskSource &source,
                               int tick, const CampaignWizardPreparationServices &s) {
  campaign_detail::prepareWizardAllies(task.scan, source, taskKind(task.spell),
                                       static_cast<unsigned>(task.spell), tick, s);
}

std::optional<float> nextCampaignStatusCandidate(CampaignStatusEvaluator &task, int tick,
                                                const CampaignStatusCandidateServices &s) {
  auto &scan = task.scan;
  if (!scan.eligible)
    return std::nullopt;
  const bool spell84 = task.spell == CampaignStatusSpell::spell84;
  task.candidate = s.next(scan.list, scan.cursor);
  while (task.candidate && tick <= scan.deadline) {
    const auto target = *task.candidate;
    if (statusTargetAllowed(task, target, spell84, s)) {
      auto score = scoreStatusTarget(scan.caster, target, spell84, s);
      scoreStatusArea(scan.caster, target, spell84, s, score);
      return s.finalScore(scan.caster, static_cast<unsigned>(task.spell), 1, score);
    }
    task.candidate = s.next(scan.list, scan.cursor);
  }
  return std::nullopt;
}

void saveCampaignStatusWinner(CampaignStatusEvaluator &task) {
  task.winner = task.candidate;
}

int installCampaignStatusLifetime(CampaignStatusEvaluator &task, const CampaignStatusLifetimeServices &s) {
  task.execution = {static_cast<unsigned>(task.spell), task.scan.caster, task.winner.value(), false};
  const auto actor = s.actor(task.execution.target);
  const auto delay = campaign_detail::wizardHeightDelay(actor, s.mapLevels, s.effectDelay);
  return signedWord(std::uint32_t(task.scan.wait) + 5u + delay);
}

} // namespace mnm::reconstruction::combat
