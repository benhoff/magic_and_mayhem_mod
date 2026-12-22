#pragma once
#include "pure_native_campaign.hpp"
#include <QString>
#include <cstdint>

namespace mnm::shell::campaign_detail {

inline QString difficultyDisplayName(int diff) {
  switch (diff) {
  case 0: return QStringLiteral("Initiate");
  case 1: return QStringLiteral("Apprentice");
  case 2: return QStringLiteral("Adept");
  case 3: return QStringLiteral("Wizard");
  default: return QStringLiteral("Initiate");
  }
}

inline std::uint32_t deterministicRegionSeed(const mnm::shell::CampaignRegionRecord &region,
                                             int difficulty) {
  return std::uint32_t(100u + region.realmIndex * 100u + region.regionNumber * 7u +
                       difficulty * 13u);
}

} // namespace mnm::shell::campaign_detail
