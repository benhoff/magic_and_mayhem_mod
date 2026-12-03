#include "owner_campaign_scout_raise.hpp"
#include "owner_campaign_area_detail.hpp"
#include "owner_campaign_wizard_detail.hpp"

#include <algorithm>

namespace mnm::reconstruction::combat {
namespace {

using campaign_detail::areaInRange;
using campaign_detail::signedWord;
using campaign_detail::wrapped;
using FeatureSource = CampaignWizardFeatureSource;

Cell linePosition(Cell position, int height) {
  position.z = signedWord(std::uint32_t(position.z) + std::uint32_t(height) - 1u);
  return position;
}

bool clearEyeSight(CampaignTaskId list, Cell position, std::uint32_t width, Extent dimensions,
                   bool existingEyes, const CampaignSpyingEyeVisibilityServices &s) {
  auto cursor = s.begin(list);
  while (const auto id = s.next(list, cursor)) {
    const auto actor = s.actor(*id);
    if (existingEyes && actor.profile != 22)
      continue;
    const auto top = linePosition(wrapped(actor.position, dimensions), actor.lineHeight);
    const auto start = existingEyes ? top : position;
    const auto end = existingEyes ? linePosition(position, actor.lineHeight) : top;
    if (!s.visible(start, end, width * 32u))
      return false;
  }
  return true;
}

std::optional<Cell> upperEyeAim(const CampaignSpyingEyeColumn &column, Cell aim,
                                const CampaignSpyingEyeCandidateServices &s) {
  // An upper placement probe begins with a solid run and tests the first open cell above it.
  for (auto upper = Cell{aim.x, aim.y, aim.z + 1}; column.checkAbove && upper.z < s.dimensions.z; ++upper.z) {
    if (!s.solid(upper))
      continue;
    do {
      ++upper.z;
    } while (upper.z < s.dimensions.z && s.solid(upper));
    if (upper.z < s.dimensions.z && s.placementAdmitted(upper))
      return upper;
  }
  return std::nullopt;
}

CampaignWizardScore eyeScore(Cell aim, bool elevated, const CampaignSpyingEyeColumn &column,
                             const CampaignSpyingEyeCandidateServices &s) {
  float score = 0;
  for (int i = 0; i < s.sampleCount; ++i) {
    auto sample = wrapped(s.sightSample(i), s.dimensions);
    sample.z = signedWord(std::uint32_t(sample.z) + 1u);
    if (!s.visibility.visible(sample, linePosition(aim, s.eyeHeight), s.eyeWidth * 32u))
      score += 0.05f;
  }
  if (!elevated) {
    for (const bool restricted : column.restricted) {
      if (restricted)
        score -= 0.08f;
    }
  }
  const auto heightTerm = aim.z < 20 ? double(signedWord(20u - std::uint32_t(aim.z))) * double(0.02f) : 0;
  return {float(double(score) + (elevated ? double(0.3f) : -double(0.15f)) - heightTerm), 4};
}

void resetRaiseSearch(CampaignRaiseDeadEvaluator &task) {
  task.standGrant = 50;
  task.resetStandSearch = true;
}

bool raiseCorpseEligible(const CampaignRaiseDeadCorpse &corpse, unsigned owner) {
  return corpse.active && corpse.health == 0 && corpse.profile != 11 &&
         corpse.profile != 14 && corpse.profile != 15 && corpse.profile != 16 &&
         owner < corpse.hostileTo.size() && corpse.hostileTo[owner];
}

int installLifetime(CampaignTaskId caster, int wait, const CampaignAreaPlan &plan, WizardPostMove &order,
                    bool &issued, const CampaignSphereLifetimeServices &s) {
  order = s.snapshotOrder(caster);
  issued = false;
  s.moveToStand(caster, plan.stand);
  const auto actor = s.actor(caster);
  const auto rotation = actor.action == 2 && actor.motionSpeed > 0 ? 4608 / actor.motionSpeed : 0;
  const auto movement = signedWord(std::uint32_t(plan.travel) + std::uint32_t(rotation));
  return signedWord(std::uint32_t(std::max(movement, wait)) + 30u);
}

bool atStand(const CampaignWizardActor &actor, Cell stand) {
  return actor.position == stand && actor.action != 2;
}

bool readyToCast(CampaignTaskId caster, unsigned spell, const CampaignAreaExecutionServices &s) {
  if (s.wait(caster, spell, 1) != 0)
    return false;
  if ((s.mana(caster) >> 8) >= s.manaCost)
    return true;
  s.useMana(caster);
  return false;
}

void restoreOrder(CampaignTaskId caster, WizardPostMove order, const CampaignAreaExecutionServices &s) {
  order.destination = wrapped(order.destination, s.dimensions);
  s.restoreOrder(caster, order);
}

} // namespace

void prepareCampaignSpyingEyeTask(CampaignSpyingEyeEvaluator &task, const CampaignTaskSource &source,
                                  int tick, const CampaignSpyingEyePreparationServices &s) {
  auto &scan = task.scan;
  const auto &common = s.common.wizard;
  if (!campaign_detail::prepareWizard(scan, source, task.spell, common))
    return;
  const auto capacity = s.common.capacity(scan.caster);
  if (capacity.limit <= signedWord(std::uint32_t(capacity.used) + 4u))
    return;
  const auto caster = s.visibility.actor(scan.caster);
  const auto owner = common.actor(scan.caster).owner;
  task.opponentContext = common.opponentContext(owner);
  task.owned = s.common.owned(owner);
  task.startScan = true;
  scan.deadline = common.deadline(tick, task.kind, source.id);
  unsigned eyes = 0, others = 0;
  auto cursor = s.visibility.begin(task.owned);
  while (const auto id = s.visibility.next(task.owned, cursor)) {
    if (s.visibility.actor(*id).profile == 22)
      ++eyes;
    else
      ++others;
  }
  if (eyes > 4 || others < 3 || (eyes != 0 && others / eyes < 3))
    return;
  const auto from = linePosition(wrapped(caster.position, common.dimensions), caster.lineHeight);
  if (!clearEyeSight(task.opponentContext, from, caster.lineWidth, common.dimensions, false, s.visibility))
    return;
  const auto x = std::uint32_t(caster.position.x);
  task.startColumn = s.columnAt(campaign_detail::wrap(signedWord(x - s.range), common.dimensions.x));
  task.endColumn = s.columnAt(campaign_detail::wrap(signedWord(x + 1u + s.range), common.dimensions.x));
  scan.eligible = true;
}

std::optional<float> nextCampaignSpyingEyeCandidate(CampaignSpyingEyeEvaluator &task, int tick,
    CampaignWizardBudget &budget, const CampaignSpyingEyeCandidateServices &s) {
  const auto &scan = task.scan;
  if (!scan.eligible)
    return std::nullopt;
  const bool split = task.startColumn >= task.endColumn;
  if (task.startScan) {
    task.startScan = false;
    task.phase = 0;
    task.probes = 0;
    task.column = task.startColumn;
    task.limit = split ? s.columnCount : task.endColumn;
  }
  if (tick > scan.deadline)
    return std::nullopt;
  const auto from = wrapped(s.visibility.actor(scan.caster).position, s.dimensions);
  while (task.phase < 2) {
    while (task.column < task.limit && task.probes < 30) {
      const auto column = s.column(task.column);
      auto aim = wrapped(column.position, s.dimensions);
      if (areaInRange(from, aim, s.dimensions, s.range) && s.placementAdmitted(aim)) {
        const auto upper = upperEyeAim(column, aim, s);
        if (upper)
          aim = *upper;
        if (clearEyeSight(task.owned, aim, s.eyeWidth, s.dimensions, true, s.visibility)) {
          if (s.remaining(budget) < 1)
            return std::nullopt;
          ++task.probes;
          if (s.canCast(scan.caster, from, aim)) {
            task.candidate = CampaignAreaPlan{aim, from, 0};
            auto score = eyeScore(aim, upper.has_value(), column, s);
            s.features({FeatureSource::alliedList, task.owned}, {FeatureSource::opponentContext, task.opponentContext},
                       {{1,1.5f},{-59,1}}, score);
            const auto result = s.finalScore(scan.caster, task.spell, 1, score);
            budget.count = signedWord(std::uint32_t(budget.count) - 2u);
            ++task.column;
            return result;
          }
          budget.count = signedWord(std::uint32_t(budget.count) - 2u);
        }
      }
      const auto remaining = s.remaining(budget);
      ++task.column;
      if (remaining < 1)
        return std::nullopt;
    }
    if (task.phase == 0) {
      if (!split)
        break;
      task.column = 0;
      task.limit = task.endColumn;
    }
    ++task.phase;
  }
  return std::nullopt;
}

void saveCampaignSpyingEyeWinner(CampaignSpyingEyeEvaluator &task) { task.winner = task.candidate; }

int installCampaignSpyingEyeLifetime(CampaignSpyingEyeEvaluator &task, const CampaignSphereLifetimeServices &s) {
  return installLifetime(task.scan.caster, task.scan.wait, task.winner.value(), task.previousOrder, task.issued, s);
}

bool executeCampaignSpyingEyeTask(CampaignSpyingEyeEvaluator &task, const CampaignAreaExecutionServices &s) {
  const auto caster = task.scan.caster;
  if (task.issued || !readyToCast(caster, task.spell, s))
    return true;
  const auto actor = s.actor(caster);
  const auto &plan = task.winner.value();
  if (atStand(actor, plan.stand) && s.canCast(caster, task.spell, wrapped(actor.position, s.dimensions), plan.aim)) {
    s.castAt(caster, task.spell, campaign_detail::fineAreaAim(plan.aim, s.terrainOffset(plan.aim)));
    restoreOrder(caster, task.previousOrder, s);
    task.issued = true;
  }
  return true;
}

void prepareCampaignRaiseDeadTask(CampaignRaiseDeadEvaluator &task, const CampaignTaskSource &source,
                                   int tick, const CampaignRaiseDeadPreparationServices &s) {
  auto &scan = task.scan;
  const auto &common = s.common.wizard;
  if (!campaign_detail::prepareWizard(scan, source, task.spell, common))
    return;
  const auto capacity = s.common.capacity(scan.caster);
  if (capacity.used >= capacity.limit)
    return;
  const auto caster = common.actor(scan.caster);
  const bool hasCorpses = s.corpsesPresent();
  if (!hasCorpses && !s.terrainAvailable(wrapped(caster.position, common.dimensions), s.range / 2u))
    return;
  task.startScan = true;
  scan.eligible = true;
  task.owned = s.common.owned(caster.owner);
  task.opponentContext = common.opponentContext(caster.owner);
  task.casterContext = s.casterContext(scan.caster);
  scan.deadline = common.deadline(tick, task.kind, source.id);
  if (hasCorpses)
    task.corpses = s.observeCorpses();
  CampaignWizardScore population{task.populationScore, 0};
  s.features({FeatureSource::alliedList, task.owned}, {FeatureSource::opponentContext, task.opponentContext},
             {{-1,4},{-4,2},{-5,2},{59,4},{62,2},{63,2}}, population);
  task.populationScore = population.value;
}

std::optional<float> nextCampaignRaiseDeadCandidate(CampaignRaiseDeadEvaluator &task, int tick,
    CampaignWizardBudget &budget, const CampaignRaiseDeadCandidateServices &s) {
  const auto &scan = task.scan;
  if (!scan.eligible)
    return std::nullopt;
  if (task.startScan) {
    task.startScan = false;
    task.site = 0;
    resetRaiseSearch(task);
  }
  if (tick > scan.deadline)
    return std::nullopt;
  const auto caster = s.actor(scan.caster);
  const auto from = wrapped(caster.position, s.dimensions);
  const auto score = [&](unsigned profile) {
    budget.count = signedWord(std::uint32_t(budget.count) - 1u);
    const auto value = s.baseline(scan.caster, profile, task.owned, task.opponentContext,
                                  task.casterContext, task.populationScore);
    return s.finalScore(scan.caster, task.spell, 1, {value, 55});
  };
  while (!task.corpses.empty()) {
    const auto id = task.corpses.back();
    const auto corpse = s.corpse(id);
    const auto aim = wrapped(corpse.position, s.dimensions);
    if (raiseCorpseEligible(corpse, caster.owner) && areaInRange(from, aim, s.dimensions, s.range) &&
        s.corpsePlacementAdmitted(id)) {
      const auto stand = s.findCorpseStand(scan.caster, from, id, budget, task.standGrant, task.resetStandSearch);
      if (s.remaining(budget) < 1)
        return std::nullopt;
      if (stand) {
        task.candidate = CampaignRaiseDeadPlan{{{}, stand->position, stand->travel}, id};
        const auto result = score(corpse.profile);
        resetRaiseSearch(task);
        task.corpses.pop_back();
        return result;
      }
      resetRaiseSearch(task);
    }
    task.corpses.pop_back();
  }
  while (task.site < 100) {
    const auto position = s.site(task.site);
    if (!position)
      break;
    const auto aim = wrapped(*position, s.dimensions);
    if (areaInRange(from, aim, s.dimensions, s.range) && s.terrainAdmitted(aim)) {
      const auto stand = s.findTerrainStand(scan.caster, from, aim, budget, task.standGrant, task.resetStandSearch);
      if (s.remaining(budget) < 1)
        return std::nullopt;
      if (stand) {
        constexpr std::array<unsigned, 3> profiles{11,14,13};
        const auto profile = profiles[(s.randomWord() & 0x7fffffffu) % profiles.size()];
        task.candidate = CampaignRaiseDeadPlan{{aim, stand->position, stand->travel}, std::nullopt};
        const auto result = score(profile);
        resetRaiseSearch(task);
        task.site = 100;
        return result;
      }
      resetRaiseSearch(task);
    }
    ++task.site;
  }
  return std::nullopt;
}

void saveCampaignRaiseDeadWinner(CampaignRaiseDeadEvaluator &task) { task.winner = task.candidate; }

int installCampaignRaiseDeadLifetime(CampaignRaiseDeadEvaluator &task, const CampaignSphereLifetimeServices &s) {
  return installLifetime(task.scan.caster, task.scan.wait, task.winner.value().area, task.previousOrder, task.issued, s);
}

bool executeCampaignRaiseDeadTask(CampaignRaiseDeadEvaluator &task, const CampaignRaiseDeadExecutionServices &s) {
  const auto &world = s.common;
  const auto caster = task.scan.caster;
  const auto &plan = task.winner.value();
  const auto actor = world.actor(caster);
  if (!atStand(actor, plan.area.stand) || task.issued || !readyToCast(caster, task.spell, world))
    return true;
  const auto from = wrapped(actor.position, world.dimensions);
  if (plan.corpse) {
    const auto id = *plan.corpse;
    const auto corpse = s.corpse(id);
    if (!corpse.active || corpse.health != 0 || !s.corpsePlacementAdmitted(id) || !s.canCastAtCorpse(caster, from, id))
      return true;
    s.castAtCorpse(caster, id);
  } else {
    const auto aim = plan.area.aim;
    if (!world.canCast(caster, task.spell, from, aim))
      return true;
    world.castAt(caster, task.spell, campaign_detail::fineAreaAim(aim, world.terrainOffset(aim)));
  }
  restoreOrder(caster, task.previousOrder, world);
  task.issued = true;
  return true;
}

} // namespace mnm::reconstruction::combat
