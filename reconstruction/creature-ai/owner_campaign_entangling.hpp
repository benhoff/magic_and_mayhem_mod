#pragma once

#include "owner_campaign_area.hpp"
#include "../pathfinding/route_search.hpp"

namespace mnm::reconstruction::combat {

enum class CampaignEntanglingSpell : unsigned { gooeyBlob = 33, tangleVine = 35 };
enum class CampaignEntanglingPhase { nearestActor, approach, safety, stand, groupCenter, centerSafety, centerStand, done };

struct CampaignEntanglingEvaluator {
  explicit CampaignEntanglingEvaluator(CampaignEntanglingSpell);
  const CampaignEntanglingSpell spell;
  CampaignWizardScan scan;
  CampaignTaskId context = 0, nearest = 0;
  std::optional<CampaignTaskId> group;
  CampaignEntanglingPhase phase = CampaignEntanglingPhase::nearestActor;
  SearchState route;
  int radius = 0, grant = 0;
  Cell aim{};
  std::optional<CampaignAreaPlan> candidate, winner;
  WizardPostMove previousOrder;
  bool startScan = false, resetSearch = false, issued = false;
};

struct CampaignEntanglingPreparationServices {
  CampaignWizardPreparationServices common;
  std::uint32_t blobExtent = 0, blobScale = 1, vineExtent = 0;
  std::function<bool(CampaignTaskId caster)> pressured;
  std::function<CampaignTaskId(unsigned owner, int tick)> groups;
};

struct CampaignEntanglingCandidateServices {
  Extent dimensions;
  std::function<CampaignWizardActor(CampaignTaskId)> actor;
  std::function<bool(CampaignTaskId)> blobExcluded;
  std::function<CampaignTaskId(CampaignTaskId)> begin;
  std::function<std::optional<CampaignTaskId>(CampaignTaskId, CampaignTaskId &)> nextActor, nextGroup;
  std::function<Cell(CampaignTaskId group)> groupCenter;
  std::function<CampaignTaskId(CampaignTaskId caster)> casterContext;
  std::function<int(const CampaignWizardBudget &)> remaining;
  std::function<NodeId(Cell)> nodeAt;
  std::function<Cell(NodeId)> cellAt;
  std::function<std::vector<Candidate>(CampaignTaskId target, NodeId, const MovementPayload &)> expand;
  // Closest reached cell first, observed actor's cell last.
  std::function<std::optional<std::pair<Cell, int>>(CampaignTaskId target, Cell caster,
      const std::vector<Cell> &approach, int halfRadius)> aimOnApproach;
  std::function<int(unsigned owner, Cell aim, int radius)> nearbyAllies;
  std::function<bool(CampaignTaskId caster, Cell aim, int radius)> casterInEffect;
  std::function<std::vector<Cell>(unsigned subtype)> activeEffects;
  // A tile supplies an actor only when its occupancy flags admit actor targeting.
  std::function<std::optional<CampaignTaskId>(Cell)> blobOccupant;
  std::function<std::optional<CampaignSphereStand>(CampaignTaskId caster, unsigned spell, Cell from,
      Cell aim, CampaignWizardBudget &, int &grant, bool &reset)> findStand;
  std::function<std::optional<CampaignSphereStand>(CampaignTaskId caster, Cell from, CampaignTaskId victim,
      CampaignWizardBudget &, int &grant, bool &reset)> findActorStand;
  std::function<void(CampaignWizardFeatureSubject, CampaignWizardFeatureSubject,
                     std::initializer_list<CampaignStatusFeature>, CampaignWizardScore &)> features;
  std::function<float(CampaignTaskId caster, unsigned spell, unsigned count, CampaignWizardScore)> finalScore;
};

struct CampaignEntanglingExecutionServices {
  CampaignAreaExecutionServices common;
  std::function<bool(CampaignTaskId caster)> pressured;
  std::function<std::optional<CampaignTaskId>(Cell)> blobOccupant;
  std::function<bool(CampaignTaskId caster, Cell from, CampaignTaskId victim)> canCastAtActor;
  std::function<void(CampaignTaskId caster, CampaignTaskId victim)> castAtActor;
};

void prepareCampaignEntanglingTask(CampaignEntanglingEvaluator &, const CampaignTaskSource &, int tick,
                                   const CampaignEntanglingPreparationServices &);
std::optional<float> nextCampaignEntanglingCandidate(CampaignEntanglingEvaluator &, int tick,
    CampaignWizardBudget &, const CampaignEntanglingCandidateServices &);
void saveCampaignEntanglingWinner(CampaignEntanglingEvaluator &);
int installCampaignEntanglingLifetime(CampaignEntanglingEvaluator &, const CampaignSphereLifetimeServices &);
bool executeCampaignEntanglingTask(CampaignEntanglingEvaluator &, const CampaignEntanglingExecutionServices &);

} // namespace mnm::reconstruction::combat
