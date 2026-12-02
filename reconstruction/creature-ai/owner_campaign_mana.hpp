#pragma once

#include "owner_campaign_status.hpp"
#include "wizard_spell_control.hpp"

namespace mnm::reconstruction::combat {

struct CampaignManaActor {
  CampaignWizardActor wizard;
  std::uint32_t mana = 0, maximumMana = 0;
  unsigned profileIndex = 0, orderCode = 0;
  bool producing = false, otherEffects = false, pressured = false;
  int summonCount = 0, summonLimit = 0;
  int penaltyNumerator = 0, penaltySamples = 0;
};

struct CampaignManaPreparationServices {
  CampaignWizardPreparationServices common;
  std::function<CampaignManaActor(CampaignTaskId)> actor;
  std::function<CampaignTaskId(CampaignTaskId caster)> casterContext;
  std::function<std::uint32_t(unsigned spell)> observationRange;
  std::function<CampaignTaskId(unsigned owner, Cell, std::uint32_t range)>
      nearbyOpponents, nearbyAllies;
};

struct CampaignUnsummonEvaluator {
  static constexpr unsigned kind = 30, spell = 60;
  CampaignWizardScan scan;
  CampaignTaskId opponents = 0;
  CampaignWizardScore base;
  std::optional<CampaignTaskId> candidate, winner;
  bool issued = false;
};

struct CampaignUnsummonCandidateServices {
  Extent dimensions;
  std::function<CampaignManaActor(CampaignTaskId)> actor;
  std::function<std::optional<CampaignTaskId>(CampaignTaskId list, CampaignTaskId &cursor)> next;
  std::function<bool(CampaignTaskId target)> hasMotionStatus;
  std::function<std::optional<unsigned>(CampaignTaskId caster)> activeTaskKind;
  std::function<std::uint32_t(unsigned profileIndex)> minimumDistance;
  std::function<int(CampaignTaskId caster, unsigned category)> regionalMetric;
  std::function<void(CampaignWizardFeatureSubject, CampaignWizardFeatureSubject,
                     std::initializer_list<CampaignStatusFeature>, CampaignWizardScore &)> features;
  std::function<void(unsigned feature, int measurement, float weight, CampaignWizardScore &)> addMetric;
  std::function<float(CampaignTaskId caster, unsigned spell, unsigned count, CampaignWizardScore)> finalScore;
};

struct CampaignManaReserveEvaluator {
  static constexpr unsigned kind = 59;
  std::optional<CampaignTaskId> caster;
};

struct CampaignManaReserveServices {
  std::function<CampaignManaActor(CampaignTaskId)> actor;
  std::function<std::vector<WizardManaProducer>()> producers;
  std::function<InventoryEntry(CampaignTaskId caster, unsigned slot)> inventory;
  std::function<bool(CampaignTaskId caster)> pressured;
  std::uint32_t producerRate = 0;
};

std::unique_ptr<CampaignUnsummonEvaluator> makeCampaignUnsummonEvaluator();
void prepareCampaignUnsummon(CampaignUnsummonEvaluator &, const CampaignTaskSource &, int tick,
                             const CampaignManaPreparationServices &);
std::optional<float> nextCampaignUnsummonCandidate(CampaignUnsummonEvaluator &, int tick,
                                                    const CampaignUnsummonCandidateServices &);
void saveCampaignUnsummonWinner(CampaignUnsummonEvaluator &);
int installCampaignUnsummonLifetime(CampaignUnsummonEvaluator &, const CampaignStatusLifetimeServices &);
bool executeCampaignUnsummon(CampaignUnsummonEvaluator &, const WizardTargetTaskServices &,
                              const std::function<CampaignWizardActor(CampaignTaskId)> &actor);

std::unique_ptr<CampaignManaReserveEvaluator> makeCampaignManaReserveEvaluator();
void prepareCampaignManaReserve(CampaignManaReserveEvaluator &, const CampaignTaskSource &,
                                const CampaignManaPreparationServices &);
std::optional<float> nextCampaignManaReserveCandidate(CampaignManaReserveEvaluator &, CampaignWizardBudget &,
                                                       const CampaignManaReserveServices &);
int installCampaignManaReserveLifetime();

} // namespace mnm::reconstruction::combat
