#pragma once

#include "owner_campaign_area.hpp"

#include <array>
#include <vector>

namespace mnm::reconstruction::combat {

struct CampaignSpyingEyeEvaluator {
  static constexpr unsigned kind = 16, spell = 22;
  CampaignWizardScan scan;
  CampaignTaskId opponentContext = 0, owned = 0;
  int startColumn = 0, endColumn = 0, column = 0, limit = 0, phase = 0, probes = 0;
  bool startScan = false, issued = false;
  std::optional<CampaignAreaPlan> candidate, winner;
  WizardPostMove previousOrder;
};

struct CampaignRaiseDeadPlan {
  CampaignAreaPlan area;
  std::optional<CampaignTaskId> corpse;
};

struct CampaignRaiseDeadEvaluator {
  static constexpr unsigned kind = 26, spell = 52;
  CampaignWizardScan scan;
  CampaignTaskId owned = 0, opponentContext = 0, casterContext = 0;
  float populationScore = 0;
  std::vector<CampaignTaskId> corpses;
  unsigned site = 0;
  int standGrant = 0;
  bool startScan = false, resetStandSearch = false, issued = false;
  std::optional<CampaignRaiseDeadPlan> candidate, winner;
  WizardPostMove previousOrder;
};

struct CampaignCreatureCapacity {
  int used = 0, limit = 0;
};

struct CampaignScoutRaisePreparationServices {
  CampaignWizardPreparationServices wizard;
  std::function<CampaignCreatureCapacity(CampaignTaskId caster)> capacity;
  std::function<CampaignTaskId(unsigned owner)> owned;
};

struct CampaignSpyingEyeActor {
  Cell position;
  unsigned profile = 0;
  int lineHeight = 0;
  std::uint32_t lineWidth = 0;
};

struct CampaignSpyingEyeVisibilityServices {
  std::function<CampaignSpyingEyeActor(CampaignTaskId)> actor;
  std::function<CampaignTaskId(CampaignTaskId list)> begin;
  std::function<std::optional<CampaignTaskId>(CampaignTaskId list, CampaignTaskId &)> next;
  std::function<bool(Cell start, Cell end, std::uint32_t fineWidth)> visible;
};

struct CampaignSpyingEyePreparationServices {
  CampaignScoutRaisePreparationServices common;
  CampaignSpyingEyeVisibilityServices visibility;
  std::uint32_t range = 0;
  std::function<int(int x)> columnAt;
};

struct CampaignSpyingEyeColumn {
  Cell position;
  bool checkAbove = false;
  std::array<bool, 18> restricted{};
};

struct CampaignSpyingEyeCandidateServices {
  Extent dimensions;
  CampaignSpyingEyeVisibilityServices visibility;
  std::uint32_t range = 0, eyeWidth = 0;
  int eyeHeight = 0, columnCount = 0, sampleCount = 0;
  std::function<CampaignSpyingEyeColumn(int column)> column;
  std::function<bool(Cell)> solid;
  std::function<bool(Cell)> placementAdmitted;
  // Supply the sample cell with the ground elevation returned by the World.
  std::function<Cell(int index)> sightSample;
  std::function<bool(CampaignTaskId caster, Cell from, Cell aim)> canCast;
  std::function<int(const CampaignWizardBudget &)> remaining;
  std::function<void(CampaignWizardFeatureSubject, CampaignWizardFeatureSubject,
                     std::initializer_list<CampaignStatusFeature>, CampaignWizardScore &)> features;
  std::function<float(CampaignTaskId caster, unsigned spell, unsigned count, CampaignWizardScore)> finalScore;
};

struct CampaignRaiseDeadPreparationServices {
  CampaignScoutRaisePreparationServices common;
  std::uint32_t range = 0;
  std::function<bool()> corpsesPresent;
  // The provider can admit preparation using the stock regional terrain query.
  std::function<bool(Cell from, std::uint32_t range)> terrainAvailable;
  std::function<std::vector<CampaignTaskId>()> observeCorpses;
  std::function<CampaignTaskId(CampaignTaskId caster)> casterContext;
  std::function<void(CampaignWizardFeatureSubject, CampaignWizardFeatureSubject,
                     std::initializer_list<CampaignStatusFeature>, CampaignWizardScore &)> features;
};

struct CampaignRaiseDeadCorpse {
  Cell position;
  bool active = false;
  int health = 0;
  unsigned profile = 0;
  std::array<bool, 8> hostileTo{};
};

struct CampaignRaiseDeadCandidateServices {
  Extent dimensions;
  std::uint32_t range = 0;
  std::function<CampaignWizardActor(CampaignTaskId)> actor;
  std::function<CampaignRaiseDeadCorpse(CampaignTaskId)> corpse;
  std::function<bool(CampaignTaskId corpse)> corpsePlacementAdmitted;
  // A missing record ends the stock terrain table traversal.
  std::function<std::optional<Cell>(unsigned index)> site;
  std::function<bool(Cell)> terrainAdmitted;
  std::function<std::optional<CampaignSphereStand>(CampaignTaskId caster, Cell from,
      CampaignTaskId corpse, CampaignWizardBudget &, int &grant, bool &reset)> findCorpseStand;
  std::function<std::optional<CampaignSphereStand>(CampaignTaskId caster, Cell from,
      Cell target, CampaignWizardBudget &, int &grant, bool &reset)> findTerrainStand;
  std::function<int(const CampaignWizardBudget &)> remaining;
  std::function<std::uint32_t()> randomWord;
  std::function<float(CampaignTaskId caster, unsigned profile, CampaignTaskId owned,
                      CampaignTaskId opponents, CampaignTaskId context, float populationScore)> baseline;
  std::function<float(CampaignTaskId caster, unsigned spell, unsigned count, CampaignWizardScore)> finalScore;
};

struct CampaignRaiseDeadExecutionServices {
  CampaignAreaExecutionServices common;
  std::function<CampaignRaiseDeadCorpse(CampaignTaskId)> corpse;
  std::function<bool(CampaignTaskId corpse)> corpsePlacementAdmitted;
  std::function<bool(CampaignTaskId caster, Cell from, CampaignTaskId corpse)> canCastAtCorpse;
  std::function<void(CampaignTaskId caster, CampaignTaskId corpse)> castAtCorpse;
};

void prepareCampaignSpyingEyeTask(CampaignSpyingEyeEvaluator &, const CampaignTaskSource &, int tick,
                                  const CampaignSpyingEyePreparationServices &);
std::optional<float> nextCampaignSpyingEyeCandidate(CampaignSpyingEyeEvaluator &, int tick,
    CampaignWizardBudget &, const CampaignSpyingEyeCandidateServices &);
void saveCampaignSpyingEyeWinner(CampaignSpyingEyeEvaluator &);
int installCampaignSpyingEyeLifetime(CampaignSpyingEyeEvaluator &, const CampaignSphereLifetimeServices &);
bool executeCampaignSpyingEyeTask(CampaignSpyingEyeEvaluator &, const CampaignAreaExecutionServices &);

void prepareCampaignRaiseDeadTask(CampaignRaiseDeadEvaluator &, const CampaignTaskSource &, int tick,
                                   const CampaignRaiseDeadPreparationServices &);
std::optional<float> nextCampaignRaiseDeadCandidate(CampaignRaiseDeadEvaluator &, int tick,
    CampaignWizardBudget &, const CampaignRaiseDeadCandidateServices &);
void saveCampaignRaiseDeadWinner(CampaignRaiseDeadEvaluator &);
int installCampaignRaiseDeadLifetime(CampaignRaiseDeadEvaluator &, const CampaignSphereLifetimeServices &);
bool executeCampaignRaiseDeadTask(CampaignRaiseDeadEvaluator &, const CampaignRaiseDeadExecutionServices &);

} // namespace mnm::reconstruction::combat
