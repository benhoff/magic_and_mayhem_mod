#include "owner_campaign_bolts.hpp"
#include "owner_campaign_area_detail.hpp"
#include "owner_campaign_wizard_detail.hpp"

#include <algorithm>
#include <array>

namespace mnm::reconstruction::combat {
namespace {

using campaign_detail::signedWord;
using campaign_detail::wizardKind;
using campaign_detail::wrapped;
using FeatureSource = CampaignWizardFeatureSource;

bool fireball(CampaignBoltSpell spell) {
  return spell == CampaignBoltSpell::fireball;
}

unsigned jumpCount(std::uint32_t damage, std::uint32_t decay) {
  if (decay == 0)
    throw std::invalid_argument("campaign Chain Lightning damage decay");
  return damage / decay;
}

std::optional<CampaignTaskId> nearestBounce(CampaignTaskId current, unsigned owner,
    const CampaignTaskId *seen, const CampaignTaskId *end, const CampaignBoltCandidateServices &s) {
  const auto origin = wrapped(s.actor(current).wizard.position, s.dimensions);
  std::optional<CampaignTaskId> nearest;
  int distance = 0;
  int visible = 0;
  CampaignTaskId cursor = 0;
  while (const auto id = s.nextBounceActor(cursor)) {
    if (*id == current)
      continue;
    const auto actor = s.actor(*id);
    if (actor.wizard.health == 0 || owner >= 8 || !(actor.visibilityMask & (1u << owner)) ||
        !s.canBounce(current, *id))
      continue;
    if (std::find(seen, end, *id) == end) {
      const auto point = wrapped(actor.wizard.position, s.dimensions);
      const auto length = distance_metric(wrapped_difference(origin.x, point.x, s.dimensions.x),
                                          wrapped_difference(origin.y, point.y, s.dimensions.y),
                                          signedWord(std::uint32_t(origin.z) - std::uint32_t(point.z)));
      if (!nearest || length < distance) {
        nearest = *id;
        distance = length;
      }
    }
    if (++visible == 20)
      break;
  }
  return nearest;
}

struct ChainImpact {
  std::uint32_t damage = 0;
  unsigned wizardHits = 0, affordableHits = 0;
};

ChainImpact predictChain(CampaignTaskId caster, CampaignTaskId target, const CampaignBoltCandidateServices &s) {
  ChainImpact result;
  std::array<CampaignTaskId, 20> seen{};
  seen.front() = caster;
  const auto owner = s.actor(caster).wizard.owner;
  const auto limit = std::min(jumpCount(s.damage, s.damageDecay), unsigned(seen.size() - 1));
  auto current = std::optional<CampaignTaskId>(target);
  auto power = s.damage;
  for (unsigned hit = 0; hit < limit && current; ++hit, power -= s.damageDecay) {
    const auto actor = s.actor(*current).wizard;
    const auto health = std::uint32_t(actor.health);
    const auto wizard = wizardKind(actor.kind);
    const auto ally = s.allied(owner, actor.owner);
    auto damage = actor.defended ? ((100u - s.defensePercent) * power) / 100u : power;
    if (actor.specialDefense)
      damage = signedWord(damage) < s.specialDefenseThreshold || wizard ? 0u : health;
    if (ally) {
      result.damage -= damage < health ? damage : health * 4u;
    } else if (wizard && damage != 0) {
      ++result.wizardHits;
      if (s.mana(caster) >> 8 >= (std::uint32_t(s.actor(target).wizard.health) / damage) * s.manaCost)
        ++result.affordableHits;
      result.damage += damage;
    } else {
      result.damage += std::min(damage, health * 2u);
    }
    seen[hit + 1] = *current;
    current = nearestBounce(*current, owner, seen.data(), seen.data() + hit + 2, s);
  }
  return result;
}

float scoreBolt(const CampaignBoltEvaluator &task, CampaignTaskId target, bool targetFlag,
                const ChainImpact &impact, const CampaignBoltCandidateServices &s) {
  const auto caster = task.scan.caster;
  const auto spell = static_cast<unsigned>(task.spell);
  const bool single = fireball(task.spell);
  const CampaignWizardFeatureSubject source{FeatureSource::caster, caster};
  const CampaignWizardFeatureSubject destination{FeatureSource::target, target, targetFlag};
  const CampaignWizardFeatureSubject context{FeatureSource::opponentContext, task.opponentContext};
  CampaignWizardScore score;
  if (single) {
    const auto health = std::uint32_t(s.actor(target).wizard.health);
    s.addMetric(129, signedWord(std::min(s.damage, health * 2u)), 2, score);
    s.features(source, destination, {{-6,1},{-7,1},{64,1},{65,2},{70,1}}, score);
  } else {
    score.input = float(impact.affordableHits + impact.wizardHits);
    score.value = float(std::min(1.0, impact.affordableHits + impact.wizardHits * 0.2));
    s.addMetric(129, signedWord(impact.damage), 5, score);
    s.features(source, destination, {{-123,1},{-6,1},{-7,1},{64,1},{65,1},{70,1}}, score);
  }
  if (s.count(task.opponentList) > 0)
    s.features({FeatureSource::opponentList, task.opponentList}, context,
               {{-1,1},{-2,1},{-6,1},{-7,1},{59,1},{60,1},{64,1},{65,1}}, score);
  else if (single)
    s.features(source, context, {{-59,1},{60,1},{64,1},{65,1}}, score);
  else
    s.features(source, context, {{59,1},{60,1},{64,1},{65,1}}, score);

  const auto actor = s.actor(target).wizard;
  if (wizardKind(actor.kind)) {
    if (single) {
      if (s.damage == 0)
        throw std::invalid_argument("campaign Fireball damage");
      if ((s.mana(caster) >> 8) >= (std::uint32_t(actor.health) / s.damage) * s.manaCost)
        return 1;
      score.value = float(double(score.value) + 0.25);
    } else {
      s.features(source, context, {{59,1},{60,1},{62,1},{63,1}}, score);
    }
  }
  return s.finalScore(caster, spell, 1, score);
}

unsigned fireballFlight(const CampaignSphereCandidate &winner, const CampaignSphereLifetimeServices &s) {
  if (!s.speed || s.dimensions.x <= 0 || s.dimensions.y <= 0 ||
      s.dimensions.x > std::numeric_limits<int>::max() / 32 ||
      s.dimensions.y > std::numeric_limits<int>::max() / 32)
    throw std::invalid_argument("campaign Fireball flight geometry");
  const Extent dimensions{s.dimensions.x * 32, s.dimensions.y * 32};
  const auto actor = s.actor(winner.target);
  const auto aim = wrapped({signedWord(std::uint32_t(actor.finePosition.x) + std::uint32_t(actor.centerOffset)),
                            signedWord(std::uint32_t(actor.finePosition.y) + std::uint32_t(actor.centerOffset)),
                            signedWord(std::uint32_t(actor.finePosition.z) + std::uint32_t(actor.height))}, dimensions);
  const auto stand = wrapped(campaign_detail::fineAreaAim(winner.stand, {16,16,0}), dimensions);
  const auto squared = s.fineDistanceSquared(stand, aim);
  const auto distance = squared < 0 ? 0x80000000u : std::uint32_t(std::sqrt(double(squared)));
  return distance / s.speed;
}

} // namespace

CampaignBoltEvaluator::CampaignBoltEvaluator(CampaignBoltSpell selected) : spell(selected) {
  if (!fireball(spell) && spell != CampaignBoltSpell::chainLightning)
    throw std::invalid_argument("campaign bolt spell");
}

void prepareCampaignBoltTask(CampaignBoltEvaluator &task, const CampaignTaskSource &source, int tick,
                             const CampaignBoltPreparationServices &s) {
  auto &scan = task.scan;
  if (!campaign_detail::prepareWizard(scan, source, static_cast<unsigned>(task.spell), s.common))
    return;
  const auto caster = s.common.actor(scan.caster);
  scan.list = s.nearbyOpponents(caster.owner, wrapped(caster.position, s.common.dimensions), s.range);
  if (!campaign_detail::beginWizardScan(scan, s.common))
    return;
  task.opponentContext = s.common.opponentContext(caster.owner);
  task.opponentList = s.common.opponentList(task.opponentContext);
  task.advance = true;
  scan.deadline = s.common.deadline(tick, fireball(task.spell) ? 36 : 49, source.id);
}

std::optional<float> nextCampaignBoltCandidate(CampaignBoltEvaluator &task, int tick,
    CampaignWizardBudget &budget, const CampaignBoltCandidateServices &s) {
  auto &scan = task.scan;
  if (!scan.eligible)
    return std::nullopt;
  const auto spell = static_cast<unsigned>(task.spell);
  const bool single = fireball(task.spell);
  const auto next = [&] {
    task.standGrant = single ? 100 : 50;
    task.resetStandSearch = true;
    const auto target = s.next(scan.list, scan.cursor);
    task.candidate = target ? std::optional<CampaignSphereCandidate>{{*target, {}, 0}} : std::nullopt;
  };
  if (task.advance) {
    task.advance = false;
    next();
  }
  while (task.candidate && tick <= scan.deadline) {
    auto &candidate = *task.candidate;
    const auto from = wrapped(s.actor(scan.caster).wizard.position, s.dimensions);
    const auto stand = s.findStand(scan.caster, spell, from, candidate.target, budget,
                                   task.standGrant, task.resetStandSearch);
    if (s.remaining(budget) <= 0)
      return std::nullopt;
    if (stand) {
      candidate.stand = stand->position;
      candidate.travel = stand->travel;
      ChainImpact impact;
      if (!single) {
        impact = predictChain(scan.caster, candidate.target, s);
        budget.count = signedWord(std::uint32_t(budget.count) - 1u);
      }
      if (single || signedWord(impact.damage) > 0) {
        const auto flag = single ? stand->targetFeatureFlag : s.chainTargetFeatureFlag(scan.caster, candidate.target);
        const auto score = scoreBolt(task, candidate.target, flag, impact, s);
        task.advance = true;
        return score;
      }
    }
    next();
  }
  return std::nullopt;
}

void saveCampaignBoltWinner(CampaignBoltEvaluator &task) {
  task.winner = task.candidate;
}

int installCampaignBoltLifetime(CampaignBoltEvaluator &task, const CampaignBoltLifetimeServices &s) {
  const auto caster = task.scan.caster;
  const auto &winner = task.winner.value();
  const auto &world = s.common;
  task.previousOrder = world.snapshotOrder(caster);
  task.issued = false;
  world.moveToStand(caster, wrapped(winner.stand, world.dimensions));
  const auto delay = fireball(task.spell) ? fireballFlight(winner, world) : 5u * jumpCount(s.damage, s.damageDecay);
  const auto actor = world.actor(caster);
  const auto rotation = actor.action == 2 && actor.motionSpeed > 0 ? 4608 / actor.motionSpeed : 0;
  const auto movement = signedWord(std::uint32_t(winner.travel) + std::uint32_t(rotation));
  return signedWord(std::uint32_t(std::max(movement, task.scan.wait)) + delay);
}

bool executeCampaignBoltTask(CampaignBoltEvaluator &task, const CampaignElevationExecutionServices &s) {
  if (task.issued && !fireball(task.spell))
    return true;
  const auto caster = task.scan.caster;
  const auto spell = static_cast<unsigned>(task.spell);
  const auto &winner = task.winner.value();
  const auto post = [&] {
    auto order = task.previousOrder;
    order.destination = wrapped(order.destination, s.dimensions);
    s.restoreOrder(caster, order);
  };
  if (s.actor(winner.target).health == 0) {
    post();
    return false;
  }
  if (task.issued || s.wait(caster, spell, 1) != 0)
    return true;
  if ((s.mana(caster) >> 8) < s.manaCost) {
    s.useMana(caster);
    return true;
  }
  const auto actor = s.actor(caster);
  if (actor.position == winner.stand && actor.action != 2 &&
      s.canCast(caster, spell, wrapped(actor.position, s.dimensions), winner.target)) {
    s.cast(caster, spell, winner.target);
    post();
    task.issued = true;
  }
  return true;
}

} // namespace mnm::reconstruction::combat
