#pragma once
#include "../../reconstruction/creature-ai/owner_task6_feature_inputs.hpp"
#include "native_owner_planner.hpp"
#include <vector>

namespace mnm::command_session::group_planner_detail {

model::OwnerTask6FeatureWorld buildNativeTaskFeatureWorld(
    const Continuation &c, const NativeCreatureProfile &p,
    unsigned observerOwner);

model::OwnerTask6ResourceActor buildNativeTaskResourceActor(
    const Continuation &c, unsigned slot, unsigned observerOwner);

NativeStrategicOrder *findActiveStrategicOrderForMembers(
    Continuation &c, const std::vector<unsigned> &members);

bool hasActiveStrategicOrderForMembers(const Continuation &c,
                                       const std::vector<unsigned> &members);

float competingStrategicFloor(const Continuation &c,
                              const NativeCreatureProfile &p, unsigned owner,
                              const std::vector<unsigned> &members,
                              model::Cell targetPos);

std::vector<float> inferCachedNativeBrainModel(
    const model::BrainInferenceModel &model, const std::int32_t *features,
    std::size_t count);

} // namespace mnm::command_session::group_planner_detail
