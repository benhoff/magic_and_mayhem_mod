#pragma once

#include "owner_campaign_candidates.hpp"

#include <memory>
#include <string>

namespace mnm::reconstruction::combat {

enum class CampaignInteractionGoal { none = 0, actor = 1, coordinate = 2, namedCell = 3, message = 5 };

struct CampaignInteractionRecord {
  bool enabled = false;
  unsigned trigger = 0, state = 0;
  CampaignInteractionGoal goal = CampaignInteractionGoal::none;
  std::string actorName;
  CampaignTaskId goalKey = 0, itemKind = 0;
  float score = 0;
  bool requiresIdle = false, markActor = false, useItem = false, targetItem = false;
  int startDelay = 0, nextDelay = 0, nextSecondaryDelay = 0, repeats = 0;
  int remainingStartDelay = 0, remainingDelay = 0, remainingSecondaryDelay = 0, activeCounter = 0;
  bool deferredCompletion = false, notifyOnCompletion = false;
  bool pendingEvent = false, pendingAction = false;
};

struct CampaignInteractionBinding {
  bool enabled = false;
  std::string name;
  CampaignTaskId actor = 0;
};

struct CampaignInteractionBook {
  std::vector<CampaignInteractionRecord> records;
  std::vector<CampaignInteractionBinding> bindings;
  bool pendingNotification = false;
};

struct CampaignInteractionActor {
  unsigned kind = 0, motion = 0, action = 0;
  Cell position{}, queued{};
  int region = -1, motionSpeed = 0;
  std::uint32_t travelSpeed = 0;
  CampaignTaskId source = 0;
  bool canInteract = false, busy = false, actionLocked = false, movementLocked = false;
  bool wizardTransformed = false, hasRememberedDestination = false;
};

struct CampaignInteractionCandidate {
  Cell destination{};
  int duration = 0;
  CampaignTaskId actor = 0, interaction = 0, actorSource = 0;
};

struct CampaignInteractionTask {
  CampaignTaskId source = 0, cursor = 0;
  bool eligible = false, fresh = false;
  std::optional<CampaignInteractionCandidate> candidate, winner;
  int delay = 0, lastTick = -1;
};

struct CampaignInteractionScan {
  std::vector<CampaignTaskId> members;
  std::size_t member = 0, interaction = 0;
  int cap = 150;
  CampaignCandidateProbe probe;
};

struct CampaignInteractionPreparationServices {
  bool disabled = false;
  std::function<std::vector<CampaignTaskId>(CampaignTaskId source)> members;
  std::function<CampaignInteractionActor(CampaignTaskId)> actor;
  std::function<CampaignTaskId(CampaignTaskId source)> begin;
};

struct CampaignInteractionCandidateServices {
  Extent dimensions;
  std::function<std::vector<CampaignTaskId>(CampaignTaskId source, CampaignTaskId cursor)> members;
  std::function<CampaignInteractionActor(CampaignTaskId)> actor;
  std::function<bool(CampaignTaskId interaction, CampaignTaskId actor)> matches;
  std::function<std::optional<CampaignTaskId>(CampaignTaskId key)> actorTarget;
  std::function<std::optional<Cell>(CampaignInteractionGoal, CampaignTaskId key)> pointTarget;
  std::function<bool(CampaignTaskId, Cell)> passable;
  std::function<Cell(CampaignTaskId, Cell)> adjustStand;
  std::function<int(CampaignTaskId, Cell)> regionAt;
  // Search from the actor toward the proposed destination region.
  std::function<CampaignCandidatePath(CampaignTaskId, int start, int goal,
      int expansions, bool reset, RegionalSearchState &)> search;
};

struct CampaignInteractionItem {
  CampaignTaskId kind = 0;
  unsigned action = 0;
  std::array<std::int32_t, 3> arguments{};
};

struct CampaignInteractionExecutionServices {
  Extent dimensions;
  std::function<std::vector<CampaignTaskId>(CampaignTaskId source)> members;
  std::function<CampaignInteractionActor(CampaignTaskId)> actor;
  std::function<void(CampaignTaskId, Cell)> move;
  std::function<void(CampaignTaskId)> stop, mark;
  std::function<bool(CampaignTaskId)> shouldRememberDestination;
  std::function<void(CampaignTaskId, Cell)> rememberDestination;
  std::function<std::optional<CampaignTaskId>(CampaignTaskId key)> actorTarget;
  std::function<Cell(CampaignTaskId, Cell)> adjustStand;
  std::function<int(Cell, Cell)> movementDistance, distanceSquared;
  std::function<std::optional<unsigned>(CampaignTaskId)> competingKind;
  std::function<std::optional<CampaignInteractionItem>(unsigned slot)> item;
  std::function<std::optional<Cell>(Cell)> effectTile;
  std::function<bool()> effectWorldAvailable;
  std::function<void(CampaignTaskId actor, std::optional<CampaignTaskId> target,
                     Cell tile, const CampaignInteractionItem &)> use;
  std::function<void(unsigned slot)> consumeItem;
};

std::unique_ptr<CampaignInteractionTask> makeCampaignInteractionEvaluator();
void prepareCampaignInteractionTask(CampaignInteractionTask &, const CampaignTaskSource &,
                                    const CampaignInteractionPreparationServices &);
std::optional<float> nextCampaignInteractionCandidate(CampaignInteractionTask &, CampaignInteractionScan &,
    int &budget, const CampaignInteractionBook &, const CampaignInteractionCandidateServices &);
void saveCampaignInteractionWinner(CampaignInteractionTask &);
int installCampaignInteractionLifetime(CampaignInteractionTask &, CampaignInteractionBook &,
                                       const CampaignInteractionExecutionServices &);
bool executeCampaignInteractionTask(CampaignInteractionTask &, int tick, unsigned worldTick,
                                    CampaignInteractionBook &, const CampaignInteractionExecutionServices &);
void expireCampaignInteractionTask(const CampaignInteractionTask &, CampaignInteractionBook &);
void completeCampaignInteraction(CampaignInteractionBook &, CampaignTaskId interaction);

} // namespace mnm::reconstruction::combat
