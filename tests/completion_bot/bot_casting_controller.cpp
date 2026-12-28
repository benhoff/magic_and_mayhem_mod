#include "bot_casting_controller.hpp"

#include <algorithm>
#include <cmath>

namespace mnm::completion_bot {

int spellAoESplashRadius(unsigned spellId) {
  switch (spellId) {
  case 34u: // Meteor
  case 59u: // Super Fireball
  case 65u: // Pestilence
    return 4;
  case 58u: // Fire
  case 62u: // Fireball
  case 63u: // Plague / Blast
    return 3;
  case 35u: // Tangle Vine
    return 2;
  default:
    return 0;
  }
}

bool isTargetMagicImmune(const enc::CampaignMissionSession &session, unsigned targetSlot) {
  const auto &c = session.continuation();
  return targetSlot < c.execution.size() && c.execution[targetSlot].mitigation90 > 0u;
}

bool hasElevationLineOfSight(cs::model::Cell casterPos,
                             cs::model::Cell targetPos,
                             int maxDz) {
  return std::abs(casterPos.z - targetPos.z) <= maxDz;
}

bool isAoESafeFromFriendlyFire(const enc::CampaignMissionSession &session,
                               cs::model::Cell aimCell,
                               unsigned spellId,
                               const std::set<unsigned> &protectedKeySlots) {
  const int radius = spellAoESplashRadius(spellId);
  if (radius <= 0)
    return true;
  const auto &c = session.continuation();
  const auto dims = c.world.dimensions;

  if (!c.world.creatures.empty() && isLiving(c.world.creatures[0])) {
    const auto wizPos = c.world.creatures[0].ai.position;
    if (chebDistXY(wizPos, aimCell, dims) <= radius + 1 && std::abs(wizPos.z - aimCell.z) <= 2)
      return false;
  }

  unsigned alliedSummonsInSplash = 0u;
  for (unsigned i = 1u; i < c.world.creatures.size(); ++i) {
    const auto &cr = c.world.creatures[i];
    if (!isLiving(cr))
      continue;
    const bool isAllied =
        (cr.ai.owner == 0) ||
        (cr.ai.owner > 0 && cr.ai.owner < 8 && c.world.relation[0][unsigned(cr.ai.owner)] != 0);
    if (!isAllied)
      continue;
    const int dXY = chebDistXY(cr.ai.position, aimCell, dims);
    const int dz = std::abs(cr.ai.position.z - aimCell.z);
    if (protectedKeySlots.count(i) > 0u) {
      if (dXY <= radius + 1 && dz <= 2)
        return false;
    } else if (cr.ai.owner == 0 && dXY <= radius && dz <= 2) {
      ++alliedSummonsInSplash;
      if (alliedSummonsInSplash >= 2u)
        return false;
    }
  }
  return true;
}

bool canSafelyCastOffensiveSpell(const enc::CampaignMissionSession &session,
                                 const BotPolicy &policy,
                                 unsigned spellId,
                                 unsigned targetSlot,
                                 cs::model::Cell casterPos,
                                 const std::set<unsigned> &protectedKeySlots,
                                 int maxDz) {
  const auto &c = session.continuation();
  if (targetSlot >= c.world.creatures.size())
    return false;
  const auto &tgt = c.world.creatures[targetSlot];
  if (!isLiving(tgt))
    return false;

  if (policy.skipImmuneBossCasts && isTargetMagicImmune(session, targetSlot))
    return false;

  if (policy.enableFriendlyFireGuard) {
    if (!hasElevationLineOfSight(casterPos, tgt.ai.position, maxDz))
      return false;
    if (!isAoESafeFromFriendlyFire(session, tgt.ai.position, spellId, protectedKeySlots))
      return false;
  }
  return true;
}

} // namespace mnm::completion_bot
