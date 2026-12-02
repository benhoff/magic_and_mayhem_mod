#pragma once

#include "owner_campaign_bombardment.hpp"
#include "owner_campaign_effect_ray.hpp"

namespace mnm::reconstruction::combat {

enum class CampaignFireSpell : unsigned { fire = 58, superFireball = 62 };

struct CampaignFireEvaluator {
  explicit CampaignFireEvaluator(CampaignFireSpell);
  const CampaignFireSpell spell;
  CampaignWizardScan scan;
  CampaignTaskId opponents = 0, filteredOpponents = 0;
  std::vector<CampaignTaskId> pendingEffects;
  std::optional<CampaignTaskId> observation;
  std::optional<CampaignAreaPlan> candidate, winner;
  WizardPostMove previousOrder;
  int standGrant = 0;
  bool advance = false, resetStandSearch = false, issued = false;
};

struct CampaignFirePreparationServices {
  CampaignWizardPreparationServices common;
  std::uint32_t range = 0;
  std::function<CampaignTaskId(unsigned owner, Cell, std::uint32_t range)> nearbyOpponents;
  std::function<CampaignTaskId(CampaignTaskId)> filterActors;
  std::function<int(unsigned owner, Cell, std::uint32_t range)> countOpposingEffects;
  std::function<std::vector<CampaignTaskId>()> observedEffects;
};

struct CampaignFireActor {
  CampaignWizardActor wizard;
  std::uint32_t coarseHeight = 0;
  int fireProfileFactor = 0, fireValue = 0;
  bool reducedFireBonus = false;
};

struct CampaignFireCandidateServices {
  Extent dimensions;
  std::uint32_t range = 0, manaCost = 0, fireStrength = 0, fireDivisor = 1;
  std::uint32_t superFireballPower = 0, superFireballFalloff = 1;
  std::function<CampaignFireActor(CampaignTaskId)> actor;
  std::function<std::uint32_t(CampaignTaskId)> mana;
  std::function<bool(CampaignTaskId)> fireSusceptible;
  std::function<bool(CampaignTaskId caster, Cell aim, std::uint32_t radius)> casterInEffect;
  std::function<CampaignAreaTile(Cell)> tile;
  std::function<CampaignTaskId(CampaignTaskId list)> begin;
  std::function<std::optional<CampaignTaskId>(CampaignTaskId list, CampaignTaskId &cursor)> next;
  std::function<int(CampaignTaskId list)> count;
  std::function<std::optional<CampaignSphereStand>(CampaignTaskId caster, unsigned spell,
      Cell from, Cell aim, CampaignWizardBudget &, int &grant, bool &reset)> findStand;
  std::function<int(const CampaignWizardBudget &)> remaining;
  std::function<CampaignTaskId(unsigned owner, Cell aim, std::uint32_t radius)> affectedOpponents, affectedAllies;
  std::function<CampaignBombardmentEffect(CampaignTaskId, unsigned casterOwner)> effect;
  std::function<std::vector<CampaignTaskId>()> observedEffects;
  std::function<void()> resetPrediction;
  std::function<void(Cell aim, std::uint32_t power, std::uint32_t falloff, bool fireMode)> beginEffect;
  CampaignEffectRayServices ray;
  std::function<CampaignTaskId(CampaignTaskId caster)> casterContext;
  std::function<void(int feature, int measurement, float weight, CampaignWizardScore &)> addMetric;
  std::function<void(CampaignWizardFeatureSubject, CampaignWizardFeatureSubject,
                     std::initializer_list<CampaignStatusFeature>, CampaignWizardScore &)> features;
  std::function<float(CampaignTaskId caster, unsigned spell, unsigned count, CampaignWizardScore)> finalScore;
};

void prepareCampaignFireTask(CampaignFireEvaluator &, const CampaignTaskSource &, int tick,
                             const CampaignFirePreparationServices &);
std::optional<float> nextCampaignFireCandidate(CampaignFireEvaluator &, int tick,
    CampaignWizardBudget &, const CampaignFireCandidateServices &);
void saveCampaignFireWinner(CampaignFireEvaluator &);
int installCampaignFireLifetime(CampaignFireEvaluator &, const CampaignSphereLifetimeServices &);
bool executeCampaignFireTask(CampaignFireEvaluator &, const CampaignAreaExecutionServices &);

} // namespace mnm::reconstruction::combat
