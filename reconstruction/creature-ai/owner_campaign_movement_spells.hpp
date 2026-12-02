#pragma once

#include "owner_campaign_status.hpp"

namespace mnm::reconstruction::combat {

struct CampaignExcaliburEvaluator {
  static constexpr unsigned kind = 47, spell = 83;
  CampaignWizardScan scan;
  std::optional<CampaignTaskId> candidate, winner;
  WizardTargetTask execution{spell, 0, 0, false};
};

std::unique_ptr<CampaignExcaliburEvaluator> makeCampaignExcaliburEvaluator();
void prepareCampaignExcalibur(CampaignExcaliburEvaluator &, const CampaignTaskSource &, int tick,
                              const CampaignWizardPreparationServices &);
std::optional<float> nextCampaignExcaliburCandidate(CampaignExcaliburEvaluator &, int tick,
                                                    const CampaignStatusCandidateServices &);
void saveCampaignExcaliburWinner(CampaignExcaliburEvaluator &);
// Only mode 3 has a defined delay in the original routine.
int installCampaignExcaliburLifetime(CampaignExcaliburEvaluator &, unsigned mode,
                                     const CampaignStatusLifetimeServices &);

struct CampaignHasteEvaluator {
  static constexpr unsigned kind = 53, spell = 82;
  CampaignTaskId caster = 0;
  WizardPostMove order;
  int wait = 0, deadline = 0;
  bool eligible = false, issued = false;
};

struct CampaignHastePreparationServices {
  CampaignWizardPreparationServices common;
  // The original reads the source's first member before checking the root.
  std::function<std::optional<CampaignTaskId>(CampaignTaskId source)> firstMember;
  std::function<bool(CampaignTaskId caster)> active;
  std::function<WizardPostMove(CampaignTaskId caster)> order;
};

struct CampaignHasteCandidateServices {
  CampaignStatusCandidateServices common;
  std::function<bool(CampaignTaskId caster)> active, urgent;
  std::function<std::optional<unsigned>(CampaignTaskId caster)> activeTaskKind;
  std::function<void(unsigned feature, int measurement, float weight, CampaignWizardScore &)> addMetric;
};

struct CampaignHasteExecutionServices {
  std::uint32_t manaCost = 0;
  std::function<bool(CampaignTaskId caster)> active;
  std::function<int(CampaignTaskId caster, unsigned spell, unsigned count)> wait;
  std::function<std::uint32_t(CampaignTaskId caster)> mana;
  std::function<void(CampaignTaskId caster)> useMana;
  std::function<WizardPostMove(CampaignTaskId caster)> order;
  std::function<Cell(CampaignTaskId caster)> position;
  std::function<void(CampaignTaskId caster, unsigned spell, CampaignTaskId target)> cast;
};

std::unique_ptr<CampaignHasteEvaluator> makeCampaignHasteEvaluator();
void prepareCampaignHaste(CampaignHasteEvaluator &, const CampaignTaskSource &, int tick,
                          const CampaignHastePreparationServices &);
std::optional<float> nextCampaignHasteCandidate(CampaignHasteEvaluator &, const CampaignHasteCandidateServices &);
// Mode 0 uses the World propagation service for spell 82 and mode 3 estimates height.
int installCampaignHasteLifetime(CampaignHasteEvaluator &, const CampaignCureLifetimeServices &);
bool executeCampaignHaste(CampaignHasteEvaluator &, const CampaignHasteExecutionServices &);

} // namespace mnm::reconstruction::combat
