#pragma once
#include "native_owner_sources.hpp"

namespace mnm::command_session {
void prepareNativeMixedDefence(Continuation &, model::BrainInferenceModel);
void validateNativeOwnerDefence(const Continuation &);
void maintainNativeOwnerDefence(Continuation &);
void planNativeOwnerDefence(Continuation &, const NativeCreatureProfile &, int &);
bool executeNativeOwnerDefence(Continuation &, model::OwnedCreatureCommands &, int &);
} // namespace mnm::command_session
