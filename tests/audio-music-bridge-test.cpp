#include "music_bridge.hpp"
#include "profile_source.hpp"
#include "wave_source.hpp"
#include "music_catalog.hpp"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QThread>
#include <QtEndian>
#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void require(bool cond, const std::string& msg) {
    if (!cond)
        throw std::runtime_error("FAILED: " + msg);
}

void putLe16(std::vector<std::uint8_t>& out, std::uint16_t v) {
    out.push_back(static_cast<std::uint8_t>(v & 0xffu));
    out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xffu));
}

void putLe32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    out.push_back(static_cast<std::uint8_t>(v & 0xffu));
    out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((v >> 16) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((v >> 24) & 0xffu));
}

std::string writeCdTrackWav(const std::filesystem::path& path, std::uint32_t sectors) {
    const std::uint32_t pcmBytes = sectors * 2352u;
    std::vector<std::uint8_t> bytes;
    bytes.reserve(44 + pcmBytes);
    const char* riff = "RIFF";
    bytes.insert(bytes.end(), riff, riff + 4);
    putLe32(bytes, 36u + pcmBytes);
    const char* wf = "WAVEfmt ";
    bytes.insert(bytes.end(), wf, wf + 8);
    putLe32(bytes, 16u);
    putLe16(bytes, 1u);
    putLe16(bytes, 2u);
    putLe32(bytes, 44100u);
    putLe32(bytes, 176400u);
    putLe16(bytes, 4u);
    putLe16(bytes, 16u);
    const char* data = "data";
    bytes.insert(bytes.end(), data, data + 4);
    putLe32(bytes, pcmBytes);
    bytes.resize(44 + pcmBytes, 0u);
    std::ofstream out(path, std::ios::binary);
    require(bool(out), "Write CD track WAV: " + path.string());
    out.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(QByteArrayView(reinterpret_cast<const char*>(bytes.data()),
                                static_cast<qsizetype>(bytes.size())));
    return hash.result().toHex().toStdString();
}

void createSyntheticCdCatalog(const std::filesystem::path& dir, std::uint32_t trackCount) {
    std::filesystem::create_directories(dir);
    QJsonArray tracks;
    std::uint32_t sector = 150u;
    for (std::uint32_t t = 2u; t < 2u + trackCount; ++t) {
        const std::uint32_t sectors = 10u;
        const QString name = QString("Track%1.wav").arg(t, 2, 10, QChar('0'));
        const std::string sha = writeCdTrackWav(dir / name.toStdString(), sectors);
        QJsonObject row;
        row["track"] = int(t);
        row["start_sector"] = int(sector);
        row["end_sector"] = int(sector + sectors);
        row["pcm_bytes"] = int(sectors * 2352u);
        row["frames"] = int((sectors * 2352u) / 4u);
        row["file"] = name;
        row["wav_sha256"] = QString::fromStdString(sha);
        tracks.append(row);
        sector += sectors;
    }
    QJsonObject fmt;
    fmt["channels"] = 2;
    fmt["bits"] = 16;
    fmt["rate"] = 44100;
    fmt["byte_order"] = "little";
    QJsonObject root;
    root["schema"] = 1;
    root["success"] = true;
    root["format"] = fmt;
    root["tracks"] = tracks;
    std::ofstream mf(dir / "manifest.json", std::ios::binary);
    const QByteArray json = QJsonDocument(root).toJson(QJsonDocument::Compact);
    mf.write(json.constData(), json.size());
}

void testProfileSourceAndWaveSource(const std::filesystem::path& tmpRoot) {
    const auto dir = tmpRoot / "profile_wave";
    std::filesystem::create_directories(dir);

    // ProfileSource: missing Sounds.ini throws.
    {
        auto st = mnm::assets::AssetStore::create(dir);
        require(std::holds_alternative<mnm::assets::AssetStore>(st), "AssetStore created");
        bool threw = false;
        try {
            mnm::audio::ProfileSource ps(std::get<mnm::assets::AssetStore>(std::move(st)));
        } catch (const std::exception&) {
            threw = true;
        }
        require(threw, "ProfileSource must throw when Sounds.ini missing");
    }

    // ProfileSource: malformed Sounds.ini throws.
    {
        std::ofstream out(dir / "Sounds.ini", std::ios::binary);
        out << "[Broken\n";
        out.close();
        auto st = mnm::assets::AssetStore::create(dir);
        bool threw = false;
        try {
            mnm::audio::ProfileSource ps(std::get<mnm::assets::AssetStore>(std::move(st)));
        } catch (const std::exception&) {
            threw = true;
        }
        require(threw, "ProfileSource must throw on malformed Sounds.ini");
    }

    // ProfileSource: valid Sounds.ini loads cleanly.
    {
        std::ofstream out(dir / "Sounds.ini", std::ios::binary);
        out << "[Tuning]\nMaxSoundDistance=60\n";
        out.close();
        auto st = mnm::assets::AssetStore::create(dir);
        mnm::audio::ProfileSource ps(std::get<mnm::assets::AssetStore>(std::move(st)));
        require(ps.integer("Tuning", "MaxSoundDistance", 0) == 60u &&
                    ps.value("Tuning", "MaxSoundDistance", 16) == "60" &&
                    !ps.section("Tuning", 64).entries.empty(),
                "ProfileSource parsed Sounds.ini");
    }

    // WaveSource: valid, quoted dequote fallback, invalid leaf names, fileBytes, load.
    (void)writeCdTrackWav(dir / "ping.wav", 1u);
    auto st1 = mnm::assets::AssetStore::create(dir);
    mnm::audio::WaveSource wsDequote(std::get<mnm::assets::AssetStore>(std::move(st1)), true);
    require(wsDequote.fileBytes("ping.wav") == 44u + 2352u, "WaveSource::fileBytes exact");
    require(wsDequote.fileBytes("'ping'.wav") == 44u + 2352u, "WaveSource dequote fallback");
    const auto loaded = wsDequote.load("ping.wav");
    require(loaded.pcm.samples.size() == 2352u && loaded.durationMs > 0u, "WaveSource::load valid");

    auto st2 = mnm::assets::AssetStore::create(dir);
    mnm::audio::WaveSource wsStrict(std::get<mnm::assets::AssetStore>(std::move(st2)), false);
    for (const std::string& bad : {std::string(""), std::string("a.mp3"), std::string("sub/ping.wav"),
                                  std::string("sub\\ping.wav"), std::string("c:ping.wav"),
                                  std::string(260, 'a') + ".wav", std::string("'ping'.wav"),
                                  std::string("missing.wav")}) {
        bool threw = false;
        try {
            (void)wsStrict.fileBytes(bad);
        } catch (const std::exception&) {
            threw = true;
        }
        require(threw, "WaveSource rejected invalid/missing leaf: " + bad);
    }
}

quint32 loadWord(const uchar* map, unsigned offset) {
    return qFromLittleEndian(
        __atomic_load_n(reinterpret_cast<const quint32*>(map + offset), __ATOMIC_ACQUIRE));
}

void putWord(uchar* map, unsigned offset, quint32 value) {
    __atomic_store_n(reinterpret_cast<quint32*>(map + offset), qToLittleEndian(value),
                     __ATOMIC_RELEASE);
}

quint32 sendCommand(uchar* map, quint32 id, quint32 op, quint32 track = 0, quint32 from = 0,
                    quint32 to = 0, quint32 flags = 0) {
    const quint32 seq = loadWord(map, MNM_MUSIC_V1_REQUEST_SEQUENCE_OFFSET);
    putWord(map, MNM_MUSIC_V1_REQUEST_SEQUENCE_OFFSET, seq + 1u);
    putWord(map, MNM_MUSIC_V1_REQUEST_ID_OFFSET, id);
    putWord(map, MNM_MUSIC_V1_OPERATION_OFFSET, op);
    putWord(map, MNM_MUSIC_V1_TRACK_OFFSET, track);
    putWord(map, MNM_MUSIC_V1_FROM_FRAME_OFFSET, from);
    putWord(map, MNM_MUSIC_V1_TO_FRAME_OFFSET, to);
    putWord(map, MNM_MUSIC_V1_FLAGS_OFFSET, flags);
    putWord(map, MNM_MUSIC_V1_REQUEST_SEQUENCE_OFFSET, seq + 2u);

    for (int i = 0; i < 200; ++i) {
        QCoreApplication::processEvents();
        const quint32 rseq = loadWord(map, MNM_MUSIC_V1_RESPONSE_SEQUENCE_OFFSET);
        if ((rseq & 1u) == 0u && loadWord(map, MNM_MUSIC_V1_RESPONSE_ID_OFFSET) == id)
            return loadWord(map, MNM_MUSIC_V1_RESPONSE_STATUS_OFFSET);
        QThread::msleep(5);
    }
    throw std::runtime_error("MusicBroker timed out waiting for response id " + std::to_string(id));
}

void testMusicBrokerProtocol(const std::filesystem::path& tmpRoot) {
    const auto cdDir = tmpRoot / "cd_catalog";
    createSyntheticCdCatalog(cdDir, 3u); // Tracks 2, 3, 4
    const auto chanPath = tmpRoot / "music.bin";

    mnm::audio::MusicBroker broker;
    // Negative control: invalid catalog root fails cleanly.
    require(!broker.create(QString::fromStdString(chanPath.string()),
                           QString::fromStdString((tmpRoot / "missing_cd").string()), false),
            "MusicBroker rejects missing catalog root");
    require(!broker.lastError().isEmpty(), "Error populated on failed create");

    require(broker.create(QString::fromStdString(chanPath.string()),
                          QString::fromStdString(cdDir.string()), false),
            "MusicBroker created on synthetic catalog");
    require(!broker.create(QString::fromStdString(chanPath.string()),
                           QString::fromStdString(cdDir.string()), false),
            "Second MusicBroker::create while running rejected");

    QFile f(QString::fromStdString(chanPath.string()));
    require(f.open(QIODevice::ReadWrite), "Opened music channel file");
    uchar* map = f.map(0, MNM_MUSIC_V1_SIZE);
    require(map != nullptr, "Mapped music channel");
    require(loadWord(map, MNM_MUSIC_V1_READY_OFFSET) == 1u, "Channel ready");
    require(loadWord(map, MNM_MUSIC_V1_TRACK_COUNT_OFFSET) == 4u, "Track count 1 data + 3 audio");

    quint32 id = 1u;
    require(sendCommand(map, id++, MNM_MUSIC_V1_OPERATION_PING) == MNM_MUSIC_V1_STATUS_OK, "PING");
    require(sendCommand(map, id++, MNM_MUSIC_V1_OPERATION_OPEN) == MNM_MUSIC_V1_STATUS_OK, "OPEN");
    require(sendCommand(map, id++, MNM_MUSIC_V1_OPERATION_STATUS) == MNM_MUSIC_V1_STATUS_OK, "STATUS");
    require(sendCommand(map, id++, MNM_MUSIC_V1_OPERATION_VOLUME, 0, 32768u) == MNM_MUSIC_V1_STATUS_OK,
            "VOLUME");
    require(sendCommand(map, id++, MNM_MUSIC_V1_OPERATION_VOLUME, 0, 70000u) ==
                MNM_MUSIC_V1_STATUS_INVALID,
            "VOLUME > 65535 rejected");
    require(sendCommand(map, id++, MNM_MUSIC_V1_OPERATION_PLAY, 2u, 0u, 0u,
                        MNM_MUSIC_V1_FLAG_LOOP | MNM_MUSIC_V1_FLAG_PAUSED) == MNM_MUSIC_V1_STATUS_OK,
            "PLAY loop+paused");
    require(sendCommand(map, id++, MNM_MUSIC_V1_OPERATION_RESUME) == MNM_MUSIC_V1_STATUS_OK, "RESUME");
    require(sendCommand(map, id++, MNM_MUSIC_V1_OPERATION_PAUSE) == MNM_MUSIC_V1_STATUS_OK, "PAUSE");
    require(sendCommand(map, id++, MNM_MUSIC_V1_OPERATION_SEEK, 0, 5u) == MNM_MUSIC_V1_STATUS_OK,
            "SEEK");
    require(sendCommand(map, id++, MNM_MUSIC_V1_OPERATION_PLAY, 1u) == MNM_MUSIC_V1_STATUS_INVALID,
            "Data track 1 PLAY rejected");
    require(sendCommand(map, id++, MNM_MUSIC_V1_OPERATION_PLAY, 2u, 0u, 0u, 0x80u) ==
                MNM_MUSIC_V1_STATUS_INVALID,
            "Invalid flags rejected");
    require(sendCommand(map, id++, 999u) == MNM_MUSIC_V1_STATUS_INVALID, "Unknown op rejected");

    // Pre-cancelled request ID is ignored/invalid without failing broker.
    const quint32 cancelId = id++;
    putWord(map, MNM_MUSIC_V1_CANCELLED_REQUEST_ID_OFFSET, cancelId);
    require(sendCommand(map, cancelId, MNM_MUSIC_V1_OPERATION_PING) == MNM_MUSIC_V1_STATUS_INVALID,
            "Cancelled request rejected");

    // Active play cancellation triggers cancel event & stop.
    const quint32 activePlayId = id++;
    require(sendCommand(map, activePlayId, MNM_MUSIC_V1_OPERATION_PLAY, 3u, 0u, 0u,
                        MNM_MUSIC_V1_FLAG_LOOP) == MNM_MUSIC_V1_STATUS_OK,
            "PLAY track 3");
    putWord(map, MNM_MUSIC_V1_CANCELLED_REQUEST_ID_OFFSET, activePlayId);
    QThread::msleep(60);
    QCoreApplication::processEvents();

    require(sendCommand(map, id++, MNM_MUSIC_V1_OPERATION_STOP) == MNM_MUSIC_V1_STATUS_OK, "STOP");
    require(sendCommand(map, id++, MNM_MUSIC_V1_OPERATION_CLOSE) == MNM_MUSIC_V1_STATUS_OK, "CLOSE");

    const QJsonObject act = broker.activity();
    require(act.value("requests").toInt() >= 10 && act.value("plays").toInt() >= 2 &&
                act.value("failed_requests").toInt() >= 4,
            "Activity counters populated");

    // Header corruption triggers broker shutdown/ready=0 on next poll.
    map[0] ^= 0xffu;
    for (int i = 0; i < 60 && loadWord(map, MNM_MUSIC_V1_READY_OFFSET) != 0u; ++i)
        QThread::msleep(10);
    require(loadWord(map, MNM_MUSIC_V1_READY_OFFSET) == 0u, "Corrupted magic clears ready");

    f.unmap(map);
    broker.stop();
    require(!broker.activity().value("ready").toBool(), "Post-stop activity reports ready=false");
}

} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    try {
        const auto tmpRoot =
            std::filesystem::temp_directory_path() / "mnm-audio-music-bridge-test";
        std::filesystem::remove_all(tmpRoot);
        std::filesystem::create_directories(tmpRoot);
        testProfileSourceAndWaveSource(tmpRoot);
        testMusicBrokerProtocol(tmpRoot);
        std::filesystem::remove_all(tmpRoot);
        std::cout << "audio-music-bridge-test PASS\n";
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << '\n';
        return 1;
    }
}
