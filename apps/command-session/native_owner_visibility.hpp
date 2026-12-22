#pragma once
#include "native_providers.hpp"
namespace mnm::command_session {
void prepareNativeOwnerVisibility(Continuation &,
                                  std::vector<model::SightDefinition>,
                                  model::VisionRelations sharing = {});
void updateNativeOwnerVisibility(Continuation &, const NativeCreatureProfile &);
// Dense phase-slot mapper compensating for dormant reserved wizard/guard prefix
// slots before the dynamic creature pool so Chaos.exe's slot-modulo cadences
// (0x52a780 phase20/phase90 and 0x52b540 visibility scan phase) align cleanly.
std::function<unsigned(unsigned)> nativePhaseSlotIndex(const Continuation &);
// Non-decaying Phase 23 FOW sight refresh (0x004f27a0): reveals newly visible
// actors after post-creature movement/spells without advancing scan.phase or
// double-decrementing visibility/observation-point timers.
void refreshNativeOwnerVisibilitySight(Continuation &, const NativeCreatureProfile &);
bool nativePointSight(const Continuation &, const NativeCreatureProfile &,
                      unsigned observer, model::Cell target);
bool nativeCellObservedByOwner(const Continuation &, const NativeCreatureProfile &,
                               int owner, model::Cell target);
} // namespace mnm::command_session
