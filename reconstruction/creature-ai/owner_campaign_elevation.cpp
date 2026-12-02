#include "owner_campaign_elevation.hpp"
#include "owner_campaign_wizard_detail.hpp"

#include <algorithm>

namespace mnm::reconstruction::combat {
namespace {

using campaign_detail::signedWord;
using campaign_detail::wrapped;
using FeatureSource = CampaignWizardFeatureSource;

bool earthbind(CampaignElevationSpell spell) {
  return spell == CampaignElevationSpell::earthbind;
}

bool targetEligible(CampaignElevationSpell spell, CampaignTaskId id, const CampaignElevationActor &actor,
                    const CampaignElevationCandidateServices &s) {
  if (earthbind(spell))
    return actor.airborne || actor.stance == 15 || actor.secondaryAirborne;

  auto above = actor.wizard.position;
  above.z = signedWord(std::uint32_t(above.z) + 1u);
  if (campaign_detail::wizardKind(actor.wizard.kind) || actor.levitateExcluded ||
      above.z < 0 || above.z >= s.dimensions.z)
    return false;
  const auto tile = s.tile(above);
  return tile.terrain == 0 && (!tile.occupant || *tile.occupant == id);
}

int dropDamage(const CampaignElevationActor &actor, int upper, int lower,
               const CampaignElevationCandidateServices &s) {
  if (lower <= s.minimumLandingLevel || upper <= lower)
    return 0;
  const auto drop = std::min<std::int64_t>(std::int64_t(upper) - lower, 10);
  auto landing = actor.wizard.position;
  landing.z = lower;
  auto terrain = s.tile(landing).terrain;
  if (terrain == 0) {
    --landing.z;
    terrain = s.tile(landing).terrain;
  }
  auto damage = std::uint32_t(drop) * std::uint32_t(actor.dropDamagePerLevel);
  if (s.terrainCategory(terrain) != 1)
    damage *= 2u;
  return signedWord(damage);
}

CampaignWizardScore scoreEarthbind(const CampaignElevationEvaluator &task, CampaignTaskId target,
                                  const CampaignElevationCandidateServices &s) {
  CampaignWizardScore score;
  const auto actor = s.actor(target);
  if (actor.airborne) {
    auto landing = actor.wizard.position;
    while (s.tile(landing).terrain != 0 && landing.z > 0)
      --landing.z;
    const auto impact = dropDamage(actor, actor.wizard.position.z, landing.z, s);
    s.addMetric(129, impact, 1, score);
  }
  const auto caster = task.scan.caster;
  s.features({FeatureSource::opponentContext, s.casterContext(caster)},
             {FeatureSource::target, target, true}, {{-66,1},{60,1},{64,1},{65,2}}, score);
  const CampaignWizardFeatureSubject context{FeatureSource::opponentList, task.preparedOpponents};
  s.features({FeatureSource::opponentContext, s.casterContext(caster)}, context,
             {{-59,1},{60,1},{64,1},{65,1}}, score);
  if (campaign_detail::wizardKind(s.actor(target).wizard.kind))
    s.features({FeatureSource::opponentContext, s.casterContext(caster)}, context,
               {{59,1},{60,1},{62,1},{63,1}}, score);
  return score;
}

CampaignWizardScore scoreLevitate(CampaignTaskId caster, CampaignTaskId target, bool featureFlag,
                                 const CampaignElevationCandidateServices &s) {
  CampaignWizardScore score;
  const auto actor = s.actor(target);
  const auto level = actor.wizard.position.z;
  const auto fall = dropDamage(actor, signedWord(std::uint32_t(level) + 6u), level, s);
  const auto damage = std::min(std::uint32_t(fall), 2u * std::uint32_t(actor.wizard.health));
  s.addMetric(129, signedWord(damage), 1, score);
  s.features({FeatureSource::opponentContext, s.casterContext(caster)},
             {FeatureSource::target, target, featureFlag},
             {{64,4},{-65,6},{60,1},{-66,5},{70,2}}, score);
  const auto position = wrapped(s.actor(target).wizard.position, s.dimensions);
  const auto opponents = s.nearbyOpponents(s.actor(caster).wizard.owner, position, 5);
  if (s.count(opponents) > 0) {
    const auto latest = wrapped(s.actor(target).wizard.position, s.dimensions);
    const auto allies = s.nearbyAllies(s.actor(caster).wizard.owner, latest, 5);
    const auto subject = s.count(allies) > 0
        ? CampaignWizardFeatureSubject{FeatureSource::alliedList, allies}
        : CampaignWizardFeatureSubject{FeatureSource::opponentContext, s.casterContext(caster)};
    s.features(subject, {FeatureSource::opponentList, opponents},
               {{-1,3},{-2,2},{-6,2},{59,2},{60,1},{64,1}}, score);
  }
  if (s.pressured(caster))
    score.value = float(double(score.value) + 0.1);
  return score;
}

unsigned flightTime(Cell stand, const CampaignWizardActor &target, const CampaignSphereLifetimeServices &s) {
  if (!s.speed || s.dimensions.x <= 0 || s.dimensions.y <= 0 ||
      s.dimensions.x > std::numeric_limits<int>::max() / 32 ||
      s.dimensions.y > std::numeric_limits<int>::max() / 32)
    throw std::invalid_argument("campaign Earthbind flight geometry");
  const Extent fineDimensions{s.dimensions.x * 32, s.dimensions.y * 32};
  const auto from = wrapped({signedWord(std::uint32_t(stand.x) * 32u + 16u),
                             signedWord(std::uint32_t(stand.y) * 32u + 16u),
                             signedWord(std::uint32_t(stand.z) * 16u)}, fineDimensions);
  const auto to = wrapped({signedWord(std::uint32_t(target.finePosition.x) + target.centerOffset),
                           signedWord(std::uint32_t(target.finePosition.y) + target.centerOffset),
                           signedWord(std::uint32_t(target.finePosition.z) + target.height)}, fineDimensions);
  const int squared = s.fineDistanceSquared(from, to);
  // The original x87 conversion of a NaN square root yields the indefinite word.
  const auto distance = squared < 0 ? 0x80000000u : std::uint32_t(std::sqrt(double(squared)));
  return distance / s.speed;
}

void restorePreviousOrder(const CampaignElevationEvaluator &task, const CampaignElevationExecutionServices &s) {
  auto order = task.previousOrder;
  order.destination = wrapped(order.destination, s.dimensions);
  s.restoreOrder(task.scan.caster, order);
}

} // namespace

CampaignElevationEvaluator::CampaignElevationEvaluator(CampaignElevationSpell selected) : spell(selected) {
  if (spell != CampaignElevationSpell::earthbind && spell != CampaignElevationSpell::levitate)
    throw std::invalid_argument("campaign elevation spell");
}

void prepareCampaignElevationTask(CampaignElevationEvaluator &task, const CampaignTaskSource &source,
                                  int tick, const CampaignElevationPreparationServices &s) {
  auto &scan = task.scan;
  if (!campaign_detail::prepareWizard(scan, source, static_cast<unsigned>(task.spell), s.common))
    return;
  const auto caster = s.common.actor(scan.caster);
  scan.list = s.nearbyOpponents(caster.owner, wrapped(caster.position, s.common.dimensions), s.range);
  if (!campaign_detail::beginWizardScan(scan, s.common))
    return;
  if (earthbind(task.spell))
    task.preparedOpponents = s.prepareOpponentContext(s.common.actor(scan.caster).owner);
  task.advance = true;
  scan.deadline = s.common.deadline(tick, earthbind(task.spell) ? 23 : 45, source.id);
}

std::optional<float> nextCampaignElevationCandidate(CampaignElevationEvaluator &task, int tick,
    CampaignWizardBudget &budget, const CampaignElevationCandidateServices &s) {
  auto &scan = task.scan;
  if (!scan.eligible)
    return std::nullopt;
  const auto spell = static_cast<unsigned>(task.spell);
  const auto nextTarget = [&] {
    const auto target = s.next(scan.list, scan.cursor);
    task.candidate = target ? std::optional<CampaignSphereCandidate>{{*target, {}, 0}} : std::nullopt;
  };
  const auto resetSearch = [&] {
    task.standGrant = 100;
    task.resetStandSearch = true;
  };
  if (task.advance) {
    task.advance = false;
    resetSearch();
    nextTarget();
  }
  while (task.candidate && tick <= scan.deadline) {
    auto &candidate = *task.candidate;
    const auto target = candidate.target;
    if (targetEligible(task.spell, target, s.actor(target), s)) {
      const auto from = wrapped(s.actor(scan.caster).wizard.position, s.dimensions);
      const auto stand = s.findStand(scan.caster, spell, from, target, budget,
                                     task.standGrant, task.resetStandSearch);
      if (s.remaining(budget) <= 0)
        return std::nullopt;
      if (stand) {
        candidate.stand = stand->position;
        candidate.travel = stand->travel;
        const auto score = earthbind(task.spell) ? scoreEarthbind(task, target, s)
                                                : scoreLevitate(scan.caster, target, stand->targetFeatureFlag, s);
        task.advance = true;
        return s.finalScore(scan.caster, spell, 1, score);
      }
      resetSearch();
    }
    nextTarget();
  }
  return std::nullopt;
}

void saveCampaignElevationWinner(CampaignElevationEvaluator &task) {
  task.winner = task.candidate;
}

int installCampaignElevationLifetime(CampaignElevationEvaluator &task, const CampaignElevationLifetimeServices &s) {
  const auto &winner = task.winner.value();
  const auto caster = task.scan.caster;
  const auto &world = s.common;
  task.previousOrder = world.snapshotOrder(caster);
  task.issued = false;
  const auto stand = wrapped(winner.stand, world.dimensions);

  std::uint32_t delay;
  if (earthbind(task.spell)) {
    world.moveToStand(caster, stand);
    delay = 5u + flightTime(stand, world.actor(winner.target), world);
  } else {
    delay = 10u + campaign_detail::wizardHeightDelay(world.actor(winner.target), world.dimensions.z, s.effectDelay);
    world.moveToStand(caster, stand);
  }
  const auto actor = world.actor(caster);
  const auto rotation = actor.action == 2 && actor.motionSpeed > 0 ? 4608 / actor.motionSpeed : 0;
  const auto movement = signedWord(std::uint32_t(winner.travel) + std::uint32_t(rotation));
  return signedWord(std::uint32_t(std::max(movement, task.scan.wait)) + delay);
}

bool executeCampaignElevationTask(CampaignElevationEvaluator &task, const CampaignElevationExecutionServices &s) {
  const auto caster = task.scan.caster;
  const auto spell = static_cast<unsigned>(task.spell);
  const auto &winner = task.winner.value();
  const bool binding = earthbind(task.spell);
  if (binding && s.actor(winner.target).health == 0) {
    restorePreviousOrder(task, s);
    return false;
  }
  if (task.issued || s.wait(caster, spell, 1) != 0)
    return true;
  if ((s.mana(caster) >> 8) < s.manaCost) {
    s.useMana(caster);
    return true;
  }
  const auto actor = s.actor(caster);
  if (!(actor.position == winner.stand) || actor.action == 2 ||
      (!binding && s.actor(winner.target).health == 0) ||
      !s.canCast(caster, spell, wrapped(actor.position, s.dimensions), winner.target))
    return true;
  s.cast(caster, spell, winner.target);
  restorePreviousOrder(task, s);
  task.issued = true;
  return true;
}

} // namespace mnm::reconstruction::combat
