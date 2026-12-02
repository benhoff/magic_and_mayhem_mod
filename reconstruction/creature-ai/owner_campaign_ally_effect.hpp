#pragma once

#include "owner_campaign_status.hpp"

namespace mnm::reconstruction::combat {

enum class CampaignAllyEffectSpell : unsigned { spell74 = 74, spell85 = 85 };

struct CampaignAllyEffectEvaluator {
  explicit CampaignAllyEffectEvaluator(CampaignAllyEffectSpell);
  const CampaignAllyEffectSpell spell;
  CampaignWizardScan scan;
  std::optional<CampaignTaskId> candidate, winner;
  WizardTargetTask execution;
};

struct CampaignAllyEffectCandidateServices {
  CampaignStatusCandidateServices common;
  // Spell 85 rereads this effect after the positioning callback.
  std::function<bool(CampaignTaskId target)> hasSpell85;
  std::function<int(CampaignTaskId target, unsigned category)> regionalMetric;
  std::function<void(unsigned feature, int measurement, float weight, CampaignWizardScore &)> addMetric;
};

// Kind 39 uses spell 74 and kind 51 uses spell 85. Both vtables expose
// independent entries for each of these five operations.
std::unique_ptr<CampaignAllyEffectEvaluator> makeCampaignAllyEffectEvaluator(CampaignAllyEffectSpell);
void prepareCampaignAllyEffectTask(CampaignAllyEffectEvaluator &, const CampaignTaskSource &, int tick,
                                   const CampaignWizardPreparationServices &);
std::optional<float> nextCampaignAllyEffectCandidate(CampaignAllyEffectEvaluator &, int tick,
                                                     const CampaignAllyEffectCandidateServices &);
void saveCampaignAllyEffectWinner(CampaignAllyEffectEvaluator &);
// Spell 74 uses the propagation service for mode 0 and the height estimate for
// mode 3. The provider selects the spell 74 propagation entry. Spell 85 always
// uses the height estimate.
int installCampaignAllyEffectLifetime(CampaignAllyEffectEvaluator &, const CampaignCureLifetimeServices &);

} // namespace mnm::reconstruction::combat
