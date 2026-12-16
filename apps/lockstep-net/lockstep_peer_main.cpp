// Cross-platform Qt6::Network standalone PE32 20 Hz lockstep host/peer runner.
// Uses only Qt6::Core + Qt6::Network + pure-native mnm-lockstep-core (zero
// POSIX-only socket APIs, zero Win32 APIs, zero Qt Widgets, zero Wine).

#include "lockstep_transport.hpp"
#include "persistence/snapshot.hpp"
#include "simulation/world.hpp"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>

#include <cstdint>
#include <iostream>
#include <optional>
#include <string>

namespace {

using namespace mnm::game;
using namespace mnm::net;

std::uint32_t fnv1aBytes(const Bytes& bytes) {
    std::uint32_t h = 2166136261u;
    for (std::uint8_t b : bytes) {
        h ^= b;
        h *= 16777619u;
    }
    return h;
}

struct DeterministicPeerWorld {
    World world;
    Handle wizard1;
    Handle wizard2;
    Handle creature1;
    Handle creature2;
    std::uint32_t rngA = 0x13579bdfu;
    std::uint32_t rngB = 0x2468ace0u;
    std::uint32_t spellsCast = 0;

    DeterministicPeerWorld() : world(64) {
        State init = world.state();
        init.map = "lockstep/arena";
        init.navigation = NavigationBinding{{32, 32, 4}, 0x51a7beefULL};
        world.restore(init);

        Entity w1;
        w1.family = Family::creature;
        w1.type = 1;
        w1.owner = 1;
        w1.x = 4;
        w1.y = 4;
        wizard1 = world.spawn(w1);

        Entity w2;
        w2.family = Family::creature;
        w2.type = 1;
        w2.owner = 2;
        w2.x = 20;
        w2.y = 20;
        wizard2 = world.spawn(w2);

        Entity c1;
        c1.family = Family::creature;
        c1.type = 10;
        c1.owner = 1;
        c1.x = 6;
        c1.y = 5;
        c1.motion = CreatureMotion{};
        c1.motion->origin = {c1.x, c1.y, 0};
        c1.motion->destination = {c1.x, c1.y, 0};
        creature1 = world.spawn(c1);

        Entity c2;
        c2.family = Family::creature;
        c2.type = 11;
        c2.owner = 2;
        c2.x = 18;
        c2.y = 19;
        c2.motion = CreatureMotion{};
        c2.motion->origin = {c2.x, c2.y, 0};
        c2.motion->destination = {c2.x, c2.y, 0};
        creature2 = world.spawn(c2);
    }

    std::uint32_t samplePrngWord() const {
        const std::uint32_t snapHash = fnv1aBytes(encodeSnapshot(world.state()));
        return pe32PrngValidationWord(rngA ^ snapHash, rngB);
    }

    void advanceRng() {
        rngA = rngA * 1664525u + 1013904223u;
        rngB = (rngB << 7u) | (rngB >> 25u);
        rngB ^= (rngA >> 3u);
    }

    void applyEvent(const Pe32LockstepEvent& ev) {
        const auto op = static_cast<Pe32LockstepOpcode>(ev.opcode);
        if (op == Pe32LockstepOpcode::BattleOrderMove) {
            const Handle h = (ev.peerSlot == 1u) ? creature1 : creature2;
            Command cmd;
            cmd.operation = Operation::move;
            cmd.subject = h;
            cmd.destination = Point{ev.arg1, ev.arg2, 0};
            world.enqueue(std::move(cmd));
        } else if (op == Pe32LockstepOpcode::SpellCast) {
            ++spellsCast;
            rngA ^= (ev.arg0 * 2654435761u) ^ static_cast<std::uint32_t>(ev.arg1);
        }
    }

    QString snapshotSha256Hex() const {
        const Bytes snap = encodeSnapshot(world.state());
        const QByteArray digest = QCryptographicHash::hash(
            QByteArray(reinterpret_cast<const char*>(snap.data()),
                       static_cast<qsizetype>(snap.size())),
            QCryptographicHash::Sha256);
        return QString::fromLatin1(digest.toHex());
    }
};

int runHost(QCoreApplication& app,
            LockstepNetMode mode,
            const QHostAddress& bindAddr,
            std::uint16_t port,
            int peerCount,
            std::optional<std::uint32_t> dropFrame,
            std::uint8_t dropPeer,
            int timeoutMs) {
    QtLockstepHostServer server(mode);
    for (int s = 1; s <= peerCount; ++s) {
        server.expectPeerSlot(static_cast<std::uint8_t>(s), "Peer" + std::to_string(s));
    }
    if (dropFrame.has_value()) {
        LockstepHostFaultConfig faults;
        faults.dropFrame = dropFrame;
        faults.dropPeerSlot = dropPeer;
        server.setFaultConfig(faults);
    }

    std::string err;
    if (!server.startListening(bindAddr, port, &err)) {
        std::cerr << "Host bind failed: " << err << "\n";
        return 2;
    }

    // Emit machine-readable bound port line immediately for parent process orchestration.
    std::cout << "READY port=" << server.listenPort() << std::endl;

    QTimer watchTimer;
    bool sawStart = false;
    QObject::connect(&server, &QtLockstepHostServer::sessionStarted, &app,
                     [&sawStart]() { sawStart = true; });
    QObject::connect(&watchTimer, &QTimer::timeout, &app, [&]() {
        if (sawStart && server.host().activePeerCount() == 0) {
            app.quit();
        }
    });
    watchTimer.start(20);

    QTimer timeoutTimer;
    timeoutTimer.setSingleShot(true);
    QObject::connect(&timeoutTimer, &QTimer::timeout, &app, [&]() { app.exit(124); });
    timeoutTimer.start(timeoutMs);

    const int rc = app.exec();
    QJsonObject report;
    report["role"] = "host";
    report["mode"] = (mode == LockstepNetMode::Udp) ? "udp" : "tcp";
    report["port"] = static_cast<int>(server.listenPort());
    report["session_started"] = server.host().sessionStarted();
    report["resend_replies"] = static_cast<qint64>(server.host().resendReplyCount());
    report["rx_packets"] = static_cast<qint64>(server.stats().rxPackets);
    report["tx_packets"] = static_cast<qint64>(server.stats().txPackets);
    report["dropped_injected"] = static_cast<qint64>(server.stats().droppedInjectedPackets);
    report["rejected_packets"] = static_cast<qint64>(server.stats().rejectedPackets);
    std::cout << "REPORT "
              << QString::fromUtf8(QJsonDocument(report).toJson(QJsonDocument::Compact)).toStdString()
              << std::endl;
    return rc;
}

int runPeer(QCoreApplication& app,
            LockstepNetMode mode,
            const QHostAddress& hostAddr,
            std::uint16_t port,
            std::uint8_t slot,
            std::uint32_t totalFrames,
            std::int32_t resendDelayMs,
            std::optional<std::uint32_t> corruptPrngFrame,
            int timeoutMs) {
    Pe32NetworkConfig cfg;
    cfg.messageResendDelayMs = resendDelayMs;
    const Pe32LockstepTransport pe32Tx =
        (mode == LockstepNetMode::Tcp) ? Pe32LockstepTransport::TcpIp : Pe32LockstepTransport::IpxLan;

    QtLockstepPeerClient peer(slot, mode, pe32Tx, cfg);
    DeterministicPeerWorld sim;

    std::uint32_t currentFrame = 0;
    std::uint32_t executedFrames = 0;
    bool finished = false;
    bool sentSetup = false;

    auto finishPeer = [&](int exitCode) {
        if (finished) {
            return;
        }
        finished = true;
        peer.stopStallResendWatcher();
        peer.sendDisconnect(currentFrame);
        QTimer::singleShot(30, &app, [&app, exitCode]() { app.exit(exitCode); });
    };

    auto tryPumpFrames = [&]() {
        if (finished || !peer.client().sessionStarted()) {
            return;
        }
        while (currentFrame < totalFrames) {
            if (!peer.canAdvanceFrame(currentFrame)) {
                peer.startStallResendWatcher(currentFrame, 15u);
                return;
            }
            peer.stopStallResendWatcher();

            // Deterministic local inputs per slot.
            if (slot == 1u && currentFrame == 4u) {
                Pe32LockstepEvent mv;
                mv.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::BattleOrderMove);
                mv.peerSlot = 1u;
                mv.arg1 = 10;
                mv.arg2 = 8;
                mv.arg3 = 0;
                peer.queueLocalEvent(mv);
            } else if (slot == 2u && currentFrame == 6u) {
                Pe32LockstepEvent mv;
                mv.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::BattleOrderMove);
                mv.peerSlot = 2u;
                mv.arg1 = 14;
                mv.arg2 = 16;
                mv.arg3 = 0;
                peer.queueLocalEvent(mv);
            } else if (slot == 1u && currentFrame == 10u) {
                Pe32LockstepEvent sp;
                sp.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::SpellCast);
                sp.peerSlot = 1u;
                sp.arg0 = 41u;
                sp.arg1 = 12;
                peer.queueLocalEvent(sp);
            }

            std::uint32_t prngWord = sim.samplePrngWord();
            if (corruptPrngFrame.has_value() && currentFrame == *corruptPrngFrame) {
                prngWord ^= 1u;
            }
            peer.sendFramePacket(currentFrame, prngWord);

            const Pe32FrameExecuteReport rep = peer.executeFrame(
                currentFrame, [&](const Pe32LockstepEvent& ev) { sim.applyEvent(ev); });
            if (rep.status == Pe32FrameExecuteStatus::PrngDesync) {
                finishPeer(0);
                return;
            }
            if (rep.status != Pe32FrameExecuteStatus::Executed) {
                finishPeer(3);
                return;
            }
            if (!peer.client().paused()) {
                (void)sim.world.step();
                sim.advanceRng();
            }
            ++executedFrames;
            ++currentFrame;
        }
        finishPeer(0);
    };

    QObject::connect(&peer, &QtLockstepPeerClient::connected, &app, [&]() {
        if (sentSetup) {
            return;
        }
        sentSetup = true;
        peer.primeInitialLookahead();
        peer.sendSessionSetup("Peer" + std::to_string(slot));
        peer.sendLobbyReady();
    });

    QObject::connect(&peer, &QtLockstepPeerClient::sessionStarted, &app, [&]() {
        if (slot == 1u) {
            peer.sendChatMessage("gl hf");
        }
        tryPumpFrames();
    });
    QObject::connect(&peer, &QtLockstepPeerClient::frameBuffered, &app,
                     [&](quint32) { tryPumpFrames(); });

    std::string err;
    if (!peer.connectToHost(hostAddr, port, &err)) {
        std::cerr << "Peer connect failed: " << err << "\n";
        return 2;
    }

    QTimer timeoutTimer;
    timeoutTimer.setSingleShot(true);
    QObject::connect(&timeoutTimer, &QTimer::timeout, &app, [&]() { finishPeer(124); });
    timeoutTimer.start(timeoutMs);

    const int rc = app.exec();

    QJsonArray chatArr;
    for (const auto& line : peer.client().chatLog()) {
        chatArr.append(QString::fromStdString(line));
    }
    QJsonObject report;
    report["role"] = "peer";
    report["slot"] = static_cast<int>(slot);
    report["mode"] = (mode == LockstepNetMode::Udp) ? "udp" : "tcp";
    report["executed_frames"] = static_cast<qint64>(executedFrames);
    report["spells_cast"] = static_cast<qint64>(sim.spellsCast);
    report["snapshot_sha256"] = sim.snapshotSha256Hex();
    report["resend_requests"] = static_cast<qint64>(peer.client().resendRequestCount());
    report["desynced"] = peer.client().desynced();
    report["diagnostic"] = QString::fromStdString(peer.client().lastDiagnostic());
    report["chat_log"] = chatArr;
    report["rx_packets"] = static_cast<qint64>(peer.stats().rxPackets);
    report["tx_packets"] = static_cast<qint64>(peer.stats().txPackets);
    std::cout << "REPORT "
              << QString::fromUtf8(QJsonDocument(report).toJson(QJsonDocument::Compact)).toStdString()
              << std::endl;
    return rc;
}

} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QCommandLineParser parser;
    parser.setApplicationDescription("Cross-platform Qt6::Network PE32 lockstep host/peer runner");
    parser.addHelpOption();
    parser.addOption({"role", "host or peer", "role", "peer"});
    parser.addOption({"mode", "udp or tcp", "mode", "udp"});
    parser.addOption({"host", "IP address", "host", "127.0.0.1"});
    parser.addOption({"port", "port (0 for ephemeral host)", "port", "0"});
    parser.addOption({"peers", "expected peer count (host)", "peers", "2"});
    parser.addOption({"slot", "peer slot 1..8 (peer)", "slot", "1"});
    parser.addOption({"frames", "frames to execute (peer)", "frames", "40"});
    parser.addOption({"resend-ms", "resend delay ms", "ms", "500"});
    parser.addOption({"drop-frame", "inject drop of authoritative frame N (host)", "frame", "-1"});
    parser.addOption({"drop-peer", "peer slot to drop frame for (host)", "slot", "2"});
    parser.addOption({"corrupt-prng-frame", "corrupt PRNG word on frame N (peer)", "frame", "-1"});
    parser.addOption({"timeout-ms", "overall timeout ms", "ms", "15000"});
    parser.process(app);

    const QString role = parser.value("role").toLower();
    const QString modeStr = parser.value("mode").toLower();
    const LockstepNetMode mode = (modeStr == "tcp") ? LockstepNetMode::Tcp : LockstepNetMode::Udp;
    const QHostAddress addr(parser.value("host"));
    const auto port = static_cast<std::uint16_t>(parser.value("port").toUInt());
    const int timeoutMs = parser.value("timeout-ms").toInt();

    if (role == "host") {
        const int peers = parser.value("peers").toInt();
        const int dropFrameVal = parser.value("drop-frame").toInt();
        const auto dropPeer = static_cast<std::uint8_t>(parser.value("drop-peer").toUInt());
        const std::optional<std::uint32_t> dropFrame =
            (dropFrameVal >= 0) ? std::optional<std::uint32_t>(static_cast<std::uint32_t>(dropFrameVal))
                                : std::nullopt;
        return runHost(app, mode, addr, port, peers, dropFrame, dropPeer, timeoutMs);
    }

    const auto slot = static_cast<std::uint8_t>(parser.value("slot").toUInt());
    const auto frames = static_cast<std::uint32_t>(parser.value("frames").toUInt());
    const auto resendMs = static_cast<std::int32_t>(parser.value("resend-ms").toInt());
    const int corruptVal = parser.value("corrupt-prng-frame").toInt();
    const std::optional<std::uint32_t> corruptFrame =
        (corruptVal >= 0) ? std::optional<std::uint32_t>(static_cast<std::uint32_t>(corruptVal))
                          : std::nullopt;
    return runPeer(app, mode, addr, port, slot, frames, resendMs, corruptFrame, timeoutMs);
}
