#pragma once

#include "owner_campaign_area.hpp"

#include <array>

namespace mnm::reconstruction::combat {

struct CampaignTeleportTask {
  static constexpr unsigned kind = 28, spell = 55;
  CampaignWizardScan scan;
  WizardPostMove order;
  bool issued = false;
};

struct CampaignTeleportPreparationServices {
  CampaignWizardPreparationServices common;
  std::function<std::optional<CampaignTaskId>(CampaignTaskId source)> firstActor;
  std::function<WizardPostMove(CampaignTaskId)> order;
  // The World supplies the caster-specific collision profile and admits or adjusts the destination.
  std::function<std::optional<Cell>(CampaignTaskId caster, Cell destination)> placement;
};

struct CampaignTeleportCandidateServices {
  CampaignStatusCandidateServices common;
  std::array<unsigned, 3> observationRanges{};
  std::function<int(CampaignTaskId)> motionMode, maximumHealth;
  std::function<int(CampaignTaskId)> otherTaskKind, groupMode;
  std::function<bool(CampaignTaskId)> distressed;
  std::function<CampaignTaskId(CampaignTaskId)> casterContext;
  std::function<int(CampaignTaskId)> departureDanger;
  std::function<int(CampaignTaskId, Cell)> destinationDanger;
  std::function<void(int feature, int value, float weight, CampaignWizardScore &)> metric;
};

struct CampaignTeleportExecutionServices {
  CampaignAreaExecutionServices common;
  std::function<WizardPostMove(CampaignTaskId)> order;
  std::function<int(CampaignTaskId)> motionMode;
};

void prepareCampaignTeleportTask(CampaignTeleportTask &, const CampaignTaskSource &, int tick,
                                  const CampaignTeleportPreparationServices &);
std::optional<float> nextCampaignTeleportCandidate(CampaignTeleportTask &, const CampaignTeleportCandidateServices &);
int installCampaignTeleportLifetime(CampaignTeleportTask &);
bool executeCampaignTeleportTask(CampaignTeleportTask &, const CampaignTeleportExecutionServices &);

} // namespace mnm::reconstruction::combat
