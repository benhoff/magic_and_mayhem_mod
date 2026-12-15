#pragma once
#include "encounter.hpp"
#include "../../assets/persistence.hpp"
#include <array>
#include <optional>
#include <vector>

namespace mnm::encounter {

LoadedSpecies loadOrdinarySpeciesProfile(const assets::Config &cfg,
                                         const assets::Config &hth,
                                         unsigned type,
                                         unsigned assetIndex,
                                         const assets::Animation &animation,
                                         unsigned defaultScalar = 720);

Profile decodeSpeciesSkirmishInputs(game::Bytes bytes);

} // namespace mnm::encounter
