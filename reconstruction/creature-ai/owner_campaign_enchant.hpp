#pragma once

#include "owner_campaign_status.hpp"
#include <array>

namespace mnm::reconstruction::combat {

enum class CampaignEnchantSpell : unsigned { spell79 = 79, spell42 = 42 };

struct CampaignEnchantEvaluator {
  explicit CampaignEnchantEvaluator(CampaignEnchantSpell);
  const CampaignEnchantSpell spell;
  CampaignWizardScan scan;
  std::optional<CampaignTaskId> candidate, winner;
  WizardTargetTask execution;
};

struct CampaignEnchantActor {
  CampaignWizardActor wizard;
  bool active = false, spell79Excluded = false, spell42Excluded = false;
  unsigned stance = 0, protection = 0;
  std::int32_t defenseTicks = 0, secondaryStatusTicks = 0;
};

struct CampaignSpell79Services {
  std::uint32_t baseDamage = 0, healthScale = 0, falloff = 0, defensePercent = 0;
  std::int32_t protectionThreshold = 0;
  std::function<bool(CampaignTaskId target)> hasMotionStatus;
  // World records in their stock traversal order. A fresh query supplies each candidate's snapshot.
  std::function<std::vector<CampaignTaskId>()> worldActors;
  // The provider resolves the two fine-coordinate samples and terrain visibility.
  std::function<bool(CampaignTaskId center, CampaignTaskId other)> connected;
  std::function<bool(CampaignTaskId other, CampaignTaskId caster)> opponent;
};

struct CampaignSpell42Services {
  std::uint32_t defenseDuration = 0, secondaryStatusDuration = 0;
  std::array<std::uint32_t, 3> observationRanges{};
  std::function<std::optional<unsigned>(CampaignTaskId caster)> activeTaskKind;
  std::function<int(CampaignTaskId target, unsigned category)> regionalMetric;
  std::function<CampaignTaskId(CampaignTaskId caster, Cell center, std::uint32_t range)>
      nearbyOpponents, nearbyAllies;
};

struct CampaignEnchantCandidateServices {
  Extent dimensions;
  std::function<CampaignEnchantActor(CampaignTaskId)> actor;
  std::function<std::optional<CampaignTaskId>(CampaignTaskId list, CampaignTaskId &cursor)> next;
  std::function<bool(CampaignTaskId caster, unsigned spell, Cell from, CampaignTaskId target)> canCast;
  // The producer of the stock temporary descriptor flag is unresolved.
  bool targetFeatureFlag = false;
  std::function<CampaignTaskId(CampaignWizardFeatureSubject)> featureList;
  std::function<int(CampaignTaskId list)> count;
  // An absent second subject represents the empty stock feature descriptor.
  std::function<void(CampaignWizardFeatureSubject, std::optional<CampaignWizardFeatureSubject>,
                     std::initializer_list<CampaignStatusFeature>, CampaignWizardScore &)> features;
  std::function<void(unsigned feature, int measurement, float weight, CampaignWizardScore &)> addMetric;
  std::function<float(CampaignTaskId caster, unsigned spell, unsigned count, CampaignWizardScore)> finalScore;
  CampaignSpell79Services spell79;
  CampaignSpell42Services spell42;
};

// Kind 44 uses spell 79 and kind 52 uses spell 42.
std::unique_ptr<CampaignEnchantEvaluator> makeCampaignEnchantEvaluator(CampaignEnchantSpell);
void prepareCampaignEnchantTask(CampaignEnchantEvaluator &, const CampaignTaskSource &, int tick,
                                const CampaignWizardPreparationServices &);
std::optional<float> nextCampaignEnchantCandidate(CampaignEnchantEvaluator &, int tick,
                                                  const CampaignEnchantCandidateServices &);
void saveCampaignEnchantWinner(CampaignEnchantEvaluator &);
// Bind the propagation service to the selected spell's World entry for mode 0.
int installCampaignEnchantLifetime(CampaignEnchantEvaluator &, const CampaignCureLifetimeServices &);

} // namespace mnm::reconstruction::combat
