#pragma once

#include "owner_campaign_area.hpp"

#include <variant>
#include <vector>

namespace mnm::reconstruction::combat {

enum class CampaignAreaDamageSpell : unsigned { pestilence = 65, judgement = 81 };
using CampaignAreaDamageTarget = std::variant<Cell, CampaignTaskId>;

struct CampaignAreaDamagePlan {
  CampaignAreaDamageTarget target;
  Cell stand;
  int travel = 0;
};

struct CampaignAreaDamageEvaluator {
  explicit CampaignAreaDamageEvaluator(CampaignAreaDamageSpell);
  const CampaignAreaDamageSpell spell;
  CampaignWizardScan scan;
  CampaignTaskId opponentContext = 0, opponentList = 0;
  std::optional<CampaignAreaDamageTarget> observation;
  std::optional<CampaignAreaDamagePlan> candidate, winner;
  WizardPostMove previousOrder;
  int standGrant = 0;
  bool advance = false, resetStandSearch = false, issued = false;
};

struct CampaignAreaDamagePreparationServices {
  CampaignWizardPreparationServices common;
  std::uint32_t castRange = 0;
  std::function<CampaignTaskId(unsigned owner, int tick)> regionalObservations;
  // One entry per start site, from the column associated with the caster's owner.
  std::function<std::vector<unsigned>(unsigned casterOwner)> startSiteOwners;
  std::function<CampaignTaskId(unsigned owner, Cell from, std::uint32_t range)> nearbyOpponents;
};

struct CampaignAreaDamageActor {
  CampaignWizardActor wizard;
  std::uint32_t resistance = 0;
};

struct CampaignAreaDamageCandidateServices {
  Extent dimensions;
  std::uint32_t castRange = 0, radius = 0, power = 0;
  float lowManaThreshold = 0;
  std::function<CampaignAreaDamageActor(CampaignTaskId)> actor;
  std::function<std::optional<Cell>(CampaignTaskId list, CampaignTaskId &cursor)> nextRegion;
  std::function<std::optional<CampaignTaskId>(CampaignTaskId list, CampaignTaskId &cursor)> nextActor;
  std::function<std::vector<Cell>()> activePestilence;
  std::function<std::optional<Cell>(CampaignTaskId caster, Cell origin)> placePestilence;
  std::function<std::optional<CampaignSphereStand>(CampaignTaskId caster, unsigned spell, Cell from,
      CampaignAreaDamageTarget, CampaignWizardBudget &, int &grant, bool &reset)> findStand;
  std::function<int(const CampaignWizardBudget &)> remaining;
  std::function<CampaignTaskId(unsigned owner, unsigned spell, Cell center, std::uint32_t radius)> affectedOpponents;
  std::function<CampaignTaskId(unsigned owner, Cell center, std::uint32_t radius)> affectedOwnedActors;
  std::function<int(CampaignTaskId)> count;
  std::function<CampaignTaskId(CampaignTaskId)> begin;
  std::function<std::uint32_t(CampaignTaskId caster)> mana;
  std::function<std::vector<unsigned>(CampaignTaskId caster)> knownSpells;
  std::function<void(CampaignWizardFeatureSubject, CampaignWizardFeatureSubject,
                     std::initializer_list<CampaignStatusFeature>, CampaignWizardScore &)> features;
  std::function<void(int feature, int measurement, float weight, CampaignWizardScore &)> addMetric;
  std::function<float(CampaignTaskId caster, unsigned spell, unsigned count, CampaignWizardScore)> finalScore;
};

struct CampaignAreaDamageExecutionServices {
  CampaignAreaExecutionServices common;
  std::function<bool(CampaignTaskId caster, unsigned spell, Cell from, CampaignTaskId target)> canCastTarget;
  std::function<void(CampaignTaskId caster, unsigned spell, CampaignTaskId target)> castTarget;
};

void prepareCampaignAreaDamageTask(CampaignAreaDamageEvaluator &, const CampaignTaskSource &, int tick,
                                   const CampaignAreaDamagePreparationServices &);
std::optional<float> nextCampaignAreaDamageCandidate(CampaignAreaDamageEvaluator &, int tick,
    CampaignWizardBudget &, const CampaignAreaDamageCandidateServices &);
void saveCampaignAreaDamageWinner(CampaignAreaDamageEvaluator &);
int installCampaignAreaDamageLifetime(CampaignAreaDamageEvaluator &, const CampaignSphereLifetimeServices &);
bool executeCampaignAreaDamageTask(CampaignAreaDamageEvaluator &, const CampaignAreaDamageExecutionServices &);

} // namespace mnm::reconstruction::combat
