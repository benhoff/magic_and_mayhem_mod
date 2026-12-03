#pragma once

#include "owner_campaign_status.hpp"
#include "owner_campaign_elevation.hpp"

#include <array>
#include <deque>

namespace mnm::reconstruction::combat {

struct CampaignGroupHasteTask {
  static constexpr unsigned kind = 54, spell = 82;
  CampaignWizardScan scan;
  CampaignTaskId opponents = 0;
  std::vector<CampaignTaskId> sources;
  std::optional<CampaignTaskId> candidate;
  std::deque<CampaignTaskId> targets;
  unsigned cooldown = 0;
  bool issued = false;
};

struct CampaignGroupHasteActor {
  CampaignWizardActor wizard;
  bool active = false, hurried = false, restrictedForProposal = false;
};

struct CampaignGroupHastePreparationServices {
  CampaignWizardPreparationServices common;
  bool prototype = false;
  std::function<std::vector<CampaignTaskId>()> sources;
};

struct CampaignGroupHastePopulation {
  std::function<std::vector<CampaignTaskId>(CampaignTaskId source)> actors;
  std::function<CampaignGroupHasteActor(CampaignTaskId)> actor;
};

struct CampaignGroupHasteCandidateServices {
  CampaignStatusCandidateServices common;
  CampaignGroupHastePopulation population;
  std::array<unsigned,3> ranges{};
  std::function<bool(CampaignTaskId source, unsigned mode)> availableSource;
  std::function<bool(CampaignTaskId source)> isRoot;
  std::function<WizardPostMove(CampaignTaskId)> order;
  std::function<void(int feature, int measurement, float weight, CampaignWizardScore &)> metric;
};

struct CampaignGroupHasteExecutionServices {
  CampaignElevationExecutionServices common;
  std::function<bool(CampaignTaskId)> hurried;
};

void prepareCampaignGroupHasteTask(CampaignGroupHasteTask &, const CampaignTaskSource &, int tick,
                                    const CampaignGroupHastePreparationServices &);
std::optional<float> nextCampaignGroupHasteCandidate(CampaignGroupHasteTask &, int tick,
                                                       const CampaignGroupHasteCandidateServices &);
void saveCampaignGroupHasteWinner(CampaignGroupHasteTask &, const CampaignGroupHastePopulation &);
int installCampaignGroupHasteLifetime(CampaignGroupHasteTask &, const CampaignCureLifetimeServices &);
bool executeCampaignGroupHasteTask(CampaignGroupHasteTask &, const CampaignGroupHasteExecutionServices &);

} // namespace mnm::reconstruction::combat
