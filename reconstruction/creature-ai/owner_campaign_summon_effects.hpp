#pragma once

#include "owner_campaign_area.hpp"

#include <vector>

namespace mnm::reconstruction::combat {

enum class CampaignSummonEffectSpell : unsigned { totemOfLife = 69, guardian = 70 };

struct CampaignSummonEffectEvaluator {
  explicit CampaignSummonEffectEvaluator(CampaignSummonEffectSpell);
  const CampaignSummonEffectSpell spell;
  CampaignWizardScan scan;
  CampaignTaskId ownedObservations = 0, ownedCursor = 0, opponentContext = 0;
  std::optional<Cell> observation;
  std::optional<CampaignAreaPlan> candidate, winner;
  WizardPostMove previousOrder;
  int standGrant = 0;
  bool regional = false, advance = false, resetStandSearch = false, issued = false;
};

struct CampaignSummonEffectPreparationServices {
  CampaignWizardPreparationServices common;
  std::function<CampaignTaskId(unsigned owner, int tick)> regionalObservations;
  std::function<CampaignTaskId(unsigned owner)> ownedObservations;
};

struct CampaignSummonEffectRecord {
  unsigned spell = 0;
  Cell position;
  bool allied = false;
};

struct CampaignSummonEffectPlacement {
  Cell aim;
  int effectHeight = 0;
};

struct CampaignTotemTarget {
  std::uint32_t health = 0;
  unsigned kind = 0;
  bool healingStatusBonus = false;
};

struct CampaignSummonEffectCandidateServices {
  Extent dimensions;
  std::uint32_t castRange = 0, radius = 0;
  float lowManaThreshold = 0;
  std::function<CampaignWizardActor(CampaignTaskId)> actor;
  std::function<std::optional<Cell>(CampaignTaskId list, CampaignTaskId &cursor)> nextObservation;
  std::function<std::vector<CampaignSummonEffectRecord>(unsigned owner)> observedEffects;
  // Select a cast cell and the height used by the nearby-actor queries.
  std::function<std::optional<CampaignSummonEffectPlacement>(CampaignTaskId caster, unsigned spell, Cell)> placement;
  std::function<std::optional<CampaignSphereStand>(CampaignTaskId caster, unsigned spell, Cell from,
      Cell aim, CampaignWizardBudget &, int &grant, bool &reset)> findStand;
  std::function<int(const CampaignWizardBudget &)> remaining;
  std::function<CampaignTaskId(unsigned owner, Cell effectCenter, std::uint32_t radius)>
      affectedOpponents, affectedOwnedActors;
  std::function<int(CampaignTaskId list)> count;
  std::function<CampaignTaskId(CampaignTaskId list)> begin;
  std::function<std::optional<CampaignTaskId>(CampaignTaskId list, CampaignTaskId &cursor)> nextActor;
  std::function<CampaignTotemTarget(CampaignTaskId)> totemTarget;
  std::function<std::uint32_t(CampaignTaskId)> maximumHealth, mana;
  std::function<int(CampaignTaskId caster)> casterRegionMetric;
  std::function<void(CampaignWizardFeatureSubject, CampaignWizardFeatureSubject,
                     std::initializer_list<CampaignStatusFeature>, CampaignWizardScore &)> features;
  std::function<void(int feature, int measurement, float weight, CampaignWizardScore &)> addMetric;
  std::function<float(CampaignTaskId caster, unsigned spell, unsigned count, CampaignWizardScore)> finalScore;
};

void prepareCampaignSummonEffectTask(CampaignSummonEffectEvaluator &, const CampaignTaskSource &, int tick,
                                     const CampaignSummonEffectPreparationServices &);
std::optional<float> nextCampaignSummonEffectCandidate(CampaignSummonEffectEvaluator &, int tick,
    CampaignWizardBudget &, const CampaignSummonEffectCandidateServices &);
void saveCampaignSummonEffectWinner(CampaignSummonEffectEvaluator &);
int installCampaignSummonEffectLifetime(CampaignSummonEffectEvaluator &, const CampaignSphereLifetimeServices &);
bool executeCampaignSummonEffectTask(CampaignSummonEffectEvaluator &, const CampaignAreaExecutionServices &);

} // namespace mnm::reconstruction::combat
