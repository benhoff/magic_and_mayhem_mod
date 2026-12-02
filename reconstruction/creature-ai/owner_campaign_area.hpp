#pragma once

#include "owner_campaign_status.hpp"

namespace mnm::reconstruction::combat {

enum class CampaignAreaSpell : unsigned { terror = 76, magicMist = 77 };

struct CampaignAreaPlan {
  Cell aim, stand;
  int travel = 0;
};

struct CampaignAreaEvaluator {
  explicit CampaignAreaEvaluator(CampaignAreaSpell);
  const CampaignAreaSpell spell;
  CampaignWizardScan scan;
  CampaignTaskId nearbyAllies = 0;
  std::optional<CampaignTaskId> observation;
  std::optional<CampaignAreaPlan> candidate, winner;
  WizardPostMove previousOrder;
  int standGrant = 0;
  bool advance = false, resetStandSearch = false, issued = false;
};

struct CampaignAreaPreparationServices {
  CampaignWizardPreparationServices common;
  std::uint32_t range = 0;
  std::function<CampaignTaskId(unsigned owner, Cell, std::uint32_t range)>
      nearbyOpponents, nearbyAllies;
};

struct CampaignAreaTile {
  unsigned terrain = 0, category = 0;
  bool blocked = false, occupied = false;
};

struct CampaignAreaCandidateServices {
  CampaignStatusCandidateServices common;
  std::uint32_t range = 0, mistDuration = 0, terrorAreaRange = 0;
  std::function<bool(Cell)> blockedColumn;
  std::function<bool(CampaignTaskId)> terrorExcluded, pressured, pressureFlag;
  std::function<CampaignAreaTile(Cell)> tile;
  // The provider owns the lower search frontier and updates its reset flag.
  std::function<std::optional<CampaignSphereStand>(CampaignTaskId caster, unsigned spell,
      Cell from, Cell aim, CampaignWizardBudget &, int &grant, bool &reset)> findStand;
  std::function<int(const CampaignWizardBudget &)> remaining;
  std::function<CampaignTaskId(unsigned owner, unsigned spell, Cell aim, std::uint32_t range)> affectedOpponents;
  std::function<CampaignTaskId(unsigned owner, Cell aim, std::uint32_t range)> affectedAllies;
  std::function<CampaignTaskId(CampaignTaskId caster)> casterContext;
  std::function<void(int feature, int measurement, float weight, CampaignWizardScore &)> addMetric;
};

struct CampaignAreaExecutionServices {
  Extent dimensions;
  std::uint32_t manaCost = 0;
  std::function<int(CampaignTaskId caster, unsigned spell, unsigned count)> wait;
  std::function<std::uint32_t(CampaignTaskId caster)> mana;
  std::function<CampaignWizardActor(CampaignTaskId caster)> actor;
  std::function<void(CampaignTaskId caster)> useMana;
  std::function<bool(CampaignTaskId caster, unsigned spell, Cell from, Cell aim)> canCast;
  std::function<Cell(Cell aim)> terrainOffset;
  std::function<void(CampaignTaskId caster, unsigned spell, Cell fineAim)> castAt;
  std::function<void(CampaignTaskId caster, const WizardPostMove &)> restoreOrder;
};

void prepareCampaignAreaTask(CampaignAreaEvaluator &, const CampaignTaskSource &, int tick,
                              const CampaignAreaPreparationServices &);
std::optional<float> nextCampaignAreaCandidate(CampaignAreaEvaluator &, int tick, CampaignWizardBudget &,
                                              const CampaignAreaCandidateServices &);
void saveCampaignAreaWinner(CampaignAreaEvaluator &);
int installCampaignAreaLifetime(CampaignAreaEvaluator &, const CampaignSphereLifetimeServices &);
bool executeCampaignAreaTask(CampaignAreaEvaluator &, const CampaignAreaExecutionServices &);

} // namespace mnm::reconstruction::combat
