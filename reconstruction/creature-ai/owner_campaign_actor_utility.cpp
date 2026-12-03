#include "owner_campaign_actor_utility.hpp"
#include "owner_campaign_area_detail.hpp"
#include "owner_campaign_wizard_detail.hpp"

#include <algorithm>

namespace mnm::reconstruction::combat {
namespace {

using campaign_detail::signedWord;
using campaign_detail::wrapped;
using FeatureSource = CampaignWizardFeatureSource;

bool isLure(CampaignActorUtilitySpell spell) {
  return spell == CampaignActorUtilitySpell::lure;
}

void resetStand(CampaignActorUtilityEvaluator &task) {
  task.standGrant = isLure(task.spell) ? 100 : 50;
  task.resetStandSearch = true;
}

bool hostileTo(const CampaignActorUtilityActor &actor, unsigned owner) {
  return owner < actor.hostileTo.size() && actor.hostileTo[owner];
}

Cell lureLinePosition(const CampaignActorUtilityActor &actor, Extent dimensions) {
  auto position = wrapped(actor.wizard.position, dimensions);
  position.z = signedWord(std::uint32_t(position.z) + std::uint32_t(actor.lureLineHeight) - 1u);
  return position;
}

std::optional<CampaignTaskId> lureOpponents(CampaignTaskId target, unsigned owner,
                                            const CampaignActorUtilityCandidateServices &s) {
  const auto candidate = s.actor(target);
  if (candidate.lureSentry)
    return std::nullopt;
  for (const auto sentry : s.lureSentries()) {
    const auto actor = s.actor(sentry);
    if (hostileTo(actor, owner) && actor.lureSentry &&
        !s.lureVisible(lureLinePosition(candidate, s.dimensions), lureLinePosition(actor, s.dimensions),
                       actor.lureLineWidth * 32u))
      return std::nullopt;
  }
  const auto list = s.lureOpponentsNearTarget(target, owner, 20);
  return s.count(list) > 0 ? std::optional<CampaignTaskId>(list) : std::nullopt;
}

bool illusionTarget(const CampaignActorUtilityEvaluator &task, const CampaignActorUtilityActor &target,
                    const CampaignWizardActor &caster, Cell from, const CampaignActorUtilityCandidateServices &s) {
  return (task.includeWizards || !campaign_detail::wizardKind(target.wizard.kind)) &&
         target.active && target.wizard.health != 0 && hostileTo(target, caster.owner) &&
         campaign_detail::areaInRange(from, wrapped(target.wizard.position, s.dimensions), s.dimensions, s.illusionRange);
}

CampaignWizardScore lureScore(CampaignTaskId caster, CampaignTaskId target, unsigned owner,
                              CampaignTaskId opponents, bool flag, const CampaignActorUtilityCandidateServices &s) {
  CampaignWizardScore score;
  const CampaignWizardFeatureSubject context{FeatureSource::opponentContext, s.casterContext(caster)};
  s.features(context, {FeatureSource::target, target, flag}, {{64,3},{60,3},{-71,2},{70,2},{78,2}}, score);
  const auto allies = s.lureAlliesNearTarget(target, owner, 20);
  const CampaignWizardFeatureSubject opposition{FeatureSource::opponentList, opponents};
  if (s.count(allies) > 0) {
    s.features({FeatureSource::alliedList, allies}, opposition,
               {{-1,6},{-2,2},{-4,2},{13,1},{59,5},{60,2},{-71,1},{62,2}}, score);
  } else {
    s.features(context, opposition, {{59,5},{60,2},{62,2},{-71,1}}, score);
  }
  if (s.lureBonus(caster))
    score.value = float(double(score.value) + 0.1);
  return score;
}

CampaignWizardScore illusionScore(const CampaignActorUtilityEvaluator &task, unsigned owner,
                                  const CampaignActorUtilityCandidateServices &s) {
  const auto baseline = s.illusionBaseline(*task.target, task.ownerPopulation, task.memory,
                                          task.casterContext, task.populationScore);
  CampaignWizardScore score{baseline, 25};
  s.features({FeatureSource::alliedList, task.ownerPopulation}, {FeatureSource::opponentList, task.memory},
             {{-57,5},{-71,10}}, score);
  for (const bool penalize : s.illusionPenaltyPlayers(owner)) {
    if (penalize) {
      const auto reduced = double(score.value) - 0.33;
      score.value = reduced < -1.0 ? -1.0f : float(reduced);
    }
  }
  return score;
}

} // namespace

CampaignActorUtilityEvaluator::CampaignActorUtilityEvaluator(CampaignActorUtilitySpell selected) : spell(selected) {
  if (!isLure(spell) && spell != CampaignActorUtilitySpell::illusion)
    throw std::invalid_argument("campaign actor utility spell");
}

void prepareCampaignActorUtilityTask(CampaignActorUtilityEvaluator &task, const CampaignTaskSource &source,
                                     int tick, const CampaignActorUtilityPreparationServices &s) {
  const bool lure = isLure(task.spell);
  auto &scan = task.scan;
  if (!campaign_detail::prepareWizard(scan, source, static_cast<unsigned>(task.spell), s.common))
    return;
  if (!lure) {
    const auto caster = s.firstSourceActor(source.id);
    if (!caster)
      return;
    scan.caster = *caster;
    const auto actor = s.actor(scan.caster);
    if (signedWord(std::uint32_t(actor.illusionCount) + 2u) >= actor.illusionCapacity)
      return;
  }
  const auto caster = s.common.actor(scan.caster);
  const auto from = wrapped(caster.position, s.common.dimensions);
  scan.list = s.nearbyOpponents(caster.owner, from, s.range);
  if (!lure) {
    const auto allies = s.nearbyAllies(caster.owner, from, s.range);
    scan.list = s.combineTargets(scan.list, allies);
  }
  if (!campaign_detail::beginWizardScan(scan, s.common))
    return;
  task.advance = true;
  if (!lure) {
    task.ownerPopulation = s.ownerPopulation(caster.owner);
    task.memory = s.memory(tick);
    task.casterContext = s.casterContext(scan.caster);
  }
  scan.deadline = s.common.deadline(tick, lure ? 25 : 57, source.id);
  if (lure)
    return;

  task.includeWizards = true;
  unsigned wizardCount = 0;
  auto cursor = s.common.begin(task.ownerPopulation);
  while (const auto id = s.next(task.ownerPopulation, cursor)) {
    const auto actor = s.actor(*id);
    if (campaign_detail::wizardKind(actor.wizard.kind) && actor.wizardPopulationMember && ++wizardCount > 1) {
      task.includeWizards = false;
      break;
    }
  }
  CampaignWizardScore population{task.populationScore, 0};
  s.features({FeatureSource::alliedList, task.ownerPopulation}, {FeatureSource::opponentList, task.memory},
             {{-1,4},{-4,2},{-5,2},{59,4},{62,2},{63,2}}, population);
  task.populationScore = population.value;
}

std::optional<float> nextCampaignActorUtilityCandidate(CampaignActorUtilityEvaluator &task, int tick,
    CampaignWizardBudget &budget, const CampaignActorUtilityCandidateServices &s) {
  auto &scan = task.scan;
  if (!scan.eligible)
    return std::nullopt;
  const bool lure = isLure(task.spell);
  const auto spell = static_cast<unsigned>(task.spell);
  const auto advance = [&] { task.target = s.next(scan.list, scan.cursor); };
  if (task.advance) {
    task.advance = false;
    resetStand(task);
    advance();
  }
  if (tick > scan.deadline)
    return std::nullopt;

  // Illusion visits the next cursor entry even when the first fetch returns empty.
  if (!lure && !task.target)
    advance();
  while (task.target) {
    const auto target = *task.target;
    const auto caster = s.actor(scan.caster).wizard;
    const auto from = wrapped(caster.position, s.dimensions);
    const auto opponents = lure ? lureOpponents(target, caster.owner, s) : std::nullopt;
    if (lure ? opponents.has_value() : illusionTarget(task, s.actor(target), caster, from, s)) {
      const auto stand = s.findStand(scan.caster, spell, from, target, budget, task.standGrant,
                                    task.resetStandSearch);
      if (s.remaining(budget) < 1)
        return std::nullopt;
      if (stand) {
        task.candidate = CampaignSphereCandidate{target, stand->position, stand->travel};
        if (!lure)
          budget.count = signedWord(std::uint32_t(budget.count) - 1u);
        const auto score = lure ? lureScore(scan.caster, target, caster.owner, *opponents,
                                            stand->targetFeatureFlag, s)
                                : illusionScore(task, caster.owner, s);
        const auto final = s.finalScore(scan.caster, spell, 1, score);
        if (lure)
          budget.count = signedWord(std::uint32_t(budget.count) - 1u);
        task.advance = true;
        return final;
      }
      resetStand(task);
    }
    advance();
  }
  return std::nullopt;
}

void saveCampaignActorUtilityWinner(CampaignActorUtilityEvaluator &task) {
  task.winner = task.candidate;
}

int installCampaignActorUtilityLifetime(CampaignActorUtilityEvaluator &task,
                                        const CampaignActorUtilityLifetimeServices &s) {
  const auto &winner = task.winner.value();
  const auto caster = task.scan.caster;
  task.previousOrder = s.common.snapshotOrder(caster);
  task.issued = false;
  std::uint32_t extra = 30;
  if (isLure(task.spell)) {
    const auto height = s.lureTargetHeight(winner.target);
    const auto base = s.lureTargetBase(winner.target);
    const auto delay = (std::uint32_t(height) - std::uint32_t(base) + s.mapLevels * 16u) / 12u;
    extra = delay + 15u + std::uint32_t(s.effectDelay / 2);
  }
  s.common.moveToStand(caster, winner.stand);
  const auto actor = s.common.actor(caster);
  const auto rotation = actor.action == 2 && actor.motionSpeed > 0 ? 4608 / actor.motionSpeed : 0;
  const auto movement = signedWord(std::uint32_t(winner.travel) + std::uint32_t(rotation));
  return signedWord(std::uint32_t(std::max(movement, task.scan.wait)) + extra);
}

bool executeCampaignActorUtilityTask(CampaignActorUtilityEvaluator &task,
                                     const CampaignActorUtilityExecutionServices &s) {
  const auto &world = s.common;
  const auto &winner = task.winner.value();
  const auto caster = task.scan.caster;
  const auto spell = static_cast<unsigned>(task.spell);
  const bool lure = isLure(task.spell);
  auto previous = task.previousOrder;
  if (lure && world.actor(winner.target).health == 0) {
    previous.destination = wrapped(previous.destination, world.dimensions);
    world.restoreOrder(caster, previous);
    return false;
  }
  if (task.issued || world.wait(caster, spell, 1) != 0)
    return true;
  if ((world.mana(caster) >> 8) < world.manaCost) {
    world.useMana(caster);
    return true;
  }
  const auto actor = world.actor(caster);
  if (!(actor.position == winner.stand) || actor.action == 2 ||
      (!lure && (!s.active(winner.target) || world.actor(winner.target).health == 0)))
    return true;
  const auto from = wrapped(actor.position, world.dimensions);
  if (!world.canCast(caster, spell, from, winner.target))
    return true;
  world.cast(caster, spell, winner.target);
  previous.destination = wrapped(previous.destination, world.dimensions);
  world.restoreOrder(caster, previous);
  task.issued = true;
  return true;
}

} // namespace mnm::reconstruction::combat
