#pragma once

#include "owner_campaign_area.hpp"

#include <array>

namespace mnm::reconstruction::combat {

enum class CampaignTerrainSpell : unsigned { bury = 38, disenchant = 43 };

struct CampaignTerrainEvaluator {
  explicit CampaignTerrainEvaluator(CampaignTerrainSpell);
  const CampaignTerrainSpell spell;
  CampaignWizardScan scan;
  CampaignTaskId opponents = 0, filteredOpponents = 0;
  std::optional<CampaignTaskId> observation;
  std::optional<CampaignAreaPlan> candidate, winner;
  WizardPostMove previousOrder;
  int standGrant = 0;
  bool advance = false, resetStandSearch = false, issued = false;
};

struct CampaignTerrainPreparationServices {
  CampaignWizardPreparationServices common;
  std::uint32_t range = 0;
  std::function<CampaignTaskId(unsigned owner, unsigned spell, Cell, std::uint32_t range)> nearbyOpponents;
  std::function<CampaignTaskId(unsigned owner)> opponentContext;
  std::function<CampaignTaskId(CampaignTaskId)> filterActors;
};

struct CampaignTerrainActor {
  CampaignWizardActor wizard;
  std::uint32_t coarseHeight = 0, resistance = 0;
  bool removedByDisenchant = false;
  // Status flags follow the original four positive and five negative score inputs.
  std::array<bool, 4> positiveStatus{};
  std::array<bool, 5> negativeStatus{};
};

struct CampaignTerrainPredictionServices {
  // The two scratch records are fresh on each eligible candidate visit.
  std::function<void()> reset;
  std::function<void(Cell aim, std::uint32_t power, std::uint32_t falloff)> beginEffect;
  // The line stepper and attenuation operate in the effect grid, centered at (9, 9, 9).
  std::function<void(Cell from, Cell goal)> beginRay;
  std::function<Cell(Cell current)> stepRay;
  std::function<int(Cell from, Cell to, int power)> attenuate;
};

struct CampaignDisenchantScoreServices {
  std::array<std::uint32_t, 4> positiveValue{};
  std::array<std::uint32_t, 5> negativeValue{};
  std::array<std::uint32_t, 3> protectionValue{};
  std::function<unsigned(CampaignTaskId)> protectionMode;
  std::function<std::uint32_t()> counter;
};

struct CampaignTerrainCandidateServices {
  Extent dimensions;
  std::uint32_t range = 0, power = 0, falloff = 1;
  std::function<CampaignTerrainActor(CampaignTaskId)> actor;
  std::function<CampaignAreaTile(Cell)> tile;
  std::function<CampaignTaskId(CampaignTaskId list)> begin;
  std::function<std::optional<CampaignTaskId>(CampaignTaskId list, CampaignTaskId &cursor)> next;
  std::function<int(CampaignTaskId list)> count;
  // The stand search provider retains its lower frontier between visits.
  std::function<std::optional<CampaignSphereStand>(CampaignTaskId caster, unsigned spell, Cell from,
      Cell aim, CampaignWizardBudget &, int &grant, bool &reset)> findStand;
  std::function<int(const CampaignWizardBudget &)> remaining;
  std::function<CampaignTaskId(unsigned owner, unsigned spell, Cell aim, std::uint32_t radius)>
      affectedOpponents, affectedAllies;
  std::function<CampaignTaskId(CampaignTaskId caster)> casterContext;
  std::function<void(int feature, int measurement, float weight, CampaignWizardScore &)> addMetric;
  std::function<void(CampaignWizardFeatureSubject, CampaignWizardFeatureSubject,
                     std::initializer_list<CampaignStatusFeature>, CampaignWizardScore &)> features;
  std::function<float(CampaignTaskId caster, unsigned spell, unsigned count, CampaignWizardScore)> finalScore;
  CampaignTerrainPredictionServices prediction;
  CampaignDisenchantScoreServices disenchant;
};

struct CampaignTerrainExecutionServices {
  CampaignAreaExecutionServices common;
  std::function<void()> resetDisenchantCounter;
};

void prepareCampaignTerrainTask(CampaignTerrainEvaluator &, const CampaignTaskSource &, int tick,
                                const CampaignTerrainPreparationServices &);
std::optional<float> nextCampaignTerrainCandidate(CampaignTerrainEvaluator &, int tick,
    CampaignWizardBudget &, const CampaignTerrainCandidateServices &);
void saveCampaignTerrainWinner(CampaignTerrainEvaluator &);
int installCampaignTerrainLifetime(CampaignTerrainEvaluator &, const CampaignSphereLifetimeServices &);
bool executeCampaignTerrainTask(CampaignTerrainEvaluator &, const CampaignTerrainExecutionServices &);

} // namespace mnm::reconstruction::combat
