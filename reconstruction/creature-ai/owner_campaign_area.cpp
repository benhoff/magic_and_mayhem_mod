#include "owner_campaign_area.hpp"
#include "owner_campaign_wizard_detail.hpp"
#include "../pathfinding/route_search.hpp"

#include <algorithm>

namespace mnm::reconstruction::combat {
namespace {

using campaign_detail::signedWord;
using campaign_detail::wrapped;
using FeatureSource = CampaignWizardFeatureSource;

bool mist(CampaignAreaSpell spell) {
  return spell == CampaignAreaSpell::magicMist;
}

void resetSearch(CampaignAreaEvaluator &task) {
  task.standGrant = 50;
  task.resetStandSearch = true;
}

int offsetToward(int position, int target, int extent) {
  std::uint32_t delta = std::uint32_t(target) - std::uint32_t(position);
  const auto magnitude = signedWord(signedWord(delta) < 0 ? 0u - delta : delta);
  if (magnitude > extent / 2)
    delta = 0u - delta;
  const auto difference = signedWord(delta);
  return (difference > 0) - (difference < 0);
}

Cell normalizeOffset(Cell target, Cell caster, Extent dimensions) {
  return wrapped({signedWord(std::uint32_t(target.x) + offsetToward(target.x, caster.x, dimensions.x)),
                  signedWord(std::uint32_t(target.y) + offsetToward(target.y, caster.y, dimensions.y)),
                  target.z}, dimensions);
}

bool inRange(Cell first, Cell second, Extent dimensions, std::uint32_t range) {
  const auto dx = std::uint32_t(wrapped_difference(first.x, second.x, dimensions.x)) * 32u;
  const auto dy = std::uint32_t(wrapped_difference(first.y, second.y, dimensions.y)) * 32u;
  const auto dz = (std::uint32_t(first.z) - std::uint32_t(second.z)) * 16u;
  return int((dx * dx + dy * dy + dz * dz) >> 10) <= signedWord(range * range);
}

std::optional<Cell> findAim(CampaignAreaSpell spell, CampaignTaskId observation, Cell from,
                            const CampaignAreaCandidateServices &s) {
  const auto target = s.common.actor(observation).wizard;
  const auto dimensions = s.common.dimensions;
  if (mist(spell)) {
    const auto column = wrapped({target.position.x, target.position.y,
                                 signedWord(std::uint32_t(target.position.z) + 1u)}, dimensions);
    if (s.blockedColumn(column))
      return std::nullopt;
  } else if (campaign_detail::wizardKind(target.kind) || s.terrorExcluded(observation)) {
    return std::nullopt;
  }
  auto aim = normalizeOffset(target.position, from, dimensions);
  for (int level = -1; level <= 1; ++level) {
    aim.z = signedWord(std::uint32_t(target.position.z) + level);
    if (aim.z < 1 || aim.z >= dimensions.z)
      continue;
    const auto tile = s.tile(aim);
    if (!tile.blocked && !tile.occupied && tile.terrain == 0 && tile.category != 16)
      return inRange(wrapped(from, dimensions), aim, dimensions, s.range) ? std::optional<Cell>(aim) : std::nullopt;
  }
  return std::nullopt;
}

int terrorDistance(Cell from, Cell aim, Extent dimensions) {
  from = wrapped(from, dimensions);
  const auto dx = wrapped_difference(aim.x, from.x, dimensions.x);
  const auto dy = wrapped_difference(aim.y, from.y, dimensions.y);
  const auto dz = signedWord(std::uint32_t(aim.z) - std::uint32_t(from.z));
  return distance_metric(signedWord(2u * std::uint32_t(dx)), signedWord(2u * std::uint32_t(dy)), dz);
}

std::optional<CampaignWizardScore> scoreArea(const CampaignAreaEvaluator &task, Cell aim,
                                           const CampaignAreaCandidateServices &s) {
  const unsigned spell = static_cast<unsigned>(task.spell);
  const auto caster = task.scan.caster;
  const auto owner = s.common.actor(caster).wizard.owner;
  const auto range = mist(task.spell) ? s.mistDuration / 5 : s.terrorAreaRange;
  const auto opponents = s.affectedOpponents(owner, spell, aim, range);
  if (s.common.count(opponents) <= 0)
    return std::nullopt;
  const CampaignWizardFeatureSubject hostile{FeatureSource::opponentList, opponents};
  CampaignWizardScore score;
  if (mist(task.spell)) {
    const auto allies = s.affectedAllies(s.common.actor(caster).wizard.owner, aim, range);
    if (s.common.count(allies) > 0) {
      s.common.features({FeatureSource::alliedList, allies}, hostile,
                        {{-1,8},{-2,2},{-4,2},{-5,1},{-12,6},{13,5},
                         {59,7},{60,2},{62,2},{63,1},{70,5},{-71,4}}, score);
    } else {
      s.common.features({FeatureSource::opponentContext, s.casterContext(caster)}, hostile,
                        {{59,7},{60,2},{62,2},{63,1},{70,5},{-71,5}}, score);
    }
  } else {
    s.common.features({FeatureSource::alliedList, task.nearbyAllies}, hostile,
                      {{59,7},{60,2},{64,2},{65,1},{70,5},{-85,5},{-1,5},{-6,2},{-7,1}}, score);
    const int distance = terrorDistance(s.common.actor(caster).wizard.position, aim, s.common.dimensions);
    s.addMetric(-128, distance, 2, score);
    if (s.pressured(caster) || s.pressureFlag(caster))
      score.value = float(double(score.value) + 0.1);
  }
  return score;
}

Cell fineAim(Cell aim, Cell offset) {
  return {signedWord(std::uint32_t(aim.x) * 32u + std::uint32_t(offset.x)),
          signedWord(std::uint32_t(aim.y) * 32u + std::uint32_t(offset.y)),
          signedWord(std::uint32_t(aim.z) * 16u + std::uint32_t(offset.z))};
}

} // namespace

CampaignAreaEvaluator::CampaignAreaEvaluator(CampaignAreaSpell selected) : spell(selected) {
  if (spell != CampaignAreaSpell::terror && spell != CampaignAreaSpell::magicMist)
    throw std::invalid_argument("campaign area spell");
}

void prepareCampaignAreaTask(CampaignAreaEvaluator &task, const CampaignTaskSource &source, int tick,
                              const CampaignAreaPreparationServices &s) {
  auto &scan = task.scan;
  if (!campaign_detail::prepareWizard(scan, source, static_cast<unsigned>(task.spell), s.common))
    return;
  const auto actor = s.common.actor(scan.caster);
  scan.list = s.nearbyOpponents(actor.owner, wrapped(actor.position, s.common.dimensions), s.range);
  if (!campaign_detail::beginWizardScan(scan, s.common))
    return;
  if (!mist(task.spell)) {
    const auto latest = s.common.actor(scan.caster);
    task.nearbyAllies = s.nearbyAllies(latest.owner, wrapped(latest.position, s.common.dimensions), 6);
  }
  task.advance = true;
  scan.deadline = s.common.deadline(tick, mist(task.spell) ? 42 : 41, source.id);
}

std::optional<float> nextCampaignAreaCandidate(CampaignAreaEvaluator &task, int tick, CampaignWizardBudget &budget,
                                              const CampaignAreaCandidateServices &s) {
  auto &scan = task.scan;
  if (!scan.eligible)
    return std::nullopt;
  const auto spell = static_cast<unsigned>(task.spell);
  if (task.advance) {
    task.advance = false;
    resetSearch(task);
    task.observation = s.common.next(scan.list, scan.cursor);
  }
  while (task.observation && tick <= scan.deadline) {
    const auto from = s.common.actor(scan.caster).wizard.position;
    const auto aim = findAim(task.spell, *task.observation, from, s);
    if (aim) {
      const auto stand = s.findStand(scan.caster, spell, wrapped(from, s.common.dimensions), *aim,
                                     budget, task.standGrant, task.resetStandSearch);
      if (s.remaining(budget) <= 0)
        return std::nullopt;
      if (stand) {
        task.candidate = CampaignAreaPlan{*aim, stand->position, stand->travel};
        budget.count = signedWord(std::uint32_t(budget.count) - 1u);
        const auto score = scoreArea(task, *aim, s);
        if (score) {
          task.advance = true;
          return s.common.finalScore(scan.caster, spell, 1, *score);
        }
      }
      resetSearch(task);
    }
    task.observation = s.common.next(scan.list, scan.cursor);
  }
  return std::nullopt;
}

void saveCampaignAreaWinner(CampaignAreaEvaluator &task) {
  task.winner = task.candidate;
}

int installCampaignAreaLifetime(CampaignAreaEvaluator &task, const CampaignSphereLifetimeServices &s) {
  const auto &winner = task.winner.value();
  const auto caster = task.scan.caster;
  task.previousOrder = s.snapshotOrder(caster);
  task.issued = false;
  s.moveToStand(caster, winner.stand);
  const auto actor = s.actor(caster);
  const int rotation = actor.action == 2 && actor.motionSpeed > 0 ? 4608 / actor.motionSpeed : 0;
  const auto movement = signedWord(std::uint32_t(winner.travel) + std::uint32_t(rotation));
  return signedWord(std::uint32_t(std::max(movement, task.scan.wait)) + 30u);
}

bool executeCampaignAreaTask(CampaignAreaEvaluator &task, const CampaignAreaExecutionServices &s) {
  const auto caster = task.scan.caster;
  const unsigned spell = static_cast<unsigned>(task.spell);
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
  s.castAt(caster, spell, fineAim(winner.aim, s.terrainOffset(winner.aim)));
  auto order = task.previousOrder;
  order.destination = wrapped(order.destination, s.dimensions);
  s.restoreOrder(caster, order);
  task.issued = true;
  return true;
}

} // namespace mnm::reconstruction::combat
