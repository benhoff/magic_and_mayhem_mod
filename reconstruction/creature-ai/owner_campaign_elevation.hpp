#pragma once

#include "owner_campaign_status.hpp"

namespace mnm::reconstruction::combat {

enum class CampaignElevationSpell : unsigned { earthbind = 44, levitate = 80 };

struct CampaignElevationEvaluator {
  explicit CampaignElevationEvaluator(CampaignElevationSpell);
  const CampaignElevationSpell spell;
  CampaignWizardScan scan;
  CampaignTaskId preparedOpponents = 0;
  std::optional<CampaignSphereCandidate> candidate, winner;
  WizardPostMove previousOrder;
  int standGrant = 0;
  bool advance = false, resetStandSearch = false, issued = false;
};

struct CampaignElevationPreparationServices {
  CampaignWizardPreparationServices common;
  std::uint32_t range = 0;
  std::function<CampaignTaskId(unsigned owner, Cell, std::uint32_t range)> nearbyOpponents;
  std::function<CampaignTaskId(unsigned owner)> prepareOpponentContext;
};

struct CampaignElevationActor {
  CampaignWizardActor wizard;
  bool airborne = false, secondaryAirborne = false, levitateExcluded = false;
  unsigned stance = 0;
  int dropDamagePerLevel = 0;
};

struct CampaignElevationTile {
  unsigned terrain = 0;
  std::optional<CampaignTaskId> occupant;
};

struct CampaignElevationCandidateServices {
  Extent dimensions;
  int minimumLandingLevel = 0;
  std::function<CampaignElevationActor(CampaignTaskId)> actor;
  std::function<CampaignElevationTile(Cell)> tile;
  std::function<unsigned(unsigned terrain)> terrainCategory;
  std::function<std::optional<CampaignTaskId>(CampaignTaskId list, CampaignTaskId &cursor)> next;
  // The provider owns the lower frontier and Levitate's temporary feature flag.
  std::function<std::optional<CampaignSphereStand>(CampaignTaskId caster, unsigned spell, Cell from,
      CampaignTaskId target, CampaignWizardBudget &, int &grant, bool &reset)> findStand;
  std::function<int(const CampaignWizardBudget &)> remaining;
  std::function<CampaignTaskId(CampaignTaskId caster)> casterContext;
  std::function<CampaignTaskId(unsigned owner, Cell, std::uint32_t range)> nearbyOpponents, nearbyAllies;
  std::function<int(CampaignTaskId list)> count;
  std::function<bool(CampaignTaskId caster)> pressured;
  std::function<void(int feature, int measurement, float weight, CampaignWizardScore &)> addMetric;
  std::function<void(CampaignWizardFeatureSubject, CampaignWizardFeatureSubject,
                     std::initializer_list<CampaignStatusFeature>, CampaignWizardScore &)> features;
  std::function<float(CampaignTaskId caster, unsigned spell, unsigned count, CampaignWizardScore)> finalScore;
};

struct CampaignElevationLifetimeServices {
  CampaignSphereLifetimeServices common;
  int effectDelay = 0;
};

struct CampaignElevationExecutionServices {
  Extent dimensions;
  std::uint32_t manaCost = 0;
  std::function<CampaignWizardActor(CampaignTaskId)> actor;
  std::function<int(CampaignTaskId caster, unsigned spell, unsigned count)> wait;
  std::function<std::uint32_t(CampaignTaskId caster)> mana;
  std::function<void(CampaignTaskId caster)> useMana;
  std::function<bool(CampaignTaskId caster, unsigned spell, Cell from, CampaignTaskId target)> canCast;
  std::function<void(CampaignTaskId caster, unsigned spell, CampaignTaskId target)> cast;
  std::function<void(CampaignTaskId caster, const WizardPostMove &)> restoreOrder;
};

void prepareCampaignElevationTask(CampaignElevationEvaluator &, const CampaignTaskSource &, int tick,
                                  const CampaignElevationPreparationServices &);
std::optional<float> nextCampaignElevationCandidate(CampaignElevationEvaluator &, int tick,
    CampaignWizardBudget &, const CampaignElevationCandidateServices &);
void saveCampaignElevationWinner(CampaignElevationEvaluator &);
int installCampaignElevationLifetime(CampaignElevationEvaluator &, const CampaignElevationLifetimeServices &);
bool executeCampaignElevationTask(CampaignElevationEvaluator &, const CampaignElevationExecutionServices &);

} // namespace mnm::reconstruction::combat
