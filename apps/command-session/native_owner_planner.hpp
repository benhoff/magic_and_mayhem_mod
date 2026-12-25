#pragma once
#include "native_providers.hpp"
#include <memory>
namespace mnm::command_session {
model::OwnerPlannerActor nativeOwnerPlannerActor(const Continuation &,
                                                 const NativeCreatureProfile &,
                                                 unsigned slot);
void prepareNativeOwnerPlanner(Continuation &, model::BrainInferenceModel,
                               unsigned owner, unsigned actor, unsigned seed,
                               std::array<float, 3> weights = {{1, 0, 1}},
                               int percent = 100);
NativeOwnerPlanner makeNativeOwnerSingleton(unsigned owner, unsigned actor,
                                            unsigned seed);
void validateNativeOwnerPlanner(const Continuation &, bool advancing = false);
void validateNativeOwnerGroupPlanner(const Continuation &,
                                     const NativeOwnerPlanner * = nullptr);
struct NativeStrategicEvaluatorServices {
  std::function<std::vector<NativeStrategicCandidate>(
      unsigned owner, const std::vector<unsigned> &members, bool isRoot)>
      evaluateCandidates;
  std::function<bool(unsigned owner, const std::vector<unsigned> &members)>
      blocksHostileKind6;
  std::optional<NativeStrategicCandidate> *bestCandidate = nullptr;
};
struct NativeOwnerProposalEvaluation {
  int *budget = nullptr;
  float bias = 0;
  const model::OwnerPreviousTask *old = nullptr;
  bool root = true, rejectOne = false, changed = false;
  const NativeStrategicEvaluatorServices *strategic = nullptr;
  bool rootHasPreviousTask = false;
};
struct NativeOwnerTaskExecution {
  const model::OwnerGroupTask &before, &after;
  const model::OwnerKnowledge &knowledge;
  const model::AutonomousWorld &world;
  const std::vector<unsigned> &members;
  const std::vector<int> &raw, &net, &threat;
  int tick = 0;
  unsigned owner = 0;
  int percent = 0, initialBudget = 0, finalBudget = 0;
  const model::OwnerSourceGroupResult &result;
};
struct NativeOwnerTaskVisit {
  bool cleanup = false, execute = false, continuing = false, plan = false;
  int *budget = nullptr;
  const NativeOwnerTaskVerifier *verifier = nullptr;
  NativeOwnerPlanner *summon = nullptr;
};
void updateNativeOwnerGroupPlanner(Continuation &,
                                   const NativeCreatureProfile &,
                                   model::OwnedCreatureCommands &,
                                   NativeOwnerProposalEvaluation * = nullptr,
                                   bool executeOnly = false,
                                   NativeOwnerTaskVisit * = nullptr);
void updateNativeOwnerPlanner(Continuation &, const NativeCreatureProfile &,
                              model::OwnedCreatureCommands &,
                              const NativeOwnerTaskVerifier & = {});
// Multi-hop PE32 regional A* probe results for campaign Brain.dat tasks
// (Kinds 8, 9, 11, 12, 13, 14), matching owner_campaign_candidates.cpp.
struct NativeCampaignTailMetrics {
  int travel = 0;       // Max per-member PE32 ownerTaskTravelTime across members
  int destDanger = 0;   // Mean per-member accumulated path danger (or dest danger)
  int startRisk = 0;    // Mean per-member origin region danger
  int maxPathRisk = 0;  // Maximum region danger encountered along probed path
  int nearestObsRadius = 10;
  int obsRadius = 0;
  bool usedRegionalProbe = false; // True when multi-hop regional A* reached destination
  bool reachable = true;          // False when regional A* proved destination unreachable
};
struct NativeCampaignScoreCache;
NativeCampaignTailMetrics probeNativeCampaignTailMetrics(
    const Continuation &, const NativeCreatureProfile &, unsigned owner,
    const std::vector<unsigned> &members, model::Cell destination,
    bool dangerPenalty = false, int expansionCap = 250,
    NativeCampaignScoreCache *cache = nullptr);
// Builds the 67-feature Brain.dat prefix for a campaign task, populating the
// 18 spells.cfg AI_* spell-weight features (ids 35..54, 57, 58) when loaded.
std::array<int, 67> buildNativeCampaignFeaturePrefix(
    const Continuation &, const NativeCreatureProfile &, unsigned owner,
    const std::vector<unsigned> &members, int lifetime,
    const std::vector<unsigned> &contextEnemySlots = {});
// Scoped read-only scratch cache for repeated scoreNativeCampaignTask() calls
// on the same Continuation/owner within a single candidate evaluation pass.
struct NativeCampaignScoreCache {
  struct Impl;
  std::unique_ptr<Impl> impl;
  NativeCampaignScoreCache();
  ~NativeCampaignScoreCache();
  NativeCampaignScoreCache(NativeCampaignScoreCache &&) noexcept;
  NativeCampaignScoreCache &operator=(NativeCampaignScoreCache &&) noexcept;
};
// Scores a campaign brain0 task (Kinds 8, 9, 11, 12, 13, 14) using the decoded
// Brain.dat model in profile.brainModels via inferOwnerTask + ownerTaskValue.
std::optional<float> scoreNativeCampaignTask(
    const Continuation &, const NativeCreatureProfile &, unsigned kind,
    unsigned owner, const std::vector<unsigned> &members,
    model::Cell destination, const std::vector<std::int32_t> &tailFeatures,
    int wzdPercent, const std::vector<unsigned> &contextEnemySlots = {},
    NativeCampaignScoreCache *cache = nullptr);
} // namespace mnm::command_session
