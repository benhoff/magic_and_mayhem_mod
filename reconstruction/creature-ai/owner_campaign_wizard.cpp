#include "owner_campaign_wizard.hpp"
#include "owner_campaign_numeric.hpp"

#include <cmath>
#include <new>

namespace mnm::reconstruction::combat {
namespace {

using campaign_detail::signedWord;
using campaign_detail::wizardKind;
using campaign_detail::wrapped;

bool prepareWizard(CampaignWizardScan &scan, const CampaignTaskSource &source,
                   unsigned spell, const CampaignWizardPreparationServices &s) {
  scan.eligible = false;
  if (source.brain != 1 || source.hasParent || source.summonRestricted || !source.actor)
    return false;
  const auto wait = s.availability(source.id, spell);
  if (!wait)
    return false;
  scan.wait = *wait;
  if (scan.wait == std::numeric_limits<int>::max())
    return false;
  scan.caster = *source.actor;
  return true;
}

bool beginWizardScan(CampaignWizardScan &scan, const CampaignWizardPreparationServices &s) {
  if (s.count(scan.list) <= 0)
    return false;
  scan.eligible = true;
  scan.cursor = s.begin(scan.list);
  return true;
}

int scaledCoordinate(int cell, unsigned units, int center, int offset = 0) {
  return signedWord(std::uint32_t(cell) * units + std::uint32_t(center) + std::uint32_t(offset));
}

Cell fineCenter(const CampaignWizardActor &actor) {
  return {scaledCoordinate(actor.finePosition.x, 1, actor.centerOffset),
          scaledCoordinate(actor.finePosition.y, 1, actor.centerOffset),
          scaledCoordinate(actor.finePosition.z, 1, actor.height)};
}

Cell standCenter(Cell cell, int center, Cell offset) {
  return {scaledCoordinate(cell.x, 32, center, offset.x),
          scaledCoordinate(cell.y, 32, center, offset.y),
          scaledCoordinate(cell.z, 16, 0, offset.z)};
}

Extent fineExtent(Extent dimensions) {
  if (dimensions.x <= 0 || dimensions.y <= 0 ||
      dimensions.x > std::numeric_limits<int>::max() / 32 ||
      dimensions.y > std::numeric_limits<int>::max() / 32)
    throw std::invalid_argument("campaign sphere fine map dimensions");
  return {dimensions.x * 32, dimensions.y * 32};
}

struct SphereImpactScore {
  std::uint32_t damage = 0;
  int wizards = 0;
  bool hitsCaster = false;
};

SphereImpactScore scoreSphereTrajectory(CampaignTaskId caster, CampaignTaskId target,
                                         Cell stand, const CampaignSphereCandidateServices &s,
                                         CampaignWizardBudget &budget) {
  const auto sourceActor = s.common.actor(caster);
  const auto targetActor = s.common.actor(target);
  const auto extents = fineExtent(s.common.dimensions);
  const auto launch = standCenter(stand, sourceActor.centerOffset, sourceActor.launchOffset);
  const Cell origin{launch.x, launch.y, scaledCoordinate(launch.z, 1, sourceActor.height)};
  s.beginTrajectory(caster, target, wrapped(origin, extents),
                    wrapped(fineCenter(targetActor), extents), s.speed);

  SphereImpactScore result;
  for (int remaining = s.motionSteps; remaining > 0; --remaining) {
    const auto impact = s.step();
    if (impact.result == CampaignSphereMotionResult::stop)
      break;
    if (impact.result == CampaignSphereMotionResult::bounce) {
      s.ignoreActor(std::nullopt);
      s.bounce();
      budget.count = signedWord(std::uint32_t(budget.count) - 1);
    }
    if (impact.result != CampaignSphereMotionResult::progress || !impact.hit)
      continue;
    if (*impact.hit == caster) {
      result.hitsCaster = true;
      continue;
    }
    const auto hit = s.common.actor(*impact.hit);
    const bool wizard = wizardKind(hit.kind);
    auto damage = s.damage;
    if (hit.defended)
      damage = ((100u - s.defensePercent) * damage) / 100u;
    if (hit.specialDefense)
      damage = signedWord(damage) < s.specialDefenseThreshold || wizard ? 0u : std::uint32_t(hit.health);
    result.wizards += wizard;
    damage = std::min(damage, std::uint32_t(hit.health) * 2u);
    result.damage += hit.owner == sourceActor.owner ? 0u - damage : damage;
    s.ignoreActor(target);
  }
  budget.count = signedWord(std::uint32_t(budget.count) - 2);
  return result;
}

float scoreSphere(const CampaignSphereEvaluator &task, const CampaignSphereCandidate &candidate,
                  const CampaignSphereStand &stand, const SphereImpactScore &impact,
                  const CampaignWizardCandidateServices &s) {
  using Source = CampaignWizardFeatureSource;
  CampaignWizardScore score;
  s.addScore(signedWord(impact.damage), 5.0f, score);
  s.features({Source::caster, task.scan.caster},
             {Source::target, candidate.target, stand.targetFeatureFlag},
             {-6, -7, 64, 65, 70}, score);
  if (s.count(task.opponentList) > 0) {
    s.features({Source::opponentList, task.opponentList},
               {Source::opponentContext, task.opponentContext},
               {-1, -2, -6, -7, 59, 60, 64, 65}, score);
  } else {
    s.features({Source::caster, task.scan.caster},
               {Source::opponentContext, task.opponentContext}, {-59, 60, 64, 65}, score);
  }
  score.value = static_cast<float>(double(score.value) + double(impact.wizards) * 0.125);
  return s.finalScore(task.scan.caster, 73, 1, score);
}

} // namespace

std::unique_ptr<CampaignCureEvaluator> makeCampaignCureEvaluator() {
  return std::unique_ptr<CampaignCureEvaluator>(new (std::nothrow) CampaignCureEvaluator{});
}

void prepareCampaignCureTask(CampaignCureEvaluator &task, const CampaignTaskSource &source,
                            int tick, const CampaignWizardPreparationServices &s) {
  auto &scan = task.scan;
  if (!prepareWizard(scan, source, 41, s))
    return;
  const auto caster = s.actor(scan.caster);
  scan.list = s.allies(caster.owner, caster.alternateAllyList);
  if (beginWizardScan(scan, s))
    scan.deadline = s.deadline(tick, task.kind, source.id);
}

std::optional<float> nextCampaignCureCandidate(CampaignCureEvaluator &task, int tick,
                                                const CampaignCureCandidateServices &s) {
  auto &scan = task.scan;
  if (!scan.eligible)
    return std::nullopt;
  const auto &common = s.common;
  task.candidate = common.next(scan.list, scan.cursor);
  while (task.candidate && tick <= scan.deadline) {
    const auto id = *task.candidate;
    const auto target = common.actor(id);
    if (!target.treatmentBlocked && !target.treatmentExcluded) {
      const auto missing = std::uint32_t(common.maximumHealth(id)) - std::uint32_t(target.health);
      const auto danger = std::uint32_t(target.health) - std::uint32_t(target.recentDamage / 2);
      const bool urgent = danger < std::uint32_t(common.maximumHealth(id) / 2);
      if (urgent || missing >= s.healing) {
        const auto from = wrapped(common.actor(scan.caster).position, common.dimensions);
        if (s.canCast(scan.caster, from, id)) {
          CampaignWizardScore score;
          const CampaignWizardFeatureSubject subject{CampaignWizardFeatureSource::target, id, urgent};
          if (urgent && wizardKind(common.actor(id).kind)) {
            score = {1.0f, 1.0f};
          } else {
            const auto list = common.featureList(subject);
            if (common.count(list) > 0) {
              common.features(subject, {CampaignWizardFeatureSource::opponentList, list},
                              {12, 6, 7, -64, -65}, score);
            }
          }
          const auto priority = target.curePriority && !target.curePrioritySuppressed ? 50u : 0u;
          common.addScore(signedWord(std::min(missing, s.healing) +
                                     std::uint32_t(target.recentDamage) + priority), 1.0f, score);
          return common.finalScore(scan.caster, 41, 1, score);
        }
      }
    }
    task.candidate = common.next(scan.list, scan.cursor);
  }
  return std::nullopt;
}

void saveCampaignCureWinner(CampaignCureEvaluator &task) {
  task.winner = task.candidate;
}

int installCampaignCureLifetime(CampaignCureEvaluator &task, const CampaignCureLifetimeServices &s) {
  task.execution = {41, task.scan.caster, task.winner.value(), false};
  std::uint32_t delay = 0;
  if (s.mode == 0) {
    if (s.beginPropagation()) {
      do {
        ++delay;
      } while (!s.stepPropagation());
    }
  } else if (s.mode == 3) {
    const auto actor = s.actor(task.execution.target);
    delay = (std::uint32_t(actor.height) - std::uint32_t(actor.finePosition.z) +
             std::uint32_t(s.mapLevels) * 16u) / 12u + std::uint32_t(s.effectDelay / 2);
  } else {
    throw std::invalid_argument("unresolved campaign cure lifetime mode");
  }
  return signedWord(std::uint32_t(task.scan.wait) + 5u + delay);
}

std::unique_ptr<CampaignSphereEvaluator> makeCampaignSphereEvaluator() {
  return std::unique_ptr<CampaignSphereEvaluator>(new (std::nothrow) CampaignSphereEvaluator{});
}

void prepareCampaignSphereTask(CampaignSphereEvaluator &task, const CampaignTaskSource &source,
                               int tick, const CampaignWizardPreparationServices &s) {
  auto &scan = task.scan;
  if (!prepareWizard(scan, source, 73, s))
    return;
  const auto caster = s.actor(scan.caster);
  const auto position = wrapped(caster.position, s.dimensions);
  scan.list = s.opponentsNear(caster.owner, position, s.observerOwner);
  if (!beginWizardScan(scan, s))
    return;
  task.opponentContext = s.opponentContext(s.actor(scan.caster).owner);
  task.opponentList = s.opponentList(task.opponentContext);
  task.advance = true;
  scan.deadline = s.deadline(tick, task.kind, source.id);
}

std::optional<float> nextCampaignSphereCandidate(CampaignSphereEvaluator &task, int tick,
    CampaignWizardBudget &budget, const CampaignSphereCandidateServices &s) {
  auto &scan = task.scan;
  if (!scan.eligible)
    return std::nullopt;
  const auto advance = [&] {
    task.resetStandSearch = true;
    task.standGrant = 25;
    const auto target = s.common.next(scan.list, scan.cursor);
    task.candidate = target ? std::optional<CampaignSphereCandidate>{{*target, {}, 0}} : std::nullopt;
  };
  if (task.advance) {
    task.advance = false;
    advance();
  }
  while (task.candidate && tick <= scan.deadline) {
    auto &candidate = *task.candidate;
    const auto from = wrapped(s.common.actor(scan.caster).position, s.common.dimensions);
    const auto stand = s.findStand(scan.caster, from, candidate.target, budget,
                                   task.standGrant, task.resetStandSearch);
    if (s.remaining(budget) <= 0)
      return std::nullopt;
    if (stand) {
      candidate.stand = stand->position;
      candidate.travel = stand->travel;
      const auto impact = scoreSphereTrajectory(scan.caster, candidate.target, candidate.stand, s, budget);
      if (!impact.hitsCaster) {
        const auto score = scoreSphere(task, candidate, *stand, impact, s.common);
        task.advance = true;
        return score;
      }
    }
    advance();
  }
  return std::nullopt;
}

void saveCampaignSphereWinner(CampaignSphereEvaluator &task) {
  task.winner = task.candidate;
}

int installCampaignSphereLifetime(CampaignSphereEvaluator &task, const CampaignSphereLifetimeServices &s) {
  const auto &winner = task.winner.value();
  const auto caster = task.scan.caster;
  task.execution.after = s.snapshotOrder(caster);
  task.execution.cast = {73, caster, winner.target, false};
  task.execution.stand = wrapped(winner.stand, s.dimensions);
  s.moveToStand(caster, task.execution.stand);
  const auto extents = fineExtent(s.dimensions);
  const auto target = wrapped(fineCenter(s.actor(winner.target)), extents);
  const auto stand = wrapped(standCenter(task.execution.stand, 16, {}), extents);
  const auto squared = s.fineDistanceSquared(stand, target);
  if (squared < 0 || !s.speed)
    throw std::invalid_argument("campaign sphere flight time");
  const auto distance = static_cast<std::uint32_t>(std::sqrt(double(squared)));
  const auto actor = s.actor(caster);
  const auto rotation = actor.action == 2 && actor.motionSpeed > 0 ? 4608 / actor.motionSpeed : 0;
  const int movement = signedWord(std::uint32_t(winner.travel) + std::uint32_t(rotation));
  return signedWord(std::uint32_t(std::max(movement, task.scan.wait)) + distance / s.speed);
}

} // namespace mnm::reconstruction::combat
