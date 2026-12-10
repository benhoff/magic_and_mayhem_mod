#pragma once
#include "../../reconstruction/creature-ai/brain_inference.hpp"
#include "../../reconstruction/creature-ai/owner_campaign_defence.hpp"

namespace mnm::command_session {
struct NativeRetreatSearch {
  reconstruction::combat::CampaignRetreatTask task;
  reconstruction::combat::CampaignRetreatScan scan;
  std::vector<int> origins;
};

struct NativeGuardSearch {
  reconstruction::combat::CampaignGuardTask task;
  reconstruction::combat::CampaignDefenceScan scan;
  std::vector<int> origins;
};

struct NativeDefenceOrder {
  unsigned serial = 0;
  int started = 0, expires = 0, risk = 0;
  reconstruction::combat::Cell destination;
  std::vector<unsigned> members;
  bool complete = false;
};

struct NativeOwnerDefence {
  unsigned root = 0, wizard = 0, recipient = 0;
  reconstruction::combat::BrainInferenceModel model;
  std::optional<NativeRetreatSearch> search;
  std::optional<NativeDefenceOrder> active;
  unsigned installations = 0, orders = 0;
  std::optional<NativeGuardSearch> guardSearch;
  unsigned completedInteractionVisits = 0;

  bool guarding() const { return model.key == 14; }
};
} // namespace mnm::command_session
