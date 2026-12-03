#pragma once

#include "owner_campaign_elevation.hpp"

#include <array>

namespace mnm::reconstruction::combat {

enum class CampaignActorUtilitySpell : unsigned { lure = 50, illusion = 86 };

struct CampaignActorUtilityEvaluator {
  explicit CampaignActorUtilityEvaluator(CampaignActorUtilitySpell);
  const CampaignActorUtilitySpell spell;
  CampaignWizardScan scan;
  std::optional<CampaignTaskId> target;
  std::optional<CampaignSphereCandidate> candidate, winner;
  CampaignTaskId ownerPopulation = 0, memory = 0, casterContext = 0;
  float populationScore = 0;
  WizardPostMove previousOrder;
  int standGrant = 0;
  bool advance = false, resetStandSearch = false, includeWizards = true, issued = false;
};

struct CampaignActorUtilityActor {
  CampaignWizardActor wizard;
  bool active = false, lureSentry = false, wizardPopulationMember = false;
  // Lure's stock line probe uses the definition height and the sentry profile width.
  int lureLineHeight = 0;
  std::uint32_t lureLineWidth = 0;
  int illusionCount = 0, illusionCapacity = 0;
  std::array<bool, 8> hostileTo{};
};

using CampaignActorUtilityFeatures =
    std::function<void(CampaignWizardFeatureSubject, CampaignWizardFeatureSubject,
                       std::initializer_list<CampaignStatusFeature>, CampaignWizardScore &)>;

struct CampaignActorUtilityPreparationServices {
  CampaignWizardPreparationServices common;
  std::uint32_t range = 0;
  // Illusion gets its caster from the source traversal's first actor.
  std::function<std::optional<CampaignTaskId>(CampaignTaskId source)> firstSourceActor;
  std::function<CampaignActorUtilityActor(CampaignTaskId)> actor;
  std::function<CampaignTaskId(unsigned owner, Cell position, std::uint32_t range)>
      nearbyOpponents, nearbyAllies;
  std::function<CampaignTaskId(CampaignTaskId opponents, CampaignTaskId allies)> combineTargets;
  std::function<CampaignTaskId(unsigned owner)> ownerPopulation;
  std::function<CampaignTaskId(int tick)> memory;
  std::function<CampaignTaskId(CampaignTaskId caster)> casterContext;
  std::function<std::optional<CampaignTaskId>(CampaignTaskId list, CampaignTaskId &cursor)> next;
  CampaignActorUtilityFeatures features;
};

struct CampaignActorUtilityCandidateServices {
  Extent dimensions;
  std::uint32_t illusionRange = 0;
  std::function<CampaignActorUtilityActor(CampaignTaskId)> actor;
  std::function<std::optional<CampaignTaskId>(CampaignTaskId list, CampaignTaskId &cursor)> next;
  std::function<std::vector<CampaignTaskId>()> lureSentries;
  std::function<bool(Cell target, Cell sentry, std::uint32_t fineWidth)> lureVisible;
  std::function<CampaignTaskId(CampaignTaskId target, unsigned owner, unsigned radius)>
      lureOpponentsNearTarget, lureAlliesNearTarget;
  std::function<int(CampaignTaskId)> count;
  std::function<CampaignTaskId(CampaignTaskId caster)> casterContext;
  std::function<bool(CampaignTaskId caster)> lureBonus;
  std::function<float(CampaignTaskId target, CampaignTaskId population, CampaignTaskId memory,
                      CampaignTaskId context, float populationScore)> illusionBaseline;
  // One flag per stock player slot after own-player and invalid choices are filtered.
  std::function<std::array<bool, 8>(unsigned casterOwner)> illusionPenaltyPlayers;
  // The provider owns the lower frontier and the winning stand's travel estimate.
  std::function<std::optional<CampaignSphereStand>(CampaignTaskId caster, unsigned spell, Cell from,
      CampaignTaskId target, CampaignWizardBudget &, int &grant, bool &reset)> findStand;
  std::function<int(const CampaignWizardBudget &)> remaining;
  CampaignActorUtilityFeatures features;
  std::function<float(CampaignTaskId caster, unsigned spell, unsigned count, CampaignWizardScore)> finalScore;
};

struct CampaignActorUtilityLifetimeServices {
  CampaignSphereLifetimeServices common;
  std::uint32_t mapLevels = 0;
  int effectDelay = 0;
  std::function<int(CampaignTaskId target)> lureTargetHeight, lureTargetBase;
};

struct CampaignActorUtilityExecutionServices {
  CampaignElevationExecutionServices common;
  std::function<bool(CampaignTaskId target)> active;
};

void prepareCampaignActorUtilityTask(CampaignActorUtilityEvaluator &, const CampaignTaskSource &, int tick,
                                     const CampaignActorUtilityPreparationServices &);
std::optional<float> nextCampaignActorUtilityCandidate(CampaignActorUtilityEvaluator &, int tick,
    CampaignWizardBudget &, const CampaignActorUtilityCandidateServices &);
void saveCampaignActorUtilityWinner(CampaignActorUtilityEvaluator &);
int installCampaignActorUtilityLifetime(CampaignActorUtilityEvaluator &, const CampaignActorUtilityLifetimeServices &);
bool executeCampaignActorUtilityTask(CampaignActorUtilityEvaluator &, const CampaignActorUtilityExecutionServices &);

} // namespace mnm::reconstruction::combat
