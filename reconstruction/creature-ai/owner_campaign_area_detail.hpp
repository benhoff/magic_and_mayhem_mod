#pragma once

#include "owner_campaign_area.hpp"
#include "owner_campaign_numeric.hpp"
#include "../pathfinding/route_search.hpp"

namespace mnm::reconstruction::combat::campaign_detail {

inline int areaOffsetToward(int position, int target, int extent) {
  std::uint32_t delta = std::uint32_t(target) - std::uint32_t(position);
  const auto magnitude = signedWord(signedWord(delta) < 0 ? 0u - delta : delta);
  if (magnitude > extent / 2)
    delta = 0u - delta;
  const auto difference = signedWord(delta);
  return (difference > 0) - (difference < 0);
}

inline bool areaInRange(Cell first, Cell second, Extent dimensions, std::uint32_t range) {
  const auto dx = std::uint32_t(wrapped_difference(first.x, second.x, dimensions.x)) * 32u;
  const auto dy = std::uint32_t(wrapped_difference(first.y, second.y, dimensions.y)) * 32u;
  const auto dz = (std::uint32_t(first.z) - std::uint32_t(second.z)) * 16u;
  return int((dx * dx + dy * dy + dz * dz) >> 10) <= signedWord(range * range);
}

inline std::optional<Cell> findAreaTile(Cell target, Cell from, Extent dimensions,
                                        const std::function<CampaignAreaTile(Cell)> &tileAt) {
  auto aim = wrapped({signedWord(std::uint32_t(target.x) + areaOffsetToward(target.x, from.x, dimensions.x)),
                      signedWord(std::uint32_t(target.y) + areaOffsetToward(target.y, from.y, dimensions.y)),
                      target.z}, dimensions);
  for (int level = -1; level <= 1; ++level) {
    aim.z = signedWord(std::uint32_t(target.z) + level);
    if (aim.z < 1 || aim.z >= dimensions.z)
      continue;
    const auto tile = tileAt(aim);
    if (!tile.blocked && !tile.occupied && tile.terrain == 0 && tile.category != 16)
      return aim;
  }
  return std::nullopt;
}

inline std::optional<Cell> findAreaAim(Cell target, Cell from, Extent dimensions, std::uint32_t range,
                                       const std::function<CampaignAreaTile(Cell)> &tileAt) {
  const auto aim = findAreaTile(target, from, dimensions, tileAt);
  if (aim && areaInRange(wrapped(from, dimensions), *aim, dimensions, range))
    return aim;
  return std::nullopt;
}

inline Cell fineAreaAim(Cell aim, Cell offset) {
  return {signedWord(std::uint32_t(aim.x) * 32u + std::uint32_t(offset.x)),
          signedWord(std::uint32_t(aim.y) * 32u + std::uint32_t(offset.y)),
          signedWord(std::uint32_t(aim.z) * 16u + std::uint32_t(offset.z))};
}

} // namespace mnm::reconstruction::combat::campaign_detail
