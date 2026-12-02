#include "owner_campaign_control_spells.hpp"
#include "owner_campaign_wizard_detail.hpp"
#include "../pathfinding/route_search.hpp"

#include <algorithm>

namespace mnm::reconstruction::combat {
namespace {

using campaign_detail::signedWord;
using campaign_detail::wrapped;
using FeatureSource = CampaignWizardFeatureSource;

bool gorgon(CampaignControlSpell spell) {
  return spell == CampaignControlSpell::gorgonStare;
}

int targetDistance(CampaignTaskId caster, CampaignTaskId target, const CampaignControlCandidateServices &s) {
  const auto from = wrapped(s.actor(caster).wizard.position, s.dimensions);
  const auto to = wrapped(s.actor(target).wizard.position, s.dimensions);
  const auto dx = std::uint32_t(wrapped_difference(from.x, to.x, s.dimensions.x));
  const auto dy = std::uint32_t(wrapped_difference(from.y, to.y, s.dimensions.y));
  const auto dz = signedWord(std::uint32_t(from.z) - std::uint32_t(to.z));
  return distance_metric(signedWord(2u * dx), signedWord(2u * dy), dz);
}

std::uint32_t gorgonDamage(const CampaignControlEvaluator &task, CampaignTaskId target,
                           const CampaignControlCandidateServices &s) {
  const auto actor = s.actor(target);
  const auto health = std::uint32_t(actor.wizard.health);
  if (campaign_detail::wizardKind(actor.wizard.kind))
    return 0;
  if (actor.airborne || actor.stance == 15)
    return health;

  std::uint32_t damage = 0;
  const auto list = s.gorgon.filterActors(task.opponents);
  auto cursor = s.gorgon.begin(list);
  if (s.count(list) > 0) {
    while (const auto ally = s.next(list, cursor)) {
      const auto doubled = signedWord(2u * std::uint32_t(s.gorgon.prospectiveDamage(*ally, target)));
      if (doubled > signedWord(s.gorgon.baseDamage)) {
        damage = std::uint32_t(s.actor(target).wizard.health);
        break;
      }
    }
  }
  const auto fallback = s.gorgon.fallbackSpellDamage;
  if (s.gorgon.baseDamage < fallback && fallback < std::uint32_t(s.actor(target).wizard.health) &&
      !campaign_detail::wizardKind(s.actor(target).wizard.kind) && s.gorgon.knowsSpell(task.scan.caster, 72) &&
      s.gorgon.wait(task.scan.caster, 72, 1) != std::numeric_limits<int>::max())
    damage = std::max(damage, std::uint32_t(s.actor(target).wizard.health) - fallback);
  return damage;
}

CampaignWizardScore scoreGorgon(const CampaignControlEvaluator &task, CampaignTaskId target, bool targetFlag,
                                const CampaignControlCandidateServices &s) {
  CampaignWizardScore score;
  s.addMetric(129, signedWord(gorgonDamage(task, target, s)), 1, score);
  const auto caster = task.scan.caster;
  s.features({FeatureSource::opponentContext, s.casterContext(caster)}, {FeatureSource::target, target, targetFlag},
             {{-66,1},{60,2},{64,3},{65,3}}, score);
  s.features({FeatureSource::opponentContext, s.casterContext(caster)}, {FeatureSource::opponentList, task.opponents},
             {{-59,1},{60,1},{64,1},{65,1}}, score);
  s.addMetric(-128, targetDistance(caster, target, s), 1, score);
  return score;
}

CampaignWizardScore scoreSubversion(const CampaignControlEvaluator &task, CampaignTaskId target,
                                    CampaignWizardBudget &budget, const CampaignControlCandidateServices &s) {
  const auto &rules = s.subversion;
  const auto actor = s.actor(target);
  const auto denominator = rules.strength + actor.resistance;
  if (!denominator)
    throw std::invalid_argument("campaign Subversion resistance denominator");
  const auto chance = rules.strength * 100u / denominator;
  auto benefit = std::uint32_t(actor.wizard.health) * chance / 100u;
  for (std::size_t i = 0; i < actor.bonusActive.size(); ++i) {
    if (actor.bonusActive[i])
      benefit += 4u * (rules.statusBonus[i] * chance) / 100u;
  }
  const auto mode = rules.protectionMode(target);
  if (mode >= 1 && mode <= rules.modeBonus.size())
    benefit += 4u * (rules.modeBonus[mode - 1] * chance) / 100u;

  budget.count = signedWord(std::uint32_t(budget.count) - 1u);
  const auto caster = task.scan.caster;
  CampaignWizardScore score{rules.baseline(caster, target, task.allies, task.opponents,
                                          task.filteredAllies, task.populationScore), 20.0f};
  s.addMetric(129, signedWord(benefit), 5, score);
  s.features({FeatureSource::opponentContext, s.casterContext(caster)}, {FeatureSource::target, target, true},
             {{-6,1},{-7,1},{64,1},{65,1},{-66,11},{70,2}}, score);
  const CampaignWizardFeatureSubject opponents{FeatureSource::opponentList, task.opponents};
  if (s.count(task.filteredOpponents) > 0) {
    s.features({FeatureSource::alliedList, task.filteredOpponents}, opponents,
               {{-1,0.5f},{-2,0.5f},{-6,0.5f},{-7,0.5f},{59,0.5f},{60,0.5f},{64,0.5f},{65,0.5f}}, score);
  } else {
    s.features({FeatureSource::opponentContext, s.casterContext(caster)}, opponents,
               {{-59,0.5f},{60,0.5f},{64,0.5f},{65,0.5f}}, score);
  }
  s.addMetric(128, targetDistance(caster, target, s), 1, score);
  s.addMetric(130, signedWord(chance), 3, score);
  const auto mana = rules.mana(caster) >> 8;
  const auto capacity = rules.manaCapacity(caster);
  if (!capacity)
    throw std::invalid_argument("campaign Subversion mana capacity");
  if (mana * 100u / capacity < 50u)
    s.addMetric(125, signedWord(mana), score.input * 0.125f, score);
  return score;
}

std::uint32_t flightTime(Cell stand, const CampaignWizardActor &target, const CampaignSphereLifetimeServices &s) {
  if (!s.speed || s.dimensions.x <= 0 || s.dimensions.y <= 0 ||
      s.dimensions.x > std::numeric_limits<int>::max() / 32 ||
      s.dimensions.y > std::numeric_limits<int>::max() / 32)
    throw std::invalid_argument("campaign control spell flight geometry");
  const Extent fine{s.dimensions.x * 32, s.dimensions.y * 32};
  const auto from = wrapped({signedWord(std::uint32_t(stand.x) * 32u + 16u),
                             signedWord(std::uint32_t(stand.y) * 32u + 16u),
                             signedWord(std::uint32_t(stand.z) * 16u)}, fine);
  const auto to = wrapped({signedWord(std::uint32_t(target.finePosition.x) + target.centerOffset),
                           signedWord(std::uint32_t(target.finePosition.y) + target.centerOffset),
                           signedWord(std::uint32_t(target.finePosition.z) + target.height)}, fine);
  const int squared = s.fineDistanceSquared(from, to);
  const auto distance = squared < 0 ? 0x80000000u : std::uint32_t(std::sqrt(double(squared)));
  return distance / s.speed;
}

void restorePreviousOrder(const CampaignControlEvaluator &task, const CampaignElevationExecutionServices &s) {
  auto order = task.previousOrder;
  order.destination = wrapped(order.destination, s.dimensions);
  s.restoreOrder(task.scan.caster, order);
}

} // namespace

CampaignControlEvaluator::CampaignControlEvaluator(CampaignControlSpell selected) : spell(selected) {
  if (spell != CampaignControlSpell::gorgonStare && spell != CampaignControlSpell::subversion)
    throw std::invalid_argument("campaign control spell");
}

void prepareCampaignControlTask(CampaignControlEvaluator &task, const CampaignTaskSource &source,
                                int tick, const CampaignControlPreparationServices &s) {
  auto &scan = task.scan;
  const auto &world = s.common.common;
  const auto spell = static_cast<unsigned>(task.spell);
  if (!campaign_detail::prepareWizard(scan, source, spell, world))
    return;
  const bool stare = gorgon(task.spell);
  if (!stare) {
    const auto capacity = s.conversionCapacity(scan.caster);
    if (capacity.used >= capacity.limit)
      return;
  }
  const auto caster = world.actor(scan.caster);
  scan.list = s.common.nearbyOpponents(caster.owner, wrapped(caster.position, world.dimensions), s.common.range);
  if (!campaign_detail::beginWizardScan(scan, world))
    return;
  task.opponents = s.common.prepareOpponentContext(world.actor(scan.caster).owner);
  if (!stare) {
    task.filteredOpponents = s.filterActors(task.opponents);
    task.allies = s.ownerAllies(world.actor(scan.caster).owner);
    task.filteredAllies = s.filterActors(s.casterContext(scan.caster));
  }
  task.advance = true;
  scan.deadline = world.deadline(tick, stare ? 24 : 27, source.id);
  if (!stare) {
    CampaignWizardScore score{task.populationScore, 0.0f};
    s.features({FeatureSource::alliedList, task.allies}, {FeatureSource::opponentList, task.opponents},
               {{-1,4},{-4,2},{-5,2},{59,4},{62,2},{63,2}}, score);
    task.populationScore = score.value;
  }
}

std::optional<float> nextCampaignControlCandidate(CampaignControlEvaluator &task, int tick,
    CampaignWizardBudget &budget, const CampaignControlCandidateServices &s) {
  auto &scan = task.scan;
  if (!scan.eligible)
    return std::nullopt;
  const auto spell = static_cast<unsigned>(task.spell);
  const bool stare = gorgon(task.spell);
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
    const auto actor = s.actor(target);
    if (stare ? !actor.petrified : !campaign_detail::wizardKind(actor.wizard.kind)) {
      const auto from = wrapped(s.actor(scan.caster).wizard.position, s.dimensions);
      const auto stand = s.findStand(scan.caster, spell, from, target, budget, task.standGrant, task.resetStandSearch);
      if (s.remaining(budget) <= 0)
        return std::nullopt;
      if (stand) {
        candidate.stand = stand->position;
        candidate.travel = stand->travel;
        const auto score = stare ? scoreGorgon(task, target, stand->targetFeatureFlag, s)
                                 : scoreSubversion(task, target, budget, s);
        task.advance = true;
        return s.finalScore(scan.caster, spell, 1, score);
      }
      resetSearch();
    }
    nextTarget();
  }
  return std::nullopt;
}

void saveCampaignControlWinner(CampaignControlEvaluator &task) {
  task.winner = task.candidate;
}

int installCampaignControlLifetime(CampaignControlEvaluator &task, const CampaignControlLifetimeServices &s) {
  const auto &world = s.common;
  const auto &winner = task.winner.value();
  const auto caster = task.scan.caster;
  task.previousOrder = world.snapshotOrder(caster);
  task.issued = false;
  const auto stand = wrapped(winner.stand, world.dimensions);
  world.moveToStand(caster, stand);
  auto delay = flightTime(stand, world.actor(winner.target), world);
  if (gorgon(task.spell)) {
    delay += 8u;
    s.resetPropagation();
    for (unsigned stage = 0; stage < 2; ++stage) {
      if (!s.beginPropagation(stage))
        continue;
      do {
        ++delay;
      } while (!s.stepPropagation());
    }
  } else {
    delay += 15u;
  }
  const auto actor = world.actor(caster);
  const int rotation = actor.action == 2 && actor.motionSpeed > 0 ? 4608 / actor.motionSpeed : 0;
  const auto movement = signedWord(std::uint32_t(winner.travel) + std::uint32_t(rotation));
  return signedWord(std::uint32_t(std::max(movement, task.scan.wait)) + delay);
}

bool executeCampaignControlTask(CampaignControlEvaluator &task, const CampaignControlExecutionServices &s) {
  const auto &world = s.common;
  const auto caster = task.scan.caster;
  const auto spell = static_cast<unsigned>(task.spell);
  const auto &winner = task.winner.value();
  if (world.actor(winner.target).health == 0 || (gorgon(task.spell) && s.petrified(winner.target))) {
    restorePreviousOrder(task, world);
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
      !world.canCast(caster, spell, wrapped(actor.position, world.dimensions), winner.target))
    return true;
  world.cast(caster, spell, winner.target);
  restorePreviousOrder(task, world);
  task.issued = true;
  return true;
}

} // namespace mnm::reconstruction::combat
