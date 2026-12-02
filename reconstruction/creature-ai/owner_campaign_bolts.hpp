#pragma once

#include "owner_campaign_elevation.hpp"

namespace mnm::reconstruction::combat {

enum class CampaignBoltSpell : unsigned { fireball = 71, chainLightning = 87 };

struct CampaignBoltEvaluator {
  explicit CampaignBoltEvaluator(CampaignBoltSpell);
  const CampaignBoltSpell spell;
  CampaignWizardScan scan;
  CampaignTaskId opponentContext = 0, opponentList = 0;
  std::optional<CampaignSphereCandidate> candidate, winner;
  WizardPostMove previousOrder;
  int standGrant = 0;
  bool advance = false, resetStandSearch = false, issued = false;
};

struct CampaignBoltPreparationServices {
  CampaignWizardPreparationServices common;
  std::uint32_t range = 0;
  std::function<CampaignTaskId(unsigned owner, Cell position, std::uint32_t range)> nearbyOpponents;
};

struct CampaignBoltActor {
  CampaignWizardActor wizard;
  unsigned visibilityMask = 0;
};

struct CampaignBoltCandidateServices {
  Extent dimensions;
  std::uint32_t damage = 0, damageDecay = 0, manaCost = 0, defensePercent = 0;
  int specialDefenseThreshold = 0;
  std::function<CampaignBoltActor(CampaignTaskId)> actor;
  std::function<std::optional<CampaignTaskId>(CampaignTaskId list, CampaignTaskId &cursor)> next;
  std::function<std::optional<CampaignSphereStand>(CampaignTaskId caster, unsigned spell, Cell from,
      CampaignTaskId target, CampaignWizardBudget &, int &grant, bool &reset)> findStand;
  std::function<int(const CampaignWizardBudget &)> remaining;
  std::function<unsigned(CampaignTaskId caster)> mana;
  // The caller supplies the ordered World actor cursor and the lower visibility test for a jump.
  std::function<std::optional<CampaignTaskId>(CampaignTaskId &cursor)> nextBounceActor;
  std::function<bool(CampaignTaskId from, CampaignTaskId to)> canBounce;
  std::function<bool(unsigned casterOwner, unsigned targetOwner)> allied;
  // Chain Lightning reads a temporary descriptor byte with unresolved provenance.
  std::function<bool(CampaignTaskId caster, CampaignTaskId target)> chainTargetFeatureFlag;
  std::function<int(CampaignTaskId list)> count;
  std::function<void(CampaignWizardFeatureSubject, CampaignWizardFeatureSubject,
                     std::initializer_list<CampaignStatusFeature>, CampaignWizardScore &)> features;
  std::function<void(int feature, int measurement, float weight, CampaignWizardScore &)> addMetric;
  std::function<float(CampaignTaskId caster, unsigned spell, unsigned count, CampaignWizardScore)> finalScore;
};

struct CampaignBoltLifetimeServices {
  CampaignSphereLifetimeServices common;
  std::uint32_t damage = 0, damageDecay = 0;
};

void prepareCampaignBoltTask(CampaignBoltEvaluator &, const CampaignTaskSource &, int tick,
                             const CampaignBoltPreparationServices &);
std::optional<float> nextCampaignBoltCandidate(CampaignBoltEvaluator &, int tick,
    CampaignWizardBudget &, const CampaignBoltCandidateServices &);
void saveCampaignBoltWinner(CampaignBoltEvaluator &);
int installCampaignBoltLifetime(CampaignBoltEvaluator &, const CampaignBoltLifetimeServices &);
bool executeCampaignBoltTask(CampaignBoltEvaluator &, const CampaignElevationExecutionServices &);

} // namespace mnm::reconstruction::combat
