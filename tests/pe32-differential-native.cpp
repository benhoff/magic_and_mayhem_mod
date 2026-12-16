// Pure-native ARM64 C++17 differential equivalence runner.
//
// Executes the exact shared deterministic vector suite (tests/pe32_differential_vectors.h)
// directly through the compiled pure-native game/ and audio/ C++ libraries (zero Qt,
// zero Wine, zero PE32 hooks) and writes a binary Pe32DiffReport for paired comparison
// against the unmodified Chaos.exe (40209ca7) i386 probe.
//
// Usage: pe32-differential-native <out-report.bin> [--inject-fault]
#include "pe32_differential_vectors.h"

#include "../audio/pe32_spatial_math.hpp"
#include "../game/simulation/pe32_doors_traps_ai.hpp"
#include "../game/simulation/pe32_evt_vm.hpp"
#include "../game/simulation/pe32_gameplay_rules.hpp"
#include "../game/simulation/pe32_progression_rules.hpp"
#include "../game/simulation/pe32_spell_handlers.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string_view>
#include <vector>

namespace {

using namespace mnm::game;
using namespace mnm::game::simulation;

void runProgression(Pe32DiffReport& rep) {
    const auto rules = canonicalPe32ManaSystemRules();
    for (std::uint32_t i = 0; i < PE32_DIFF_N_PROG_LEVEL; ++i) {
        const std::int32_t nextCount = kPe32DiffProgLevelVecs[i].initial_count + 1;
        rep.prog_level[i].new_count = nextCount;
        rep.prog_level[i].new_level =
            static_cast<std::int32_t>(pe32WizardLevelForRegions(static_cast<std::size_t>(nextCount), rules));
    }

    const std::array<Pe32CharacterUpgradeSpec, 6> specs = {{
        canonicalPe32CharacterUpgradeSpec(Pe32CharacterStat::mana),
        canonicalPe32CharacterUpgradeSpec(Pe32CharacterStat::health),
        canonicalPe32CharacterUpgradeSpec(Pe32CharacterStat::controlLimit),
        canonicalPe32CharacterUpgradeSpec(Pe32CharacterStat::talismanLaw),
        canonicalPe32CharacterUpgradeSpec(Pe32CharacterStat::talismanNeutral),
        canonicalPe32CharacterUpgradeSpec(Pe32CharacterStat::talismanChaos),
    }};

    for (std::uint32_t b = 0; b < 3u; ++b) {
        const auto& batch = kPe32DiffUpgradeBatches[b];
        const std::array<std::int32_t, 6> vals = {{
            batch.mana,
            batch.health,
            batch.control,
            batch.talisman_law,
            batch.talisman_neutral,
            batch.talisman_chaos,
        }};
        for (std::uint32_t s = 0; s < 6u; ++s) {
            const std::uint32_t idx = b * 6u + s;
            rep.prog_upgrade[idx].price_current =
                pe32CharacterUpgradePrice(vals[s], specs[s], false);
            rep.prog_upgrade[idx].price_next =
                pe32CharacterUpgradePrice(vals[s], specs[s], true);
        }
    }
}

void runMana(Pe32DiffReport& rep) {
    for (std::uint32_t i = 0; i < PE32_DIFF_N_MANA; ++i) {
        const auto& v = kPe32DiffManaVecs[i];
        rep.mana[i].final_mana_fp8 =
            pe32AddManaFp8(v.current_fp8, v.delta_fp8, v.max_mana_whole);
    }
}

void runSpellResist(Pe32DiffReport& rep) {
    Pe32DiffR250 rng{};
    pe32_diff_r250_seed(&rng, PE32_DIFF_R250_SEED);

    for (std::uint32_t i = 0; i < PE32_DIFF_N_SPELL_RESIST; ++i) {
        const auto& v = kPe32DiffSpellResistVecs[i];
        const bool doMr = v.do_mr != 0u;
        const bool doIt = v.do_it != 0u;
        const bool doBr = v.do_br != 0u;
        const bool needsPrng = doMr || doIt || doBr;
        const std::uint32_t rawWord = needsPrng ? pe32_diff_r250_next(&rng) : 0xffffffffu;
        const bool landed =
            pe32CheckSpellResist(rawWord, v.strength, v.resist, doMr, doIt, doBr);
        rep.spell_resist[i].landed = landed ? 1u : 0u;
        rep.spell_resist[i].prng_consumed = needsPrng ? 1u : 0u;
        rep.spell_resist[i].prng_word = rawWord;
    }
}

void runEvtVm(Pe32DiffReport& rep) {
    for (std::uint32_t i = 0; i < PE32_DIFF_N_EVT_COMPLETE; ++i) {
        const auto& v = kPe32DiffEvtCompleteVecs[i];
        const auto tr =
            pe32EvtCompleteEventTransition(v.remaining_actions, v.post_pause, v.sound_delay);
        rep.evt_complete[i].next_state = static_cast<std::int32_t>(tr.nextState);
        rep.evt_complete[i].next_remaining = tr.nextRemainingActions;
        rep.evt_complete[i].reloaded_timers = tr.reloadTimers ? 1u : 0u;
    }

    for (std::uint32_t i = 0; i < PE32_DIFF_N_EVT_COND; ++i) {
        const auto& v = kPe32DiffEvtCondVecs[i];
        std::vector<Pe32EvtState> compStates;
        std::vector<Pe32EvtState> incompStates;
        for (std::size_t k = 0; k < 5u; ++k) {
            if (v.complete_ids[k] >= 1 && v.complete_ids[k] <= 4) {
                compStates.push_back(
                    static_cast<Pe32EvtState>(v.peer_states[v.complete_ids[k] - 1]));
            }
            if (v.incomplete_ids[k] >= 1 && v.incomplete_ids[k] <= 4) {
                incompStates.push_back(
                    static_cast<Pe32EvtState>(v.peer_states[v.incomplete_ids[k] - 1]));
            }
        }

        std::array<std::uint8_t, kPe32EvtFlagArraySize> flags{};
        for (std::uint32_t bit = 0; bit < 32u; ++bit) {
            if ((v.active_flag_mask & (1u << bit)) != 0u) {
                flags[bit] = 1u;
            }
        }

        const bool ok =
            pe32EvtTimeWindowAllows(v.game_tick, v.time_elapsed, v.time_limit) &&
            pe32EvtDependencyGroupAllows(compStates, true, v.all_complete != 0u) &&
            pe32EvtDependencyGroupAllows(incompStates, false, v.all_incomplete != 0u) &&
            pe32EvtDifficultyAllows(v.difficulty, v.min_difficulty, v.max_difficulty) &&
            pe32EvtFlagGatesAllow(flags, v.flag_set, v.flag_clear);

        rep.evt_cond[i].allowed = ok ? 1u : 0u;
    }
}

void runAudio3d(Pe32DiffReport& rep) {
    for (std::uint32_t i = 0; i < PE32_DIFF_N_AUDIO_3D; ++i) {
        const auto& v = kPe32DiffAudio3dVecs[i];
        const std::int32_t adx = std::abs(v.dx);
        const std::int32_t ady = std::abs(v.dy);
        const std::int32_t halfDist = (2 * std::max(adx, ady) + std::min(adx, ady)) / 2;

        std::int32_t vol = mnm::audio::pe32DistanceVolumeMb(halfDist, v.max_range);
        if (vol > mnm::audio::kPe32SilenceCutoffMb && v.fow_enabled != 0u) {
            vol = mnm::audio::pe32ApplyFowMufflingMb(
                vol, static_cast<std::int8_t>(v.fow_visibility), v.fow_threshold);
        }

        std::int32_t pan = 0;
        if (vol > mnm::audio::kPe32SilenceCutoffMb) {
            const std::int32_t screenDx = mnm::audio::pe32IsometricScreenDx(
                v.dx, v.dy, static_cast<std::uint8_t>(v.camera_rot));
            pan = mnm::audio::pe32StereoPanMb(screenDx, v.pan_range);
        }

        rep.audio_3d[i].volume_mb = vol;
        rep.audio_3d[i].pan_mb = pan;
    }
}

void runAiUtility(Pe32DiffReport& rep) {
    const auto table = pe32CanonicalAiSlotTable();
    double curW = 0.0;
    double curAcc = 0.0;
    for (std::uint32_t i = 0; i < PE32_DIFF_N_AI_COMBINE; ++i) {
        const auto& v = kPe32DiffAiCombineVecs[i];
        if (v.chain_from_prev == 0u) {
            curW = static_cast<double>(v.init_total_weight);
            curAcc = static_cast<double>(v.init_accumulator);
        }
        pe32AiCombineFactor(v.signed_slot, v.value, static_cast<double>(v.weight), curW, curAcc,
                            table);
        rep.ai_combine[i].total_weight = static_cast<float>(curW);
        rep.ai_combine[i].accumulator = static_cast<float>(curAcc);
    }

    for (std::uint32_t i = 0; i < PE32_DIFF_N_AI_BIAS; ++i) {
        const auto& v = kPe32DiffAiBiasVecs[i];
        const double biased =
            pe32AiApplyPersonalityBias(static_cast<double>(v.initial_score), v.preference_pct);
        rep.ai_bias[i].biased_score = static_cast<float>(biased);
    }
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "usage: pe32-differential-native <out-report.bin> [--inject-fault]\n";
        return 2;
    }
    const char* outPath = argv[1];
    bool injectFault = false;
    for (int i = 2; i < argc; ++i) {
        if (std::string_view(argv[i]) == "--inject-fault") {
            injectFault = true;
        } else {
            std::cerr << "unknown argument: " << argv[i] << "\n";
            return 2;
        }
    }

    Pe32DiffReport rep{};
    rep.magic = PE32_DIFF_MAGIC;
    rep.version = PE32_DIFF_VERSION;
    rep.is_original_pe32 = 0u;
    rep.shim_mask = 0u;
    rep.total_vectors = PE32_DIFF_TOTAL_VECTORS;

    runProgression(rep);
    runMana(rep);
    runSpellResist(rep);
    runEvtVm(rep);
    runAudio3d(rep);
    runAiUtility(rep);

    if (injectFault) {
        // Intentional deterministic negative control: mutate one mana output.
        rep.mana[3].final_mana_fp8 ^= 1u;
    }

    std::ofstream out(outPath, std::ios::binary | std::ios::trunc);
    if (!out) {
        std::cerr << "failed to open output: " << outPath << "\n";
        return 3;
    }
    out.write(reinterpret_cast<const char*>(&rep), static_cast<std::streamsize>(sizeof(rep)));
    if (!out) {
        std::cerr << "failed to write output: " << outPath << "\n";
        return 4;
    }
    return 0;
}
