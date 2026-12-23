#include "owner_campaign_mana.hpp"
#include "owner_campaign_wizard_detail.hpp"
#include "../pathfinding/route_search.hpp"

#include <algorithm>
#include <new>

namespace mnm::reconstruction::combat {
namespace {

using campaign_detail::signedWord;
using campaign_detail::wrapped;
using FeatureSource = CampaignWizardFeatureSource;

int wrappedDistance(Cell first, Cell second, Extent dimensions) {
  first = wrapped(first, dimensions);
  second = wrapped(second, dimensions);
  const auto dx = wrapped_difference(second.x, first.x, dimensions.x);
  const auto dy = wrapped_difference(second.y, first.y, dimensions.y);
  const auto dz = signedWord(std::uint32_t(second.z) - std::uint32_t(first.z));
  return distance_metric(signedWord(std::uint32_t(dx) * 2u), signedWord(std::uint32_t(dy) * 2u), dz);
}

bool availableForUnsummon(CampaignTaskId caster, CampaignTaskId target, const CampaignUnsummonCandidateServices &s) {
  const auto actor = s.actor(target);
  if (actor.producing || actor.wizard.treatmentBlocked || s.hasMotionStatus(target))
    return false;
  const auto current = s.actor(target);
  return !current.wizard.treatmentExcluded && !current.wizard.defended && !current.otherEffects &&
         s.activeTaskKind(caster) != 8u;
}

std::uint32_t reservePercent(const CampaignManaActor &actor, std::uint32_t reserve) {
  return ((actor.mana >> 8) + reserve) * 100u / actor.maximumMana;
}

float considerReservePressure(float value, CampaignTaskId caster, std::uint32_t reserve,
                              const CampaignManaReserveServices &s) {
  if (s.pressured(caster) || s.actor(caster).pressured)
    return float(double(value) - 0.7);
  const auto current = s.actor(caster);
  if (current.summonLimit != 0 && current.maximumMana != 0) {
    const auto scaled = signedWord(std::uint32_t(current.summonCount) * 40u);
    const auto threshold = std::uint32_t(std::int64_t(scaled) / current.summonLimit) + 10u;
    if (reservePercent(current, reserve) > threshold)
      return float(double(value) - 0.2);
  }
  return value;
}

} // namespace

std::unique_ptr<CampaignUnsummonEvaluator> makeCampaignUnsummonEvaluator() {
  return std::unique_ptr<CampaignUnsummonEvaluator>(new (std::nothrow) CampaignUnsummonEvaluator);
}

void prepareCampaignUnsummon(CampaignUnsummonEvaluator &task, const CampaignTaskSource &source, int tick,
                             const CampaignManaPreparationServices &s) {
  auto &scan = task.scan;
  if (!campaign_detail::prepareWizard(scan, source, task.spell, s.common))
    return;
  const auto caster = s.actor(scan.caster);
  const int halfMaximum = signedWord(caster.maximumMana) / 2;
  if (halfMaximum <= 0)
    return;
  const double deficit = 1.0 - double(caster.mana >> 8) / halfMaximum;
  task.base = {float(deficit + deficit - 1.0), 0.0f};
  if (!(task.base.value > -1.0f))
    return;
  scan.list = s.common.allies(caster.wizard.owner, false);
  if (!campaign_detail::beginWizardScan(scan, s.common))
    return;
  static_cast<void>(s.common.opponentContext(s.actor(scan.caster).wizard.owner));
  const auto r93 = s.observationRange(93);
  const auto r94 = s.observationRange(94);
  const auto r95 = s.observationRange(95);
  const auto range = std::max({r93, r94, r95});
  const auto first = s.actor(scan.caster).wizard;
  task.opponents = s.nearbyOpponents(first.owner, wrapped(first.position, s.common.dimensions), range);
  const auto latest = s.actor(scan.caster).wizard;
  static_cast<void>(s.nearbyAllies(latest.owner, wrapped(latest.position, s.common.dimensions), range));
  scan.deadline = s.common.deadline(tick, task.kind, source.id);
}

std::optional<float> nextCampaignUnsummonCandidate(CampaignUnsummonEvaluator &task, int tick,
                                                    const CampaignUnsummonCandidateServices &s) {
  auto &scan = task.scan;
  if (!scan.eligible)
    return std::nullopt;
  if (task.base.input == 0.0f) {
    task.base.input = 8.0f;
    s.features({FeatureSource::alliedList, scan.list}, {FeatureSource::opponentList, task.opponents},
               {{-120, 1}, {113, 2}}, task.base);
    s.addMetric(55, s.regionalMetric(scan.caster, 1), 2, task.base);
    task.base.input += task.base.input;
  }
  task.candidate = s.next(scan.list, scan.cursor);
  while (task.candidate && tick <= scan.deadline) {
    const auto target = *task.candidate;
    if (target != scan.caster && availableForUnsummon(scan.caster, target, s)) {
      auto score = task.base;
      const auto caster = s.actor(scan.caster);
      const auto actor = s.actor(target);
      const auto distance = wrappedDistance(caster.wizard.position, actor.wizard.position, s.dimensions);
      const auto limit = s.minimumDistance(actor.profileIndex) * 2u;
      if (std::uint32_t(distance / 2) > limit || actor.orderCode == 6) {
        if (actor.orderCode == 6) {
          const double boosted = double(score.value) + 0.1;
          score.value = boosted < 1.0 ? float(boosted) : 1.0f;
        }
        s.addMetric(128, distance / 4, 1, score);
        return s.finalScore(scan.caster, task.spell, 1, score);
      }
    }
    task.candidate = s.next(scan.list, scan.cursor);
  }
  return std::nullopt;
}

void saveCampaignUnsummonWinner(CampaignUnsummonEvaluator &task) {
  task.winner = task.candidate;
}

int installCampaignUnsummonLifetime(CampaignUnsummonEvaluator &task, const CampaignStatusLifetimeServices &s) {
  const auto delay = campaign_detail::wizardHeightDelay(s.actor(task.winner.value()), s.mapLevels, s.effectDelay);
  task.issued = false;
  return signedWord(std::uint32_t(task.scan.wait) + 5u + delay);
}

bool executeCampaignUnsummon(CampaignUnsummonEvaluator &task, const WizardTargetTaskServices &s,
                              const std::function<CampaignWizardActor(CampaignTaskId)> &actor) {
  const auto target = task.winner.value();
  if (actor(target).health == 0)
    return false;
  if (!task.issued && s.wait(task.scan.caster, task.spell, 1) == 0) {
    s.cast(task.scan.caster, task.spell, target);
    task.issued = true;
  }
  return true;
}

std::unique_ptr<CampaignManaReserveEvaluator> makeCampaignManaReserveEvaluator() {
  return std::unique_ptr<CampaignManaReserveEvaluator>(new (std::nothrow) CampaignManaReserveEvaluator);
}

void prepareCampaignManaReserve(CampaignManaReserveEvaluator &task, const CampaignTaskSource &source,
                                 const CampaignManaPreparationServices &s) {
  task.caster.reset();
  if (!source.actor || source.brain != 1 || source.summonRestricted)
    return;
  const auto actor = s.actor(*source.actor);
  if (!campaign_detail::wizardKind(actor.wizard.kind) || actor.wizard.treatmentBlocked || actor.maximumMana == 0)
    return;
  task.caster = source.actor;
  static_cast<void>(s.common.allies(actor.wizard.owner, false));
  static_cast<void>(s.common.opponentContext(s.actor(*task.caster).wizard.owner));
  static_cast<void>(s.casterContext(*task.caster));
}

std::optional<float> nextCampaignManaReserveCandidate(CampaignManaReserveEvaluator &task, CampaignWizardBudget &budget,
                                                       const CampaignManaReserveServices &s) {
  if (!task.caster)
    return std::nullopt;
  const auto caster = *task.caster;
  std::uint32_t production = 0;
  for (const auto &producer : s.producers()) {
    if (producer.active && producer.eligible && producer.producing && producer.owner == s.actor(caster).wizard.owner)
      production += s.producerRate * 5u;
  }
  std::uint32_t reserve = 0;
  for (unsigned index = 0; index < 42; ++index) {
    const auto item = s.inventory(caster, index);
    if (item.available && item.kind == 0x13)
      reserve += item.magnitude;
  }
  const auto actor = s.actor(caster);
  if (actor.maximumMana == 0)
    throw std::invalid_argument("campaign mana reserve maximum");
  const auto capped = std::min(signedWord(reservePercent(actor, reserve)), 100);
  const auto deficit = signedWord(100u - std::uint32_t(capped));
  float value = float((double(deficit) + signedWord(production * 3u)) * double(0.005f) - 0.1);
  value = considerReservePressure(value, caster, reserve, s);
  const auto current = s.actor(caster);
  const double ratio = double(current.penaltyNumerator) /
                       signedWord(std::uint32_t(current.penaltySamples) + 1u);
  for (const double threshold : {0.5, 1.0, 2.0}) {
    if (ratio > threshold)
      value -= 0.1f;
  }
  if (ratio > 4.0)
    value -= 0.2f;
  budget.count = signedWord(std::uint32_t(budget.count) - 1u);
  task.caster.reset();
  return std::clamp(value, -1.0f, 1.0f);
}

int installCampaignManaReserveLifetime() {
  return 40;
}

} // namespace mnm::reconstruction::combat
