#pragma once

#include "owner_campaign_tasks.hpp"
#include "owner_planner_features.hpp"
#include "regional_navigation.hpp"
#include "../combat/melee.hpp"

namespace mnm::reconstruction::combat {

struct CampaignCandidateActor {
  unsigned owner = 0, kind = 0, effectFlags = 0;
  Cell position;
  int region = -1, health = 0, maximumHealth = 0;
  bool busy = false, stationed = false, freeWizard = false;
};

struct CampaignCandidateLeaf {
  CampaignTaskId source = 0, actor = 0;
};

struct CampaignCandidateEffect {
  CampaignTaskId id = 0;
  unsigned kind = 0;
  bool active = false;
  Cell position;
  int region = -1;
};

struct CampaignCandidateClaim {
  unsigned kind = 0;
  CampaignTaskId target = 0;
};

struct CampaignCandidatePath {
  bool reached = false;
  int unspent = 0, cost = 0, danger = 0;
  // Regions in engine path-record order, goal or closest back to start.
  std::vector<int> regions;
};

struct CampaignCandidateProbe {
  RegionalSearchState search;
  int remaining = 0;
  bool started = false;
};

struct CampaignEffectScan {
  std::vector<CampaignCandidateLeaf> leaves;
  std::size_t index = 0;
  std::optional<CampaignCandidateEffect> target;
  CampaignCandidateProbe probe;
  bool emitted = false;
};

struct CampaignCellScan {
  std::vector<CampaignTaskId> members;
  std::size_t index = 0;
  int region = -1;
  Cell position;
  int travel = 0, danger = 0, startingRisk = 0, maximumRisk = 0;
  float influence = 0;
  bool active = false;
  CampaignCandidateProbe probe;
};

struct CampaignCandidateServices {
  Extent dimensions;
  std::function<std::vector<CampaignTaskId>(CampaignTaskId)> members;
  // A missing cursor requests an independent source traversal.
  std::function<std::vector<CampaignCandidateLeaf>(
      CampaignTaskId, std::optional<CampaignTaskId>)> leaves;
  std::function<std::vector<CampaignTaskId>()> actorPool;
  std::function<std::vector<CampaignCandidateEffect>()> effectPool;
  std::function<CampaignCandidateActor(CampaignTaskId)> actor;
  std::function<std::optional<CampaignCandidateClaim>(CampaignTaskId)> claim;
  std::function<int(Cell, Cell)> distanceSquared;
  // The portable evaluator owns grant/refund and search continuation. The
  // graph service supplies the original regional query and path metrics.
  std::function<CampaignCandidatePath(CampaignTaskId actor, int start, int goal,
      bool wizard, int expansions, bool reset, RegionalSearchState &)> search;
  std::function<int(CampaignTaskId actor, int rawCost)> travel;
  std::function<int(CampaignTaskId actor, int region)> risk;
  std::function<float(CampaignTaskId actor, int region)> influence;
  std::function<bool(int region)> destinationBlocked;
  std::function<std::array<int, 67>(CampaignTaskId source, CampaignTaskId context,
      int duration, const std::array<unsigned, 67> &ids)> features;
  // The shared model and owner weighting are lower services.
  std::function<float(unsigned kind, unsigned owner,
      const std::vector<std::int32_t> &features, float influence)> score;
};

struct CampaignCellCandidateServices {
  std::function<Cell(CampaignTaskId)> cellPosition;
  std::function<int(CampaignTaskId)> cellRegion;
  std::function<bool(unsigned owner, CampaignTaskId cell)> cellLost;
  std::function<bool(unsigned owner, int region)> needsSpell;
  std::function<bool(int region)> restrictedSpells;
  std::function<std::optional<int>(CampaignTaskId sourceLeaf, unsigned spell)> spellWait;
  std::function<std::vector<CampaignTaskId>(CampaignTaskId)> observations;
  std::function<Cell(CampaignTaskId)> observationPosition;
  std::function<int(CampaignTaskId)> radiusSquared;
};

// A null result leaves budget and scan state available to the selector for
// continuation on exhaustion of the current slice.
std::optional<float> nextCampaignEffectCandidate(
    CampaignEffectTask &, CampaignEffectScan &, int tick, int &budget,
    RandomState &, const CampaignCandidateServices &);
std::optional<float> nextCampaignItemCandidate(
    CampaignEffectTask &, CampaignEffectScan &, int tick, int &budget,
    RandomState &, const CampaignCandidateServices &);
std::optional<float> nextCampaignCellCandidate(
    CampaignCellTask &, CampaignCellScan &, int tick, int &budget, RandomState &,
    const CampaignCandidateServices &, const CampaignCellCandidateServices &);

} // namespace mnm::reconstruction::combat
