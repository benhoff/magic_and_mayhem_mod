#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace mnm::game {

// ---------------------------------------------------------------------------
// 6. Wave 5 & >= 2 KB Training Feedback Ratio & Install/Debug Config
//    - 0x00428b40 G08 OwnerBrain::StepActiveTasks 0x477040 training ratio (#056)
//    - 0x004e4270 G01/G02/G07 Install Type.cfg & [DEBUG] AI_timesystem parser (>=2KB #02)
// ---------------------------------------------------------------------------

// Exact 0x00428c54..0x00428cf7 OwnerBrain::StepActiveTasks 0x477040 training bucket:
//   ratio = (((ownProgress + 1) / (ownTotal + 1)) * (baseWeight + 0.001)) / (wizardRatio + 0.001)
//   Buckets against [0x5c5348] = {0.58f, 1.71f}:
//     ratio <= 0.58f -> 0, ratio <= 1.71f -> 1, else -> 2.
struct Pe32OwnerTaskTrainingFeedback {
    bool emitFeedback = false;
    float ratio = 0.0f;
    std::int32_t bucket = 0; // 0, 1, or 2
};

Pe32OwnerTaskTrainingFeedback pe32ComputeOwnerTaskTrainingBucket(
    bool sourceHasTrainingFlag,
    std::int32_t trainingModelId,
    bool wizardFound,
    std::int32_t wizardNum,
    std::int32_t wizardDenom,
    std::int32_t ownProgress,
    std::int32_t ownTotal,
    float baseWeight) noexcept;

// Exact 0x004e454d..0x004e4563 Install Type.cfg & 0x004e5590 [DEBUG] AI_timesystem loaders.
struct Pe32InstallTypeConfig {
    bool hasInstallTypeKey = false;
    bool fullInstall = false;
    std::string rawInstallType;
};

Pe32InstallTypeConfig parsePe32InstallTypeConfig(std::string_view iniText);

enum class Pe32AiTimeSystem : std::uint8_t {
    NotionalTime = 0, // [0x6e1f64] = 0 (count-based deterministic budget)
    RealTime = 1,     // [0x6e1f64] = 1 (rdtsc wall-clock budget)
};

struct Pe32AiDebugConfig {
    Pe32AiTimeSystem timeSystem = Pe32AiTimeSystem::NotionalTime;
    std::int32_t aiTimeLimit = 0;
    std::int32_t aiDivPlan = 1;
    std::int32_t aiDivExec = 1;
};

Pe32AiDebugConfig parsePe32AiDebugConfigFromChaosCfg(std::string_view iniText);

// Exact 0x005168ae..0x005168c5 27-case species switch: returns false for
// species {0, 15, 17, 22, 24, 25, 26} and out-of-range (> 26).
bool pe32AiCanSpeciesTaunt(std::uint32_t speciesId);

// Exact 0x005168a5 upfront idle-gesture taunt gate: ((prng & 0x7fffffff) % 100) <= 10 (11%).
bool pe32AiRollTauntGate(std::uint32_t rawPrngWord);

// Exact 0x00516a10..0x00516a69 Taunt_Matrix distance & candidate maximization score:
// Returns -1 when distance > 2 * tauntVal; otherwise returns 4 * tauntVal + ((prng & 0x7fffffff) % 50).
// Chaos.exe initializes bestScore = -1 (0x0051681a) and picks strictly score > bestScore.
std::int32_t pe32AiTauntCandidateScore(std::int32_t distance,
                                       std::int32_t tauntVal,
                                       std::uint32_t rawPrngWord);

// Convenience predicate matching 0x00516a10..0x00516a69: true iff candidate score > -1.
bool pe32AiShouldTaunt(std::int32_t distance,
                       std::int32_t tauntVal,
                       std::uint32_t rawPrngWord);

// Exact 0x00518914..0x0051895f Assist_Matrix + FearHate_Matrix distance threshold.
std::int32_t pe32AiAssistDistanceThreshold(std::int32_t assistVal,
                                           std::int32_t fearHateVal,
                                           std::int32_t currentHp,
                                           std::int32_t maxHp,
                                           bool berserk = false);

enum class Pe32LrcResponseMode : std::uint8_t {
    ignore = 0,
    engage = 1,
    flee = 2,
};

// Exact 0x005194e6..0x0051953e ResponsetoLRC_Matrix HP decile & flee/engage response.
Pe32LrcResponseMode pe32AiLrcResponseMode(std::int32_t responseVal,
                                          std::uint32_t currentHp,
                                          std::uint32_t maxHp,
                                          bool canEngage = true);

// Exact 0x0051751b..0x00517525 Evasion_Matrix check (roll <= evasionVal).
bool pe32AiEvasionSucceeds(std::int32_t roll, std::int32_t evasionVal);

// ---------------------------------------------------------------------------
// 6. Standalone Owner Table, PoP Perceived Mana & Brain Feedback (GAP-512B-60)
// ---------------------------------------------------------------------------

// Exact 0x004661c0 OwnerTable::InitCampaignOrNetOwners (603 B):
// Resets 8 owner slots, clears localOwner = -1 / count = 0, then either:
//  - singlePlayer == true ([0x6e1f0c] == 1): claims slot 0 ("Cornelius", tag150=1)
//    and slot 1 ("secondAI", tag150=2) with diagonal self-alliance only.
//  - singlePlayer == false: validates 1 <= netPlayerCount < 8 and
//    0 <= localPlayerIndex < netPlayerCount, formats "net%d" for 0..count-1,
//    clears symmetric non-self hostility across 0..7, and binds localOwner.
struct Pe32OwnerTableSlot {
    bool active = false;                    // +0x00
    std::uint32_t flags08 = 0u;             // +0x08
    std::string name;                       // +0x0c
    std::array<std::uint8_t, 8> allied{};   // +0x18 (self=1, others=0)
    std::int32_t tag150 = 0;                // +0x150
};

struct Pe32OwnerTable {
    std::array<Pe32OwnerTableSlot, 8> slots{};
    std::int32_t localOwner = -1;           // +0xaa0
    std::uint32_t activeCount = 0u;         // +0xaa4
};

bool pe32InitCampaignOrNetOwners(
    Pe32OwnerTable& outTable,
    bool singlePlayer,
    std::int32_t netPlayerCount = 0,
    std::int32_t localPlayerIndex = 0);

// Exact 0x00428cb0..0x00428cf7 OwnerBrain::StepActiveTasks 3-bucket quantization:
// Compares progressRatio against {0.58f, 1.71f} (<= 0.58f -> 0, <= 1.71f -> 1, > 1.71f -> 2).
constexpr std::array<float, 2> kPe32BrainFeedbackThresholds{{0.58f, 1.71f}};
std::uint32_t pe32QuantizeBrainFeedbackBucket(float progressRatio) noexcept;

// Exact 0x004db080 ScrollViewer::OpenScroll (1,020 B, 512B-1KB #01 G01/G02):
// - G01 (0x004db169): if backdropHandle != -1 reuse existing surface; else lazily
//   allocate 520x364 scroll backdrop surface via allocateBackdrop(520, 364).
// - G02 (0x004db1a0): null-guard scroll sprite animation allocation (0x56d4e0);
//   when non-null construct animation and emit 3D pan sound 0x32d (813).
inline constexpr std::int32_t kPe32ScrollBackdropWidth = 520;
inline constexpr std::int32_t kPe32ScrollBackdropHeight = 364;
inline constexpr std::uint32_t kPe32ScrollOpenSoundId = 0x32du; // 813

struct Pe32ScrollViewerState {
    std::int32_t backdropHandle = -1; // [ebp+0x4]
    bool animAllocated = false;       // [ebp+0x20f] != nullptr
    std::uint32_t openCount = 0u;
    std::uint32_t lastScrollId = 0u;
    std::uint32_t lastSoundId = 0u;
};

struct Pe32ScrollViewerOpenOutcome {
    bool reusedBackdrop = false;
    bool allocatedBackdrop = false;
    bool animConstructed = false;
    std::uint32_t soundId = 0u;
};

Pe32ScrollViewerOpenOutcome pe32OpenScrollViewer(
    Pe32ScrollViewerState& state,
    std::uint32_t scrollId,
    const std::function<std::int32_t(std::int32_t, std::int32_t)>& allocateBackdrop,
    const std::function<bool(std::uint32_t)>& allocateAnimation);

// Exact 0x00470950 World::LoadBattleLevel G05 (0x00470b0c..0x00470b20, 512B-1KB #03):
// Enables battle countdown timer ([esi+0x10317]=1) iff gameMode in {1=QuickBattle, 2=MP}
// and gameTimeMinutes ([0x6c3778]) > 0; leaves timer disabled for campaign (0) or <= 0.
struct Pe32BattleTimeLimitState {
    bool enabled = false;           // [esi+0x10317]
    std::uint32_t totalTicks = 0u;  // minutes * 60 * 20 Hz
    std::uint32_t remainingTicks = 0u;
    bool expired = false;
};

Pe32BattleTimeLimitState pe32InitBattleTimeLimit(std::int32_t gameMode,
                                                 std::int32_t gameTimeMinutes) noexcept;
bool pe32StepBattleTimeLimit(Pe32BattleTimeLimitState& state) noexcept;

} // namespace mnm::game
