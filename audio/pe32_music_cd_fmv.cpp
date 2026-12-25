#include "pe32_music_cd_fmv.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <utility>

namespace mnm::audio {
namespace {

std::string trimAscii(std::string_view sv) {
    std::size_t a = 0;
    while (a < sv.size() && std::isspace(static_cast<unsigned char>(sv[a])))
        ++a;
    std::size_t b = sv.size();
    while (b > a && std::isspace(static_cast<unsigned char>(sv[b - 1])))
        --b;
    return std::string(sv.substr(a, b - a));
}

std::string toUpperAscii(std::string_view sv) {
    std::string out(sv.size(), '\0');
    for (std::size_t i = 0; i < sv.size(); ++i)
        out[i] = static_cast<char>(std::toupper(static_cast<unsigned char>(sv[i])));
    return out;
}

std::string toLowerAscii(std::string_view sv) {
    std::string out(sv.size(), '\0');
    for (std::size_t i = 0; i < sv.size(); ++i)
        out[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(sv[i])));
    return out;
}

// Exact C atoi semantics matching 0x0059c5a4.
std::int32_t parseAtoi(std::string_view sv) noexcept {
    const std::string s = trimAscii(sv);
    if (s.empty())
        return 0;
    return static_cast<std::int32_t>(std::strtol(s.c_str(), nullptr, 10));
}

// Exact 0x004826a0..0x004826ff expected FMV byte sizes for languages 0..5.
constexpr std::array<std::array<std::uint32_t, kPe32FmvLanguageCount>, kPe32FmvFileCount>
    kFmvExpectedSizes{{
        // Intro0 (0x004826a0)
        {{0x02411400u, 0x02411400u, 0x02412c00u, 0x02412c00u, 0x02411800u, 0x0245f800u}},
        // Intro1 (0x004826b8)
        {{0x01423a00u, 0x014b1400u, 0x014ab000u, 0x014a9800u, 0x014b2200u, 0x0146e000u}},
        // Medieval (0x004826d0)
        {{0x00d88200u, 0x00defa00u, 0x00df9400u, 0x00df9400u, 0x00df0600u, 0x00a9b800u}},
        // Greek (0x004826e8)
        {{0x00546e00u, 0x00546e00u, 0x00546e00u, 0x00546e00u, 0x00546e00u, 0x0056e600u}},
    }};

} // namespace

// ---------------------------------------------------------------------------
// 2. CFG/music.cfg Loader & MusicTracks Iterator
// ---------------------------------------------------------------------------

std::int32_t pe32ClampGeneralTrack(std::int32_t value, std::int32_t maxTracksPlusOne) noexcept {
    const std::int64_t clampedLow = (value > 0) ? std::int64_t(value) : 0LL;
    const std::int64_t upper = std::max<std::int64_t>(0LL, std::int64_t(maxTracksPlusOne) - 1LL);
    return static_cast<std::int32_t>((clampedLow >= upper) ? upper : clampedLow);
}

std::int32_t pe32ClampBattleTrackToken(std::int32_t value) noexcept {
    return (value > 0) ? value : 0;
}

Pe32MusicCfgParsed parsePe32MusicCfg(std::string_view iniText) {
    Pe32MusicCfgParsed out;
    std::string section;
    std::size_t pos = 0u;
    while (pos <= iniText.size()) {
        const std::size_t nl = iniText.find('\n', pos);
        const std::size_t end = (nl == std::string_view::npos) ? iniText.size() : nl;
        std::string_view rawLine = iniText.substr(pos, end - pos);
        pos = (nl == std::string_view::npos) ? iniText.size() + 1u : nl + 1u;

        if (const std::size_t semi = rawLine.find(';'); semi != std::string_view::npos)
            rawLine = rawLine.substr(0, semi);
        const std::string line = trimAscii(rawLine);
        if (line.empty())
            continue;
        if (line.front() == '[' && line.back() == ']') {
            section = toUpperAscii(trimAscii(std::string_view(line).substr(1u, line.size() - 2u)));
            continue;
        }
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos)
            continue;
        const std::string key = trimAscii(std::string_view(line).substr(0u, eq));
        const std::string val = trimAscii(std::string_view(line).substr(eq + 1u));
        if (key.empty())
            continue;

        if (section == "GENERAL") {
            const std::string keyLower = toLowerAscii(key);
            if (keyLower == "maintrack") {
                out.mainTrack = pe32ClampGeneralTrack(parseAtoi(val));
            } else if (keyLower == "realmtrack") {
                out.realmTrack = pe32ClampGeneralTrack(parseAtoi(val));
            } else if (keyLower == "battleendtrack") {
                out.battleEndTrack = pe32ClampGeneralTrack(parseAtoi(val));
            }
        } else if (section == "BATTLE_TRACKS") {
            Pe32MusicCfgRegion region;
            std::size_t p = 0u;
            while (p <= val.size() &&
                   region.rawTracks.size() < static_cast<std::size_t>(kPe32MaxTracksPlusOne)) {
                const std::size_t comma = val.find(',', p);
                std::string_view tok =
                    std::string_view(val).substr(p, comma == std::string::npos ? comma : comma - p);
                // Exact 0x0058f659: strip trailing '=' if present.
                if (const std::size_t tokEq = tok.find('='); tokEq != std::string_view::npos)
                    tok = tok.substr(0u, tokEq);
                const std::string clean = trimAscii(tok);
                if (!clean.empty()) {
                    const std::int32_t raw = parseAtoi(clean);
                    region.rawTracks.push_back(raw);
                    region.clampedTracks.push_back(pe32ClampBattleTrackToken(raw));
                }
                if (comma == std::string::npos)
                    break;
                p = comma + 1u;
            }
            region.isRandomisedWildcard =
                (region.rawTracks.size() == 1u && region.rawTracks[0] == -1);
            out.battleTracks[key] = std::move(region);
        }
    }
    return out;
}

bool Pe32MusicTracks::load(std::string_view iniText,
                           std::optional<std::string_view> regionKey,
                           bool strictPe32WildcardClamp) {
    const Pe32MusicCfgParsed parsed = parsePe32MusicCfg(iniText);
    mainTrack_ = parsed.mainTrack;
    realmTrack_ = parsed.realmTrack;
    battleEndTrack_ = parsed.battleEndTrack;
    tracks_.clear();
    cursor_ = 0u;
    isRandomisedWildcard_ = false;

    if (!regionKey.has_value())
        return true;

    const std::string wantedLower = toLowerAscii(*regionKey);
    for (const auto& [k, reg] : parsed.battleTracks) {
        if (toLowerAscii(k) == wantedLower) {
            isRandomisedWildcard_ = reg.isRandomisedWildcard;
            if (reg.isRandomisedWildcard && !strictPe32WildcardClamp) {
                // Native fix for 0x0058f690: "-1" means randomise battle CD tracks
                // rather than clamping to track 0. Collect sorted unique positive
                // tracks declared across battle regions (falling back to 3..12).
                std::vector<std::int32_t> pool;
                for (const auto& [otherKey, otherReg] : parsed.battleTracks) {
                    (void)otherKey;
                    for (std::int32_t t : otherReg.rawTracks) {
                        if (t > 0 && t < kPe32MaxTracksPlusOne)
                            pool.push_back(t);
                    }
                }
                std::sort(pool.begin(), pool.end());
                pool.erase(std::unique(pool.begin(), pool.end()), pool.end());
                if (pool.empty()) {
                    for (std::int32_t t = 3; t < kPe32MaxTracksPlusOne - 1; ++t)
                        pool.push_back(t);
                }
                if (pool.size() > static_cast<std::size_t>(kPe32MaxTracksPlusOne))
                    pool.resize(static_cast<std::size_t>(kPe32MaxTracksPlusOne));
                tracks_ = std::move(pool);
            } else {
                tracks_ = reg.clampedTracks;
            }
            return true;
        }
    }
    return false;
}

std::int32_t Pe32MusicTracks::nextTrack() noexcept {
    if (cursor_ >= tracks_.size())
        return -1;
    return tracks_[cursor_++];
}

// ---------------------------------------------------------------------------
// 3. Game-State Music Dispatch Helpers
// ---------------------------------------------------------------------------

std::string pe32SelectBattleMusicRegionKey(std::string_view regionOverride,
                                           std::string_view mapPath) {
    if (regionOverride == "Multiplayer") {
        const std::size_t backslash = mapPath.find('\\');
        if (backslash != std::string_view::npos)
            return std::string(mapPath.substr(0u, backslash));
        return std::string(mapPath);
    }
    return std::string(regionOverride);
}

// ---------------------------------------------------------------------------
// 4. Redbook CD Audio Volume, Fade, TMSF Params, Shuffle & Playlist Engine
// ---------------------------------------------------------------------------

Pe32CdVolumeResult pe32CdVolumeToMixerRaw(std::int32_t level) noexcept {
    if (level <= 0)
        return {0u, false};
    const std::int32_t clamped = std::min(level, kPe32CdVolumeMaxLevel);
    return {static_cast<std::uint16_t>(clamped * static_cast<std::int32_t>(kPe32CdVolumeMixerStep)),
            true};
}

std::int32_t pe32MixerRawToCdVolume(std::uint32_t rawVol) noexcept {
    const std::uint64_t prod = static_cast<std::uint64_t>(rawVol) * kPe32CdVolumeReciprocal;
    return static_cast<std::int32_t>(prod >> 43u);
}

std::int32_t pe32CdFadeStepDelayMs(std::int32_t initialLevel) noexcept {
    if (initialLevel <= 0)
        return 0;
    return (kPe32CdFadeMsNumerator / initialLevel) / 2;
}

std::int32_t pe32CdTotalFadeMs(std::int32_t initialLevel) noexcept {
    if (initialLevel <= 0)
        return 0;
    return initialLevel * pe32CdFadeStepDelayMs(initialLevel);
}

Pe32MciPlayParams pe32CdPlaySingleTrackParams(std::uint32_t track,
                                              std::uint32_t numTracks) noexcept {
    const std::uint32_t dwFrom = track & 0xffu;
    if (track == numTracks)
        return {kPe32MciPlayFromNotify, dwFrom, 0u};
    return {kPe32MciPlayFromToNotify, dwFrom, (track + 1u) & 0xffu};
}

std::int32_t pe32CdPlaylistNextIndex(const std::vector<std::int32_t>& activeTracks,
                                     std::size_t currentIndex,
                                     bool loop) noexcept {
    const std::size_t count = activeTracks.size();
    if (currentIndex < count && currentIndex < kPe32CdPlaylistLastAdvanceIndex &&
        currentIndex + 1u < count && activeTracks[currentIndex + 1u] > 0) {
        return static_cast<std::int32_t>(currentIndex + 1u);
    }
    if (loop && count > 0u)
        return 0;
    return kPe32CdErrPlaylistEnd;
}

void pe32CdShuffle100Swaps(std::vector<std::int32_t>& tracks,
                           const std::function<std::uint32_t()>& nextRngWord) {
    const std::size_t count = tracks.size();
    if (count <= 1u || !nextRngWord)
        return;
    for (std::uint32_t s = 0u; s < kPe32CdShuffleSwapCount; ++s) {
        const std::size_t a =
            static_cast<std::size_t>((nextRngWord() & 0x7fffffffu) % static_cast<std::uint32_t>(count));
        const std::size_t b =
            static_cast<std::size_t>((nextRngWord() & 0x7fffffffu) % static_cast<std::uint32_t>(count));
        std::swap(tracks[a], tracks[b]);
    }
}

std::int32_t Pe32CdPlaylistEngine::addTrack(std::int32_t track) {
    if (staged_.size() >= kPe32CdPlaylistCapacity)
        return kPe32CdErrPlaylistFull;
    staged_.push_back(track);
    return 0;
}

void Pe32CdPlaylistEngine::clearTracks() noexcept {
    staged_.clear();
}

std::int32_t Pe32CdPlaylistEngine::playSequential(bool loop) {
    if (staged_.empty())
        return kPe32CdErrPlaylistEmpty;
    active_ = staged_;
    cursor_ = 0u;
    looping_ = loop;
    playing_ = true;
    paused_ = false;
    return 0;
}

std::int32_t Pe32CdPlaylistEngine::playRandom(bool loop,
                                              std::uint32_t discTrackCount,
                                              const std::function<std::uint32_t()>& nextRngWord) {
    if (staged_.empty()) {
        if (discTrackCount == 0u)
            return kPe32CdErrPlaylistEmpty;
        const std::uint32_t count =
            std::min<std::uint32_t>(discTrackCount, static_cast<std::uint32_t>(kPe32CdPlaylistCapacity));
        staged_.clear();
        staged_.reserve(count);
        for (std::uint32_t t = 1u; t <= count; ++t)
            staged_.push_back(static_cast<std::int32_t>(t));
        pe32CdShuffle100Swaps(staged_, nextRngWord);
    } else if (staged_.size() > 1u) {
        pe32CdShuffle100Swaps(staged_, nextRngWord);
    }
    return playSequential(loop);
}

std::int32_t Pe32CdPlaylistEngine::onNotify(std::uint32_t notifyCode) noexcept {
    if (notifyCode == kPe32MciNotifyFailure)
        return kPe32CdErrNotifyFailure;
    if (notifyCode != kPe32MciNotifySuccess)
        return 0;
    const std::int32_t nextIdx = pe32CdPlaylistNextIndex(active_, cursor_, looping_);
    if (nextIdx < 0) {
        playing_ = false;
        paused_ = false;
        return nextIdx;
    }
    cursor_ = static_cast<std::size_t>(nextIdx);
    playing_ = true;
    paused_ = false;
    return 0;
}

bool Pe32CdPlaylistEngine::togglePause() noexcept {
    if (!playing_)
        return false;
    paused_ = !paused_;
    return true;
}

void Pe32CdPlaylistEngine::stop(bool fadeOut) noexcept {
    if (!playing_) {
        lastFadeMs_ = 0;
        return;
    }
    const std::int32_t initLevel = getVolumeLevel();
    lastFadeMs_ = fadeOut ? pe32CdTotalFadeMs(initLevel) : 0;
    playing_ = false;
    paused_ = false;
    // Exact 0x00482010: fade-out restores initial volume after MCI_STOP.
}

Pe32CdVolumeResult Pe32CdPlaylistEngine::setVolume(std::int32_t level) noexcept {
    const Pe32CdVolumeResult res = pe32CdVolumeToMixerRaw(level);
    mixerRawVolume_ = res.mixerRaw;
    enabled_ = res.enabled;
    if (!enabled_)
        stop(false);
    return res;
}

std::int32_t Pe32CdPlaylistEngine::currentTrack() const noexcept {
    if (!playing_ || cursor_ >= active_.size())
        return 0;
    return active_[cursor_];
}

// ---------------------------------------------------------------------------
// 5. FMV .AVI Disc Verification Table & No-CD Bypass
// ---------------------------------------------------------------------------

const char* pe32FmvRelativePath(Pe32FmvFileId fileId) noexcept {
    switch (fileId) {
    case Pe32FmvFileId::Intro0: return "FMV/Intro0.avi";
    case Pe32FmvFileId::Intro1: return "FMV/Intro1.avi";
    case Pe32FmvFileId::Medieval: return "FMV/Medieval.avi";
    case Pe32FmvFileId::Greek: return "FMV/Greek.avi";
    }
    return "";
}

const char* pe32FmvOriginalBackslashPath(Pe32FmvFileId fileId) noexcept {
    switch (fileId) {
    case Pe32FmvFileId::Intro0: return "fmv\\intro0.avi";
    case Pe32FmvFileId::Intro1: return "fmv\\intro1.avi";
    case Pe32FmvFileId::Medieval: return "fmv\\Medieval.avi";
    case Pe32FmvFileId::Greek: return "fmv\\Greek.avi";
    }
    return "";
}

std::optional<std::uint32_t> pe32ExpectedFmvByteSize(Pe32FmvFileId fileId,
                                                     std::uint32_t languageId) noexcept {
    const std::size_t idx = static_cast<std::size_t>(fileId);
    if (idx >= kPe32FmvFileCount || languageId >= kPe32FmvLanguageCount)
        return std::nullopt;
    return kFmvExpectedSizes[idx][languageId];
}

std::optional<std::uint32_t> pe32ExpectedFmvByteSizeByName(std::string_view filename,
                                                           std::uint32_t languageId) noexcept {
    const std::string lower = toLowerAscii(trimAscii(filename));
    if (lower == "intro0.avi" || lower == "fmv/intro0.avi" || lower == "fmv\\intro0.avi")
        return pe32ExpectedFmvByteSize(Pe32FmvFileId::Intro0, languageId);
    if (lower == "intro1.avi" || lower == "fmv/intro1.avi" || lower == "fmv\\intro1.avi")
        return pe32ExpectedFmvByteSize(Pe32FmvFileId::Intro1, languageId);
    if (lower == "medieval.avi" || lower == "fmv/medieval.avi" || lower == "fmv\\medieval.avi")
        return pe32ExpectedFmvByteSize(Pe32FmvFileId::Medieval, languageId);
    if (lower == "greek.avi" || lower == "fmv/greek.avi" || lower == "fmv\\greek.avi")
        return pe32ExpectedFmvByteSize(Pe32FmvFileId::Greek, languageId);
    return std::nullopt;
}

bool pe32VerifyFmvDiscFile(Pe32FmvFileId fileId,
                           std::uint32_t languageId,
                           std::uint64_t actualBytes,
                           bool noCdBypass) noexcept {
    if (noCdBypass)
        return true;
    const auto expected = pe32ExpectedFmvByteSize(fileId, languageId);
    return expected.has_value() && actualBytes == static_cast<std::uint64_t>(*expected);
}

} // namespace mnm::audio
