#include "owner_campaign_teleport.hpp"
#include "owner_campaign_area_detail.hpp"
#include "owner_campaign_wizard_detail.hpp"

#include <algorithm>

namespace mnm::reconstruction::combat {
namespace {

using campaign_detail::signedWord;
using campaign_detail::wrapped;
using FeatureSource = CampaignWizardFeatureSource;

int distance(Cell from, Cell to, Extent dimensions) {
  from = wrapped(from, dimensions);
  to = wrapped(to, dimensions);
  const auto dx = std::uint32_t(wrapped_difference(from.x, to.x, dimensions.x)) * 2u;
  const auto dy = std::uint32_t(wrapped_difference(from.y, to.y, dimensions.y)) * 2u;
  return distance_metric(signedWord(dx), signedWord(dy), signedWord(std::uint32_t(to.z) - std::uint32_t(from.z)));
}

bool motionAdmitted(CampaignTaskId caster, const std::function<int(CampaignTaskId)> &mode) {
  return mode(caster) != 9 && mode(caster) != 10;
}

} // namespace

void prepareCampaignTeleportTask(CampaignTeleportTask &task, const CampaignTaskSource &source, int tick,
                                  const CampaignTeleportPreparationServices &s) {
  auto &scan = task.scan;
  scan.eligible = false;
  const auto caster = s.firstActor(source.id);
  if (!caster)
    return;
  scan.caster = *caster;
  task.order = s.order(*caster);
  if (task.order.command != 2 || task.order.destination == s.common.actor(*caster).position)
    return;
  auto wizardSource = source;
  wizardSource.actor = caster;
  if (!campaign_detail::prepareWizard(scan, wizardSource, task.spell, s.common))
    return;
  const auto destination = s.placement(*caster, task.order.destination);
  if (!destination)
    return;
  task.order.destination = *destination;
  scan.eligible = true;
  scan.deadline = s.common.deadline(tick, task.kind, source.id);
}

std::optional<float> nextCampaignTeleportCandidate(CampaignTeleportTask &task, const CampaignTeleportCandidateServices &s) {
  auto &scan = task.scan;
  if (!scan.eligible || !motionAdmitted(scan.caster, s.motionMode))
    return std::nullopt;
  const auto &world = s.common;
  const auto caster = scan.caster;
  const auto actor = world.actor(caster).wizard;
  const CampaignWizardFeatureSubject subject{FeatureSource::target, caster, world.targetFeatureFlag};
  const auto context = s.casterContext(caster);
  CampaignWizardScore score{-0.25f, 1};
  if (world.count(context) > 0) {
    score.value = float(1.0 - double(float(std::uint32_t(actor.health))) / s.maximumHealth(caster));
    world.features(subject, {FeatureSource::opponentList, context}, {{59,1},{60,1},{65,1},{64,2}}, score);
  }
  const auto other = s.otherTaskKind(caster);
  for (const bool bonus : {other == 1 || other == 12, s.distressed(caster), s.groupMode(caster) == 6}) {
    if (bonus) {
      score.value += 0.25f;
      score.input += 1;
    }
  }
  score.value = std::clamp(score.value, -1.0f, 1.0f);
  const auto range = *std::max_element(s.observationRanges.begin(), s.observationRanges.end());
  const auto from = wrapped(actor.position, world.dimensions);
  const auto opponents = world.nearbyOpponents(actor.owner, from, range);
  const auto allies = world.nearbyAllies(actor.owner, from, range);
  if (world.count(allies) > 0) {
    world.features({FeatureSource::alliedList, allies}, {FeatureSource::opponentList, opponents},
                   {{-1,1},{-123,1},{-6,1},{-7,2},{59,1},{60,1},{64,1},{65,2}}, score);
  }
  s.metric(55, s.departureDanger(caster), 2, score);
  s.metric(-55, s.destinationDanger(caster, wrapped(task.order.destination, world.dimensions)), 2, score);
  const auto travel = distance(from, task.order.destination, world.dimensions);
  scan.eligible = false;
  if (travel <= 4)
    return std::nullopt;
  s.metric(128, travel / 4, 1, score);
  return world.finalScore(caster, task.spell, 1, score);
}

int installCampaignTeleportLifetime(CampaignTeleportTask &task) {
  task.issued = false;
  return signedWord(std::uint32_t(task.scan.wait) + 25u);
}

bool executeCampaignTeleportTask(CampaignTeleportTask &task, const CampaignTeleportExecutionServices &s) {
  const auto &world = s.common;
  const auto caster = task.scan.caster;
  if (task.issued || world.wait(caster, task.spell, 1) != 0)
    return true;
  if ((world.mana(caster) >> 8) < world.manaCost) {
    world.useMana(caster);
    return true;
  }
  task.order = s.order(caster);
  const auto from = world.actor(caster).position;
  if (task.order.command == 2 && distance(from, task.order.destination, world.dimensions) > 4 &&
      motionAdmitted(caster, s.motionMode)) {
    world.castAt(caster, task.spell, campaign_detail::fineAreaAim(task.order.destination, {}));
    task.issued = true;
  }
  return true;
}

} // namespace mnm::reconstruction::combat
