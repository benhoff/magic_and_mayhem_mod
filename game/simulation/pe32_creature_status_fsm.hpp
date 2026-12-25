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
inline constexpr std::int32_t kPe32MrRecoveryDelayMax = 25;       // 0x19 strict PE32 clamp ceiling (60 -> 25 bug)
inline constexpr std::int32_t kPe32MrRecoveryDelayNativeMax = 1000; // Native fix: honor retail chaos.cfg MRDelay = 60

inline constexpr std::uint32_t kPe32PestilenceTickInterval = 50u; // 0x32 (+0x118 reload)
inline constexpr std::uint32_t kPe32PestilenceSoundId = 713u;     // 0x2c9 (SPELL_65.SpellBoxSound)

// Exact Chaos.exe 0x005e4e70 (1x1, 8-cell) and 0x005e4eb0 (2x2, 12-cell) same-Z
// Pestilence contagion ring offset tables indexed by Creature::TickPestilence (0x00507d94).
struct Pe32GridOffset2D {
    std::int32_t dx = 0;
    std::int32_t dy = 0;
};
inline constexpr std::array<Pe32GridOffset2D, 8> kPe32PestilenceRing1x1{{
    {0, -1}, {1, -1}, {1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}, {-1, -1},
}};
inline constexpr std::array<Pe32GridOffset2D, 12> kPe32PestilenceRing2x2{{
    {0, -1}, {1, -1}, {2, -1}, {2, 0}, {2, 1}, {2, 2},
    {1, 2},  {0, 2},  {-1, 2}, {-1, 1}, {-1, 0}, {-1, -1},
}};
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
    std::int32_t mrRecoveryDelay = 60;  // installed chaos.cfg MRDelay = 60 (native fix; strict PE32 clamps to 25)
    std::int32_t spell58FireData1 = 10; // SPELL_58 Data1 = 10
    std::int32_t spell65Strength = 15;  // SPELL_65 SpellStrength = 15
    std::int32_t spell65Damage = 10;    // SPELL_65 Damage = 10
    std::int32_t spell79Duration = 1;   // SPELL_79 Duration = 1
    std::int32_t spell80Strength = 60;  // SPELL_80 SpellStrength = 60
    bool strictPe32PestilenceQuirks = false; // RBF-01 oracle opt-in (docs/retail-bug-fixes.md)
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
    std::int32_t immuneSystem = -1; // neighbor species.ImmuneSystem (+0x2c); <0 falls back to carrier traits.immuneSystem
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

// INTENTIONAL NATIVE FIX (RBF-02, see docs/retail-bug-fixes.md):
// When strictPe32MrDelayClamp=false (native default), MRDelay clamps to [0, 1000]
// so retail chaos.cfg's MRDelay = 60 is honored instead of crushed to 25.
std::int32_t ClampPe32PoisonDelay(std::optional<std::string_view> raw) noexcept;
std::int32_t ClampPe32MrRecoveryDelay(std::optional<std::string_view> raw,
                                      bool strictPe32MrDelayClamp = false) noexcept;

// Creature::TickDiseaseOrPoison (0x00507cd0..0x00507ee5).
// INTENTIONAL NATIVE FIX (RBF-01, see docs/retail-bug-fixes.md):
// When strictPe32PestilenceQuirks=false (native default):
//   - Curing on this tick suppresses damage for the cure tick.
//   - Contagion divides by neighbor.immuneSystem (falling back to traits.immuneSystem)
//     rather than self.species.intelligence.
// Set strictPe32PestilenceQuirks=true to reproduce the exact Chaos.exe bugs (0x00507d69, 0x00507e85).
Pe32PestilenceOutcome StepPe32PestilenceTick(
    Pe32CreatureStatusState& state,
    const Pe32CreatureSpeciesTraits& traits,
    const Pe32StatusTickConfig& cfg,
    std::uint32_t gameTick,
    std::int32_t cureRoll,
    const std::vector<Pe32PestilenceNeighbor>& neighbors,
    bool strictPe32PestilenceQuirks = false);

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
    bool burnLethal = false,
    bool strictPe32PestilenceQuirks = false);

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

// --- Creature Orders & Actions Closeout (0x0050db60, 0x0050e7a0, 0x0050f090,
//     0x005170e0, 0x0051c510 / 0x0051c5d4, 0x00520b30) ---

inline constexpr std::uint32_t kPe32IdleEvent6SoundId = 0x203u;            // 0x0050f316
inline constexpr std::uint32_t kPe32DispatchAiOrderMpAttackOpcode = 7u;    // 0x00520bed
inline constexpr std::uint32_t kPe32DispatchAiOrderMpAttackSize = 0x0eu;   // 0x00520bf5

enum class Pe32ActionOverlayMode : std::uint8_t {
    None = 0,
    Regular = 1,       // +0x244 / +0x240 when +0x7cd == 1
    Melee = 2,         // +0x234 / +0x230 when +0x7cd == 1 (actions 10, 20)
    RepairOverlay = 3, // 0x00513f50 when +0x7cd == 1 (actions 21, 23, 24, 25)
};

enum class Pe32ActionEngageMode : std::uint8_t {
    None = 0,
    PrimaryTarget = 1,   // action 10: 0x0050e400(+0x64c), +0x664=1, ++target->+0x668
    AlternateTarget = 2, // action 20: 0x0050e400(+0x6a8), +0x664=1, ++target->+0x668
    NullTarget = 3,      // action 18: 0x0050e400(nullptr)
};

struct Pe32SetActionInput {
    std::uint32_t actionKind = 0;         // arg0 (1..25)
    bool motionLocked = false;            // +0x618 != 0 (blocks all actions except 2)
    std::uint32_t previousAction = 0;     // +0x5fc prior to call
    bool airborne = false;                // +0x108 != 0 (action 1)
    bool speciesCanFly = false;           // species+0x3c != 0 (action 1 airborne)
    std::uint32_t idleRollMod6 = 0;       // (SIM_PRNG & 0x7fffffff) % 6 (action 1 ground)
    std::uint32_t corpseStage = 0;        // +0xf4 (action 3: 0x128 + 8*corpseStage)
    bool flightAnimHandled = false;       // 0x00510480() != 0 (action 24)
    bool hasOverlayKind1 = false;         // +0x7cd == 1
};

struct Pe32SetActionOutcome {
    bool rejectedByMotionLock = false;
    bool setsPreviousMove = false;
    bool clearsPreviousMove = false;
    bool clearsRouteCounters = false;     // +0xb77/+0xb7b/+0xb7f when action != 2
    bool playsMainAnimation = false;
    std::uint32_t animationOffset = 0;    // +0xe0
    std::uint32_t animationLoop = 0;      // 1 only for action 22
    bool setsReadiness = false;           // +0x164 = 1 for actions 8, 9
    Pe32ActionEngageMode engageMode = Pe32ActionEngageMode::None;
    Pe32ActionOverlayMode overlayMode = Pe32ActionOverlayMode::None;
    std::uint32_t resolvedCallbackVa = 0; // 0x0050da50(actionKind)
};

enum class Pe32IdleEvent3CueKind : std::uint8_t {
    None = 0,
    IdleCue5705e0 = 1,        // action 1 -> 0x005705e0(this, animSeq)
    InteractionCue570a90 = 2, // action 6 -> 0x00570a90(this)
    SoundEffect = 3,          // action 16 -> 0x36, action 17 -> 0xc0 via 0x00571310
    RemoveCue570bd0 = 4,      // action 19 -> 0x00570bd0(this)
};

struct Pe32IdleEvent3Cue {
    Pe32IdleEvent3CueKind kind = Pe32IdleEvent3CueKind::None;
    std::uint32_t soundId = 0;
};

enum class Pe32DispatchAiOrderRoute : std::uint8_t {
    NoOp = 0,
    Move50fd50 = 1,          // order 2 -> 0x0050fd50(this, wrapX, wrapY, wrapZ, 0, 0, 0)
    AttackTarget50ad10 = 2,  // order 3 single-player -> 0x0050ad10(this, target)
    AttackTargetMpOp7 = 3,   // order 3 multiplayer ([0x6e1f0c] > 1) -> 0x00537bd0(opcode=7, size=0x0e)
    CoordAttack50cc10 = 4,   // order 4 -> 0x0050cc10(this, wrapX, wrapY, rawZ)
};

struct Pe32DispatchAiOrderInput {
    std::int32_t orderKind = 0;          // 2 = Move, 3 = AttackTarget, 4 = CoordinateAttack
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t z = 0;
    std::int32_t mapWidth = 64;
    std::int32_t mapHeight = 64;
    std::int32_t mapDepth = 16;
    std::uint32_t actorSlot = 0;         // this->+0x00 (low byte encoded into MP opcode 7)
    std::uint32_t targetSlot = 0;        // target->+0x00 (low byte encoded into MP opcode 7)
    std::int32_t targetHealth = 0;       // target->+0xe4
    Pe32BehaviorState pendingState = Pe32BehaviorState::DefaultReset; // this->+0x5f0
    std::int32_t currentOrderKind = 0;   // 0x00520790 result +0x00
    std::int32_t currentOrderTargetSlot = -1; // 0x00520790 result +0x10
    std::int32_t playerCount = 1;        // [0x006e1f0c] (> 1 selects MP lockstep opcode 7)
};

struct Pe32DispatchAiOrderDecision {
    Pe32DispatchAiOrderRoute route = Pe32DispatchAiOrderRoute::NoOp;
    std::int32_t wrappedX = 0;
    std::int32_t wrappedY = 0;
    std::int32_t outZ = 0;               // wrapped for order 2, raw z for order 4
    std::uint32_t mpOpcode = 0;          // 7 for AttackTargetMpOp7
    std::uint32_t mpPayloadSize = 0;     // 0x0e for AttackTargetMpOp7
    std::uint8_t mpActorByte = 0;
    std::uint8_t mpTargetByte = 0;
};

// Exact Creature::GetActionCallback (0x0050da50, jump table 0x0050daf8, cases 1..25).
std::uint32_t GetPe32ActionCallbackVa(std::uint32_t actionKind) noexcept;

// Exact Creature::SetAction (0x0050db60, jump table 0x0050e36c, cases 1..25 + default).
Pe32SetActionOutcome EvaluatePe32SetActionSwitch(const Pe32SetActionInput& in) noexcept;

// Exact event==4 species sound switch in 0x0050e7a0 (alternate=false, table 0x0050eb24/0x0050eb40)
// and 0x005170e0 (alternate=true, table 0x00517428/0x00517440; omits species 8).
std::uint32_t ResolvePe32MeleeEvent4SoundId(std::int32_t speciesId, bool alternate) noexcept;

// Exact event==3 action cue switch in 0x0050f090 (table 0x0050f32c/0x0050f344, actions 1..19).
Pe32IdleEvent3Cue ResolvePe32IdleEvent3Cue(std::uint32_t actionKind) noexcept;

// Exact Creature::TickAutonomousSubstate (0x0051c510, jump table 0x0051c5d4, substates 1..9).
// Returns callee VA for substates 1..6, 8..9; returns 0x0051c560 for inline return-home case 7; 0 for out-of-range.
std::uint32_t GetPe32AutonomousSubstateHandlerVa(std::uint32_t substate) noexcept;

// Exact Creature::DispatchAIOrder (0x00520b30..0x00520c63): orders 2, 3, 4 and default no-op.
Pe32DispatchAiOrderDecision EvaluatePe32DispatchAiOrder(const Pe32DispatchAiOrderInput& in) noexcept;

} // namespace mnm::game::simulation
