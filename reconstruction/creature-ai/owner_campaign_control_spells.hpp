#pragma once

#include "owner_campaign_elevation.hpp"

#include <array>

namespace mnm::reconstruction::combat {

enum class CampaignControlSpell : unsigned { gorgonStare = 46, subversion = 54 };

struct CampaignControlEvaluator {
  explicit CampaignControlEvaluator(CampaignControlSpell);
  const CampaignControlSpell spell;
  CampaignWizardScan scan;
  CampaignTaskId opponents = 0, filteredOpponents = 0, allies = 0, filteredAllies = 0;
  float populationScore = 0;
  std::optional<CampaignSphereCandidate> candidate, winner;
  WizardPostMove previousOrder;
  int standGrant = 0;
  bool advance = false, resetStandSearch = false, issued = false;
};

struct CampaignControlActor {
  CampaignWizardActor wizard;
  unsigned stance = 0;
  bool petrified = false, airborne = false;
  std::uint32_t resistance = 0;
  // The four bonus flags are supplied in the order of the original status words.
  std::array<bool, 4> bonusActive{};
};

using CampaignControlFeatures =
    std::function<void(CampaignWizardFeatureSubject, CampaignWizardFeatureSubject,
                       std::initializer_list<CampaignStatusFeature>, CampaignWizardScore &)>;

struct CampaignConversionCapacity {
  int used = 0, limit = 0;
};

struct CampaignControlPreparationServices {
  CampaignElevationPreparationServices common;
  std::function<CampaignConversionCapacity(CampaignTaskId caster)> conversionCapacity;
  std::function<CampaignTaskId(CampaignTaskId context)> filterActors;
  std::function<CampaignTaskId(unsigned owner)> ownerAllies;
  std::function<CampaignTaskId(CampaignTaskId caster)> casterContext;
  CampaignControlFeatures features;
};

struct CampaignGorgonCandidateServices {
  std::uint32_t baseDamage = 0, fallbackSpellDamage = 0;
  std::function<CampaignTaskId(CampaignTaskId context)> filterActors;
  std::function<CampaignTaskId(CampaignTaskId list)> begin;
  std::function<int(CampaignTaskId ally, CampaignTaskId target)> prospectiveDamage;
  std::function<bool(CampaignTaskId caster, unsigned spell)> knowsSpell;
  std::function<int(CampaignTaskId caster, unsigned spell, unsigned count)> wait;
};

struct CampaignSubversionCandidateServices {
  std::uint32_t strength = 0;
  std::array<std::uint32_t, 4> statusBonus{};
  std::array<std::uint32_t, 3> modeBonus{};
  std::function<unsigned(CampaignTaskId target)> protectionMode;
  std::function<float(CampaignTaskId caster, CampaignTaskId target, CampaignTaskId allies,
                      CampaignTaskId opponents, CampaignTaskId filteredAllies, float populationScore)> baseline;
  std::function<std::uint32_t(CampaignTaskId caster)> mana, manaCapacity;
};

struct CampaignControlCandidateServices {
  Extent dimensions;
  std::function<CampaignControlActor(CampaignTaskId)> actor;
  std::function<std::optional<CampaignTaskId>(CampaignTaskId list, CampaignTaskId &cursor)> next;
  // The lower search owns the frontier and supplies Gorgon's temporary target feature flag.
  std::function<std::optional<CampaignSphereStand>(CampaignTaskId caster, unsigned spell, Cell from,
      CampaignTaskId target, CampaignWizardBudget &, int &grant, bool &reset)> findStand;
  std::function<int(const CampaignWizardBudget &)> remaining;
  std::function<int(CampaignTaskId list)> count;
  std::function<CampaignTaskId(CampaignTaskId caster)> casterContext;
  std::function<void(int feature, int measurement, float weight, CampaignWizardScore &)> addMetric;
  CampaignControlFeatures features;
  std::function<float(CampaignTaskId caster, unsigned spell, unsigned count, CampaignWizardScore)> finalScore;
  CampaignGorgonCandidateServices gorgon;
  CampaignSubversionCandidateServices subversion;
};

struct CampaignControlLifetimeServices {
  CampaignSphereLifetimeServices common;
  std::function<void()> resetPropagation;
  // Initialize one of the two ordered Gorgon propagation records.
  std::function<bool(unsigned stage)> beginPropagation;
  std::function<bool()> stepPropagation;
};

struct CampaignControlExecutionServices {
  CampaignElevationExecutionServices common;
  std::function<bool(CampaignTaskId target)> petrified;
};

void prepareCampaignControlTask(CampaignControlEvaluator &, const CampaignTaskSource &, int tick,
                                const CampaignControlPreparationServices &);
std::optional<float> nextCampaignControlCandidate(CampaignControlEvaluator &, int tick,
    CampaignWizardBudget &, const CampaignControlCandidateServices &);
void saveCampaignControlWinner(CampaignControlEvaluator &);
int installCampaignControlLifetime(CampaignControlEvaluator &, const CampaignControlLifetimeServices &);
bool executeCampaignControlTask(CampaignControlEvaluator &, const CampaignControlExecutionServices &);

} // namespace mnm::reconstruction::combat
