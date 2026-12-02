#include "owner_campaign_summon_effects.hpp"
#include "owner_campaign_area_detail.hpp"
#include "owner_campaign_wizard_detail.hpp"

#include <algorithm>

namespace mnm::reconstruction::combat {
namespace {

using campaign_detail::signedWord;
using campaign_detail::wrapped;
using FeatureSource = CampaignWizardFeatureSource;
using Spell = CampaignSummonEffectSpell;

bool eagerAdvance(Spell spell) {
  return spell == Spell::guardian || spell == Spell::totemOfFear;
}

bool usesAlliedActors(Spell spell) {
  return spell == Spell::totemOfFear || spell == Spell::lorelei;
}

unsigned taskKind(Spell spell) {
  switch (spell) {
    case Spell::totemOfLife: return 34;
    case Spell::guardian: return 35;
    case Spell::totemOfFear: return 55;
    case Spell::lorelei: return 56;
  }
  throw std::invalid_argument("campaign summon effect spell");
}

void resetStand(CampaignSummonEffectEvaluator &task) {
  task.standGrant = 50;
  task.resetStandSearch = true;
}

void nextObservation(CampaignSummonEffectEvaluator &task, const CampaignSummonEffectCandidateServices &s) {
  if (task.regional) {
    task.observation = s.nextObservation(task.scan.list, task.scan.cursor);
    if (task.observation)
      return;
    task.regional = false;
  }
  if (task.spell != Spell::lorelei)
    task.observation = s.nextObservation(task.ownedObservations, task.ownedCursor);
}

struct EffectOverlap {
  bool lorelei = false, alliedGuardian = false, enemyGuardian = false, pestilence = false;
};

Cell loreleiOrigin(Cell origin, const CampaignWizardActor &actor, const CampaignSummonEffectCandidateServices &s) {
  const auto radius = s.radius + 1u;
  for (const auto &site : s.startSites(actor.owner)) {
    const auto center = wrapped(site.position, s.dimensions);
    if (!campaign_detail::areaInRange(center, origin, s.dimensions, radius))
      continue;
    if (site.ownerMetric >= 60)
      return origin;
    const auto initial = origin;
    auto dx = wrapped_difference(origin.x, center.x, s.dimensions.x);
    auto dy = wrapped_difference(origin.y, center.y, s.dimensions.y);
    if (dx == 0 && dy == 0) {
      dx = campaign_detail::areaOffsetToward(actor.position.x, origin.x, s.dimensions.x);
      dy = campaign_detail::areaOffsetToward(actor.position.y, origin.y, s.dimensions.y);
      if (dx == 0 && dy == 0)
        dx = dy = 1;
    }
    dx = (dx > 0) - (dx < 0);
    dy = (dy > 0) - (dy < 0);
    const auto step = [&] {
      origin = wrapped({origin.x + dx, origin.y + dy, origin.z}, s.dimensions);
    };
    const auto clearance = site.relatedOwner == actor.owner ? radius : 3u;
    if (!campaign_detail::areaInRange(center, origin, s.dimensions, clearance))
      return origin;
    // Degenerate extents can wrap the entire walk back to its starting cell.
    do {
      step();
    } while (!(origin == initial) && campaign_detail::areaInRange(center, origin, s.dimensions, clearance));
    return origin;
  }
  return origin;
}

std::optional<EffectOverlap> nearbyEffects(Cell center, unsigned owner, CampaignSummonEffectSpell spell,
                                           const CampaignSummonEffectCandidateServices &s) {
  EffectOverlap overlap;
  const auto selected = static_cast<unsigned>(spell);
  const auto exclusionRadius = spell == Spell::totemOfLife ? s.radius + 5u :
                               usesAlliedActors(spell) ? s.radius * 2u : s.radius;
  for (const auto &effect : s.observedEffects(owner)) {
    if (effect.spell == selected) {
      if ((effect.allied || usesAlliedActors(spell)) &&
          campaign_detail::areaInRange(center, wrapped(effect.position, s.dimensions), s.dimensions, exclusionRadius))
        return std::nullopt;
      continue;
    }
    if (spell == Spell::totemOfFear)
      continue;
    const bool guardianOrPestilence = effect.spell == 70 || effect.spell == 65;
    if (effect.spell != 92 && (spell == Spell::guardian || !guardianOrPestilence))
      continue;
    const auto radius = spell == Spell::lorelei ? s.loreleiOverlapRadius : s.radius;
    if (!campaign_detail::areaInRange(center, wrapped(effect.position, s.dimensions), s.dimensions, radius))
      continue;
    switch (effect.spell) {
      case 92: overlap.lorelei = true; break;
      case 70:
        if (effect.allied)
          overlap.alliedGuardian = true;
        else
          overlap.enemyGuardian = true;
        break;
      case 65: overlap.pestilence = true; break;
    }
  }
  if (spell == Spell::lorelei && overlap.enemyGuardian)
    return std::nullopt;
  return overlap;
}

int totemHealing(CampaignTaskId list, const CampaignSummonEffectCandidateServices &s) {
  std::uint32_t benefit = 0;
  auto cursor = s.begin(list);
  while (const auto id = s.nextActor(list, cursor)) {
    const auto actor = s.totemTarget(*id);
    const auto maximum = s.maximumHealth(*id);
    const auto wizard = campaign_detail::wizardKind(actor.kind);
    if (actor.health < maximum) {
      const auto missing = maximum - actor.health;
      benefit += wizard ? missing : missing / 2;
    }
    if (actor.healingStatusBonus)
      benefit += wizard ? 20 : 10;
  }
  return signedWord(benefit);
}

CampaignWizardScore scorePlacement(const CampaignSummonEffectEvaluator &task, CampaignTaskId owned,
    CampaignTaskId opponents, const EffectOverlap &effect, const CampaignSummonEffectCandidateServices &s) {
  CampaignWizardScore score;
  const CampaignWizardFeatureSubject friends{FeatureSource::alliedList, owned};
  const CampaignWizardFeatureSubject enemies{FeatureSource::opponentList, opponents};
  const auto caster = task.scan.caster;
  if (task.spell == Spell::guardian) {
    if (task.regional)
      s.features(friends, enemies, {{1,1},{6,1},{7,1},{59,3},{64,2},{65,2},{70,12}}, score);
    else
      s.features(friends, enemies, {{1,1},{6,1},{7,1},{12,12},{59,3},{64,2},{65,2}}, score);
    if (effect.lorelei)
      score.value = float(double(score.value) + 0.1);
  } else if (task.spell == Spell::totemOfLife) {
    s.features(friends, enemies, {{1,4},{6,2},{7,2},{12,12},{59,1},{64,1},{65,1}}, score);
    if (effect.lorelei)
      score.value = float(double(score.value) - 0.1);
    if (effect.alliedGuardian)
      score.value = float(double(score.value) + 0.1);
    if (effect.enemyGuardian)
      score.value = float(double(score.value) - 0.2);
    if (effect.pestilence)
      score.value = float(double(score.value) + 0.1);
    s.addMetric(-55, s.casterRegionMetric(caster), 2, score);
    s.addMetric(129, totemHealing(owned, s), 2, score);
  } else if (task.spell == Spell::totemOfFear) {
    if (task.regional)
      s.features(friends, enemies, {{1,1},{-6,1},{7,2},{12,10},{59,2},{64,1},{65,1},{85,3},{70,9}}, score);
    else
      s.features(friends, enemies, {{1,1},{-6,1},{7,1},{12,10},{59,1},{64,1},{-65,2},{85,3},{70,9}}, score);
  } else {
    s.features(friends, enemies, {{-1,3},{-6,1},{7,2},{12,5},{59,4},{64,1},{65,1},{71,3},{70,8}}, score);
    if (task.hasFollowupSpell)
      score.value = float(double(score.value) + 0.1);
    if (effect.alliedGuardian)
      score.value = float(double(score.value) + 0.1);
    if (effect.pestilence)
      score.value = float(double(score.value) + 0.05);
    if (s.pressured(caster))
      score.value = float(double(score.value) + 0.1);
  }
  const auto mana = s.mana(caster) >> 8;
  if (double(mana) < s.lowManaThreshold)
    s.addMetric(125, int(mana), score.input * 0.1f, score);
  if (task.spell == Spell::totemOfFear && s.pressured(caster))
    score.value = float(double(score.value) + 0.1);
  return score;
}

} // namespace

CampaignSummonEffectEvaluator::CampaignSummonEffectEvaluator(CampaignSummonEffectSpell selected) : spell(selected) {
  taskKind(spell);
}

void prepareCampaignSummonEffectTask(CampaignSummonEffectEvaluator &task, const CampaignTaskSource &source,
                                     int tick, const CampaignSummonEffectPreparationServices &s) {
  auto &scan = task.scan;
  if (!campaign_detail::prepareWizard(scan, source, static_cast<unsigned>(task.spell), s.common))
    return;
  const auto owner = s.common.actor(scan.caster).owner;
  const bool regional = task.spell != Spell::totemOfLife;
  const bool owned = task.spell != Spell::lorelei;
  if (regional)
    scan.list = s.regionalObservations(owner, tick);
  if (owned)
    task.ownedObservations = s.ownedObservations(owner);
  if ((!regional || s.common.count(scan.list) <= 0) && (!owned || s.common.count(task.ownedObservations) <= 0))
    return;
  scan.eligible = true;
  if (regional)
    scan.cursor = s.common.begin(scan.list);
  if (owned)
    task.ownedCursor = s.common.begin(task.ownedObservations);
  if (task.spell == Spell::totemOfFear)
    task.alliedContext = s.alliedContext(owner);
  task.opponentContext = s.common.opponentContext(owner);
  if (task.spell == Spell::lorelei)
    task.alliedContext = s.alliedContext(owner);
  scan.deadline = s.common.deadline(tick, taskKind(task.spell), source.id);
  if (task.spell == Spell::lorelei) {
    const auto knownSpells = s.knownSpells(scan.caster);
    task.hasFollowupSpell = std::any_of(knownSpells.begin(), knownSpells.end(), [](unsigned spell) {
      return spell == 34 || spell == 58 || spell == 62 || spell == 75 || spell == 88;
    });
  }
  task.advance = true;
}

std::optional<float> nextCampaignSummonEffectCandidate(CampaignSummonEffectEvaluator &task, int tick,
    CampaignWizardBudget &budget, const CampaignSummonEffectCandidateServices &s) {
  auto &scan = task.scan;
  if (!scan.eligible)
    return std::nullopt;
  if (task.advance) {
    task.advance = false;
    task.regional = task.spell != Spell::totemOfLife;
    resetStand(task);
    nextObservation(task, s);
  }

  const auto spell = static_cast<unsigned>(task.spell);
  while (task.observation && tick <= scan.deadline) {
    const auto actor = s.actor(scan.caster);
    const auto from = wrapped(actor.position, s.dimensions);
    const bool lorelei = task.spell == Spell::lorelei;
    const auto origin = lorelei ? loreleiOrigin(*task.observation, actor, s) : *task.observation;
    if (campaign_detail::areaInRange(from, origin, s.dimensions, s.castRange) &&
        (!lorelei || !campaign_detail::areaInRange(from, origin, s.dimensions, s.radius))) {
      if (const auto effect = nearbyEffects(origin, actor.owner, task.spell, s)) {
        if (const auto place = s.placement(scan.caster, spell, origin)) {
          const auto stand = s.findStand(scan.caster, spell, from, place->aim, budget,
                                         task.standGrant, task.resetStandSearch);
          if (s.remaining(budget) <= 0)
            return std::nullopt;
          if (stand) {
            task.candidate = CampaignAreaPlan{place->aim, stand->position, stand->travel};
            const auto center = usesAlliedActors(task.spell) ? place->aim :
                Cell{place->aim.x, place->aim.y, place->effectHeight};
            const auto opponents = s.affectedOpponents(actor.owner, center, s.radius);
            if (!lorelei || s.count(opponents) > 0) {
              const auto &nearbyAllies = usesAlliedActors(task.spell) ? s.affectedAllies : s.affectedOwnedActors;
              const auto allies = nearbyAllies(actor.owner, center, s.radius);
              if (lorelei || s.count(opponents) > 0 || s.count(allies) > 0) {
                const auto score = s.finalScore(scan.caster, spell, 1, scorePlacement(task, allies, opponents, *effect, s));
                if (eagerAdvance(task.spell)) {
                  resetStand(task);
                  nextObservation(task, s);
                } else {
                  task.advance = true;
                }
                return score;
              }
            }
          }
          resetStand(task);
        }
      }
    }
    nextObservation(task, s);
  }
  return std::nullopt;
}

void saveCampaignSummonEffectWinner(CampaignSummonEffectEvaluator &task) {
  task.winner = task.candidate;
}

int installCampaignSummonEffectLifetime(CampaignSummonEffectEvaluator &task, const CampaignSphereLifetimeServices &s) {
  const auto &winner = task.winner.value();
  const auto caster = task.scan.caster;
  task.previousOrder = s.snapshotOrder(caster);
  task.issued = false;
  s.moveToStand(caster, winner.stand);
  const auto actor = s.actor(caster);
  const auto rotation = actor.action == 2 && actor.motionSpeed > 0 ? 4608 / actor.motionSpeed : 0;
  const auto movement = signedWord(std::uint32_t(winner.travel) + std::uint32_t(rotation));
  return signedWord(std::uint32_t(std::max(movement, task.scan.wait)) + (usesAlliedActors(task.spell) ? 50u : 30u));
}

bool executeCampaignSummonEffectTask(CampaignSummonEffectEvaluator &task, const CampaignAreaExecutionServices &s) {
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
