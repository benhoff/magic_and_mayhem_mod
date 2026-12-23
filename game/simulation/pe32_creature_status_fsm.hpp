#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace mnm::game::simulation {

// Pure-native static PE32 implementation of:
//   - Creature::UpdateStatusAndTimers (0x00509e50..0x0050a8cf)
//   - Creature::TickDiseaseOrPoison   (0x00507cd0..0x00507ee5)
//   - chaos.cfg PoisonDelay / MRDelay clamps (0x004e7c00..0x004e7d16)
//   - Creature::CanFireRanged         (0x0050a8d0..0x0050a92b)
//   - Creature::GetBehaviorHandler / SetBehaviorState / Reset (0x0050a930..0x0050ab2f)
// recovered from Chaos.exe (40209ca7).
//
// Authoritative references:
//   - research/runtime/pe32-creature-status-fsm.md
//   - tools/verify-pe32-creature-status-fsm.py (28 .text anchors, 16 FSM handlers)
//
// Scope boundary: static PE32 formula implementation and pure-native headless
// verification only; live_equivalence and live_replacement remain unpromoted.

inline constexpr std::int32_t kPe32WraithSpeciesId = 13;          // 0x0d (innate invisibility)
inline constexpr std::int32_t kPe32DragonSpeciesId = 18;          // 0x12 (airborne ranged block)
inline constexpr std::int32_t kPe32OrnithopterSpecialKind = 3;    // +0x7cd == 3

inline constexpr std::int32_t kPe32ManaGenDelayDefault = 5;       // 0x005e1904
inline constexpr std::int32_t kPe32ManaPerPulseDefault = 5;       // 0x005e1908 (shifted << 8 fp8)
inline constexpr std::int32_t kPe32PoisonDelayDefault = 5;        // [POISON_POINTS] PoisonDelay missing default
inline constexpr std::int32_t kPe32PoisonDelayMax = 25;           // 0x19 clamp ceiling
inline constexpr std::int32_t kPe32MrRecoveryDelayMissingDefault = 30; // 0x1e missing default
inline constexpr std::int32_t kPe32MrRecoveryDelayMax = 25;       // 0x19 clamp ceiling (60; -> 25)

inline constexpr std::uint32_t kPe32PestilenceTickInterval = 50u; // 0x32 (+0x118 reload)
inline constexpr std::uint32_t kPe32PestilenceSoundId = 713u;     // 0x2c9 (SPELL_65.SpellBoxSound)
inline constexpr std::uint32_t kPe32LucifersFarewellSoundId = 719u; // 0x2cf
inline constexpr std::uint32_t kPe32OrnithopterLoopSoundId = 750u;  // 0x2ee
inline constexpr std::uint32_t kPe32OrnithopterStopSoundId = 753u;  // 0x2f1

inline constexpr std::int32_t kPe32InvisWarningTick = 20;         // 0x14 (PRINTFX 3 -> 6)
inline constexpr std::int32_t kPe32IllusionDecayStep = 5;         // -5/tick
inline constexpr std::int32_t kPe32IllusionWarningThreshold = 30; // 0x1e
inline constexpr std::int32_t kPe32PetrifyPermanentSentinel = -1; // +0x8cd 1 -> -1
inline constexpr std::size_t kPe32OwnerVisibilitySlots = 8u;      // +0xe0b[0..7]
inline constexpr std::uint32_t kPe32FsmStateCount = 16u;          // states 1..16

// Static PRINTFX IDs referenced by UpdateStatusAndTimers
inline constexpr std::int32_t kPe32PrintFxSloth = 1;
inline constexpr std::int32_t kPe32PrintFxInvisibility = 3;
inline constexpr std::int32_t kPe32PrintFxHexPendant = 4;
inline constexpr std::int32_t kPe32PrintFxIronSkin = 5;
inline constexpr std::int32_t kPe32PrintFxInvisWarnOrBloodLust = 6;
inline constexpr std::int32_t kPe32PrintFxPetrify = 8;
inline constexpr std::int32_t kPe32PrintFxSalamanderSkin = 15;    // 0x0f
inline constexpr std::int32_t kPe32PrintFxAmuletProtection = 16;  // 0x10

// 16-state Creature AI behavioral FSM (+0x5ec) plus state 0 reset handler (0x0050ab10)
enum class Pe32BehaviorState : std::uint32_t {
    DefaultReset = 0,
    IdleAlertScan = 1,
    MoveOrCast = 2,
    MeleeChase = 3,
    RangedAttack = 4,
    DeathCorpse = 5,
    AnimAction0D = 6,
    AnimAction06 = 7,
    StunHitReact0E = 8,
    GuardEngage = 9,
    WanderPatrol = 10,
    SubStateDispatch = 11,
    NullInert = 12,
    MoveToWaypoint = 13,
    InterruptTransition = 14,
    AnimAction17 = 15,
    AnimAction18PostDeath = 16,
};

struct Pe32StatusTickConfig {
    std::int32_t manaGenDelay = kPe32ManaGenDelayDefault;
    std::int32_t manaPerPulse = kPe32ManaPerPulseDefault;
    std::int32_t poisonDelay = 4;       // installed chaos.cfg PoisonDelay = 4
    std::int32_t mrRecoveryDelay = 25;  // installed chaos.cfg MRDelay = 60; clamped to 25
    std::int32_t spell58FireData1 = 10; // SPELL_58 Data1 = 10
    std::int32_t spell65Strength = 15;  // SPELL_65 SpellStrength = 15
    std::int32_t spell65Damage = 10;    // SPELL_65 Damage = 10
    std::int32_t spell79Duration = 1;   // SPELL_79 Duration = 1
    std::int32_t spell80Strength = 60;  // SPELL_80 SpellStrength = 60
};

struct Pe32CreatureSpeciesTraits {
    std::int32_t speciesId = 0;       // +0xa8
    std::int32_t tileSizeXY = 1;      // species+0x08 (1 or 2)
    bool canFly = false;              // species+0x3c
    std::int32_t fireRange = 0;       // species+0x34
    std::int32_t magicResist = 50;    // species+0x28
    std::int32_t immuneSystem = 2;    // species+0x2c
    std::int32_t intelligence = 50;   // species+0x14
    std::int32_t burnDamage = 9;      // 0x006a652d + speciesId * 0x5c9
};

struct Pe32CreatureStatusState {
    bool alive = true;                             // +0xe4 != 0
    bool active = true;                            // +0x04 != 0 (cleared on death/despawn)
    bool invulnerableDamageFlag = false;           // +0xf8 != 0
    std::int32_t ownerWizardId = 0;                // +0x174 (-1 = none)
    bool ownerHasBoundWizard = true;               // ownerTable[owner]+0x0c != -1 (0x00509ff6)
    std::int32_t ownerWizardManaFp8 = 0;           // wizard+0xe8 (fp8) prior to PoP pulse
    std::int32_t ownerManaSpriteChargeTotal = 0;   // sum of 42 inventory slots with type==0x13 (0x0050a060)

    // Buff & spell timers
    std::int32_t invisTicks = 0;                   // +0x8c
    std::int32_t ironSkinTicks = 0;                // +0x90
    std::int32_t bloodLustTicks = 0;               // +0x94
    bool popManaActive = false;                    // +0xfc != 0
    std::uint32_t popNextTick = 0;                 // +0x100

    bool pestilenceActive = false;                 // +0x114 != 0
    std::uint32_t pestilenceNextTick = 0;          // +0x118
    std::int32_t pestilenceSourceHandle = -1;      // +0x11c

    std::int32_t illusionLifespan = 0;             // +0xcff
    bool illusionFadeWarned = false;               // +0x750 != 0

    std::int32_t burnTicks = 0;                    // +0x744
    std::int32_t burnSubTimer = 0;                 // +0x748
    std::int32_t burnSourceHandle = -1;            // +0x74c
    std::int32_t heatCounter = 0;                  // +0xddf
    std::int32_t formMode = 0;                     // +0xa0 (== 2 triggers stun +0x9c on burn)
    bool stunFlag = false;                         // +0x9c

    std::int32_t earthbindTicks = 0;               // +0x110
    bool canFlyNow = false;                        // +0x104
    bool airborne = false;                         // +0x108
    std::int32_t flightSuppressFlag = 0;           // +0x71c (cleared on earthbind expiry)
    std::int32_t specialKind = 0;                  // +0x7cd (3 = Ornithopter)

    std::int32_t hasteTicks = 0;                   // +0x778
    std::int32_t slothTicks = 0;                   // +0x77c
    std::int32_t fearTicks = 0;                    // +0x780
    std::int32_t levitateTicks = 0;                // +0x798
    bool levitateBlockedFlag = false;              // +0x723

    std::int32_t hexPendantTicks = 0;              // +0x821
    std::int32_t amuletProtectionTicks = 0;        // +0x8c5
    std::int32_t salamanderSkinTicks = 0;          // +0x8c9
    std::int32_t petrifyTicks = 0;                 // +0x8cd (1 -> -1 permanent stone)

    bool lucifersFarewellActive = false;           // +0x78c != 0
    std::uint32_t lucifersFarewellNextTick = 0;    // +0x790

    std::int32_t gauntletMightTicks = 0;           // +0x81d
    std::int32_t glassesVisionTicks = 0;           // +0x819
    std::int32_t meleeCooldownTicks = 0;           // +0x660

    std::int32_t ornithopterFuel = 0;              // +0x809

    std::int32_t poisonPoints = 0;                 // +0x8d5
    std::uint32_t poisonNextTick = 0;              // +0x8d9
    std::int32_t poisonSourceHandle = -1;          // +0x8dd

    std::int32_t currentMagicResist = 50;          // +0x84
    std::uint32_t mrNextTick = 0;                  // +0x8e1

    // Ranged & FSM fields
    std::uint32_t nextRangedTick = 0;              // +0x160
    bool rangedBlockFlag = false;                  // +0x164 != 0
    bool actionLocked = false;                     // +0x618 != 0
    Pe32BehaviorState currentState = Pe32BehaviorState::IdleAlertScan; // +0x5ec
    Pe32BehaviorState pendingState = Pe32BehaviorState::DefaultReset;  // +0x5f0
    std::uint32_t activeHandlerVa = 0x0050ACB0u;   // +0x5f4

    bool dirtyFlag = false;                        // +0x92e
    std::array<std::uint32_t, kPe32OwnerVisibilitySlots> ownerVisibilityAge{}; // +0xe0b
};

struct Pe32PestilenceNeighbor {
    bool alreadyInfected = false;
    std::int32_t prngRoll = 0; // (prng() & 0x7fffffff) % 100 in [0, 99]
};

struct Pe32PestilenceOutcome {
    bool cured = false;
    std::int32_t damageDealt = 0;
    std::int32_t stayInfectedChance = 0;
    std::int32_t spreadChance = 0;
    std::uint32_t neighborSlotCount = 8; // 12 if TileSizeXY == 2, else 8
    std::vector<std::size_t> newlyInfectedIndices;
    std::uint32_t nextTick = 0;
};

struct Pe32DamageEvent {
    std::int32_t amount = 0;       // positive HP damage (applied as -amount in Chaos.exe)
    std::int32_t sourceHandle = -1;
    std::uint8_t sourceKind = 0;   // 1 = Pestilence, 2 = Burn, 3 = Lucifer's Farewell, 4 = Venom
};

struct Pe32StatusTickEvents {
    std::vector<std::int32_t> addedPrintFx;
    std::vector<std::int32_t> removedPrintFx;
    std::vector<std::uint32_t> triggeredSounds;
    std::vector<Pe32DamageEvent> damageEvents;
    std::int32_t manaGrantedFp8 = 0;
    std::int32_t popAccountManaTotal = 0;          // 0x0050a084..0x0050a09f post-pulse (mana+sprites)/256
    bool popTaskAccountCredited = false;           // 0x0050a0a4..0x0050a0d5 root task +0x2f credited
    bool illusionWarningTriggered = false;
    bool illusionDispelledEarly = false;
    bool burnKilledEarly = false;
    bool earthbindRestoredFlight = false;
    bool fearActiveTick = false;
    bool fearExpiredGlobalScan = false;
    bool levitateDropped = false;
    std::optional<std::int32_t> levitateIdleStrength;
    bool petrifyBecamePermanent = false;
    bool ornithopterForcedLanding = false;
    bool behaviorHandlerDispatched = false;
};

struct Pe32BehaviorTransitionResult {
    bool transitioned = false;
    bool deferredToPending = false;
    bool releasedState2Effects = false;
    std::uint32_t invokedHandlerVa = 0;
};

// Exact C-style atoi with ';' comment stripping matching Chaos.exe config loaders.
std::int32_t ParsePe32ConfigAtoi(std::string_view raw) noexcept;

// Exact chaos.cfg delay clamps at 0x004e7c00..0x004e7d16.
std::int32_t ClampPe32PoisonDelay(std::optional<std::string_view> raw) noexcept;
std::int32_t ClampPe32MrRecoveryDelay(std::optional<std::string_view> raw) noexcept;

// Exact Creature::TickDiseaseOrPoison (0x00507cd0..0x00507ee5).
Pe32PestilenceOutcome StepPe32PestilenceTick(
    Pe32CreatureStatusState& state,
    const Pe32CreatureSpeciesTraits& traits,
    const Pe32StatusTickConfig& cfg,
    std::uint32_t gameTick,
    std::int32_t cureRoll,
    const std::vector<Pe32PestilenceNeighbor>& neighbors);

// Exact Creature::UpdateStatusAndTimers (0x00509e50..0x0050a8cf).
// If burnLethal is true and a burn DOT triggers on this tick, sets active=false and returns early
// matching 0x0050a248 (cmp %ebp, 0x4(%esi); je 0x50a8c8).
Pe32StatusTickEvents StepPe32CreatureStatusTick(
    Pe32CreatureStatusState& state,
    const Pe32CreatureSpeciesTraits& traits,
    const Pe32StatusTickConfig& cfg,
    std::uint32_t gameTick,
    std::int32_t pestilenceCureRoll = 0,
    const std::vector<Pe32PestilenceNeighbor>& pestilenceNeighbors = {},
    bool burnLethal = false);

// Exact Creature::CanFireRanged (0x0050a8d0..0x0050a92b).
bool CanFirePe32Ranged(
    const Pe32CreatureStatusState& state,
    const Pe32CreatureSpeciesTraits& traits,
    std::uint32_t gameTick) noexcept;

// Exact Creature::GetBehaviorHandler (0x0050a930, jump table 0x0050a9e4) plus state 0 reset (0x0050ab10).
std::uint32_t GetPe32BehaviorHandlerVa(Pe32BehaviorState state) noexcept;

// Exact Creature::SetBehaviorState (0x0050aa30..0x0050ab02).
Pe32BehaviorTransitionResult SetPe32BehaviorState(
    Pe32CreatureStatusState& state,
    Pe32BehaviorState requestedState) noexcept;

// Exact Creature::ResetBehaviorToDefault (0x0050ab10).
void ResetPe32BehaviorToDefault(Pe32CreatureStatusState& state) noexcept;

} // namespace mnm::game::simulation
