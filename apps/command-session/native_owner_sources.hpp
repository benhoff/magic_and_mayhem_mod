#pragma once
#include "native_owner_planner.hpp"
namespace mnm::command_session {
std::vector<unsigned> nativeOwnerSourceActors(const NativeOwnerPlanner &);
std::vector<unsigned> nativeMixedGroupMembers(const Continuation &);
void prepareNativeOwnerSources(Continuation &, bool allOwners = false);
void prepareNativeMixedAutomaticSources(Continuation &, bool allowSplits = true,
                                        bool expandedPool = false);
void updateNativeWorldPlannerSources(Continuation &);
bool nativeWorldSummonAvailable(const Continuation &, unsigned slot);
void reuseNativeWorldSummon(Continuation &, const Continuation &initial,
                           unsigned slot);
struct NativeWizardSourceServices {
  std::function<void()> cleanup;
  std::function<void(unsigned actor, int &budget)> plan;
  std::function<std::vector<unsigned>()> tasks;
  std::function<void(unsigned serial, int &budget)> execute;
};
void updateNativeOwnerBrain(Continuation &, const NativeCreatureProfile &,
                            model::OwnedCreatureCommands &,
                            const NativeOwnerTaskVerifier & = {},
                            const NativeWizardSourceServices * = nullptr);
void enableAutomaticOwnerSources(Continuation &);
void validateNativeOwnerSources(const Continuation &, bool advancing = false);
void updateNativeOwnerSources(Continuation &, const NativeCreatureProfile &,
                              model::OwnedCreatureCommands &,
                              const NativeOwnerTaskVerifier & = {});
// Explicit topology commits for a previously selected proposal. No authored
// score can silently stand in for original423590 proposal generation.
void splitNativeOwnerSource(Continuation &, unsigned source,
                            const std::vector<unsigned> &movedLeaves);
void mergeNativeOwnerSources(Continuation &, unsigned left, unsigned right);
} // namespace mnm::command_session
