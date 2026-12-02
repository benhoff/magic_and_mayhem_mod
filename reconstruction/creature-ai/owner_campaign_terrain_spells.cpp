#include "owner_campaign_terrain_spells.hpp"
#include "owner_campaign_area_detail.hpp"
#include "owner_campaign_wizard_detail.hpp"

#include <algorithm>

namespace mnm::reconstruction::combat {
namespace {

using campaign_detail::signedWord;
using campaign_detail::wrapped;
using FeatureSource = CampaignWizardFeatureSource;

bool bury(CampaignTerrainSpell spell) {
  return spell == CampaignTerrainSpell::bury;
}

int rayOffset(int coordinate, int aim, int extent) {
  auto delta = std::uint32_t(coordinate) - std::uint32_t(aim);
  const auto distance = signedWord(signedWord(delta) < 0 ? 0u - delta : delta);
  if (distance > extent / 2)
    delta = signedWord(delta) > 0 ? delta - std::uint32_t(extent) : delta + std::uint32_t(extent);
  return signedWord(9u + delta);
}

int exposure(const CampaignTerrainActor &actor, Cell aim, const CampaignTerrainCandidateServices &s) {
  Cell current{9,9,9};
  const auto position = actor.wizard.position;
  const Cell goal{rayOffset(position.x, aim.x, s.dimensions.x),
                  rayOffset(position.y, aim.y, s.dimensions.y),
                  signedWord(9u + (actor.coarseHeight >> 1) + std::uint32_t(position.z) - std::uint32_t(aim.z))};
  const auto &prediction = s.prediction;
  prediction.beginRay(current, goal);
  int power = signedWord(s.power);
  while (!(current == goal) && power > 0) {
    const Cell next = prediction.stepRay(current);
    power = prediction.attenuate(current, next, power);
    current = next;
  }
  return power;
}

std::uint32_t effectPercent(int exposure, std::uint32_t resistance) {
  const auto strength = std::uint32_t(exposure);
  if (strength + resistance == 0)
    throw std::invalid_argument("campaign terrain spell resistance denominator");
  return strength * 100u / (strength + resistance);
}

std::uint32_t statusValue(CampaignTaskId id, const CampaignTerrainActor &actor, std::uint32_t chance,
                          const CampaignDisenchantScoreServices &rules) {
  std::uint32_t result = 0;
  for (std::size_t i = 0; i < actor.positiveStatus.size(); ++i) {
    if (actor.positiveStatus[i])
      result += chance * rules.positiveValue[i] / 100u;
  }
  const auto mode = rules.protectionMode(id);
  if (mode >= 1 && mode <= rules.protectionValue.size())
    result += chance * rules.protectionValue[mode - 1] / 100u;
  for (std::size_t i = 0; i < actor.negativeStatus.size(); ++i) {
    if (actor.negativeStatus[i])
      result -= chance * rules.negativeValue[i] / 100u;
  }
  return result;
}

int impact(CampaignTerrainSpell spell, Cell aim, CampaignTaskId opponents, CampaignTaskId allies,
           const CampaignTerrainCandidateServices &s) {
  const bool burial = bury(spell);
  std::uint32_t total = 0;
  for (const bool allied : {false, true}) {
    const auto list = allied ? allies : opponents;
    auto cursor = s.begin(list);
    while (const auto id = s.next(list, cursor)) {
      const auto actor = s.actor(*id);
      const auto health = std::uint32_t(actor.wizard.health);
      if (burial && campaign_detail::wizardKind(actor.wizard.kind))
        continue;
      const int power = exposure(actor, aim, s);
      if (power <= 0)
        continue;
      if (burial) {
        const auto damage = health * effectPercent(power, actor.resistance) / 100u;
        total = allied ? total - damage : total + damage;
      } else if (allied && actor.removedByDisenchant) {
        total -= health;
      } else {
        if (!allied) {
          const auto percent = std::min(signedWord(8u * s.disenchant.counter()), 32);
          total += health * std::uint32_t(percent) / 100u;
        }
        const auto value = statusValue(*id, actor, effectPercent(power, actor.resistance), s.disenchant);
        total = allied ? total - 2u * value : total + 2u * value;
      }
    }
  }
  return signedWord(total);
}

std::optional<CampaignWizardScore> scoreTerrain(const CampaignTerrainEvaluator &task, Cell aim,
                                                std::uint32_t radius,
                                                const CampaignTerrainCandidateServices &s) {
  const auto caster = task.scan.caster;
  const auto spell = static_cast<unsigned>(task.spell);
  const auto opponents = s.affectedOpponents(s.actor(caster).wizard.owner, spell, aim, radius);
  const auto allies = s.affectedAllies(s.actor(caster).wizard.owner, spell, aim, radius);
  if (s.count(opponents) == 0)
    return std::nullopt;
  s.prediction.beginEffect(aim, s.power, s.falloff);
  const auto benefit = impact(task.spell, aim, opponents, allies, s);
  if (!bury(task.spell) && benefit <= 0)
    return std::nullopt;
  CampaignWizardScore score;
  s.addMetric(129, benefit, 5, score);
  s.features({FeatureSource::opponentContext, s.casterContext(caster)},
             {FeatureSource::target, *task.observation, true},
             {{-6,0.5f},{-7,0.5f},{64,0.5f},{65,0.5f},{60,1},{-66,1},{70,3}}, score);
  const CampaignWizardFeatureSubject context{FeatureSource::opponentList, task.opponents};
  if (s.count(task.filteredOpponents) > 0) {
    s.features({FeatureSource::alliedList, task.filteredOpponents}, context,
               {{-1,0.5f},{-2,0.5f},{-6,0.5f},{-7,0.5f},{59,0.5f},{60,0.5f},{64,0.5f},{65,0.5f}}, score);
  } else {
    s.features({FeatureSource::opponentContext, s.casterContext(caster)}, context,
               {{59,0.5f},{60,0.5f},{64,0.5f},{65,0.5f}}, score);
  }
  return score;
}

} // namespace

CampaignTerrainEvaluator::CampaignTerrainEvaluator(CampaignTerrainSpell selected) : spell(selected) {
  if (spell != CampaignTerrainSpell::bury && spell != CampaignTerrainSpell::disenchant)
    throw std::invalid_argument("campaign terrain spell");
}

void prepareCampaignTerrainTask(CampaignTerrainEvaluator &task, const CampaignTaskSource &source,
                                int tick, const CampaignTerrainPreparationServices &s) {
  auto &scan = task.scan;
  const auto spell = static_cast<unsigned>(task.spell);
  if (!campaign_detail::prepareWizard(scan, source, spell, s.common))
    return;
  const auto caster = s.common.actor(scan.caster);
  scan.list = s.nearbyOpponents(caster.owner, spell, wrapped(caster.position, s.common.dimensions), s.range);
  if (!campaign_detail::beginWizardScan(scan, s.common))
    return;
  task.opponents = s.opponentContext(s.common.actor(scan.caster).owner);
  task.filteredOpponents = s.filterActors(task.opponents);
  task.advance = true;
  scan.deadline = s.common.deadline(tick, bury(task.spell) ? 20 : 22, source.id);
}

std::optional<float> nextCampaignTerrainCandidate(CampaignTerrainEvaluator &task, int tick,
    CampaignWizardBudget &budget, const CampaignTerrainCandidateServices &s) {
  auto &scan = task.scan;
  if (!scan.eligible)
    return std::nullopt;
  s.prediction.reset();
  const auto spell = static_cast<unsigned>(task.spell);
  const auto resetSearch = [&] {
    task.standGrant = 50;
    task.resetStandSearch = true;
  };
  if (task.advance) {
    task.advance = false;
    resetSearch();
    task.observation = s.next(scan.list, scan.cursor);
  }
  if (!s.falloff)
    throw std::invalid_argument("campaign terrain spell falloff");
  const auto radius = std::uint32_t(std::min(signedWord(s.power / s.falloff), 9));
  while (task.observation && tick <= scan.deadline) {
    const auto rawFrom = s.actor(scan.caster).wizard.position;
    const auto target = s.actor(*task.observation).wizard.position;
    const auto aim = campaign_detail::findAreaAim(target, rawFrom, s.dimensions, s.range, s.tile);
    if (aim) {
      const auto stand = s.findStand(scan.caster, spell, wrapped(rawFrom, s.dimensions), *aim,
                                     budget, task.standGrant, task.resetStandSearch);
      if (s.remaining(budget) <= 0)
        return std::nullopt;
      if (stand) {
        task.candidate = CampaignAreaPlan{*aim, stand->position, stand->travel};
        if (const auto score = scoreTerrain(task, *aim, radius, s)) {
          task.advance = true;
          return s.finalScore(scan.caster, spell, 1, *score);
        }
      }
      resetSearch();
    }
    task.observation = s.next(scan.list, scan.cursor);
  }
  return std::nullopt;
}

void saveCampaignTerrainWinner(CampaignTerrainEvaluator &task) {
  task.winner = task.candidate;
}

int installCampaignTerrainLifetime(CampaignTerrainEvaluator &task, const CampaignSphereLifetimeServices &s) {
  const auto &winner = task.winner.value();
  const auto caster = task.scan.caster;
  task.previousOrder = s.snapshotOrder(caster);
  task.issued = false;
  s.moveToStand(caster, winner.stand);
  const auto actor = s.actor(caster);
  const auto rotation = actor.action == 2 && actor.motionSpeed > 0 ? 4608 / actor.motionSpeed : 0;
  const auto movement = signedWord(std::uint32_t(winner.travel) + std::uint32_t(rotation));
  return signedWord(std::uint32_t(std::max(movement, task.scan.wait)) + (bury(task.spell) ? 50u : 60u));
}

bool executeCampaignTerrainTask(CampaignTerrainEvaluator &task, const CampaignTerrainExecutionServices &s) {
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
  if (!(actor.position == winner.stand) || actor.action == 2 ||
      !world.canCast(caster, spell, wrapped(actor.position, world.dimensions), winner.aim))
    return true;
  world.castAt(caster, spell, campaign_detail::fineAreaAim(winner.aim, world.terrainOffset(winner.aim)));
  if (!bury(task.spell))
    s.resetDisenchantCounter();
  auto order = task.previousOrder;
  order.destination = wrapped(order.destination, world.dimensions);
  world.restoreOrder(caster, order);
  task.issued = true;
  return true;
}

} // namespace mnm::reconstruction::combat
