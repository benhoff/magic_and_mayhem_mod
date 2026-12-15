#pragma once
#include "encounter.hpp"
#include "../../assets/persistence.hpp"
#include <array>
#include <optional>
#include <vector>

namespace mnm::encounter {

struct LoadedSpecies {
  unsigned type = 0;
  unsigned maximumHealth = 0;
  int bravery = 0;
  int roamRange = 0;
  int roamInterval = 0;
  cs::NativeCreatureType nativeType;
  std::array<int, 28> hth{};
  std::array<int, 28> stun{};
  std::array<int, 28> enemyRadius{};
  std::array<int, 28> allyRadius{};
  std::array<int, 28> retaliateThreshold{};
  reconstruction::combat::ContributionProfile credit;
};

LoadedSpecies loadOrdinarySpeciesProfile(const assets::Config &cfg,
                                         const assets::Config &hth,
                                         unsigned type,
                                         unsigned assetIndex,
                                         const assets::Animation &animation,
                                         unsigned defaultScalar = 720);

Profile decodeSpeciesSkirmishInputs(game::Bytes bytes);

} // namespace mnm::encounter
