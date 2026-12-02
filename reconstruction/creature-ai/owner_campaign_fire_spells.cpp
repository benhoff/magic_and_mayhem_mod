#include "owner_campaign_fire_spells.hpp"
#include "owner_campaign_area_detail.hpp"
#include "owner_campaign_wizard_detail.hpp"

#include <algorithm>

namespace mnm::reconstruction::combat {
namespace {

using campaign_detail::areaInRange;
using campaign_detail::effectExposure;
using campaign_detail::signedWord;
using campaign_detail::wrapped;
using FeatureSource = CampaignWizardFeatureSource;

bool isFire(CampaignFireSpell spell) {
  return spell == CampaignFireSpell::fire;
}

bool bombardmentEffect(const CampaignBombardmentEffect &effect) {
  return effect.spell == 69 || effect.spell == 70;
}

struct FireImpact {
  std::uint32_t total = 0;
  int wizards = 0;
  std::uint32_t cheapest = 0x7fffffffu;
};

void addFireImpact(FireImpact &impact, const CampaignFireActor &actor, bool allied,
                    std::uint32_t divisor) {
  const int product = signedWord(std::uint32_t(actor.fireProfileFactor) * std::uint32_t(actor.fireValue));
  const int denominator = signedWord(divisor);
  if (denominator == 0 || (denominator == -1 && product == std::numeric_limits<int>::min()))
    throw std::invalid_argument("campaign Fire profile divisor");
  const int bonus = product / denominator;
  if (allied) {
    impact.total += std::uint32_t(signedWord(0u - 3u * std::uint32_t(actor.fireValue)) / 2) - std::uint32_t(bonus);
    return;
  }
  const auto damage = std::uint32_t(actor.fireValue) + std::uint32_t(bonus / (actor.reducedFireBonus ? 4 : 2));
  impact.total += damage;
  if (campaign_detail::wizardKind(actor.wizard.kind)) {
    if (damage == 0)
      throw std::invalid_argument("campaign Fire wizard forecast divisor");
    ++impact.wizards;
    impact.cheapest = std::min(impact.cheapest, std::uint32_t(actor.wizard.health) / damage);
  }
}

void addFireballImpact(FireImpact &impact, bool allied, bool caster,
                       std::uint32_t health, std::uint32_t damage) {
  if (allied && caster) {
    const auto multiplier = (health >> 1) <= damage ? 200u : 20u;
    impact.total -= damage * multiplier;
    return;
  }
  const auto value = health < damage ? 2u * health : damage;
  impact.total += allied ? 0u - value : value;
}

FireImpact forecast(const CampaignFireEvaluator &task, Cell aim, std::uint32_t power, std::uint32_t radius,
                    unsigned owner, CampaignTaskId opponents, CampaignTaskId allies,
                    const CampaignFireCandidateServices &s) {
  FireImpact impact;
  const bool fire = isFire(task.spell);
  for (const bool allied : {false, true}) {
    const auto list = allied ? allies : opponents;
    auto cursor = s.begin(list);
    while (const auto id = s.next(list, cursor)) {
      const auto actor = s.actor(*id);
      const auto damage = effectExposure(actor.wizard.position, actor.coarseHeight, aim, s.dimensions, power, s.ray);
      if (damage <= 0)
        continue;
      if (fire) {
        if (s.fireSusceptible(*id))
          addFireImpact(impact, actor, allied, s.fireDivisor);
      } else {
        addFireballImpact(impact, allied, *id == task.scan.caster,
                          std::uint32_t(actor.wizard.health), std::uint32_t(damage));
      }
    }
  }
  if (!fire) {
    for (const auto id : s.observedEffects()) {
      const auto effect = s.effect(id, owner);
      if (!bombardmentEffect(effect) || !areaInRange(aim, wrapped(effect.position, s.dimensions), s.dimensions, radius))
        continue;
      auto position = effect.position;
      position.z = signedWord(std::uint32_t(position.z) - 3u);
      const auto damage = effectExposure(position, 0, aim, s.dimensions, power, s.ray);
      if (damage > 0) {
        const auto weighted = signedWord((effect.allied ? 0u - 3u : 3u) * std::uint32_t(damage)) / 2;
        impact.total += std::uint32_t(weighted);
      }
    }
  }
  return impact;
}

std::optional<float> scoreCandidate(const CampaignFireEvaluator &task, Cell aim, unsigned owner,
                                   std::uint32_t radius, std::uint32_t power, std::uint32_t falloff,
                                   bool targetFeatureFlag, const CampaignFireCandidateServices &s) {
  const auto caster = task.scan.caster;
  const auto spell = static_cast<unsigned>(task.spell);
  const auto opponents = s.affectedOpponents(owner, aim, radius);
  const auto allies = s.affectedAllies(owner, aim, radius);
  if (s.count(opponents) == 0 && task.pendingEffects.empty())
    return std::nullopt;
  const bool fire = isFire(task.spell);
  s.beginEffect(aim, power, falloff, fire);
  const auto impact = forecast(task, aim, power, radius, owner, opponents, allies, s);
  if (signedWord(impact.total) <= 0)
    return std::nullopt;
  if (fire && impact.wizards != 0 && impact.cheapest * s.manaCost <= (s.mana(caster) >> 8))
    return 1.0f;

  CampaignWizardScore score;
  if (fire) {
    score.input = float(impact.wizards);
    score.value = float(double(impact.wizards) * 0.2);
  }
  s.addMetric(129, signedWord(impact.total), fire ? 4.0f : 5.0f, score);
  const CampaignWizardFeatureSubject context{FeatureSource::opponentContext, s.casterContext(caster)};
  const CampaignWizardFeatureSubject opposing{FeatureSource::opponentList, task.opponents};
  if (task.pendingEffects.empty()) {
    const CampaignWizardFeatureSubject target{FeatureSource::target, *task.observation, fire || targetFeatureFlag};
    if (fire)
      s.features(context, target, {{-6,0.5f},{-7,0.5f},{-61,0.5f},{64,0.5f},{65,0.5f},{60,1},{70,3}}, score);
    else
      s.features(context, target, {{-6,0.5f},{-7,0.5f},{64,0.5f},{65,0.5f},{60,1},{-66,1},{70,3}}, score);
  }
  if (s.count(task.filteredOpponents) > 0) {
    const CampaignWizardFeatureSubject filtered{FeatureSource::alliedList, task.filteredOpponents};
    if (fire)
      s.features(filtered, opposing, {{-1,0.5f},{-2,0.5f},{-6,0.5f},{-7,0.5f},
                                       {-61,0.5f},{59,0.5f},{60,0.5f},{64,0.5f},{65,0.5f}}, score);
    else
      s.features(filtered, opposing, {{-1,0.5f},{-2,0.5f},{-6,0.5f},{-7,0.5f},
                                       {59,0.5f},{60,0.5f},{64,0.5f},{65,0.5f}}, score);
  } else if (fire) {
    s.features(context, opposing, {{-61,0.5f},{59,0.5f},{60,0.5f},{64,0.5f},{65,0.5f}}, score);
  } else {
    s.features(context, opposing, {{59,0.5f},{60,0.5f},{64,0.5f},{65,0.5f}}, score);
  }
  return s.finalScore(caster, spell, 1, score);
}

} // namespace

CampaignFireEvaluator::CampaignFireEvaluator(CampaignFireSpell selected) : spell(selected) {
  if (!isFire(spell) && spell != CampaignFireSpell::superFireball)
    throw std::invalid_argument("campaign fire spell");
}

void prepareCampaignFireTask(CampaignFireEvaluator &task, const CampaignTaskSource &source,
                             int tick, const CampaignFirePreparationServices &s) {
  auto &scan = task.scan;
  const auto spell = static_cast<unsigned>(task.spell);
  if (!campaign_detail::prepareWizard(scan, source, spell, s.common))
    return;
  const auto caster = s.common.actor(scan.caster);
  const auto from = wrapped(caster.position, s.common.dimensions);
  scan.list = s.nearbyOpponents(caster.owner, from, s.range);
  const bool fire = isFire(task.spell);
  if (s.common.count(scan.list) <= 0 &&
      (fire || s.countOpposingEffects(caster.owner, from, s.range) == 0))
    return;
  scan.cursor = s.common.begin(scan.list);
  scan.eligible = true;
  task.opponents = s.common.opponentContext(caster.owner);
  task.filteredOpponents = s.filterActors(task.opponents);
  if (!fire)
    task.pendingEffects = s.observedEffects();
  task.observation.reset();
  task.advance = true;
  scan.deadline = s.common.deadline(tick, fire ? 29 : 31, source.id);
}

std::optional<float> nextCampaignFireCandidate(CampaignFireEvaluator &task, int tick,
    CampaignWizardBudget &budget, const CampaignFireCandidateServices &s) {
  auto &scan = task.scan;
  if (!scan.eligible)
    return std::nullopt;
  s.resetPrediction();
  const bool fire = isFire(task.spell);
  const auto power = fire ? (s.fireStrength * 5u + 15u) * 4u : s.superFireballPower;
  const auto falloff = fire ? 20u : s.superFireballFalloff;
  if (falloff == 0)
    throw std::invalid_argument("campaign Super Fireball falloff");
  const auto radius = fire ? std::min(power / falloff, 9u) :
                             std::uint32_t(std::min(signedWord(power / falloff), 9));
  const auto resetSearch = [&] {
    task.standGrant = 50;
    task.resetStandSearch = true;
  };
  const auto nextActor = [&] { task.observation = s.next(scan.list, scan.cursor); };
  if (task.advance) {
    task.advance = false;
    resetSearch();
    if (task.pendingEffects.empty())
      nextActor();
  }
  while (tick <= scan.deadline && (!task.pendingEffects.empty() || task.observation)) {
    const bool observedEffect = !task.pendingEffects.empty();
    const auto caster = s.actor(scan.caster).wizard;
    const auto from = wrapped(caster.position, s.dimensions);
    std::optional<Cell> target;
    if (observedEffect) {
      const auto effect = s.effect(task.pendingEffects.back(), caster.owner);
      if (effect.active && !effect.allied && bombardmentEffect(effect)) {
        target = effect.position;
        target->z = signedWord(std::uint32_t(target->z) - 3u);
      }
    } else if (!fire || s.fireSusceptible(*task.observation)) {
      target = s.actor(*task.observation).wizard.position;
    }

    const auto aim = target ? campaign_detail::findAreaTile(*target, caster.position, s.dimensions, s.tile)
                            : std::nullopt;
    if (aim &&
        (!fire || (!areaInRange(from, *aim, s.dimensions, radius + 1u) &&
                   !s.casterInEffect(scan.caster, *aim, radius + 1u))) &&
        areaInRange(from, *aim, s.dimensions, s.range)) {
      const auto stand = s.findStand(scan.caster, static_cast<unsigned>(task.spell), from, *aim,
                                     budget, task.standGrant, task.resetStandSearch);
      if (s.remaining(budget) < 1)
        return std::nullopt;
      if (stand) {
        task.candidate = CampaignAreaPlan{*aim, stand->position, stand->travel};
        if (const auto score = scoreCandidate(task, *aim, caster.owner, radius, power, falloff, stand->targetFeatureFlag, s)) {
          if (observedEffect)
            task.pendingEffects.pop_back();
          task.advance = true;
          return score;
        }
      }
      resetSearch();
    }
    if (observedEffect)
      task.pendingEffects.pop_back();
    if (task.pendingEffects.empty())
      nextActor();
  }
  return std::nullopt;
}

void saveCampaignFireWinner(CampaignFireEvaluator &task) {
  task.winner = task.candidate;
}

int installCampaignFireLifetime(CampaignFireEvaluator &task, const CampaignSphereLifetimeServices &s) {
  const auto &winner = task.winner.value();
  const auto caster = task.scan.caster;
  task.previousOrder = s.snapshotOrder(caster);
  task.issued = false;
  s.moveToStand(caster, winner.stand);
  const auto actor = s.actor(caster);
  const auto rotation = actor.action == 2 && actor.motionSpeed > 0 ? 4608 / actor.motionSpeed : 0;
  const auto movement = signedWord(std::uint32_t(winner.travel) + std::uint32_t(rotation));
  return signedWord(std::uint32_t(std::max(movement, task.scan.wait)) + 60u);
}

bool executeCampaignFireTask(CampaignFireEvaluator &task, const CampaignAreaExecutionServices &s) {
  const auto caster = task.scan.caster;
  const auto spell = static_cast<unsigned>(task.spell);
  if (task.issued || s.wait(caster, spell, 1) != 0)
    return true;
  if ((s.mana(caster) >> 8) < s.manaCost) {
    s.useMana(caster);
    return true;
  }
  const auto &winner = task.winner.value();
  const auto actor = s.actor(caster);
  if (!(actor.position == winner.stand) || actor.action == 2 ||
      !s.canCast(caster, spell, wrapped(actor.position, s.dimensions), winner.aim))
    return true;
  s.castAt(caster, spell, campaign_detail::fineAreaAim(winner.aim, s.terrainOffset(winner.aim)));
  auto order = task.previousOrder;
  order.destination = wrapped(order.destination, s.dimensions);
  s.restoreOrder(caster, order);
  task.issued = true;
  return true;
}

} // namespace mnm::reconstruction::combat
