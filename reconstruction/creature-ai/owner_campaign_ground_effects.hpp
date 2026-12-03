#pragma once

#include "owner_campaign_area.hpp"

namespace mnm::reconstruction::combat {

enum class CampaignGroundEffectSpell : unsigned { sloth = 68, tornado = 75 };

struct CampaignGroundEffectEvaluator {
  explicit CampaignGroundEffectEvaluator(CampaignGroundEffectSpell);
  const CampaignGroundEffectSpell spell;
  CampaignWizardScan scan;
  CampaignTaskId filteredContext = 0, nearbyAllies = 0;
  std::optional<CampaignTaskId> observation;
  std::optional<CampaignAreaPlan> candidate, winner;
  WizardPostMove previousOrder;
  int standGrant = 0;
  bool advance = false, resetStandSearch = false, issued = false;
};

using CampaignGroundEffectArea = std::function<CampaignTaskId(unsigned owner, Cell, std::uint32_t radius)>;

struct CampaignGroundEffectPreparationServices {
  CampaignWizardPreparationServices common;
  std::uint32_t castRange = 0;
  CampaignGroundEffectArea nearbyOpponents, nearbyAllies;
  std::function<CampaignTaskId(CampaignTaskId caster)> casterContext;
  std::function<CampaignTaskId(CampaignTaskId)> filterActors;
};

struct CampaignGroundEffectActor {
  CampaignWizardActor wizard;
  unsigned creatureType = 0;
  bool slothExcluded = false, tornadoExcluded = false;
};

struct CampaignGroundEffectCandidateServices {
  Extent dimensions;
  std::uint32_t castRange = 0, slothFineRadius = 0;
  std::function<CampaignGroundEffectActor(CampaignTaskId)> actor;
  std::function<CampaignAreaTile(Cell)> tile;
  std::function<bool(CampaignTaskId target, Cell aim)> hasSupport, canOccupy, onBoundary;
  std::function<bool(CampaignTaskId caster, Cell target, std::uint32_t radius)> casterInEffect;
  std::function<CampaignTaskId(CampaignTaskId list)> begin;
  std::function<std::optional<CampaignTaskId>(CampaignTaskId list, CampaignTaskId &cursor)> next;
  std::function<int(CampaignTaskId list)> count;
  std::function<std::optional<CampaignSphereStand>(CampaignTaskId caster, unsigned spell, Cell from,
      Cell aim, CampaignWizardBudget &, int &grant, bool &reset)> findStand;
  std::function<int(const CampaignWizardBudget &)> remaining;
  std::function<CampaignTaskId(CampaignTaskId caster, Cell aim, std::uint32_t radius)>
      slothOpponents, slothAllies;
  CampaignGroundEffectArea tornadoOpponents, tornadoOwned;
  std::function<CampaignTaskId(CampaignTaskId caster)> casterContext;
  std::function<bool(CampaignTaskId caster)> pressured, pressureFlag;
  std::function<void(int feature, int measurement, float weight, CampaignWizardScore &)> addMetric;
  std::function<void(CampaignWizardFeatureSubject, CampaignWizardFeatureSubject,
                     std::initializer_list<CampaignStatusFeature>, CampaignWizardScore &)> features;
  std::function<float(CampaignTaskId caster, unsigned spell, unsigned count, CampaignWizardScore)> finalScore;
};

void prepareCampaignGroundEffectTask(CampaignGroundEffectEvaluator &, const CampaignTaskSource &, int tick,
                                     const CampaignGroundEffectPreparationServices &);
std::optional<float> nextCampaignGroundEffectCandidate(CampaignGroundEffectEvaluator &, int tick,
    CampaignWizardBudget &, const CampaignGroundEffectCandidateServices &);
void saveCampaignGroundEffectWinner(CampaignGroundEffectEvaluator &);
int installCampaignGroundEffectLifetime(CampaignGroundEffectEvaluator &, const CampaignSphereLifetimeServices &);
bool executeCampaignGroundEffectTask(CampaignGroundEffectEvaluator &, const CampaignAreaExecutionServices &);

} // namespace mnm::reconstruction::combat
