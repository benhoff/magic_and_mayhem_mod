#pragma once

#include "owner_campaign_tasks.hpp"
#include "../combat/melee.hpp"

namespace mnm::reconstruction::combat {

struct CampaignSummonActor {
  Cell position, finePosition;
  unsigned owner = 0, species = 0, status = 0, health = 0;
  std::uint32_t manaFixed = 0;
  std::uint8_t visibleTo = 0;
  bool active = false, castAtCaster = false;
  std::optional<CampaignTaskId> recentAttacker;
};

struct CampaignSummonProfile {
  unsigned species = 0;
  CampaignTaskId profile = 0;
};

struct CampaignSummonCandidateServices {
  // Produce the temporary creature's logical profile, including the original
  // load outcome. The choice remains the requested spell.
  std::function<CampaignSummonProfile(CampaignTaskId, unsigned spell)> profile;
  std::function<double(const CampaignSummonTask &, const CampaignSummonProfile &)> baseScore;
  std::function<std::vector<unsigned>(CampaignTaskId)> friendlySpecies;
  std::function<const CampaignSummonCaster &(CampaignTaskId)> caster;
  std::function<std::vector<CampaignTaskId>()> actorPool;
  std::function<CampaignSummonActor(CampaignTaskId)> actor;
  std::function<bool(CampaignTaskId target, CampaignTaskId caster)> hostile;
  std::function<float(CampaignTaskId caster, unsigned spell, unsigned count,
                      float input, float score)> finalScore;
};

std::optional<float> nextCampaignSummonCandidate(
    CampaignSummonTask &, int tick, int &budget, const CampaignSummonCandidateServices &);
void saveCampaignSummonWinner(CampaignSummonTask &);
int campaignSummonLifetime(CampaignSummonChoice, RandomState &);
int installCampaignSummonLifetime(CampaignSummonTask &, RandomState &,
    const std::function<std::array<std::uint32_t, 5>(CampaignTaskId)> &casterOrder);

struct CampaignSummonCast {
  CampaignTaskId caster = 0;
  unsigned spell = 0, count = 1;
  Cell finePosition;
};

inline CampaignSummonCast campaignSummonCast(CampaignTaskId caster, CampaignSummonChoice winner,
                                            Cell placement) {
  return {caster, winner.spell, 1, placement};
}

struct CampaignSummonMemory {
  CampaignTaskId root = 0;
  bool hasMembers = false;
};

struct CampaignSummonExecutionState {
  unsigned ownerCursor = 0;
};

struct CampaignSummonExecutionServices {
  Extent dimensions;
  std::function<CampaignSummonActor(CampaignTaskId)> actor;
  std::function<int(CampaignTaskId caster, unsigned spell, unsigned count)> wait;
  std::function<unsigned(unsigned spell)> cost;
  std::function<void(CampaignTaskId caster)> useManaItem;
  std::function<bool(CampaignTaskId target, CampaignTaskId caster)> hostile;
  std::function<bool(unsigned spell)> midpoint;
  std::function<bool(unsigned owner)> ownerEnabled;
  std::function<std::optional<CampaignTaskId>(unsigned owner)> commander;
  std::function<bool(CampaignTaskId caster, Cell &tile)> adjust;
  std::function<bool(CampaignTaskId caster, unsigned spell, Cell source,
                     Cell target)> castAllowed;
  std::function<Cell(Cell tile)> terrainCenter;
  std::function<CampaignSummonMemory(unsigned owner, int tick)> memory;
  std::function<std::optional<Cell>(CampaignTaskId root, std::size_t &cursor)> nextMemory;
  std::function<void(CampaignTaskId root)> releaseMemory;
  std::function<void(const CampaignSummonCast &)> submit;
};

bool executeCampaignSummonTask(CampaignSummonTask &, CampaignSummonExecutionState &,
                              int tick, const CampaignSummonExecutionServices &);

} // namespace mnm::reconstruction::combat
