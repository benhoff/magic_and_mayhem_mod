#pragma once

#include "owner_campaign_area.hpp"

#include <vector>

namespace mnm::reconstruction::combat {

enum class CampaignBombardmentSpell : unsigned { meteorShower = 34, stormLightning = 88 };

struct CampaignBombardmentEvaluator {
  explicit CampaignBombardmentEvaluator(CampaignBombardmentSpell);
  const CampaignBombardmentSpell spell;
  CampaignWizardScan scan;
  std::vector<CampaignTaskId> pendingEffects;
  std::optional<Cell> candidate, winner;
  bool issued = false;
};

using CampaignBombardmentEffectCount =
    std::function<int(unsigned owner, Cell center, std::uint32_t radius, bool opposing)>;

struct CampaignBombardmentPreparationServices {
  CampaignWizardPreparationServices common;
  std::uint32_t castRange = 0;
  std::function<CampaignTaskId(unsigned owner, int tick)> regionalObservations;
  CampaignBombardmentEffectCount countEffects;
  std::function<std::vector<CampaignTaskId>()> observedEffects;
};

struct CampaignBombardmentEffect {
  Cell position;
  unsigned spell = 0;
  bool active = false, allied = false;
};

struct CampaignBombardmentCandidateServices {
  Extent dimensions;
  std::uint32_t radius = 0, damage = 0;
  std::function<CampaignWizardActor(CampaignTaskId)> actor;
  std::function<CampaignBombardmentEffect(CampaignTaskId effect, unsigned owner)> effect;
  std::function<CampaignAreaTile(Cell)> tile;
  std::function<std::vector<Cell>(unsigned spell)> activeCenters;
  std::function<std::optional<Cell>(CampaignTaskId list, CampaignTaskId &cursor)> nextRegion;
  std::function<bool(CampaignTaskId caster, unsigned spell, Cell from, Cell aim)> canCast;
  std::function<bool(CampaignTaskId caster, Cell aim, std::uint32_t radius)> casterInEffect;
  std::function<CampaignTaskId(unsigned owner, Cell aim, std::uint32_t radius)> affectedOpponents, affectedAllies;
  CampaignBombardmentEffectCount countEffects;
  std::function<int(CampaignTaskId list)> count;
  std::function<CampaignTaskId(CampaignTaskId list)> begin;
  std::function<std::optional<CampaignTaskId>(CampaignTaskId list, CampaignTaskId &cursor)> next;
  std::function<int(CampaignTaskId actor)> stance;
  std::function<CampaignTaskId(CampaignTaskId caster)> casterContext;
  std::function<void(int feature, int measurement, float weight, CampaignWizardScore &)> addMetric;
  std::function<void(CampaignWizardFeatureSubject, CampaignWizardFeatureSubject,
                     std::initializer_list<CampaignStatusFeature>, CampaignWizardScore &)> features;
  std::function<float(CampaignTaskId caster, unsigned spell, unsigned count, CampaignWizardScore)> finalScore;
};

struct CampaignBombardmentExecutionServices {
  Extent dimensions;
  std::uint32_t manaCost = 0;
  std::function<int(CampaignTaskId caster, unsigned spell, unsigned count)> wait;
  std::function<std::uint32_t(CampaignTaskId caster)> mana;
  std::function<void(CampaignTaskId caster)> useMana;
  std::function<CampaignWizardActor(CampaignTaskId caster)> actor;
  std::function<bool(CampaignTaskId caster, unsigned spell, Cell from, Cell aim)> canCast;
  std::function<void(CampaignTaskId caster, unsigned spell, Cell fineAim)> castAt;
};

void prepareCampaignBombardmentTask(CampaignBombardmentEvaluator &, const CampaignTaskSource &, int tick,
                                    const CampaignBombardmentPreparationServices &);
std::optional<float> nextCampaignBombardmentCandidate(CampaignBombardmentEvaluator &, int tick,
    CampaignWizardBudget &, const CampaignBombardmentCandidateServices &);
void saveCampaignBombardmentWinner(CampaignBombardmentEvaluator &);
int installCampaignBombardmentLifetime(CampaignBombardmentEvaluator &);
bool executeCampaignBombardmentTask(CampaignBombardmentEvaluator &, const CampaignBombardmentExecutionServices &);

} // namespace mnm::reconstruction::combat
