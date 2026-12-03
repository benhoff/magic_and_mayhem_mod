#include "owner_campaign_ground_effects.hpp"
#include "owner_campaign_area_detail.hpp"
#include "owner_campaign_wizard_detail.hpp"

#include <algorithm>

namespace mnm::reconstruction::combat {
namespace {

using campaign_detail::areaInRange;
using campaign_detail::areaOffsetToward;
using campaign_detail::signedWord;
using campaign_detail::wrapped;
using FeatureSource = CampaignWizardFeatureSource;

bool isSloth(CampaignGroundEffectSpell spell) {
  return spell == CampaignGroundEffectSpell::sloth;
}

std::optional<Cell> findAim(CampaignTaskId target, Cell position, Cell from, Extent dimensions,
                            const CampaignGroundEffectCandidateServices &s) {
  auto aim = wrapped({signedWord(std::uint32_t(position.x) + areaOffsetToward(position.x, from.x, dimensions.x)),
                      signedWord(std::uint32_t(position.y) + areaOffsetToward(position.y, from.y, dimensions.y)),
                      position.z}, dimensions);
  for (const int offset : {-1, 0, 1}) {
    aim.z = signedWord(std::uint32_t(position.z) + offset);
    if (aim.z < 1 || aim.z >= dimensions.z)
      continue;
    const auto tile = s.tile(aim);
    if (!tile.blocked && !tile.occupied && s.hasSupport(target, aim) &&
        s.canOccupy(target, aim) && !s.onBoundary(target, aim))
      return aim;
  }
  return std::nullopt;
}

Cell tornadoCenter(Cell aim, const CampaignGroundEffectCandidateServices &s) {
  // Use the first empty tile above the highest terrain run reached in the column.
  Cell center = aim;
  bool wasTerrain = false;
  for (++aim.z; aim.z < s.dimensions.z; ++aim.z) {
    const bool terrain = s.tile(aim).terrain != 0;
    if (!terrain && wasTerrain)
      center.z = aim.z;
    wasTerrain = terrain;
  }
  return center;
}

int tornadoImpact(CampaignTaskId opponents, CampaignTaskId owned,
                  const CampaignGroundEffectCandidateServices &s) {
  std::uint32_t total = 0;
  auto cursor = s.begin(opponents);
  while (const auto id = s.next(opponents, cursor)) {
    const auto actor = s.actor(*id);
    total += actor.creatureType == 15 ? std::uint32_t(actor.wizard.health) : 20u;
  }
  cursor = s.begin(owned);
  while (const auto id = s.next(owned, cursor)) {
    const auto actor = s.actor(*id);
    total -= actor.creatureType == 15 ? std::uint32_t(actor.wizard.health) * 4u / 3u : 26u;
  }
  return signedWord(total * 2u);
}

int aimDistance(Cell from, Cell aim, Extent dimensions) {
  const auto dx = std::uint32_t(wrapped_difference(aim.x, from.x, dimensions.x));
  const auto dy = std::uint32_t(wrapped_difference(aim.y, from.y, dimensions.y));
  const auto dz = signedWord(std::uint32_t(aim.z) - std::uint32_t(from.z));
  return distance_metric(signedWord(2u * dx), signedWord(2u * dy), dz);
}

std::optional<CampaignWizardScore> scoreCandidate(const CampaignGroundEffectEvaluator &task, Cell from, Cell aim,
                                                  unsigned owner, const CampaignGroundEffectCandidateServices &s) {
  const bool sloth = isSloth(task.spell);
  const auto caster = task.scan.caster;
  const auto center = sloth ? aim : tornadoCenter(aim, s);
  const auto radius = sloth ? s.slothFineRadius >> 5 : 5u;
  const auto opponents = sloth ? s.slothOpponents(caster, center, radius)
                                : s.tornadoOpponents(owner, center, radius);
  if (s.count(opponents) <= 0)
    return std::nullopt;

  const auto allies = sloth ? s.slothAllies(caster, center, radius)
                            : s.tornadoOwned(owner, center, radius);
  const CampaignWizardFeatureSubject affectedAllies{FeatureSource::alliedList, allies};
  const CampaignWizardFeatureSubject affectedOpponents{FeatureSource::opponentList, opponents};
  CampaignWizardScore score;
  if (sloth) {
    s.features(affectedAllies, affectedOpponents,
               {{-1,5},{-2,1},{-4,4},{-5,4},{-12,4},{59,5},{60,1},{62,3},{63,3},{70,3}}, score);
  } else {
    const int benefit = tornadoImpact(opponents, allies, s);
    if (benefit <= 0)
      return std::nullopt;
    s.addMetric(129, benefit, 3, score);
    s.features(affectedAllies, affectedOpponents,
               {{-1,3},{-2,1},{-4,2},{-5,2},{-70,5},{59,2},{60,1},{62,2},{63,2},{70,4}}, score);
  }

  const CampaignWizardFeatureSubject prepared{FeatureSource::opponentList, task.filteredContext};
  if (s.count(task.nearbyAllies) > 0) {
    s.features({FeatureSource::alliedList, task.nearbyAllies}, prepared,
               {{-1,0.5f},{-2,0.5f},{-6,0.5f},{-7,0.5f},{59,0.5f},{60,0.5f},{64,0.5f},{65,0.5f}}, score);
  } else {
    s.features({FeatureSource::opponentContext, s.casterContext(caster)}, prepared,
               {{59,0.5f},{60,0.5f},{64,0.5f},{65,0.5f}}, score);
  }
  s.addMetric(sloth ? -128 : 128, aimDistance(from, aim, s.dimensions), sloth ? 1 : 2, score);
  if (sloth && (s.pressured(caster) || s.pressureFlag(caster)))
    score.value = float(double(score.value) + 0.1);
  return score;
}

} // namespace

CampaignGroundEffectEvaluator::CampaignGroundEffectEvaluator(CampaignGroundEffectSpell selected) : spell(selected) {
  if (!isSloth(spell) && spell != CampaignGroundEffectSpell::tornado)
    throw std::invalid_argument("campaign ground effect spell");
}

void prepareCampaignGroundEffectTask(CampaignGroundEffectEvaluator &task, const CampaignTaskSource &source,
                                     int tick, const CampaignGroundEffectPreparationServices &s) {
  auto &scan = task.scan;
  if (!campaign_detail::prepareWizard(scan, source, static_cast<unsigned>(task.spell), s.common))
    return;
  const auto caster = s.common.actor(scan.caster);
  scan.list = s.nearbyOpponents(caster.owner, wrapped(caster.position, s.common.dimensions), s.castRange);
  if (!campaign_detail::beginWizardScan(scan, s.common))
    return;
  task.filteredContext = s.filterActors(s.casterContext(scan.caster));
  const auto current = s.common.actor(scan.caster);
  task.nearbyAllies = s.nearbyAllies(current.owner, wrapped(current.position, s.common.dimensions), 6);
  task.advance = true;
  scan.deadline = s.common.deadline(tick, isSloth(task.spell) ? 33 : 40, source.id);
}

std::optional<float> nextCampaignGroundEffectCandidate(CampaignGroundEffectEvaluator &task, int tick,
    CampaignWizardBudget &budget, const CampaignGroundEffectCandidateServices &s) {
  auto &scan = task.scan;
  if (!scan.eligible)
    return std::nullopt;
  const bool sloth = isSloth(task.spell);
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

  while (task.observation && tick <= scan.deadline) {
    const auto target = *task.observation;
    const auto actor = s.actor(target);
    const auto caster = s.actor(scan.caster).wizard;
    const auto from = wrapped(caster.position, s.dimensions);
    const bool excluded = sloth ? actor.slothExcluded
                               : actor.tornadoExcluded || s.casterInEffect(scan.caster, wrapped(actor.wizard.position, s.dimensions), 5);
    const auto aim = excluded ? std::nullopt : findAim(target, actor.wizard.position, caster.position, s.dimensions, s);
    if (aim && areaInRange(from, *aim, s.dimensions, s.castRange) &&
        (sloth || !areaInRange(from, *aim, s.dimensions, 7))) {
      const auto stand = s.findStand(scan.caster, spell, from, *aim, budget, task.standGrant, task.resetStandSearch);
      if (s.remaining(budget) < 1)
        return std::nullopt;
      if (stand) {
        task.candidate = CampaignAreaPlan{*aim, stand->position, stand->travel};
        budget.count = signedWord(std::uint32_t(budget.count) - 1u);
        if (const auto score = scoreCandidate(task, from, *aim, caster.owner, s)) {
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

void saveCampaignGroundEffectWinner(CampaignGroundEffectEvaluator &task) {
  task.winner = task.candidate;
}

int installCampaignGroundEffectLifetime(CampaignGroundEffectEvaluator &task, const CampaignSphereLifetimeServices &s) {
  const auto &winner = task.winner.value();
  const auto caster = task.scan.caster;
  task.previousOrder = s.snapshotOrder(caster);
  task.issued = false;
  s.moveToStand(caster, winner.stand);
  const auto actor = s.actor(caster);
  const auto rotation = actor.action == 2 && actor.motionSpeed > 0 ? 4608 / actor.motionSpeed : 0;
  const auto movement = signedWord(std::uint32_t(winner.travel) + std::uint32_t(rotation));
  const auto margin = isSloth(task.spell) ? 50u : 60u;
  return signedWord(std::uint32_t(std::max(movement, task.scan.wait)) + margin);
}

bool executeCampaignGroundEffectTask(CampaignGroundEffectEvaluator &task, const CampaignAreaExecutionServices &s) {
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
