#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mnm::audio {

// Exact static PE32 Redbook CD Audio (CDAudio, 0x00481490..0x004826ff),
// CFG/music.cfg track loader & iterator (MusicTracks, 0x0058f3c0..0x0058f6e8),
// game-state music dispatch rules (0x0046a370, 0x0046b24b, 0x0047482b, 0x0055229b),
// and FMV .AVI disc verification tables (0x004822a0..0x004826ff) recovered from
// No-CD Chaos.exe (40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168).
//
// Authoritative reference: research/runtime/pe32-music-cd-fmv.md and
// tools/verify-pe32-music-cd-fmv.py.
//
// Scope boundary: Pure-native C++17 static PE32 rules with zero Qt, Wine, MCI,
// or PE32 hook dependencies. Live runtime observation (live_equivalence) and
// live_replacement remain separate unpromoted milestones.

// ---------------------------------------------------------------------------
// 1. Authoritative PE32 Constants
// ---------------------------------------------------------------------------

inline constexpr std::int32_t kPe32MaxTracksPlusOne = 14;         // 0x005f1a90 (0x0e)
inline constexpr std::int32_t kPe32GeneralTrackMax = 13;          // g_maxTracksPlusOne - 1
inline constexpr std::size_t kPe32CdPlaylistCapacity = 99u;       // 0x00481860 (0x63)
inline constexpr std::size_t kPe32CdPlaylistLastAdvanceIndex = 98u; // 0x00481fb0 (0x62)
inline constexpr std::uint32_t kPe32CdShuffleSwapCount = 100u;    // 0x00481afc (0x64)

inline constexpr std::int32_t kPe32CdVolumeMaxLevel = 15;         // 0x004821be (0x0f)
inline constexpr std::uint16_t kPe32CdVolumeMixerStep = 0x1111u;  // 4369 (15 * 4369 = 65535)
inline constexpr std::uint64_t kPe32CdVolumeReciprocal = 0x78007801ull; // 0x004818f4 >> 43
inline constexpr std::int32_t kPe32CdFadeMsNumerator = 1000;      // (1000 / V_init) / 2

inline constexpr std::int32_t kPe32CdErrPlaylistFull = -2;        // 0xfffffffe
inline constexpr std::int32_t kPe32CdErrPlaylistEnd = -3;         // 0xfffffffd
inline constexpr std::int32_t kPe32CdErrPlaylistEmpty = -4;       // 0xfffffffc
inline constexpr std::int32_t kPe32CdErrMixerFailure = -6;        // 0xfffffffa
inline constexpr std::int32_t kPe32CdErrNotifyFailure = -8;       // 0xfffffff8

inline constexpr std::uint32_t kPe32MciFormatTmsf = 10u;          // 0x0a
inline constexpr std::uint32_t kPe32MciPlayFromToNotify = 0x0du;  // MCI_NOTIFY|MCI_FROM|MCI_TO
inline constexpr std::uint32_t kPe32MciPlayFromNotify = 0x05u;    // MCI_NOTIFY|MCI_FROM (last track)
inline constexpr std::uint32_t kPe32MciNotifySuccess = 1u;
inline constexpr std::uint32_t kPe32MciNotifyFailure = 8u;

inline constexpr std::size_t kPe32FmvFileCount = 4u;
inline constexpr std::size_t kPe32FmvLanguageCount = 6u;

// ---------------------------------------------------------------------------
// 2. CFG/music.cfg Loader & MusicTracks Iterator (0x0058f3c0..0x0058f6e8)
// ---------------------------------------------------------------------------

// Exact 0x0058f4a3..0x0058f4c5 [GENERAL] clamp: [0, maxTracksPlusOne - 1] ([0, 13]).
std::int32_t pe32ClampGeneralTrack(std::int32_t value,
                                   std::int32_t maxTracksPlusOne = kPe32MaxTracksPlusOne) noexcept;

// Exact 0x0058f690..0x0058f69b [BATTLE_TRACKS] token clamp: non-positive -> 0
// (preserves the original Chaos.exe quirk where Law = -1 / Chaos = -1 clamps to [0]).
std::int32_t pe32ClampBattleTrackToken(std::int32_t value) noexcept;

struct Pe32MusicCfgRegion {
    std::vector<std::int32_t> rawTracks;     // Raw atoi tokens (up to 14), preserves -1 wildcard.
    std::vector<std::int32_t> clampedTracks; // Exact 0x0058f690 clamped tokens (<= 0 -> 0).
    bool isRandomisedWildcard = false;       // True when rawTracks == {-1} ("randomise tracks on CD").
};

struct Pe32MusicCfgParsed {
    std::int32_t mainTrack = 0;      // [GENERAL] mainTrack, clamped [0, 13]
    std::int32_t realmTrack = 0;     // [GENERAL] realmTrack, clamped [0, 13]
    std::int32_t battleEndTrack = 0; // [GENERAL] battleEndTrack, clamped [0, 13]
    std::map<std::string, Pe32MusicCfgRegion> battleTracks;
};

// Parses CFG/music.cfg matching LoadMusicCfg (0x0058f3c0) semantics:
// strips ';' comments, strips trailing '=' on comma tokens (0x0058f659),
// caps each region list at 14 entries, and records both raw and clamped tokens.
Pe32MusicCfgParsed parsePe32MusicCfg(std::string_view iniText);

// INTENTIONAL NATIVE FIX (RBF-05, see docs/retail-bug-fixes.md):
// When strictPe32WildcardClamp=false (native default), regions configured with "-1"
// (Law=-1, Chaos=-1) expand to the sorted unique battle CD tracks instead of clamping to [0].
class Pe32MusicTracks final {
public:
    bool load(std::string_view iniText,
              std::optional<std::string_view> regionKey = std::nullopt,
              bool strictPe32WildcardClamp = false);
    void reset() noexcept { cursor_ = 0u; }
    std::int32_t nextTrack() noexcept;

    std::int32_t mainTrack() const noexcept { return mainTrack_; }
    std::int32_t realmTrack() const noexcept { return realmTrack_; }
    std::int32_t battleEndTrack() const noexcept { return battleEndTrack_; }
    std::size_t trackCount() const noexcept { return tracks_.size(); }
    const std::vector<std::int32_t>& tracks() const noexcept { return tracks_; }
    std::size_t cursor() const noexcept { return cursor_; }
    bool isRandomisedWildcard() const noexcept { return isRandomisedWildcard_; }

private:
    std::vector<std::int32_t> tracks_;
    std::int32_t mainTrack_ = 0;
    std::int32_t realmTrack_ = 0;
    std::int32_t battleEndTrack_ = 0;
    std::size_t cursor_ = 0u;
    bool isRandomisedWildcard_ = false;
};

// ---------------------------------------------------------------------------
// 3. Game-State Music Dispatch Helpers (0x0046a370, 0x0046b24b, 0x0047482b, 0x0055229b)
// ---------------------------------------------------------------------------

// Exact 0x0046a374..0x0046a3f9 battle music region selector:
// if regionOverride == "Multiplayer", slices mapPath before the first '\\';
// otherwise returns regionOverride unchanged.
std::string pe32SelectBattleMusicRegionKey(std::string_view regionOverride,
                                           std::string_view mapPath);

// Exact single-track deduplication guard across Main Menu (0x0046b24b),
// Realm Map (0x0055229b), and Battle End (0x0047482b):
// returns true iff currentTrack != targetTrack (playback should switch).
constexpr bool pe32ShouldRestartSingleTrack(std::int32_t currentTrack,
                                            std::int32_t targetTrack) noexcept {
    return currentTrack != targetTrack;
}

// ---------------------------------------------------------------------------
// 4. Redbook CD Audio Volume, Fade, TMSF Params, Shuffle & Playlist Engine
// ---------------------------------------------------------------------------

struct Pe32CdVolumeResult {
    std::uint16_t mixerRaw = 0u; // 0..65535 (level * 0x1111)
    bool enabled = false;        // false when level <= 0
};

// Exact CDAudio::SetVolume (0x00482190): level 0..15 -> level * 4369 (0x1111).
Pe32CdVolumeResult pe32CdVolumeToMixerRaw(std::int32_t level) noexcept;

// Exact CDAudio::GetVolume (0x004818f4): (rawVol * 0x78007801) >> 43 -> 0..15.
std::int32_t pe32MixerRawToCdVolume(std::uint32_t rawVol) noexcept;

// Exact CDAudio::Stop(fadeOut=true) per-step delay (0x00482111..0x0048211c):
// (1000 / initialLevel) / 2 ms (0 if initialLevel <= 0).
std::int32_t pe32CdFadeStepDelayMs(std::int32_t initialLevel) noexcept;

// Total fade-out duration across initialLevel steps (e.g., level 15 -> 15 * 33 = 495 ms).
std::int32_t pe32CdTotalFadeMs(std::int32_t initialLevel) noexcept;

struct Pe32MciPlayParams {
    std::uint32_t flags = kPe32MciPlayFromToNotify;
    std::uint32_t dwFrom = 0u;
    std::uint32_t dwTo = 0u;
};

// Exact CDAudio::PlaySingleTrack (0x00481dc0) TMSF play flags & last-track fallback:
// primary uses 0x0d (FROM|TO|NOTIFY) with dwTo=(track+1)&0xff;
// final track (track == numTracks) falls back to 0x05 (FROM|NOTIFY) with dwTo=0.
Pe32MciPlayParams pe32CdPlaySingleTrackParams(std::uint32_t track,
                                              std::uint32_t numTracks) noexcept;

// Exact CDAudio::OnNotifySuccess (0x00481f30) playlist cursor advancement:
// returns next active index, 0 on loop wrap, or kPe32CdErrPlaylistEnd (-3) on stop.
std::int32_t pe32CdPlaylistNextIndex(const std::vector<std::int32_t>& activeTracks,
                                     std::size_t currentIndex,
                                     bool loop) noexcept;

// Exact 0x00481afc / 0x00481b8d 100-swap in-place shuffle using (rngWord & 0x7fffffff) % count.
void pe32CdShuffle100Swaps(std::vector<std::int32_t>& tracks,
                           const std::function<std::uint32_t()>& nextRngWord);

// Pure-native state machine mirroring Chaos.exe CDAudio (0x00481860..0x00482296).
class Pe32CdPlaylistEngine final {
public:
    std::int32_t addTrack(std::int32_t track);
    void clearTracks() noexcept;
    std::int32_t playSequential(bool loop);
    std::int32_t playRandom(bool loop,
                            std::uint32_t discTrackCount,
                            const std::function<std::uint32_t()>& nextRngWord);
    std::int32_t onNotify(std::uint32_t notifyCode) noexcept;
    bool togglePause() noexcept;
    void stop(bool fadeOut = false) noexcept;
    Pe32CdVolumeResult setVolume(std::int32_t level) noexcept;
    std::int32_t getVolumeLevel() const noexcept { return pe32MixerRawToCdVolume(mixerRawVolume_); }
    std::uint16_t mixerRawVolume() const noexcept { return mixerRawVolume_; }

    bool enabled() const noexcept { return enabled_; }
    bool playing() const noexcept { return playing_; }
    bool paused() const noexcept { return paused_; }
    bool looping() const noexcept { return looping_; }
    std::int32_t lastFadeMs() const noexcept { return lastFadeMs_; }
    std::int32_t currentTrack() const noexcept;
    std::size_t cursor() const noexcept { return cursor_; }
    const std::vector<std::int32_t>& stagedTracks() const noexcept { return staged_; }
    const std::vector<std::int32_t>& activeTracks() const noexcept { return active_; }

private:
    std::vector<std::int32_t> staged_;
    std::vector<std::int32_t> active_;
    std::size_t cursor_ = 0u;
    std::uint16_t mixerRawVolume_ = static_cast<std::uint16_t>(kPe32CdVolumeMaxLevel * kPe32CdVolumeMixerStep);
    bool enabled_ = true;
    bool playing_ = false;
    bool paused_ = false;
    bool looping_ = false;
    std::int32_t lastFadeMs_ = 0;
};

// ---------------------------------------------------------------------------
// 5. FMV .AVI Disc Verification Table & No-CD Bypass (0x004822a0..0x004826ff)
// ---------------------------------------------------------------------------

enum class Pe32FmvFileId : std::uint8_t {
    Intro0 = 0,   // fmv\intro0.avi
    Intro1 = 1,   // fmv\intro1.avi
    Medieval = 2, // fmv\Medieval.avi
    Greek = 3,    // fmv\Greek.avi
};

const char* pe32FmvRelativePath(Pe32FmvFileId fileId) noexcept;
const char* pe32FmvOriginalBackslashPath(Pe32FmvFileId fileId) noexcept;

// Exact 0x004826a0..0x004826ff per-language (0..5) GetFileSize byte expectation.
std::optional<std::uint32_t> pe32ExpectedFmvByteSize(Pe32FmvFileId fileId,
                                                     std::uint32_t languageId) noexcept;
std::optional<std::uint32_t> pe32ExpectedFmvByteSizeByName(std::string_view filename,
                                                           std::uint32_t languageId) noexcept;

// Exact CDAudio::VerifyDisc (0x004822a0..0x004826ff):
// - If noCdBypass == true (0x006e2030 != 0 or 0x004825f8 NOP patch), succeeds immediately.
// - Otherwise requires actualBytes == expected byte size for (fileId, languageId).
bool pe32VerifyFmvDiscFile(Pe32FmvFileId fileId,
                           std::uint32_t languageId,
                           std::uint64_t actualBytes,
                           bool noCdBypass = true) noexcept;

} // namespace mnm::audio
