#include "owner_campaign_lightning.hpp"
#include "owner_campaign_area_detail.hpp"
#include "owner_campaign_wizard_detail.hpp"

#include <algorithm>

namespace mnm::reconstruction::combat {
namespace {

using campaign_detail::signedWord;
using campaign_detail::wrapped;
using FeatureSource = CampaignWizardFeatureSource;

CampaignWizardScore effectScore(const CampaignLightningEffect &effect, Cell aim, unsigned owner,
                                const CampaignLightningCandidateServices &s) {
  CampaignWizardScore score;
  const auto &world = s.common;
  s.metric(129, signedWord((s.baseDamage * 3u) / 2u), 7, score);
  const auto opposing = world.nearbyOpponents(owner, aim, 7);
  const auto allied = world.nearbyAllies(owner, aim, 7);
  const CampaignWizardFeatureSubject left{FeatureSource::alliedList, allied}, right{FeatureSource::opponentList, opposing};
  if (effect.subtype == 69) {
    world.features(left, right, {{-1,1},{-2,1},{-6,1},{-7,1},{12,2},{59,2},{60,2},{64,2},{65,2},{70,2}}, score);
  } else {
    world.features(left, right, {{1,2},{2,2},{6,2},{7,2},{12,2},{-59,1},{-60,1},{-64,1},{-65,1},{70,2}}, score);
  }
  return score;
}

std::uint32_t damage(const CampaignLightningActor &target, const CampaignLightningCandidateServices &s) {
  auto amount = s.baseDamage;
  const auto health = std::uint32_t(target.wizard.health);
  if (target.protectedFromLightning)
    amount = (100u - s.protectionPercent) * amount / 100u;
  if (target.damageGate) {
    amount = signedWord(amount) < signedWord(s.damageThreshold) || campaign_detail::wizardKind(target.wizard.kind)
                 ? 0u : health;
  }
  return std::min(amount, health * 2u);
}

float scoreActor(const CampaignLightningTask &task, CampaignTaskId id, const CampaignLightningCandidateServices &s) {
  const auto target = s.actor(id);
  const auto hit = damage(target, s);
  const auto health = std::uint32_t(target.wizard.health);
  const bool wizard = campaign_detail::wizardKind(target.wizard.kind);
  if (wizard && hit == health)
    return 1;
  const auto caster = task.scan.caster;
  const auto &world = s.common;
  const CampaignWizardFeatureSubject casterContext{FeatureSource::opponentContext, s.casterContext(caster)};
  const CampaignWizardFeatureSubject opponents{FeatureSource::opponentList, task.opposition};
  CampaignWizardScore score;
  s.metric(129, signedWord(hit), 5, score);
  world.features(casterContext, {FeatureSource::target, id, world.targetFeatureFlag},
                 {{-123,1},{-6,1},{-7,1},{60,1},{64,1},{65,1},{70,1}}, score);
  if (world.count(task.filtered) > 0) {
    world.features({FeatureSource::opponentContext, task.filtered}, opponents,
                   {{-1,1},{-2,1},{-6,1},{-7,1},{59,1},{60,1},{64,1},{65,1}}, score);
  } else {
    world.features(casterContext, opponents, {{59,1},{60,1},{64,1},{65,1}}, score);
  }
  if (wizard) {
    if (s.baseDamage != 0 && (health / s.baseDamage) * s.manaCost <= (s.mana(caster) >> 8))
      return 1;
    score.value = std::min(1.0f, score.value + 0.25f);
  }
  return world.finalScore(caster, task.spell, 1, score);
}

} // namespace

void prepareCampaignLightningTask(CampaignLightningTask &task, const CampaignTaskSource &source, int tick,
                                   const CampaignLightningPreparationServices &s) {
  if (!campaign_detail::prepareWizard(task.scan, source, task.spell, s.common))
    return;
  const auto caster = s.common.actor(task.scan.caster);
  const auto position = wrapped(caster.position, s.common.dimensions);
  task.opponents = s.nearbyTargets(caster.owner, position, s.range);
  if (s.common.count(task.opponents) < 1 && !s.enemyEffectPresent(caster.owner, position, s.range))
    return;
  task.scan.eligible = true;
  task.scan.cursor = s.common.begin(task.opponents);
  task.opposition = s.common.opponentContext(caster.owner);
  task.filtered = s.filterOpposition(task.opposition);
  task.effects = s.effects();
  task.scan.deadline = s.common.deadline(tick, task.kind, source.id);
}

std::optional<float> nextCampaignLightningCandidate(CampaignLightningTask &task, int tick,
    const CampaignLightningCandidateServices &s) {
  auto &scan = task.scan;
  if (!scan.eligible)
    return std::nullopt;
  task.candidate.actor.reset();
  const auto &world = s.common;
  const auto caster = s.actor(scan.caster).wizard;
  const auto from = wrapped(caster.position, world.dimensions);
  while (!task.effects.empty() && tick <= scan.deadline) {
    const auto id = task.effects.back();
    const auto effect = s.effect(id);
    if (effect.active && (effect.subtype == 69 || effect.subtype == 70) &&
        caster.owner < effect.allied.size() && !effect.allied[caster.owner]) {
      const auto aim = wrapped(effect.position, world.dimensions);
      if (s.canCastAtEffect(scan.caster, from, aim)) {
        task.candidate.effect = id;
        const auto result = world.finalScore(scan.caster, task.spell, 1, effectScore(effect, aim, caster.owner, s));
        task.effects.pop_back();
        return result;
      }
    }
    task.effects.pop_back();
  }
  auto target = world.next(task.opponents, scan.cursor);
  task.candidate.effect.reset();
  while (target && tick <= scan.deadline) {
    if (world.canCast(scan.caster, task.spell, from, *target)) {
      task.candidate.actor = *target;
      return scoreActor(task, *target, s);
    }
    target = world.next(task.opponents, scan.cursor);
  }
  task.candidate.actor = target;
  return std::nullopt;
}

void saveCampaignLightningWinner(CampaignLightningTask &task) { task.winner = task.candidate; }

int installCampaignLightningLifetime(CampaignLightningTask &task, unsigned interval, unsigned count) {
  task.issued = false;
  return signedWord(std::uint32_t(task.scan.wait) + std::uint32_t(interval) * count + 10u);
}

bool executeCampaignLightningTask(CampaignLightningTask &task, const CampaignLightningExecutionServices &s) {
  const auto &world = s.common;
  const auto caster = task.scan.caster;
  const auto &target = task.winner;
  if (target.actor ? world.actor(*target.actor).health == 0 : target.effect && !s.effect(*target.effect).active)
    return false;
  if (task.issued || world.wait(caster, task.spell, 1) != 0)
    return true;
  if ((world.mana(caster) >> 8) < world.manaCost) {
    world.useMana(caster);
    return true;
  }
  const auto from = wrapped(world.actor(caster).position, world.dimensions);
  if (target.actor) {
    if (!world.canCast(caster, task.spell, from, *target.actor))
      return true;
    world.cast(caster, task.spell, *target.actor);
  } else {
    if (!target.effect)
      return true;
    const auto effect = s.effect(*target.effect);
    if (!effect.active)
      return true;
    const auto aim = wrapped(effect.position, world.dimensions);
    if (!s.canCastAtEffect(caster, from, aim))
      return true;
    s.castAtEffect(caster, campaign_detail::fineAreaAim(aim, s.terrainOffset(aim)));
  }
  task.issued = true;
  return true;
}

} // namespace mnm::reconstruction::combat
