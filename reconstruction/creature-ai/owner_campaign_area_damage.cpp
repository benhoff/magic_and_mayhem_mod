#include "owner_campaign_area_damage.hpp"
#include "owner_campaign_area_detail.hpp"
#include "owner_campaign_wizard_detail.hpp"

#include <algorithm>

namespace mnm::reconstruction::combat {
namespace {

using campaign_detail::areaInRange;
using campaign_detail::signedWord;
using campaign_detail::wizardKind;
using campaign_detail::wrapped;
using FeatureSource = CampaignWizardFeatureSource;

bool pestilence(CampaignAreaDamageSpell spell) {
  return spell == CampaignAreaDamageSpell::pestilence;
}

void nextObservation(CampaignAreaDamageEvaluator &task, const CampaignAreaDamageCandidateServices &s) {
  auto &scan = task.scan;
  task.observation.reset();
  if (pestilence(task.spell)) {
    if (const auto cell = s.nextRegion(scan.list, scan.cursor))
      task.observation = *cell;
  } else if (const auto actor = s.nextActor(scan.list, scan.cursor)) {
    task.observation = *actor;
  }
}

std::optional<Cell> pestilenceAim(CampaignTaskId caster, Cell origin, Cell from,
                                  const CampaignAreaDamageCandidateServices &s) {
  origin = wrapped(origin, s.dimensions);
  if (!areaInRange(from, origin, s.dimensions, s.castRange) || areaInRange(from, origin, s.dimensions, s.radius))
    return std::nullopt;
  for (const auto center : s.activePestilence()) {
    if (areaInRange(origin, wrapped(center, s.dimensions), s.dimensions, s.radius * 2u))
      return std::nullopt;
  }
  return s.placePestilence(caster, origin);
}

CampaignWizardScore scorePestilence(CampaignTaskId caster, unsigned owner, Cell aim, CampaignTaskId opponents,
                                   const CampaignAreaDamageCandidateServices &s) {
  CampaignWizardScore score;
  const auto owned = s.affectedOwnedActors(owner, aim, s.radius);
  const CampaignWizardFeatureSubject enemies{FeatureSource::opponentList, opponents};
  if (s.count(owned) > 0) {
    s.features({FeatureSource::alliedList, owned}, enemies,
               {{-1,6},{-2,2},{-6,2},{-7,2},{-13,2},{-12,4},{59,4},{60,1},{64,1},{65,1},{71,1},{70,6}}, score);
  } else {
    s.features({FeatureSource::caster, caster}, enemies, {{59,4},{60,1},{62,1},{63,1},{70,6},{71,1}}, score);
  }
  const auto mana = s.mana(caster) >> 8;
  if (double(mana) < s.lowManaThreshold)
    s.addMetric(125, int(mana), score.input * 0.125f, score);
  const auto known = s.knownSpells(caster);
  if (std::find(known.begin(), known.end(), 41u) != known.end())
    score.value = float(double(score.value) + 0.1);
  return score;
}

std::optional<CampaignWizardScore> scoreJudgement(const CampaignAreaDamageEvaluator &task, CampaignTaskId opponents,
                                                 const CampaignAreaDamageCandidateServices &s) {
  std::uint32_t benefit = 0;
  auto cursor = s.begin(opponents);
  while (const auto id = s.nextActor(opponents, cursor)) {
    const auto victim = s.actor(*id);
    if (wizardKind(victim.wizard.kind))
      continue;
    const auto resistance = s.power + victim.resistance;
    if (resistance == 0)
      throw std::invalid_argument("campaign Judgement resistance denominator");
    const auto percent = (100u * s.power) / resistance;
    benefit += (percent * std::uint32_t(victim.wizard.health)) / 100u;
  }
  if (benefit == 0)
    return std::nullopt;
  CampaignWizardScore score;
  s.addMetric(129, signedWord(benefit), 5, score);
  const CampaignWizardFeatureSubject caster{FeatureSource::caster, task.scan.caster};
  s.features(caster, {FeatureSource::opponentList, opponents},
             {{-6,0.5f},{-7,0.5f},{64,0.5f},{65,0.5f},{60,1},{-66,1},{59,5},{70,3}}, score);
  const CampaignWizardFeatureSubject context{FeatureSource::opponentContext, task.opponentContext};
  if (s.count(task.opponentList) > 0) {
    s.features({FeatureSource::opponentList, task.opponentList}, context,
               {{-1,0.5f},{-2,0.5f},{-6,0.5f},{-7,0.5f},{59,0.5f},{60,0.5f},{64,0.5f},{65,0.5f}}, score);
  } else {
    s.features(caster, context, {{59,0.5f},{60,0.5f},{64,0.5f},{65,0.5f}}, score);
  }
  return score;
}

} // namespace

CampaignAreaDamageEvaluator::CampaignAreaDamageEvaluator(CampaignAreaDamageSpell selected) : spell(selected) {
  if (!pestilence(spell) && spell != CampaignAreaDamageSpell::judgement)
    throw std::invalid_argument("campaign area damage spell");
}

void prepareCampaignAreaDamageTask(CampaignAreaDamageEvaluator &task, const CampaignTaskSource &source, int tick,
                                   const CampaignAreaDamagePreparationServices &s) {
  auto &scan = task.scan;
  const auto spell = static_cast<unsigned>(task.spell);
  if (!campaign_detail::prepareWizard(scan, source, spell, s.common))
    return;
  const auto caster = s.common.actor(scan.caster);
  const bool ground = pestilence(task.spell);
  if (ground) {
    scan.list = s.regionalObservations(caster.owner, tick);
    if (s.common.count(scan.list) <= 0)
      return;
    const auto owners = s.startSiteOwners(caster.owner);
    if (std::find(owners.begin(), owners.end(), caster.owner) == owners.end())
      return;
    scan.eligible = true;
    scan.cursor = s.common.begin(scan.list);
  } else {
    scan.list = s.nearbyOpponents(caster.owner, wrapped(caster.position, s.common.dimensions), s.castRange);
    if (!campaign_detail::beginWizardScan(scan, s.common))
      return;
  }
  task.opponentContext = s.common.opponentContext(caster.owner);
  if (!ground)
    task.opponentList = s.common.opponentList(task.opponentContext);
  task.advance = true;
  scan.deadline = s.common.deadline(tick, ground ? 32 : 46, source.id);
}

std::optional<float> nextCampaignAreaDamageCandidate(CampaignAreaDamageEvaluator &task, int tick,
    CampaignWizardBudget &budget, const CampaignAreaDamageCandidateServices &s) {
  const auto &scan = task.scan;
  if (!scan.eligible)
    return std::nullopt;
  const bool ground = pestilence(task.spell);
  const auto spell = static_cast<unsigned>(task.spell);
  const auto resetSearch = [&] {
    task.standGrant = ground ? 100 : 50;
    task.resetStandSearch = true;
  };
  if (task.advance) {
    task.advance = false;
    resetSearch();
    nextObservation(task, s);
  }
  while (task.observation && tick <= scan.deadline) {
    auto target = *task.observation;
    const auto caster = s.actor(scan.caster).wizard;
    const auto from = wrapped(caster.position, s.dimensions);
    std::optional<Cell> aim;
    if (ground) {
      aim = pestilenceAim(scan.caster, std::get<Cell>(target), from, s);
      if (aim)
        target = *aim;
    } else {
      const auto victim = s.actor(std::get<CampaignTaskId>(target)).wizard;
      if (!wizardKind(victim.kind)) {
        const auto cell = wrapped(victim.position, s.dimensions);
        if (areaInRange(from, cell, s.dimensions, s.castRange))
          aim = cell;
      }
    }
    if (aim) {
      const auto stand = s.findStand(scan.caster, spell, from, target, budget, task.standGrant, task.resetStandSearch);
      if (s.remaining(budget) <= 0)
        return std::nullopt;
      if (stand) {
        task.candidate = CampaignAreaDamagePlan{target, stand->position, stand->travel};
        const auto opponents = s.affectedOpponents(caster.owner, spell, *aim, s.radius);
        const auto count = s.count(opponents);
        if (ground ? count > 0 : count != 0) {
          const auto score = ground ? std::optional<CampaignWizardScore>(scorePestilence(scan.caster, caster.owner, *aim, opponents, s)) :
                                      scoreJudgement(task, opponents, s);
          if (score) {
            const auto final = s.finalScore(scan.caster, spell, 1, *score);
            task.advance = true;
            return final;
          }
        }
      }
      resetSearch();
    }
    nextObservation(task, s);
  }
  return std::nullopt;
}

void saveCampaignAreaDamageWinner(CampaignAreaDamageEvaluator &task) {
  task.winner = task.candidate;
}

int installCampaignAreaDamageLifetime(CampaignAreaDamageEvaluator &task, const CampaignSphereLifetimeServices &s) {
  const auto &winner = task.winner.value();
  const auto caster = task.scan.caster;
  task.previousOrder = s.snapshotOrder(caster);
  task.issued = false;
  s.moveToStand(caster, winner.stand);
  const auto actor = s.actor(caster);
  const auto rotation = actor.action == 2 && actor.motionSpeed > 0 ? 4608 / actor.motionSpeed : 0;
  const auto movement = signedWord(std::uint32_t(winner.travel) + std::uint32_t(rotation));
  return signedWord(std::uint32_t(std::max(task.scan.wait, movement)) + (pestilence(task.spell) ? 50u : 30u));
}

bool executeCampaignAreaDamageTask(CampaignAreaDamageEvaluator &task, const CampaignAreaDamageExecutionServices &s) {
  const auto &world = s.common;
  const auto caster = task.scan.caster;
  const auto spell = static_cast<unsigned>(task.spell);
  if (task.issued || world.wait(caster, spell, 1) != 0)
    return true;
  if ((world.mana(caster) >> 8) < world.manaCost) {
    world.useMana(caster);
    return true;
  }
  const auto &winner = task.winner.value();
  const auto actor = world.actor(caster);
  if (!(actor.position == winner.stand) || actor.action == 2)
    return true;
  const auto from = wrapped(actor.position, world.dimensions);
  if (const auto aim = std::get_if<Cell>(&winner.target)) {
    if (!world.canCast(caster, spell, from, *aim))
      return true;
    world.castAt(caster, spell, campaign_detail::fineAreaAim(*aim, world.terrainOffset(*aim)));
  } else {
    const auto target = std::get<CampaignTaskId>(winner.target);
    if (!s.canCastTarget(caster, spell, from, target))
      return true;
    s.castTarget(caster, spell, target);
  }
  auto order = task.previousOrder;
  order.destination = wrapped(order.destination, world.dimensions);
  world.restoreOrder(caster, order);
  task.issued = true;
  return true;
}

} // namespace mnm::reconstruction::combat
