#include "persistence/snapshot.hpp"
#include "simulation/pe32_lockstep.hpp"
#include "simulation/world.hpp"

#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

using namespace mnm::game;

#define CHECK(expr)                                                                 \
    do {                                                                            \
        if (!(expr)) {                                                              \
            std::cerr << "CHECK failed at " << __FILE__ << ":" << __LINE__ << ": "  \
                      << #expr << "\n";                                             \
            std::abort();                                                           \
        }                                                                           \
    } while (false)

namespace {

std::uint32_t fnv1aBytes(const Bytes& bytes) {
    std::uint32_t h = 2166136261u;
    for (std::uint8_t b : bytes) {
        h ^= b;
        h *= 16777619u;
    }
    return h;
}

struct PeerSim {
    World world;
    Handle wizard1;
    Handle wizard2;
    Handle creature1;
    Handle creature2;
    std::uint32_t rngA = 0x13579bdfu;
    std::uint32_t rngB = 0x2468ace0u;
    std::uint32_t spellsCast = 0;

    PeerSim() : world(64) {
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
        creature1 = world.spawn(c1);

        Entity c2;
        c2.family = Family::creature;
        c2.type = 11;
        c2.owner = 2;
        c2.x = 18;
        c2.y = 19;
        creature2 = world.spawn(c2);
    }

    std::uint32_t samplePrngWord() const {
        const std::uint32_t snapHash = fnv1aBytes(encodeSnapshot(world.state()));
        return pe32PrngValidationWord(rngA ^ snapHash, rngB);
    }

    void advanceDeterministicRng() {
        rngA = rngA * 1664525u + 1013904223u;
        rngB = (rngB << 7u) | (rngB >> 25u);
        rngB ^= (rngA >> 3u);
    }

    void applyEvent(const Pe32LockstepEvent& ev) {
        switch (static_cast<Pe32LockstepOpcode>(ev.opcode)) {
            case Pe32LockstepOpcode::SpellCast: {
                Entity summoned;
                summoned.family = Family::creature;
                summoned.type = ev.arg0;
                summoned.owner = ev.peerSlot;
                summoned.x = ev.arg1;
                summoned.y = ev.arg2;
                summoned.z = ev.arg3;
                (void)world.spawn(summoned);
                ++spellsCast;
                break;
            }
            case Pe32LockstepOpcode::BattleOrderMove: {
                Handle subject = (ev.peerSlot == 1) ? creature1 : creature2;
                Command cmd;
                cmd.operation = Operation::move;
                cmd.subject = subject;
                cmd.destination = Point{ev.arg1, ev.arg2, ev.arg3};
                world.enqueue(cmd);
                break;
            }
            case Pe32LockstepOpcode::BattleOrderAttack: {
                Handle subject = (ev.peerSlot == 1) ? creature1 : creature2;
                Handle target = (ev.peerSlot == 1) ? creature2 : creature1;
                Command cmd;
                cmd.operation = Operation::target;
                cmd.subject = subject;
                cmd.target = target;
                world.enqueue(cmd);
                break;
            }
            default:
                break;
        }
    }
};

void testConfigAndPureHelpers() {
    CHECK(pe32ClampMessageDelayFrames(-5) == 0);
    CHECK(pe32ClampMessageDelayFrames(0) == 0);
    CHECK(pe32ClampMessageDelayFrames(3) == 3);
    CHECK(pe32ClampMessageDelayFrames(6) == 6);
    CHECK(pe32ClampMessageDelayFrames(10) == 10);
    CHECK(pe32ClampMessageDelayFrames(15) == 10);

    CHECK(pe32LockstepDelayMs(3) == 150);
    CHECK(pe32LockstepDelayMs(6) == 300);
    CHECK(pe32LockstepDelayMs(15) == 500);

    const std::uint32_t word = pe32PrngValidationWord(0x12345678u, 0xabcdef01u);
    CHECK(word == (0x12345678u ^ 0xabcdef01u));
    CHECK(pe32PrngValidationMatches(word, word));
    CHECK(!pe32PrngValidationMatches(word, word ^ 1u));

    CHECK(pe32PlaybackFrameState(9, 10) == Pe32PlaybackFrameState::OutOfSynch);
    CHECK(pe32PlaybackFrameState(10, 10) == Pe32PlaybackFrameState::ExecuteNow);
    CHECK(pe32PlaybackFrameState(11, 10) == Pe32PlaybackFrameState::WaitFuture);

    CHECK(pe32FormatChatLine("Cornelius", "Ready") == "[Cornelius]: Ready");

    const char* sampleCfg = R"(
; Sample chaos.cfg [NETWORK] & [BATTLE_LOG] sections
[NETWORK]
messageDelayFrames_LAN = 3
messageDelayFrames_NET = 6
messageDelayFrames_SERIAL = 25 // should clamp to 10
messageResendDelay = 500
validationMessages = TRUE
NumRandomSpells = 10
NetworkLogging = FALSE
NetRandomLog = TRUE
NetEffectsLog = FALSE

[BATTLE_LOG]
logBufferSize = 0
logFileName = "save/event.log"
)";
    const Pe32NetworkConfig cfg = parsePe32NetworkConfig(sampleCfg);
    CHECK(cfg.messageDelayFramesLan == 3);
    CHECK(cfg.messageDelayFramesNet == 6);
    CHECK(cfg.messageDelayFramesSerial == 10);
    CHECK(cfg.messageResendDelayMs == 500);
    CHECK(cfg.validationMessages == true);
    CHECK(cfg.numRandomSpells == 10);
    CHECK(cfg.networkLogging == false);
    CHECK(cfg.netRandomLog == true);
    CHECK(cfg.netEffectsLog == false);
    CHECK(cfg.logBufferSize == 0);
    CHECK(cfg.logFileName == "save/event.log");

    CHECK(cfg.delayFramesFor(Pe32LockstepTransport::IpxLan) == 3);
    CHECK(cfg.delayFramesFor(Pe32LockstepTransport::TcpIp) == 6);
    CHECK(cfg.delayFramesFor(Pe32LockstepTransport::Serial) == 10);
    CHECK(cfg.delayFramesFor(Pe32LockstepTransport::Modem) == 10);
}

void testOpcodePartitioning() {
    for (std::uint16_t op = 0; op <= 30; ++op) {
        const auto code = static_cast<std::uint8_t>(op);
        const bool host = pe32HostReceivesOpcode(code);
        const bool client = pe32ClientReceivesOpcode(code);
        const bool battle = pe32BattleEventExecutesOpcode(code);

        if (code == 0 || code == 1 || (code >= 19 && code <= 22)) {
            CHECK(host);
        } else {
            CHECK(!host);
        }

        if (code <= 2 || (code >= 16 && code <= 18) || code == 23 || code == 24) {
            CHECK(client);
        } else {
            CHECK(!client);
        }

        if ((code >= 3 && code <= 14) || (code >= 25 && code <= 27)) {
            CHECK(battle);
            CHECK(!host);
            CHECK(!client);
        } else {
            CHECK(!battle);
        }
    }

    CHECK(pe32ClassifyWireOpcode(0) == Pe32WireOpcodeClass::SessionControl);
    CHECK(pe32ClassifyWireOpcode(1) == Pe32WireOpcodeClass::LockstepFrame);
    CHECK(pe32ClassifyWireOpcode(3) == Pe32WireOpcodeClass::PrngValidation);
    CHECK(pe32ClassifyWireOpcode(4) == Pe32WireOpcodeClass::SpellCast);
    CHECK(pe32ClassifyWireOpcode(5) == Pe32WireOpcodeClass::BattleOrder);
    CHECK(pe32ClassifyWireOpcode(14) == Pe32WireOpcodeClass::BattleOrder);
    CHECK(pe32ClassifyWireOpcode(15) == Pe32WireOpcodeClass::ReservedOrUnknown);
    CHECK(pe32ClassifyWireOpcode(19) == Pe32WireOpcodeClass::SessionControl);
    CHECK(pe32ClassifyWireOpcode(25) == Pe32WireOpcodeClass::PlayerDrop);
    CHECK(pe32ClassifyWireOpcode(26) == Pe32WireOpcodeClass::LockstepPause);
    CHECK(pe32ClassifyWireOpcode(27) == Pe32WireOpcodeClass::LockstepResume);
    CHECK(pe32ClassifyWireOpcode(28) == Pe32WireOpcodeClass::ReservedOrUnknown);
}

void testWireCodecAndRefusalControls() {
    Pe32LockstepPacket pkt;
    pkt.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::LockstepFrame);
    pkt.senderSlot = 2;
    pkt.targetFrame = 42;
    pkt.sequence = 7;
    pkt.events.push_back(Pe32LockstepEvent{
        static_cast<std::uint8_t>(Pe32LockstepOpcode::PrngValidation), 2, 0xdeadbeefu, 39, 0, 0});
    pkt.events.push_back(Pe32LockstepEvent{
        static_cast<std::uint8_t>(Pe32LockstepOpcode::SpellCast), 2, 17, 12, 8, 0});

    std::vector<std::uint8_t> bytes;
    std::string err;
    CHECK(encodeLockstepPacket(pkt, bytes, &err));
    CHECK(bytes.size() <= kPe32LockstepFrameBufferBytes);

    Pe32LockstepPacket decoded;
    CHECK(decodeLockstepPacket(bytes, decoded, &err));
    CHECK(decoded == pkt);

    // Refusal: truncated buffer.
    std::vector<std::uint8_t> truncated(bytes.begin(), bytes.begin() + 10);
    CHECK(!decodeLockstepPacket(truncated, decoded, &err));

    // Refusal: bad magic.
    auto badMagic = bytes;
    badMagic[0] = 'X';
    CHECK(!decodeLockstepPacket(badMagic, decoded, &err));

    // Refusal: trailing garbage.
    auto trailing = bytes;
    trailing.push_back(0x99);
    CHECK(!decodeLockstepPacket(trailing, decoded, &err));

    // Refusal: oversized > 1024 bytes.
    Pe32LockstepPacket oversized = pkt;
    oversized.text.assign(kPe32LockstepFrameBufferBytes, 'A');
    CHECK(!encodeLockstepPacket(oversized, bytes, &err));

    // Refusal: out-of-range opcode (> 27).
    Pe32LockstepPacket badOp = pkt;
    badOp.opcode = 28;
    CHECK(!encodeLockstepPacket(badOp, bytes, &err));

    // Refusal: out-of-range sender slot (> 8).
    Pe32LockstepPacket badSlot = pkt;
    badSlot.senderSlot = 9;
    CHECK(!encodeLockstepPacket(badSlot, bytes, &err));
}

void testLobbyChatAndDisconnect() {
    Pe32LockstepHost host;
    Pe32LockstepClient c1(1, Pe32LockstepTransport::IpxLan);
    Pe32LockstepClient c2(2, Pe32LockstepTransport::IpxLan);

    std::vector<Pe32LockstepPacket> out;
    Pe32LockstepPacket join1{static_cast<std::uint8_t>(Pe32LockstepOpcode::SessionSetup), 1, 0, 1, {}, "Cornelius"};
    Pe32LockstepPacket join2{static_cast<std::uint8_t>(Pe32LockstepOpcode::SessionSetup), 2, 0, 1, {}, "Lucan"};
    CHECK(host.ingestClientPacket(join1, out));
    CHECK(host.ingestClientPacket(join2, out));
    CHECK(host.activePeerCount() == 2);

    // Ignored opcode on host receive (e.g. opcode 4 direct).
    Pe32LockstepPacket directSpell{static_cast<std::uint8_t>(Pe32LockstepOpcode::SpellCast), 1, 0, 2, {}, ""};
    CHECK(!host.ingestClientPacket(directSpell, out));
    CHECK(host.ignoredOpcodeCount() == 1);

    // Chat broadcast (opcode 21 -> opcode 17 "[Cornelius]: glhf").
    out.clear();
    Pe32LockstepPacket chatReq{static_cast<std::uint8_t>(Pe32LockstepOpcode::HostChatBroadcast), 1, 0, 3, {}, "glhf"};
    CHECK(host.ingestClientPacket(chatReq, out));
    CHECK(out.size() == 1 && out[0].opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientChatMessage));
    CHECK(c1.ingestHostPacket(out[0]));
    CHECK(c2.ingestHostPacket(out[0]));
    CHECK(c1.chatLog().size() == 1 && c1.chatLog()[0] == "[Cornelius]: glhf");
    CHECK(c2.chatLog() == c1.chatLog());

    // Ready handshake (opcode 20 -> opcode 2 SessionStart when both ready).
    out.clear();
    Pe32LockstepPacket ready1{static_cast<std::uint8_t>(Pe32LockstepOpcode::HostLobbyReady), 1, 0, 4, {}, ""};
    Pe32LockstepPacket ready2{static_cast<std::uint8_t>(Pe32LockstepOpcode::HostLobbyReady), 2, 0, 4, {}, ""};
    CHECK(host.ingestClientPacket(ready1, out));
    CHECK(!host.sessionStarted());
    CHECK(host.ingestClientPacket(ready2, out));
    CHECK(host.sessionStarted());
    for (const auto& p : out) {
        CHECK(c1.ingestHostPacket(p));
        CHECK(c2.ingestHostPacket(p));
    }
    CHECK(c1.sessionStarted() && c2.sessionStarted());

    // Ignored direct opcode on client receive (opcode 19).
    Pe32LockstepPacket strayResend{static_cast<std::uint8_t>(Pe32LockstepOpcode::HostResendRequest), 0, 5, 9, {}, ""};
    CHECK(!c1.ingestHostPacket(strayResend));
    CHECK(c1.ignoredOpcodeCount() == 1);

    // Disconnect (opcode 22 -> opcode 24 with embedded PlayerDrop 25).
    out.clear();
    Pe32LockstepPacket dc2{static_cast<std::uint8_t>(Pe32LockstepOpcode::HostClientDisconnect), 2, 10, 5, {}, ""};
    CHECK(host.ingestClientPacket(dc2, out));
    CHECK(host.activePeerCount() == 1);
    CHECK(out.size() == 1 && out[0].opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientHostDisconnect));
    CHECK(c1.ingestHostPacket(out[0]));
    CHECK(c1.droppedPeers().count(2) == 1);
}

void testDeterministicTwoPeerLockstepWithPacketLossAndPause() {
    Pe32NetworkConfig cfg;
    CHECK(cfg.delayFramesFor(Pe32LockstepTransport::IpxLan) == 3);
    CHECK(cfg.messageResendDelayMs == 500);
    CHECK(cfg.validationMessages == true);

    Pe32LockstepHost host;
    CHECK(host.registerPeer(1, "Cornelius"));
    CHECK(host.registerPeer(2, "Lucan"));

    Pe32LockstepClient client1(1, Pe32LockstepTransport::IpxLan, cfg);
    Pe32LockstepClient client2(2, Pe32LockstepTransport::IpxLan, cfg);
    client1.primeInitialLookahead();
    client2.primeInitialLookahead();

    PeerSim sim1;
    PeerSim sim2;

    std::uint32_t totalPrngChecks1 = 0;
    std::uint32_t totalPrngChecks2 = 0;
    bool observedPauseWindow = false;
    bool recoveredDroppedFrame = false;

    constexpr std::uint32_t kTotalFrames = 60; // 3.0 s @ 20 Hz
    for (std::uint32_t frame = 0; frame < kTotalFrames; ++frame) {
        // Schedule deterministic player commands at selected ticks.
        if (frame == 2) {
            CHECK(client1.queueLocalEvent(Pe32LockstepEvent{
                static_cast<std::uint8_t>(Pe32LockstepOpcode::SpellCast), 1, 14, 7, 6, 0}));
            CHECK(client2.queueLocalEvent(Pe32LockstepEvent{
                static_cast<std::uint8_t>(Pe32LockstepOpcode::BattleOrderMove), 2, 0, 15, 16, 0}));
        } else if (frame == 10) {
            CHECK(client1.queueLocalEvent(Pe32LockstepEvent{
                static_cast<std::uint8_t>(Pe32LockstepOpcode::BattleOrderAttack), 1, 0, 0, 0, 0}));
            CHECK(client2.queueLocalEvent(Pe32LockstepEvent{
                static_cast<std::uint8_t>(Pe32LockstepOpcode::SpellCast), 2, 18, 17, 18, 0}));
        } else if (frame == 17) {
            // Will execute on frame 20 (17 + 3 LAN delay).
            CHECK(client1.queueLocalEvent(Pe32LockstepEvent{
                static_cast<std::uint8_t>(Pe32LockstepOpcode::LockstepPause), 1, 0, 0, 0, 0}));
        } else if (frame == 22) {
            // Will execute on frame 25 (22 + 3 LAN delay).
            CHECK(client2.queueLocalEvent(Pe32LockstepEvent{
                static_cast<std::uint8_t>(Pe32LockstepOpcode::LockstepResume), 2, 0, 0, 0, 0}));
        } else if (frame == 35) {
            CHECK(client1.queueLocalEvent(Pe32LockstepEvent{
                static_cast<std::uint8_t>(Pe32LockstepOpcode::BattleOrderMove), 1, 0, 10, 10, 0}));
            CHECK(client2.queueLocalEvent(Pe32LockstepEvent{
                static_cast<std::uint8_t>(Pe32LockstepOpcode::BattleOrderAttack), 2, 0, 0, 0, 0}));
        }

        // Each peer builds its outgoing frame packet targeting frame + 3 and sends over wire bytes.
        const Pe32LockstepPacket out1 = client1.buildClientFramePacket(frame, sim1.samplePrngWord());
        const Pe32LockstepPacket out2 = client2.buildClientFramePacket(frame, sim2.samplePrngWord());

        std::vector<std::uint8_t> wire1;
        std::vector<std::uint8_t> wire2;
        CHECK(encodeLockstepPacket(out1, wire1));
        CHECK(encodeLockstepPacket(out2, wire2));

        Pe32LockstepPacket rx1;
        Pe32LockstepPacket rx2;
        CHECK(decodeLockstepPacket(wire1, rx1));
        CHECK(decodeLockstepPacket(wire2, rx2));

        std::vector<Pe32LockstepPacket> broadcasts;
        // Intentionally deliver peer 2 before peer 1 on odd frames to verify host
        // deterministic ordering independent of arrival order!
        if ((frame & 1u) != 0u) {
            CHECK(host.ingestClientPacket(rx2, broadcasts));
            CHECK(broadcasts.empty());
            CHECK(host.ingestClientPacket(rx1, broadcasts));
        } else {
            CHECK(host.ingestClientPacket(rx1, broadcasts));
            CHECK(broadcasts.empty());
            CHECK(host.ingestClientPacket(rx2, broadcasts));
        }
        CHECK(broadcasts.size() == 1);

        // Round-trip authoritative broadcast through wire codec.
        std::vector<std::uint8_t> authWire;
        CHECK(encodeLockstepPacket(broadcasts[0], authWire));
        Pe32LockstepPacket authRx;
        CHECK(decodeLockstepPacket(authWire, authRx));
        CHECK(authRx.targetFrame == frame + 3);

        CHECK(client1.ingestHostPacket(authRx));
        // Simulate packet loss to Peer 2 for authoritative frame 15!
        if (authRx.targetFrame != 15) {
            CHECK(client2.ingestHostPacket(authRx));
        }

        // Phase 1 World::Update gate: if frame 15 was dropped for Peer 2, exercise 500 ms resend!
        if (frame == 15) {
            CHECK(client1.canAdvanceFrame(frame));
            CHECK(!client2.canAdvanceFrame(frame));
            // Below 500 ms: no resend emitted.
            CHECK(!client2.pollResendRequest(frame, 450).has_value());
            // At 500 ms: opcode 19 resend request emitted.
            auto resendReq = client2.pollResendRequest(frame, 500);
            CHECK(resendReq.has_value());
            CHECK(resendReq->opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::HostResendRequest));
            CHECK(resendReq->targetFrame == 15);
            // Same bucket (700 ms): do not spam duplicate resend before 1000 ms.
            CHECK(!client2.pollResendRequest(frame, 700).has_value());

            std::vector<Pe32LockstepPacket> resendReplies;
            CHECK(host.ingestClientPacket(*resendReq, resendReplies));
            CHECK(resendReplies.size() == 1);
            CHECK(resendReplies[0].targetFrame == 15);
            CHECK(client2.ingestHostPacket(resendReplies[0]));
            CHECK(client2.canAdvanceFrame(frame));
            recoveredDroppedFrame = true;
        }

        CHECK(client1.canAdvanceFrame(frame));
        CHECK(client2.canAdvanceFrame(frame));

        const Pe32FrameExecuteReport rep1 = client1.executeFrame(
            frame, [&](const Pe32LockstepEvent& ev) { sim1.applyEvent(ev); });
        const Pe32FrameExecuteReport rep2 = client2.executeFrame(
            frame, [&](const Pe32LockstepEvent& ev) { sim2.applyEvent(ev); });

        CHECK(rep1.status == Pe32FrameExecuteStatus::Executed);
        CHECK(rep2.status == Pe32FrameExecuteStatus::Executed);
        totalPrngChecks1 += rep1.validatedPrngChecks;
        totalPrngChecks2 += rep2.validatedPrngChecks;

        CHECK(client1.paused() == client2.paused());
        if (frame >= 20 && frame < 25) {
            CHECK(client1.paused());
            observedPauseWindow = true;
        } else {
            CHECK(!client1.paused());
        }

        if (!client1.paused()) {
            (void)sim1.world.step();
            (void)sim2.world.step();
            sim1.advanceDeterministicRng();
            sim2.advanceDeterministicRng();
        }
    }

    CHECK(recoveredDroppedFrame);
    CHECK(observedPauseWindow);
    CHECK(host.resendReplyCount() == 1);
    CHECK(client2.resendRequestCount() == 1);
    CHECK(!client1.desynced() && !client2.desynced());
    CHECK(!client1.quitPosted() && !client2.quitPosted());
    CHECK(totalPrngChecks1 == (kTotalFrames - 3) * 2);
    CHECK(totalPrngChecks2 == (kTotalFrames - 3) * 2);
    CHECK(sim1.spellsCast == 2 && sim2.spellsCast == 2);

    // Byte-identical native World snapshots after 60 lockstep frames!
    const Bytes snap1 = encodeSnapshot(sim1.world.state());
    const Bytes snap2 = encodeSnapshot(sim2.world.state());
    CHECK(!snap1.empty());
    CHECK(snap1 == snap2);
}

void testPrngDesyncDetectionNegativeControl() {
    Pe32NetworkConfig cfg;
    Pe32LockstepHost host;
    CHECK(host.registerPeer(1, "Cornelius"));
    CHECK(host.registerPeer(2, "Lucan"));

    Pe32LockstepClient client1(1, Pe32LockstepTransport::IpxLan, cfg);
    Pe32LockstepClient client2(2, Pe32LockstepTransport::IpxLan, cfg);
    client1.primeInitialLookahead();
    client2.primeInitialLookahead();

    bool detectedDesync1 = false;
    bool detectedDesync2 = false;
    for (std::uint32_t frame = 0; frame < 12; ++frame) {
        std::uint32_t word1 = pe32PrngValidationWord(0x1000u + frame, 0x2000u + frame * 3u);
        std::uint32_t word2 = word1;
        if (frame == 5) {
            word2 ^= 1u; // Inject 1-bit PRNG divergence on Peer 2!
        }
        auto p1 = client1.buildClientFramePacket(frame, word1);
        auto p2 = client2.buildClientFramePacket(frame, word2);
        std::vector<Pe32LockstepPacket> broadcasts;
        CHECK(host.ingestClientPacket(p1, broadcasts));
        CHECK(host.ingestClientPacket(p2, broadcasts));
        CHECK(broadcasts.size() == 1);
        CHECK(client1.ingestHostPacket(broadcasts[0]));
        CHECK(client2.ingestHostPacket(broadcasts[0]));

        const auto rep1 = client1.executeFrame(frame);
        const auto rep2 = client2.executeFrame(frame);
        if (frame < 8) {
            CHECK(rep1.status == Pe32FrameExecuteStatus::Executed);
            CHECK(rep2.status == Pe32FrameExecuteStatus::Executed);
        } else if (frame == 8) {
            CHECK(rep1.status == Pe32FrameExecuteStatus::PrngDesync);
            CHECK(rep2.status == Pe32FrameExecuteStatus::PrngDesync);
            CHECK(rep1.diagnostic == kPe32LockstepPrngDesyncMessage);
            CHECK(rep2.diagnostic == kPe32LockstepPrngDesyncMessage);
            CHECK(client1.desynced() && client1.quitPosted());
            CHECK(client2.desynced() && client2.quitPosted());
            detectedDesync1 = true;
            detectedDesync2 = true;
            break;
        }
    }
    CHECK(detectedDesync1 && detectedDesync2);
    CHECK(!client1.canAdvanceFrame(9));
    CHECK(client1.executeFrame(9).status == Pe32FrameExecuteStatus::AlreadyAborted);
}

void testBattleLogPlaybackAndDesync() {
    std::vector<std::uint8_t> stream;
    for (std::uint32_t f : {std::uint32_t{4}, std::uint32_t{7}, std::uint32_t{10}}) {
        Pe32BattleLogRecord rec;
        rec.recordedFrame = f;
        rec.prngWord = 0x55aa0000u + f;
        rec.flags = 1;
        rec.framePacket.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::LockstepFrame);
        rec.framePacket.senderSlot = 0;
        rec.framePacket.targetFrame = f;
        rec.framePacket.events.push_back(Pe32LockstepEvent{
            static_cast<std::uint8_t>(Pe32LockstepOpcode::SpellCast), 1, 4, 2, 3, 0});
        CHECK(encodeBattleLogRecord(rec, stream));
    }

    Pe32BattleLogPlayer player;
    std::string err;
    CHECK(player.loadStream(stream, &err));

    Pe32BattleLogRecord out;
    std::string diag;
    CHECK(player.stepPlayback(2, &out, &diag) == Pe32PlaybackFrameState::WaitFuture);
    CHECK(player.stepPlayback(4, &out, &diag) == Pe32PlaybackFrameState::ExecuteNow);
    CHECK(out.recordedFrame == 4 && out.framePacket.events.size() == 1);
    CHECK(player.stepPlayback(6, &out, &diag) == Pe32PlaybackFrameState::WaitFuture);
    CHECK(player.stepPlayback(7, &out, &diag) == Pe32PlaybackFrameState::ExecuteNow);
    CHECK(out.recordedFrame == 7);

    // Jump ahead past recorded frame 10 -> must raise OutOfSynch!
    CHECK(player.stepPlayback(12, &out, &diag) == Pe32PlaybackFrameState::OutOfSynch);
    CHECK(diag == kPe32LockstepPlaybackDesyncMessage);
    CHECK(player.desynced() && player.quitPosted());
}

void testNetPacketHeadersAndPackedCastParity() {
    // Header ctors: 0x005396d0 (0x00 len 0x10), 0x0046ee20 (0x1a len 0x0c),
    // 0x0046ee60/0x00473850/0x00473870 (0x1b len 0x0c), 0x0057c6e0 (0x04 len 0x21).
    const Pe32NetPacketHeader setupHdr = pe32MakeSessionSetupHeader0x00();
    CHECK(setupHdr == (Pe32NetPacketHeader{0u, 0x00u, 0x10u}));
    const Pe32NetPacketHeader pauseHdr = pe32MakePauseHeader0x1a();
    CHECK(pauseHdr == (Pe32NetPacketHeader{0u, 0x1au, 0x0cu}));
    const Pe32NetPacketHeader resumeHdr = pe32MakeResumeHeader0x1b();
    CHECK(resumeHdr == (Pe32NetPacketHeader{0u, 0x1bu, 0x0cu}));
    const Pe32NetPacketHeader castHdr = pe32MakeSpellCastHeader0x04();
    CHECK(castHdr == (Pe32NetPacketHeader{0u, 0x04u, 0x21u}));

    const auto encodedSetup = pe32EncodeNetPacketHeader(setupHdr);
    CHECK(encodedSetup.size() == kPe32NetPacketHeaderBytes);
    CHECK(encodedSetup[0] == 0x00u && encodedSetup[4] == 0x00u && encodedSetup[8] == 0x10u);
    Pe32NetPacketHeader decodedHdr{};
    CHECK(pe32DecodeNetPacketHeader(encodedSetup.data(), encodedSetup.size(), decodedHdr));
    CHECK(decodedHdr == setupHdr);
    CHECK(!pe32DecodeNetPacketHeader(encodedSetup.data(), kPe32NetPacketHeaderBytes - 1, decodedHdr));

    // Exact 0x00533fa0 packed cast command byte offsets (+0x0c..+0x20 = 21 B payload, total 33 B).
    static_assert(kPe32PackedCastPayloadOffset == 0x0c);
    static_assert(kPe32PackedCastPayloadBytes == 21);
    static_assert(kPe32PackedCastCommandBytes == 0x21);

    const Pe32CastDescriptor desc{
        0x0000005au, // word 0 -> +0x0c (1 B: 0x5a)
        0x11223344u, // word 1 -> +0x0d (2 B LE: 0x44, 0x33)
        0x00001234u, // word 2 -> +0x0f (2 B LE: 0x34, 0x12)
        0x00005678u, // word 3 -> +0x11 (2 B LE: 0x78, 0x56)
        0x00009abcu, // word 4 -> +0x13 (2 B LE: 0xbc, 0x9a)
        0x0000def0u, // word 5 -> +0x15 (2 B LE: 0xf0, 0xde)
        0x0000cafeu, // word 6 -> +0x17 (2 B LE: 0xfe, 0xca)
        0xffffffffu, // word 7 -> +0x19 (1 B: 0xff; unpacks back to 0xffffffff)
        0x00000007u, // word 8 -> +0x1a (1 B: 0x07; unpacks to 0x00000007)
        0xdeadbeefu, // word 9 -> caller-owned, untouched by pack/unpack
        0x87654321u, // word 10 -> +0x1c (4 B LE: 0x21, 0x43, 0x65, 0x87)
        0x000000a5u, // word 11 -> +0x20 (1 B: 0xa5)
    };

    // Pre-fill sentinel at +0x1b to prove 0x00533fa0 leaves padding byte +0x1b untouched.
    Pe32PackedCastCommand rawBuf{};
    rawBuf.fill(0xeeu);
    pe32PackCastCommandPayload(desc, rawBuf);
    CHECK(rawBuf[0x0c] == 0x5au);
    CHECK(rawBuf[0x0d] == 0x44u && rawBuf[0x0e] == 0x33u);
    CHECK(rawBuf[0x0f] == 0x34u && rawBuf[0x10] == 0x12u);
    CHECK(rawBuf[0x11] == 0x78u && rawBuf[0x12] == 0x56u);
    CHECK(rawBuf[0x13] == 0xbcu && rawBuf[0x14] == 0x9au);
    CHECK(rawBuf[0x15] == 0xf0u && rawBuf[0x16] == 0xdeu);
    CHECK(rawBuf[0x17] == 0xfeu && rawBuf[0x18] == 0xcau);
    CHECK(rawBuf[0x19] == 0xffu);
    CHECK(rawBuf[0x1a] == 0x07u);
    CHECK(rawBuf[0x1b] == 0xeeu);
    CHECK(rawBuf[0x1c] == 0x21u && rawBuf[0x1d] == 0x43u &&
          rawBuf[0x1e] == 0x65u && rawBuf[0x1f] == 0x87u);
    CHECK(rawBuf[0x20] == 0xa5u);

    Pe32CastDescriptor unpacked{};
    unpacked[9] = 0x13572468u;
    pe32UnpackCastCommandPayload(rawBuf, unpacked);
    CHECK(unpacked[0] == 0x5au);
    CHECK(unpacked[1] == 0x3344u);
    CHECK(unpacked[2] == 0x1234u);
    CHECK(unpacked[3] == 0x5678u);
    CHECK(unpacked[4] == 0x9abcu);
    CHECK(unpacked[5] == 0xdef0u);
    CHECK(unpacked[6] == 0xcafeu);
    CHECK(unpacked[7] == 0xffffffffu);
    CHECK(unpacked[8] == 0x00000007u);
    CHECK(unpacked[9] == 0x13572468u); // Caller-owned word 9 preserved.
    CHECK(unpacked[10] == 0x87654321u);
    CHECK(unpacked[11] == 0x000000a5u);

    // Also verify 0xff sign-extension for word 8 (+0x1a) and non-0xff for word 7 (+0x19).
    Pe32CastDescriptor desc2 = desc;
    desc2[7] = 0x00000042u;
    desc2[8] = 0xffffffffu;
    const Pe32PackedCastCommand built = pe32BuildPackedCastCommand(desc2);
    CHECK(pe32DecodeNetPacketHeader(built.data(), built.size(), decodedHdr));
    CHECK(decodedHdr == castHdr);
    CHECK(built[0x1b] == 0x00u);
    Pe32CastDescriptor unpacked2{};
    pe32UnpackCastCommandPayload(built, unpacked2);
    CHECK(unpacked2[7] == 0x00000042u);
    CHECK(unpacked2[8] == 0xffffffffu);

    // AI cast-or-MP-enqueue dispatcher (0x0057c6e0): <= 1 direct local, > 1 MP enqueue.
    CHECK(!pe32ShouldEnqueueMultiplayerCast(-1));
    CHECK(!pe32ShouldEnqueueMultiplayerCast(0));
    CHECK(!pe32ShouldEnqueueMultiplayerCast(1));
    CHECK(pe32ShouldEnqueueMultiplayerCast(2));
    CHECK(pe32ShouldEnqueueMultiplayerCast(8));

    std::uint32_t directCalls = 0;
    std::uint32_t enqueueCalls = 0;
    Pe32PackedCastCommand capturedPacket{};
    const auto modeSingle = pe32DispatchCastOrMpEnqueue(
        1,
        desc,
        [&](const Pe32CastDescriptor& d) {
            CHECK(d == desc);
            ++directCalls;
        },
        [&](const Pe32PackedCastCommand&) { ++enqueueCalls; });
    CHECK(modeSingle == Pe32CastDispatchMode::DirectLocalExecute);
    CHECK(directCalls == 1 && enqueueCalls == 0);

    const auto modeMulti = pe32DispatchCastOrMpEnqueue(
        2,
        desc,
        [&](const Pe32CastDescriptor&) { ++directCalls; },
        [&](const Pe32PackedCastCommand& pkt) {
            capturedPacket = pkt;
            ++enqueueCalls;
        });
    CHECK(modeMulti == Pe32CastDispatchMode::MultiplayerNetEnqueue);
    CHECK(directCalls == 1 && enqueueCalls == 1);
    CHECK(pe32DecodeNetPacketHeader(capturedPacket.data(), capturedPacket.size(), decodedHdr));
    CHECK(decodedHdr == castHdr);
    CHECK(capturedPacket[0x0c] == 0x5au && capturedPacket[0x20] == 0xa5u);

    // Pause/resume enqueuers, host timer arming flag, and lobby wizard sync counter.
    Pe32LockstepControlState ctrl{};
    ctrl.pendingLobbyWizardSyncCount = 3;
    const auto reqPause = pe32RequestLockstepPause(ctrl, 1);
    CHECK(reqPause == pauseHdr);
    CHECK(ctrl.pauseShowDialogFlag == 1);
    CHECK(pe32RequestLockstepPause(ctrl, 0) == pauseHdr);
    CHECK(ctrl.pauseShowDialogFlag == 0);
    CHECK(pe32RequestLockstepResume() == resumeHdr);
    CHECK(!ctrl.hostTimerArmed);
    pe32ArmHostTimerFlag(ctrl);
    CHECK(ctrl.hostTimerArmed);
    CHECK(pe32DecrementPendingLobbySync(ctrl) == 2);
    CHECK(pe32DecrementPendingLobbySync(ctrl) == 1);
    CHECK(ctrl.pendingLobbyWizardSyncCount == 1);
}

void testLockstepCodecAndConfigEdgeBranches() {
    // Config parser edge branches: blank lines, comments, unknown section, malformed lines, battle_log
    const auto cfg = parsePe32NetworkConfig(
        "\n"
        "; leading comment\n"
        "[unrelated]\n"
        "IgnoredKey = 123\n"
        "[network]\n"
        "LineWithoutEquals\n"
        "MessageDelayFrames_LAN = 7\n"
        "MessageDelayFrames_NET = 8\n"
        "MessageDelayFrames_Serial = 9\n"
        "UnknownKey = 9\n"
        "[battle_log]\n"
        "LogBufferSize = 4096\n"
        "LogFileName = custom.log\n");
    CHECK(cfg.messageDelayFramesLan == 7 && cfg.messageDelayFramesNet == 8 &&
          cfg.messageDelayFramesSerial == 9);
    CHECK(cfg.logBufferSize == 4096 && cfg.logFileName == "custom.log");

    // Wire codec negative/edge branches: null error ptr, empty/oversize/unknown opcode
    Pe32LockstepPacket pkt{};
    std::string err;
    CHECK(!decodeLockstepPacket(nullptr, 0u, pkt, &err) && !err.empty());
    CHECK(!decodeLockstepPacket(nullptr, 0u, pkt, nullptr));

    std::vector<std::uint8_t> oversize(kPe32LockstepFrameBufferBytes + 1u, 0u);
    err.clear();
    CHECK(!decodeLockstepPacket(oversize.data(), oversize.size(), pkt, &err) && !err.empty());
    CHECK(!decodeLockstepPacket(oversize.data(), oversize.size(), pkt, nullptr));

    const std::uint8_t badOp[4] = {0xfeu, 0x00u, 0x00u, 0x00u};
    err.clear();
    CHECK(!decodeLockstepPacket(badOp, sizeof(badOp), pkt, &err) && !err.empty());
}

} // namespace

int main() {
    testConfigAndPureHelpers();
    testOpcodePartitioning();
    testWireCodecAndRefusalControls();
    testLobbyChatAndDisconnect();
    testDeterministicTwoPeerLockstepWithPacketLossAndPause();
    testPrngDesyncDetectionNegativeControl();
    testBattleLogPlaybackAndDesync();
    testNetPacketHeadersAndPackedCastParity();
    testLockstepCodecAndConfigEdgeBranches();
    std::cout << "native-pe32-lockstep: all checks passed\n";
    return 0;
}
