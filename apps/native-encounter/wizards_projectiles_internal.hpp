#pragma once
#include "wizards_internal.hpp"
#include "../../game/simulation/pe32_ballistic_solver.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <stdexcept>

namespace mnm::encounter::projectile_detail {

inline constexpr int kCollisionNeighbors[27][3] = {
    {0, 0, 0},   {0, -1, 0},  {1, -1, 0},  {1, 0, 0},   {1, 1, 0},   {0, 1, 0},
    {-1, 1, 0},  {-1, 0, 0},  {-1, -1, 0}, {0, 0, 1},   {0, -1, 1},  {1, -1, 1},
    {1, 0, 1},   {1, 1, 1},   {0, 1, 1},   {-1, 1, 1},  {-1, 0, 1},  {-1, -1, 1},
    {0, 0, -1},  {0, -1, -1}, {1, -1, -1}, {1, 0, -1},  {1, 1, -1},  {0, 1, -1},
    {-1, 1, -1}, {-1, 0, -1}, {-1, -1, -1}};

inline std::int64_t signedEffectWord(std::uint32_t n) {
  return n <= 0x7fffffffu ? std::int64_t(n) : std::int64_t(n) - 0x100000000ll;
}

inline std::int32_t signedEffectBits(std::uint32_t n) {
  return n < 0x80000000u ? std::int32_t(n)
                         : std::int32_t(std::int64_t(n) - 0x100000000ll);
}

inline unsigned wrapEffectCoord(std::uint32_t n, unsigned period,
                                const char *why) {
  auto value = signedEffectWord(n);
  if (value < -std::int64_t(period) || value >= 2 * std::int64_t(period))
    throw std::invalid_argument(why);
  if (value < 0)
    value += period;
  if (value >= period)
    value -= period;
  return unsigned(value);
}

inline bool nearEffectCell(std::array<unsigned, 3> a, std::array<unsigned, 3> b,
                           unsigned w, unsigned h) {
  auto delta = [](unsigned x, unsigned y) { return x > y ? x - y : y - x; };
  const auto dx = delta(a[0], b[0]), dy = delta(a[1], b[1]);
  return std::min(dx, w - dx) <= 1 && std::min(dy, h - dy) <= 1 &&
         delta(a[2], b[2]) <= 1;
}

inline bool terrainSubcellOccupied(const Profile &profile, unsigned terrain,
                                   std::array<unsigned, 3> local) {
  const auto byte = std::to_integer<std::uint8_t>(
      profile.native.terrain[terrain].unknown_00[local[1] + local[2] * 8]);
  return (byte & (0x80u >> local[0])) != 0;
}

game::Pe32VoxelSolidProbe makeProjectileVoxelProbe(
    const cs::Continuation &c, const Profile &profile,
    unsigned excludeSource = UINT32_MAX, unsigned excludeTarget = UINT32_MAX);

game::Pe32BallisticCreatureProbe makeBallisticCreatureProbe(
    const cs::Continuation &c, unsigned excludeSource, unsigned excludeTarget,
    game::Pe32IntVec3 aim);

} // namespace mnm::encounter::projectile_detail
