#pragma once

#include "bot_casting_controller.hpp"
#include "bot_navigation.hpp"
#include "bot_squad_controller.hpp"
#include "bot_types.hpp"

#include <optional>
#include <set>
#include <vector>

namespace mnm::completion_bot {

// ---------------------------------------------------------------------------
// 1. Hoard-and-Burst Boss Window
// ---------------------------------------------------------------------------
struct BossHoardBurstPlan {
  bool hoardMana = false;           // Hold trickle casts & recharge on safe PoP until burst floor
  bool burstWindowActive = false;   // Unload rapid back-to-back casts (bypass slow pacing)
  bool popSpriteMidBurst = false;   // Aggressively consume inventory Mana Sprite during burst
  unsigned burstManaFloor = 0u;
  unsigned focusBossSlot = UINT32_MAX;
};

BossHoardBurstPlan assessBossHoardBurst(const enc::CampaignMissionSession &session,
                                        BotRuntimeState &state,
                                        const BotPolicy &policy,
                                        const SquadAssessment &squad,
                                        cs::model::Cell wizPos,
                                        unsigned curMana,
                                        unsigned maxMana,
                                        int nearestHostileDist);

// ---------------------------------------------------------------------------
// 2. Playguide Control & Counter Spells
//    Disenchant (43), Tangle Vine (35), Unsummon (60),
//    Totem of Life (69), Totem of Fear (91)
// ---------------------------------------------------------------------------
struct ControlSpellAction {
  unsigned spellId = 0u;
  std::optional<game::Handle> targetHandle;
  std::optional<game::Point> targetCell;
};

std::optional<ControlSpellAction> evaluatePlayguideControlCast(
    const enc::CampaignMissionSession &session,
    const BotRuntimeState &state,
    const BotPolicy &policy,
    cs::model::Cell wizPos,
    unsigned curMana,
    unsigned maxMana,
    unsigned controlUsed,
    unsigned controlLimit,
    const std::set<unsigned> &curHostiles,
    const std::vector<unsigned> &playerSummons,
    const std::set<unsigned> &protectedKeySlots,
    bool rechargingMana,
    const std::vector<cs::model::Cell> &powerPoints);

// ---------------------------------------------------------------------------
// 3. Trigger-Order / Pre-Aggro Staging
// ---------------------------------------------------------------------------
struct PreAggroStagingPlan {
  bool shouldDeferTrigger = false;      // Defer hostility-flipping artifact/trigger & stage first
  bool preferBossBeforeRescue = false;  // Kill active hostile boss before escort-rescue triggers
  std::set<std::int32_t> guardedArtifactIds;
  std::size_t dormantWizardCount = 0u;
};

PreAggroStagingPlan assessPreAggroStaging(const enc::CampaignMissionSession &session,
                                          const assets::ScenarioScript &script,
                                          std::int32_t difficulty,
                                          BotRuntimeState &state,
                                          const BotPolicy &policy,
                                          unsigned curMana,
                                          unsigned maxMana,
                                          std::size_t combatSummonCount,
                                          bool hasActiveHostileBoss);

// ---------------------------------------------------------------------------
// 4. Usable Mission Artifacts (exact PE32 objects.cfg dispatch kinds)
// ---------------------------------------------------------------------------
struct TacticalArtifactChoice {
  unsigned inventoryIndex = 0u;
  unsigned artifactKind = 0u;
  int priority = 0;
};

std::optional<TacticalArtifactChoice> chooseTacticalArtifactActivation(
    const enc::CampaignMissionSession &session,
    const BotRuntimeState &state,
    const BotPolicy &policy,
    cs::model::Cell wizPos,
    unsigned curMana,
    unsigned maxMana,
    unsigned controlUsed,
    unsigned controlLimit,
    const std::set<unsigned> &curHostiles,
    const std::vector<unsigned> &combatSummons,
    bool burstWindowActive);

} // namespace mnm::completion_bot
