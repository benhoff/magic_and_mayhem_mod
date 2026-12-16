#pragma once

#include "music_service.hpp"
#include "pe32_music_cd_fmv.hpp"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mnm::audio {

enum class MusicRealm {
    celtic,
    greek,
    medieval,
    law,
    chaos,
};

enum class MusicContext {
    stopped,
    mainMenu,
    realmMap,
    battle,
    victory,
    defeat,
};

std::optional<MusicRealm> parseMusicRealm(std::string_view label);
const char* musicRealmName(MusicRealm realm);

struct RealmTrackRule {
    bool randomizeAll = false; // True when CFG/music.cfg specifies -1.
    std::vector<std::uint32_t> tracks;
};

// Parsed representation of installed CFG/music.cfg.
struct MusicConfig {
    std::uint32_t mainTrack = 2;
    std::uint32_t realmTrack = 4;
    std::uint32_t battleEndTrack = 13;
    std::map<MusicRealm, RealmTrackRule> battleTracks;

    static MusicConfig parse(std::string_view text);
    static MusicConfig load(const std::filesystem::path& assetsRoot);

    const RealmTrackRule* ruleFor(MusicRealm realm) const;
};

// Abstract playback transport so RealmMusicController can drive either the real
// MusicService (prepared CD WAV tracks) or a deterministic headless fake in tests.
class RealmMusicTransport {
public:
    virtual ~RealmMusicTransport() = default;
    virtual bool playTrack(std::uint32_t track, bool loop) = 0;
    virtual void stop() = 0;
    virtual bool pause() = 0;
    virtual bool resume() = 0;
    virtual void setVolume(std::uint16_t level) = 0;
    virtual std::vector<std::uint32_t> availableTracks() const = 0;
    std::function<void()> onCompleted;
};

// Binds a live mnm::audio::MusicService (initialized with a MusicCatalog) to RealmMusicTransport.
std::unique_ptr<RealmMusicTransport> makeMusicServiceTransport(MusicService& service);

struct RealmMusicState {
    MusicContext context = MusicContext::stopped;
    MusicRealm realm = MusicRealm::celtic;
    std::uint32_t currentTrack = 0;
    std::uint32_t lastTrack = 0;
    bool looping = false;
    bool paused = false;
    bool muted = false;
    bool ducked = false;
    std::uint16_t duckPermille = 1000;
    bool stingCompleted = false;
    bool fadingOut = false;
    bool fadingIn = false;
    std::uint16_t masterVolume = 65535;
    std::uint16_t effectiveVolume = 65535;
    std::size_t playlistIndex = 0;
    std::vector<std::uint32_t> playlist;
    std::uint64_t transitions = 0;
    std::uint64_t trackChanges = 0;
};

// Headless realm/state music controller reading CFG/music.cfg rules and driving
// prepared CD audio tracks (or a pluggable transport) without Wine or MCI.
class RealmMusicController final {
public:
    RealmMusicController(MusicConfig config,
                         std::unique_ptr<RealmMusicTransport> transport,
                         std::uint32_t shuffleSeed = 17);
    ~RealmMusicController();

    bool enterMainMenu(std::uint32_t fadeMs = 0);
    bool enterRealmMap(std::uint32_t fadeMs = 0);
    bool enterBattle(MusicRealm realm, std::uint32_t fadeMs = 0);
    bool enterBattleForLabel(std::string_view realmOrSection, std::uint32_t fadeMs = 0);
    // Exact 0x0046a374..0x0046a3f9 World start region selector (handles "Multiplayer" + mapPath).
    bool enterBattleForWorld(std::string_view regionOverride,
                             std::string_view mapPath,
                             std::uint32_t fadeMs = 0);
    bool enterVictory(std::uint32_t fadeMs = 0);
    bool enterDefeat(std::uint32_t fadeMs = 0);
    void stop(std::uint32_t fadeMs = 0);

    bool pause();
    bool resume();
    bool nextTrack();
    void onTrackCompleted();

    void setMasterVolume(std::uint16_t level);
    void setMasterVolumePercent(unsigned percent);
    // Exact 0x00482190 / 0x004818b0 16-level (0..15 <-> 0..65535) PE32 CD audio volume API.
    // level <= 0 clamps to 0 and stops active playback (matching CDAudio::SetVolume).
    void setPe32VolumeLevel(std::int32_t level);
    std::int32_t pe32VolumeLevel() const;
    // Exact 0x00482111 total fade-out duration for current 0..15 volume (~495 ms at level 15).
    std::uint32_t pe32FadeDurationMs() const;
    void setMuted(bool muted);
    void setDucked(bool ducked, std::uint16_t duckPermille = 400);
    void advanceFade(std::uint32_t elapsedMs);

    const MusicConfig& config() const { return config_; }
    RealmMusicState state() const { return state_; }

    std::function<void(MusicContext)> onStingFinished;

private:
    struct PendingTransition {
        MusicContext context = MusicContext::stopped;
        MusicRealm realm = MusicRealm::celtic;
        std::uint32_t fadeInMs = 0;
    };

    bool requestTransition(MusicContext targetContext, MusicRealm targetRealm, std::uint32_t fadeMs);
    bool commitTransition(MusicContext targetContext, MusicRealm targetRealm, std::uint32_t fadeInMs);
    std::vector<std::uint32_t> buildBattlePlaylist(MusicRealm realm);
    void shufflePlaylist(std::vector<std::uint32_t>& tracks, std::uint32_t avoidFirst);
    std::uint32_t nextRng();
    void applyEffectiveVolume();

    MusicConfig config_;
    std::unique_ptr<RealmMusicTransport> transport_;
    std::uint32_t rngState_ = 17;
    RealmMusicState state_;
    std::optional<PendingTransition> pending_;
    std::uint32_t fadeDurationMs_ = 0;
    std::uint32_t fadeElapsedMs_ = 0;
    std::uint16_t fadeStartVolume_ = 65535;
};

} // namespace mnm::audio
