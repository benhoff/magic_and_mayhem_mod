#include "dedicated_server.hpp"
#include "lan_discovery.hpp"
#include "lockstep_transport.hpp"
#include "nat_port_mapper.hpp"
#include "relay_server.hpp"
#include "persistence/snapshot.hpp"
#include "simulation/world.hpp"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <QUdpSocket>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

namespace {

using namespace mnm::game;
using namespace mnm::net;

void require(bool cond, const std::string& msg) {
    if (!cond) {
        std::cerr << "qt-lockstep-transport-test FAIL: " << msg << "\n";
        std::abort();
    }
}

std::uint32_t fnv1aBytes(const Bytes& bytes) {
    std::uint32_t h = 2166136261u;
    for (std::uint8_t b : bytes) {
        h ^= b;
        h *= 16777619u;
    }
    return h;
}

bool waitUntil(const std::function<bool()>& pred, int timeoutMs = 5000) {
    QElapsedTimer timer;
    timer.start();
    while (!pred()) {
        if (timer.elapsed() > timeoutMs) {
            return false;
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    }
    return true;
}

struct TestPeerSim {
    World world;
    Handle creature1;
    Handle creature2;
    std::uint32_t rngA = 0x13579bdfu;
    std::uint32_t rngB = 0x2468ace0u;
    std::uint32_t spellsCast = 0;

    TestPeerSim() : world(64) {
        State st = world.state();
        st.map = "lockstep/qt-test";
        st.navigation = NavigationBinding{{32, 32, 4}, 0x51a7beefULL};
        world.restore(st);

        Entity c1;
        c1.family = Family::creature;
        c1.type = 10;
        c1.owner = 1;
        c1.x = 5;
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
        c2.y = 18;
        c2.motion = CreatureMotion{};
        c2.motion->origin = {c2.x, c2.y, 0};
        c2.motion->destination = {c2.x, c2.y, 0};
        creature2 = world.spawn(c2);
    }

    std::uint32_t samplePrng() const {
        return pe32PrngValidationWord(rngA ^ fnv1aBytes(encodeSnapshot(world.state())), rngB);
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
};

void testTcpFramingHelpers() {
    Pe32LockstepPacket p1;
    p1.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::HostChatBroadcast);
    p1.senderSlot = 1u;
    p1.sequence = 7u;
    p1.text = "cross-platform qt tcp framing";

    Pe32LockstepPacket p2;
    p2.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::LockstepFrame);
    p2.senderSlot = 0u;
    p2.targetFrame = 42u;
    p2.sequence = 8u;

    QByteArray stream;
    require(appendTcpFramedLockstepPacket(p1, stream), "encode p1");
    require(appendTcpFramedLockstepPacket(p2, stream), "encode p2");

    // Feed byte-by-byte to prove split-stream reassembly.
    QByteArray rx;
    std::vector<Pe32LockstepPacket> decoded;
    for (qsizetype i = 0; i < stream.size(); ++i) {
        rx.append(stream.at(i));
        Pe32LockstepPacket out;
        const TcpPopStatus st = tryPopTcpFramedLockstepPacket(rx, out);
        require(st != TcpPopStatus::ProtocolError, "split stream must not error");
        if (st == TcpPopStatus::Decoded) {
            decoded.push_back(out);
        }
    }
    require(decoded.size() == 2u && decoded[0] == p1 && decoded[1] == p2,
            "byte-by-byte TCP framing round-trip");

    // Oversized length prefix (>1024 B) fails closed.
    QByteArray oversized;
    oversized.append(static_cast<char>(0x04));
    oversized.append(static_cast<char>(0x01)); // 1025 bytes
    Pe32LockstepPacket bad;
    std::string err;
    require(tryPopTcpFramedLockstepPacket(oversized, bad, &err) == TcpPopStatus::ProtocolError,
            "oversized >1024 B TCP frame rejected");
}

void runTwoPeerMatch(LockstepNetMode mode,
                     bool dropFrame15ForPeer2,
                     bool corruptPrngFrame12) {
    QtLockstepHostServer host(mode);
    require(host.expectPeerSlot(1u, "Cornelius"), "register peer 1");
    require(host.expectPeerSlot(2u, "Rival"), "register peer 2");
    if (dropFrame15ForPeer2) {
        LockstepHostFaultConfig faults;
        faults.dropFrame = 15u;
        faults.dropPeerSlot = 2u;
        host.setFaultConfig(faults);
    }
    std::string err;
    require(host.startListening(QHostAddress::LocalHost, 0, &err),
            "host startListening: " + err);
    require(host.listenPort() > 0u, "ephemeral port assigned");

    Pe32NetworkConfig cfg;
    cfg.messageResendDelayMs = 100; // fast deterministic resend for test latency
    const Pe32LockstepTransport pe32Tx =
        (mode == LockstepNetMode::Tcp) ? Pe32LockstepTransport::TcpIp : Pe32LockstepTransport::IpxLan;

    QtLockstepPeerClient p1(1u, mode, pe32Tx, cfg);
    QtLockstepPeerClient p2(2u, mode, pe32Tx, cfg);
    require(p1.connectToHost(QHostAddress::LocalHost, host.listenPort()), "p1 connect");
    require(p2.connectToHost(QHostAddress::LocalHost, host.listenPort()), "p2 connect");
    require(waitUntil([&]() { return p1.isConnected() && p2.isConnected(); }),
            "both peers connected");

    int boundPeers = 0;
    QObject::connect(&host, &QtLockstepHostServer::peerEndpointBound,
                     [&](quint8) { ++boundPeers; });

    p1.primeInitialLookahead();
    p2.primeInitialLookahead();
    require(p1.sendSessionSetup("Cornelius"), "p1 setup");
    require(p2.sendSessionSetup("Rival"), "p2 setup");
    require(waitUntil([&]() { return boundPeers == 2; }),
            "both peer endpoints bound on host");
    require(p1.sendChatMessage("Ready for battle"), "p1 chat");
    require(p1.sendLobbyReady(), "p1 ready");
    require(p2.sendLobbyReady(), "p2 ready");

    require(waitUntil([&]() {
                return host.host().sessionStarted() && p1.client().sessionStarted() &&
                       p2.client().sessionStarted() && !p1.client().chatLog().empty() &&
                       !p2.client().chatLog().empty();
            }),
            "session started & chat broadcast over real Qt socket");

    require(p1.client().chatLog().front() == "[Cornelius]: Ready for battle" &&
                p2.client().chatLog().front() == "[Cornelius]: Ready for battle",
            "formatted chat matches on both peers");

    TestPeerSim sim1;
    TestPeerSim sim2;
    const std::uint32_t kTotalFrames = 32u;
    std::uint32_t f1 = 0u;
    std::uint32_t f2 = 0u;

    while (f1 < kTotalFrames || f2 < kTotalFrames) {
        if (f1 < kTotalFrames && p1.canAdvanceFrame(f1)) {
            if (f1 == 4u) {
                Pe32LockstepEvent mv;
                mv.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::BattleOrderMove);
                mv.peerSlot = 1u;
                mv.arg1 = 10;
                mv.arg2 = 8;
                mv.arg3 = 0;
                p1.queueLocalEvent(mv);
            } else if (f1 == 8u && mode == LockstepNetMode::Tcp) {
                Pe32LockstepEvent pauseEv;
                pauseEv.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::LockstepPause);
                pauseEv.peerSlot = 1u;
                p1.queueLocalEvent(pauseEv);
            } else if (f1 == 11u && mode == LockstepNetMode::Tcp) {
                Pe32LockstepEvent resumeEv;
                resumeEv.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::LockstepResume);
                resumeEv.peerSlot = 1u;
                p1.queueLocalEvent(resumeEv);
            }
            require(p1.sendFramePacket(f1, sim1.samplePrng()), "p1 send frame");
            const auto rep1 = p1.executeFrame(f1, [&](const Pe32LockstepEvent& ev) { sim1.applyEvent(ev); });
            if (corruptPrngFrame12 && rep1.status == Pe32FrameExecuteStatus::PrngDesync) {
                require(rep1.diagnostic == kPe32LockstepPrngDesyncMessage, "p1 exact desync diagnostic");
                break;
            }
            require(rep1.status == Pe32FrameExecuteStatus::Executed, "p1 executed");
            if (!p1.client().paused()) {
                (void)sim1.world.step();
                sim1.advanceRng();
            }
            ++f1;
        }

        if (f2 < kTotalFrames) {
            if (p2.canAdvanceFrame(f2)) {
                p2.stopStallResendWatcher();
                if (f2 == 6u) {
                    Pe32LockstepEvent sp;
                    sp.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::SpellCast);
                    sp.peerSlot = 2u;
                    sp.arg0 = 41u;
                    sp.arg1 = 10;
                    p2.queueLocalEvent(sp);
                }
                std::uint32_t prng2 = sim2.samplePrng();
                if (corruptPrngFrame12 && f2 == 12u) {
                    prng2 ^= 1u;
                }
                require(p2.sendFramePacket(f2, prng2), "p2 send frame");
                const auto rep2 = p2.executeFrame(f2, [&](const Pe32LockstepEvent& ev) { sim2.applyEvent(ev); });
                if (corruptPrngFrame12 && rep2.status == Pe32FrameExecuteStatus::PrngDesync) {
                    require(rep2.diagnostic == kPe32LockstepPrngDesyncMessage, "p2 exact desync diagnostic");
                    break;
                }
                require(rep2.status == Pe32FrameExecuteStatus::Executed, "p2 executed");
                if (!p2.client().paused()) {
                    (void)sim2.world.step();
                    sim2.advanceRng();
                }
                ++f2;
            } else {
                p2.startStallResendWatcher(f2, 15u);
            }
        }

        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    }

    if (corruptPrngFrame12) {
        require(p1.client().desynced() || p2.client().desynced(),
                "PRNG corruption negative control must trigger desync over real socket");
        return;
    }

    require(f1 == kTotalFrames && f2 == kTotalFrames, "both peers completed all frames");
    const Bytes snap1 = encodeSnapshot(sim1.world.state());
    const Bytes snap2 = encodeSnapshot(sim2.world.state());
    require(snap1 == snap2, "World snapshots must be byte-identical across Qt network match");
    require(sim1.spellsCast == 1u && sim2.spellsCast == 1u, "spell event executed on both peers");

    if (dropFrame15ForPeer2) {
        require(host.stats().droppedInjectedPackets == 1u, "host injected exactly 1 drop");
        require(p2.client().resendRequestCount() >= 1u && host.host().resendReplyCount() >= 1u,
                "peer 2 recovered dropped frame 15 via real opcode 19 resend over UDP");
    }
}

void testMalformedUdpRejection() {
    QtLockstepHostServer host(LockstepNetMode::Udp);
    require(host.startListening(QHostAddress::LocalHost, 0), "host udp listen");
    QUdpSocket rogue;
    const QByteArray junk("NOT_MNL1_GARBAGE", 16);
    require(rogue.writeDatagram(junk, QHostAddress::LocalHost, host.listenPort()) == junk.size(),
            "send malformed datagram");
    require(waitUntil([&]() { return host.stats().rejectedPackets == 1u; }),
            "host rejected malformed UDP datagram cleanly");
}

void testThreePeerTcpCrashAndMalformedPeerKickRecovery() {
    QtLockstepHostServer host(LockstepNetMode::Tcp);
    require(host.expectPeerSlot(1u, "HostWiz"), "register p1");
    require(host.expectPeerSlot(2u, "AllyWiz"), "register p2");
    require(host.expectPeerSlot(3u, "CrashWiz"), "register p3");
    std::string err;
    require(host.startListening(QHostAddress::LocalHost, 0, &err), "tcp host listen: " + err);

    Pe32NetworkConfig cfg;
    cfg.messageResendDelayMs = 100;
    QtLockstepPeerClient p1(1u, LockstepNetMode::Tcp, Pe32LockstepTransport::TcpIp, cfg);
    QtLockstepPeerClient p2(2u, LockstepNetMode::Tcp, Pe32LockstepTransport::TcpIp, cfg);
    QtLockstepPeerClient p3(3u, LockstepNetMode::Tcp, Pe32LockstepTransport::TcpIp, cfg);
    require(p1.connectToHost(QHostAddress::LocalHost, host.listenPort()), "p1 connect");
    require(p2.connectToHost(QHostAddress::LocalHost, host.listenPort()), "p2 connect");
    require(p3.connectToHost(QHostAddress::LocalHost, host.listenPort()), "p3 connect");
    require(waitUntil([&]() { return p1.isConnected() && p2.isConnected() && p3.isConnected(); }),
            "all 3 TCP peers connected");

    std::vector<std::uint8_t> disconnectedSlots;
    QObject::connect(&host, &QtLockstepHostServer::peerDisconnected,
                     [&](quint8 s) { disconnectedSlots.push_back(static_cast<std::uint8_t>(s)); });

    p1.primeInitialLookahead();
    p2.primeInitialLookahead();
    p3.primeInitialLookahead();
    require(p1.sendSessionSetup("HostWiz") && p2.sendSessionSetup("AllyWiz") &&
                p3.sendSessionSetup("CrashWiz"),
            "3-peer setup");
    require(p1.sendLobbyReady() && p2.sendLobbyReady() && p3.sendLobbyReady(), "3-peer ready");
    require(waitUntil([&]() {
                return host.host().sessionStarted() && p1.client().sessionStarted() &&
                       p2.client().sessionStarted() && p3.client().sessionStarted();
            }),
            "3-peer TCP session started");

    // Also open a 4th rogue TCP socket that sends an oversized >1024 B length header and gets kicked.
    QTcpSocket rogue;
    rogue.connectToHost(QHostAddress::LocalHost, host.listenPort());
    require(waitUntil([&]() { return rogue.state() == QAbstractSocket::ConnectedState; }),
            "rogue TCP connected");
    QByteArray badFrame;
    badFrame.append(static_cast<char>(0x04));
    badFrame.append(static_cast<char>(0x01)); // 1025 > 1024 B cap
    rogue.write(badFrame);
    rogue.flush();
    require(waitUntil([&]() { return host.stats().rejectedPackets == 1u; }),
            "host rejected oversized TCP frame from rogue");

    TestPeerSim sim1, sim2, sim3;
    std::uint32_t f1 = 0u, f2 = 0u, f3 = 0u;
    const std::uint32_t kTotalFrames = 30u;
    bool p3Crashed = false;

    while (f1 < kTotalFrames || f2 < kTotalFrames) {
        if (f1 < kTotalFrames && p1.canAdvanceFrame(f1)) {
            require(p1.sendFramePacket(f1, sim1.samplePrng()), "p1 send");
            const auto r1 = p1.executeFrame(f1, [&](const Pe32LockstepEvent& ev) { sim1.applyEvent(ev); });
            require(r1.status == Pe32FrameExecuteStatus::Executed, "p1 exec");
            (void)sim1.world.step();
            sim1.advanceRng();
            ++f1;
        }
        if (f2 < kTotalFrames && p2.canAdvanceFrame(f2)) {
            require(p2.sendFramePacket(f2, sim2.samplePrng()), "p2 send");
            const auto r2 = p2.executeFrame(f2, [&](const Pe32LockstepEvent& ev) { sim2.applyEvent(ev); });
            require(r2.status == Pe32FrameExecuteStatus::Executed, "p2 exec");
            (void)sim2.world.step();
            sim2.advanceRng();
            ++f2;
        }
        if (!p3Crashed && f3 < kTotalFrames && p3.canAdvanceFrame(f3)) {
            if (f3 == 10u) {
                // Abrupt socket teardown without sending HostClientDisconnect!
                p3.disconnectFromHost();
                p3Crashed = true;
            } else {
                require(p3.sendFramePacket(f3, sim3.samplePrng()), "p3 send");
                const auto r3 = p3.executeFrame(f3, [&](const Pe32LockstepEvent& ev) { sim3.applyEvent(ev); });
                require(r3.status == Pe32FrameExecuteStatus::Executed, "p3 exec");
                (void)sim3.world.step();
                sim3.advanceRng();
                ++f3;
            }
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    }

    require(f1 == kTotalFrames && f2 == kTotalFrames, "surviving peers finished without deadlock");
    require(encodeSnapshot(sim1.world.state()) == encodeSnapshot(sim2.world.state()),
            "surviving TCP peers produced byte-identical snapshots after Peer 3 crash");
    require(p1.client().droppedPeers().count(3u) == 1u &&
                p2.client().droppedPeers().count(3u) == 1u,
            "surviving peers recorded PlayerDrop(3)");
    require(std::find(disconnectedSlots.begin(), disconnectedSlots.end(), 3u) !=
                disconnectedSlots.end(),
            "host emitted peerDisconnected(3) on abrupt TCP crash");
}

void testServerHardeningAndTelemetry() {
    // 1. recommendedLockstepDelayFramesForRttMs bounds & progression.
    require(recommendedLockstepDelayFramesForRttMs(0u) == 2, "0ms RTT -> 2 frames");
    require(recommendedLockstepDelayFramesForRttMs(25u) == 3, "25ms RTT -> 3 frames");
    require(recommendedLockstepDelayFramesForRttMs(60u) == 4, "60ms RTT -> 4 frames");
    require(recommendedLockstepDelayFramesForRttMs(150u) == 5, "150ms RTT -> 5 frames");
    require(recommendedLockstepDelayFramesForRttMs(999u) == kPe32MaxMessageDelayFrames,
            "high RTT clamped to max delay frames");

    // 2. Large outgoing event batch (>20 events) spills cleanly across ticks without exceeding 1024B.
    {
        Pe32NetworkConfig cfg;
        cfg.messageDelayFramesNet = 2;
        Pe32LockstepClient batchClient(1u, Pe32LockstepTransport::TcpIp, cfg);
        for (std::uint32_t u = 0u; u < 35u; ++u) {
            Pe32LockstepEvent mv;
            mv.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::BattleOrderMove);
            mv.arg0 = u;
            mv.arg1 = 10;
            mv.arg2 = 12;
            require(batchClient.queueLocalEvent(mv), "queue move event");
        }
        const auto pkt0 = batchClient.buildClientFramePacket(0u, 0x1111u);
        const auto pkt1 = batchClient.buildClientFramePacket(1u, 0x2222u);
        std::vector<std::uint8_t> enc0, enc1;
        require(encodeLockstepPacket(pkt0, enc0) && enc0.size() <= kPe32LockstepFrameBufferBytes,
                "pkt0 fits in 1024B");
        require(encodeLockstepPacket(pkt1, enc1) && enc1.size() <= kPe32LockstepFrameBufferBytes,
                "pkt1 fits in 1024B");
        // 1 PRNG + 20 moves in pkt0; 1 PRNG + 15 moves in pkt1.
        require(pkt0.events.size() == 21u, "pkt0 capped to 20 commands + 1 PRNG");
        require(pkt1.events.size() == 16u, "pkt1 carries remaining 15 commands + 1 PRNG");
    }

    // 3. Slot-spoofing rejection, RTT ping/pong, WAIT peer mask, client SessionControl,
    //    TCP rx buffer overflow cap, and inactivity timeout watchdog.
    QtLockstepHostServer host(LockstepNetMode::Tcp);
    host.expectPeerSlot(1u, "HostWiz");
    host.expectPeerSlot(2u, "GuestWiz");
    std::string err;
    require(host.startListening(QHostAddress::LocalHost, 0, &err), "hardening host bind");

    QString lastPeerControl;
    quint8 lastControlSlot = 0;
    QObject::connect(&host, &QtLockstepHostServer::peerSessionControl,
                     [&](quint8 slot, const QString& txt) {
                         lastControlSlot = slot;
                         lastPeerControl = txt;
                     });

    Pe32NetworkConfig cfg;
    cfg.messageDelayFramesNet = 2;
    cfg.messageResendDelayMs = 60;
    QtLockstepPeerClient p1(1u, LockstepNetMode::Tcp, Pe32LockstepTransport::TcpIp, cfg);
    QtLockstepPeerClient p2(2u, LockstepNetMode::Tcp, Pe32LockstepTransport::TcpIp, cfg);
    require(p1.setDelayFrames(2) && p2.setDelayFrames(2), "setDelayFrames before prime");
    p1.setHeartbeatIntervalMs(100u);
    p2.setHeartbeatIntervalMs(100u);

    require(p1.connectToHost(QHostAddress::LocalHost, host.listenPort(), &err), "p1 connect");
    require(p2.connectToHost(QHostAddress::LocalHost, host.listenPort(), &err), "p2 connect");
    require(waitUntil([&]() { return p1.isConnected() && p2.isConnected(); }), "both connected");

    require(p1.sendSessionSetup("HostWiz") && p2.sendSessionSetup("GuestWiz"), "setup");
    require(waitUntil([&]() {
                return p1.lastRttMs().has_value() && p2.lastRttMs().has_value();
            }),
            "RTT ping/pong populated on both peers");
    require(p2.sendPing(), "second ping relays client RTT to host");
    require(waitUntil([&]() { return host.peerRttMs(2u).has_value(); }),
            "host recorded peer 2 RTT");

    // Client -> Host SessionControl JSON relay + Host -> Peer targeted control.
    QString p2ControlRx;
    QObject::connect(&p2, &QtLockstepPeerClient::sessionControlReceived,
                     [&](const QString& txt) { p2ControlRx = txt; });
    require(p2.sendSessionControl("{\"k\":\"hello\",\"pv\":2}"), "p2 hello");
    require(waitUntil([&]() { return lastControlSlot == 2u && lastPeerControl.contains("hello"); }),
            "host received client session control");
    require(host.sendSessionControlToPeer(2u, "{\"k\":\"ack\"}"), "host targeted control");
    require(waitUntil([&]() { return p2ControlRx == QStringLiteral("{\"k\":\"ack\"}"); }),
            "p2 received targeted session control");

    // Slot-spoofing: Peer 2 tries to send HostClientDisconnect claiming senderSlot=1.
    const auto rejectedBefore = host.stats().rejectedPackets;
    Pe32LockstepPacket spoofDc;
    spoofDc.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::HostClientDisconnect);
    spoofDc.senderSlot = 1u;
    require(p2.sendPacket(spoofDc), "send spoofed disconnect");
    require(waitUntil([&]() { return host.stats().rejectedPackets > rejectedBefore; }),
            "host rejected spoofed senderSlot from bound socket");
    require(host.host().isPeerConnected(1u), "Peer 1 remains connected after spoof attempt");

    // Unbound rogue socket trying to hijack slot 1 or disconnect slot 1 must be rejected.
    QTcpSocket hijack;
    hijack.connectToHost(QHostAddress::LocalHost, host.listenPort());
    require(waitUntil([&]() { return hijack.state() == QAbstractSocket::ConnectedState; }),
            "hijack socket connected");
    QByteArray spoofBytes;
    require(appendTcpFramedLockstepPacket(spoofDc, spoofBytes), "frame unbound spoof");
    const auto rejBeforeUnbound = host.stats().rejectedPackets;
    hijack.write(spoofBytes);
    hijack.flush();
    require(waitUntil([&]() { return host.stats().rejectedPackets > rejBeforeUnbound; }),
            "host rejected unbound socket disconnect spoof");
    require(host.host().isPeerConnected(1u), "Peer 1 still connected");

    // TCP rx buffer overflow (> 16 KiB) kicks rogue socket cleanly.
    const auto rejBeforeFlood = host.stats().rejectedPackets;
    QByteArray flood(static_cast<qsizetype>(kMaxTcpRxBufferBytes + 64u), 'A');
    hijack.write(flood);
    hijack.flush();
    require(waitUntil([&]() {
                return host.stats().rejectedPackets > rejBeforeFlood &&
                       hijack.state() == QAbstractSocket::UnconnectedState;
            }),
            "host disconnected TCP rx buffer flooder");

    // Start session and test WAIT peer bitmask when Peer 2 stalls.
    p1.primeInitialLookahead();
    p2.primeInitialLookahead();
    require(p1.sendLobbyReady() && p2.sendLobbyReady(), "ready");
    require(waitUntil([&]() {
                return host.host().sessionStarted() && p1.client().sessionStarted() &&
                       p2.client().sessionStarted();
            }),
            "session started");

    // Peer 1 sends frames 0, 1, 2 (targeting 2, 3, 4); Peer 2 sends nothing -> frame 2 missing Peer 2.
    require(p1.sendFramePacket(0u, 0x10u), "p1 sends frame 0 -> target 2");
    require(p1.pollAndSendResendIfStalled(2u, 120u), "p1 polls resend on stalled frame 2");
    require(waitUntil([&]() { return (p1.waitingPeerMask() & (1u << 1u)) != 0u; }),
            "p1 notified that host is waiting on Peer 2 (bit 1)");

    // Peer 2 stops sending heartbeats -> host inactivity watchdog kicks Peer 2 and emits PlayerDrop(2).
    bool p2TimedOut = false;
    QObject::connect(&host, &QtLockstepHostServer::peerTimedOut, [&](quint8 slot) {
        if (slot == 2u) {
            p2TimedOut = true;
        }
    });
    p2.setHeartbeatIntervalMs(0u);
    host.setPeerInactivityTimeoutMs(220u);
    require(waitUntil([&]() {
                return p2TimedOut && p1.client().droppedPeers().count(2u) == 1u &&
                       p1.canAdvanceFrame(2u);
            }, 3000),
            "inactivity watchdog timed out silent Peer 2 and unblocked Peer 1 frame 2");
}

void testDynamicSlotsKickAndRematch() {
    // 1. Bind on AnyIPv4 (0.0.0.0) with dynamic slot range 2..4.
    QtLockstepHostServer host(LockstepNetMode::Tcp);
    host.expectPeerSlot(1u, "HostWiz");
    host.setDynamicSlotRange(2u, 4u);
    std::string err;
    require(host.startListening(QHostAddress::AnyIPv4, 0, &err), "AnyIPv4 bind");

    Pe32NetworkConfig cfg;
    cfg.messageDelayFramesNet = 2;
    QtLockstepPeerClient p1(1u, LockstepNetMode::Tcp, Pe32LockstepTransport::TcpIp, cfg);
    QtLockstepPeerClient g1(0u, LockstepNetMode::Tcp, Pe32LockstepTransport::TcpIp, cfg);
    QtLockstepPeerClient g2(0u, LockstepNetMode::Tcp, Pe32LockstepTransport::TcpIp, cfg);
    QtLockstepPeerClient g3(0u, LockstepNetMode::Tcp, Pe32LockstepTransport::TcpIp, cfg);
    QtLockstepPeerClient overflow(0u, LockstepNetMode::Tcp, Pe32LockstepTransport::TcpIp, cfg);

    QString g2Reject, overflowReject;
    QObject::connect(&g2, &QtLockstepPeerClient::sessionControlReceived,
                     [&](const QString& txt) { g2Reject = txt; });
    QObject::connect(&overflow, &QtLockstepPeerClient::sessionControlReceived,
                     [&](const QString& txt) { overflowReject = txt; });

    require(p1.connectToHost(QHostAddress::LocalHost, host.listenPort(), &err), "p1 connect");
    require(waitUntil([&]() { return p1.isConnected(); }), "p1 connected");
    require(p1.sendSessionSetup("HostWiz"), "p1 setup");

    require(g1.connectToHost(QHostAddress::LocalHost, host.listenPort(), &err), "g1 connect");
    require(waitUntil([&]() { return g1.isConnected(); }), "g1 connected");
    require(g1.sendSessionSetup("GuestOne"), "g1 dynamic setup");
    require(waitUntil([&]() { return g1.peerSlot() == 2u; }), "g1 assigned slot 2");

    require(g2.connectToHost(QHostAddress::LocalHost, host.listenPort(), &err), "g2 connect");
    require(waitUntil([&]() { return g2.isConnected(); }), "g2 connected");
    require(g2.sendSessionSetup("GuestTwo"), "g2 dynamic setup");
    require(waitUntil([&]() { return g2.peerSlot() == 3u; }), "g2 assigned slot 3");

    require(g3.connectToHost(QHostAddress::LocalHost, host.listenPort(), &err), "g3 connect");
    require(waitUntil([&]() { return g3.isConnected(); }), "g3 connected");
    require(g3.sendSessionSetup("GuestThree"), "g3 dynamic setup");
    require(waitUntil([&]() { return g3.peerSlot() == 4u; }), "g3 assigned slot 4");

    // 5th player rejected because lobby (slots 2..4) is full.
    require(overflow.connectToHost(QHostAddress::LocalHost, host.listenPort(), &err),
            "overflow connect");
    require(waitUntil([&]() { return overflow.isConnected(); }), "overflow connected");
    require(overflow.sendSessionSetup("ExtraGuest"), "overflow setup");
    require(waitUntil([&]() {
                return overflowReject.contains("Lobby is full") && !overflow.isConnected();
            }),
            "5th peer rejected with Lobby is full");

    // Kick GuestTwo (slot 3) -> receives reject & disconnects, freeing slot 3.
    require(host.kickPeer(3u, "Removed by Host"), "kick slot 3");
    require(waitUntil([&]() {
                return g2Reject.contains("Removed by Host") && !g2.isConnected() &&
                       !host.host().isPeerConnected(3u);
            }),
            "kicked peer received reject and disconnected");

    // New peer joins and reuses freed slot 3.
    QtLockstepPeerClient g2Rejoin(0u, LockstepNetMode::Tcp, Pe32LockstepTransport::TcpIp, cfg);
    require(g2Rejoin.connectToHost(QHostAddress::LocalHost, host.listenPort(), &err),
            "rejoin connect");
    require(waitUntil([&]() { return g2Rejoin.isConnected(); }), "rejoin connected");
    require(g2Rejoin.sendSessionSetup("GuestTwoB"), "rejoin setup");
    require(waitUntil([&]() { return g2Rejoin.peerSlot() == 3u; }), "rejoin reused slot 3");

    // Disconnect g3 and g2Rejoin so we run a clean 2-match rematch between p1 and g1.
    g3.sendDisconnect(0u);
    g2Rejoin.sendDisconnect(0u);
    require(waitUntil([&]() { return host.host().activePeerCount() == 2u; }),
            "2 active peers remaining");

    auto runMatch = [&](std::uint32_t frames) {
        p1.primeInitialLookahead();
        g1.primeInitialLookahead();
        require(p1.sendLobbyReady() && g1.sendLobbyReady(), "rematch ready");
        require(waitUntil([&]() {
                    return host.host().sessionStarted() && p1.client().sessionStarted() &&
                           g1.client().sessionStarted();
                }),
                "match started");
        TestPeerSim s1, s2;
        std::uint32_t f1 = 0u, f2 = 0u;
        while (f1 < frames || f2 < frames) {
            if (f1 < frames && p1.canAdvanceFrame(f1)) {
                require(p1.sendFramePacket(f1, s1.samplePrng()), "p1 frame");
                const auto r = p1.executeFrame(f1, [&](const Pe32LockstepEvent& ev) {
                    s1.applyEvent(ev);
                });
                require(r.status == Pe32FrameExecuteStatus::Executed, "p1 exec");
                (void)s1.world.step();
                s1.advanceRng();
                ++f1;
            }
            if (f2 < frames && g1.canAdvanceFrame(f2)) {
                require(g1.sendFramePacket(f2, s2.samplePrng()), "g1 frame");
                const auto r = g1.executeFrame(f2, [&](const Pe32LockstepEvent& ev) {
                    s2.applyEvent(ev);
                });
                require(r.status == Pe32FrameExecuteStatus::Executed, "g1 exec");
                (void)s2.world.step();
                s2.advanceRng();
                ++f2;
            }
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        }
        require(encodeSnapshot(s1.world.state()) == encodeSnapshot(s2.world.state()),
                "match snapshots byte-identical");
    };

    // Match 1
    runMatch(15u);
    // Reset for rematch on the SAME live sockets!
    host.resetForNewMatch();
    p1.resetForNewMatch();
    g1.resetForNewMatch();
    require(!host.host().sessionStarted() && !p1.client().sessionStarted() &&
                !g1.client().sessionStarted(),
            "resetForNewMatch cleared sessionStarted while keeping connections alive");
    require(p1.isConnected() && g1.isConnected(), "sockets stayed connected for rematch");
    // Match 2 (rematch)
    runMatch(15u);
}

void testHybridUdpFastPathAndTcpFallback() {
    // Subtest A: Auto UDP fast-path upgrade + invalid token rejection + UDP drop resend recovery.
    {
        QtLockstepHostServer host(LockstepNetMode::Hybrid);
        host.expectPeerSlot(1u, "HostWiz");
        host.setDynamicSlotRange(2u, 4u);
        LockstepHostFaultConfig faults;
        faults.dropFrame = 15u;
        faults.dropPeerSlot = 2u;
        host.setFaultConfig(faults);

        std::string err;
        require(host.startListening(QHostAddress::LocalHost, 0, &err), "hybrid host listen");
        require(host.isHybridUdpListening(), "hybrid host bound UDP on same port");

        Pe32NetworkConfig cfg;
        cfg.messageDelayFramesNet = 2;
        cfg.messageResendDelayMs = 60;
        QtLockstepPeerClient p1(1u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);
        QtLockstepPeerClient p2(0u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);

        require(p1.connectToHost(QHostAddress::LocalHost, host.listenPort(), &err), "p1 connect");
        require(p2.connectToHost(QHostAddress::LocalHost, host.listenPort(), &err), "p2 connect");
        require(waitUntil([&]() { return p1.isConnected() && p2.isConnected(); }), "hybrid connected");

        require(p1.sendSessionSetup("HostWiz") && p2.sendSessionSetup("GuestWiz"), "hybrid setup");
        require(waitUntil([&]() {
                    return p2.peerSlot() == 2u &&
                           p1.isUdpFastPathActive() && p2.isUdpFastPathActive() &&
                           host.isPeerUsingUdpFastPath(1u) && host.isPeerUsingUdpFastPath(2u);
                }),
                "both peers auto-upgraded to authenticated UDP fast-path");

        // Spoofed UDP probe with wrong token + raw unauthenticated frame must be rejected.
        QUdpSocket attacker;
        require(attacker.bind(QHostAddress::LocalHost, 0), "attacker UDP bind");
        const auto rejBefore = host.stats().rejectedPackets;
        Pe32LockstepPacket badProbe;
        badProbe.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientResendNotify);
        badProbe.senderSlot = 1u;
        badProbe.text = "UPING:0000000000000000";
        std::vector<std::uint8_t> raw;
        require(encodeLockstepPacket(badProbe, raw), "encode badProbe");
        attacker.writeDatagram(reinterpret_cast<const char*>(raw.data()),
                               static_cast<qint64>(raw.size()), QHostAddress::LocalHost,
                               host.listenPort());
        Pe32LockstepPacket unauthFrame;
        unauthFrame.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::LockstepFrame);
        unauthFrame.senderSlot = 1u;
        unauthFrame.targetFrame = 99u;
        require(encodeLockstepPacket(unauthFrame, raw), "encode unauthFrame");
        attacker.writeDatagram(reinterpret_cast<const char*>(raw.data()),
                               static_cast<qint64>(raw.size()), QHostAddress::LocalHost,
                               host.listenPort());
        require(waitUntil([&]() { return host.stats().rejectedPackets >= rejBefore + 2u; }),
                "host rejected invalid UDP token and unauthenticated UDP frame");

        p1.primeInitialLookahead();
        p2.primeInitialLookahead();
        require(p1.sendLobbyReady() && p2.sendLobbyReady(), "hybrid ready");
        require(waitUntil([&]() {
                    return host.host().sessionStarted() && p1.client().sessionStarted() &&
                           p2.client().sessionStarted();
                }),
                "hybrid session started");
        require(p1.sendChatMessage("hybrid gl hf"), "hybrid TCP chat");

        TestPeerSim s1, s2;
        std::uint32_t f1 = 0u, f2 = 0u;
        QElapsedTimer stall1, stall2;
        stall1.start();
        stall2.start();
        while (f1 < 30u || f2 < 30u) {
            if (f1 < 30u) {
                if (p1.canAdvanceFrame(f1)) {
                    require(p1.sendFramePacket(f1, s1.samplePrng()), "p1 hybrid frame");
                    const auto r = p1.executeFrame(f1, [&](const Pe32LockstepEvent& ev) {
                        s1.applyEvent(ev);
                    });
                    require(r.status == Pe32FrameExecuteStatus::Executed, "p1 hybrid exec");
                    (void)s1.world.step();
                    s1.advanceRng();
                    ++f1;
                    stall1.restart();
                } else {
                    p1.pollAndSendResendIfStalled(f1, static_cast<std::uint32_t>(stall1.elapsed()));
                }
            }
            if (f2 < 30u) {
                if (p2.canAdvanceFrame(f2)) {
                    require(p2.sendFramePacket(f2, s2.samplePrng()), "p2 hybrid frame");
                    const auto r = p2.executeFrame(f2, [&](const Pe32LockstepEvent& ev) {
                        s2.applyEvent(ev);
                    });
                    require(r.status == Pe32FrameExecuteStatus::Executed, "p2 hybrid exec");
                    (void)s2.world.step();
                    s2.advanceRng();
                    ++f2;
                    stall2.restart();
                } else {
                    p2.pollAndSendResendIfStalled(f2, static_cast<std::uint32_t>(stall2.elapsed()));
                }
            }
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        }
        require(encodeSnapshot(s1.world.state()) == encodeSnapshot(s2.world.state()),
                "hybrid UDP fast-path snapshots byte-identical");
        require(p1.stats().udpTxPackets >= 25u && p2.stats().udpTxPackets >= 25u,
                "battle frames transmitted over UDP fast-path");
        require(host.stats().udpTxPackets >= 50u && host.host().resendReplyCount() >= 1u,
                "host broadcast frames over UDP and recovered dropped frame 15");
        require(waitUntil([&]() {
                    return !p1.client().chatLog().empty() && !p2.client().chatLog().empty();
                }),
                "TCP lobby/battle chat delivered reliably alongside UDP frames");
    }

    // Subtest B: Mid-match sudden UDP blackout -> automatic seamless TCP fallback.
    {
        QtLockstepHostServer host(LockstepNetMode::Hybrid);
        host.expectPeerSlot(1u, "HostWiz");
        host.expectPeerSlot(2u, "GuestWiz");
        std::string err;
        require(host.startListening(QHostAddress::LocalHost, 0, &err), "fallback host listen");

        Pe32NetworkConfig cfg;
        cfg.messageDelayFramesNet = 2;
        cfg.messageResendDelayMs = 60;
        QtLockstepPeerClient p1(1u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);
        QtLockstepPeerClient p2(2u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);
        p1.setHybridUdpFallbackMs(180u);
        p2.setHybridUdpFallbackMs(180u);

        bool p1FellBack = false, p2FellBack = false;
        QObject::connect(&p1, &QtLockstepPeerClient::activeTransportChanged,
                         [&](LockstepNetMode m) { if (m == LockstepNetMode::Tcp) p1FellBack = true; });
        QObject::connect(&p2, &QtLockstepPeerClient::activeTransportChanged,
                         [&](LockstepNetMode m) { if (m == LockstepNetMode::Tcp) p2FellBack = true; });

        require(p1.connectToHost(QHostAddress::LocalHost, host.listenPort(), &err), "p1 connect");
        require(p2.connectToHost(QHostAddress::LocalHost, host.listenPort(), &err), "p2 connect");
        require(waitUntil([&]() { return p1.isConnected() && p2.isConnected(); }), "connected");
        require(p1.sendSessionSetup("HostWiz") && p2.sendSessionSetup("GuestWiz"), "setup");
        require(waitUntil([&]() {
                    return p1.isUdpFastPathActive() && p2.isUdpFastPathActive();
                }),
                "upgraded to UDP before mid-match blackout");

        p1.primeInitialLookahead();
        p2.primeInitialLookahead();
        require(p1.sendLobbyReady() && p2.sendLobbyReady(), "ready");
        require(waitUntil([&]() {
                    return p1.client().sessionStarted() && p2.client().sessionStarted();
                }),
                "started");

        TestPeerSim s1, s2;
        std::uint32_t f1 = 0u, f2 = 0u;
        QElapsedTimer stall1, stall2;
        stall1.start();
        stall2.start();
        bool blackoutTriggered = false;
        while (f1 < 30u || f2 < 30u) {
            if (!blackoutTriggered && f1 >= 10u && f2 >= 10u) {
                blackoutTriggered = true;
                host.setHybridUdpDropAllForTests(true); // Sudden UDP blackout mid-match!
            }
            if (f1 < 30u) {
                if (p1.canAdvanceFrame(f1)) {
                    require(p1.sendFramePacket(f1, s1.samplePrng()), "p1 send");
                    const auto r = p1.executeFrame(f1, [&](const Pe32LockstepEvent& ev) {
                        s1.applyEvent(ev);
                    });
                    require(r.status == Pe32FrameExecuteStatus::Executed, "p1 exec");
                    (void)s1.world.step();
                    s1.advanceRng();
                    ++f1;
                    stall1.restart();
                } else {
                    p1.pollAndSendResendIfStalled(f1, static_cast<std::uint32_t>(stall1.elapsed()));
                }
            }
            if (f2 < 30u) {
                if (p2.canAdvanceFrame(f2)) {
                    require(p2.sendFramePacket(f2, s2.samplePrng()), "p2 send");
                    const auto r = p2.executeFrame(f2, [&](const Pe32LockstepEvent& ev) {
                        s2.applyEvent(ev);
                    });
                    require(r.status == Pe32FrameExecuteStatus::Executed, "p2 exec");
                    (void)s2.world.step();
                    s2.advanceRng();
                    ++f2;
                    stall2.restart();
                } else {
                    p2.pollAndSendResendIfStalled(f2, static_cast<std::uint32_t>(stall2.elapsed()));
                }
            }
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        }
        require(p1FellBack && p2FellBack, "both peers automatically fell back to TCP");
        require(p1.activeDataMode() == LockstepNetMode::Tcp &&
                    p2.activeDataMode() == LockstepNetMode::Tcp,
                "activeDataMode reflects TCP after fallback");
        require(!host.isPeerUsingUdpFastPath(1u) && !host.isPeerUsingUdpFastPath(2u),
                "host demoted both peers to TCP delivery");
        require(encodeSnapshot(s1.world.state()) == encodeSnapshot(s2.world.state()),
                "mid-match UDP->TCP fallback finished byte-identical with zero deadlock");
    }

    // Subtest C: UDP blocked from start (strict firewall) -> seamlessly runs on TCP.
    {
        QtLockstepHostServer host(LockstepNetMode::Hybrid);
        host.setHybridUdpDropAllForTests(true);
        host.expectPeerSlot(1u, "HostWiz");
        host.expectPeerSlot(2u, "GuestWiz");
        std::string err;
        require(host.startListening(QHostAddress::LocalHost, 0, &err), "firewall host listen");

        Pe32NetworkConfig cfg;
        cfg.messageDelayFramesNet = 2;
        QtLockstepPeerClient p1(1u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);
        QtLockstepPeerClient p2(2u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);

        require(p1.connectToHost(QHostAddress::LocalHost, host.listenPort(), &err), "p1 connect");
        require(p2.connectToHost(QHostAddress::LocalHost, host.listenPort(), &err), "p2 connect");
        require(waitUntil([&]() { return p1.isConnected() && p2.isConnected(); }), "connected");
        require(p1.sendSessionSetup("HostWiz") && p2.sendSessionSetup("GuestWiz"), "setup");
        p1.primeInitialLookahead();
        p2.primeInitialLookahead();
        require(p1.sendLobbyReady() && p2.sendLobbyReady(), "ready");
        require(waitUntil([&]() {
                    return p1.client().sessionStarted() && p2.client().sessionStarted();
                }),
                "started cleanly despite blocked UDP");

        TestPeerSim s1, s2;
        std::uint32_t f1 = 0u, f2 = 0u;
        while (f1 < 20u || f2 < 20u) {
            if (f1 < 20u && p1.canAdvanceFrame(f1)) {
                require(p1.sendFramePacket(f1, s1.samplePrng()), "p1 tcp send");
                require(p1.executeFrame(f1, [&](const Pe32LockstepEvent& ev) { s1.applyEvent(ev); })
                                .status == Pe32FrameExecuteStatus::Executed,
                        "p1 tcp exec");
                (void)s1.world.step();
                s1.advanceRng();
                ++f1;
            }
            if (f2 < 20u && p2.canAdvanceFrame(f2)) {
                require(p2.sendFramePacket(f2, s2.samplePrng()), "p2 tcp send");
                require(p2.executeFrame(f2, [&](const Pe32LockstepEvent& ev) { s2.applyEvent(ev); })
                                .status == Pe32FrameExecuteStatus::Executed,
                        "p2 tcp exec");
                (void)s2.world.step();
                s2.advanceRng();
                ++f2;
            }
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        }
        require(p1.activeDataMode() == LockstepNetMode::Tcp &&
                    p2.activeDataMode() == LockstepNetMode::Tcp,
                "stayed cleanly in TCP mode when UDP is blocked");
        require(encodeSnapshot(s1.world.state()) == encodeSnapshot(s2.world.state()),
                "blocked-UDP hybrid match finished byte-identical over TCP");
    }
}

void testLanDiscoveryBroadcasterAndBrowser() {
    constexpr std::uint16_t kTestDiscPort = 28961u;
    QtLanDiscoveryBroadcaster broadcaster;
    broadcaster.setBeaconIntervalMs(150u);
    LanDiscoveredGame info;
    info.id = QStringLiteral("lan-test-1");
    info.port = 27960u;
    info.gameName = QStringLiteral("Celtic LAN Duel");
    info.mapName = QStringLiteral("Greenhenge");
    info.currentPlayers = 1;
    info.maxPlayers = 4;
    info.protocolVersion = 3;
    info.sp1Balance = false;
    info.dedicated = false;
    broadcaster.setBeaconInfo(info);
    QString err;
    require(broadcaster.start(kTestDiscPort, &err), "broadcaster start");

    QtLanDiscoveryBrowser browser;
    browser.setExpiryMs(300u);
    require(browser.start(kTestDiscPort, &err), "browser start");

    require(waitUntil([&]() { return !browser.games().isEmpty(); }, 2000),
            "browser discovered LAN game beacon");
    auto found = browser.games();
    require(found.size() == 1 && found[0].gameName == QStringLiteral("Celtic LAN Duel") &&
                found[0].mapName == QStringLiteral("Greenhenge") && found[0].port == 27960u &&
                found[0].currentPlayers == 1 && !found[0].dedicated,
            "discovered LAN game metadata matches");

    // Update beacon (2 players, dedicated tag) -> browser reflects update.
    info.currentPlayers = 2;
    info.dedicated = true;
    broadcaster.setBeaconInfo(info);
    require(waitUntil([&]() {
                const auto g = browser.games();
                return g.size() == 1 && g[0].currentPlayers == 2 && g[0].dedicated &&
                       g[0].displayLabel().contains("[Dedicated]");
            }, 2000),
            "browser updated beacon metadata");

    // Stop broadcaster -> browser prunes stale entry after expiryMs.
    broadcaster.stop();
    require(waitUntil([&]() { return browser.games().isEmpty(); }, 2500),
            "browser pruned expired LAN game");
}

void testDedicatedLobbyServerLifecycle() {
    constexpr std::uint16_t kDedDiscPort = 28962u;
    DedicatedServerConfig dcfg;
    dcfg.bindAddress = QHostAddress::LocalHost;
    dcfg.port = 0;
    dcfg.maxPlayers = 3;
    dcfg.gameName = QStringLiteral("VPS Arena");
    dcfg.mapId = QStringLiteral("celtic-forest");
    dcfg.mapName = QStringLiteral("Celtic Forest");
    dcfg.sp1Balance = false;
    dcfg.initialSeed = 2026u;
    dcfg.lanDiscoveryPort = kDedDiscPort;

    QtDedicatedLobbyServer dedicated(dcfg);
    std::string err;
    require(dedicated.start(&err), "dedicated server start");
    require(dedicated.isHybridUdpListening(), "dedicated server Hybrid UDP active");

    // Verify LAN discovery finds the dedicated server automatically.
    QtLanDiscoveryBrowser browser;
    QString qerr;
    require(browser.start(kDedDiscPort, &qerr), "browser start for dedicated");
    require(waitUntil([&]() {
                const auto g = browser.games();
                return g.size() == 1 && g[0].dedicated && g[0].port == dedicated.listenPort() &&
                       g[0].gameName == QStringLiteral("VPS Arena");
            }, 2000),
            "LAN browser discovered dedicated server");
    browser.stop();

    Pe32NetworkConfig cfg;
    cfg.messageDelayFramesNet = 2;
    QtLockstepPeerClient pA(0u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);
    QtLockstepPeerClient pB(0u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);
    QtLockstepPeerClient pBadSp1(0u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);

    bool sawStartBeforeSessionA = false, sawStartBeforeSessionB = false;
    bool gotLoadoutOnB = false;
    QString badReject;
    QObject::connect(&pA, &QtLockstepPeerClient::sessionControlReceived,
                     [&](const QString& txt) {
                         if (txt.contains("\"k\":\"start\"") && !pA.client().sessionStarted()) {
                             sawStartBeforeSessionA = true;
                         }
                     });
    QObject::connect(&pB, &QtLockstepPeerClient::sessionControlReceived,
                     [&](const QString& txt) {
                         if (txt.contains("\"k\":\"start\"") && !pB.client().sessionStarted()) {
                             sawStartBeforeSessionB = true;
                         }
                         if (txt.contains("\"k\":\"loadout\"")) {
                             gotLoadoutOnB = true;
                         }
                     });
    QObject::connect(&pBadSp1, &QtLockstepPeerClient::sessionControlReceived,
                     [&](const QString& txt) {
                         if (txt.contains("\"k\":\"reject\"")) {
                             badReject = txt;
                         }
                     });

    require(pA.connectToHost(QHostAddress::LocalHost, dedicated.listenPort(), &err), "pA connect");
    require(waitUntil([&]() { return pA.isConnected(); }), "pA connected");
    require(pA.sendSessionSetup("Alpha"), "pA setup");
    require(waitUntil([&]() { return pA.peerSlot() == 1u && pA.isUdpFastPathActive(); }),
            "pA dynamically assigned slot 1 + upgraded to UDP");

    require(pB.connectToHost(QHostAddress::LocalHost, dedicated.listenPort(), &err), "pB connect");
    require(waitUntil([&]() { return pB.isConnected(); }), "pB connected");
    require(pB.sendSessionSetup("Bravo"), "pB setup");
    require(waitUntil([&]() { return pB.peerSlot() == 2u && pB.isUdpFastPathActive(); }),
            "pB dynamically assigned slot 2 + upgraded to UDP");

    // Valid hello + pref + loadout sync.
    require(pA.sendSessionControl("{\"k\":\"hello\",\"pv\":3,\"sp1\":false}"), "pA hello");
    require(pB.sendSessionControl("{\"k\":\"hello\",\"pv\":3,\"sp1\":false}"), "pB hello");
    require(pA.sendSessionControl("{\"k\":\"loadout\",\"lo\":[0,5,21,9]}"), "pA loadout");
    require(waitUntil([&]() { return gotLoadoutOnB; }), "pB received pA loadout from dedicated server");

    // Mismatched SP1 peer gets rejected and kicked cleanly.
    require(pBadSp1.connectToHost(QHostAddress::LocalHost, dedicated.listenPort(), &err),
            "pBadSp1 connect");
    require(waitUntil([&]() { return pBadSp1.isConnected(); }), "pBadSp1 connected");
    require(pBadSp1.sendSessionSetup("WrongRules"), "pBadSp1 setup");
    require(waitUntil([&]() { return pBadSp1.peerSlot() == 3u; }), "pBadSp1 slot 3");
    require(pBadSp1.sendSessionControl("{\"k\":\"hello\",\"pv\":3,\"sp1\":true}"), "pBadSp1 hello");
    require(waitUntil([&]() {
                return badReject.contains("SP1 Balance") && !pBadSp1.isConnected();
            }),
            "dedicated server rejected and kicked mismatched SP1 client");

    auto runDedicatedMatch = [&](std::uint32_t frames) {
        pA.setDelayFrames(dedicated.currentDelayFrames());
        pB.setDelayFrames(dedicated.currentDelayFrames());
        pA.primeInitialLookahead();
        pB.primeInitialLookahead();
        require(pA.sendLobbyReady() && pB.sendLobbyReady(), "dedicated ready");
        require(waitUntil([&]() {
                    return pA.client().sessionStarted() && pB.client().sessionStarted();
                }),
                "dedicated match started");
        TestPeerSim sA, sB;
        std::uint32_t fA = 0u, fB = 0u;
        while (fA < frames || fB < frames) {
            if (fA < frames && pA.canAdvanceFrame(fA)) {
                require(pA.sendFramePacket(fA, sA.samplePrng()), "pA frame");
                require(pA.executeFrame(fA, [&](const Pe32LockstepEvent& ev) { sA.applyEvent(ev); })
                                .status == Pe32FrameExecuteStatus::Executed,
                        "pA exec");
                (void)sA.world.step();
                sA.advanceRng();
                ++fA;
            }
            if (fB < frames && pB.canAdvanceFrame(fB)) {
                require(pB.sendFramePacket(fB, sB.samplePrng()), "pB frame");
                require(pB.executeFrame(fB, [&](const Pe32LockstepEvent& ev) { sB.applyEvent(ev); })
                                .status == Pe32FrameExecuteStatus::Executed,
                        "pB exec");
                (void)sB.world.step();
                sB.advanceRng();
                ++fB;
            }
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        }
        require(encodeSnapshot(sA.world.state()) == encodeSnapshot(sB.world.state()),
                "dedicated server match snapshots byte-identical");
    };

    // Match 1
    runDedicatedMatch(18u);
    require(dedicated.matchesStarted() == 1u, "dedicated matchesStarted == 1");
    require(sawStartBeforeSessionA && sawStartBeforeSessionB,
            "dedicated server sent start control strictly before SessionStart to both peers");

    // Rematch on same dedicated server without disconnecting!
    require(pA.sendSessionControl("{\"k\":\"rematch\"}"), "request rematch");
    require(waitUntil([&]() { return dedicated.currentSeed() == 2027u; }),
            "dedicated server incremented seed for rematch");
    pA.resetForNewMatch();
    pB.resetForNewMatch();
    runDedicatedMatch(15u);
    require(dedicated.matchesStarted() == 2u, "dedicated matchesStarted == 2");

    // Both disconnect -> dedicated server auto-resets and accepts a fresh player into slot 1.
    pA.sendDisconnect(15u);
    pB.sendDisconnect(15u);
    require(waitUntil([&]() {
                return dedicated.connectedHumanCount() == 0 && dedicated.currentSeed() == 2028u;
            }),
            "dedicated server auto-reset after all players disconnected");

    QtLockstepPeerClient pFresh(0u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);
    require(pFresh.connectToHost(QHostAddress::LocalHost, dedicated.listenPort(), &err),
            "fresh peer connect");
    require(waitUntil([&]() { return pFresh.isConnected(); }), "fresh peer connected");
    require(pFresh.sendSessionSetup("FreshPlayer"), "fresh peer setup");
    require(waitUntil([&]() { return pFresh.peerSlot() == 1u; }),
            "persistent dedicated server assigned slot 1 to new player after reset");
}

void testWanLatencyJitterLossAndReorder() {
    auto runWanProfile = [](const char* label, int peerCount, std::uint32_t frames,
                            std::uint32_t baseLatMs, std::uint32_t jitterMs,
                            double lossPct, double reorderPct, std::uint32_t seed) {
        QtLockstepHostServer host(LockstepNetMode::Hybrid);
        for (int s = 1; s <= peerCount; ++s) {
            host.expectPeerSlot(static_cast<std::uint8_t>(s), "WanPeer" + std::to_string(s));
        }
        LockstepWanImpairmentConfig wan;
        wan.enabled = true;
        wan.baseLatencyMs = baseLatMs;
        wan.jitterMs = jitterMs;
        wan.udpPacketLossPct = lossPct;
        wan.udpReorderPct = reorderPct;
        wan.seed = seed;
        host.setWanImpairment(wan);

        std::string err;
        require(host.startListening(QHostAddress::LocalHost, 0, &err),
                std::string(label) + ": host listen");

        Pe32NetworkConfig cfg;
        cfg.messageDelayFramesNet = recommendedLockstepDelayFramesForRttMs(baseLatMs * 2u);
        cfg.messageResendDelayMs = std::max<std::int32_t>(120, static_cast<std::int32_t>(baseLatMs * 3u));

        std::vector<std::unique_ptr<QtLockstepPeerClient>> peers;
        for (int s = 1; s <= peerCount; ++s) {
            auto c = std::make_unique<QtLockstepPeerClient>(
                static_cast<std::uint8_t>(s), LockstepNetMode::Hybrid,
                Pe32LockstepTransport::TcpIp, cfg);
            c->setHybridUdpFallbackMs(3000u);
            require(c->connectToHost(QHostAddress::LocalHost, host.listenPort(), &err),
                    std::string(label) + ": connect");
            peers.push_back(std::move(c));
        }
        require(waitUntil([&]() {
                    for (const auto& c : peers) {
                        if (!c->isConnected()) {
                            return false;
                        }
                    }
                    return true;
                }, 5000),
                std::string(label) + ": all connected");

        for (int i = 0; i < peerCount; ++i) {
            require(peers[static_cast<std::size_t>(i)]->sendSessionSetup(
                        "WanPeer" + std::to_string(i + 1)),
                    std::string(label) + ": setup");
        }
        require(waitUntil([&]() {
                    for (const auto& c : peers) {
                        if (!c->isUdpFastPathActive() || !c->lastRttMs().has_value()) {
                            return false;
                        }
                    }
                    return true;
                }, 5000),
                std::string(label) + ": all upgraded to UDP under WAN latency");

        for (const auto& c : peers) {
            c->primeInitialLookahead();
            require(c->sendLobbyReady(), std::string(label) + ": ready");
        }
        require(waitUntil([&]() {
                    for (const auto& c : peers) {
                        if (!c->client().sessionStarted()) {
                            return false;
                        }
                    }
                    return host.host().sessionStarted();
                }, 5000),
                std::string(label) + ": session started under WAN");

        std::vector<TestPeerSim> sims(static_cast<std::size_t>(peerCount));
        std::vector<std::uint32_t> curFrame(static_cast<std::size_t>(peerCount), 0u);
        std::vector<QElapsedTimer> stallTimers(static_cast<std::size_t>(peerCount));
        for (auto& t : stallTimers) {
            t.start();
        }

        QElapsedTimer wall;
        wall.start();
        while (true) {
            bool allDone = true;
            for (int i = 0; i < peerCount; ++i) {
                const auto idx = static_cast<std::size_t>(i);
                if (curFrame[idx] >= frames) {
                    continue;
                }
                allDone = false;
                auto& peer = *peers[idx];
                if (peer.canAdvanceFrame(curFrame[idx])) {
                    if (curFrame[idx] == static_cast<std::uint32_t>(4 + i)) {
                        Pe32LockstepEvent mv;
                        mv.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::BattleOrderMove);
                        mv.arg1 = 10 + i * 2;
                        mv.arg2 = 12 + i;
                        peer.queueLocalEvent(mv);
                    }
                    require(peer.sendFramePacket(curFrame[idx], sims[idx].samplePrng()),
                            std::string(label) + ": send frame");
                    const auto rep = peer.executeFrame(curFrame[idx], [&](const Pe32LockstepEvent& ev) {
                        sims[idx].applyEvent(ev);
                    });
                    require(rep.status == Pe32FrameExecuteStatus::Executed,
                            std::string(label) + ": exec frame (desync=" + rep.diagnostic + ")");
                    (void)sims[idx].world.step();
                    sims[idx].advanceRng();
                    ++curFrame[idx];
                    stallTimers[idx].restart();
                } else {
                    peer.pollAndSendResendIfStalled(
                        curFrame[idx], static_cast<std::uint32_t>(stallTimers[idx].elapsed()));
                }
            }
            if (allDone) {
                break;
            }
            require(wall.elapsed() < 15000, std::string(label) + ": timed out under WAN");
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        }

        const Bytes refSnap = encodeSnapshot(sims[0].world.state());
        for (int i = 1; i < peerCount; ++i) {
            require(encodeSnapshot(sims[static_cast<std::size_t>(i)].world.state()) == refSnap,
                    std::string(label) + ": snapshots diverged");
        }
        require(host.stats().droppedInjectedPackets >= 1u,
                std::string(label) + ": expected simulated UDP packet loss to occur");
        require(host.host().resendReplyCount() >= 1u,
                std::string(label) + ": expected opcode 19 resend recovery under UDP loss");
        std::cout << "  [WAN " << label << "] PASS: peers=" << peerCount
                  << " frames=" << frames
                  << " lat=" << baseLatMs << "ms+/-" << jitterMs << "ms"
                  << " loss=" << lossPct << "% reorder=" << reorderPct << "%"
                  << " drops=" << host.stats().droppedInjectedPackets
                  << " resends=" << host.host().resendReplyCount()
                  << " udpTx=" << host.stats().udpTxPackets
                  << " wallMs=" << wall.elapsed() << "\n";
    };

    // Moderate WAN: ~70 ms RTT, +/-15 ms jitter, 6% UDP loss, 12% reorder (2 peers)
    runWanProfile("moderate-2p", 2, 40u, 35u, 15u, 6.0, 12.0, 20261228u);
    // Harsh WAN: ~120 ms RTT, +/-25 ms jitter, 12% UDP loss, 15% reorder (3 peers)
    runWanProfile("harsh-3p", 3, 35u, 60u, 25u, 12.0, 15.0, 99887766u);
}

void testEightPeerDedicatedServer() {
    DedicatedServerConfig dcfg;
    dcfg.bindAddress = QHostAddress::LocalHost;
    dcfg.port = 0;
    dcfg.maxPlayers = 8u;
    dcfg.gameName = QStringLiteral("8P Dedicated Arena");
    dcfg.lanDiscoveryPort = 0;
    dcfg.netMode = LockstepNetMode::Hybrid;

    QtDedicatedLobbyServer server(dcfg);
    std::string err;
    require(server.start(&err), "8P dedicated start: " + err);

    Pe32NetworkConfig cfg;
    cfg.messageDelayFramesNet = 2;
    cfg.messageResendDelayMs = 100;

    std::vector<std::unique_ptr<QtLockstepPeerClient>> peers;
    std::vector<TestPeerSim> sims;
    for (int i = 0; i < 8; ++i) {
        auto p = std::make_unique<QtLockstepPeerClient>(
            0u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);
        require(p->connectToHost(QHostAddress::LocalHost, server.listenPort(), &err),
                "8P peer connect");
        peers.push_back(std::move(p));
        sims.emplace_back();
    }
    require(waitUntil([&]() {
                for (const auto& p : peers) {
                    if (!p->isConnected()) {
                        return false;
                    }
                }
                return true;
            }, 3000),
            "8P all connected");

    for (int i = 0; i < 8; ++i) {
        require(peers[static_cast<std::size_t>(i)]->sendSessionSetup("Wiz" + std::to_string(i + 1)),
                "8P setup");
    }
    require(waitUntil([&]() {
                for (int i = 0; i < 8; ++i) {
                    if (peers[static_cast<std::size_t>(i)]->peerSlot() !=
                        static_cast<std::uint8_t>(i + 1)) {
                        return false;
                    }
                }
                return server.connectedHumanCount() == 8;
            }, 3000),
            "8P dynamic slots 1..8 assigned");

    // 9th peer must be rejected with Lobby is full.
    QtLockstepPeerClient ninth(0u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);
    QString ninthReject;
    QObject::connect(&ninth, &QtLockstepPeerClient::sessionControlReceived,
                     [&](const QString& txt) { ninthReject = txt; });
    require(ninth.connectToHost(QHostAddress::LocalHost, server.listenPort(), &err), "9th connect");
    require(waitUntil([&]() { return ninth.isConnected(); }), "9th connected");
    require(ninth.sendSessionSetup("OverflowWiz"), "9th setup");
    require(waitUntil([&]() { return ninthReject.contains("Lobby is full"); }, 2000),
            "9th peer rejected when 8 slots full");

    for (auto& p : peers) {
        p->primeInitialLookahead();
        require(p->sendLobbyReady(), "8P ready");
    }
    require(waitUntil([&]() {
                for (const auto& p : peers) {
                    if (!p->client().sessionStarted()) {
                        return false;
                    }
                }
                return true;
            }, 3000),
            "8P session started");

    for (std::uint32_t f = 0; f < 20u; ++f) {
        for (int i = 0; i < 8; ++i) {
            auto& p = *peers[static_cast<std::size_t>(i)];
            if (f == static_cast<std::uint32_t>(i + 1)) {
                Pe32LockstepEvent ev;
                ev.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::BattleOrderMove);
                ev.arg1 = 2 + i;
                ev.arg2 = 3 + i;
                p.queueLocalEvent(ev);
            }
            require(p.sendFramePacket(f, sims[static_cast<std::size_t>(i)].samplePrng()), "8P send");
        }
        require(waitUntil([&]() {
                    for (const auto& p : peers) {
                        if (!p->canAdvanceFrame(f)) {
                            return false;
                        }
                    }
                    return true;
                }, 3000),
                "8P frame buffered");
        for (int i = 0; i < 8; ++i) {
            const auto rep = peers[static_cast<std::size_t>(i)]->executeFrame(
                f, [&](const Pe32LockstepEvent& ev) {
                    sims[static_cast<std::size_t>(i)].applyEvent(ev);
                });
            require(rep.status == Pe32FrameExecuteStatus::Executed, "8P exec");
            (void)sims[static_cast<std::size_t>(i)].world.step();
            sims[static_cast<std::size_t>(i)].advanceRng();
        }
    }
    const Bytes refSnap = encodeSnapshot(sims[0].world.state());
    for (int i = 1; i < 8; ++i) {
        require(encodeSnapshot(sims[static_cast<std::size_t>(i)].world.state()) == refSnap,
                "8P snapshots diverged");
    }
    std::cout << "  [8P Dedicated] PASS: 8 human peers, 20 lockstep frames, byte-identical state\n";
}

void testMidGameReconnectSnapshotCatchUp() {
    DedicatedServerConfig dcfg;
    dcfg.bindAddress = QHostAddress::LocalHost;
    dcfg.port = 0;
    dcfg.maxPlayers = 4u;
    dcfg.gameName = QStringLiteral("Reconnect Arena");
    dcfg.lanDiscoveryPort = 0;
    dcfg.netMode = LockstepNetMode::Hybrid;

    QtDedicatedLobbyServer dedicated(dcfg);
    std::string err;
    require(dedicated.start(&err), "reconnect dedicated start: " + err);

    Pe32NetworkConfig cfg;
    cfg.messageDelayFramesNet = 3;
    cfg.messageResendDelayMs = 100;

    std::vector<std::unique_ptr<QtLockstepPeerClient>> peers;
    std::vector<TestPeerSim> sims;
    std::vector<std::uint32_t> curFrame(3u, 0u);
    for (int i = 0; i < 3; ++i) {
        auto p = std::make_unique<QtLockstepPeerClient>(
            0u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);
        require(p->connectToHost(QHostAddress::LocalHost, dedicated.listenPort(), &err),
                "reconnect peer connect");
        peers.push_back(std::move(p));
        sims.emplace_back();
    }
    require(waitUntil([&]() {
                return peers[0]->isConnected() && peers[1]->isConnected() &&
                       peers[2]->isConnected();
            }),
            "reconnect 3 peers connected");
    require(peers[0]->sendSessionSetup("Alice") && peers[1]->sendSessionSetup("Bob") &&
                peers[2]->sendSessionSetup("Carol"),
            "reconnect setup");
    require(waitUntil([&]() {
                return peers[0]->peerSlot() == 1u && peers[1]->peerSlot() == 2u &&
                       peers[2]->peerSlot() == 3u;
            }),
            "reconnect slots assigned");

    for (auto& p : peers) {
        p->primeInitialLookahead();
        require(p->sendLobbyReady(), "reconnect ready");
    }
    require(waitUntil([&]() {
                return peers[0]->client().sessionStarted() &&
                       peers[1]->client().sessionStarted() &&
                       peers[2]->client().sessionStarted();
            }),
            "reconnect session started");

    // Helper: serialize TestPeerSim (World snapshot + rngA + rngB + 32 KiB padding to exercise chunking).
    auto packSimSnapshot = [](const TestPeerSim& sim) -> QByteArray {
        const Bytes wb = encodeSnapshot(sim.world.state());
        QByteArray out;
        const std::uint32_t wLen = static_cast<std::uint32_t>(wb.size());
        out.append(reinterpret_cast<const char*>(&wLen), 4);
        out.append(reinterpret_cast<const char*>(&sim.rngA), 4);
        out.append(reinterpret_cast<const char*>(&sim.rngB), 4);
        out.append(reinterpret_cast<const char*>(wb.data()), static_cast<qsizetype>(wb.size()));
        // Append structured payload to exercise multi-chunk compressed TCP streaming (> 30 chunks).
        for (int k = 0; k < 28000; ++k) {
            out.append(static_cast<char>((k * 73 + 19) & 0xff));
        }
        return out;
    };
    auto unpackSimSnapshot = [](const QByteArray& raw, TestPeerSim& sim) {
        require(raw.size() >= 12, "packed sim snapshot too small");
        std::uint32_t wLen = 0, rngA = 0, rngB = 0;
        std::memcpy(&wLen, raw.constData() + 0, 4);
        std::memcpy(&rngA, raw.constData() + 4, 4);
        std::memcpy(&rngB, raw.constData() + 8, 4);
        require(raw.size() >= static_cast<qsizetype>(12u + wLen), "packed sim truncated");
        Bytes wb(reinterpret_cast<const std::uint8_t*>(raw.constData() + 12),
                 reinterpret_cast<const std::uint8_t*>(raw.constData() + 12 + wLen));
        sim.world.restore(decodeSnapshot(wb));
        sim.rngA = rngA;
        sim.rngB = rngB;
    };

    // Wire donor snapshot handler on Peer 1 (Alice).
    bool donorServedSnapshot = false;
    QObject::connect(peers[0].get(), &QtLockstepPeerClient::snapshotRequestedForReconnect,
                     [&](quint8 targetSlot) {
                         donorServedSnapshot = true;
                         const QByteArray snap = packSimSnapshot(sims[0]);
                         require(peers[0]->sendReconnectSnapshot(targetSlot, curFrame[0], snap,
                                                                 false),
                                 "donor sendReconnectSnapshot");
                     });

    // Step 1: Run 10 frames with all 3 peers.
    for (std::uint32_t f = 0; f < 10u; ++f) {
        for (int i = 0; i < 3; ++i) {
            if (f == 4u && i == 1) {
                Pe32LockstepEvent ev;
                ev.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::BattleOrderMove);
                ev.arg1 = 5;
                ev.arg2 = 4;
                peers[1]->queueLocalEvent(ev);
            }
            require(peers[static_cast<std::size_t>(i)]->sendFramePacket(
                        f, sims[static_cast<std::size_t>(i)].samplePrng()),
                    "pre-drop send");
        }
        require(waitUntil([&]() {
                    return peers[0]->canAdvanceFrame(f) && peers[1]->canAdvanceFrame(f) &&
                           peers[2]->canAdvanceFrame(f);
                }),
                "pre-drop frame buffered");
        for (int i = 0; i < 3; ++i) {
            const auto rep = peers[static_cast<std::size_t>(i)]->executeFrame(
                f, [&](const Pe32LockstepEvent& ev) {
                    sims[static_cast<std::size_t>(i)].applyEvent(ev);
                });
            require(rep.status == Pe32FrameExecuteStatus::Executed, "pre-drop exec");
            (void)sims[static_cast<std::size_t>(i)].world.step();
            sims[static_cast<std::size_t>(i)].advanceRng();
            ++curFrame[static_cast<std::size_t>(i)];
        }
    }

    // Step 2: Peer 2 (Bob) abruptly disconnects -> verify dedicated server re-advertises [In Progress • Rejoin]!
    dcfg.lanDiscoveryPort = 0; // (check LAN rejoin beacon explicitly via dedicated discovery below)
    bool bobDroppedInFrameOnAlice = false;
    bool bobDroppedInFrameOnCarol = false;
    peers[1]->disconnectFromHost();
    peers[1].reset();
    require(waitUntil([&]() { return dedicated.transport().host().isPeerDroppedInMatch(2u); }),
            "host recorded Bob as dropped-but-reclaimable in match");

    // A stranger ("Dave") trying to join mid-match must still be rejected.
    QtLockstepPeerClient stranger(0u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);
    QString strangerReject;
    QObject::connect(&stranger, &QtLockstepPeerClient::sessionControlReceived,
                     [&](const QString& txt) { strangerReject = txt; });
    require(stranger.connectToHost(QHostAddress::LocalHost, dedicated.listenPort(), &err),
            "stranger connect");
    require(waitUntil([&]() { return stranger.isConnected(); }), "stranger connected");
    require(stranger.sendSessionSetup("Dave"), "stranger setup");
    require(waitUntil([&]() { return strangerReject.contains("Match already in progress"); }),
            "stranger rejected mid-match");

    // Step 3: Surviving peers Alice & Carol advance 12 more frames (10..21) without Bob.
    for (std::uint32_t f = 10u; f < 22u; ++f) {
        for (int i : {0, 2}) {
            if (f == 15u && i == 0) {
                Pe32LockstepEvent ev;
                ev.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::BattleOrderMove);
                ev.arg1 = 7;
                ev.arg2 = 6;
                peers[0]->queueLocalEvent(ev);
            }
            require(peers[static_cast<std::size_t>(i)]->sendFramePacket(
                        f, sims[static_cast<std::size_t>(i)].samplePrng()),
                    "solo send");
        }
        require(waitUntil([&]() {
                    return peers[0]->canAdvanceFrame(f) && peers[2]->canAdvanceFrame(f);
                }),
                "solo frame buffered");
        for (int i : {0, 2}) {
            const auto rep = peers[static_cast<std::size_t>(i)]->executeFrame(
                f, [&](const Pe32LockstepEvent& ev) {
                    if (ev.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::PlayerDrop) &&
                        ev.arg0 == 2u && ev.arg1 == 0) {
                        if (i == 0) {
                            bobDroppedInFrameOnAlice = true;
                        } else {
                            bobDroppedInFrameOnCarol = true;
                        }
                    }
                    sims[static_cast<std::size_t>(i)].applyEvent(ev);
                });
            require(rep.status == Pe32FrameExecuteStatus::Executed, "solo exec");
            (void)sims[static_cast<std::size_t>(i)].world.step();
            sims[static_cast<std::size_t>(i)].advanceRng();
            ++curFrame[static_cast<std::size_t>(i)];
        }
    }
    require(bobDroppedInFrameOnAlice && bobDroppedInFrameOnCarol,
            "deterministic PlayerDrop(2, arg1=0) fired on all surviving peers");

    // Step 4: Bob reconnects with a brand-new QtLockstepPeerClient & fresh LockstepWorldSim!
    peers[1] = std::make_unique<QtLockstepPeerClient>(
        0u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);
    sims[1] = TestPeerSim{};
    bool bobRejoinAccepted = false;
    bool bobGotRejoinStart = false;
    bool bobGotSnapshot = false;
    std::optional<std::uint32_t> bobRejoinCommitFrame;
    QObject::connect(peers[1].get(), &QtLockstepPeerClient::midGameReconnectAccepted,
                     [&](quint8 slot) {
                         if (slot == 2u) {
                             bobRejoinAccepted = true;
                         }
                     });
    QObject::connect(peers[1].get(), &QtLockstepPeerClient::sessionControlReceived,
                     [&](const QString& txt) {
                         if (txt.contains("\"rejoin\":true")) {
                             bobGotRejoinStart = true;
                         }
                     });
    QObject::connect(peers[1].get(), &QtLockstepPeerClient::reconnectSnapshotReceived,
                     [&](quint32 snapFrame, const QByteArray& raw, bool paused) {
                         unpackSimSnapshot(raw, sims[1]);
                         curFrame[1] = snapFrame;
                         bobGotSnapshot = true;
                         require(peers[1]->confirmReconnectSnapshotApplied(snapFrame, paused),
                                 "Bob confirmReconnectSnapshotApplied");
                     });
    QObject::connect(peers[1].get(), &QtLockstepPeerClient::reconnectCompleted,
                     [&](quint32 commitFrame) { bobRejoinCommitFrame = commitFrame; });

    require(peers[1]->connectToHost(QHostAddress::LocalHost, dedicated.listenPort(), &err),
            "Bob reconnect TCP");
    require(waitUntil([&]() { return peers[1]->isConnected(); }), "Bob reconnected TCP");
    require(peers[1]->sendSessionSetup("bob"), "Bob case-insensitive name reconnect");
    require(waitUntil([&]() {
                return bobRejoinAccepted && bobGotRejoinStart && donorServedSnapshot &&
                       bobGotSnapshot && bobRejoinCommitFrame.has_value();
            }, 5000),
            "Bob snapshot catch-up and REJOIN_GO completed");
    require(peers[1]->peerSlot() == 2u, "Bob reclaimed exact slot 2");

    // Step 5: Advance ALL 3 peers to frame 45; verify reclaim event fires on exact same tick on all 3!
    std::array<std::optional<std::uint32_t>, 3> reclaimFrameByPeer{};
    const std::uint32_t kEndFrame = 45u;
    QElapsedTimer guard;
    guard.start();
    while (curFrame[0] < kEndFrame || curFrame[1] < kEndFrame || curFrame[2] < kEndFrame) {
        require(guard.elapsed() < 8000, "post-reconnect lockstep timed out");
        for (int i = 0; i < 3; ++i) {
            const auto ui = static_cast<std::size_t>(i);
            if (curFrame[ui] >= kEndFrame) {
                continue;
            }
            if (peers[ui]->canAdvanceFrame(curFrame[ui])) {
                if (i == 1 && curFrame[1] == *bobRejoinCommitFrame + 2u) {
                    Pe32LockstepEvent mv;
                    mv.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::BattleOrderMove);
                    mv.arg1 = 4;
                    mv.arg2 = 7;
                    peers[1]->queueLocalEvent(mv);
                }
                require(peers[ui]->sendFramePacket(curFrame[ui], sims[ui].samplePrng()),
                        "post-reconnect send");
                const auto rep = peers[ui]->executeFrame(
                    curFrame[ui], [&](const Pe32LockstepEvent& ev) {
                        if (ev.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::PlayerDrop) &&
                            ev.arg0 == 2u && ev.arg1 == 1) {
                            reclaimFrameByPeer[ui] = curFrame[ui];
                        }
                        sims[ui].applyEvent(ev);
                    });
                require(rep.status == Pe32FrameExecuteStatus::Executed,
                        "post-reconnect exec (desync=" + rep.diagnostic + ")");
                (void)sims[ui].world.step();
                sims[ui].advanceRng();
                ++curFrame[ui];
            }
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    }

    require(reclaimFrameByPeer[0].has_value() &&
                reclaimFrameByPeer[0] == reclaimFrameByPeer[1] &&
                reclaimFrameByPeer[1] == reclaimFrameByPeer[2] &&
                *reclaimFrameByPeer[0] == *bobRejoinCommitFrame,
            "deterministic reclaim event fired on exact same frame on all 3 peers");
    require(peers[0]->client().droppedPeers().count(2u) == 0u &&
                peers[2]->client().droppedPeers().count(2u) == 0u,
            "Bob removed from droppedPeers after reclaim");
    const Bytes snap0 = encodeSnapshot(sims[0].world.state());
    const Bytes snap1 = encodeSnapshot(sims[1].world.state());
    const Bytes snap2 = encodeSnapshot(sims[2].world.state());
    require(snap0 == snap1 && snap1 == snap2,
            "all 3 peers have byte-identical world state after mid-game reconnect & catch-up");
    // Verify rejoinable in-progress LAN beacon encoding/decoding and label formatting.
    {
        constexpr std::uint16_t kRejoinDiscPort = 27968u;
        DedicatedServerConfig rcfg;
        rcfg.bindAddress = QHostAddress::LocalHost;
        rcfg.port = 0;
        rcfg.maxPlayers = 4u;
        rcfg.teamMode = 1;
        rcfg.gameName = QStringLiteral("Rejoin Beacon Arena");
        rcfg.lanDiscoveryPort = kRejoinDiscPort;
        rcfg.netMode = LockstepNetMode::Hybrid;
        QtDedicatedLobbyServer rServer(rcfg);
        require(rServer.start(&err), "rejoin beacon server start: " + err);

        QtLanDiscoveryBrowser rBrowser;
        rBrowser.setExpiryMs(800u);
        require(rBrowser.start(kRejoinDiscPort), "rejoin beacon browser start");
        require(waitUntil([&]() {
                    const auto games = rBrowser.games();
                    return !games.isEmpty() && !games.front().inProgress &&
                           games.front().rejoinableSlots == 0;
                }, 3000),
                "initial lobby beacon discovered before match start");

        QtLockstepPeerClient rp1(0u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);
        QtLockstepPeerClient rp2(0u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);
        QString rp1LastSync;
        QObject::connect(&rp1, &QtLockstepPeerClient::sessionControlReceived,
                         [&](const QString& txt) { rp1LastSync = txt; });
        require(rp1.connectToHost(QHostAddress::LocalHost, rServer.listenPort(), &err) &&
                    rp2.connectToHost(QHostAddress::LocalHost, rServer.listenPort(), &err),
                "rejoin beacon clients connect");
        require(waitUntil([&]() { return rp1.isConnected() && rp2.isConnected(); }),
                "rejoin beacon clients connected");
        require(rp1.sendSessionSetup("Alpha") && rp2.sendSessionSetup("Beta"),
                "rejoin beacon setup");
        require(waitUntil([&]() { return rp1.peerSlot() == 1u && rp2.peerSlot() == 2u; }),
                "rejoin beacon slots assigned");
        // Ready broadcast must sync "r":true and team "t":0/1 in Two Teams mode!
        require(rp2.sendLobbyReady(), "rp2 ready");
        require(waitUntil([&]() {
                    return rp1LastSync.contains("\"r\":true") && rp1LastSync.contains("\"t\":");
                }, 2000),
                "dedicated server synced Ready and Team badges on lobby ready");
        require(rp1.sendLobbyReady(), "rp1 ready");
        require(waitUntil([&]() { return rp1.client().sessionStarted(); }),
                "rejoin beacon match started");

        // Beta drops mid-match -> LAN browser must discover [In Progress • Rejoin / Spectate]!
        rp2.disconnectFromHost();
        require(waitUntil([&]() {
                    for (const auto& g : rBrowser.games()) {
                        if (g.port == rServer.listenPort() && g.inProgress &&
                            g.rejoinableSlots == 1 && g.spectatable &&
                            g.displayLabel().contains("[In Progress • Rejoin / Spectate]")) {
                            return true;
                        }
                    }
                    return false;
                }, 4000),
                "LAN browser discovered [In Progress • Rejoin / Spectate] beacon after mid-match drop");
        std::cout << "  [Rejoin LAN Beacon] PASS: Ready/Team sync + [In Progress • Rejoin / Spectate] beacon verified\n";
    }
    std::cout << "  [Reconnect] PASS: Bob dropped at f=10, caught up via chunked snapshot, "
                 "reclaimed at f=" << *bobRejoinCommitFrame
              << ", byte-identical state at f=" << kEndFrame << "\n";
}

void testLiveSpectatorDropInAndReadOnly() {
    DedicatedServerConfig dcfg;
    dcfg.bindAddress = QHostAddress::LocalHost;
    dcfg.port = 0;
    dcfg.maxPlayers = 4u;
    dcfg.gameName = QStringLiteral("Spectator Arena");
    dcfg.lanDiscoveryPort = 27969u;
    dcfg.netMode = LockstepNetMode::Hybrid;

    QtDedicatedLobbyServer server(dcfg);
    std::string err;
    require(server.start(&err), "spectator dedicated start: " + err);

    QtLanDiscoveryBrowser browser;
    browser.setExpiryMs(800u);
    require(browser.start(dcfg.lanDiscoveryPort), "spectator LAN browser start");

    Pe32NetworkConfig cfg;
    cfg.messageDelayFramesNet = 3;
    cfg.messageResendDelayMs = 100;

    QtLockstepPeerClient p1(0u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);
    QtLockstepPeerClient p2(0u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);
    TestPeerSim sim1, sim2;
    std::uint32_t f1 = 0u, f2 = 0u;
    require(p1.connectToHost(QHostAddress::LocalHost, server.listenPort(), &err) &&
                p2.connectToHost(QHostAddress::LocalHost, server.listenPort(), &err),
            "spectator test players connect");
    require(waitUntil([&]() { return p1.isConnected() && p2.isConnected(); }),
            "spectator test players connected");
    require(p1.sendSessionSetup("Alice") && p2.sendSessionSetup("Bob"), "spectator setup");
    require(waitUntil([&]() { return p1.peerSlot() == 1u && p2.peerSlot() == 2u; }),
            "spectator slots assigned");
    p1.primeInitialLookahead();
    p2.primeInitialLookahead();
    require(p1.sendLobbyReady() && p2.sendLobbyReady(), "spectator ready");
    require(waitUntil([&]() { return p1.client().sessionStarted() && p2.client().sessionStarted(); }),
            "spectator match started");

    // Verify LAN beacon advertises [In Progress • Spectate] while match is active with 0 drops.
    require(waitUntil([&]() {
                for (const auto& g : browser.games()) {
                    if (g.port == server.listenPort() && g.inProgress && g.spectatable &&
                        g.rejoinableSlots == 0 &&
                        g.displayLabel().contains("[In Progress • Spectate]")) {
                        return true;
                    }
                }
                return false;
            }, 4000),
            "LAN browser discovered [In Progress • Spectate] beacon");

    auto packSim = [](const TestPeerSim& sim) -> QByteArray {
        const Bytes wb = encodeSnapshot(sim.world.state());
        QByteArray out;
        const std::uint32_t wLen = static_cast<std::uint32_t>(wb.size());
        out.append(reinterpret_cast<const char*>(&wLen), 4);
        out.append(reinterpret_cast<const char*>(&sim.rngA), 4);
        out.append(reinterpret_cast<const char*>(&sim.rngB), 4);
        out.append(reinterpret_cast<const char*>(wb.data()), static_cast<qsizetype>(wb.size()));
        for (int k = 0; k < 24000; ++k) {
            out.append(static_cast<char>((k * 41 + 7) & 0xff));
        }
        return out;
    };
    auto unpackSim = [](const QByteArray& raw, TestPeerSim& sim) {
        require(raw.size() >= 12, "spectator snapshot too small");
        std::uint32_t wLen = 0, rngA = 0, rngB = 0;
        std::memcpy(&wLen, raw.constData() + 0, 4);
        std::memcpy(&rngA, raw.constData() + 4, 4);
        std::memcpy(&rngB, raw.constData() + 8, 4);
        Bytes wb(reinterpret_cast<const std::uint8_t*>(raw.constData() + 12),
                 reinterpret_cast<const std::uint8_t*>(raw.constData() + 12 + wLen));
        sim.world.restore(decodeSnapshot(wb));
        sim.rngA = rngA;
        sim.rngB = rngB;
    };

    bool donorSent = false;
    QObject::connect(&p1, &QtLockstepPeerClient::snapshotRequestedForReconnect,
                     [&](quint8 targetCode) {
                         donorSent = true;
                         require((targetCode & kSpectatorSnapshotFlag) != 0u,
                                 "donor targetCode has spectator flag");
                         require(p1.sendReconnectSnapshot(targetCode, f1, packSim(sim1), false),
                                 "donor send spectator snapshot");
                     });

    // Advance 12 frames with Alice & Bob.
    for (std::uint32_t f = 0; f < 12u; ++f) {
        if (f == 4u) {
            Pe32LockstepEvent mv;
            mv.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::BattleOrderMove);
            mv.arg1 = 6;
            mv.arg2 = 5;
            p1.queueLocalEvent(mv);
        }
        require(p1.sendFramePacket(f, sim1.samplePrng()) && p2.sendFramePacket(f, sim2.samplePrng()),
                "pre-spec send");
        require(waitUntil([&]() { return p1.canAdvanceFrame(f) && p2.canAdvanceFrame(f); }),
                "pre-spec buffered");
        require(p1.executeFrame(f, [&](const Pe32LockstepEvent& e) { sim1.applyEvent(e); }).status ==
                    Pe32FrameExecuteStatus::Executed,
                "pre-spec exec p1");
        require(p2.executeFrame(f, [&](const Pe32LockstepEvent& e) { sim2.applyEvent(e); }).status ==
                    Pe32FrameExecuteStatus::Executed,
                "pre-spec exec p2");
        (void)sim1.world.step();
        (void)sim2.world.step();
        sim1.advanceRng();
        sim2.advanceRng();
        ++f1;
        ++f2;
    }

    // Spectator drops in mid-match!
    QtLockstepPeerClient spec(0u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);
    TestPeerSim specSim;
    std::uint32_t fSpec = 0u;
    bool specGotControl = false;
    bool specAccepted = false;
    bool specGotSnap = false;
    std::optional<std::uint32_t> specLiveFrame;
    QStringList specChats;
    QObject::connect(&spec, &QtLockstepPeerClient::sessionControlReceived,
                     [&](const QString& txt) {
                         if (txt.contains("\"spectate\":true")) {
                             specGotControl = true;
                         }
                     });
    QObject::connect(&spec, &QtLockstepPeerClient::spectateAccepted, [&](quint8 id) {
        require(id >= 1u, "spectator id >= 1");
        specAccepted = true;
    });
    QObject::connect(&spec, &QtLockstepPeerClient::reconnectSnapshotReceived,
                     [&](quint32 snapFrame, const QByteArray& raw, bool paused) {
                         unpackSim(raw, specSim);
                         fSpec = snapFrame;
                         specGotSnap = true;
                         require(spec.confirmSpectatorSnapshotApplied(snapFrame, paused),
                                 "confirmSpectatorSnapshotApplied");
                     });
    QObject::connect(&spec, &QtLockstepPeerClient::spectateLive,
                     [&](quint32 liveFrame) { specLiveFrame = liveFrame; });
    QObject::connect(&spec, &QtLockstepPeerClient::chatReceived,
                     [&](const QString& line) { specChats.push_back(line); });

    require(spec.connectToHost(QHostAddress::LocalHost, server.listenPort(), &err),
            "spectator connect");
    require(waitUntil([&]() { return spec.isConnected(); }), "spectator connected");
    require(spec.sendSpectateSetup("Observer1"), "sendSpectateSetup");
    require(waitUntil([&]() {
                return specAccepted && specGotControl && donorSent && specGotSnap &&
                       specLiveFrame.has_value();
            }, 5000),
            "spectator snapshot catch-up and SPEC_GO completed");
    require(spec.isSpectator() && server.spectatorCount() == 1, "spectator live on server");

    // Verify read-only enforcement: local queueLocalEvent returns false for spectators!
    Pe32LockstepEvent illegalOrder;
    illegalOrder.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::BattleOrderMove);
    illegalOrder.arg1 = 9;
    illegalOrder.arg2 = 9;
    require(!spec.queueLocalEvent(illegalOrder),
            "spectator queueLocalEvent must be rejected (read-only)");

    // Verify live chat reaches spectator.
    require(p1.sendChatMessage("gl hf everyone"), "p1 chat");
    require(waitUntil([&]() { return !specChats.isEmpty(); }, 2000),
            "spectator received live chat message");

    // Advance players AND spectator together to frame 32.
    const std::uint32_t kEnd = 32u;
    QElapsedTimer guard;
    guard.start();
    while (f1 < kEnd || f2 < kEnd || fSpec < kEnd) {
        require(guard.elapsed() < 8000, "live spectator lockstep timed out");
        if (f1 < kEnd && p1.canAdvanceFrame(f1)) {
            if (f1 == 20u) {
                Pe32LockstepEvent mv;
                mv.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::BattleOrderMove);
                mv.arg1 = 3;
                mv.arg2 = 8;
                p1.queueLocalEvent(mv);
            }
            require(p1.sendFramePacket(f1, sim1.samplePrng()), "p1 post-spec send");
            require(p1.executeFrame(f1, [&](const Pe32LockstepEvent& e) { sim1.applyEvent(e); })
                        .status == Pe32FrameExecuteStatus::Executed,
                    "p1 post-spec exec");
            (void)sim1.world.step();
            sim1.advanceRng();
            ++f1;
        }
        if (f2 < kEnd && p2.canAdvanceFrame(f2)) {
            require(p2.sendFramePacket(f2, sim2.samplePrng()), "p2 post-spec send");
            require(p2.executeFrame(f2, [&](const Pe32LockstepEvent& e) { sim2.applyEvent(e); })
                        .status == Pe32FrameExecuteStatus::Executed,
                    "p2 post-spec exec");
            (void)sim2.world.step();
            sim2.advanceRng();
            ++f2;
        }
        if (fSpec < kEnd && spec.canAdvanceFrame(fSpec)) {
            require(spec.sendFramePacket(fSpec, specSim.samplePrng()), "spec verify PRNG");
            require(spec.executeFrame(fSpec,
                                      [&](const Pe32LockstepEvent& e) { specSim.applyEvent(e); })
                        .status == Pe32FrameExecuteStatus::Executed,
                    "spec live exec");
            (void)specSim.world.step();
            specSim.advanceRng();
            ++fSpec;
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    }

    const Bytes snap1 = encodeSnapshot(sim1.world.state());
    const Bytes snap2 = encodeSnapshot(sim2.world.state());
    const Bytes snapSpec = encodeSnapshot(specSim.world.state());
    require(snap1 == snap2 && snap2 == snapSpec,
            "live spectator world state is byte-identical to both players");
    std::cout << "  [Live Spectator] PASS: drop-in at f=" << *specLiveFrame
              << ", read-only enforced, live chat + byte-identical state at f=" << kEnd << "\n";
}

void testNatPortMapperMockUpnpAndNatPmp() {
    // Part A: Mock UPnP IGD (SSDP UDP responder + HTTP/SOAP control server)
    {
        QTcpServer mockHttp;
        require(mockHttp.listen(QHostAddress::LocalHost, 0), "mock UPnP HTTP listen");
        const std::uint16_t httpPort = mockHttp.serverPort();

        bool sawAddTcp = false;
        bool sawAddUdp = false;
        bool sawGetExtIp = false;
        bool sawDeleteTcp = false;
        bool sawDeleteUdp = false;

        QObject::connect(&mockHttp, &QTcpServer::newConnection, [&]() {
            while (QTcpSocket* s = mockHttp.nextPendingConnection()) {
                QObject::connect(s, &QTcpSocket::readyRead, s, [&, s]() {
                    const QByteArray req = s->readAll();
                    QByteArray body;
                    if (req.startsWith("GET /desc.xml")) {
                        body =
                            "<?xml version=\"1.0\"?>"
                            "<root xmlns=\"urn:schemas-upnp-org:device-1-0\">"
                            "<device><serviceList><service>"
                            "<serviceType>urn:schemas-upnp-org:service:WANIPConnection:1</serviceType>"
                            "<controlURL>/ctl/IPConn</controlURL>"
                            "</service></serviceList></device></root>";
                    } else if (req.contains("AddPortMapping")) {
                        if (req.contains("<NewProtocol>TCP</NewProtocol>")) {
                            sawAddTcp = true;
                        }
                        if (req.contains("<NewProtocol>UDP</NewProtocol>")) {
                            sawAddUdp = true;
                        }
                        body = "<s:Envelope><s:Body><u:AddPortMappingResponse/></s:Body></s:Envelope>";
                    } else if (req.contains("GetExternalIPAddress")) {
                        sawGetExtIp = true;
                        body =
                            "<s:Envelope><s:Body><u:GetExternalIPAddressResponse>"
                            "<NewExternalIPAddress>203.0.113.42</NewExternalIPAddress>"
                            "</u:GetExternalIPAddressResponse></s:Body></s:Envelope>";
                    } else if (req.contains("DeletePortMapping")) {
                        if (req.contains("<NewProtocol>TCP</NewProtocol>")) {
                            sawDeleteTcp = true;
                        }
                        if (req.contains("<NewProtocol>UDP</NewProtocol>")) {
                            sawDeleteUdp = true;
                        }
                        body = "<s:Envelope><s:Body><u:DeletePortMappingResponse/></s:Body></s:Envelope>";
                    }
                    QByteArray resp = "HTTP/1.1 200 OK\r\nContent-Type: text/xml\r\nContent-Length: " +
                                      QByteArray::number(body.size()) +
                                      "\r\nConnection: close\r\n\r\n" + body;
                    s->write(resp);
                    s->flush();
                    s->disconnectFromHost();
                });
                QObject::connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
            }
        });

        QUdpSocket mockSsdp;
        require(mockSsdp.bind(QHostAddress::LocalHost, 0), "mock SSDP bind");
        const std::uint16_t ssdpPort = mockSsdp.localPort();
        QObject::connect(&mockSsdp, &QUdpSocket::readyRead, [&]() {
            while (mockSsdp.hasPendingDatagrams()) {
                QHostAddress sender;
                quint16 senderPort = 0;
                QByteArray dg(static_cast<qsizetype>(mockSsdp.pendingDatagramSize()), '\0');
                mockSsdp.readDatagram(dg.data(), dg.size(), &sender, &senderPort);
                if (dg.contains("M-SEARCH")) {
                    const QByteArray reply =
                        "HTTP/1.1 200 OK\r\n"
                        "ST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\n"
                        "LOCATION: http://127.0.0.1:" +
                        QByteArray::number(httpPort) + "/desc.xml\r\n\r\n";
                    mockSsdp.writeDatagram(reply, sender, senderPort);
                }
            }
        });

        QtNatPortMapper mapper;
        mapper.setSsdpTargetForTests(QHostAddress::LocalHost, ssdpPort);
        mapper.setLocalIpOverrideForTests(QStringLiteral("192.168.1.50"));
        mapper.setTimeoutsForTests(500u, 500u);

        NatPortMapResult got;
        bool succeeded = false;
        QObject::connect(&mapper, &QtNatPortMapper::mappingSucceeded,
                         [&](const NatPortMapResult& r) {
                             got = r;
                             succeeded = true;
                         });
        mapper.mapTcpAndUdp(27960u);
        require(waitUntil([&]() { return succeeded; }, 3000), "mock UPnP mapping succeeded");
        require(got.mapped && got.protocol == NatMapProtocol::UpnpIgd &&
                    got.externalIp == QStringLiteral("203.0.113.42") && got.externalPort == 27960u,
                "mock UPnP result matches");
        require(sawAddTcp && sawAddUdp && sawGetExtIp, "mock UPnP received TCP+UDP+ExtIP SOAP");

        mapper.unmapAll();
        require(waitUntil([&]() { return sawDeleteTcp && sawDeleteUdp; }, 2000),
                "mock UPnP received DeletePortMapping for TCP+UDP");
    }

    // Part B: Mock RFC 6886 NAT-PMP gateway (SSDP times out -> falls back to NAT-PMP)
    {
        QUdpSocket mockNatPmp;
        require(mockNatPmp.bind(QHostAddress::LocalHost, 0), "mock NAT-PMP bind");
        const std::uint16_t natPmpPort = mockNatPmp.localPort();

        bool sawPubAddr = false;
        bool sawMapUdp = false;
        bool sawMapTcp = false;
        bool sawUnmap = false;
        QObject::connect(&mockNatPmp, &QUdpSocket::readyRead, [&]() {
            while (mockNatPmp.hasPendingDatagrams()) {
                QHostAddress sender;
                quint16 senderPort = 0;
                QByteArray dg(static_cast<qsizetype>(mockNatPmp.pendingDatagramSize()), '\0');
                mockNatPmp.readDatagram(dg.data(), dg.size(), &sender, &senderPort);
                if (dg.size() < 2) {
                    continue;
                }
                const auto op = static_cast<std::uint8_t>(dg[1]);
                if (op == 0u) {
                    sawPubAddr = true;
                    QByteArray resp(12, '\0');
                    resp[0] = 0;
                    resp[1] = static_cast<char>(128);
                    resp[8] = static_cast<char>(198);
                    resp[9] = static_cast<char>(51);
                    resp[10] = static_cast<char>(100);
                    resp[11] = static_cast<char>(7);
                    mockNatPmp.writeDatagram(resp, sender, senderPort);
                } else if ((op == 1u || op == 2u) && dg.size() >= 12) {
                    const auto lifetime =
                        (static_cast<std::uint32_t>(static_cast<std::uint8_t>(dg[8])) << 24) |
                        (static_cast<std::uint32_t>(static_cast<std::uint8_t>(dg[9])) << 16) |
                        (static_cast<std::uint32_t>(static_cast<std::uint8_t>(dg[10])) << 8) |
                        static_cast<std::uint32_t>(static_cast<std::uint8_t>(dg[11]));
                    if (lifetime == 0u) {
                        sawUnmap = true;
                        continue;
                    }
                    if (op == 1u) {
                        sawMapUdp = true;
                    } else {
                        sawMapTcp = true;
                    }
                    QByteArray resp(16, '\0');
                    resp[0] = 0;
                    resp[1] = static_cast<char>(128u + op);
                    resp[8] = dg[4];
                    resp[9] = dg[5];
                    resp[10] = dg[6];
                    resp[11] = dg[7];
                    resp[12] = dg[8];
                    resp[13] = dg[9];
                    resp[14] = dg[10];
                    resp[15] = dg[11];
                    mockNatPmp.writeDatagram(resp, sender, senderPort);
                }
            }
        });

        // Bind a silent UDP port for SSDP so SSDP immediately times out in 120 ms.
        QUdpSocket silentSsdp;
        require(silentSsdp.bind(QHostAddress::LocalHost, 0), "silent SSDP bind");

        QtNatPortMapper mapper;
        mapper.setSsdpTargetForTests(QHostAddress::LocalHost, silentSsdp.localPort());
        mapper.setNatPmpGatewayForTests(QHostAddress::LocalHost, natPmpPort);
        mapper.setLocalIpOverrideForTests(QStringLiteral("192.168.1.50"));
        mapper.setTimeoutsForTests(120u, 500u);

        NatPortMapResult got;
        bool succeeded = false;
        QObject::connect(&mapper, &QtNatPortMapper::mappingSucceeded,
                         [&](const NatPortMapResult& r) {
                             got = r;
                             succeeded = true;
                         });
        mapper.mapTcpAndUdp(27960u);
        require(waitUntil([&]() { return succeeded; }, 3000), "mock NAT-PMP fallback succeeded");
        require(got.mapped && got.protocol == NatMapProtocol::NatPmp &&
                    got.externalIp == QStringLiteral("198.51.100.7") && got.externalPort == 27960u,
                "mock NAT-PMP result matches");
        require(sawPubAddr && sawMapUdp && sawMapTcp, "mock NAT-PMP saw pubAddr+UDP+TCP");
        mapper.unmapAll();
        require(waitUntil([&]() { return sawUnmap; }, 2000), "mock NAT-PMP saw lifetime-0 unmap");
    }
    std::cout << "  [UPnP/NAT-PMP] PASS: mock UPnP IGD SOAP + NAT-PMP RFC 6886 map/unmap verified\n";
}

void testNatRelayRoomCodeMatch() {
    QtNatRelayServer relay;
    QString rErr;
    require(relay.startListening(QHostAddress::LocalHost, 0, &rErr),
            "relay start: " + rErr.toStdString());

    DedicatedServerConfig dcfg;
    dcfg.bindAddress = QHostAddress::LocalHost;
    dcfg.port = 0;
    dcfg.maxPlayers = 4u;
    dcfg.gameName = QStringLiteral("Relayed CGNAT Arena");
    dcfg.lanDiscoveryPort = 0;
    dcfg.relayHost = QStringLiteral("127.0.0.1");
    dcfg.relayPort = relay.listenPort();
    dcfg.netMode = LockstepNetMode::Hybrid;

    QtDedicatedLobbyServer server(dcfg);
    std::string err;
    require(server.start(&err), "relayed dedicated start: " + err);
    require(waitUntil([&]() { return !server.relayRoomCode().isEmpty(); }, 3000),
            "dedicated server obtained relay room code");
    const QString roomCode = server.relayRoomCode();
    require(roomCode.size() == 9 && roomCode[4] == QLatin1Char('-'),
            "room code formatted as XXXX-XXXX");

    // Verify invalid room code fails cleanly.
    {
        QtRelayGuestBridge badGuest;
        QString badErr;
        QObject::connect(&badGuest, &QtRelayGuestBridge::errorOccurred,
                         [&](const QString& e) { badErr = e; });
        require(badGuest.start(QHostAddress::LocalHost, relay.listenPort(),
                               QStringLiteral("ZZZZ-9999")),
                "bad guest start");
        require(waitUntil([&]() { return !badErr.isEmpty(); }, 2000),
                "invalid room code returned error");
    }

    // Two guests behind CGNAT join exclusively through the relay using the room code!
    QtRelayGuestBridge gb1, gb2;
    std::uint16_t lp1 = 0, lp2 = 0;
    QObject::connect(&gb1, &QtRelayGuestBridge::readyToConnectLocally,
                     [&](quint16 p) { lp1 = p; });
    QObject::connect(&gb2, &QtRelayGuestBridge::readyToConnectLocally,
                     [&](quint16 p) { lp2 = p; });
    require(gb1.start(QHostAddress::LocalHost, relay.listenPort(), roomCode) &&
                gb2.start(QHostAddress::LocalHost, relay.listenPort(), roomCode.toLower()),
            "relay guest bridges start");
    require(waitUntil([&]() { return lp1 != 0u && lp2 != 0u; }, 3000),
            "relay guest bridges ready");

    Pe32NetworkConfig cfg;
    cfg.messageDelayFramesNet = 2;
    cfg.messageResendDelayMs = 100;
    QtLockstepPeerClient p1(0u, LockstepNetMode::Tcp, Pe32LockstepTransport::TcpIp, cfg);
    QtLockstepPeerClient p2(0u, LockstepNetMode::Tcp, Pe32LockstepTransport::TcpIp, cfg);
    TestPeerSim sim1, sim2;
    QStringList p2Chats;
    QObject::connect(&p2, &QtLockstepPeerClient::chatReceived,
                     [&](const QString& line) { p2Chats.push_back(line); });

    require(p1.connectToHost(QHostAddress::LocalHost, lp1, &err) &&
                p2.connectToHost(QHostAddress::LocalHost, lp2, &err),
            "relayed peers connect");
    require(waitUntil([&]() { return p1.isConnected() && p2.isConnected(); }, 3000),
            "relayed peers connected");
    require(p1.sendSessionSetup("RelayAlice") && p2.sendSessionSetup("RelayBob"),
            "relayed setup");
    require(waitUntil([&]() { return p1.peerSlot() == 1u && p2.peerSlot() == 2u; }, 3000),
            "relayed dynamic slots assigned");
    require(p1.sendChatMessage("hello over NAT relay"), "relayed chat");
    require(waitUntil([&]() { return !p2Chats.isEmpty(); }, 2000), "relayed chat received");

    p1.primeInitialLookahead();
    p2.primeInitialLookahead();
    require(p1.sendLobbyReady() && p2.sendLobbyReady(), "relayed ready");
    require(waitUntil([&]() { return p1.client().sessionStarted() && p2.client().sessionStarted(); },
                      3000),
            "relayed match started");

    for (std::uint32_t f = 0; f < 25u; ++f) {
        if (f == 5u) {
            Pe32LockstepEvent mv;
            mv.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::BattleOrderMove);
            mv.arg1 = 4;
            mv.arg2 = 6;
            p1.queueLocalEvent(mv);
        }
        require(p1.sendFramePacket(f, sim1.samplePrng()) && p2.sendFramePacket(f, sim2.samplePrng()),
                "relayed send");
        require(waitUntil([&]() { return p1.canAdvanceFrame(f) && p2.canAdvanceFrame(f); }, 3000),
                "relayed frame buffered");
        require(p1.executeFrame(f, [&](const Pe32LockstepEvent& e) { sim1.applyEvent(e); }).status ==
                    Pe32FrameExecuteStatus::Executed,
                "relayed exec p1");
        require(p2.executeFrame(f, [&](const Pe32LockstepEvent& e) { sim2.applyEvent(e); }).status ==
                    Pe32FrameExecuteStatus::Executed,
                "relayed exec p2");
        (void)sim1.world.step();
        (void)sim2.world.step();
        sim1.advanceRng();
        sim2.advanceRng();
    }
    require(encodeSnapshot(sim1.world.state()) == encodeSnapshot(sim2.world.state()),
            "relayed 2P match produced byte-identical world state");
    std::cout << "  [NAT Relay] PASS: room=" << roomCode.toStdString()
              << " 2P lockstep + chat over TCP relay, byte-identical state\n";
}

void testTeamChatIsolationAndAlliedMinimapPings() {
    DedicatedServerConfig dcfg;
    dcfg.bindAddress = QHostAddress::LocalHost;
    dcfg.port = 0;
    dcfg.maxPlayers = 4u;
    dcfg.teamMode = 1; // Two Teams: Slots 1 & 3 = Team 1, Slots 2 & 4 = Team 2
    dcfg.gameName = QStringLiteral("2v2 Team Comms Arena");
    dcfg.lanDiscoveryPort = 0;
    dcfg.netMode = LockstepNetMode::Hybrid;

    QtDedicatedLobbyServer server(dcfg);
    std::string err;
    require(server.start(&err), "team comms server start: " + err);

    Pe32NetworkConfig cfg;
    cfg.messageDelayFramesNet = 2;
    cfg.messageResendDelayMs = 100;

    std::vector<std::unique_ptr<QtLockstepPeerClient>> peers;
    std::vector<TestPeerSim> sims;
    std::array<QStringList, 4> peerChats;
    for (int i = 0; i < 4; ++i) {
        auto p = std::make_unique<QtLockstepPeerClient>(
            0u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);
        QObject::connect(p.get(), &QtLockstepPeerClient::chatReceived,
                         [&, i](const QString& line) {
                             peerChats[static_cast<std::size_t>(i)].push_back(line);
                         });
        require(p->connectToHost(QHostAddress::LocalHost, server.listenPort(), &err),
                "team comms connect");
        peers.push_back(std::move(p));
        sims.emplace_back();
    }
    require(waitUntil([&]() {
                for (const auto& p : peers) {
                    if (!p->isConnected()) {
                        return false;
                    }
                }
                return true;
            }),
            "4 peers connected for 2v2");
    for (int i = 0; i < 4; ++i) {
        require(peers[static_cast<std::size_t>(i)]->sendSessionSetup("P" + std::to_string(i + 1)),
                "2v2 setup");
    }
    require(waitUntil([&]() {
                for (int i = 0; i < 4; ++i) {
                    if (peers[static_cast<std::size_t>(i)]->peerSlot() !=
                        static_cast<std::uint8_t>(i + 1)) {
                        return false;
                    }
                }
                return true;
            }),
            "2v2 slots 1..4 assigned");

    // Team 1 (P1 + P3) sends team chat -> P2 & P4 MUST NOT receive it!
    require(peers[0]->sendTeamChatMessage("flank north"), "P1 team chat");
    require(waitUntil([&]() {
                return peerChats[0].join("\n").contains("[Allies] [P1]: flank north") &&
                       peerChats[2].join("\n").contains("[Allies] [P1]: flank north");
            }, 2000),
            "Team 1 (P1 & P3) received Team 1 chat");
    // Team 2 (P2 + P4) sends team chat -> P1 & P3 MUST NOT receive it!
    require(peers[1]->sendTeamChatMessage("defend west"), "P2 team chat");
    require(waitUntil([&]() {
                return peerChats[1].join("\n").contains("[Allies] [P2]: defend west") &&
                       peerChats[3].join("\n").contains("[Allies] [P2]: defend west");
            }, 2000),
            "Team 2 (P2 & P4) received Team 2 chat");
    // Normal All chat reaches all 4 peers!
    require(peers[0]->sendChatMessage("gl hf"), "P1 all chat");
    require(waitUntil([&]() {
                for (int i = 0; i < 4; ++i) {
                    if (!peerChats[static_cast<std::size_t>(i)].join("\n").contains("[P1]: gl hf")) {
                        return false;
                    }
                }
                return true;
            }, 2000),
            "All 4 peers received All chat");
    require(!peerChats[1].join("\n").contains("flank north") &&
                !peerChats[3].join("\n").contains("flank north"),
            "Team 2 never saw Team 1 private chat");
    require(!peerChats[0].join("\n").contains("defend west") &&
                !peerChats[2].join("\n").contains("defend west"),
            "Team 1 never saw Team 2 private chat");

    // Start match and test synchronized Allied Minimap Ping (BattleOrderSpecial arg0=1).
    for (auto& p : peers) {
        p->primeInitialLookahead();
        require(p->sendLobbyReady(), "2v2 ready");
    }
    require(waitUntil([&]() {
                for (const auto& p : peers) {
                    if (!p->client().sessionStarted()) {
                        return false;
                    }
                }
                return true;
            }),
            "2v2 session started");

    std::array<bool, 4> sawPingEvent{false, false, false, false};
    for (std::uint32_t f = 0; f < 10u; ++f) {
        for (int i = 0; i < 4; ++i) {
            auto& p = *peers[static_cast<std::size_t>(i)];
            if (f == 3u && i == 0) {
                require(p.sendAlliedMinimapPing(14, 22, 0), "P1 sendAlliedMinimapPing");
            }
            require(p.sendFramePacket(f, sims[static_cast<std::size_t>(i)].samplePrng()),
                    "2v2 send");
        }
        require(waitUntil([&]() {
                    for (const auto& p : peers) {
                        if (!p->canAdvanceFrame(f)) {
                            return false;
                        }
                    }
                    return true;
                }),
                "2v2 frame buffered");
        for (int i = 0; i < 4; ++i) {
            const auto rep = peers[static_cast<std::size_t>(i)]->executeFrame(
                f, [&](const Pe32LockstepEvent& ev) {
                    if (ev.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::BattleOrderSpecial) &&
                        ev.peerSlot == 1u && ev.arg0 == 1u && ev.arg1 == 14 && ev.arg2 == 22) {
                        sawPingEvent[static_cast<std::size_t>(i)] = true;
                    }
                    sims[static_cast<std::size_t>(i)].applyEvent(ev);
                });
            require(rep.status == Pe32FrameExecuteStatus::Executed, "2v2 exec");
            (void)sims[static_cast<std::size_t>(i)].world.step();
            sims[static_cast<std::size_t>(i)].advanceRng();
        }
    }
    for (int i = 0; i < 4; ++i) {
        require(sawPingEvent[static_cast<std::size_t>(i)], "all peers executed BattleOrderSpecial ping");
    }
    const Bytes refSnap = encodeSnapshot(sims[0].world.state());
    for (int i = 1; i < 4; ++i) {
        require(encodeSnapshot(sims[static_cast<std::size_t>(i)].world.state()) == refSnap,
                "allied ping preserved byte-identical world state");
    }
    std::cout << "  [Team Chat & Pings] PASS: 2v2 private team chat isolation + synchronized minimap pings\n";
}

void testDedicatedAdminConsoleBanAndSpectatorModeration() {
    DedicatedServerConfig dcfg;
    dcfg.bindAddress = QHostAddress::LocalHost;
    dcfg.port = 0;
    dcfg.maxPlayers = 4u;
    dcfg.teamMode = 1;
    dcfg.gameName = QStringLiteral("Admin Moderation Arena");
    dcfg.lanDiscoveryPort = 0;
    dcfg.netMode = LockstepNetMode::Hybrid;

    QtDedicatedLobbyServer server(dcfg);
    std::string err;
    require(server.start(&err), "admin test dedicated start: " + err);

    require(server.executeAdminCommand("help").contains("kickspec"), "admin help lists commands");
    require(server.executeAdminCommand("status").contains("LOBBY"), "admin status shows LOBBY");
    require(server.executeAdminCommand("map greek-ruins Greek Ruins").contains("Greek Ruins"),
            "admin map changed");
    require(server.executeAdminCommand("ai 1").contains("1"), "admin ai filler set");
    require(server.executeAdminCommand("ai 0").contains("0"), "admin ai filler cleared");

    Pe32NetworkConfig cfg;
    cfg.messageDelayFramesNet = 2;
    cfg.messageResendDelayMs = 100;

    QtLockstepPeerClient p1(0u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);
    QtLockstepPeerClient p2(0u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);
    TestPeerSim sim1, sim2;
    QStringList p1Chats, p2Chats;
    QString p1LastSync;
    QObject::connect(&p1, &QtLockstepPeerClient::chatReceived,
                     [&](const QString& line) { p1Chats.push_back(line); });
    QObject::connect(&p2, &QtLockstepPeerClient::chatReceived,
                     [&](const QString& line) { p2Chats.push_back(line); });
    QObject::connect(&p1, &QtLockstepPeerClient::sessionControlReceived,
                     [&](const QString& txt) { p1LastSync = txt; });

    require(p1.connectToHost(QHostAddress::LocalHost, server.listenPort(), &err) &&
                p2.connectToHost(QHostAddress::LocalHost, server.listenPort(), &err),
            "admin test peers connect");
    require(waitUntil([&]() { return p1.isConnected() && p2.isConnected(); }),
            "admin test peers connected");
    require(p1.sendSessionSetup("Alice") && p2.sendSessionSetup("Bob"), "admin test setup");
    require(waitUntil([&]() { return p1.peerSlot() == 1u && p2.peerSlot() == 2u; }),
            "admin test slots assigned");

    // Admin announcement reaches all players.
    require(server.executeAdminCommand("say Welcome wizards").contains("[Server]: Welcome wizards"),
            "admin say returned broadcast confirmation");
    require(waitUntil([&]() {
                return p1Chats.join("\n").contains("[Server]: Welcome wizards") &&
                       p2Chats.join("\n").contains("[Server]: Welcome wizards");
            }, 2000),
            "players received admin say announcement");

    // Guest (Bob, slot 2) toggles own team from T2 (1) -> T1 (0) -> back to T2 (1).
    require(p2.sendSessionControl("{\"k\":\"pref\",\"p\":7,\"c\":1,\"h\":0,\"t\":0}"),
            "Bob self-team toggle to T1");
    require(waitUntil([&]() {
                return server.executeAdminCommand("status").contains("Slot 2: Bob (Human) [T1]");
            }, 2000),
            "Dedicated server updated Bob to T1 from guest pref");
    require(p2.sendSessionControl("{\"k\":\"pref\",\"p\":7,\"c\":1,\"h\":0,\"t\":1}"),
            "Bob self-team toggle back to T2");
    require(waitUntil([&]() {
                return server.executeAdminCommand("status").contains("Slot 2: Bob (Human) [T2]");
            }, 2000),
            "Dedicated server updated Bob back to T2");

    // Start match and connect a Live Spectator to test spectator chat, mute, and kickspec.
    p1.primeInitialLookahead();
    p2.primeInitialLookahead();
    require(p1.sendLobbyReady() && p2.sendLobbyReady(), "admin match ready");
    require(waitUntil([&]() { return p1.client().sessionStarted() && p2.client().sessionStarted(); }),
            "admin match started");

    QObject::connect(&p1, &QtLockstepPeerClient::snapshotRequestedForReconnect,
                     [&](quint8 targetCode) {
                         const Bytes wb = encodeSnapshot(sim1.world.state());
                         QByteArray raw(reinterpret_cast<const char*>(wb.data()),
                                        static_cast<qsizetype>(wb.size()));
                         (void)p1.sendReconnectSnapshot(targetCode, 0u, raw, false);
                     });

    QtLockstepPeerClient spec(0u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);
    QStringList specChats;
    bool specLive = false;
    QObject::connect(&spec, &QtLockstepPeerClient::chatReceived,
                     [&](const QString& line) { specChats.push_back(line); });
    QObject::connect(&spec, &QtLockstepPeerClient::reconnectSnapshotReceived,
                     [&](quint32 sf, const QByteArray&, bool paused) {
                         (void)spec.confirmSpectatorSnapshotApplied(sf, paused);
                     });
    QObject::connect(&spec, &QtLockstepPeerClient::spectateLive,
                     [&](quint32) { specLive = true; });
    require(spec.connectToHost(QHostAddress::LocalHost, server.listenPort(), &err),
            "admin test spec connect");
    require(waitUntil([&]() { return spec.isConnected(); }), "admin test spec connected");
    require(spec.sendSpectateSetup("CarolObs"), "admin test spec setup");
    require(waitUntil([&]() { return specLive; }, 3000), "admin test spec live");

    // Unmuted spectator chat reaches players.
    require(spec.sendChatMessage("nice opening"), "spec unmuted chat");
    require(waitUntil([&]() {
                return p1Chats.join("\n").contains("[Spectator] [CarolObs]: nice opening");
            }, 2000),
            "players received unmuted spectator chat");

    // Admin mutes spectator chat -> spectator gets mute notice, players do NOT see message.
    require(server.executeAdminCommand("mute-spectators on").contains("ON"),
            "admin muted spectators");
    require(spec.sendChatMessage("muted msg"), "spec muted chat attempt");
    require(waitUntil([&]() {
                return specChats.join("\n").contains("Spectator chat is muted");
            }, 2000),
            "spectator received mute notice");
    require(!p1Chats.join("\n").contains("muted msg"), "muted spectator chat blocked from players");

    // Admin kicks spectator cleanly.
    require(server.executeAdminCommand("kickspec 1").contains("Kicked spectator #1"),
            "admin kickspec succeeded");
    require(waitUntil([&]() { return server.spectatorCount() == 0; }, 2000),
            "spectator removed by kickspec");

    // Admin bans slot 2 (Bob) -> Bob kicked, 127.0.0.1 banned, new connections rejected until unbanned!
    require(server.executeAdminCommand("ban 2").contains("Banned IP 127.0.0.1"),
            "admin ban slot 2 succeeded");
    require(server.executeAdminCommand("bans").contains("127.0.0.1"), "admin bans lists 127.0.0.1");

    QtLockstepPeerClient bannedClient(0u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);
    QString banReject;
    QObject::connect(&bannedClient, &QtLockstepPeerClient::sessionControlReceived,
                     [&](const QString& txt) { banReject = txt; });
    require(bannedClient.connectToHost(QHostAddress::LocalHost, server.listenPort(), &err),
            "banned client connect attempt");
    require(waitUntil([&]() { return banReject.contains("Banned from this server"); }, 2000),
            "banned IP rejected immediately on connect");

    require(server.executeAdminCommand("unban 127.0.0.1").contains("Unbanned IP 127.0.0.1"),
            "admin unban succeeded");
    const std::uint32_t seedBefore = server.currentSeed();
    require(server.executeAdminCommand("rematch").contains("Lobby reset"),
            "admin rematch succeeded");
    require(server.currentSeed() == seedBefore + 1u, "admin rematch incremented seed");
    std::cout << "  [Admin & Moderation] PASS: console cmds, guest team toggle, spec mute/kick, IP ban/unban\n";
}

QByteArray httpGetSync(std::uint16_t port, const QByteArray& path) {
    QTcpSocket sock;
    sock.connectToHost(QHostAddress::LocalHost, port);
    QByteArray resp;
    bool done = false;
    QObject::connect(&sock, &QTcpSocket::connected, [&]() {
        sock.write("GET " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n");
        sock.flush();
    });
    QObject::connect(&sock, &QTcpSocket::readyRead, [&]() { resp.append(sock.readAll()); });
    QObject::connect(&sock, &QTcpSocket::disconnected, [&]() { done = true; });
    (void)waitUntil([&]() { return done; }, 3000);
    resp.append(sock.readAll());
    return resp;
}

void testDedicatedConfigPersistencePasswordAndHttpStatus() {
    QTemporaryDir tmp;
    require(tmp.isValid(), "temp dir valid for dedicated config/bans test");
    const QString cfgPath = tmp.filePath(QStringLiteral("dedicated-server.json"));
    const QString bansPath = tmp.filePath(QStringLiteral("state/bans.json"));

    QFile cfgFile(cfgPath);
    require(cfgFile.open(QIODevice::WriteOnly | QIODevice::Truncate), "write dedicated config json");
    cfgFile.write(QByteArrayLiteral(R"({
      "name": "Ops Arena",
      "host": "127.0.0.1",
      "port": 0,
      "max_players": 4,
      "map_id": "greek-isles",
      "map_name": "Greek Isles",
      "ai": 1,
      "teams": "teams",
      "sp1": true,
      "seed": 777,
      "discovery_port": 0,
      "password": "open-sesame",
      "status_host": "127.0.0.1",
      "status_port": 0
    })"));
    cfgFile.close();

    DedicatedServerConfig dcfg;
    QString cfgErr;
    require(loadDedicatedServerConfigFromJson(cfgPath, dcfg, &cfgErr),
            "loadDedicatedServerConfigFromJson succeeded: " + cfgErr.toStdString());
    require(dcfg.gameName == QStringLiteral("Ops Arena"), "json name parsed");
    require(dcfg.mapId == QStringLiteral("greek-isles") &&
                dcfg.mapName == QStringLiteral("Greek Isles"),
            "json map parsed");
    require(dcfg.maxPlayers == 4u && dcfg.aiFillers == 1 && dcfg.teamMode == 1 && dcfg.sp1Balance,
            "json rules parsed");
    require(dcfg.initialSeed == 777u && dcfg.password == QStringLiteral("open-sesame"),
            "json seed & password parsed");
    require(dcfg.statusHttpPort.has_value() && *dcfg.statusHttpPort == 0u,
            "json status_port=0 parsed");
    dcfg.bansFilePath = bansPath;

    // Pick a free ephemeral LAN discovery port to verify [Locked] beacon flag too.
    QUdpSocket probeUdp;
    require(probeUdp.bind(QHostAddress::LocalHost, 0), "probe ephemeral discovery port");
    const std::uint16_t discPort = probeUdp.localPort();
    probeUdp.close();
    dcfg.lanDiscoveryPort = discPort;

    QtDedicatedLobbyServer server(dcfg);
    std::string err;
    require(server.start(&err), "start dedicated server with config+password+http: " + err);
    require(server.statusHttpPort() != 0u, "HTTP status endpoint bound ephemeral port");

    // Verify LAN beacon advertises passwordRequired ([Locked]).
    QtLanDiscoveryBrowser browser;
    require(browser.start(discPort), "start LAN browser for locked beacon");
    require(waitUntil([&]() {
                const auto gs = browser.games();
                return !gs.isEmpty() && gs.front().passwordRequired &&
                       gs.front().displayLabel().contains(QStringLiteral("[Locked]"));
            }, 3000),
            "LAN beacon advertised passwordRequired [Locked]");
    browser.stop();

    Pe32NetworkConfig cfg;
    cfg.messageDelayFramesLan = 2;
    cfg.messageDelayFramesNet = 2;

    // 1. Missing password rejected.
    QtLockstepPeerClient noPw(0u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);
    QString noPwRej;
    QObject::connect(&noPw, &QtLockstepPeerClient::sessionControlReceived,
                     [&](const QString& t) { noPwRej = t; });
    require(noPw.connectToHost(QHostAddress::LocalHost, server.listenPort(), &err),
            "noPw connect");
    require(waitUntil([&]() { return noPw.isConnected(); }, 2000), "noPw connected");
    require(noPw.sendSessionSetup("Intruder"), "noPw sendSessionSetup");
    require(waitUntil([&]() { return noPwRej.contains("Room password required"); }, 2000),
            "missing password rejected cleanly");

    // 2. Wrong password rejected.
    QtLockstepPeerClient badPw(0u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);
    badPw.setJoinPassword(QStringLiteral("wrong-pw"));
    QString badPwRej;
    QObject::connect(&badPw, &QtLockstepPeerClient::sessionControlReceived,
                     [&](const QString& t) { badPwRej = t; });
    require(badPw.connectToHost(QHostAddress::LocalHost, server.listenPort(), &err),
            "badPw connect");
    require(waitUntil([&]() { return badPw.isConnected(); }, 2000), "badPw connected");
    require(badPw.sendSessionSetup("Intruder2"), "badPw sendSessionSetup");
    require(waitUntil([&]() { return badPwRej.contains("Incorrect room password"); }, 2000),
            "wrong password rejected cleanly");

    // 3. Correct password accepted into Slot 1.
    QtLockstepPeerClient p1(0u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);
    p1.setJoinPassword(QStringLiteral("open-sesame"));
    require(p1.connectToHost(QHostAddress::LocalHost, server.listenPort(), &err), "p1 connect");
    require(waitUntil([&]() { return p1.isConnected(); }, 2000), "p1 connected");
    require(p1.sendSessionSetup("Alice"), "p1 sendSessionSetup");
    require(waitUntil([&]() { return p1.peerSlot() == 1u; }, 2000),
            "correct password granted slot 1");

    // 4. Admin clears password -> passwordless p2 connects into Slot 2.
    require(server.executeAdminCommand("password clear").contains("cleared"),
            "admin password clear succeeded");
    QtLockstepPeerClient p2(0u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);
    require(p2.connectToHost(QHostAddress::LocalHost, server.listenPort(), &err), "p2 connect");
    require(waitUntil([&]() { return p2.isConnected(); }, 2000), "p2 connected");
    require(p2.sendSessionSetup("Bob"), "p2 sendSessionSetup");
    require(waitUntil([&]() { return p2.peerSlot() == 2u; }, 2000),
            "passwordless p2 granted slot 2 after password clear");

    // 5. Verify HTTP /health, /status, and 404.
    const QByteArray healthResp = httpGetSync(server.statusHttpPort(), "/health");
    require(healthResp.startsWith("HTTP/1.1 200 OK") && healthResp.contains(R"({"ok":true})"),
            "HTTP /health returned 200 OK");
    const QByteArray statusResp = httpGetSync(server.statusHttpPort(), "/status");
    require(statusResp.startsWith("HTTP/1.1 200 OK"), "HTTP /status returned 200 OK");
    const qsizetype bodySep = statusResp.indexOf("\r\n\r\n");
    require(bodySep > 0, "HTTP /status has header/body separator");
    const QJsonDocument statusDoc = QJsonDocument::fromJson(statusResp.mid(bodySep + 4));
    require(statusDoc.isObject(), "HTTP /status body is valid JSON");
    const QJsonObject st = statusDoc.object();
    require(st.value("name").toString() == QStringLiteral("Ops Arena") &&
                st.value("state").toString() == QStringLiteral("lobby") &&
                st.value("human_players").toInt() == 2 &&
                st.value("password_required").toBool(true) == false &&
                st.value("players").toArray().size() >= 2,
            "HTTP /status JSON matches live lobby state");
    const QByteArray missingResp = httpGetSync(server.statusHttpPort(), "/nope");
    require(missingResp.startsWith("HTTP/1.1 404 Not Found"), "HTTP unknown path returned 404");

    // 6. Persistent bans.json across server restart!
    require(server.executeAdminCommand("ban 10.20.30.40").contains("10.20.30.40"),
            "admin banned 10.20.30.40");
    require(QFile::exists(bansPath), "bans.json created atomically on ban");
    p1.disconnectFromHost();
    p2.disconnectFromHost();
    server.stop();

    dcfg.lanDiscoveryPort = 0u;
    QtDedicatedLobbyServer restarted(dcfg);
    require(restarted.start(&err), "restarted server started");
    require(restarted.transport().isAddressBanned(QHostAddress(QStringLiteral("10.20.30.40"))),
            "restarted server reloaded 10.20.30.40 from bans.json");
    require(restarted.executeAdminCommand("unban 10.20.30.40").contains("Unbanned"),
            "restarted server unbanned 10.20.30.40");
    restarted.stop();

    QtDedicatedLobbyServer restarted2(dcfg);
    require(restarted2.start(&err), "second restart started");
    require(!restarted2.transport().isAddressBanned(QHostAddress(QStringLiteral("10.20.30.40"))),
            "unban persisted across restart");
    restarted2.stop();

    std::cout << "  [Config/Bans/Auth/HTTP] PASS: JSON config, room password, [Locked] beacon, persistent bans.json, HTTP /health & /status\n";
}

void testUdpRelayFastPathAndFallback() {
    // Part 1: Hybrid Guest over UDP-enabled NAT relay automatically upgrades to UDP fast-path.
    {
        QtNatRelayServer relay;
        QString relayErr;
        require(relay.startListening(QHostAddress::LocalHost, 0, &relayErr),
                "start UDP-enabled relay: " + relayErr.toStdString());
        require(relay.isUdpRelayListening() && relay.udpRelayPort() == relay.listenPort(),
                "relay bound UDP fast-path on same port as TCP");

        QtLockstepHostServer host(LockstepNetMode::Hybrid);
        host.expectPeerSlot(1u, "Alice");
        host.expectPeerSlot(2u, "Bob");
        std::string err;
        require(host.startListening(QHostAddress::LocalHost, 0, &err), "start host: " + err);
        require(host.isHybridUdpListening(), "host hybrid UDP listening");

        QtRelayHostBridge hostBridge;
        QString roomCode;
        QObject::connect(&hostBridge, &QtRelayHostBridge::roomCreated,
                         [&](const QString& code) { roomCode = code; });
        require(hostBridge.start(QHostAddress::LocalHost, relay.listenPort(), host.listenPort()),
                "start host relay bridge");
        require(waitUntil([&]() { return !roomCode.isEmpty() && hostBridge.isUdpFastPathReady(); },
                          3000),
                "host relay bridge registered TCP room + UDP fast-path");

        QtRelayGuestBridge guestBridge;
        std::uint16_t localBridgePort = 0;
        QObject::connect(&guestBridge, &QtRelayGuestBridge::readyToConnectLocally,
                         [&](quint16 p) { localBridgePort = p; });
        require(guestBridge.start(QHostAddress::LocalHost, relay.listenPort(), roomCode),
                "start guest relay bridge");
        require(waitUntil([&]() {
                    return localBridgePort != 0u && guestBridge.isUdpFastPathReady();
                }, 3000),
                "guest relay bridge joined room + registered UDP fast-path");

        Pe32NetworkConfig cfg;
        cfg.messageDelayFramesLan = 2;
        cfg.messageDelayFramesNet = 2;
        QtLockstepPeerClient p1(1u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);
        QtLockstepPeerClient p2(2u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);
        require(p1.connectToHost(QHostAddress::LocalHost, host.listenPort(), &err), "p1 connect");
        require(p2.connectToHost(QHostAddress::LocalHost, localBridgePort, &err),
                "p2 connect via relay guest bridge");
        require(waitUntil([&]() { return p1.isConnected() && p2.isConnected(); }, 3000),
                "both peers connected");
        require(p1.sendSessionSetup("Alice") && p2.sendSessionSetup("Bob"), "setup");
        require(waitUntil([&]() {
                    return p1.isUdpFastPathActive() && p2.isUdpFastPathActive() &&
                           host.isPeerUsingUdpFastPath(2u);
                }, 3000),
                "relayed Guest automatically upgraded to UDP fast-path");
        require(relay.udpPacketsRelayed() >= 2u, "UDP probe/pong actually flowed through relay");

        require(p1.sendLobbyReady() && p2.sendLobbyReady(), "ready");
        require(waitUntil([&]() {
                    return p1.client().sessionStarted() && p2.client().sessionStarted();
                }, 3000),
                "session started");

        TestPeerSim sim1, sim2;
        p1.primeInitialLookahead();
        p2.primeInitialLookahead();
        for (std::uint32_t f = 0; f < 20u; ++f) {
            if (f == 4u) {
                Pe32LockstepEvent mv;
                mv.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::BattleOrderMove);
                mv.arg1 = 4;
                mv.arg2 = 6;
                p1.queueLocalEvent(mv);
            }
            if (f == 7u) {
                Pe32LockstepEvent mv;
                mv.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::BattleOrderMove);
                mv.arg1 = 5;
                mv.arg2 = 3;
                p2.queueLocalEvent(mv);
            }
            require(p1.sendFramePacket(f, sim1.samplePrng()), "p1 frame");
            require(p2.sendFramePacket(f, sim2.samplePrng()), "p2 frame");
            require(waitUntil([&]() { return p1.canAdvanceFrame(f) && p2.canAdvanceFrame(f); },
                              3000),
                    "UDP relayed frame " + std::to_string(f) + " ready");
            auto r1 = p1.executeFrame(f, [&](const Pe32LockstepEvent& ev) { sim1.applyEvent(ev); });
            auto r2 = p2.executeFrame(f, [&](const Pe32LockstepEvent& ev) { sim2.applyEvent(ev); });
            require(r1.status == Pe32FrameExecuteStatus::Executed &&
                        r2.status == Pe32FrameExecuteStatus::Executed,
                    "UDP relayed frame executed");
            (void)sim1.world.step();
            (void)sim2.world.step();
            sim1.advanceRng();
            sim2.advanceRng();
        }
        require(encodeSnapshot(sim1.world.state()) == encodeSnapshot(sim2.world.state()),
                "UDP relayed 2P match produced byte-identical worlds");
        require(relay.udpPacketsRelayed() >= 30u,
                "battle frames flowed over UDP relay (got " +
                    std::to_string(relay.udpPacketsRelayed()) + ")");
        std::cout << "  [UDP Relay Fast-Path] PASS: room=" << roomCode.toStdString()
                  << " udpRelayed=" << relay.udpPacketsRelayed()
                  << " byte-identical 20 frames\n";
    }

    // Part 2: Relay with UDP disabled (--no-udp) transparently falls back to TCP for Hybrid Guest.
    {
        QtNatRelayServer tcpOnlyRelay;
        tcpOnlyRelay.setUdpRelayEnabled(false);
        QString relayErr;
        require(tcpOnlyRelay.startListening(QHostAddress::LocalHost, 0, &relayErr),
                "start TCP-only relay");
        require(!tcpOnlyRelay.isUdpRelayListening(), "UDP disabled on TCP-only relay");

        QtLockstepHostServer host(LockstepNetMode::Hybrid);
        host.expectPeerSlot(1u, "Alice");
        host.expectPeerSlot(2u, "Bob");
        std::string err;
        require(host.startListening(QHostAddress::LocalHost, 0, &err), "start host");

        QtRelayHostBridge hostBridge;
        QString roomCode;
        QObject::connect(&hostBridge, &QtRelayHostBridge::roomCreated,
                         [&](const QString& code) { roomCode = code; });
        require(hostBridge.start(QHostAddress::LocalHost, tcpOnlyRelay.listenPort(),
                                 host.listenPort()),
                "start hostBridge TCP-only");
        require(waitUntil([&]() { return !roomCode.isEmpty(); }, 3000), "room created");

        QtRelayGuestBridge guestBridge;
        std::uint16_t localBridgePort = 0;
        QObject::connect(&guestBridge, &QtRelayGuestBridge::readyToConnectLocally,
                         [&](quint16 p) { localBridgePort = p; });
        require(guestBridge.start(QHostAddress::LocalHost, tcpOnlyRelay.listenPort(), roomCode),
                "start guestBridge TCP-only");
        require(waitUntil([&]() { return localBridgePort != 0u; }, 3000), "guest joined");

        Pe32NetworkConfig cfg;
        cfg.messageDelayFramesLan = 2;
        cfg.messageDelayFramesNet = 2;
        QtLockstepPeerClient p1(1u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);
        QtLockstepPeerClient p2(2u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);
        require(p1.connectToHost(QHostAddress::LocalHost, host.listenPort(), &err), "p1 connect");
        require(p2.connectToHost(QHostAddress::LocalHost, localBridgePort, &err), "p2 connect");
        require(waitUntil([&]() { return p1.isConnected() && p2.isConnected(); }, 3000),
                "connected");
        require(p1.sendSessionSetup("Alice") && p2.sendSessionSetup("Bob"), "setup");
        require(p1.sendLobbyReady() && p2.sendLobbyReady(), "ready");
        require(waitUntil([&]() {
                    return p1.client().sessionStarted() && p2.client().sessionStarted();
                }, 3000),
                "TCP-only relayed session started");
        require(!p2.isUdpFastPathActive(), "Hybrid Guest stays on TCP when relay disables UDP");

        TestPeerSim sim1, sim2;
        p1.primeInitialLookahead();
        p2.primeInitialLookahead();
        for (std::uint32_t f = 0; f < 10u; ++f) {
            require(p1.sendFramePacket(f, sim1.samplePrng()), "p1 frame");
            require(p2.sendFramePacket(f, sim2.samplePrng()), "p2 frame");
            require(waitUntil([&]() { return p1.canAdvanceFrame(f) && p2.canAdvanceFrame(f); },
                              3000),
                    "TCP-fallback relayed frame ready");
            (void)p1.executeFrame(f, [&](const Pe32LockstepEvent& ev) { sim1.applyEvent(ev); });
            (void)p2.executeFrame(f, [&](const Pe32LockstepEvent& ev) { sim2.applyEvent(ev); });
            (void)sim1.world.step();
            (void)sim2.world.step();
            sim1.advanceRng();
            sim2.advanceRng();
        }
        require(encodeSnapshot(sim1.world.state()) == encodeSnapshot(sim2.world.state()),
                "TCP-fallback relayed match identical");
        std::cout << "  [UDP Relay Fallback] PASS: Hybrid Guest gracefully fell back to TCP when relay disabled UDP\n";
    }
}

void testTlsEncryptedLockstepAndTlsRelay() {
    if (!isTlsRuntimeSupported()) {
        std::cout << "  [TLS Transport] SKIP: Qt SSL backend unavailable\n";
        return;
    }
    QTemporaryDir tmp;
    require(tmp.isValid(), "temp dir for TLS cert generation");
    const QString certPath = tmp.filePath(QStringLiteral("server.crt"));
    const QString keyPath = tmp.filePath(QStringLiteral("server.key"));
    const int genRc = QProcess::execute(
        QStringLiteral("openssl"),
        {QStringLiteral("req"), QStringLiteral("-x509"), QStringLiteral("-newkey"),
         QStringLiteral("ec"), QStringLiteral("-pkeyopt"),
         QStringLiteral("ec_paramgen_curve:prime256v1"), QStringLiteral("-nodes"),
         QStringLiteral("-days"), QStringLiteral("1"), QStringLiteral("-subj"),
         QStringLiteral("/CN=127.0.0.1"), QStringLiteral("-addext"),
         QStringLiteral("subjectAltName=IP:127.0.0.1,DNS:localhost"), QStringLiteral("-keyout"),
         keyPath, QStringLiteral("-out"), certPath});
    require(genRc == 0 && QFile::exists(certPath) && QFile::exists(keyPath),
            "generated ephemeral test TLS cert & key via openssl");

    TlsServerConfig srvTls;
    srvTls.enabled = true;
    srvTls.certPath = certPath;
    srvTls.keyPath = keyPath;

    TlsClientConfig cliTls;
    cliTls.enabled = true;
    cliTls.caCertPath = certPath;
    cliTls.allowSelfSigned = false; // Strict verification against our temp cert as CA!

    // Part 1: Direct TLS 1.2+ Dedicated Server + Hybrid UDP Fast-Path + [TLS] beacon + /status.
    {
        QUdpSocket probeUdp;
        require(probeUdp.bind(QHostAddress::LocalHost, 0), "probe disc port");
        const std::uint16_t discPort = probeUdp.localPort();
        probeUdp.close();

        DedicatedServerConfig dcfg;
        dcfg.bindAddress = QHostAddress::LocalHost;
        dcfg.port = 0u;
        dcfg.gameName = QStringLiteral("TLS Arena");
        dcfg.lanDiscoveryPort = discPort;
        dcfg.tlsServer = srvTls;
        dcfg.statusHttpPort = 0u;

        QtDedicatedLobbyServer server(dcfg);
        std::string err;
        require(server.start(&err), "start TLS dedicated server: " + err);
        require(server.isTlsEnabled() && server.isHybridUdpListening(),
                "dedicated server has TLS + Hybrid UDP active");
        require(server.buildStatusJson().value(QStringLiteral("tls_enabled")).toBool(false),
                "status JSON reports tls_enabled=true");

        QtLanDiscoveryBrowser browser;
        require(browser.start(discPort), "start LAN browser for TLS beacon");
        require(waitUntil([&]() {
                    const auto gs = browser.games();
                    return !gs.isEmpty() && gs.front().tlsRequired &&
                           gs.front().displayLabel().contains(QStringLiteral("[TLS]"));
                }, 3000),
                "LAN beacon advertises [TLS]");
        browser.stop();

        Pe32NetworkConfig cfg;
        cfg.messageDelayFramesLan = 2;
        cfg.messageDelayFramesNet = 2;
        QtLockstepPeerClient p1(0u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);
        QtLockstepPeerClient p2(0u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);
        p1.setTlsConfig(cliTls);
        p2.setTlsConfig(cliTls);

        require(p1.connectToHost(QHostAddress::LocalHost, server.listenPort(), &err),
                "TLS p1 connect");
        require(p2.connectToHost(QHostAddress::LocalHost, server.listenPort(), &err),
                "TLS p2 connect");
        require(waitUntil([&]() {
                    return p1.isConnected() && p2.isConnected() &&
                           p1.isTlsEncrypted() && p2.isTlsEncrypted();
                }, 4000),
                "both clients completed strict TLS 1.2+ handshake");

        require(p1.sendSessionSetup("AliceTls") && p2.sendSessionSetup("BobTls"), "TLS setup");
        require(waitUntil([&]() {
                    return p1.peerSlot() == 1u && p2.peerSlot() == 2u &&
                           p1.isUdpFastPathActive() && p2.isUdpFastPathActive();
                }, 4000),
                "TLS clients assigned slots + upgraded to Hybrid UDP fast-path");
        require(p1.sendLobbyReady() && p2.sendLobbyReady(), "TLS ready");
        require(waitUntil([&]() {
                    return p1.client().sessionStarted() && p2.client().sessionStarted();
                }, 4000),
                "TLS session started");

        TestPeerSim sim1, sim2;
        p1.primeInitialLookahead();
        p2.primeInitialLookahead();
        for (std::uint32_t f = 0; f < 15u; ++f) {
            require(p1.sendFramePacket(f, sim1.samplePrng()), "TLS p1 frame");
            require(p2.sendFramePacket(f, sim2.samplePrng()), "TLS p2 frame");
            require(waitUntil([&]() { return p1.canAdvanceFrame(f) && p2.canAdvanceFrame(f); },
                              3000),
                    "TLS frame ready");
            (void)p1.executeFrame(f, [&](const Pe32LockstepEvent& ev) { sim1.applyEvent(ev); });
            (void)p2.executeFrame(f, [&](const Pe32LockstepEvent& ev) { sim2.applyEvent(ev); });
            (void)sim1.world.step();
            (void)sim2.world.step();
            sim1.advanceRng();
            sim2.advanceRng();
        }
        require(encodeSnapshot(sim1.world.state()) == encodeSnapshot(sim2.world.state()),
                "TLS+UDP 2P match byte-identical");
    }

    // Part 2: TLS-encrypted NAT Relay + UDP Relay Fast-Path end-to-end!
    {
        QtNatRelayServer relay;
        relay.setTlsConfig(srvTls);
        QString relayErr;
        require(relay.startListening(QHostAddress::LocalHost, 0, &relayErr),
                "start TLS relay: " + relayErr.toStdString());
        require(relay.isTlsEnabled() && relay.isUdpRelayListening(),
                "relay has TLS + UDP fast-path enabled");

        QtLockstepHostServer host(LockstepNetMode::Hybrid);
        host.expectPeerSlot(1u, "Alice");
        host.expectPeerSlot(2u, "Bob");
        std::string err;
        require(host.startListening(QHostAddress::LocalHost, 0, &err), "start host");

        QtRelayHostBridge hostBridge;
        hostBridge.setTlsConfig(cliTls);
        QString roomCode;
        QObject::connect(&hostBridge, &QtRelayHostBridge::roomCreated,
                         [&](const QString& code) { roomCode = code; });
        require(hostBridge.start(QHostAddress::LocalHost, relay.listenPort(), host.listenPort()),
                "start TLS hostBridge");
        require(waitUntil([&]() {
                    return !roomCode.isEmpty() && hostBridge.isTlsEncrypted() &&
                           hostBridge.isUdpFastPathReady();
                }, 4000),
                "hostBridge connected over strict TLS + UDP fast-path");

        QtRelayGuestBridge guestBridge;
        guestBridge.setTlsConfig(cliTls);
        std::uint16_t localPort = 0;
        QObject::connect(&guestBridge, &QtRelayGuestBridge::readyToConnectLocally,
                         [&](quint16 p) { localPort = p; });
        require(guestBridge.start(QHostAddress::LocalHost, relay.listenPort(), roomCode),
                "start TLS guestBridge");
        require(waitUntil([&]() {
                    return localPort != 0u && guestBridge.isTlsEncrypted() &&
                           guestBridge.isUdpFastPathReady();
                }, 4000),
                "guestBridge connected over strict TLS + UDP fast-path");

        Pe32NetworkConfig cfg;
        cfg.messageDelayFramesLan = 2;
        cfg.messageDelayFramesNet = 2;
        QtLockstepPeerClient p1(1u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);
        QtLockstepPeerClient p2(2u, LockstepNetMode::Hybrid, Pe32LockstepTransport::TcpIp, cfg);
        require(p1.connectToHost(QHostAddress::LocalHost, host.listenPort(), &err), "p1 connect");
        require(p2.connectToHost(QHostAddress::LocalHost, localPort, &err), "p2 connect");
        require(waitUntil([&]() { return p1.isConnected() && p2.isConnected(); }, 3000),
                "peers connected via TLS relay");
        require(p1.sendSessionSetup("Alice") && p2.sendSessionSetup("Bob"), "setup");
        require(waitUntil([&]() { return p2.isUdpFastPathActive(); }, 3000),
                "TLS-relayed Guest upgraded to UDP fast-path");
        require(p1.sendLobbyReady() && p2.sendLobbyReady(), "ready");
        require(waitUntil([&]() {
                    return p1.client().sessionStarted() && p2.client().sessionStarted();
                }, 3000),
                "TLS-relayed session started");

        TestPeerSim sim1, sim2;
        p1.primeInitialLookahead();
        p2.primeInitialLookahead();
        for (std::uint32_t f = 0; f < 15u; ++f) {
            require(p1.sendFramePacket(f, sim1.samplePrng()), "p1 frame");
            require(p2.sendFramePacket(f, sim2.samplePrng()), "p2 frame");
            require(waitUntil([&]() { return p1.canAdvanceFrame(f) && p2.canAdvanceFrame(f); },
                              3000),
                    "TLS-relayed frame ready");
            (void)p1.executeFrame(f, [&](const Pe32LockstepEvent& ev) { sim1.applyEvent(ev); });
            (void)p2.executeFrame(f, [&](const Pe32LockstepEvent& ev) { sim2.applyEvent(ev); });
            (void)sim1.world.step();
            (void)sim2.world.step();
            sim1.advanceRng();
            sim2.advanceRng();
        }
        require(encodeSnapshot(sim1.world.state()) == encodeSnapshot(sim2.world.state()),
                "TLS+UDP relayed match byte-identical");
        std::cout << "  [TLS Transport & TLS+UDP Relay] PASS: strict TLS 1.2+ dedicated + TLS/UDP relay ("
                  << relay.udpPacketsRelayed() << " UDP pkts), byte-identical\n";
    }
}

} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    testTcpFramingHelpers();
    runTwoPeerMatch(LockstepNetMode::Udp, /*dropFrame15=*/false, /*corruptPrng=*/false);
    runTwoPeerMatch(LockstepNetMode::Udp, /*dropFrame15=*/true, /*corruptPrng=*/false);
    runTwoPeerMatch(LockstepNetMode::Tcp, /*dropFrame15=*/false, /*corruptPrng=*/false);
    runTwoPeerMatch(LockstepNetMode::Udp, /*dropFrame15=*/false, /*corruptPrng=*/true);
    testMalformedUdpRejection();
    testThreePeerTcpCrashAndMalformedPeerKickRecovery();
    testServerHardeningAndTelemetry();
    testDynamicSlotsKickAndRematch();
    testHybridUdpFastPathAndTcpFallback();
    testLanDiscoveryBroadcasterAndBrowser();
    testDedicatedLobbyServerLifecycle();
    testWanLatencyJitterLossAndReorder();
    testEightPeerDedicatedServer();
    testMidGameReconnectSnapshotCatchUp();
    testLiveSpectatorDropInAndReadOnly();
    testNatPortMapperMockUpnpAndNatPmp();
    testNatRelayRoomCodeMatch();
    testTeamChatIsolationAndAlliedMinimapPings();
    testDedicatedAdminConsoleBanAndSpectatorModeration();
    testDedicatedConfigPersistencePasswordAndHttpStatus();
    testUdpRelayFastPathAndFallback();
    testTlsEncryptedLockstepAndTlsRelay();
    std::cout << "qt-lockstep-transport-test: all checks passed\n";
    return 0;
}
