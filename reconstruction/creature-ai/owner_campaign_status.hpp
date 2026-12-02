#pragma once

#include "owner_campaign_wizard.hpp"

namespace mnm::reconstruction::combat {

enum class CampaignStatusSpell : unsigned { spell78 = 78, spell84 = 84 };

struct CampaignStatusEvaluator {
  explicit CampaignStatusEvaluator(CampaignStatusSpell);
  const CampaignStatusSpell spell;
  CampaignWizardScan scan;
  std::optional<CampaignTaskId> candidate, winner;
  WizardTargetTask execution;
};

struct CampaignStatusActor {
  CampaignWizardActor wizard;
  unsigned profileIndex = 0, stance = 0;
  bool status84Excluded = false;
};

struct CampaignStatusTile {
  bool blocked = false;
  std::optional<CampaignTaskId> occupant;
};

struct CampaignStatusFeature {
  int id;
  float weight;
};

struct CampaignStatusCandidateServices {
  Extent dimensions;
  std::function<CampaignStatusActor(CampaignTaskId)> actor;
  std::function<std::optional<CampaignTaskId>(CampaignTaskId list, CampaignTaskId &cursor)> next;
  std::function<bool(CampaignTaskId target)> hasMotionStatus;
  std::function<bool(CampaignTaskId caster, unsigned spell, Cell from,
                     CampaignTaskId target)> canCast;
  std::function<CampaignStatusTile(Cell)> tile;
  // The producer of the original temporary descriptor flag is unresolved.
  bool targetFeatureFlag = false;
  std::function<CampaignTaskId(CampaignWizardFeatureSubject)> featureList;
  std::function<std::uint32_t(unsigned spell)> observationRange;
  std::function<CampaignTaskId(unsigned owner, Cell position, std::uint32_t range)>
      nearbyOpponents, nearbyAllies;
  std::function<int(CampaignTaskId list)> count;
  std::function<void(CampaignWizardFeatureSubject, CampaignWizardFeatureSubject,
                     std::initializer_list<CampaignStatusFeature>, CampaignWizardScore &)> features;
  std::function<float(CampaignTaskId caster, unsigned spell, unsigned count,
                      CampaignWizardScore)> finalScore;
};

struct CampaignStatusLifetimeServices {
  int mapLevels = 0, effectDelay = 0;
  std::function<CampaignWizardActor(CampaignTaskId)> actor;
};

// Kind 43 uses spell 78 and kind 48 uses spell 84. Both original vtables
// have independent entries for these five operations.
std::unique_ptr<CampaignStatusEvaluator> makeCampaignStatusEvaluator(CampaignStatusSpell);
void prepareCampaignStatusTask(CampaignStatusEvaluator &, const CampaignTaskSource &, int tick,
                               const CampaignWizardPreparationServices &);
std::optional<float> nextCampaignStatusCandidate(CampaignStatusEvaluator &, int tick,
                                                const CampaignStatusCandidateServices &);
void saveCampaignStatusWinner(CampaignStatusEvaluator &);
int installCampaignStatusLifetime(CampaignStatusEvaluator &, const CampaignStatusLifetimeServices &);

} // namespace mnm::reconstruction::combat
