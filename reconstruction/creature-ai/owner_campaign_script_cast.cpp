#include "owner_campaign_script_cast.hpp"
#include "owner_campaign_area_detail.hpp"
#include "owner_campaign_wizard_detail.hpp"

#include <algorithm>

namespace mnm::reconstruction::combat {
namespace {

using campaign_detail::signedWord;
using campaign_detail::wrapped;

bool placementGate(const CampaignScriptCastRequest &request, CampaignTaskId caster, Cell from,
                    const CampaignScriptCastCandidateServices &s) {
  if (request.placementGate == 0)
    return true;
  std::optional<Cell> cell;
  if (request.placementGate == 1) {
    if (const auto actor = s.gateActor(request.id))
      cell = s.actor(*actor).position;
  } else if (request.placementGate == 2 || request.placementGate == 3) {
    cell = s.gateCell(request.id, request.placementGate);
  }
  if (!cell)
    return false;
  const auto attempt = s.adjustPlacement(caster, wrapped(*cell, s.dimensions), request.placementGate == 1);
  const auto threshold = request.placementGate == 3 ? 6 : 10;
  return s.gateDistance(from, attempt) < threshold && s.groupMode(caster) == 1;
}

} // namespace

void prepareCampaignScriptCastTask(CampaignScriptCastTask &task, const CampaignTaskSource &source,
                                     const CampaignScriptCastPreparationServices &s) {
  task.scan.eligible = false;
  if (s.disabled || !source.actor || source.brain != 1 || !campaign_detail::wizardKind(s.actor(*source.actor).kind) ||
      !s.enabled(*source.actor) || s.installedKind(source.id) == task.kind)
    return;
  task.scan.caster = *source.actor;
  task.scan.eligible = true;
  task.beginScan = true;
}

std::optional<float> nextCampaignScriptCastCandidate(CampaignScriptCastTask &task, const CampaignScriptCastCandidateServices &s) {
  auto &scan = task.scan;
  if (!scan.eligible)
    return std::nullopt;
  if (task.beginScan) {
    task.cursor = 0;
    task.beginScan = false;
  }
  for (; task.cursor < s.requestCount(); ++task.cursor) {
    const auto request = s.request(task.cursor);
    const auto caster = scan.caster;
    if (request.state != 1 || request.phase == 2 || request.caster != caster || !request.spell ||
        !s.admission(request.id, caster))
      continue;
    const auto raw = s.actor(caster).position;
    if (!placementGate(request, caster, raw, s))
      continue;
    bool known = false;
    for (const auto spell : s.knownSpells(caster)) {
      if (spell == *request.spell) {
        scan.wait = request.fundCast ? 0 : s.wait(caster, spell, 1);
        known = true;
      }
    }
    if (!known || scan.wait == std::numeric_limits<int>::max())
      continue;
    const auto from = wrapped(raw, s.dimensions);
    if (request.targetMode == 2) {
      const auto aim = s.castCell(request.id);
      if (!aim)
        continue;
      // The stock ground branch updates the installed fields before the separate save callback.
      task.winner.actor.reset();
      task.winner.aim = wrapped(*aim, s.dimensions);
      task.winner.stand = from;
      task.winner.travel = 0;
    } else if (request.targetMode == 3) {
      task.candidate.actor = caster;
      task.candidate.stand = from;
      task.candidate.travel = 0;
    } else {
      continue;
    }
    task.candidate.request = request.id;
    task.candidateIndex = task.cursor++;
    return request.priority > 0 ? request.priority : 0;
  }
  return std::nullopt;
}

void saveCampaignScriptCastWinner(CampaignScriptCastTask &task) { task.winner = task.candidate; }

int installCampaignScriptCastLifetime(CampaignScriptCastTask &task, const CampaignSphereLifetimeServices &s) {
  const auto caster = task.scan.caster;
  const auto stand = task.winner.stand;
  task.previousOrder = s.snapshotOrder(caster);
  task.issued = false;
  if (!(s.actor(caster).position == stand))
    s.moveToStand(caster, stand);
  const auto actor = s.actor(caster);
  const auto rotation = actor.action == 2 && actor.motionSpeed > 0 ? 4608 / actor.motionSpeed : 0;
  return std::max(1, signedWord(std::uint32_t(std::max(task.winner.travel, task.scan.wait)) + 20u + rotation));
}

bool executeCampaignScriptCastTask(CampaignScriptCastTask &task, const CampaignScriptCastExecutionServices &s) {
  const auto &world = s.actorCast;
  const auto caster = task.scan.caster;
  const auto &winner = task.winner;
  const auto actor = world.actor(caster);
  if (!(actor.position == winner.stand) || task.issued)
    return true;
  const auto request = s.request(winner.request);
  const auto spell = request.spell.value();
  if (request.fundCast) {
    const auto cost = s.manaCost(spell);
    if ((world.mana(caster) >> 8) < cost)
      s.fundCast(caster, cost << 8);
  }
  if (world.wait(caster, spell, 1) != 0)
    return true;
  const auto from = wrapped(world.actor(caster).position, world.dimensions);
  if (winner.actor) {
    if (!world.canCast(caster, spell, from, *winner.actor))
      return true;
    world.cast(caster, spell, *winner.actor);
  } else {
    if (!s.canCastAtCell(caster, spell, from, winner.aim))
      return true;
    s.castAtCell(caster, spell, campaign_detail::fineAreaAim(winner.aim, s.terrainOffset(winner.aim)));
  }
  s.complete(winner.request);
  auto order = task.previousOrder;
  order.destination = wrapped(order.destination, world.dimensions);
  world.restoreOrder(caster, order);
  task.issued = true;
  return true;
}

} // namespace mnm::reconstruction::combat
