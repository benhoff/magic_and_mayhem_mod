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
#include <QStringList>
#include <QTimer>

#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <optional>
#include <string>
#include <utility>
#include <vector>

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
    std::array<Handle, kPe32LockstepMaxPeers + 1> wizards{};
    std::array<Handle, kPe32LockstepMaxPeers + 1> creatures{};
    int peerCount = 2;
    std::uint32_t rngA = 0x13579bdfu;
    std::uint32_t rngB = 0x2468ace0u;
    std::uint32_t spellsCast = 0;

    explicit DeterministicPeerWorld(int peers) : world(128), peerCount(std::clamp(peers, 2, 8)) {
        State init = world.state();
        init.map = "lockstep/arena";
        init.navigation = NavigationBinding{{32, 32, 4}, 0x51a7beefULL};
        world.restore(init);

        for (int s = 1; s <= peerCount; ++s) {
            const int baseX = 4 + ((s - 1) % 4) * 6;
            const int baseY = 4 + ((s - 1) / 4) * 14;
            Entity w;
            w.family = Family::creature;
            w.type = 1;
            w.owner = static_cast<std::uint32_t>(s);
            w.x = baseX;
            w.y = baseY;
            wizards[static_cast<std::size_t>(s)] = world.spawn(w);

            Entity c;
            c.family = Family::creature;
            c.type = static_cast<std::uint32_t>(9 + s);
            c.owner = static_cast<std::uint32_t>(s);
            c.x = baseX + 2;
            c.y = baseY + 1;
            c.motion = CreatureMotion{};
            c.motion->origin = {c.x, c.y, 0};
            c.motion->destination = {c.x, c.y, 0};
            creatures[static_cast<std::size_t>(s)] = world.spawn(c);
        }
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
        if (op == Pe32LockstepOpcode::BattleOrderMove &&
            ev.peerSlot >= 1u && ev.peerSlot <= static_cast<std::uint8_t>(peerCount)) {
            const Handle h = creatures[ev.peerSlot];
            Command cmd;
            cmd.operation = Operation::move;
            cmd.subject = h;
            cmd.destination = Point{ev.arg1, ev.arg2, 0};
            world.enqueue(std::move(cmd));
        } else if (op == Pe32LockstepOpcode::SpellCast) {
            ++spellsCast;
            rngA ^= (ev.arg0 * 2654435761u) ^ static_cast<std::uint32_t>(ev.arg1) ^
                    (static_cast<std::uint32_t>(ev.peerSlot) << 16u);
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

std::vector<std::pair<std::uint32_t, std::uint8_t>> parseDropSpec(const QString& spec) {
    std::vector<std::pair<std::uint32_t, std::uint8_t>> out;
    if (spec.trimmed().isEmpty()) {
        return out;
    }
    const QStringList entries = spec.split(',', Qt::SkipEmptyParts);
    for (const QString& entry : entries) {
        const QStringList parts = entry.trimmed().split(':');
        if (parts.size() != 2) {
            continue;
        }
        bool okF = false;
        bool okP = false;
        const auto f = parts[0].toUInt(&okF);
        const auto p = parts[1].toUInt(&okP);
        if (okF && okP && p >= 1u && p <= kPe32LockstepMaxPeers) {
            out.emplace_back(static_cast<std::uint32_t>(f), static_cast<std::uint8_t>(p));
        }
    }
    return out;
}

int runHost(QCoreApplication& app,
            LockstepNetMode mode,
            const QHostAddress& bindAddr,
            std::uint16_t port,
            int peerCount,
            std::optional<std::uint32_t> dropFrame,
            std::uint8_t dropPeer,
            const std::vector<std::pair<std::uint32_t, std::uint8_t>>& dropSchedule,
            const LockstepWanImpairmentConfig& wan,
            int timeoutMs) {
    QtLockstepHostServer server(mode);
    for (int s = 1; s <= peerCount; ++s) {
        server.expectPeerSlot(static_cast<std::uint8_t>(s), "Peer" + std::to_string(s));
    }
    if (dropFrame.has_value() || !dropSchedule.empty()) {
        LockstepHostFaultConfig faults;
        faults.dropFrame = dropFrame;
        faults.dropPeerSlot = dropPeer;
        faults.dropSchedule = dropSchedule;
        server.setFaultConfig(faults);
    }
    if (wan.enabled) {
        server.setWanImpairment(wan);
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
    std::vector<int> disconnectedSlots;
    QObject::connect(&server, &QtLockstepHostServer::sessionStarted, &app,
                     [&sawStart]() { sawStart = true; });
    QObject::connect(&server, &QtLockstepHostServer::peerDisconnected, &app,
                     [&disconnectedSlots](quint8 slot) {
                         disconnectedSlots.push_back(static_cast<int>(slot));
                     });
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
    QJsonArray dcArr;
    for (int s : disconnectedSlots) {
        dcArr.append(s);
    }
    QJsonObject report;
    report["role"] = "host";
    report["mode"] = (mode == LockstepNetMode::Udp)
                         ? "udp"
                         : (mode == LockstepNetMode::Hybrid ? "hybrid" : "tcp");
    report["port"] = static_cast<int>(server.listenPort());
    report["session_started"] = server.host().sessionStarted();
    report["resend_replies"] = static_cast<qint64>(server.host().resendReplyCount());
    report["rx_packets"] = static_cast<qint64>(server.stats().rxPackets);
    report["tx_packets"] = static_cast<qint64>(server.stats().txPackets);
    report["udp_tx_packets"] = static_cast<qint64>(server.stats().udpTxPackets);
    report["tcp_tx_packets"] = static_cast<qint64>(server.stats().tcpTxPackets);
    report["dropped_injected"] = static_cast<qint64>(server.stats().droppedInjectedPackets);
    report["rejected_packets"] = static_cast<qint64>(server.stats().rejectedPackets);
    report["disconnected_slots"] = dcArr;
    std::cout << "REPORT "
              << QString::fromUtf8(QJsonDocument(report).toJson(QJsonDocument::Compact)).toStdString()
              << std::endl;
    return rc;
}

int runPeer(QCoreApplication& app,
            LockstepNetMode mode,
            const QHostAddress& hostAddr,
            std::uint16_t port,
            int peerCount,
            std::uint8_t slot,
            std::uint32_t totalFrames,
            std::int32_t resendDelayMs,
            std::optional<std::uint32_t> corruptPrngFrame,
            std::optional<std::uint32_t> disconnectFrame,
            std::optional<std::uint32_t> crashFrame,
            int timeoutMs) {
    Pe32NetworkConfig cfg;
    cfg.messageResendDelayMs = resendDelayMs;
    const Pe32LockstepTransport pe32Tx =
        (mode == LockstepNetMode::Tcp) ? Pe32LockstepTransport::TcpIp : Pe32LockstepTransport::IpxLan;

    QtLockstepPeerClient peer(slot, mode, pe32Tx, cfg);
    DeterministicPeerWorld sim(peerCount);

    std::uint32_t currentFrame = 0;
    std::uint32_t executedFrames = 0;
    bool finished = false;
    bool sentSetup = false;

    auto finishPeer = [&](int exitCode, bool sendGracefulDisconnect) {
        if (finished) {
            return;
        }
        finished = true;
        peer.stopStallResendWatcher();
        if (sendGracefulDisconnect) {
            peer.sendDisconnect(currentFrame);
            QTimer::singleShot(30, &app, [&app, exitCode]() { app.exit(exitCode); });
        } else {
            // Abrupt socket teardown WITHOUT sending HostClientDisconnect.
            peer.disconnectFromHost();
            QTimer::singleShot(10, &app, [&app, exitCode]() { app.exit(exitCode); });
        }
    };

    auto tryPumpFrames = [&]() {
        if (finished || !peer.client().sessionStarted()) {
            return;
        }
        while (currentFrame < totalFrames) {
            if (crashFrame.has_value() && currentFrame == *crashFrame) {
                finishPeer(0, /*sendGracefulDisconnect=*/false);
                return;
            }
            if (disconnectFrame.has_value() && currentFrame == *disconnectFrame) {
                finishPeer(0, /*sendGracefulDisconnect=*/true);
                return;
            }
            if (!peer.canAdvanceFrame(currentFrame)) {
                peer.startStallResendWatcher(currentFrame, 15u);
                return;
            }
            peer.stopStallResendWatcher();

            // Deterministic local inputs per slot (valid for 2..8 peers).
            if (currentFrame == static_cast<std::uint32_t>(3u + slot)) {
                Pe32LockstepEvent mv;
                mv.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::BattleOrderMove);
                mv.peerSlot = slot;
                mv.arg1 = 6 + static_cast<std::int32_t>(slot) * 3;
                mv.arg2 = 8 + static_cast<std::int32_t>(slot) * 2;
                mv.arg3 = 0;
                peer.queueLocalEvent(mv);
            } else if (slot == 1u && currentFrame == 10u) {
                Pe32LockstepEvent sp;
                sp.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::SpellCast);
                sp.peerSlot = 1u;
                sp.arg0 = 41u;
                sp.arg1 = 12;
                peer.queueLocalEvent(sp);
            } else if (slot == 3u && currentFrame == 12u) {
                Pe32LockstepEvent sp;
                sp.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::SpellCast);
                sp.peerSlot = 3u;
                sp.arg0 = 71u;
                sp.arg1 = 15;
                peer.queueLocalEvent(sp);
            } else if (slot == 4u && currentFrame == 20u) {
                Pe32LockstepEvent sp;
                sp.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::SpellCast);
                sp.peerSlot = 4u;
                sp.arg0 = 72u;
                sp.arg1 = 18;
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
                finishPeer(0, /*sendGracefulDisconnect=*/true);
                return;
            }
            if (rep.status != Pe32FrameExecuteStatus::Executed) {
                finishPeer(3, /*sendGracefulDisconnect=*/true);
                return;
            }
            if (!peer.client().paused()) {
                (void)sim.world.step();
                sim.advanceRng();
            }
            ++executedFrames;
            ++currentFrame;
        }
        finishPeer(0, /*sendGracefulDisconnect=*/true);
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
    QObject::connect(&timeoutTimer, &QTimer::timeout, &app,
                     [&]() { finishPeer(124, /*sendGracefulDisconnect=*/true); });
    timeoutTimer.start(timeoutMs);

    const int rc = app.exec();

    QJsonArray chatArr;
    for (const auto& line : peer.client().chatLog()) {
        chatArr.append(QString::fromStdString(line));
    }
    QJsonArray droppedArr;
    for (std::uint8_t ds : peer.client().droppedPeers()) {
        droppedArr.append(static_cast<int>(ds));
    }
    QJsonObject report;
    report["role"] = "peer";
    report["slot"] = static_cast<int>(slot);
    report["mode"] = (mode == LockstepNetMode::Udp)
                         ? "udp"
                         : (mode == LockstepNetMode::Hybrid ? "hybrid" : "tcp");
    report["active_data_mode"] =
        (peer.activeDataMode() == LockstepNetMode::Udp) ? "udp" : "tcp";
    report["executed_frames"] = static_cast<qint64>(executedFrames);
    report["spells_cast"] = static_cast<qint64>(sim.spellsCast);
    report["snapshot_sha256"] = sim.snapshotSha256Hex();
    report["resend_requests"] = static_cast<qint64>(peer.client().resendRequestCount());
    report["desynced"] = peer.client().desynced();
    report["diagnostic"] = QString::fromStdString(peer.client().lastDiagnostic());
    report["chat_log"] = chatArr;
    report["dropped_peers"] = droppedArr;
    report["rx_packets"] = static_cast<qint64>(peer.stats().rxPackets);
    report["tx_packets"] = static_cast<qint64>(peer.stats().txPackets);
    report["udp_tx_packets"] = static_cast<qint64>(peer.stats().udpTxPackets);
    report["tcp_tx_packets"] = static_cast<qint64>(peer.stats().tcpTxPackets);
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
    parser.addOption({"mode", "udp, tcp, or hybrid", "mode", "udp"});
    parser.addOption({"host", "IP address", "host", "127.0.0.1"});
    parser.addOption({"port", "port (0 for ephemeral host)", "port", "0"});
    parser.addOption({"peers", "expected peer count (2..8)", "peers", "2"});
    parser.addOption({"slot", "peer slot 1..8 (peer)", "slot", "1"});
    parser.addOption({"frames", "frames to execute (peer)", "frames", "40"});
    parser.addOption({"resend-ms", "resend delay ms", "ms", "500"});
    parser.addOption({"drop-frame", "inject drop of authoritative frame N (host)", "frame", "-1"});
    parser.addOption({"drop-peer", "peer slot to drop frame for (host)", "slot", "2"});
    parser.addOption({"drop-spec", "comma-separated frame:peer drops (host)", "spec", ""});
    parser.addOption({"wan-latency-ms", "WAN one-way latency ms (host)", "ms", "0"});
    parser.addOption({"wan-jitter-ms", "WAN +/- jitter ms (host)", "ms", "0"});
    parser.addOption({"wan-udp-loss-pct", "WAN UDP packet loss % (host)", "pct", "0"});
    parser.addOption({"wan-udp-reorder-pct", "WAN UDP reorder % (host)", "pct", "0"});
    parser.addOption({"wan-seed", "WAN PRNG seed (host)", "seed", "20261228"});
    parser.addOption({"corrupt-prng-frame", "corrupt PRNG word on frame N (peer)", "frame", "-1"});
    parser.addOption({"disconnect-frame", "cleanly disconnect at frame N (peer)", "frame", "-1"});
    parser.addOption({"crash-frame", "abruptly close socket at frame N (peer)", "frame", "-1"});
    parser.addOption({"timeout-ms", "overall timeout ms", "ms", "15000"});
    parser.process(app);

    const QString role = parser.value("role").toLower();
    const QString modeStr = parser.value("mode").toLower();
    const LockstepNetMode mode = (modeStr == "tcp")
                                     ? LockstepNetMode::Tcp
                                     : (modeStr == "hybrid" ? LockstepNetMode::Hybrid
                                                            : LockstepNetMode::Udp);
    const QHostAddress addr(parser.value("host"));
    const auto port = static_cast<std::uint16_t>(parser.value("port").toUInt());
    const int peers = parser.value("peers").toInt();
    const int timeoutMs = parser.value("timeout-ms").toInt();

    if (role == "host") {
        const int dropFrameVal = parser.value("drop-frame").toInt();
        const auto dropPeer = static_cast<std::uint8_t>(parser.value("drop-peer").toUInt());
        const std::optional<std::uint32_t> dropFrame =
            (dropFrameVal >= 0) ? std::optional<std::uint32_t>(static_cast<std::uint32_t>(dropFrameVal))
                                : std::nullopt;
        const auto dropSchedule = parseDropSpec(parser.value("drop-spec"));
        LockstepWanImpairmentConfig wan;
        wan.baseLatencyMs = parser.value("wan-latency-ms").toUInt();
        wan.jitterMs = parser.value("wan-jitter-ms").toUInt();
        wan.udpPacketLossPct = parser.value("wan-udp-loss-pct").toDouble();
        wan.udpReorderPct = parser.value("wan-udp-reorder-pct").toDouble();
        wan.seed = parser.value("wan-seed").toUInt();
        wan.enabled = (wan.baseLatencyMs > 0u || wan.jitterMs > 0u ||
                       wan.udpPacketLossPct > 0.0 || wan.udpReorderPct > 0.0);
        return runHost(app, mode, addr, port, peers, dropFrame, dropPeer, dropSchedule, wan,
                       timeoutMs);
    }

    const auto slot = static_cast<std::uint8_t>(parser.value("slot").toUInt());
    const auto frames = static_cast<std::uint32_t>(parser.value("frames").toUInt());
    const auto resendMs = static_cast<std::int32_t>(parser.value("resend-ms").toInt());
    const int corruptVal = parser.value("corrupt-prng-frame").toInt();
    const int disconnectVal = parser.value("disconnect-frame").toInt();
    const int crashVal = parser.value("crash-frame").toInt();
    const std::optional<std::uint32_t> corruptFrame =
        (corruptVal >= 0) ? std::optional<std::uint32_t>(static_cast<std::uint32_t>(corruptVal))
                          : std::nullopt;
    const std::optional<std::uint32_t> disconnectFrame =
        (disconnectVal >= 0) ? std::optional<std::uint32_t>(static_cast<std::uint32_t>(disconnectVal))
                             : std::nullopt;
    const std::optional<std::uint32_t> crashFrame =
        (crashVal >= 0) ? std::optional<std::uint32_t>(static_cast<std::uint32_t>(crashVal))
                        : std::nullopt;
    return runPeer(app, mode, addr, port, peers, slot, frames, resendMs, corruptFrame,
                   disconnectFrame, crashFrame, timeoutMs);
}
