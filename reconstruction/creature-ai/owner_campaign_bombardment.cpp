#include "owner_campaign_bombardment.hpp"
#include "owner_campaign_area_detail.hpp"
#include "owner_campaign_wizard_detail.hpp"

#include <algorithm>

namespace mnm::reconstruction::combat {
namespace {

using campaign_detail::signedWord;
using campaign_detail::wrapped;
using FeatureSource = CampaignWizardFeatureSource;

bool meteor(CampaignBombardmentSpell spell) {
  return spell == CampaignBombardmentSpell::meteorShower;
}

bool clearOverhead(Cell cell, const CampaignBombardmentCandidateServices &s) {
  for (++cell.z; cell.z < s.dimensions.z; ++cell.z) {
    const auto tile = s.tile(cell);
    if (tile.terrain || tile.occupied)
      return false;
  }
  return true;
}

bool overlapsActiveEffect(Cell aim, unsigned spell, const CampaignBombardmentCandidateServices &s) {
  const int threshold = signedWord(s.radius + 1u) / 2;
  for (const auto active : s.activeCenters(spell)) {
    const auto x = std::uint32_t(wrapped_difference(aim.x, active.x, s.dimensions.x));
    const auto y = std::uint32_t(wrapped_difference(aim.y, active.y, s.dimensions.y));
    const int squared = signedWord(x * x + y * y);
    if (squared >= 0 && int(std::sqrt(double(squared))) < threshold)
      return true;
  }
  return false;
}

void scoreFeatures(CampaignWizardScore &score, CampaignTaskId caster, CampaignTaskId allies,
                   CampaignTaskId opponents, bool regionalMeteor, const CampaignBombardmentCandidateServices &s) {
  const CampaignWizardFeatureSubject enemyList{FeatureSource::opponentList, opponents};
  if (s.count(allies) > 0) {
    const CampaignWizardFeatureSubject allyList{FeatureSource::alliedList, allies};
    if (regionalMeteor)
      s.features(allyList, enemyList,
                 {{-20,3},{-1,3},{-2,1},{-6,1},{-7,1},{-12,3},{3,1},{78,3},{59,3},{60,1},{64,1},{65,1},{70,3},{-61,1}},
                 score);
    else
      s.features(allyList, enemyList,
                 {{-20,3},{-1,3},{-2,1},{-6,1},{-7,1},{-12,3},{78,3},{59,3},{60,1},{64,1},{65,1},{70,3}}, score);
  } else {
    const CampaignWizardFeatureSubject context{FeatureSource::opponentContext, s.casterContext(caster)};
    if (regionalMeteor)
      s.features(context, enemyList, {{78,3},{59,3},{60,1},{62,1},{63,1},{70,3},{-61,2}}, score);
    else
      s.features(context, enemyList, {{78,3},{59,3},{60,1},{62,1},{63,1},{70,3}}, score);
  }
}

std::optional<float> scoreCandidate(CampaignBombardmentEvaluator &task, Cell aim,
    std::optional<Cell> observedEffect, CampaignWizardBudget &budget, const CampaignBombardmentCandidateServices &s) {
  task.candidate = aim;
  const auto caster = task.scan.caster;
  const auto actor = s.actor(caster);
  const auto spell = static_cast<unsigned>(task.spell);
  if (!s.canCast(caster, spell, wrapped(actor.position, s.dimensions), aim) ||
      (observedEffect && !clearOverhead(*observedEffect, s)) ||
      overlapsActiveEffect(aim, spell, s) || s.casterInEffect(caster, aim, s.radius))
    return std::nullopt;

  const auto opponents = s.affectedOpponents(actor.owner, aim, s.radius);
  const auto allies = s.affectedAllies(actor.owner, aim, s.radius);
  if (!observedEffect) {
    budget.count = signedWord(std::uint32_t(budget.count) - 1u);
    if (s.count(opponents) <= 0)
      return std::nullopt;
  }

  const auto center = observedEffect ? wrapped(*observedEffect, s.dimensions) : aim;
  const auto enemyEffects = std::uint32_t(s.countEffects(actor.owner, center, s.radius, true));
  const auto alliedEffects = std::uint32_t(s.countEffects(actor.owner, center, s.radius, false));
  const auto damage = ((3u * s.damage * enemyEffects) >> 1) - ((3u * s.damage * alliedEffects) >> 1);
  const bool regionalMeteor = !observedEffect && meteor(task.spell);
  CampaignWizardScore score;
  s.addMetric(129, signedWord(damage + (observedEffect ? 0u : 20u)), regionalMeteor ? 3.0f : 5.0f, score);
  scoreFeatures(score, caster, allies, opponents, regionalMeteor, s);
  if (observedEffect) {
    budget.count = signedWord(std::uint32_t(budget.count) - 1u);
  } else {
    for (const bool opposing : {true, false}) {
      const auto list = opposing ? opponents : allies;
      auto cursor = s.begin(list);
      while (const auto actorId = s.next(list, cursor)) {
        if (s.stance(*actorId) == 6)
          score.value = float(double(score.value) + (opposing ? 0.05 : -0.05));
      }
    }
    if (regionalMeteor)
      score.value = std::clamp(score.value, -1.0f, 1.0f);
  }
  return s.finalScore(caster, spell, 1, score);
}

} // namespace

CampaignBombardmentEvaluator::CampaignBombardmentEvaluator(CampaignBombardmentSpell selected) : spell(selected) {
  if (spell != CampaignBombardmentSpell::stormLightning && spell != CampaignBombardmentSpell::meteorShower)
    throw std::invalid_argument("campaign bombardment spell");
}

void prepareCampaignBombardmentTask(CampaignBombardmentEvaluator &task, const CampaignTaskSource &source, int tick,
                                    const CampaignBombardmentPreparationServices &s) {
  auto &scan = task.scan;
  if (!campaign_detail::prepareWizard(scan, source, static_cast<unsigned>(task.spell), s.common))
    return;
  const auto caster = s.common.actor(scan.caster);
  scan.list = s.regionalObservations(caster.owner, tick);
  if (s.common.count(scan.list) <= 0 &&
      s.countEffects(caster.owner, wrapped(caster.position, s.common.dimensions), s.castRange, true) == 0)
    return;
  scan.cursor = s.common.begin(scan.list);
  scan.eligible = true;
  task.pendingEffects = s.observedEffects();
  scan.deadline = s.common.deadline(tick, meteor(task.spell) ? 18 : 50, source.id);
}

std::optional<float> nextCampaignBombardmentCandidate(CampaignBombardmentEvaluator &task, int tick,
    CampaignWizardBudget &budget, const CampaignBombardmentCandidateServices &s) {
  auto &scan = task.scan;
  if (!scan.eligible)
    return std::nullopt;
  while (!task.pendingEffects.empty() && tick <= scan.deadline) {
    const auto effect = s.effect(task.pendingEffects.back(), s.actor(scan.caster).owner);
    std::optional<float> score;
    if (effect.active && !effect.allied && (effect.spell == 69 || effect.spell == 70))
      score = scoreCandidate(task, wrapped(effect.position, s.dimensions), effect.position, budget, s);
    task.pendingEffects.pop_back();
    if (score)
      return score;
  }

  auto aim = s.nextRegion(scan.list, scan.cursor);
  while (aim && tick <= scan.deadline) {
    if (const auto score = scoreCandidate(task, *aim, std::nullopt, budget, s))
      return score;
    aim = s.nextRegion(scan.list, scan.cursor);
  }
  return std::nullopt;
}

void saveCampaignBombardmentWinner(CampaignBombardmentEvaluator &task) {
  task.winner = task.candidate;
}

int installCampaignBombardmentLifetime(CampaignBombardmentEvaluator &task) {
  task.issued = false;
  return signedWord(std::uint32_t(task.scan.wait) + 10u);
}

bool executeCampaignBombardmentTask(CampaignBombardmentEvaluator &task,
                                  const CampaignBombardmentExecutionServices &s) {
  const auto caster = task.scan.caster;
  const auto spell = static_cast<unsigned>(task.spell);
  if (task.issued || s.wait(caster, spell, 1) != 0)
    return true;
  if ((s.mana(caster) >> 8) < s.manaCost) {
    s.useMana(caster);
    return true;
  }
  const auto aim = task.winner.value();
  if (s.canCast(caster, spell, wrapped(s.actor(caster).position, s.dimensions), aim)) {
    s.castAt(caster, spell, campaign_detail::fineAreaAim(aim, {16,16,8}));
    task.issued = true;
  }
  return true;
}

} // namespace mnm::reconstruction::combat
