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
// Exact Chaos.exe 0x0040E6CA..0x0040E6E8 Place-of-Power / map observation-point
// fog-of-war intel query (populated by 0x0052B8A0 / 0x004F38D0 inside
// updateNativeOwnerVisibility). Returns std::nullopt if unseen, -1 if last
// observed unoccupied, or the last observed holder owner (0..7).
std::optional<int> nativeObservedPowerPointHolder(const Continuation &,
                                                  std::size_t pointIndex,
                                                  int observerOwner);
// Exact Chaos.exe 0x00534490 (MagicMist::HasMist) live cell query &
// 0x006becc6 (SPELL_77.Data1 = 100) sight-ray attenuation penalty.
bool nativeCellHasMagicMist(const Continuation &, model::Cell);
unsigned nativeMagicMistSightAttenuation(const Continuation &);
} // namespace mnm::command_session
