#pragma once
#include "native_owner_sources.hpp"
#include <optional>

namespace mnm::command_session::owner_sources_detail {

void retireOwnerSourceTask(
    NativeOwnerSources &s, unsigned task, bool discardQueued = false,
    const NativeStrategicSourceServices *strategic = nullptr);

std::optional<unsigned> wizardSourceActor(const Continuation &c, unsigned root);
bool isWizardControllerActor(const Continuation &c, unsigned slot);
int livingWizardSlotForOwner(const Continuation &c, int owner);
bool mixedOwnerBrainAdmitted(const Continuation &c, const NativeOwnerSources &s,
                             unsigned slot, bool ignoreFlag704 = false);

void restartGroupPlanning(NativeOwnerPlanner &p);
void synchronizeOwnerSources(Continuation &c);
void compactOwnerSourceStorage(Continuation &c);
void maintainOwnerBrainSources(
    Continuation &c,
    const NativeStrategicSourceServices *strategic = nullptr);

} // namespace mnm::command_session::owner_sources_detail
