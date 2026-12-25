#include "pe32_ai_session_rules.hpp"
#include "pe32_ini_parse_internal.hpp"
#include "pe32_progression_rules.hpp"
#include <algorithm>
#include <limits>
#include <string>

namespace mnm::game {
using namespace pe32_rules_detail;

// ---------------------------------------------------------------------------
// 6. Wave 5 & >= 2 KB Training Feedback Ratio & Install/Debug Config
// ---------------------------------------------------------------------------

Pe32OwnerTaskTrainingFeedback pe32ComputeOwnerTaskTrainingBucket(
    bool sourceHasTrainingFlag,
    std::int32_t trainingModelId,
    bool wizardFound,
    std::int32_t wizardNum,
    std::int32_t wizardDenom,
    std::int32_t ownProgress,
    std::int32_t ownTotal,
    float baseWeight) noexcept {
    Pe32OwnerTaskTrainingFeedback out{};
    // Exact 0x00428c54..0x00428c67: requires source training flag != 0 and modelId >= 0.
    if (!sourceHasTrainingFlag || trainingModelId < 0)
        return out;

    const std::int64_t wizDen = static_cast<std::int64_t>(wizardDenom) + 1;
    const double wizardRatio =
        (wizardFound && wizDen != 0)
            ? (static_cast<double>(wizardNum) / static_cast<double>(wizDen))
            : 0.0;
    const std::int64_t ownDen = static_cast<std::int64_t>(ownTotal) + 1;
    const double ownRatio = ownDen != 0
        ? (static_cast<double>(static_cast<std::int64_t>(ownProgress) + 1) /
           static_cast<double>(ownDen))
        : 0.0;
    const float ratio = static_cast<float>(
        (ownRatio * (static_cast<double>(baseWeight) + 0.001)) / (wizardRatio + 0.001));

    // Exact 0x00428cd4..0x00428ced: compare against [0x5c5348] = {0.58f, 1.71f}.
    static constexpr std::array<float, 2> kThresholds{{0.58f, 1.71f}};
    std::int32_t bucket = 0;
    for (float th : kThresholds) {
        if (ratio <= th)
            break;
        ++bucket;
    }

    out.emitFeedback = true;
    out.ratio = ratio;
    out.bucket = bucket;
    return out;
}

Pe32InstallTypeConfig parsePe32InstallTypeConfig(std::string_view iniText) {
    Pe32InstallTypeConfig out{};
    const IniSections sections = parseIniText(iniText);
    for (const auto& [secName, kv] : sections) {
        (void)secName;
        const auto it = kv.find("INSTALL TYPE");
        if (it != kv.end()) {
            out.hasInstallTypeKey = true;
            out.rawInstallType = it->second;
            out.fullInstall = (toUpperAscii(it->second) == "FULL");
            return out;
        }
    }
    return out;
}

Pe32AiDebugConfig parsePe32AiDebugConfigFromChaosCfg(std::string_view iniText) {
    Pe32AiDebugConfig out{};
    const IniSections sections = parseIniText(iniText);
    const auto secIt = sections.find("DEBUG");
    if (secIt == sections.end())
        return out;
    const auto& sec = secIt->second;

    if (const auto it = sec.find("AI_TIMESYSTEM"); it != sec.end()) {
        const std::string val = toUpperAscii(it->second);
        if (val == "REAL_TIME")
            out.timeSystem = Pe32AiTimeSystem::RealTime;
        else if (val == "NOTIONAL_TIME")
            out.timeSystem = Pe32AiTimeSystem::NotionalTime;
    }
    if (const auto it = sec.find("AI_TIMELIMIT"); it != sec.end()) {
        if (const auto v = tryParseInt32(it->second))
            out.aiTimeLimit = *v;
    }
    if (const auto it = sec.find("AI_DIV_PLAN"); it != sec.end()) {
        if (const auto v = tryParseInt32(it->second))
            out.aiDivPlan = std::max<std::int32_t>(1, *v);
    }
    if (const auto it = sec.find("AI_DIV_EXEC"); it != sec.end()) {
        if (const auto v = tryParseInt32(it->second))
            out.aiDivExec = std::max<std::int32_t>(1, *v);
    }
    return out;
}

bool pe32AiCanSpeciesTaunt(std::uint32_t speciesId) {
    // Exact 27-case species switch at 0x005168ae..0x005168c5 (table 0x00516ad4 / 0x00516adc):
    // excludes wizards {0, 24, 25, 26}, Bat (15), Crocodile (17), and Spying Eye (22).
    if (speciesId > 26u)
        return false;
    switch (speciesId) {
    case 0u:
    case 15u:
    case 17u:
    case 22u:
    case 24u:
    case 25u:
    case 26u:
        return false;
    default:
        return true;
    }
}

bool pe32AiRollTauntGate(std::uint32_t rawPrngWord) {
    // Exact 0x005168a5: ((prng() & 0x7fffffff) % 100) <= 10 (11% chance).
    return ((rawPrngWord & 0x7fffffffu) % 100u) <= 10u;
}

std::int32_t pe32AiTauntCandidateScore(std::int32_t distance,
                                       std::int32_t tauntVal,
                                       std::uint32_t rawPrngWord) {
    // Exact 0x00516a10..0x00516a69: requires distance <= 2 * tauntVal (allowing tauntVal == 0 at dist 0),
    // then scores candidate as 4 * tauntVal + ((prng() & 0x7fffffff) % 50) against bestScore = -1.
    if (tauntVal < 0 || static_cast<std::int64_t>(distance) > 2 * static_cast<std::int64_t>(tauntVal))
        return -1;
    const std::int64_t roll = static_cast<std::int64_t>((rawPrngWord & 0x7fffffffu) % 50u);
    const std::int64_t score = (4 * static_cast<std::int64_t>(tauntVal)) + roll;
    return static_cast<std::int32_t>(std::clamp<std::int64_t>(
        score, std::numeric_limits<std::int32_t>::min(),
        std::numeric_limits<std::int32_t>::max()));
}

bool pe32AiShouldTaunt(std::int32_t distance,
                       std::int32_t tauntVal,
                       std::uint32_t rawPrngWord) {
    return pe32AiTauntCandidateScore(distance, tauntVal, rawPrngWord) > -1;
}

std::int32_t pe32AiAssistDistanceThreshold(std::int32_t assistVal,
                                           std::int32_t fearHateVal,
                                           std::int32_t currentHp,
                                           std::int32_t maxHp,
                                           bool berserk) {
    if (maxHp <= 0)
        return 0;
    const std::int64_t fh = berserk ? 10 : static_cast<std::int64_t>(fearHateVal);
    const std::int64_t combined = (2 * static_cast<std::int64_t>(assistVal)) + (fh / 2);
    const std::int64_t absCombined = combined < 0 ? -combined : combined;
    if (absCombined <= std::numeric_limits<std::int32_t>::max()) {
        const std::int64_t scaled =
            (combined * static_cast<std::int64_t>(currentHp)) / static_cast<std::int64_t>(maxHp);
        return static_cast<std::int32_t>(std::clamp<std::int64_t>(
            scaled, std::numeric_limits<std::int32_t>::min(),
            std::numeric_limits<std::int32_t>::max()));
    }
    const double scaledD =
        (static_cast<double>(combined) * static_cast<double>(currentHp)) /
        static_cast<double>(maxHp);
    if (scaledD <= static_cast<double>(std::numeric_limits<std::int32_t>::min()))
        return std::numeric_limits<std::int32_t>::min();
    if (scaledD >= static_cast<double>(std::numeric_limits<std::int32_t>::max()))
        return std::numeric_limits<std::int32_t>::max();
    return static_cast<std::int32_t>(scaledD);
}

Pe32LrcResponseMode pe32AiLrcResponseMode(std::int32_t responseVal,
                                          std::uint32_t currentHp,
                                          std::uint32_t maxHp,
                                          bool canEngage) {
    if (maxHp == 0u)
        return Pe32LrcResponseMode::ignore;
    const std::uint32_t hpDecile =
        static_cast<std::uint32_t>((static_cast<std::uint64_t>(currentHp) * 10u) / maxHp);
    const std::uint32_t absResp =
        static_cast<std::uint32_t>(responseVal < 0 ? -static_cast<std::int64_t>(responseVal)
                                                   : static_cast<std::int64_t>(responseVal));
    if (hpDecile > absResp)
        return Pe32LrcResponseMode::ignore;
    if (responseVal < 0)
        return Pe32LrcResponseMode::flee;
    return canEngage ? Pe32LrcResponseMode::engage : Pe32LrcResponseMode::flee;
}

bool pe32AiEvasionSucceeds(std::int32_t roll, std::int32_t evasionVal) {
    return roll <= evasionVal;
}

// ---------------------------------------------------------------------------
// 6. Standalone Owner Table, PoP Perceived Mana & Brain Feedback (GAP-512B-60)
// ---------------------------------------------------------------------------

bool pe32InitCampaignOrNetOwners(Pe32OwnerTable& outTable,
                                  bool singlePlayer,
                                  std::int32_t netPlayerCount,
                                  std::int32_t localPlayerIndex) {
    // Exact 0x004661d7..0x00466207 (G01): reset all 8 owner slots, localOwner=-1, count=0.
    outTable = Pe32OwnerTable{};
    outTable.localOwner = -1;
    outTable.activeCount = 0u;

    auto claimSlot = [&](std::size_t idx, std::string name, std::int32_t tag150) {
        auto& slot = outTable.slots[idx];
        slot.active = true;
        slot.flags08 = 1u;
        slot.name = std::move(name);
        slot.allied.fill(0u);
        slot.allied[idx] = 1u;
        // Exact 0x0046639a..0x004663db (G06): symmetric non-self hostility clear.
        for (std::size_t other = 0u; other < 8u; ++other) {
            if (other == idx)
                continue;
            slot.allied[other] = 0u;
            outTable.slots[other].allied[idx] = 0u;
        }
        slot.tag150 = tag150;
        ++outTable.activeCount;
    };

    // Exact 0x0046620d (G02): single-player campaign ([0x6e1f0c] == 1) vs network mode.
    if (singlePlayer) {
        // Exact 0x0046621b..0x004662e5 (G03/G04): "Cornelius" (slot 0, tag=1) & "secondAI" (slot 1, tag=2).
        claimSlot(0u, "Cornelius", 1);
        claimSlot(1u, "secondAI", 2);
        return true;
    }

    // Exact 0x004662ee..0x00466315 (G05): validate 1 <= netPlayerCount < 8 and 0 <= localPlayerIndex < count.
    if (netPlayerCount < 1 || netPlayerCount >= 8)
        return false;
    if (localPlayerIndex < 0 || localPlayerIndex >= netPlayerCount)
        return false;

    // Exact 0x0046631d..0x0046640d (G06/G07): format "net%d", clear symmetric hostility, bind localOwner.
    for (std::int32_t i = 0; i < netPlayerCount; ++i) {
        claimSlot(static_cast<std::size_t>(i), "net" + std::to_string(i), i + 1);
    }
    outTable.localOwner = localPlayerIndex;
    return true;
}

std::uint32_t pe32QuantizeBrainFeedbackBucket(float progressRatio) noexcept {
    // Exact 0x00428cd4..0x00428ceb: fcomp [0x5c5348..0x5c5350] ({0.58f, 1.71f});
    // test ah, 0x41 (<= breaks loop), producing bucket in {0, 1, 2}.
    std::uint32_t bucket = 0u;
    for (const float threshold : kPe32BrainFeedbackThresholds) {
        if (progressRatio <= threshold)
            break;
        ++bucket;
    }
    return bucket;
}

Pe32ScrollViewerOpenOutcome pe32OpenScrollViewer(
    Pe32ScrollViewerState& state,
    std::uint32_t scrollId,
    const std::function<std::int32_t(std::int32_t, std::int32_t)>& allocateBackdrop,
    const std::function<bool(std::uint32_t)>& allocateAnimation) {
    Pe32ScrollViewerOpenOutcome out;
    // Exact 0x004db169 (G01): cmp [ebp+0x4], -1; jne reuse.
    if (state.backdropHandle != -1) {
        out.reusedBackdrop = true;
    } else if (allocateBackdrop) {
        const std::int32_t handle =
            allocateBackdrop(kPe32ScrollBackdropWidth, kPe32ScrollBackdropHeight);
        if (handle != -1) {
            state.backdropHandle = handle;
            out.allocatedBackdrop = true;
        }
    }
    // Exact 0x004db1a0 (G02): null-guard scroll animation allocation (0x56d4e0).
    if (!allocateAnimation || !allocateAnimation(scrollId)) {
        state.animAllocated = false;
        out.animConstructed = false;
        return out;
    }
    state.animAllocated = true;
    state.lastScrollId = scrollId;
    state.lastSoundId = kPe32ScrollOpenSoundId;
    ++state.openCount;
    out.animConstructed = true;
    out.soundId = kPe32ScrollOpenSoundId;
    return out;
}

Pe32BattleTimeLimitState pe32InitBattleTimeLimit(std::int32_t gameMode,
                                                 std::int32_t gameTimeMinutes) noexcept {
    Pe32BattleTimeLimitState state;
    // Exact 0x00470b0c..0x00470b20 (G05): only modes 1 (QuickBattle) and 2 (MP) with
    // gameTime > 0 enable the countdown timer ([esi+0x10317] = 1).
    if ((gameMode == 1 || gameMode == 2) && gameTimeMinutes > 0) {
        const std::uint32_t clampedMinutes =
            static_cast<std::uint32_t>(std::clamp<std::int32_t>(gameTimeMinutes, 1, 240));
        state.enabled = true;
        state.totalTicks = clampedMinutes * 60u * 20u;
        state.remainingTicks = state.totalTicks;
    }
    return state;
}

bool pe32StepBattleTimeLimit(Pe32BattleTimeLimitState& state) noexcept {
    if (!state.enabled || state.expired)
        return state.expired;
    if (state.remainingTicks > 0u)
        --state.remainingTicks;
    if (state.remainingTicks == 0u)
        state.expired = true;
    return state.expired;
}

} // namespace mnm::game
