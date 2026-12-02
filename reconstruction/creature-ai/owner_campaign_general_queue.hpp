#pragma once

#include "owner_campaign_tasks.hpp"

#include <map>
#include <set>
#include <utility>

namespace mnm::reconstruction::combat {

struct CampaignGeneralSlot {
  unsigned kind = 0;
  CampaignTaskId evaluator = 0;
};

struct CampaignInstalledTask {
  CampaignGeneralSlot slot;
  CampaignTaskId source = 0;
  unsigned owner = 0;
  int started = 0, expires = 0;
  float score = 0, baseline = 0;
  bool complete = false, installed = false, weighted = false;
};

struct CampaignGeneralStorage {
  std::uint32_t nextSerial = 0;
  std::map<std::uint32_t, CampaignInstalledTask> tasks;
  std::map<CampaignTaskId, std::uint32_t> sourceTasks;
};

struct CampaignGeneralInstallServices {
  std::function<int(CampaignTaskId evaluator)> lifetime;
  std::function<unsigned(CampaignTaskId source, unsigned traversalMode)> sourceOwner;
  std::function<std::optional<std::pair<int, int>>(unsigned owner)> outcomes;
  std::function<std::optional<CampaignGeneralSlot>(CampaignGeneralSlot)> factory;
};

struct CampaignGeneralInstallResult {
  std::uint32_t serial;
  std::optional<unsigned> freshKind;
};

CampaignGeneralInstallResult installCampaignGeneralTask(CampaignGeneralStorage &,
    std::optional<CampaignGeneralSlot> &slot, CampaignTaskId source, int tick,
    bool weighted, float score, const CampaignGeneralInstallServices &);

enum class CampaignGeneralPhase { primary, primaryNext, secondary, secondaryNext };
enum class CampaignGeneralResult { idle, yielded, unavailable, installed, installedWithoutEvaluator };

struct CampaignGeneralQueue {
  std::vector<std::optional<CampaignGeneralSlot>> evaluators;
  std::size_t selected = 0;
  CampaignGeneralPhase phase = CampaignGeneralPhase::primary;
  bool restart = true, weighted = false, keepSnapshot = false;
  float score = 0;
  std::vector<CampaignTaskId> firstSpecialized, secondSpecialized;
  std::set<CampaignTaskId> pendingRoots;
  CampaignGeneralStorage storage;
};

struct CampaignGeneralActor {
  unsigned owner = 0, kind = 0;
  bool wizardTransformed = false;
};

struct CampaignGeneralServices {
  unsigned traversalMode = 0;
  std::function<std::vector<CampaignTaskId>(CampaignTaskId source, unsigned mode)> members;
  std::function<CampaignGeneralActor(CampaignTaskId)> actor;
  std::function<std::optional<CampaignTaskId>(unsigned owner)> commander;
  std::function<bool(CampaignTaskId commander)> distressed;
  std::function<void(CampaignGeneralSlot, CampaignTaskId source, unsigned owner, int tick,
                     bool allowWizardGroup)> prepare;
  std::function<std::optional<float>(CampaignGeneralSlot, int tick, int &budget)> next;
  std::function<void(CampaignGeneralSlot)> save, discard;
  std::function<void()> swapSnapshot;
  CampaignGeneralInstallServices installation;
};

CampaignGeneralResult advanceCampaignGeneralQueue(CampaignGeneralQueue &, const CampaignTaskSource &,
    int tick, int &budget, const CampaignGeneralServices &);

} // namespace mnm::reconstruction::combat
