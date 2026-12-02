#pragma once

#include "owner_campaign_numeric.hpp"

#include <functional>

namespace mnm::reconstruction::combat {

struct CampaignEffectRayServices {
  // The line stepper and attenuation operate in the effect grid, centered at (9, 9, 9).
  std::function<void(Cell from, Cell goal)> beginRay;
  std::function<Cell(Cell current)> stepRay;
  std::function<int(Cell from, Cell to, int power)> attenuate;
};

namespace campaign_detail {

inline int effectRayOffset(int coordinate, int aim, int extent) {
  auto delta = std::uint32_t(coordinate) - std::uint32_t(aim);
  const auto distance = signedWord(signedWord(delta) < 0 ? 0u - delta : delta);
  if (distance > extent / 2)
    delta = signedWord(delta) > 0 ? delta - std::uint32_t(extent) : delta + std::uint32_t(extent);
  return signedWord(9u + delta);
}

template <class Ray>
int effectExposure(Cell position, std::uint32_t coarseHeight, Cell aim, Extent dimensions,
                          std::uint32_t initialPower, const Ray &ray) {
  Cell current{9, 9, 9};
  const Cell goal{effectRayOffset(position.x, aim.x, dimensions.x),
                  effectRayOffset(position.y, aim.y, dimensions.y),
                  signedWord(9u + (coarseHeight >> 1) + std::uint32_t(position.z) - std::uint32_t(aim.z))};
  ray.beginRay(current, goal);
  int power = signedWord(initialPower);
  while (!(current == goal) && power > 0) {
    const Cell next = ray.stepRay(current);
    power = ray.attenuate(current, next, power);
    current = next;
  }
  return power;
}

} // namespace campaign_detail
} // namespace mnm::reconstruction::combat
