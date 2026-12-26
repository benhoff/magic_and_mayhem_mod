#include "realm_music_controller.hpp"
#include "../assets/asset_file.hpp"
#include <algorithm>
#include <cctype>
#include <stdexcept>

namespace mnm::audio {
namespace {

constexpr std::int64_t kMaxMusicCfgBytes = 64 * 1024;
constexpr std::size_t kMaxTracksPerRegion = 13;

std::string trim(std::string_view sv) {
    std::size_t a = 0;
    while (a < sv.size() && std::isspace(static_cast<unsigned char>(sv[a])))
        ++a;
    std::size_t b = sv.size();
    while (b > a && std::isspace(static_cast<unsigned char>(sv[b - 1])))
        --b;
    return std::string(sv.substr(a, b - a));
}

std::string toLowerAscii(std::string_view sv) {
    std::string out(sv.size(), '\0');
    for (std::size_t i = 0; i < sv.size(); ++i)
        out[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(sv[i])));
    return out;
}

std::optional<std::int32_t> parseSignedInt(std::string_view sv) {
    const std::string s = trim(sv);
    if (s.empty())
        return std::nullopt;
    std::size_t i = 0;
    bool neg = false;
    if (s[i] == '-') {
        neg = true;
        ++i;
    } else if (s[i] == '+') {
        ++i;
    }
    if (i >= s.size())
        return std::nullopt;
    std::int64_t acc = 0;
    for (; i < s.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(s[i])))
            return std::nullopt;
        acc = acc * 10 + (s[i] - '0');
        if (acc > 1000000LL)
            return std::nullopt;
    }
    return static_cast<std::int32_t>(neg ? -acc : acc);
}

std::uint32_t parseAudioTrackNumber(std::string_view sv, const char* context) {
    const auto parsed = parseSignedInt(sv);
    if (!parsed || *parsed < 2 || *parsed > 99)
        throw std::runtime_error(std::string("Invalid CD audio track number in ") + context);
    return static_cast<std::uint32_t>(*parsed);
}

class MusicServiceTransport final : public RealmMusicTransport {
public:
    explicit MusicServiceTransport(MusicService& service) : service_(service) {
        service_.changed = [this](const MusicSnapshot& snap) {
            if (snap.phase == MusicPhase::completed && onCompleted)
                onCompleted();
        };
    }

    ~MusicServiceTransport() override {
        service_.changed = {};
    }

    bool playTrack(std::uint32_t track, bool loop) override {
        return service_.play(track, loop, 0);
    }

    void stop() override {
        service_.stop();
    }

    bool pause() override {
        return service_.pause();
    }

    bool resume() override {
        return service_.resume();
    }

    void setVolume(std::uint16_t level) override {
        service_.volume(level);
    }

    std::vector<std::uint32_t> availableTracks() const override {
        std::vector<std::uint32_t> out;
        const MusicCatalog* cat = service_.catalog();
        if (!cat)
            return out;
        for (const auto& t : cat->tracks()) {
            if (t.number >= 2 && !t.file.empty())
                out.push_back(t.number);
        }
        return out;
    }

private:
    MusicService& service_;
};

} // namespace

std::optional<MusicRealm> parseMusicRealm(std::string_view label) {
    const std::string lower = toLowerAscii(trim(label));
    if (lower.empty())
        return std::nullopt;
    if (lower == "celtic" || lower.find("celtic") != std::string::npos ||
        lower.rfind("cfsec", 0) == 0 || lower.rfind("cpsec", 0) == 0 ||
        lower.rfind("cssec", 0) == 0 || lower.rfind("ctsec", 0) == 0 ||
        lower.rfind("cvsec", 0) == 0) {
        return MusicRealm::celtic;
    }
    if (lower == "greek" || lower.find("greek") != std::string::npos ||
        lower.rfind("gdsec", 0) == 0 || lower.rfind("gfsec", 0) == 0 ||
        lower.rfind("glsec", 0) == 0 || lower.rfind("gmsec", 0) == 0 ||
        lower.rfind("gpsec", 0) == 0 || lower.rfind("gssec", 0) == 0 ||
        lower.rfind("gvsec", 0) == 0) {
        return MusicRealm::greek;
    }
    if (lower == "medieval" || lower.find("medieval") != std::string::npos ||
        lower.rfind("mcsec", 0) == 0 || lower.rfind("mdsec", 0) == 0 ||
        lower.rfind("mfsec", 0) == 0 || lower.rfind("mmsec", 0) == 0 ||
        lower.rfind("mpsec", 0) == 0 || lower.rfind("mssec", 0) == 0 ||
        lower.rfind("mvsec", 0) == 0) {
        return MusicRealm::medieval;
    }
    if (lower == "law" || lower.find("law") != std::string::npos)
        return MusicRealm::law;
    if (lower == "chaos" || lower.find("chaos") != std::string::npos)
        return MusicRealm::chaos;
    return std::nullopt;
}

const char* musicRealmName(MusicRealm realm) {
    switch (realm) {
    case MusicRealm::celtic: return "Celtic";
    case MusicRealm::greek: return "Greek";
    case MusicRealm::medieval: return "Medieval";
    case MusicRealm::law: return "Law";
    case MusicRealm::chaos: return "Chaos";
    }
    return "Celtic";
}

MusicConfig MusicConfig::parse(std::string_view text) {
    MusicConfig cfg;
    bool seenGeneral = false;
    bool seenBattleTracks = false;
    bool seenMain = false;
    bool seenRealm = false;
    bool seenBattleEnd = false;

    std::string section;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        const std::size_t nl = text.find('\n', pos);
        const std::size_t end = (nl == std::string_view::npos) ? text.size() : nl;
        std::string_view rawLine = text.substr(pos, end - pos);
        pos = (nl == std::string_view::npos) ? text.size() + 1 : nl + 1;

        const std::size_t semi = rawLine.find(';');
        if (semi != std::string_view::npos)
            rawLine = rawLine.substr(0, semi);
        const std::string line = trim(rawLine);
        if (line.empty())
            continue;
        if (line.front() == '[' && line.back() == ']') {
            section = toLowerAscii(trim(std::string_view(line).substr(1, line.size() - 2)));
            if (section == "general")
                seenGeneral = true;
            else if (section == "battle_tracks")
                seenBattleTracks = true;
            continue;
        }
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos)
            throw std::runtime_error("Malformed line in CFG/music.cfg");
        const std::string key = toLowerAscii(trim(std::string_view(line).substr(0, eq)));
        const std::string val = trim(std::string_view(line).substr(eq + 1));
        if (key.empty() || val.empty())
            throw std::runtime_error("Empty key or value in CFG/music.cfg");

        if (section == "general") {
            if (key == "maintrack") {
                cfg.mainTrack = parseAudioTrackNumber(val, "mainTrack");
                seenMain = true;
            } else if (key == "realmtrack") {
                cfg.realmTrack = parseAudioTrackNumber(val, "realmTrack");
                seenRealm = true;
            } else if (key == "battleendtrack") {
                cfg.battleEndTrack = parseAudioTrackNumber(val, "battleEndTrack");
                seenBattleEnd = true;
            }
        } else if (section == "battle_tracks") {
            const auto realm = parseMusicRealm(key);
            if (!realm)
                continue;
            RealmTrackRule rule;
            if (auto single = parseSignedInt(val); single && *single == -1) {
                rule.randomizeAll = true;
            } else {
                std::size_t p = 0;
                while (p <= val.size()) {
                    const std::size_t comma = val.find(',', p);
                    std::string_view tok =
                        std::string_view(val).substr(p, comma == std::string::npos ? comma : comma - p);
                    if (const std::size_t tokEq = tok.find('='); tokEq != std::string_view::npos)
                        tok = tok.substr(0u, tokEq);
                    rule.tracks.push_back(parseAudioTrackNumber(tok, "BATTLE_TRACKS"));
                    if (rule.tracks.size() > kMaxTracksPerRegion)
                        throw std::runtime_error("Too many tracks in BATTLE_TRACKS region");
                    if (comma == std::string::npos)
                        break;
                    p = comma + 1;
                }
                if (rule.tracks.empty())
                    throw std::runtime_error("Empty track list in BATTLE_TRACKS");
            }
            cfg.battleTracks[*realm] = std::move(rule);
        }
    }

    if (!seenGeneral || !seenBattleTracks || !seenMain || !seenRealm || !seenBattleEnd ||
        cfg.battleTracks.empty()) {
        throw std::runtime_error("Incomplete CFG/music.cfg");
    }
    return cfg;
}

MusicConfig MusicConfig::load(const std::filesystem::path& assetsRoot) {
    auto created = mnm::assets::AssetStore::create(assetsRoot);
    if (const auto* err = std::get_if<mnm::assets::Error>(&created))
        throw std::runtime_error("Invalid music config root: " + err->detail);
    const auto store = std::get<mnm::assets::AssetStore>(std::move(created));

    auto opened = store.open("CFG/music.cfg");
    if (const auto* err = std::get_if<mnm::assets::Error>(&opened))
        throw std::runtime_error("Cannot open CFG/music.cfg: " + err->detail);
    auto& file = *std::get<std::unique_ptr<mnm::assets::AssetFile>>(opened);

    auto bytesRes = mnm::assets::readWhole(file, kMaxMusicCfgBytes);
    if (const auto* err = std::get_if<mnm::assets::Error>(&bytesRes))
        throw std::runtime_error("Cannot read CFG/music.cfg: " + err->detail);
    const auto& bytes = std::get<std::vector<std::uint8_t>>(bytesRes);
    return MusicConfig::parse(
        std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
}

const RealmTrackRule* MusicConfig::ruleFor(MusicRealm realm) const {
    const auto it = battleTracks.find(realm);
    return (it != battleTracks.end()) ? &it->second : nullptr;
}

std::unique_ptr<RealmMusicTransport> makeMusicServiceTransport(MusicService& service) {
    return std::make_unique<MusicServiceTransport>(service);
}

RealmMusicController::RealmMusicController(MusicConfig config,
                                           std::unique_ptr<RealmMusicTransport> transport,
                                           std::uint32_t shuffleSeed)
    : config_(std::move(config)),
      transport_(std::move(transport)),
      rngState_(shuffleSeed ? shuffleSeed : 1u) {
    if (!transport_)
        throw std::invalid_argument("RealmMusicController requires a transport");
    transport_->onCompleted = [this]() { onTrackCompleted(); };
    applyEffectiveVolume();
}

RealmMusicController::~RealmMusicController() {
    if (transport_) {
        transport_->onCompleted = {};
        transport_->stop();
    }
}

std::uint32_t RealmMusicController::nextRng() {
    // Deterministic xorshift32 for reproducible battle track shuffling.
    std::uint32_t x = rngState_;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rngState_ = x ? x : 1u;
    return rngState_;
}

void RealmMusicController::applyEffectiveVolume() {
    std::uint16_t level = state_.muted ? 0u : state_.masterVolume;
    if (state_.ducked && level > 0) {
        level = static_cast<std::uint16_t>(
            (std::uint64_t(level) * state_.duckPermille) / 1000u);
    }
    if (state_.fadingOut && fadeDurationMs_ > 0) {
        const std::uint32_t rem =
            (fadeElapsedMs_ >= fadeDurationMs_) ? 0u : (fadeDurationMs_ - fadeElapsedMs_);
        level = static_cast<std::uint16_t>((std::uint64_t(fadeStartVolume_) * rem) / fadeDurationMs_);
    } else if (state_.fadingIn && fadeDurationMs_ > 0) {
        const std::uint32_t clamped = std::min(fadeElapsedMs_, fadeDurationMs_);
        level = static_cast<std::uint16_t>((std::uint64_t(level) * clamped) / fadeDurationMs_);
    }
    state_.effectiveVolume = level;
    transport_->setVolume(level);
}

void RealmMusicController::shufflePlaylist(std::vector<std::uint32_t>& tracks,
                                           std::uint32_t avoidFirst) {
    if (tracks.size() <= 1)
        return;
    for (std::size_t i = tracks.size() - 1; i > 0; --i) {
        const std::size_t j = nextRng() % (i + 1);
        std::swap(tracks[i], tracks[j]);
    }
    if (avoidFirst != 0 && tracks.front() == avoidFirst) {
        for (std::size_t i = 1; i < tracks.size(); ++i) {
            if (tracks[i] != avoidFirst) {
                std::swap(tracks[0], tracks[i]);
                break;
            }
        }
    }
}

std::vector<std::uint32_t> RealmMusicController::buildBattlePlaylist(MusicRealm realm) {
    const auto available = transport_->availableTracks();
    auto isAvailable = [&available](std::uint32_t t) {
        return std::find(available.begin(), available.end(), t) != available.end();
    };

    std::vector<std::uint32_t> tracks;
    const RealmTrackRule* rule = config_.ruleFor(realm);
    if (rule && !rule->randomizeAll) {
        for (std::uint32_t t : rule->tracks) {
            if (isAvailable(t) &&
                std::find(tracks.begin(), tracks.end(), t) == tracks.end()) {
                tracks.push_back(t);
            }
        }
    } else {
        // Wildcard (-1) for Law/Chaos or missing rule: use all playable CD audio tracks.
        tracks = available;
    }

    if (tracks.empty())
        tracks = available;
    const std::uint32_t avoid = state_.currentTrack ? state_.currentTrack : state_.lastTrack;
    const bool freshRealmEntry =
        rule && !rule->randomizeAll && tracks.size() > 1 &&
        (state_.context != MusicContext::battle || state_.realm != realm) &&
        tracks.front() != avoid;
    if (freshRealmEntry) {
        // Start each realm battle with its primary signature theme from CFG/music.cfg
        // (e.g. Track 3 for Celtic, Track 5 for Greek, Track 7 for Medieval) and shuffle
        // the remaining rotation tracks behind it.
        std::vector<std::uint32_t> tail(tracks.begin() + 1, tracks.end());
        shufflePlaylist(tail, 0u);
        std::copy(tail.begin(), tail.end(), tracks.begin() + 1);
    } else {
        shufflePlaylist(tracks, avoid);
    }
    return tracks;
}

bool RealmMusicController::requestTransition(MusicContext targetContext,
                                             MusicRealm targetRealm,
                                             std::uint32_t fadeMs) {
    // Exact PE32 single-track deduplication guard (0x0046b24b, 0x0055229b, 0x0047482b):
    // if already playing the target single-track context on the same track, keep playing.
    if (!state_.fadingOut && state_.context == targetContext && state_.currentTrack != 0) {
        std::uint32_t expectedTrack = 0;
        if (targetContext == MusicContext::mainMenu)
            expectedTrack = config_.mainTrack;
        else if (targetContext == MusicContext::realmMap)
            expectedTrack = config_.realmTrack;
        else if (targetContext == MusicContext::victory || targetContext == MusicContext::defeat)
            expectedTrack = config_.battleEndTrack;
        if (expectedTrack != 0 &&
            !pe32ShouldRestartSingleTrack(static_cast<std::int32_t>(state_.currentTrack),
                                          static_cast<std::int32_t>(expectedTrack))) {
            return true;
        }
    }
    if (fadeMs > 0 && state_.context != MusicContext::stopped && state_.currentTrack != 0) {
        pending_ = PendingTransition{targetContext, targetRealm, fadeMs};
        state_.fadingOut = true;
        state_.fadingIn = false;
        fadeDurationMs_ = fadeMs;
        fadeElapsedMs_ = 0;
        fadeStartVolume_ = state_.effectiveVolume;
        return true;
    }
    pending_.reset();
    return commitTransition(targetContext, targetRealm, 0);
}

bool RealmMusicController::commitTransition(MusicContext targetContext,
                                            MusicRealm targetRealm,
                                            std::uint32_t fadeInMs) {
    if (targetContext == MusicContext::stopped) {
        transport_->stop();
        if (state_.currentTrack != 0)
            state_.lastTrack = state_.currentTrack;
        state_.context = MusicContext::stopped;
        state_.currentTrack = 0;
        state_.looping = false;
        state_.paused = false;
        state_.stingCompleted = false;
        state_.fadingOut = false;
        state_.fadingIn = false;
        state_.playlist.clear();
        state_.playlistIndex = 0;
        fadeDurationMs_ = 0;
        fadeElapsedMs_ = 0;
        ++state_.transitions;
        applyEffectiveVolume();
        return true;
    }

    std::vector<std::uint32_t> playlist;
    bool loop = false;
    switch (targetContext) {
    case MusicContext::mainMenu:
        playlist = {config_.mainTrack};
        loop = true;
        break;
    case MusicContext::realmMap:
        playlist = {config_.realmTrack};
        loop = true;
        break;
    case MusicContext::battle:
        playlist = buildBattlePlaylist(targetRealm);
        // Single-track playlists loop directly; multi-track playlists advance on completion.
        loop = (playlist.size() == 1);
        break;
    case MusicContext::victory:
    case MusicContext::defeat:
        playlist = {config_.battleEndTrack};
        loop = false;
        break;
    case MusicContext::stopped:
        break;
    }

    if (playlist.empty())
        return false;

    const std::uint32_t firstTrack = playlist.front();
    const bool prevFadingOut = state_.fadingOut;
    const bool prevFadingIn = state_.fadingIn;
    const std::uint32_t prevFadeDurationMs = fadeDurationMs_;
    const std::uint32_t prevFadeElapsedMs = fadeElapsedMs_;

    state_.fadingOut = false;
    if (fadeInMs > 0 && !state_.muted) {
        state_.fadingIn = true;
        fadeDurationMs_ = fadeInMs;
        fadeElapsedMs_ = 0;
    } else {
        state_.fadingIn = false;
        fadeDurationMs_ = 0;
        fadeElapsedMs_ = 0;
    }
    applyEffectiveVolume();

    if (!transport_->playTrack(firstTrack, loop)) {
        state_.fadingOut = prevFadingOut;
        state_.fadingIn = prevFadingIn;
        fadeDurationMs_ = prevFadeDurationMs;
        fadeElapsedMs_ = prevFadeElapsedMs;
        applyEffectiveVolume();
        return false;
    }

    if (state_.currentTrack != 0)
        state_.lastTrack = state_.currentTrack;
    state_.context = targetContext;
    state_.realm = targetRealm;
    state_.playlist = std::move(playlist);
    state_.playlistIndex = 0;
    state_.currentTrack = firstTrack;
    state_.looping = loop;
    state_.paused = false;
    state_.stingCompleted = false;
    ++state_.transitions;
    ++state_.trackChanges;
    return true;
}

bool RealmMusicController::enterMainMenu(std::uint32_t fadeMs) {
    return requestTransition(MusicContext::mainMenu, state_.realm, fadeMs);
}

bool RealmMusicController::enterRealmMap(std::uint32_t fadeMs) {
    return requestTransition(MusicContext::realmMap, state_.realm, fadeMs);
}

bool RealmMusicController::enterBattle(MusicRealm realm, std::uint32_t fadeMs) {
    return requestTransition(MusicContext::battle, realm, fadeMs);
}

bool RealmMusicController::enterBattleForLabel(std::string_view realmOrSection,
                                               std::uint32_t fadeMs) {
    const auto realm = parseMusicRealm(realmOrSection);
    if (!realm)
        return false;
    return enterBattle(*realm, fadeMs);
}

bool RealmMusicController::enterBattleForWorld(std::string_view regionOverride,
                                               std::string_view mapPath,
                                               std::uint32_t fadeMs) {
    const std::string key = pe32SelectBattleMusicRegionKey(regionOverride, mapPath);
    return enterBattleForLabel(key, fadeMs);
}

bool RealmMusicController::enterVictory(std::uint32_t fadeMs) {
    return requestTransition(MusicContext::victory, state_.realm, fadeMs);
}

bool RealmMusicController::enterDefeat(std::uint32_t fadeMs) {
    return requestTransition(MusicContext::defeat, state_.realm, fadeMs);
}

void RealmMusicController::stop(std::uint32_t fadeMs) {
    requestTransition(MusicContext::stopped, state_.realm, fadeMs);
}

bool RealmMusicController::pause() {
    if (state_.context == MusicContext::stopped || state_.paused)
        return false;
    if (!transport_->pause())
        return false;
    state_.paused = true;
    return true;
}

bool RealmMusicController::resume() {
    if (state_.context == MusicContext::stopped || !state_.paused)
        return false;
    if (!transport_->resume())
        return false;
    state_.paused = false;
    return true;
}

bool RealmMusicController::nextTrack() {
    if (state_.context != MusicContext::battle || state_.playlist.empty())
        return false;
    const std::uint32_t finished = state_.currentTrack;
    ++state_.playlistIndex;
    if (state_.playlistIndex >= state_.playlist.size()) {
        shufflePlaylist(state_.playlist, finished);
        state_.playlistIndex = 0;
    }
    const std::uint32_t next = state_.playlist[state_.playlistIndex];
    const bool loop = (state_.playlist.size() == 1);
    if (!transport_->playTrack(next, loop))
        return false;
    state_.lastTrack = finished;
    state_.currentTrack = next;
    state_.looping = loop;
    state_.paused = false;
    ++state_.trackChanges;
    return true;
}

void RealmMusicController::onTrackCompleted() {
    if (state_.context == MusicContext::battle) {
        nextTrack();
        return;
    }
    if (state_.context == MusicContext::victory || state_.context == MusicContext::defeat) {
        const MusicContext finishedContext = state_.context;
        state_.stingCompleted = true;
        if (state_.currentTrack != 0)
            state_.lastTrack = state_.currentTrack;
        state_.currentTrack = 0;
        if (onStingFinished)
            onStingFinished(finishedContext);
    }
}

void RealmMusicController::setMasterVolume(std::uint16_t level) {
    state_.masterVolume = level;
    applyEffectiveVolume();
}

void RealmMusicController::setMasterVolumePercent(unsigned percent) {
    const unsigned clamped = std::min(percent, 100u);
    state_.masterVolume = static_cast<std::uint16_t>((std::uint64_t(clamped) * 65535u) / 100u);
    applyEffectiveVolume();
}

void RealmMusicController::setPe32VolumeLevel(std::int32_t level) {
    const Pe32CdVolumeResult scaled = pe32CdVolumeToMixerRaw(level);
    state_.masterVolume = scaled.mixerRaw;
    if (!scaled.enabled) {
        stop(0);
        return;
    }
    applyEffectiveVolume();
}

std::int32_t RealmMusicController::pe32VolumeLevel() const {
    return pe32MixerRawToCdVolume(state_.masterVolume);
}

std::uint32_t RealmMusicController::pe32FadeDurationMs() const {
    return static_cast<std::uint32_t>(std::max<std::int32_t>(0, pe32CdTotalFadeMs(pe32VolumeLevel())));
}

void RealmMusicController::setMuted(bool muted) {
    state_.muted = muted;
    applyEffectiveVolume();
}

void RealmMusicController::setDucked(bool ducked, std::uint16_t duckPermille) {
    state_.ducked = ducked;
    state_.duckPermille = ducked ? std::min<std::uint16_t>(duckPermille, 1000u) : 1000u;
    applyEffectiveVolume();
}

void RealmMusicController::advanceFade(std::uint32_t elapsedMs) {
    if (elapsedMs == 0 || (!state_.fadingOut && !state_.fadingIn))
        return;
    fadeElapsedMs_ = std::min<std::uint32_t>(fadeDurationMs_, fadeElapsedMs_ + elapsedMs);
    if (state_.fadingOut) {
        applyEffectiveVolume();
        if (fadeElapsedMs_ >= fadeDurationMs_) {
            state_.fadingOut = false;
            if (pending_) {
                const auto next = *pending_;
                pending_.reset();
                commitTransition(next.context, next.realm, next.fadeInMs);
            }
        }
    } else if (state_.fadingIn) {
        applyEffectiveVolume();
        if (fadeElapsedMs_ >= fadeDurationMs_)
            state_.fadingIn = false;
    }
}

} // namespace mnm::audio
