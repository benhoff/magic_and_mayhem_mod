#pragma once

#include "owner_campaign_candidates.hpp"

#include <set>
#include <utility>

namespace mnm::reconstruction::combat {

struct CampaignDefenceCandidate {
  int risk = 0, duration = 0;
  std::vector<std::int32_t> features;
};

struct CampaignRetreatCandidate : CampaignDefenceCandidate {
  Cell destination;
};

struct CampaignRetreatTask {
  unsigned owner = 0;
  CampaignTaskId source = 0;
  CampaignTaskPreparation prepared;
  CampaignRetreatCandidate candidate, winner;
  CampaignTaskId featureRegistration = 0;
};

struct CampaignGuardTask {
  unsigned owner = 0;
  CampaignTaskId source = 0;
  CampaignTaskPreparation prepared;
  CampaignTaskId commander = 0, observations = 0;
  bool allowWizardGroup = false, installed = false;
  CampaignDefenceCandidate candidate, winner;
  CampaignTaskId featureRegistration = 0;
};

struct CampaignRetreatPreparationServices {
  std::function<bool(unsigned owner)> otherEligibleOwner;
  std::function<std::pair<int, int>(CampaignTaskId commander)> outcomes;
  std::function<std::vector<CampaignTaskId>(CampaignTaskId source)> members;
  std::function<int(CampaignTaskId actor)> danger;
};

struct CampaignGuardPreparationServices {
  std::function<bool(CampaignTaskId source)> singletonWizard;
  std::function<int(CampaignTaskId commander)> region;
  std::function<std::vector<CampaignTaskId>(CampaignTaskId source)> members;
  std::function<std::vector<CampaignTaskId>()> actorPool;
  std::function<unsigned(CampaignTaskId actor)> owner;
  std::function<std::optional<unsigned>(CampaignTaskId actor)> activeTaskKind;
  std::function<CampaignTaskId(unsigned owner, int tick, bool force)> observations;
  std::function<CampaignTaskId()> newContext;
};

struct CampaignDefenceScan {
  std::vector<CampaignTaskId> members;
  std::size_t member = 0;
  CampaignCandidateProbe probe;
  int travel = 0, danger = 0, startRisk = 0, maxRisk = 0;
  float influence = 0;
  bool emitted = false;
};

struct CampaignRetreatScan {
  CampaignDefenceScan group;
  // The three ordered connection slots survive a count-budget yield.
  std::array<unsigned, 3> slots{};
  std::set<int> regions;
  std::optional<int> destination;
  Cell point;
};

struct CampaignRetreatCandidateServices {
  std::function<CreatureMovementParameters(CampaignTaskId)> movement;
  std::function<const NavigationRegion &(int)> region;
  std::function<bool(unsigned owner, int region)> blocked;
  std::function<int(CampaignTaskId actor, int region)> rankRisk;
};

struct CampaignGuardObservations {
  std::function<std::vector<CampaignTaskId>(CampaignTaskId root)> entries;
  std::function<Cell(CampaignTaskId)> position;
  std::function<int(CampaignTaskId)> radiusSquared;
};

struct CampaignGuardExecutionServices {
  std::function<bool(CampaignTaskId source)> hasWizard;
  std::function<bool(CampaignTaskId commander)> guardable;
  std::function<int(CampaignTaskId source)> count;
  std::function<CampaignTaskId(unsigned owner, int tick, bool force)> observations;
  CampaignGuardObservations observation;
  std::function<void(CampaignTaskId, unsigned owner, int tick)> refresh;
  std::function<bool(CampaignTaskId)> hasTargets;
  std::function<void(CampaignTaskId root)> release;
  std::function<std::vector<CampaignTaskId>(CampaignTaskId source)> leaves;
  std::function<int(CampaignTaskId)> availableRangedActions;
  std::function<std::optional<CampaignTaskId>(CampaignTaskId)> relatedActor;
  std::function<void(CampaignTaskId actor, CampaignTaskId target)> follow;
  std::function<std::optional<Cell>(CampaignTaskId actor)> moveOrder;
  std::function<void(CampaignTaskId actor, Cell destination)> move;
};

void prepareCampaignRetreatTask(CampaignRetreatTask &, const CampaignTaskSource &, int tick,
    const CampaignTaskPreparationServices &, const CampaignRetreatPreparationServices &);
void prepareCampaignGuardTask(CampaignGuardTask &, const CampaignTaskSource &, int tick,
    const CampaignTaskPreparationServices &, const CampaignGuardPreparationServices &);

// Supply the regional query appropriate to the retreat or commander guard
// probe through the existing campaign graph and feature services. The shared
// search flag is true for retreat and false for commander guard.
std::optional<float> nextCampaignRetreatCandidate(CampaignRetreatTask &, CampaignRetreatScan &,
    int tick, int &budget, RandomState &, const CampaignCandidateServices &,
    const CampaignRetreatCandidateServices &);
std::optional<float> nextCampaignGuardCandidate(CampaignGuardTask &, CampaignDefenceScan &,
    int &budget, RandomState &, const CampaignCandidateServices &, const CampaignGuardObservations &);

void saveCampaignRetreatWinner(CampaignRetreatTask &);
void saveCampaignGuardWinner(CampaignGuardTask &);
int installCampaignRetreatLifetime(CampaignRetreatTask &, const CampaignFeatureRegistration &);
int installCampaignGuardLifetime(CampaignGuardTask &, const CampaignFeatureRegistration &);

bool executeCampaignRetreatTask(const CampaignRetreatTask &, int &budget,
    const CampaignTaskExecutionServices &, const std::function<bool(CampaignTaskId)> &hasWizard);
bool executeCampaignGuardTask(const CampaignGuardTask &, int tick, int &budget,
    const CampaignTaskExecutionServices &, const CampaignGuardExecutionServices &);

} // namespace mnm::reconstruction::combat
