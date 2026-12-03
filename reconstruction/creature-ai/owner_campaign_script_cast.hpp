#pragma once

#include "owner_campaign_area.hpp"
#include "owner_campaign_elevation.hpp"

namespace mnm::reconstruction::combat {

struct CampaignScriptCastPlan {
  std::optional<CampaignTaskId> actor;
  Cell aim{}, stand{};
  int travel = 0;
  CampaignTaskId request = 0;
};

struct CampaignScriptCastTask {
  static constexpr unsigned kind = 58;
  CampaignWizardScan scan;
  unsigned cursor = 0, candidateIndex = 0;
  bool beginScan = false, issued = false;
  CampaignScriptCastPlan candidate, winner;
  WizardPostMove previousOrder;
};

struct CampaignScriptCastRequest {
  CampaignTaskId id = 0;
  unsigned state = 0, phase = 0, placementGate = 0, targetMode = 0;
  std::optional<CampaignTaskId> caster;
  std::optional<unsigned> spell;
  float priority = 0;
  bool fundCast = false;
};

struct CampaignScriptCastPreparationServices {
  bool disabled = false;
  std::function<CampaignWizardActor(CampaignTaskId)> actor;
  std::function<bool(CampaignTaskId)> enabled;
  std::function<std::optional<unsigned>(CampaignTaskId source)> installedKind;
};

struct CampaignScriptCastCandidateServices {
  Extent dimensions;
  std::function<CampaignWizardActor(CampaignTaskId)> actor;
  std::function<unsigned()> requestCount;
  std::function<CampaignScriptCastRequest(unsigned)> request;
  std::function<bool(CampaignTaskId request, CampaignTaskId caster)> admission;
  std::function<std::optional<CampaignTaskId>(CampaignTaskId request)> gateActor;
  std::function<std::optional<Cell>(CampaignTaskId request, unsigned gate)> gateCell;
  std::function<Cell(CampaignTaskId caster, Cell, bool useActorProfile)> adjustPlacement;
  std::function<int(Cell from, Cell to)> gateDistance;
  std::function<int(CampaignTaskId caster)> groupMode;
  std::function<std::vector<unsigned>(CampaignTaskId caster)> knownSpells;
  std::function<int(CampaignTaskId caster, unsigned spell, unsigned count)> wait;
  std::function<std::optional<Cell>(CampaignTaskId request)> castCell;
};

struct CampaignScriptCastExecutionServices {
  CampaignElevationExecutionServices actorCast;
  std::function<CampaignScriptCastRequest(CampaignTaskId)> request;
  std::function<std::uint32_t(unsigned spell)> manaCost;
  std::function<void(CampaignTaskId caster, std::uint32_t fixedPointMana)> fundCast;
  std::function<bool(CampaignTaskId caster, unsigned spell, Cell from, Cell aim)> canCastAtCell;
  std::function<Cell(Cell)> terrainOffset;
  std::function<void(CampaignTaskId caster, unsigned spell, Cell fineAim)> castAtCell;
  std::function<void(CampaignTaskId request)> complete;
};

void prepareCampaignScriptCastTask(CampaignScriptCastTask &, const CampaignTaskSource &,
                                     const CampaignScriptCastPreparationServices &);
std::optional<float> nextCampaignScriptCastCandidate(CampaignScriptCastTask &, const CampaignScriptCastCandidateServices &);
void saveCampaignScriptCastWinner(CampaignScriptCastTask &);
int installCampaignScriptCastLifetime(CampaignScriptCastTask &, const CampaignSphereLifetimeServices &);
bool executeCampaignScriptCastTask(CampaignScriptCastTask &, const CampaignScriptCastExecutionServices &);

} // namespace mnm::reconstruction::combat
