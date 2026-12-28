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
struct NativeStrategicSourceServices {
  // Evaluate all valid Kind 7-14 candidates for a proposed member group
  // (unchanged stage 0, merged stage 2, or split stage 4).
  std::function<std::vector<NativeStrategicCandidate>(
      unsigned owner, const std::vector<unsigned> &members, bool isRoot)>
      evaluateCandidates;
  // True when proposed members are stationed on a PoP and must not abandon
  // it for Kind 6 Hostile (matching Chaos.exe offSpecialCells).
  std::function<bool(unsigned owner, const std::vector<unsigned> &members)>
      blocksHostileKind6;
  // True when an active source should not be absorbed as a merge partner
  // (e.g., holding a PoP or in Kind 12/13 emergency).
  std::function<bool(unsigned source, unsigned owner,
                     const std::vector<unsigned> &members)>
      blocksMergePartner;
  // True when a multi-member squad (size >= 2) benefits from splitting
  // (e.g., one member stationed on a PoP while another is free, or multiple
  // distinct PoP/item/combat objectives).
  std::function<bool(unsigned source, unsigned owner,
                     const std::vector<unsigned> &members)>
      prefersSplit;
  // Cleanup invalid/completed strategic orders and return any completed
  // unified serials plus any source roots requiring immediate replanning.
  std::function<void(std::vector<unsigned> &completedSerials,
                     std::vector<unsigned> &urgentRoots)>
      cleanup;
  // Install a winning Kind 7-14 task bound to ownerSources' unified serial.
  std::function<void(unsigned source, unsigned owner,
                     const std::vector<unsigned> &members, unsigned serial,
                     const NativeStrategicCandidate &candidate)>
      installTask;
  // Execute one tick of the active Kind 7-14 task with this unified serial.
  // Returns true if continuing, false if completed.
  std::function<bool(unsigned serial, int &budget)> executeTask;
  // True if serial belongs to an active Kind 7-14 strategic order.
  std::function<bool(unsigned serial)> hasTask;
  // Retire/remove the Kind 7-14 order bound to serial (on retire/merge/split/replace).
  std::function<void(unsigned serial)> retireTask;
  // Optional injected/legacy active strategic order task for source (if not yet
  // bound to activeSerial, e.g., manually inserted test orders).
  std::function<std::optional<model::OwnerPreviousTask>(unsigned source)>
      injectedOrderTask;
  // Optional Chaos.exe 0x00423a18..0x00423a5c (AIRandomness) roll against the
  // shared OwnerBrain PRNG (0x006a29d8) at the start of a Brain 0 root search.
  std::function<bool(unsigned owner, model::RandomState &rng)> rollWeighted;
};
struct NativeWizardSourceServices {
  std::function<void()> cleanup;
  std::function<void(unsigned actor, int &budget)> plan;
  std::function<std::vector<unsigned>()> tasks;
  std::function<void(unsigned serial, int &budget)> execute;
  std::optional<NativeStrategicSourceServices> strategic;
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
