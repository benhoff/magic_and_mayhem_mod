#pragma once
#include "encounter_profile.hpp"
#include "../../assets/persistence.hpp"
#include <array>
#include <optional>
#include <vector>

namespace mnm::encounter {

LoadedSpecies loadSpeciesProfile(const assets::Config &cfg,
                                 const assets::Config &hth,
                                 unsigned type,
                                 unsigned assetIndex,
                                 const assets::Animation &animation,
                                 unsigned defaultScalar = 720);

LoadedSpecies loadOrdinarySpeciesProfile(const assets::Config &cfg,
                                         const assets::Config &hth,
                                         unsigned type,
                                         unsigned assetIndex,
                                         const assets::Animation &animation,
                                         unsigned defaultScalar = 720);

void applyLoadedSpeciesToActor(cs::Continuation &c,
                               unsigned slot,
                               int owner,
                               const LoadedSpecies &sp);

Profile decodeSpeciesSkirmishInputs(game::Bytes bytes);

} // namespace mnm::encounter
