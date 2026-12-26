#include "pe32_music_cd_fmv.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace mnm::audio;

void require(bool cond, const std::string& msg) {
    if (!cond)
        throw std::runtime_error("pe32-music-cd-fmv-test FAIL: " + msg);
}

void testMusicCfgLoaderAndCursor() {
    // General clamps [0, 13]
    require(pe32ClampGeneralTrack(-5) == 0, "general negative -> 0");
    require(pe32ClampGeneralTrack(0) == 0, "general 0 -> 0");
    require(pe32ClampGeneralTrack(2) == 2, "general 2 -> 2");
    require(pe32ClampGeneralTrack(13) == 13, "general 13 -> 13");
    require(pe32ClampGeneralTrack(14) == 13, "general 14 -> 13");
    require(pe32ClampGeneralTrack(999) == 13, "general 999 -> 13");

    // Battle token clamp: <= 0 -> 0 (preserves Law=-1 / Chaos=-1 binary quirk)
    require(pe32ClampBattleTrackToken(-1) == 0, "battle token -1 -> 0");
    require(pe32ClampBattleTrackToken(0) == 0, "battle token 0 -> 0");
    require(pe32ClampBattleTrackToken(7) == 7, "battle token 7 -> 7");

    // Retail CFG/music.cfg + trailing '=' stripping (0x0058f659) + 14-track cap
    const std::string cfg =
        "; comment\n"
        "[GENERAL]\n"
        "mainTrack = 2\n"
        "realmTrack = 4\n"
        "battleEndTrack = 99\n"
        "[BATTLE_TRACKS]\n"
        "Celtic = 3,4,9=,10\n"
        "Greek = 5,6,9,10,11\n"
        "Medieval = 7,8,9,10,11,12\n"
        "Law = -1\n"
        "Chaos = -1\n"
        "Huge = 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16\n";

    const auto parsed = parsePe32MusicCfg(cfg);
    require(parsed.mainTrack == 2 && parsed.realmTrack == 4 && parsed.battleEndTrack == 13,
            "general tracks clamped [0, 13]");
    require(parsed.battleTracks.at("Celtic").clampedTracks ==
                std::vector<std::int32_t>({3, 4, 9, 10}),
            "Celtic tracks with '=' stripped");
    require(parsed.battleTracks.at("Law").rawTracks == std::vector<std::int32_t>({-1}) &&
                parsed.battleTracks.at("Law").clampedTracks == std::vector<std::int32_t>({0}) &&
                parsed.battleTracks.at("Law").isRandomisedWildcard,
            "Law=-1 raw vs clamped [0] binary quirk and wildcard flag");
    require(parsed.battleTracks.at("Huge").clampedTracks.size() == 14u,
            "capped at kPe32MaxTracksPlusOne=14");

    // Native fix vs strict PE32 quirk for Law=-1 / Chaos=-1 wildcard regions:
    {
        const std::string retailOnlyCfg =
            "[GENERAL]\nmainTrack=2\nrealmTrack=4\nbattleEndTrack=13\n"
            "[BATTLE_TRACKS]\n"
            "Celtic=3,4,9,10\nGreek=5,6,9,10,11\nMedieval=7,8,9,10,11,12\n"
            "Law=-1\nChaos=-1\n";
        Pe32MusicTracks mtLawNative;
        require(mtLawNative.load(retailOnlyCfg, "Law", false), "load Law native");
        require(mtLawNative.isRandomisedWildcard() &&
                    mtLawNative.tracks() ==
                        std::vector<std::int32_t>({3, 4, 5, 6, 7, 8, 9, 10, 11, 12}),
                "native fix expands Law=-1 wildcard to all battle CD tracks 3..12");

        Pe32MusicTracks mtLawStrict;
        require(mtLawStrict.load(retailOnlyCfg, "Law", true), "load Law strict PE32");
        require(mtLawStrict.isRandomisedWildcard() &&
                    mtLawStrict.tracks() == std::vector<std::int32_t>({0}),
                "strict PE32 mode preserves Law=-1 -> [0] clamp quirk");
    }

    // Pe32MusicTracks cursor iterator (0x0058f6c0 / 0x0058f6d0)
    Pe32MusicTracks mt;
    require(mt.load(cfg, "Celtic"), "load Celtic");
    require(mt.trackCount() == 4u && mt.mainTrack() == 2 && mt.realmTrack() == 4 &&
                mt.battleEndTrack() == 13,
            "Pe32MusicTracks header fields");
    require(mt.nextTrack() == 3 && mt.nextTrack() == 4 && mt.nextTrack() == 9 &&
                mt.nextTrack() == 10 && mt.nextTrack() == -1,
            "MusicTracks sequential iteration + -1 sentinel");
    mt.reset();
    require(mt.nextTrack() == 3, "MusicTracks Reset()");
    require(!mt.load(cfg, "NonExistent"), "missing region returns false");
}

void testRegionSelectorAndDeduplication() {
    require(pe32SelectBattleMusicRegionKey("Celtic", "ignored\\foo.map") == "Celtic",
            "non-Multiplayer uses override directly");
    require(pe32SelectBattleMusicRegionKey("Multiplayer", "Medieval\\MCsec00.map") == "Medieval",
            "Multiplayer slices before first backslash");
    require(pe32SelectBattleMusicRegionKey("Multiplayer", "Greek") == "Greek",
            "Multiplayer with no backslash returns mapPath");

    require(!pe32ShouldRestartSingleTrack(2, 2), "same track skips restart");
    require(pe32ShouldRestartSingleTrack(2, 4), "different track restarts");
    require(pe32ShouldRestartSingleTrack(0, 2), "stopped (0) starts target track");
}

void testVolumeFadeTmsfAndPlaylistEngine() {
    // 16-level volume scale 0..15 <-> 0..65535 (0x00482190 / 0x004818f4)
    {
        const auto zero = pe32CdVolumeToMixerRaw(0);
        require(zero.mixerRaw == 0u && !zero.enabled, "level 0 disables");
        const auto neg = pe32CdVolumeToMixerRaw(-3);
        require(neg.mixerRaw == 0u && !neg.enabled, "negative level disables");
        const auto hi = pe32CdVolumeToMixerRaw(99);
        require(hi.mixerRaw == 65535u && hi.enabled, "level >15 clamps to 15 (65535)");

        for (std::int32_t lvl = 0; lvl <= 15; ++lvl) {
            const auto res = pe32CdVolumeToMixerRaw(lvl);
            require(res.mixerRaw == static_cast<std::uint16_t>(lvl * 4369),
                    "level * 0x1111 exact");
            require(res.enabled == (lvl > 0), "enabled iff level > 0");
            require(pe32MixerRawToCdVolume(res.mixerRaw) == lvl,
                    "0x78007801 >> 43 exact round-trip");
        }
    }

    // Fade step delay & total fade duration (0x00482111)
    require(pe32CdFadeStepDelayMs(0) == 0 && pe32CdTotalFadeMs(0) == 0, "fade 0 -> 0");
    require(pe32CdFadeStepDelayMs(15) == 33 && pe32CdTotalFadeMs(15) == 495, "level 15 -> 33ms/495ms");
    require(pe32CdFadeStepDelayMs(10) == 50 && pe32CdTotalFadeMs(10) == 500, "level 10 -> 50ms/500ms");

    // TMSF play flags & last-track fallback (0x00481dc0)
    {
        const auto mid = pe32CdPlaySingleTrackParams(4u, 13u);
        require(mid.flags == kPe32MciPlayFromToNotify && mid.dwFrom == 4u && mid.dwTo == 5u,
                "mid-disc track uses FROM|TO|NOTIFY");
        const auto last = pe32CdPlaySingleTrackParams(13u, 13u);
        require(last.flags == kPe32MciPlayFromNotify && last.dwFrom == 13u && last.dwTo == 0u,
                "last track falls back to FROM|NOTIFY");
    }

    // Playlist next index & loop/stop semantics (0x00481f30)
    {
        const std::vector<std::int32_t> tracks = {3, 4, 9, 10};
        require(pe32CdPlaylistNextIndex(tracks, 0u, true) == 1, "0 -> 1");
        require(pe32CdPlaylistNextIndex(tracks, 3u, true) == 0, "loop wrap 3 -> 0");
        require(pe32CdPlaylistNextIndex(tracks, 3u, false) == kPe32CdErrPlaylistEnd,
                "non-loop end -> -3");
        const std::vector<std::int32_t> withZero = {3, 0, 9};
        require(pe32CdPlaylistNextIndex(withZero, 0u, false) == kPe32CdErrPlaylistEnd,
                "zero sentinel stops advance");
    }

    // Pe32CdPlaylistEngine capacity 99 / -2, empty -4, random 100-swap, notify -8, pause, volume
    {
        Pe32CdPlaylistEngine eng;
        require(eng.playSequential(true) == kPe32CdErrPlaylistEmpty, "empty playSequential -> -4");

        for (std::int32_t i = 0; i < 99; ++i)
            require(eng.addTrack(i + 2) == 0, "addTrack within 99 cap");
        require(eng.addTrack(101) == kPe32CdErrPlaylistFull, "100th addTrack -> -2");

        eng.clearTracks();
        require(eng.stagedTracks().empty(), "clearTracks empties staged");

        // Empty staged playRandom enumerates 1..discTrackCount and runs 100 swaps
        std::uint32_t rng = 0x12345678u;
        auto nextRng = [&rng]() {
            rng = rng * 1664525u + 1013904223u;
            return rng;
        };
        require(eng.playRandom(true, 13u, nextRng) == 0, "empty staged playRandom populates disc");
        require(eng.activeTracks().size() == 13u && eng.playing(), "13 disc tracks active");
        std::set<std::int32_t> uniqueTracks(eng.activeTracks().begin(), eng.activeTracks().end());
        require(uniqueTracks.size() == 13u && *uniqueTracks.begin() == 1 &&
                    *uniqueTracks.rbegin() == 13,
                "100-swap shuffle is a permutation of 1..13");

        require(eng.onNotify(kPe32MciNotifyFailure) == kPe32CdErrNotifyFailure,
                "MCI_NOTIFY_FAILURE -> -8");
        const std::int32_t t0 = eng.currentTrack();
        require(eng.onNotify(kPe32MciNotifySuccess) == 0 && eng.cursor() == 1u &&
                    eng.currentTrack() != t0,
                "MCI_NOTIFY_SUCCESS advances cursor");

        require(eng.togglePause() && eng.paused(), "pause");
        require(eng.togglePause() && !eng.paused(), "resume");

        eng.stop(true);
        require(!eng.playing() && eng.lastFadeMs() == 495 && eng.getVolumeLevel() == 15,
                "fade stop records 495 ms and restores initial volume 15");

        // Volume 0 stops active playback
        require(eng.playSequential(false) == 0 && eng.playing(), "restart");
        const auto v0 = eng.setVolume(0);
        require(!v0.enabled && !eng.playing() && eng.getVolumeLevel() == 0,
                "setVolume(0) disables and stops playback");
    }
}

void testFmvDiscVerificationTable() {
    require(std::string(pe32FmvRelativePath(Pe32FmvFileId::Intro0)) == "FMV/Intro0.avi", "Intro0 path");
    require(std::string(pe32FmvOriginalBackslashPath(Pe32FmvFileId::Medieval)) == "fmv\\Medieval.avi",
            "Medieval original path");

    // Verify exact language 0..5 expected byte sizes (0x004826a0..0x004826ff)
    require(pe32ExpectedFmvByteSize(Pe32FmvFileId::Intro0, 0u) == 0x02411400u, "Intro0 lang0");
    require(pe32ExpectedFmvByteSize(Pe32FmvFileId::Intro0, 5u) == 0x0245f800u, "Intro0 lang5");
    require(pe32ExpectedFmvByteSize(Pe32FmvFileId::Intro1, 0u) == 0x01423a00u, "Intro1 lang0");
    require(pe32ExpectedFmvByteSize(Pe32FmvFileId::Intro1, 1u) == 0x014b1400u, "Intro1 lang1");
    require(pe32ExpectedFmvByteSize(Pe32FmvFileId::Medieval, 0u) == 0x00d88200u, "Medieval lang0");
    require(pe32ExpectedFmvByteSize(Pe32FmvFileId::Medieval, 5u) == 0x00a9b800u, "Medieval lang5");
    require(pe32ExpectedFmvByteSize(Pe32FmvFileId::Greek, 0u) == 0x00546e00u, "Greek lang0");
    require(pe32ExpectedFmvByteSize(Pe32FmvFileId::Greek, 5u) == 0x0056e600u, "Greek lang5");
    require(!pe32ExpectedFmvByteSize(Pe32FmvFileId::Greek, 6u).has_value(), "lang 6 out of range");

    require(pe32ExpectedFmvByteSizeByName("fmv\\intro0.avi", 0u) == 0x02411400u, "lookup by path");
    require(pe32ExpectedFmvByteSizeByName("Greek.avi", 5u) == 0x0056e600u, "lookup by basename");
    require(!pe32ExpectedFmvByteSizeByName("Celtic.avi", 0u).has_value(),
            "Celtic.avi is not in VerifyDisc 4-file table");

    // Strict check vs No-CD bypass
    require(pe32VerifyFmvDiscFile(Pe32FmvFileId::Intro0, 0u, 37819392ull, false),
            "exact Intro0 size passes strict verify");
    require(!pe32VerifyFmvDiscFile(Pe32FmvFileId::Intro0, 0u, 12345ull, false),
            "wrong size fails strict verify");
    require(pe32VerifyFmvDiscFile(Pe32FmvFileId::Intro0, 0u, 12345ull, true),
            "No-CD bypass accepts any size");

    // Cover all 4 FMV enum branches, unknown enum fallback, and by-name variants.
    require(std::string(pe32FmvRelativePath(Pe32FmvFileId::Intro1)) == "FMV/Intro1.avi", "Intro1 rel");
    require(std::string(pe32FmvRelativePath(Pe32FmvFileId::Medieval)) == "FMV/Medieval.avi", "Med rel");
    require(std::string(pe32FmvRelativePath(Pe32FmvFileId::Greek)) == "FMV/Greek.avi", "Greek rel");
    require(std::string(pe32FmvRelativePath(static_cast<Pe32FmvFileId>(99))) == "", "Invalid rel");
    require(std::string(pe32FmvOriginalBackslashPath(Pe32FmvFileId::Intro0)) == "fmv\\intro0.avi",
            "Intro0 orig");
    require(std::string(pe32FmvOriginalBackslashPath(Pe32FmvFileId::Intro1)) == "fmv\\intro1.avi",
            "Intro1 orig");
    require(std::string(pe32FmvOriginalBackslashPath(Pe32FmvFileId::Greek)) == "fmv\\Greek.avi",
            "Greek orig");
    require(std::string(pe32FmvOriginalBackslashPath(static_cast<Pe32FmvFileId>(99))) == "",
            "Invalid orig");
    require(pe32ExpectedFmvByteSizeByName("FMV/Intro1.avi", 0u) == 0x01423a00u, "Intro1 by name");
    require(pe32ExpectedFmvByteSizeByName("Medieval.avi", 0u) == 0x00d88200u, "Medieval by name");

    // Cover Pe32MusicTracks regionKey == nullopt & playlist engine edge branches.
    Pe32MusicTracks tracks;
    require(tracks.load("[GENERAL]\nmainTrack=2\nrealmTrack=4\nbattleEndTrack=13\n", std::nullopt),
            "nullopt regionKey succeeds");
    require(tracks.nextTrack() == -1, "empty tracks nextTrack returns -1");

    Pe32CdPlaylistEngine eng;
    require(!eng.togglePause(), "togglePause when stopped returns false");
    require(eng.currentTrack() == 0, "currentTrack when stopped returns 0");
    eng.stop(true);
    require(eng.lastFadeMs() == 0, "stop when stopped clears lastFadeMs");
    require(eng.playRandom(false, 0u, [] { return 1u; }) == kPe32CdErrPlaylistEmpty,
            "playRandom with 0 disc tracks returns empty error");
    require(eng.addTrack(3) == 0 && eng.addTrack(5) == 0, "add 2 tracks");
    std::uint32_t rng = 123u;
    require(eng.playRandom(false, 12u, [&] { rng = rng * 1664525u + 1013904223u; return rng; }) == 0,
            "playRandom with staged tracks shuffles");
    require(eng.onNotify(0u) == 0, "non-success non-failure notify ignored");
    require(eng.onNotify(kPe32MciNotifySuccess) == 0, "advance to 2nd track");
    require(eng.onNotify(kPe32MciNotifySuccess) == kPe32CdErrPlaylistEnd, "end of non-looping playlist");
    require(!eng.playing(), "stopped after playlist end");
}

void testInstalledMediaIfPresent(const std::filesystem::path& mediaRoot) {
    const auto cfgPath = mediaRoot / "CFG" / "music.cfg";
    if (std::filesystem::is_regular_file(cfgPath)) {
        std::ifstream f(cfgPath);
        std::ostringstream ss;
        ss << f.rdbuf();
        const auto parsed = parsePe32MusicCfg(ss.str());
        require(parsed.mainTrack == 2 && parsed.realmTrack == 4 && parsed.battleEndTrack == 13,
                "installed CFG/music.cfg [GENERAL]");
        require(parsed.battleTracks.at("Celtic").clampedTracks ==
                    std::vector<std::int32_t>({3, 4, 9, 10}),
                "installed Celtic tracks");
        require(parsed.battleTracks.at("Greek").clampedTracks ==
                    std::vector<std::int32_t>({5, 6, 9, 10, 11}),
                "installed Greek tracks");
        require(parsed.battleTracks.at("Medieval").clampedTracks ==
                    std::vector<std::int32_t>({7, 8, 9, 10, 11, 12}),
                "installed Medieval tracks");
        require(parsed.battleTracks.at("Law").clampedTracks == std::vector<std::int32_t>({0}) &&
                    parsed.battleTracks.at("Chaos").clampedTracks == std::vector<std::int32_t>({0}),
                "installed Law/Chaos clamped [0]");
    }

    const std::array<Pe32FmvFileId, 4> files = {
        Pe32FmvFileId::Intro0,
        Pe32FmvFileId::Intro1,
        Pe32FmvFileId::Medieval,
        Pe32FmvFileId::Greek,
    };
    for (const auto id : files) {
        const auto p = mediaRoot / pe32FmvRelativePath(id);
        if (std::filesystem::is_regular_file(p)) {
            const std::uint64_t sz = std::filesystem::file_size(p);
            require(pe32VerifyFmvDiscFile(id, 0u, sz, false),
                    std::string("installed FMV strict size match: ") + pe32FmvRelativePath(id));
        }
    }
}

} // namespace

int main(int argc, char** argv) {
    try {
        testMusicCfgLoaderAndCursor();
        testRegionSelectorAndDeduplication();
        testVolumeFadeTmsfAndPlaylistEngine();
        testFmvDiscVerificationTable();
        if (argc >= 2) {
            testInstalledMediaIfPresent(argv[1]);
        } else if (std::filesystem::exists("working/game-nocd/CFG/music.cfg")) {
            testInstalledMediaIfPresent("working/game-nocd");
        }
        std::cout << "pe32-music-cd-fmv-test: all checks passed\n";
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << '\n';
        return 1;
    }
}
