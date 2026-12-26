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
    std::cout << "qt-lockstep-transport-test: all checks passed\n";
    return 0;
}
