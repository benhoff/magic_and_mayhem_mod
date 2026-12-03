#pragma once

#include "owner_campaign_candidates.hpp"
#include "owner_campaign_wizard.hpp"

namespace mnm::reconstruction::combat {

struct CampaignKind11Task {
  static constexpr unsigned kind = 11;
  unsigned owner = 0;
  CampaignTaskId source = 0;
  CampaignTaskPreparation prepared;
  CampaignCellCandidate candidate, winner;
  CampaignTaskId featureRegistration = 0;
  int attempts = 0;
  std::vector<CampaignTaskId> members;
  std::size_t member = 0;
  SearchState route;
  int region = -1, grant = 0, travel = 0, danger = 0, destinationRisk = 0;
  float influence = 0;
  bool resetRoute = true, suspended = false;
};

struct CampaignKind11PreparationServices {
  CampaignTaskPreparationServices common;
};

struct CampaignKind11Sight {
  int lineHeight = 0;
  std::uint32_t lineWidth = 0;
};

struct CampaignKind11CandidateServices {
  CampaignCandidateServices common;
  std::function<unsigned()> regionCount;
  std::function<Cell(int region)> regionPosition;
  std::function<CampaignKind11Sight(CampaignTaskId)> sight;
  std::function<bool(Cell start, Cell end, std::uint32_t width)> visible;
  // The caller supplies region admission and the stock movement payload produced for each edge.
  std::function<std::vector<Candidate>(CampaignTaskId, int region, const MovementPayload &)> expand;
  std::function<int(const CampaignWizardBudget &)> remaining;
  std::function<int(CampaignTaskId source)> memberCount;
};

struct CampaignKind11ExecutionServices {
  CampaignTaskExecutionServices common;
  std::function<std::optional<CampaignTaskId>(CampaignTaskId, unsigned mode)> currentTask;
  std::function<unsigned(CampaignTaskId)> kindOfTask;
  std::function<int(CampaignTaskId)> motionParameter;
  std::function<void(CampaignTaskId, int motionParameter)> stop;
  std::function<WizardPostMove(CampaignTaskId)> order;
  std::function<CampaignKind11Sight(CampaignTaskId)> sight;
  std::function<bool(Cell start, Cell end, std::uint32_t width)> visible;
  std::function<bool(CampaignTaskId)> movementSuppressed;
  std::function<bool(CampaignTaskId source)> groupMovementParameter;
  std::function<void(CampaignTaskId, Cell, int motionParameter, bool groupParameter, bool)> move;
};

void prepareCampaignKind11Task(CampaignKind11Task &, const CampaignTaskSource &, int tick,
                                const CampaignKind11PreparationServices &);
std::optional<float> nextCampaignKind11Candidate(CampaignKind11Task &, int tick, CampaignWizardBudget &,
    RandomState &, const CampaignKind11CandidateServices &);
void saveCampaignKind11Winner(CampaignKind11Task &);
int installCampaignKind11Lifetime(CampaignKind11Task &, const CampaignFeatureRegistration &);
bool executeCampaignKind11Task(const CampaignKind11Task &, int &budget, const CampaignKind11ExecutionServices &);

} // namespace mnm::reconstruction::combat
