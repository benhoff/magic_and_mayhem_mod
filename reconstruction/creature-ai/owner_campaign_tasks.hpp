#pragma once

#include "../combat/autonomy.hpp"
#include <optional>

namespace mnm::reconstruction::combat {

// Pool identities and iterator tokens are values supplied by the caller.
using CampaignTaskId = std::uint32_t;

struct CampaignTaskSource {
  CampaignTaskId id = 0;
  unsigned brain = 0;
  bool hasParent = false, summonRestricted = false;
  std::optional<CampaignTaskId> actor;
};

struct CampaignTaskPreparation {
  bool eligible = false, fresh = false, hasWizard = false;
  int deadline = 0;
  CampaignTaskId cursor = 0, context = 0;
};

struct CampaignTaskPreparationServices {
  std::function<int(unsigned kind, unsigned owner)> weight;
  std::function<bool(CampaignTaskId)> allAssigned, offSpecialCells,
      singletonWizardReady, allReady, hasWizard;
  std::function<std::optional<CampaignTaskId>(unsigned owner)> commander;
  std::function<bool(CampaignTaskId)> distressed;
  std::function<CampaignTaskId(CampaignTaskId)> beginActors, prefixContext;
  std::function<int(int tick, unsigned kind, CampaignTaskId)> deadline;
};

struct CampaignCellCandidate {
  CampaignTaskId cell = 0;
  Cell position;
  int risk = 0, duration = 0;
  std::vector<std::int32_t> features;
};

struct CampaignEffectCandidate {
  CampaignTaskId source = 0, effect = 0;
  int risk = 0, duration = 0;
  std::vector<std::int32_t> features;
};

struct CampaignCellTask {
  unsigned owner = 0;
  CampaignTaskId source = 0;
  CampaignTaskPreparation prepared;
  std::vector<CampaignTaskId> cellOrder;
  int cellIndex = -1;
  CampaignTaskId observations = 0;
  CampaignCellCandidate candidate, winner;
  CampaignTaskId featureRegistration = 0;
};

struct CampaignEffectTask {
  unsigned owner = 0;
  CampaignTaskId source = 0;
  CampaignTaskPreparation prepared;
  CampaignEffectCandidate candidate, winner;
  CampaignTaskId featureRegistration = 0;
};

struct CampaignCellPreparationServices {
  std::function<Cell(CampaignTaskId)> sourceCenter, cellPosition;
  std::function<int(Cell, Cell)> distanceSquared;
  std::function<unsigned()> cellCount;
  std::function<CampaignTaskId(unsigned owner, int tick, bool force)> observations;
  std::function<CampaignTaskId()> newContext;
};

void prepareCampaignCellTask(CampaignCellTask &, const CampaignTaskSource &, int tick,
                             const CampaignTaskPreparationServices &,
                             const CampaignCellPreparationServices &);
void prepareCampaignItemTask(CampaignEffectTask &, const CampaignTaskSource &, int tick,
                             const CampaignTaskPreparationServices &);
void prepareCampaignEffectTask(CampaignEffectTask &, const CampaignTaskSource &, int tick,
                               const CampaignTaskPreparationServices &);
void saveCampaignCellWinner(CampaignCellTask &);
void saveCampaignItemWinner(CampaignEffectTask &);
void saveCampaignEffectWinner(CampaignEffectTask &);
using CampaignFeatureRegistration =
    std::function<CampaignTaskId(unsigned, const std::vector<std::int32_t> &)>;
int installCampaignCellLifetime(CampaignCellTask &, const CampaignFeatureRegistration &);
int installCampaignItemLifetime(CampaignEffectTask &, const CampaignFeatureRegistration &);
int installCampaignEffectLifetime(CampaignEffectTask &, const CampaignFeatureRegistration &);

struct CampaignSummonCaster {
  unsigned owner = 0;
  int occupied = 0, capacity = 0, successes = 0, attempts = 0;
  CampaignTaskId source = 0;
  std::vector<unsigned> spells;
};

struct CampaignSummonChoice {
  unsigned spell;
  int wait;
};

struct CampaignSummonTask {
  std::optional<CampaignTaskId> caster;
  std::vector<CampaignSummonChoice> choices;
  std::size_t cursor = 0;
  CampaignTaskId friendly = 0, hostile = 0, context = 0;
  float populationScore = 0;
  int deadline = 0;
  std::optional<CampaignSummonChoice> candidate, winner;
  std::array<std::uint32_t, 5> savedOrder{};
  bool issued = false;
};

struct CampaignSummonFeature {
  double weight;
  int feature;
};

struct CampaignSummonPreparationServices {
  std::function<const CampaignSummonCaster &(CampaignTaskId)> caster;
  std::function<int(CampaignTaskId, unsigned spell, unsigned count)> wait;
  std::function<CampaignTaskId(unsigned)> friendly, hostile;
  std::function<CampaignTaskId(CampaignTaskId)> prefixContext;
  std::function<float(CampaignTaskId friendly, CampaignTaskId hostile,
                      const std::array<CampaignSummonFeature, 6> &)> populationScore;
  std::function<int(int tick, unsigned kind, CampaignTaskId)> deadline;
};

void prepareCampaignSummonTask(CampaignSummonTask &, const CampaignTaskSource &, int tick,
                               const CampaignSummonPreparationServices &);

struct CampaignTaskActor {
  unsigned kind = 0, owner = 0;
  Cell position, queued;
  int priority = 0, power = 0, size = 1;
  bool busyWithAction = false, movementLocked = false, ranged = false,
       airborneAction = false, secondaryRole = false;
};

struct CampaignTaskEffect {
  bool active = false;
  Cell position;
};

struct CampaignTaskExecutionServices {
  Extent dimensions;
  std::function<std::vector<CampaignTaskId>(CampaignTaskId)> actors;
  std::function<CampaignTaskActor(CampaignTaskId)> actor;
  std::function<std::optional<unsigned>(CampaignTaskId)> otherTaskKind;
  std::function<bool(CampaignTaskId)> busy, stationary, retreat;
  std::function<bool(CampaignTaskId, int)> riskRejected;
  std::function<std::optional<CampaignTaskId>(unsigned)> commander;
  std::function<bool(CampaignTaskId)> distressed;
  std::function<bool(CampaignTaskId)> movementAdjustment;
  std::function<int(Cell, Cell)> distanceSquared;
  std::function<void(CampaignTaskId, bool)> stop;
  std::function<void(CampaignTaskId, Cell, bool)> move;
};

struct CampaignCellExecutionServices {
  std::function<bool(unsigned owner, CampaignTaskId cell)> cellLost;
  std::function<bool(CampaignTaskId)> hasWizard, allReady;
  std::function<CampaignTaskId(unsigned owner, int tick, bool force)> observations;
  std::function<std::vector<CampaignTaskId>(CampaignTaskId)> observationsInOrder;
  std::function<Cell(CampaignTaskId)> observationPosition;
  std::function<void(CampaignTaskId)> refreshObservation, releaseObservations;
  std::function<bool(CampaignTaskId)> observationHasMembers;
  std::function<std::vector<CampaignTaskId>(CampaignTaskId)> sourceLeaves;
  std::function<int(CampaignTaskId)> leafCount, availableRangedActions;
  std::function<std::optional<CampaignTaskId>(CampaignTaskId)> relatedActor;
  std::function<Cell(CampaignTaskId, Cell, bool)> adjustStand;
  std::function<void(CampaignTaskId, CampaignTaskId)> follow;
};

bool executeCampaignItemTask(const CampaignEffectTask &, int &budget,
                             const CampaignTaskExecutionServices &,
                             const std::function<CampaignTaskEffect(CampaignTaskId)> &);
bool executeCampaignEffectTask(const CampaignEffectTask &, int &budget,
                               const CampaignTaskExecutionServices &,
                               const std::function<CampaignTaskEffect(CampaignTaskId)> &);
bool executeCampaignCellTask(const CampaignCellTask &, int tick, int &budget,
                             const CampaignTaskExecutionServices &,
                             const CampaignCellExecutionServices &);

} // namespace mnm::reconstruction::combat
