#include "buffers.hpp"
#include "music_catalog.hpp"
#include "output_timeline.hpp"
#include "pe32_music_cd_fmv.hpp"
#include "pe32_spatial_math.hpp"
#include "realm_music_controller.hpp"
#include "sound_catalog.hpp"
#include "wave_loader.hpp"
#include "wave_source.hpp"
#include "../assets/asset_file.hpp"
#include "../assets/path_resolver.hpp"
#include "../reconstruction/audio/attenuation_map.hpp"
#include "../reconstruction/audio/camera_projection.hpp"
#include "../reconstruction/audio/positional_audio.hpp"
#include "../reconstruction/audio/voice_admission.hpp"
#include "../reconstruction/audio/voice_scheduler.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace mnm::audio;

struct Rng {
    std::uint64_t state = 0x9e3779b97f4a7c15ull;
    explicit Rng(std::uint64_t seed) : state(seed ? seed : 1ull) {}
    std::uint64_t next64() {
        std::uint64_t z = (state += 0x9e3779b97f4a7c15ull);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        return z ^ (z >> 31);
    }
    std::uint32_t next32() { return static_cast<std::uint32_t>(next64()); }
    std::size_t range(std::size_t n) { return n ? static_cast<std::size_t>(next64() % n) : 0u; }
    std::int32_t srange(std::int32_t lo, std::int32_t hi) {
        const auto span = static_cast<std::uint64_t>(std::int64_t(hi) - std::int64_t(lo)) + 1ull;
        return static_cast<std::int32_t>(std::int64_t(lo) + static_cast<std::int64_t>(next64() % span));
    }
    bool coin() { return (next64() & 1ull) != 0ull; }
};

void require(bool ok, const char* msg) {
    if (!ok)
        throw std::runtime_error(msg);
}

void putLe16(std::vector<std::uint8_t>& v, std::size_t at, std::uint16_t val) {
    v[at] = static_cast<std::uint8_t>(val & 0xffu);
    v[at + 1] = static_cast<std::uint8_t>((val >> 8) & 0xffu);
}

void putLe32(std::vector<std::uint8_t>& v, std::size_t at, std::uint32_t val) {
    for (unsigned i = 0; i < 4; ++i)
        v[at + i] = static_cast<std::uint8_t>((val >> (i * 8)) & 0xffu);
}

std::vector<std::uint8_t> makeValidWave(std::uint16_t channels, std::uint16_t bits,
                                        std::uint32_t rate, std::size_t frames, bool oddChunk = false) {
    const std::uint16_t align = static_cast<std::uint16_t>(channels * (bits / 8u));
    const std::uint32_t dataBytes = static_cast<std::uint32_t>(frames * align);
    const std::size_t pad = (dataBytes & 1u);
    const std::size_t junkPayload = oddChunk ? 5u : 0u;
    const std::size_t junkTotal = oddChunk ? (8u + junkPayload + (junkPayload & 1u)) : 0u;
    const std::size_t total = 12u + 24u + junkTotal + 8u + dataBytes + pad;
    std::vector<std::uint8_t> out(total, 0u);
    std::memcpy(out.data(), "RIFF", 4);
    putLe32(out, 4, static_cast<std::uint32_t>(total - 8u));
    std::memcpy(out.data() + 8, "WAVE", 4);
    std::size_t p = 12;
    std::memcpy(out.data() + p, "fmt ", 4);
    putLe32(out, p + 4, 16u);
    putLe16(out, p + 8, 1u);
    putLe16(out, p + 10, channels);
    putLe32(out, p + 12, rate);
    putLe32(out, p + 16, rate * align);
    putLe16(out, p + 20, align);
    putLe16(out, p + 22, bits);
    p += 24;
    if (oddChunk) {
        std::memcpy(out.data() + p, "JUNK", 4);
        putLe32(out, p + 4, static_cast<std::uint32_t>(junkPayload));
        p += junkTotal;
    }
    std::memcpy(out.data() + p, "data", 4);
    putLe32(out, p + 4, dataBytes);
    for (std::size_t i = 0; i < dataBytes; ++i)
        out[p + 8 + i] = static_cast<std::uint8_t>((i * 73u + 19u) & 0xffu);
    return out;
}

void mutateBytes(Rng& rng, std::vector<std::uint8_t>& buf) {
    const unsigned ops = 1u + static_cast<unsigned>(rng.range(4u));
    for (unsigned op = 0; op < ops; ++op) {
        const unsigned kind = static_cast<unsigned>(rng.range(7u));
        if (kind == 0u && !buf.empty()) {
            buf[rng.range(buf.size())] ^= static_cast<std::uint8_t>(1u << rng.range(8u));
        } else if (kind == 1u && !buf.empty()) {
            buf[rng.range(buf.size())] = static_cast<std::uint8_t>(rng.next32());
        } else if (kind == 2u && buf.size() >= 4u) {
            constexpr std::uint32_t kBoundary32[] = {
                0u, 1u, 7u, 8u, 12u, 15u, 16u, 17u, 18u, 0x7fffffffu, 0x80000000u, 0xfffffffeu, 0xffffffffu};
            putLe32(buf, rng.range(buf.size() - 3u), kBoundary32[rng.range(std::size(kBoundary32))]);
        } else if (kind == 3u && buf.size() >= 2u) {
            constexpr std::uint16_t kBoundary16[] = {0u, 1u, 2u, 3u, 8u, 16u, 24u, 32u, 0x7fffu, 0x8000u, 0xffffu};
            putLe16(buf, rng.range(buf.size() - 1u), kBoundary16[rng.range(std::size(kBoundary16))]);
        } else if (kind == 4u && !buf.empty()) {
            buf.resize(rng.range(buf.size()));
        } else if (kind == 5u && buf.size() < 4096u) {
            const std::size_t extra = 1u + rng.range(64u);
            const std::size_t old = buf.size();
            buf.resize(old + extra);
            for (std::size_t i = old; i < buf.size(); ++i)
                buf[i] = static_cast<std::uint8_t>(rng.next32());
        } else if (kind == 6u && buf.size() >= 4u) {
            constexpr const char* kTags[] = {"RIFF", "WAVE", "fmt ", "data", "LIST", "fact", "JUNK"};
            std::memcpy(buf.data() + rng.range(buf.size() - 3u), kTags[rng.range(std::size(kTags))], 4);
        }
    }
}

void fuzzWaveDecoder(Rng& rng, const std::filesystem::path& installRoot) {
    std::vector<std::vector<std::uint8_t>> seeds;
    seeds.push_back(makeValidWave(1, 8, 11025, 17, false));
    seeds.push_back(makeValidWave(1, 8, 22050, 19, true));
    seeds.push_back(makeValidWave(2, 16, 22050, 32, false));
    seeds.push_back(makeValidWave(1, 16, 44100, 64, true));
    seeds.push_back(makeValidWave(2, 8, 8000, 1, false));
    seeds.push_back({});

    // Load a sample of real installed WAV files if available.
    if (!installRoot.empty() && std::filesystem::exists(installRoot / "Sounds")) {
        auto store = mnm::assets::AssetStore::create(installRoot);
        if (auto* ptr = std::get_if<mnm::assets::AssetStore>(&store)) {
            std::size_t loaded = 0;
            for (const auto& entry : std::filesystem::directory_iterator(installRoot / "Sounds")) {
                if (loaded >= 24u)
                    break;
                if (!entry.is_regular_file())
                    continue;
                auto ext = entry.path().extension().string();
                std::transform(ext.begin(), ext.end(), ext.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (ext != ".wav")
                    continue;
                auto opened = ptr->open("Sounds/" + entry.path().filename().string());
                if (auto* f = std::get_if<std::unique_ptr<mnm::assets::AssetFile>>(&opened)) {
                    auto bytes = mnm::assets::readWhole(**f, WaveInputLimit);
                    if (auto* raw = std::get_if<std::vector<std::uint8_t>>(&bytes)) {
                        Wave w = readWave(*raw);
                        require(validPcm(w.format) && !w.samples.empty() &&
                                    w.samples.size() % w.format.alignment == 0u,
                                "Installed WAV failed PCM invariant");
                        if (raw->size() <= 8192u)
                            seeds.push_back(*raw);
                        ++loaded;
                    }
                }
            }
        }
    }

    // Verify all valid seeds decode cleanly.
    for (std::size_t i = 0; i + 1 < seeds.size(); ++i) {
        if (seeds[i].empty())
            continue;
        Wave w = readWave(seeds[i]);
        require(validPcm(w.format) && !w.samples.empty() && w.samples.size() % w.format.alignment == 0u,
                "Seed WAV failed decode");
    }

    // 2500 mutated & random WAV inputs.
    std::size_t accepted = 0, rejected = 0;
    for (int iter = 0; iter < 2500; ++iter) {
        std::vector<std::uint8_t> candidate;
        if (iter % 5 == 0) {
            candidate.resize(rng.range(256u));
            for (auto& b : candidate)
                b = static_cast<std::uint8_t>(rng.next32());
        } else {
            candidate = seeds[rng.range(seeds.size())];
            mutateBytes(rng, candidate);
        }
        try {
            Wave w = readWave(candidate);
            require(validPcm(w.format) && !w.samples.empty() &&
                        w.samples.size() % w.format.alignment == 0u,
                    "Mutated accepted WAV violated PCM invariants");
            ++accepted;
        } catch (const std::exception&) {
            ++rejected;
        }
    }
    require(rejected > 1500u && (accepted + rejected) == 2500u, "WAV mutation fuzzer sanity");
}

void fuzzDeviceMixerAndTimeline(Rng& rng) {
    Device dev(256u * 1024u, 32u, 22050u);
    OutputTimeline timeline(dev);
    BufferId primary = 0;
    require(dev.createPrimary(0x81u, primary) == Error::ok, "createPrimary failed");
    require(dev.createPrimary(0x81u, primary) == Error::busy, "duplicate primary must fail");
    require(dev.createPrimary(0x82u, primary) == Error::unsupported, "bad primary flags");
    require(dev.playPrimary(1u) == Error::ok, "playPrimary failed");

    std::vector<BufferId> ids;
    std::vector<std::optional<WriteLock>> locks;

    const std::array<PcmFormat, 4> validFormats{{
        {1, 1, 11025, 11025, 1, 8, 0},
        {1, 2, 22050, 44100, 2, 8, 0},
        {1, 1, 22050, 44100, 2, 16, 0},
        {1, 2, 44100, 176400, 4, 16, 0},
    }};
    std::vector<std::int16_t> mixOut;

    for (int step = 0; step < 3000; ++step) {
        const unsigned op = static_cast<unsigned>(rng.range(16u));
        const BufferId id = ids.empty() ? BufferId(rng.next32() % 5u) : ids[rng.range(ids.size())];
        switch (op) {
        case 0u: { // createStatic
            const auto& fmt = validFormats[rng.range(validFormats.size())];
            const std::size_t frames = 1u + rng.range(256u);
            BufferId out = 0;
            const std::size_t bytes = rng.coin() ? frames * fmt.alignment : rng.range(17u);
            if (dev.createStatic(0xeau, fmt, bytes, out) == Error::ok) {
                ids.push_back(out);
                locks.emplace_back();
                timeline.changed(out);
            }
            break;
        }
        case 1u: { // duplicate
            BufferId dup = 0;
            if (dev.duplicate(id, dup) == Error::ok) {
                ids.push_back(dup);
                locks.emplace_back();
                timeline.changed(dup);
            }
            break;
        }
        case 2u: { // lock & write & unlock (sometimes partial / wrap-around / bad)
            if (!ids.empty()) {
                const std::size_t idx = rng.range(ids.size());
                const BufferId target = ids[idx];
                const auto inf = dev.info(target);
                if (inf && inf->bytes > 0u) {
                    WriteLock lk{};
                    const std::size_t off = rng.range(inf->bytes + 4u);
                    const std::size_t len = rng.range(inf->bytes + 8u);
                    const std::uint32_t flags = rng.coin() ? 0u : (rng.coin() ? 2u : 7u);
                    if (dev.lock(target, off, len, flags, lk) == Error::ok) {
                        for (std::size_t i = 0; i < lk.first.size; ++i)
                            lk.first.data[i] = static_cast<std::uint8_t>(rng.next32());
                        for (std::size_t i = 0; i < lk.second.size; ++i)
                            lk.second.data[i] = static_cast<std::uint8_t>(rng.next32());
                        if (rng.range(4u) == 0u) {
                            locks[idx] = lk; // keep locked briefly to test release-while-locked / busy
                        } else {
                            const std::size_t w1 = rng.range(lk.first.size + 1u);
                            const std::size_t w2 = rng.range(lk.second.size + 1u);
                            require(dev.unlock(lk, w1, w2) == Error::ok, "valid unlock must succeed");
                        }
                    }
                }
            }
            break;
        }
        case 3u: { // unlock previously held or stale lock
            if (!locks.empty()) {
                const std::size_t idx = rng.range(locks.size());
                if (locks[idx]) {
                    (void)dev.unlock(*locks[idx], locks[idx]->first.size, locks[idx]->second.size);
                    locks[idx].reset();
                }
            }
            break;
        }
        case 4u: (void)timeline.play(id, rng.coin() ? 1u : (rng.coin() ? 0u : 3u)); break;
        case 5u: (void)timeline.stop(id); break;
        case 6u: {
            const auto inf = dev.info(id);
            const std::size_t off = inf && inf->bytes ? rng.range(inf->bytes + 8u) : rng.range(64u);
            (void)timeline.seek(id, off);
            break;
        }
        case 7u: {
            constexpr std::uint32_t kFreqs[] = {0u, 99u, 100u, 101u, 11025u, 22050u, 44100u, 200000u, 200001u, UINT32_MAX};
            (void)dev.setFrequency(id, kFreqs[rng.range(std::size(kFreqs))]);
            break;
        }
        case 8u: {
            constexpr std::int32_t kVols[] = {
                std::numeric_limits<std::int32_t>::min(), -10001, -10000, -5000, -200, 0, 1,
                std::numeric_limits<std::int32_t>::max()};
            (void)dev.setVolume(id, kVols[rng.range(std::size(kVols))]);
            (void)dev.setPrimaryVolume(kVols[rng.range(std::size(kVols))]);
            break;
        }
        case 9u: {
            constexpr std::int32_t kPans[] = {
                std::numeric_limits<std::int32_t>::min(), -10001, -10000, -3333, 0, 3333, 10000, 10001,
                std::numeric_limits<std::int32_t>::max()};
            (void)dev.setPan(id, kPans[rng.range(std::size(kPans))]);
            break;
        }
        case 10u: {
            AdvanceResult ar{};
            const std::uint64_t adv = rng.range(10u) == 0u ? std::numeric_limits<std::uint64_t>::max()
                                                           : rng.range(4096u);
            (void)dev.advanceFrames(id, adv, ar);
            break;
        }
        case 11u: {
            const std::size_t frames = rng.range(12u) == 0u ? (Device::maxMixFrames + 1u) : rng.range(257u);
            const Error err = timeline.render(frames, mixOut);
            if (err == Error::ok)
                require(mixOut.size() == frames * 2u, "mixStereo output size mismatch");
            break;
        }
        case 12u: {
            const std::uint64_t gen = timeline.generatedFrames();
            const std::uint64_t cur = timeline.consumedFrames();
            if (gen > cur)
                timeline.consume(cur + 1u + (rng.next64() % (gen - cur)));
            break;
        }
        case 13u:
            if (rng.range(8u) == 0u)
                timeline.discard();
            break;
        case 14u: {
            if (ids.size() > 6u) {
                const std::size_t idx = rng.range(ids.size());
                const BufferId victim = ids[idx];
                if (dev.release(victim) == Error::ok) {
                    timeline.changed(victim);
                    ids.erase(ids.begin() + static_cast<std::ptrdiff_t>(idx));
                    locks.erase(locks.begin() + static_cast<std::ptrdiff_t>(idx));
                }
            }
            break;
        }
        default: {
            (void)dev.resetPosition(id);
            (void)dev.frequency(id);
            (void)dev.generatedCursor(id);
            (void)timeline.voice(id);
            (void)timeline.cursor(id);
            break;
        }
        }
    }
}

void fuzzSpatialMathAndSoundCatalog(Rng& rng, const std::filesystem::path& installRoot) {
    constexpr std::int32_t kIntEdges[] = {
        std::numeric_limits<std::int32_t>::min(),
        std::numeric_limits<std::int32_t>::min() + 1,
        -100000, -10000, -128, -127, -65, -1, 0, 1, 65, 127, 128, 10000, 100000,
        std::numeric_limits<std::int32_t>::max() - 1,
        std::numeric_limits<std::int32_t>::max(),
    };
    for (std::int32_t a : kIntEdges) {
        for (std::int32_t b : kIntEdges) {
            const std::int32_t v = pe32DistanceVolumeMb(a, b);
            require(v >= kPe32SilenceCutoffMb && v <= 0, "pe32DistanceVolumeMb out of range");
            const std::int32_t pan = pe32StereoPanMb(a, b);
            require(pan >= -kPe32MaxPanMb && pan <= kPe32MaxPanMb, "pe32StereoPanMb out of range");
            for (std::uint8_t rot : {std::uint8_t(0), std::uint8_t(1), std::uint8_t(2), std::uint8_t(3), std::uint8_t(255)})
                (void)pe32IsometricScreenDx(a, b, rot);
        }
    }
    for (int f = -128; f <= 127; ++f) {
        for (std::int32_t th : {std::numeric_limits<std::int32_t>::min(), -128, -127, -65, 0, 127, std::numeric_limits<std::int32_t>::max()}) {
            for (std::int32_t vol : {-10000, -5000, -2500, 0}) {
                const std::int32_t m = pe32ApplyFowMufflingMb(vol, static_cast<std::int8_t>(f), th);
                require(m >= -10000 && m <= 0, "pe32ApplyFowMufflingMb out of range");
            }
        }
    }

    // Float spatial mix extremes including NaN, +-Inf, +-1e30f, subnormals.
    const float qnan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const float fEdges[] = {0.0f, -0.0f, 1.0f, -1.0f, 1e-38f, -1e-38f, 1e10f, -1e10f, 1e30f, -1e30f, inf, -inf, qnan};
    for (int iter = 0; iter < 1000; ++iter) {
        SoundTuning tuning;
        tuning.maxSoundDistance = (iter % 7 == 0) ? 0u : static_cast<std::uint32_t>(rng.next32() % 200u);
        tuning.maxPanDistance = (iter % 5 == 0) ? 0u : static_cast<std::uint32_t>(rng.next32() % 100u);
        tuning.soundsInDarkness = rng.srange(-150, 150);
        SpatialListener2D listener;
        listener.x = fEdges[rng.range(std::size(fEdges))];
        listener.y = fEdges[rng.range(std::size(fEdges))];
        listener.orientation = static_cast<std::uint8_t>(rng.next32());
        listener.isometric = rng.coin();
        listener.pe32SpatialModel = rng.coin();
        SpatialEmitter2D emitter;
        emitter.x = fEdges[rng.range(std::size(fEdges))];
        emitter.y = fEdges[rng.range(std::size(fEdges))];
        emitter.inDarkness = rng.coin();
        emitter.baseAttenuation = kIntEdges[rng.range(std::size(kIntEdges))];
        if (rng.coin())
            emitter.fowVisibility = static_cast<std::int8_t>(rng.srange(-128, 127));
        const auto res = computeSpatialMix(tuning, listener, emitter);
        require(res.volumeAttenuation >= -10000 && res.volumeAttenuation <= 0, "computeSpatialMix volume OOB");
        require(res.pan >= -10000 && res.pan <= 10000, "computeSpatialMix pan OOB");
    }

    // Static PE32 sound lookup tables across wide ranges.
    for (std::uint32_t id = 0; id < 200; ++id) {
        (void)pe32SpellCastSoundId(id);
        (void)pe32SpecialOrderSoundId(id, 0, 0);
        (void)pe32SpecialOrderSoundId(id, 1, 0);
        (void)pe32SpeciesFlinchSoundId(id, WizardVoiceStage::young);
        (void)pe32SpeciesFlinchSoundId(id, WizardVoiceStage::female);
        (void)pe32SpeciesDeathSoundId(id, WizardVoiceStage::enemy);
        const auto taunts = pe32SpeciesTauntSoundIds(id);
        require(taunts.count <= 2u, "taunt count bound");
    }
    (void)pe32SpellCastSoundId(UINT32_MAX);
    (void)pe32SpeciesFlinchSoundId(UINT32_MAX, static_cast<WizardVoiceStage>(99));
    (void)pe32SpeciesDeathSoundId(UINT32_MAX, static_cast<WizardVoiceStage>(99));
    for (const char* path : {"", "/", "\\", "wizard1.ani", "C:\\Data\\Wizards\\wizard5.ani", "greek_female", "Ariadne.WZD", "...."}) {
        for (int p = -2; p <= 10; ++p)
            (void)pe32ClassifyWizardVoiceStage(path, p >= 0, p);
    }

    // Real SoundCatalog load on installed game if provided.
    if (!installRoot.empty() && std::filesystem::exists(installRoot / "Sounds" / "Sounds.ini")) {
        const SoundCatalog cat = SoundCatalog::load(installRoot);
        require(cat.entryCount() > 0u, "SoundCatalog entries empty");
        for (std::uint32_t sp = 0; sp < 28; ++sp) {
            (void)cat.speciesSoundId(sp, SpeciesSoundAction::meleeAttack);
            (void)cat.speciesMovementSoundId(sp, FootfallSurface::wet);
        }
        (void)cat.auditCoverage();
    }
}

void fuzzMusicCdFmvAndReconstruction(Rng& rng, const std::filesystem::path& installRoot) {
    constexpr std::int32_t kEdges[] = {
        std::numeric_limits<std::int32_t>::min(), -100, -1, 0, 1, 10, 12, 13, 14, 100,
        std::numeric_limits<std::int32_t>::max()};
    for (std::int32_t v : kEdges) {
        for (std::int32_t m : kEdges) {
            const std::int32_t c = pe32ClampGeneralTrack(v, m);
            require(c >= 0, "pe32ClampGeneralTrack must be >= 0");
        }
        (void)pe32ClampBattleTrackToken(v);
        (void)pe32CdVolumeToMixerRaw(v);
        (void)pe32MixerRawToCdVolume(static_cast<std::uint32_t>(v));
        (void)pe32CdFadeStepDelayMs(v);
        (void)pe32CdTotalFadeMs(v);
        (void)pe32CdPlaySingleTrackParams(static_cast<std::uint32_t>(v), static_cast<std::uint32_t>(v + 1u));
    }

    std::string seedIni =
        "[GENERAL]\nMainTrack = 2\nRealmTrack = 3\nBattleEndTrack = 13\n"
        "[BATTLE_TRACKS]\nCeltic1 = 4, 5, 6\nRandomMap = -1\nBad = -999999999999, 999999999999, abc, =\n";
    if (!installRoot.empty() && std::filesystem::exists(installRoot / "CFG" / "music.cfg")) {
        auto store = mnm::assets::AssetStore::create(installRoot);
        if (auto* ptr = std::get_if<mnm::assets::AssetStore>(&store)) {
            auto opened = ptr->open("CFG/music.cfg");
            if (auto* f = std::get_if<std::unique_ptr<mnm::assets::AssetFile>>(&opened)) {
                auto bytes = mnm::assets::readWhole(**f, 1024 * 1024);
                if (auto* raw = std::get_if<std::vector<std::uint8_t>>(&bytes))
                    seedIni.assign(raw->begin(), raw->end());
            }
        }
    }

    for (int iter = 0; iter < 600; ++iter) {
        std::vector<std::uint8_t> bytes(seedIni.begin(), seedIni.end());
        mutateBytes(rng, bytes);
        std::string mutated(bytes.begin(), bytes.end());
        (void)parsePe32MusicCfg(mutated);
        Pe32MusicTracks tracks;
        (void)tracks.load(mutated, std::string_view("Celtic1"), rng.coin());
        for (int k = 0; k < 20; ++k)
            (void)tracks.nextTrack();
        (void)tracks.load(mutated, std::string_view("RandomMap"), rng.coin());
        for (int k = 0; k < 20; ++k)
            (void)tracks.nextTrack();
        std::vector<std::int32_t> playlist(rng.range(20u));
        for (auto& x : playlist)
            x = kEdges[rng.range(std::size(kEdges))];
        (void)pe32CdPlaylistNextIndex(playlist, rng.range(playlist.size() + 3u), rng.coin());
    }

    // Reconstruction positional/camera/attenuation fuzzing.
    using namespace mnm::reconstruction::audio;
    for (int iter = 0; iter < 500; ++iter) {
        const std::int32_t sx = kEdges[rng.range(std::size(kEdges))];
        const std::int32_t sy = kEdges[rng.range(std::size(kEdges))];
        try {
            (void)wrappedDifference(sx, sy, rng.srange(-10, 256));
        } catch (const std::exception&) {
        }
        PositionalInput pi;
        pi.sourceX = rng.srange(-500, 500);
        pi.sourceY = rng.srange(-500, 500);
        pi.listenerX = rng.srange(-500, 500);
        pi.listenerY = rng.srange(-500, 500);
        pi.mapWidth = rng.srange(-4, 256);
        pi.mapHeight = rng.srange(-4, 256);
        pi.range = rng.srange(-10, 128);
        pi.panWidth = rng.srange(-10, 128);
        pi.orientation = static_cast<unsigned>(rng.range(6u));
        if (rng.coin())
            pi.mapByte = static_cast<std::int8_t>(rng.srange(-128, 127));
        pi.byteThreshold = rng.srange(-140, 140);
        try {
            (void)positionalControls(pi);
        } catch (const std::exception&) {
        }
        CameraState cs;
        cs.orientation = static_cast<unsigned>(rng.range(6u));
        cs.mapWidth = rng.srange(-4, 256);
        cs.mapHeight = rng.srange(-4, 256);
        cs.f51 = rng.srange(-100, 1280);
        cs.f55 = rng.srange(-100, 1024);
        try {
            (void)cameraScreenOrigin(cs);
            (void)screenToMap(cs, {rng.srange(-1000, 1000), rng.srange(-1000, 1000)});
            (void)audioListener(cs, rng.coin());
            (void)cameraPositionalControls(cs, rng.coin(), pi);
        } catch (const std::exception&) {
        }
    }

    // RealmMusicController + MusicConfig::parse chaos fuzzer.
    struct FakeMusicTransport final : public RealmMusicTransport {
        std::vector<std::uint32_t> tracks{2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13};
        bool playTrack(std::uint32_t, bool) override { return true; }
        void stop() override {}
        bool pause() override { return true; }
        bool resume() override { return true; }
        void setVolume(std::uint16_t) override {}
        std::vector<std::uint32_t> availableTracks() const override { return tracks; }
    };

    for (int iter = 0; iter < 250; ++iter) {
        std::vector<std::uint8_t> bytes(seedIni.begin(), seedIni.end());
        mutateBytes(rng, bytes);
        std::string mutated(bytes.begin(), bytes.end());
        MusicConfig cfg;
        try {
            cfg = MusicConfig::parse(mutated);
        } catch (const std::exception&) {
        }
        RealmMusicController ctrl(cfg, std::make_unique<FakeMusicTransport>(), rng.next32());
        for (int op = 0; op < 40; ++op) {
            const std::uint32_t fadeMs = rng.coin() ? static_cast<std::uint32_t>(rng.range(2000u))
                                                    : (rng.coin() ? 0u : std::numeric_limits<std::uint32_t>::max());
            switch (rng.range(16u)) {
            case 0: (void)ctrl.enterMainMenu(fadeMs); break;
            case 1: (void)ctrl.enterRealmMap(fadeMs); break;
            case 2: (void)ctrl.enterBattle(static_cast<MusicRealm>(rng.range(5u)), fadeMs); break;
            case 3: (void)ctrl.enterBattleForLabel("Celtic", fadeMs); break;
            case 4: (void)ctrl.enterBattleForWorld("Multiplayer", "Maps\\Greek\\G01.map", fadeMs); break;
            case 5: (void)ctrl.enterVictory(fadeMs); break;
            case 6: (void)ctrl.enterDefeat(fadeMs); break;
            case 7: ctrl.stop(fadeMs); break;
            case 8: (void)ctrl.pause(); break;
            case 9: (void)ctrl.resume(); break;
            case 10: (void)ctrl.nextTrack(); break;
            case 11: ctrl.onTrackCompleted(); break;
            case 12: ctrl.setMasterVolume(static_cast<std::uint16_t>(rng.next32())); break;
            case 13: ctrl.setMasterVolumePercent(static_cast<unsigned>(rng.next32())); break;
            case 14: ctrl.setPe32VolumeLevel(kEdges[rng.range(std::size(kEdges))]); break;
            case 15:
                ctrl.setMuted(rng.coin());
                ctrl.setDucked(rng.coin(), static_cast<std::uint16_t>(rng.next32()));
                ctrl.advanceFade(fadeMs);
                (void)ctrl.pe32VolumeLevel();
                (void)ctrl.pe32FadeDurationMs();
                break;
            }
        }
    }

    // SoundPlayer chaos fuzzer on installed corpus when available.
    if (!installRoot.empty() && std::filesystem::exists(installRoot / "Sounds" / "Sounds.ini")) {
        auto storeVar = mnm::assets::AssetStore::create(installRoot);
        if (auto* storePtr = std::get_if<mnm::assets::AssetStore>(&storeVar)) {
            SoundCatalogPlayer player(SoundCatalog::load(installRoot), std::move(*storePtr));
            std::vector<SoundCatalogPlayer::LoopHandle> loops;
            std::vector<std::int16_t> mixBuf;
            const float fEdges[] = {0.0f, 10.0f, -10.0f, 1e30f, -1e30f,
                                    std::numeric_limits<float>::infinity(),
                                    std::numeric_limits<float>::quiet_NaN()};
            for (int op = 0; op < 250; ++op) {
                const std::uint64_t nowMs = static_cast<std::uint64_t>(op) * 25u;
                SpatialEmitter2D em;
                em.x = fEdges[rng.range(std::size(fEdges))];
                em.y = fEdges[rng.range(std::size(fEdges))];
                em.inDarkness = rng.coin();
                em.baseAttenuation = kEdges[rng.range(std::size(kEdges))];
                if (rng.coin())
                    em.fowVisibility = static_cast<std::int8_t>(rng.srange(-128, 127));
                switch (rng.range(10u)) {
                case 0:
                    player.setListener({fEdges[rng.range(std::size(fEdges))],
                                        fEdges[rng.range(std::size(fEdges))],
                                        static_cast<std::uint8_t>(rng.next32()),
                                        rng.coin(), rng.coin()});
                    break;
                case 1:
                    (void)player.playPe32SoundId(rng.srange(-10, 1300), nowMs,
                                                 kEdges[rng.range(std::size(kEdges))],
                                                 kEdges[rng.range(std::size(kEdges))]);
                    break;
                case 2:
                    (void)player.playPe32SoundIdAt(rng.srange(-10, 1300), em, nowMs);
                    break;
                case 3:
                    (void)player.playPe32SpellCast(static_cast<std::uint32_t>(rng.range(110u)), em, rng.coin(), nowMs);
                    break;
                case 4:
                    (void)player.playSpeciesAt(static_cast<std::uint32_t>(rng.range(28u)),
                                               static_cast<SpeciesSoundAction>(rng.range(8u)),
                                               em, nowMs, rng.coin());
                    break;
                case 5: {
                    auto h = player.startLoopSoundId(rng.srange(1, 500), em);
                    if (h != 0)
                        loops.push_back(h);
                    break;
                }
                case 6:
                    if (!loops.empty()) {
                        const auto h = loops[rng.range(loops.size())];
                        (void)player.updateLoop(h, em);
                        (void)player.setLoopVolume(h, kEdges[rng.range(std::size(kEdges))],
                                                   kEdges[rng.range(std::size(kEdges))]);
                    }
                    break;
                case 7:
                    if (!loops.empty()) {
                        const std::size_t idx = rng.range(loops.size());
                        (void)player.stopLoop(loops[idx]);
                        loops.erase(loops.begin() + static_cast<std::ptrdiff_t>(idx));
                    }
                    break;
                case 8:
                    player.setMasterVolume(kEdges[rng.range(std::size(kEdges))]);
                    player.setChannelVolume(static_cast<AudioChannel>(rng.range(4u)),
                                            kEdges[rng.range(std::size(kEdges))]);
                    player.setChannelMuted(static_cast<AudioChannel>(rng.range(4u)), rng.coin());
                    player.setMuted(rng.coin());
                    break;
                case 9:
                    (void)player.mixStereo(rng.range(128u), mixBuf);
                    player.reapCompleted();
                    break;
                }
            }
            player.stopAll();
        }
    }
}

} // namespace

int main(int argc, char** argv) {
    try {
        const std::filesystem::path installRoot = (argc >= 2) ? std::filesystem::path(argv[1]) : std::filesystem::path{};
        Rng rng(0x5a17f00du);
        fuzzWaveDecoder(rng, installRoot);
        fuzzDeviceMixerAndTimeline(rng);
        fuzzSpatialMathAndSoundCatalog(rng, installRoot);
        fuzzMusicCdFmvAndReconstruction(rng, installRoot);
        std::cout << "audio-decoder-mixer-fuzz-test: all checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "audio-decoder-mixer-fuzz-test failed: " << e.what() << '\n';
        return 1;
    }
}
