#pragma once

#include "bot_types.hpp"

#include <set>

namespace mnm::completion_bot {

int spellAoESplashRadius(unsigned spellId);

bool isTargetMagicImmune(const enc::CampaignMissionSession &session, unsigned targetSlot);

bool hasElevationLineOfSight(cs::model::Cell casterPos,
                             cs::model::Cell targetPos,
                             int maxDz = 2);

// Checks whether an AoE spell aimed at `aimCell` would splash Cornelius,
// any protected allied KeyCharacter, or >= 2 player summons.
bool isAoESafeFromFriendlyFire(const enc::CampaignMissionSession &session,
                               cs::model::Cell aimCell,
                               unsigned spellId,
                               const std::set<unsigned> &protectedKeySlots);

// Single safety & efficacy gate for offensive casts (friendly-fire + immunity + elevation).
bool canSafelyCastOffensiveSpell(const enc::CampaignMissionSession &session,
                                 const BotPolicy &policy,
                                 unsigned spellId,
                                 unsigned targetSlot,
                                 cs::model::Cell casterPos,
                                 const std::set<unsigned> &protectedKeySlots,
                                 int maxDz = 3);

} // namespace mnm::completion_bot
