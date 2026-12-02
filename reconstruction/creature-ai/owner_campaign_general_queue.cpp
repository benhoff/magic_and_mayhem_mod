#include "owner_campaign_general_queue.hpp"
#include "owner_campaign_numeric.hpp"

#include <algorithm>

namespace mnm::reconstruction::combat {
namespace {
using Id = CampaignTaskId;
using namespace campaign_detail;

std::optional<bool> commanderReadiness(Id source, const CampaignGeneralServices &s) {
  const auto initial = s.members(source, s.traversalMode);
  if (initial.empty())
    return {};
  const auto commander = s.commander(s.actor(initial.front()).owner);
  if (!commander)
    return {};
  bool wizard = false;
  for (Id id : s.members(source, s.traversalMode)) {
    const auto actor = s.actor(id);
    wizard |= wizardKind(actor.kind) && !actor.wizardTransformed;
  }
  return wizard ? std::optional<bool>(s.distressed(*commander)) : std::nullopt;
}

bool prepare(CampaignGeneralQueue &queue, unsigned kind, Id source, int tick,
             const CampaignGeneralServices &s) {
  const auto selected = std::find_if(queue.evaluators.begin(), queue.evaluators.end(), [kind](const auto &slot) {
    return slot && slot->kind == kind;
  });
  queue.selected = std::size_t(selected - queue.evaluators.begin());
  if (selected == queue.evaluators.end())
    return false;
  const auto members = s.members(source, s.traversalMode);
  if (members.empty())
    return false;
  s.prepare(**selected, source, s.actor(members.front()).owner, tick, kind == 14);
  return true;
}

CampaignGeneralResult holdWinner(CampaignGeneralQueue &queue, Id source, int tick,
                                 const CampaignGeneralServices &s) {
  auto &slot = queue.evaluators.at(queue.selected);
  s.save(slot.value());
  queue.weighted = false;
  if (!queue.keepSnapshot)
    s.swapSnapshot();
  CampaignGeneralInstallResult result{};
  try {
    result = installCampaignGeneralTask(queue.storage, slot, source, tick, queue.weighted,
                                        queue.score, s.installation);
  } catch (...) {
    if (!queue.keepSnapshot)
      s.swapSnapshot();
    throw;
  }
  if (result.freshKind && *result.freshKind != 5)
    queue.storage.tasks.at(result.serial).installed = true;
  if (!queue.keepSnapshot)
    s.swapSnapshot();
  queue.restart = true;
  if (!result.freshKind)
    return CampaignGeneralResult::installedWithoutEvaluator;
  if (*result.freshKind != 14) {
    auto erase = [source](auto &queue) {
      queue.erase(std::remove(queue.begin(), queue.end(), source), queue.end());
    };
    erase(queue.firstSpecialized);
    erase(queue.secondSpecialized);
    queue.pendingRoots.erase(source);
  }
  return CampaignGeneralResult::installed;
}
} // namespace

CampaignGeneralInstallResult installCampaignGeneralTask(CampaignGeneralStorage &storage,
    std::optional<CampaignGeneralSlot> &slot, Id source, int tick, bool weighted, float score,
    const CampaignGeneralInstallServices &s) {
  const auto selected = slot.value();
  const auto serial = storage.nextSerial;
  if (storage.tasks.count(serial) || storage.sourceTasks.count(source))
    throw std::invalid_argument("campaign task installation would replace an active binding");
  storage.sourceTasks.emplace(source, serial);
  try {
    auto &task = storage.tasks.emplace(serial, CampaignInstalledTask{selected, source}).first->second;
    const int duration = s.lifetime(selected.evaluator);
    const unsigned owner = s.sourceOwner(source, 3);
    const auto outcomes = s.outcomes(owner);
    task.owner = owner;
    task.started = tick;
    task.expires = signedWord(std::uint32_t(tick) + std::uint32_t(duration));
    task.weighted = weighted;
    task.score = score;
    if (outcomes) {
      const auto [successes, attempts] = *outcomes;
      const int total = signedWord(std::uint32_t(attempts) + 1);
      task.baseline = float(double(successes) / total);
    }
  } catch (...) {
    storage.tasks.erase(serial);
    storage.sourceTasks.erase(source);
    throw;
  }
  ++storage.nextSerial;
  // A failing or refusing factory leaves the installed task owned by the
  // active map, with no evaluator in the old slot.
  slot.reset();
  slot = s.factory(selected);
  return {serial, slot ? std::optional<unsigned>(slot->kind) : std::nullopt};
}

CampaignGeneralResult advanceCampaignGeneralQueue(CampaignGeneralQueue &queue,
    const CampaignTaskSource &source, int tick, int &budget, const CampaignGeneralServices &s) {
  if (s.members(source.id, 3).empty() || source.brain) {
    queue.restart = true;
    return CampaignGeneralResult::idle;
  }
  auto phase = queue.restart ? CampaignGeneralPhase::primary : queue.phase;
  if (queue.restart) {
    queue.restart = false;
    queue.phase = CampaignGeneralPhase::primary;
  }
  for (;;) {
    if (phase == CampaignGeneralPhase::primary || phase == CampaignGeneralPhase::secondary) {
      const auto ready = commanderReadiness(source.id, s);
      const bool primary = phase == CampaignGeneralPhase::primary;
      if (!primary && (!ready || *ready)) {
        queue.restart = true;
        return CampaignGeneralResult::idle;
      }
      const unsigned kind = primary ? (ready.value_or(false) ? 12 : 5) : 14;
      if (!prepare(queue, kind, source.id, tick, s))
        return CampaignGeneralResult::unavailable;
      phase = primary ? CampaignGeneralPhase::primaryNext : CampaignGeneralPhase::secondaryNext;
    }
    if (queue.selected >= queue.evaluators.size() || !queue.evaluators[queue.selected])
      return CampaignGeneralResult::unavailable;
    const auto slot = *queue.evaluators[queue.selected];
    if (const auto score = s.next(slot, tick, budget)) {
      queue.score = *score;
      return holdWinner(queue, source.id, tick, s);
    }
    if (budget <= 0) {
      queue.phase = phase;
      return CampaignGeneralResult::yielded;
    }
    s.discard(slot);
    if (phase == CampaignGeneralPhase::secondaryNext) {
      queue.restart = true;
      return CampaignGeneralResult::idle;
    }
    phase = CampaignGeneralPhase::secondary;
  }
}
} // namespace mnm::reconstruction::combat
