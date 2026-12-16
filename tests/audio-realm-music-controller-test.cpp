#include "realm_music_controller.hpp"
#include <QCoreApplication>
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void require(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error("FAILED: " + message);
}

class FakeRealmTransport final : public mnm::audio::RealmMusicTransport {
public:
    explicit FakeRealmTransport(std::vector<std::uint32_t> tracks)
        : tracks_(std::move(tracks)) {}

    bool playTrack(std::uint32_t track, bool loop) override {
        if (std::find(tracks_.begin(), tracks_.end(), track) == tracks_.end())
            return false;
        currentTrack = track;
        currentLoop = loop;
        playing = true;
        paused = false;
        playedHistory.push_back({track, loop});
        return true;
    }

    void stop() override {
        playing = false;
        paused = false;
        currentTrack = 0;
        ++stopCalls;
    }

    bool pause() override {
        if (!playing || paused)
            return false;
        paused = true;
        return true;
    }

    bool resume() override {
        if (!playing || !paused)
            return false;
        paused = false;
        return true;
    }

    void setVolume(std::uint16_t level) override {
        volume = level;
        volumeHistory.push_back(level);
    }

    std::vector<std::uint32_t> availableTracks() const override {
        return tracks_;
    }

    void triggerComplete() {
        playing = false;
        if (onCompleted)
            onCompleted();
    }

    std::vector<std::uint32_t> tracks_;
    std::uint32_t currentTrack = 0;
    bool currentLoop = false;
    bool playing = false;
    bool paused = false;
    std::uint16_t volume = 65535;
    std::uint32_t stopCalls = 0;
    std::vector<std::pair<std::uint32_t, bool>> playedHistory;
    std::vector<std::uint16_t> volumeHistory;
};

class FakeCdMusicOutput final : public mnm::audio::MusicOutput {
public:
    bool start(const QString& file, bool loop, qint64 offsetMs, bool paused, QString&) override {
        lastFile = file;
        lastLoop = loop;
        lastOffset = offsetMs;
        lastPaused = paused;
        ++starts;
        if (ready)
            ready();
        return true;
    }
    void stop() override { ++stops; }
    bool pause(bool p) override {
        lastPaused = p;
        return true;
    }
    bool seek(qint64 ms) override {
        lastOffset = ms;
        return true;
    }
    qint64 positionMs() const override { return lastOffset; }
    bool available() const override { return true; }
    void setVolume(std::uint16_t level) override { volume = level; }
    QJsonObject report() const override { return {}; }

    void fireComplete() {
        if (complete)
            complete();
    }

    QString lastFile;
    bool lastLoop = false;
    qint64 lastOffset = 0;
    bool lastPaused = false;
    std::uint16_t volume = 65535;
    std::uint32_t starts = 0;
    std::uint32_t stops = 0;
};

void testConfigParsingAndNegativeControls() {
    // Negative control: empty config
    bool threwEmpty = false;
    try {
        (void)mnm::audio::MusicConfig::parse("");
    } catch (const std::exception&) {
        threwEmpty = true;
    }
    require(threwEmpty, "Empty music.cfg must throw");

    // Negative control: invalid data track 1
    bool threwTrack1 = false;
    try {
        (void)mnm::audio::MusicConfig::parse(
            "[GENERAL]\nmainTrack=1\nrealmTrack=4\nbattleEndTrack=13\n[BATTLE_TRACKS]\nCeltic=3\n");
    } catch (const std::exception&) {
        threwTrack1 = true;
    }
    require(threwTrack1, "Data track 1 must be rejected");

    // Negative control: negative track other than -1
    bool threwNeg2 = false;
    try {
        (void)mnm::audio::MusicConfig::parse(
            "[GENERAL]\nmainTrack=2\nrealmTrack=4\nbattleEndTrack=13\n[BATTLE_TRACKS]\nCeltic=-2\n");
    } catch (const std::exception&) {
        threwNeg2 = true;
    }
    require(threwNeg2, "Track -2 must be rejected");

    // Negative control: > 13 tracks per region
    bool threwTooMany = false;
    try {
        (void)mnm::audio::MusicConfig::parse(
            "[GENERAL]\nmainTrack=2\nrealmTrack=4\nbattleEndTrack=13\n"
            "[BATTLE_TRACKS]\nCeltic=2,3,4,5,6,7,8,9,10,11,12,13,14,15\n");
    } catch (const std::exception&) {
        threwTooMany = true;
    }
    require(threwTooMany, ">13 tracks in region must be rejected");

    // Verify parseMusicRealm across realm names and map section labels
    require(mnm::audio::parseMusicRealm("Celtic") == mnm::audio::MusicRealm::celtic, "Celtic");
    require(mnm::audio::parseMusicRealm("Celtic/Plains") == mnm::audio::MusicRealm::celtic, "Celtic/Plains");
    require(mnm::audio::parseMusicRealm("CPsec01") == mnm::audio::MusicRealm::celtic, "CPsec01");
    require(mnm::audio::parseMusicRealm("CFsec01") == mnm::audio::MusicRealm::celtic, "CFsec01");
    require(mnm::audio::parseMusicRealm("Greek/Delphi") == mnm::audio::MusicRealm::greek, "Greek/Delphi");
    require(mnm::audio::parseMusicRealm("GPsec01") == mnm::audio::MusicRealm::greek, "GPsec01");
    require(mnm::audio::parseMusicRealm("Medieval/Camelot") == mnm::audio::MusicRealm::medieval, "Medieval/Camelot");
    require(mnm::audio::parseMusicRealm("MCsec00") == mnm::audio::MusicRealm::medieval, "MCsec00");
    require(mnm::audio::parseMusicRealm("Law") == mnm::audio::MusicRealm::law, "Law");
    require(mnm::audio::parseMusicRealm("Chaos") == mnm::audio::MusicRealm::chaos, "Chaos");
    require(!mnm::audio::parseMusicRealm("UnknownRealm").has_value(), "Unknown realm rejected");
}

void testControllerStateMachine(const mnm::audio::MusicConfig& cfg) {
    require(cfg.mainTrack == 2, "mainTrack=2");
    require(cfg.realmTrack == 4, "realmTrack=4");
    require(cfg.battleEndTrack == 13, "battleEndTrack=13");
    require(cfg.ruleFor(mnm::audio::MusicRealm::celtic) &&
                cfg.ruleFor(mnm::audio::MusicRealm::celtic)->tracks ==
                    std::vector<std::uint32_t>({3, 4, 9, 10}),
            "Celtic tracks");
    require(cfg.ruleFor(mnm::audio::MusicRealm::greek) &&
                cfg.ruleFor(mnm::audio::MusicRealm::greek)->tracks ==
                    std::vector<std::uint32_t>({5, 6, 9, 10, 11}),
            "Greek tracks");
    require(cfg.ruleFor(mnm::audio::MusicRealm::medieval) &&
                cfg.ruleFor(mnm::audio::MusicRealm::medieval)->tracks ==
                    std::vector<std::uint32_t>({7, 8, 9, 10, 11, 12}),
            "Medieval tracks");
    require(cfg.ruleFor(mnm::audio::MusicRealm::law) &&
                cfg.ruleFor(mnm::audio::MusicRealm::law)->randomizeAll,
            "Law wildcard -1");
    require(cfg.ruleFor(mnm::audio::MusicRealm::chaos) &&
                cfg.ruleFor(mnm::audio::MusicRealm::chaos)->randomizeAll,
            "Chaos wildcard -1");

    std::vector<std::uint32_t> cdTracks = {2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13};
    auto transport = std::make_unique<FakeRealmTransport>(cdTracks);
    auto* rawTransport = transport.get();

    mnm::audio::RealmMusicController ctrl(cfg, std::move(transport), 42u);
    require(ctrl.state().context == mnm::audio::MusicContext::stopped, "Initial stopped");

    // 1. Main menu -> looping track 2
    require(ctrl.enterMainMenu(), "enterMainMenu");
    require(ctrl.state().context == mnm::audio::MusicContext::mainMenu, "Context mainMenu");
    require(ctrl.state().currentTrack == 2 && ctrl.state().looping, "Main menu track 2 looping");

    // 2. Realm map -> looping track 4
    require(ctrl.enterRealmMap(), "enterRealmMap");
    require(ctrl.state().context == mnm::audio::MusicContext::realmMap, "Context realmMap");
    require(ctrl.state().currentTrack == 4 && ctrl.state().looping, "Realm map track 4 looping");

    // 3. Battle Celtic -> shuffled subset of {3, 4, 9, 10}, advancing without immediate repeat across wrap!
    require(ctrl.enterBattleForLabel("Celtic/Plains"), "enterBattle Celtic");
    const auto stCeltic = ctrl.state();
    require(stCeltic.context == mnm::audio::MusicContext::battle &&
                stCeltic.realm == mnm::audio::MusicRealm::celtic,
            "Battle Celtic state");
    require(stCeltic.playlist.size() == 4, "Celtic playlist size 4");
    const std::set<std::uint32_t> celticSet = {3, 4, 9, 10};
    std::set<std::uint32_t> heardCeltic;
    std::uint32_t prev = stCeltic.currentTrack;
    heardCeltic.insert(prev);
    for (int i = 0; i < 12; ++i) {
        rawTransport->triggerComplete();
        const std::uint32_t cur = ctrl.state().currentTrack;
        require(celticSet.count(cur) == 1, "Celtic track within region set");
        require(cur != prev, "Battle playlist must avoid immediate back-to-back repeat");
        heardCeltic.insert(cur);
        prev = cur;
    }
    require(heardCeltic == celticSet, "All 4 Celtic battle tracks played across shuffle cycles");

    // 4. Battle Greek -> fade transition from Celtic to Greek!
    require(ctrl.enterBattleForLabel("GPsec01", 400), "Fade transition to Greek");
    require(ctrl.state().fadingOut, "Fade-out active before commit");
    require(ctrl.state().realm == mnm::audio::MusicRealm::celtic, "Old realm still active during fade-out");
    ctrl.advanceFade(200);
    require(ctrl.state().fadingOut && ctrl.state().effectiveVolume > 0 &&
                ctrl.state().effectiveVolume < 65535,
            "Midpoint fade-out volume");
    ctrl.advanceFade(200);
    require(!ctrl.state().fadingOut && ctrl.state().fadingIn, "Switched to Greek and fading in");
    require(ctrl.state().realm == mnm::audio::MusicRealm::greek, "Greek realm active after fade-out");
    const std::set<std::uint32_t> greekSet = {5, 6, 9, 10, 11};
    require(greekSet.count(ctrl.state().currentTrack) == 1, "Greek track selected");
    ctrl.advanceFade(400);
    require(!ctrl.state().fadingIn && ctrl.state().effectiveVolume == 65535, "Fade-in reached full volume");

    // 5. Battle Medieval & Chaos (-1 wildcard -> all 12 CD audio tracks 2..13)
    require(ctrl.enterBattleForLabel("Medieval/Camelot"), "enterBattle Medieval");
    require(ctrl.state().playlist.size() == 6, "Medieval has 6 tracks");
    require(ctrl.enterBattle(mnm::audio::MusicRealm::chaos), "enterBattle Chaos (-1)");
    require(ctrl.state().playlist.size() == 12, "Chaos wildcard expands to all 12 CD tracks");

    // 6. Pause / resume / mute / volume percent / ducking
    require(ctrl.pause() && ctrl.state().paused, "Pause");
    require(ctrl.resume() && !ctrl.state().paused, "Resume");
    ctrl.setMasterVolume(40000);
    require(ctrl.state().effectiveVolume == 40000, "Master volume 40000");
    ctrl.setDucked(true, 400);
    require(ctrl.state().ducked && ctrl.state().duckPermille == 400 &&
                ctrl.state().effectiveVolume == 16000 && rawTransport->volume == 16000,
            "Ducking scales effective volume to 40% without mutating masterVolume");
    require(ctrl.state().masterVolume == 40000, "Ducking preserves masterVolume");
    ctrl.setMuted(true);
    require(ctrl.state().effectiveVolume == 0 && rawTransport->volume == 0, "Muted volume 0");
    ctrl.setMuted(false);
    require(ctrl.state().effectiveVolume == 16000 && rawTransport->volume == 16000,
            "Unmuting while ducked restores ducked volume");
    ctrl.setDucked(false);
    require(!ctrl.state().ducked && ctrl.state().effectiveVolume == 40000 &&
                rawTransport->volume == 40000,
            "Unducking restores full master volume");
    ctrl.setMasterVolumePercent(50);
    require(ctrl.state().masterVolume == 32767 && ctrl.state().effectiveVolume == 32767,
            "setMasterVolumePercent(50) maps cleanly");
    ctrl.setMasterVolumePercent(150);
    require(ctrl.state().masterVolume == 65535, "setMasterVolumePercent clamps >100");
    ctrl.setMasterVolume(40000);

    // 7. Victory & Defeat one-shot stings (track 13, non-looping) + callback
    std::vector<mnm::audio::MusicContext> finishedStings;
    ctrl.onStingFinished = [&finishedStings](mnm::audio::MusicContext ctx) {
        finishedStings.push_back(ctx);
    };
    require(ctrl.enterVictory(), "enterVictory");
    require(ctrl.state().currentTrack == 13 && !ctrl.state().looping, "Victory plays track 13 one-shot");
    rawTransport->triggerComplete();
    require(ctrl.state().stingCompleted && finishedStings.size() == 1 &&
                finishedStings.back() == mnm::audio::MusicContext::victory,
            "Victory sting completion callback");

    require(ctrl.enterDefeat(), "enterDefeat");
    require(ctrl.state().currentTrack == 13 && !ctrl.state().looping, "Defeat plays track 13 one-shot");
    rawTransport->triggerComplete();
    require(ctrl.state().stingCompleted && finishedStings.size() == 2 &&
                finishedStings.back() == mnm::audio::MusicContext::defeat,
            "Defeat sting completion callback");

    ctrl.stop();
    require(ctrl.state().context == mnm::audio::MusicContext::stopped &&
                ctrl.state().currentTrack == 0,
            "Stopped cleanly");

    // 8. PE32 scheduler wiring: single-track dedup, Multiplayer map-path selector, 0..15 volume & fade
    require(ctrl.enterMainMenu(), "PE32 re-enter mainMenu");
    const std::uint64_t changesAfterMain = ctrl.state().trackChanges;
    require(ctrl.enterMainMenu(), "PE32 redundant enterMainMenu deduplicates");
    require(ctrl.state().trackChanges == changesAfterMain,
            "PE32 deduplication avoids restarting mainMenu track 2");

    require(ctrl.enterBattleForWorld("Multiplayer", "Medieval\\MCsec00.map"),
            "PE32 Multiplayer backslash map-path selects Medieval");
    require(ctrl.state().context == mnm::audio::MusicContext::battle &&
                ctrl.state().realm == mnm::audio::MusicRealm::medieval,
            "Multiplayer map path resolved to Medieval realm");

    ctrl.setPe32VolumeLevel(15);
    require(ctrl.state().masterVolume == 65535 && ctrl.pe32VolumeLevel() == 15 &&
                ctrl.pe32FadeDurationMs() == 495u,
            "PE32 volume 15 -> 65535 & 495 ms fade");
    ctrl.setPe32VolumeLevel(8);
    require(ctrl.state().masterVolume == 8u * 0x1111u && ctrl.pe32VolumeLevel() == 8,
            "PE32 volume 8 -> 8*0x1111 exact");
    ctrl.setPe32VolumeLevel(0);
    require(ctrl.state().masterVolume == 0 && ctrl.pe32VolumeLevel() == 0 &&
                ctrl.state().context == mnm::audio::MusicContext::stopped,
            "PE32 volume 0 clamps and stops playback");
}

void testRealMusicServiceIntegration(int& argc, char** argv,
                                     const mnm::audio::MusicConfig& cfg,
                                     const std::filesystem::path& cdAudioRoot) {
    QCoreApplication app(argc, argv);
    auto output = std::make_unique<FakeCdMusicOutput>();
    auto* rawOut = output.get();
    mnm::audio::MusicService service(std::move(output));
    require(service.initialize(cdAudioRoot), "MusicService initialize on prepared CD audio");

    mnm::audio::RealmMusicController ctrl(cfg, mnm::audio::makeMusicServiceTransport(service), 17u);
    require(ctrl.enterBattleForLabel("Celtic/Forest"), "MusicService battle Celtic");
    QCoreApplication::processEvents();
    const std::uint32_t firstTrack = ctrl.state().currentTrack;
    require(firstTrack == 3 || firstTrack == 4 || firstTrack == 9 || firstTrack == 10,
            "Prepared CD Celtic track");
    require(rawOut->starts == 1 && rawOut->lastFile.contains("Track"),
            "MusicService started real TrackXX.wav");

    // Simulate track end -> MusicService defers completion -> controller auto-advances!
    rawOut->fireComplete();
    QCoreApplication::processEvents();
    const std::uint32_t secondTrack = ctrl.state().currentTrack;
    require(secondTrack != firstTrack &&
                (secondTrack == 3 || secondTrack == 4 || secondTrack == 9 || secondTrack == 10),
            "MusicService completion auto-advanced Celtic battle playlist");

    // Enter victory -> Track13.wav one-shot
    require(ctrl.enterVictory(), "MusicService victory sting");
    QCoreApplication::processEvents();
    require(ctrl.state().currentTrack == 13 && rawOut->lastFile.endsWith("Track13.wav"),
            "Victory sting plays prepared Track13.wav");
}

} // namespace

int main(int argc, char** argv) {
    try {
        testConfigParsingAndNegativeControls();

        std::filesystem::path gameRoot;
        std::filesystem::path cdRoot;
        if (argc >= 2)
            gameRoot = argv[1];
        else if (std::filesystem::exists("working/game-nocd/CFG/music.cfg"))
            gameRoot = "working/game-nocd";

        if (argc >= 3)
            cdRoot = argv[2];
        else if (std::filesystem::exists("working/assets/native-cd-audio-20261012/manifest.json"))
            cdRoot = "working/assets/native-cd-audio-20261012";

        const mnm::audio::MusicConfig cfg =
            gameRoot.empty()
                ? mnm::audio::MusicConfig::parse(
                      "[GENERAL]\nmainTrack=2\nrealmTrack=4\nbattleEndTrack=13\n"
                      "[BATTLE_TRACKS]\nCeltic=3,4,9,10\nGreek=5,6,9,10,11\n"
                      "Medieval=7,8,9,10,11,12\nLaw=-1\nChaos=-1\n")
                : mnm::audio::MusicConfig::load(gameRoot);

        testControllerStateMachine(cfg);

        if (!cdRoot.empty()) {
            testRealMusicServiceIntegration(argc, argv, cfg, cdRoot);
            std::cout << "audio-realm-music-controller-test PASS (installed music.cfg + real CD catalog)\n";
        } else {
            std::cout << "audio-realm-music-controller-test PASS (headless synthetic)\n";
        }
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << '\n';
        return 1;
    }
}
