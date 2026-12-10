#pragma once
#include "native_owner_sources.hpp"

namespace mnm::command_session {
void prepareNativeMixedRetreat(Continuation &, model::BrainInferenceModel);
void validateNativeOwnerRetreat(const Continuation &);
void maintainNativeOwnerRetreat(Continuation &);
void planNativeOwnerRetreat(Continuation &, const NativeCreatureProfile &, int &);
bool executeNativeOwnerRetreat(Continuation &, model::OwnedCreatureCommands &, int &);
} // namespace mnm::command_session
