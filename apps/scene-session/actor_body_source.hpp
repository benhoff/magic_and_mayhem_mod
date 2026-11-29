#pragma once
#include "source_snapshot.hpp"

namespace mnm::scene {
// Display-only Redcap body exchange. Actor order is submission order.
// The caller supplies the accepted map dimensions and host resource profiles.
SceneSourceSnapshot decodeActorBodyFrame(
    const assets::Bytes &, game::Point dimensions,
    const std::vector<SceneTypeProfile> &);
} // namespace mnm::scene
