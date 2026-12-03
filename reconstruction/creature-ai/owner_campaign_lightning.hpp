#pragma once

#include "owner_campaign_elevation.hpp"

#include <array>

namespace mnm::reconstruction::combat {

struct CampaignLightningTarget {
  std::optional<CampaignTaskId> actor, effect;
};

struct CampaignLightningTask {
  static constexpr unsigned kind = 37, spell = 72;
  CampaignWizardScan scan;
  CampaignTaskId opponents = 0, opposition = 0, filtered = 0;
  std::vector<CampaignTaskId> effects;
  CampaignLightningTarget candidate, winner;
  bool issued = false;
};

struct CampaignLightningEffect {
  Cell position;
  unsigned subtype = 0;
  bool active = false;
  std::array<bool,8> allied{};
};

struct CampaignLightningActor {
  CampaignWizardActor wizard;
  bool protectedFromLightning = false, damageGate = false;
};

struct CampaignLightningPreparationServices {
  CampaignWizardPreparationServices common;
  unsigned range = 0;
  std::function<CampaignTaskId(unsigned owner, Cell position, unsigned range)> nearbyTargets;
  std::function<bool(unsigned owner, Cell position, unsigned range)> enemyEffectPresent;
  std::function<CampaignTaskId(CampaignTaskId)> filterOpposition;
  std::function<std::vector<CampaignTaskId>()> effects;
};

struct CampaignLightningCandidateServices {
  CampaignStatusCandidateServices common;
  std::uint32_t baseDamage = 0, protectionPercent = 0, damageThreshold = 0, manaCost = 0;
  std::function<CampaignLightningActor(CampaignTaskId)> actor;
  std::function<CampaignLightningEffect(CampaignTaskId)> effect;
  std::function<CampaignTaskId(CampaignTaskId caster)> casterContext;
  std::function<std::uint32_t(CampaignTaskId caster)> mana;
  std::function<bool(CampaignTaskId caster, Cell from, Cell aim)> canCastAtEffect;
  std::function<void(int feature, int value, float weight, CampaignWizardScore &)> metric;
};

struct CampaignLightningExecutionServices {
  CampaignElevationExecutionServices common;
  std::function<CampaignLightningEffect(CampaignTaskId)> effect;
  std::function<bool(CampaignTaskId caster, Cell from, Cell aim)> canCastAtEffect;
  std::function<Cell(Cell)> terrainOffset;
  std::function<void(CampaignTaskId caster, Cell fineAim)> castAtEffect;
};

void prepareCampaignLightningTask(CampaignLightningTask &, const CampaignTaskSource &, int tick,
                                   const CampaignLightningPreparationServices &);
std::optional<float> nextCampaignLightningCandidate(CampaignLightningTask &, int tick,
    const CampaignLightningCandidateServices &);
void saveCampaignLightningWinner(CampaignLightningTask &);
int installCampaignLightningLifetime(CampaignLightningTask &, unsigned interval, unsigned count);
bool executeCampaignLightningTask(CampaignLightningTask &, const CampaignLightningExecutionServices &);

} // namespace mnm::reconstruction::combat
