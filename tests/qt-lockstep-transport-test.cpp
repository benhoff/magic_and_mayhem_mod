#include "lockstep_transport.hpp"
#include "persistence/snapshot.hpp"
#include "simulation/world.hpp"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QTcpSocket>
#include <QTimer>
#include <QUdpSocket>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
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
    std::cout << "qt-lockstep-transport-test: all checks passed\n";
    return 0;
}
