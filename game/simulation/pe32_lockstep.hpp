#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace mnm::game {

// Pure-native implementation of the static PE32 20 Hz lockstep multiplayer
// protocol recovered from Chaos.exe (SHA-256 40209ca7...).
//
// Authoritative static specification:
// - research/runtime/pe32-multiplayer-lockstep.md
// - tools/verify-pe32-multiplayer-lockstep.py
//
// Scope boundary: static PE32 protocol fidelity and deterministic native
// multi-peer lockstep simulation only; does not claim live DirectPlay/network
// runtime observation or live replacement.

inline constexpr std::int32_t kPe32LockstepTickHz = 20;
inline constexpr std::int32_t kPe32LockstepTickMs = 50;
inline constexpr std::int32_t kPe32MinMessageDelayFrames = 0;
inline constexpr std::int32_t kPe32MaxMessageDelayFrames = 10;
inline constexpr std::int32_t kPe32DefaultLanDelayFrames = 3;
inline constexpr std::int32_t kPe32DefaultNetDelayFrames = 6;
inline constexpr std::int32_t kPe32DefaultSerialDelayFrames = 6;
inline constexpr std::int32_t kPe32DefaultResendDelayMs = 500;
inline constexpr std::int32_t kPe32DefaultNumRandomSpells = 10;
inline constexpr std::size_t kPe32LockstepFrameBufferBytes = 1024; // 0x400
inline constexpr std::size_t kPe32LockstepEventHeaderBytes = 20;   // 0x14
inline constexpr std::size_t kPe32NetPacketHeaderBytes = 12;       // 0x0c (flags, opcode, length)
inline constexpr std::size_t kPe32NetPacketSessionSetupBytes = 16; // 0x10 (opcode 0x00 + 4 B frame/ack)
inline constexpr std::size_t kPe32NetPacketPauseBytes = 12;        // 0x0c (opcode 0x1a header-only)
inline constexpr std::size_t kPe32NetPacketResumeBytes = 12;       // 0x0c (opcode 0x1b header-only)
inline constexpr std::size_t kPe32PackedCastPayloadOffset = 12;    // 0x0c
inline constexpr std::size_t kPe32PackedCastPayloadBytes = 21;     // 0x15 (+0x0c..+0x20 inclusive)
inline constexpr std::size_t kPe32PackedCastCommandBytes = 33;     // 0x21 (0x0c header + 0x15 payload)
inline constexpr std::uint8_t kPe32LockstepMaxOpcode = 27;
inline constexpr std::uint8_t kPe32LockstepMaxPeers = 8;
inline constexpr std::size_t kPe32LockstepMaxEventsPerClientFrame = 20;

inline constexpr const char* kPe32LockstepPrngDesyncMessage =
    "message validation: random numbers out of synch";
inline constexpr const char* kPe32LockstepPlaybackDesyncMessage =
    "Battle event playback out of synch";
inline constexpr const char* kPe32LockstepDefaultLogFileName = "save/event.log";

// DirectPlay transport selection switch at 0x00535a4f..0x00535ca0 (1..4).
enum class Pe32LockstepTransport : std::uint8_t {
    TcpIp = 1,
    IpxLan = 2,
    Serial = 3,
    Modem = 4,
};

// Unified 28-opcode wire namespace (0..27) partitioned across host receive
// (0x005371e0), client receive (0x00538848), and battle-event execution
// (0x005390e8).
enum class Pe32LockstepOpcode : std::uint8_t {
    SessionSetup = 0,
    LockstepFrame = 1,
    SessionStart = 2,
    PrngValidation = 3,
    SpellCast = 4,
    BattleOrderMove = 5,
    BattleOrderAttack = 6,
    BattleOrderCreature = 7,
    BattleOrderWizard = 8,
    BattleOrderItem = 9,
    BattleOrderTarget = 10,
    BattleOrderStance = 11,
    BattleOrderFormation = 12,
    BattleOrderRetreat = 13,
    BattleOrderSpecial = 14,
    Reserved15 = 15,
    ClientLobbyState = 16,
    ClientChatMessage = 17,
    ClientResendNotify = 18,
    HostResendRequest = 19,
    HostLobbyReady = 20,
    HostChatBroadcast = 21,
    HostClientDisconnect = 22,
    ClientSessionControl = 23,
    ClientHostDisconnect = 24,
    PlayerDrop = 25,
    LockstepPause = 26,
    LockstepResume = 27,
};

enum class Pe32WireOpcodeClass : std::uint8_t {
    SessionControl,
    LockstepFrame,
    PrngValidation,
    SpellCast,
    BattleOrder,
    PlayerDrop,
    LockstepPause,
    LockstepResume,
    ReservedOrUnknown,
};

// Battle-log playback frame alignment check at 0x005383c0..0x00538488.
enum class Pe32PlaybackFrameState : std::uint8_t {
    OutOfSynch,
    ExecuteNow,
    WaitFuture,
};

// [NETWORK] and [BATTLE_LOG] contract loaded from chaos.cfg (0x004e70da..0x004e7360).
struct Pe32NetworkConfig {
    std::int32_t messageDelayFramesLan = kPe32DefaultLanDelayFrames;
    std::int32_t messageDelayFramesNet = kPe32DefaultNetDelayFrames;
    std::int32_t messageDelayFramesSerial = kPe32DefaultSerialDelayFrames;
    std::int32_t messageResendDelayMs = kPe32DefaultResendDelayMs;
    bool validationMessages = true;
    std::int32_t numRandomSpells = kPe32DefaultNumRandomSpells;
    bool networkLogging = false;
    bool netRandomLog = false;
    bool netEffectsLog = false;
    std::int32_t logBufferSize = 0;
    std::string logFileName = kPe32LockstepDefaultLogFileName;

    std::int32_t delayFramesFor(Pe32LockstepTransport transport) const;
};

// Pure static-contract helpers matching Chaos.exe disassembly anchors.
std::int32_t pe32ClampMessageDelayFrames(std::int32_t frames);
std::int32_t pe32LockstepDelayMs(std::int32_t delayFrames);
std::uint32_t pe32PrngValidationWord(std::uint32_t rngA, std::uint32_t rngB);
bool pe32PrngValidationMatches(std::uint32_t localWord, std::uint32_t remoteWord);
Pe32PlaybackFrameState pe32PlaybackFrameState(std::uint32_t recordedFrame,
                                              std::uint32_t currentFrame);
bool pe32HostReceivesOpcode(std::uint8_t opcode);
bool pe32ClientReceivesOpcode(std::uint8_t opcode);
bool pe32BattleEventExecutesOpcode(std::uint8_t opcode);
Pe32WireOpcodeClass pe32ClassifyWireOpcode(std::uint8_t opcode);
std::string pe32FormatChatLine(std::string_view sender, std::string_view text);
Pe32NetworkConfig parsePe32NetworkConfig(std::string_view cfgText);

// Exact 12-byte (0x0c) PE32 NetClient command packet header (flags, opcode, length)
// constructed by 0x0046ee20, 0x0046ee60, 0x00473850, 0x00473870, 0x005396d0, and 0x0057c6e0.
struct Pe32NetPacketHeader {
    std::uint32_t flags = 0;  // +0x00
    std::uint32_t opcode = 0; // +0x04
    std::uint32_t length = 0; // +0x08

    bool operator==(const Pe32NetPacketHeader& other) const {
        return flags == other.flags && opcode == other.opcode && length == other.length;
    }
};

Pe32NetPacketHeader pe32MakeSessionSetupHeader0x00(); // 0x005396d0: {0, 0x00, 0x10}
Pe32NetPacketHeader pe32MakePauseHeader0x1a();        // 0x0046ee20: {0, 0x1a, 0x0c}
Pe32NetPacketHeader pe32MakeResumeHeader0x1b();       // 0x0046ee60 / 0x00473850 / 0x00473870: {0, 0x1b, 0x0c}
Pe32NetPacketHeader pe32MakeSpellCastHeader0x04();    // 0x0057c6e0: {0, 0x04, 0x21}

std::array<std::uint8_t, kPe32NetPacketHeaderBytes> pe32EncodeNetPacketHeader(
    const Pe32NetPacketHeader& header);
bool pe32DecodeNetPacketHeader(const std::uint8_t* data,
                               std::size_t size,
                               Pe32NetPacketHeader& outHeader);

// Exact PE32 opcode-4 packed cast command (0x00533fa0 packer / 0x00534000 unpacker):
// 12-byte NetClient header (+0x00..+0x0b) + 21-byte packed payload (+0x0c..+0x20, total 0x21 = 33 B).
// Word 9 (+0x24) in the 48-byte CastDescriptor is caller-owned and neither packed nor unpacked;
// byte +0x1b in the packed command is untouched padding.
using Pe32CastDescriptor = std::array<std::uint32_t, 12>;
using Pe32PackedCastCommand = std::array<std::uint8_t, kPe32PackedCastCommandBytes>;

void pe32PackCastCommandPayload(const Pe32CastDescriptor& descriptor,
                                Pe32PackedCastCommand& outPacket);
void pe32UnpackCastCommandPayload(const Pe32PackedCastCommand& packet,
                                  Pe32CastDescriptor& outDescriptor);
Pe32PackedCastCommand pe32BuildPackedCastCommand(const Pe32CastDescriptor& descriptor);

// AI cast-or-MP-enqueue dispatcher (0x0057c6e0): compares g_numHumanPlayers (ds:0x6e1f0c)
// with signed `cmp eax, 1; jle`. Calls 0x0057b710 directly when <= 1, else packs opcode 4
// (len 0x21) via 0x00533fa0 and enqueues on NetClient (0x006a2898) via 0x00537bd0.
enum class Pe32CastDispatchMode : std::uint8_t {
    DirectLocalExecute,
    MultiplayerNetEnqueue,
};

bool pe32ShouldEnqueueMultiplayerCast(std::int32_t humanPlayerCount);
Pe32CastDispatchMode pe32DispatchCastOrMpEnqueue(
    std::int32_t humanPlayerCount,
    const Pe32CastDescriptor& descriptor,
    const std::function<void(const Pe32CastDescriptor&)>& directExecute,
    const std::function<void(const Pe32PackedCastCommand&)>& netEnqueue);

// Lockstep world/lobby control flags and counters mirrored from 0x0046ee20,
// 0x0046ee60, 0x00472960, and 0x0053a160.
struct Pe32LockstepControlState {
    std::int32_t pauseShowDialogFlag = 0;        // ds:0x5d9e3c (written by 0x0046ee20, read by 0x0046ee90)
    bool hostTimerArmed = false;                 // byte [world+0x1031c] (set to 1 by 0x00472960 on host migration)
    std::int32_t pendingLobbyWizardSyncCount = 0; // dword [0x006903b8+0x1c] (decremented by 0x0053a160 on opcode 0x12)
};

Pe32NetPacketHeader pe32RequestLockstepPause(Pe32LockstepControlState& state,
                                             std::int32_t showDialogFlag);
Pe32NetPacketHeader pe32RequestLockstepResume();
void pe32ArmHostTimerFlag(Pe32LockstepControlState& state);
std::int32_t pe32DecrementPendingLobbySync(Pe32LockstepControlState& state);

// Embedded deterministic battle-event command (opcodes 3..14, 25..27).
struct Pe32LockstepEvent {
    std::uint8_t opcode = 0;
    std::uint8_t peerSlot = 0;
    std::uint32_t arg0 = 0;
    std::int32_t arg1 = 0;
    std::int32_t arg2 = 0;
    std::int32_t arg3 = 0;

    bool operator==(const Pe32LockstepEvent& other) const {
        return opcode == other.opcode && peerSlot == other.peerSlot &&
               arg0 == other.arg0 && arg1 == other.arg1 &&
               arg2 == other.arg2 && arg3 == other.arg3;
    }
};

// Versioned wire packet bounded strictly to kPe32LockstepFrameBufferBytes (1024 B).
struct Pe32LockstepPacket {
    std::uint8_t opcode = 0;
    std::uint8_t senderSlot = 0; // 0 = authoritative host, 1..8 = peer slots.
    std::uint32_t targetFrame = 0;
    std::uint32_t sequence = 0;
    std::vector<Pe32LockstepEvent> events;
    std::string text;

    bool operator==(const Pe32LockstepPacket& other) const {
        return opcode == other.opcode && senderSlot == other.senderSlot &&
               targetFrame == other.targetFrame && sequence == other.sequence &&
               events == other.events && text == other.text;
    }
};

bool encodeLockstepPacket(const Pe32LockstepPacket& packet,
                          std::vector<std::uint8_t>& outBytes,
                          std::string* error = nullptr);
bool decodeLockstepPacket(const std::uint8_t* data,
                          std::size_t size,
                          Pe32LockstepPacket& outPacket,
                          std::string* error = nullptr);
bool decodeLockstepPacket(const std::vector<std::uint8_t>& bytes,
                          Pe32LockstepPacket& outPacket,
                          std::string* error = nullptr);

// Authoritative lockstep frame aggregator (0x005371e0).
class Pe32LockstepHost {
public:
    Pe32LockstepHost() = default;

    bool registerPeer(std::uint8_t peerSlot, std::string name = {});
    bool removePeer(std::uint8_t peerSlot);
    void resetForNewMatch();
    bool isPeerConnected(std::uint8_t peerSlot) const;
    bool isPeerReady(std::uint8_t peerSlot) const;
    std::string peerName(std::uint8_t peerSlot) const;
    bool isPeerDroppedInMatch(std::uint8_t peerSlot) const;
    std::size_t droppedMatchPeerCount() const { return droppedMatchPeers_.size(); }
    std::optional<std::uint8_t> findDroppedMatchPeerByName(std::string_view name) const;
    std::string droppedMatchPeerName(std::uint8_t peerSlot) const;
    std::optional<std::uint8_t> firstActivePeerSlot() const;
    std::uint32_t latestAuthoritativeFrame() const;
    std::uint32_t highestKnownFrame() const;
    std::vector<Pe32LockstepPacket> authoritativeFramesFrom(std::uint32_t fromFrame) const;
    bool admitRejoiningPeer(std::uint8_t peerSlot,
                            std::string name,
                            std::uint32_t rejoinFrame,
                            std::vector<Pe32LockstepPacket>& outBroadcasts);
    std::optional<std::uint32_t> oldestPendingFrame() const;
    std::uint32_t missingPeerMaskForFrame(std::uint32_t frame) const;
    bool sessionStarted() const { return sessionStarted_; }
    std::size_t activePeerCount() const { return peers_.size(); }
    std::uint32_t ignoredOpcodeCount() const { return ignoredOpcodes_; }
    std::uint32_t resendReplyCount() const { return resendReplies_; }

    // Processes an incoming client wire packet (opcodes 0, 1, 19..22).
    // Returns true if the opcode was dispatched by host receive, false if ignored.
    bool ingestClientPacket(const Pe32LockstepPacket& packet,
                            std::vector<Pe32LockstepPacket>& outBroadcasts);

    std::optional<Pe32LockstepPacket> cachedAuthoritativeFrame(std::uint32_t frame) const;

private:
    void flushCompletedPendingFrames(std::vector<Pe32LockstepPacket>& outBroadcasts);

    struct PeerState {
        std::string name;
        bool ready = false;
    };

    std::map<std::uint8_t, PeerState> peers_;
    std::map<std::uint8_t, std::string> droppedMatchPeers_;
    std::map<std::uint8_t, std::uint32_t> rejoinStartFrameByPeer_;
    std::vector<Pe32LockstepEvent> pendingHostEvents_;
    std::map<std::uint32_t, std::vector<Pe32LockstepEvent>> scheduledHostEvents_;
    std::map<std::uint32_t, std::map<std::uint8_t, std::vector<Pe32LockstepEvent>>> pendingByFrame_;
    std::map<std::uint32_t, Pe32LockstepPacket> authoritativeHistory_;
    std::uint32_t nextSequence_ = 1;
    std::uint32_t ignoredOpcodes_ = 0;
    std::uint32_t resendReplies_ = 0;
    bool sessionStarted_ = false;
};

enum class Pe32FrameExecuteStatus : std::uint8_t {
    Executed,
    MissingFrame,
    PrngDesync,
    AlreadyAborted,
};

struct Pe32FrameExecuteReport {
    Pe32FrameExecuteStatus status = Pe32FrameExecuteStatus::MissingFrame;
    std::uint32_t executedEvents = 0;
    std::uint32_t validatedPrngChecks = 0;
    std::string diagnostic;
};

// Peer-side 20 Hz lockstep client (0x00538848, 0x005390e8, 0x005383c0).
class Pe32LockstepClient {
public:
    using EventCallback = std::function<void(const Pe32LockstepEvent&)>;

    Pe32LockstepClient(std::uint8_t peerSlot,
                       Pe32LockstepTransport transport,
                       Pe32NetworkConfig config = {});

    std::uint8_t peerSlot() const { return peerSlot_; }
    bool setPeerSlot(std::uint8_t slot);
    void resetForNewMatch();
    Pe32LockstepTransport transport() const { return transport_; }
    const Pe32NetworkConfig& config() const { return config_; }
    std::int32_t delayFrames() const { return delayFrames_; }
    std::int32_t delayMs() const { return pe32LockstepDelayMs(delayFrames_); }
    bool setDelayFrames(std::int32_t frames);
    bool sessionStarted() const { return sessionStarted_; }
    bool paused() const { return paused_; }
    bool desynced() const { return desynced_; }
    bool quitPosted() const { return quitPosted_; }
    const std::string& lastDiagnostic() const { return lastDiagnostic_; }
    const std::vector<std::string>& chatLog() const { return chatLog_; }
    const std::set<std::uint8_t>& droppedPeers() const { return droppedPeers_; }
    std::uint32_t ignoredOpcodeCount() const { return ignoredOpcodes_; }
    std::uint32_t resendRequestCount() const { return resendRequests_; }

    // Pre-populates empty authoritative frames [0, delayFrames) so tick 0 can
    // execute while inputs scheduled at targetFrame = 0 + delayFrames are in flight.
    void primeInitialLookahead();

    // Prepares the client to catch up from a mid-game snapshot captured at
    // snapshotFrame (immediately before executing snapshotFrame).
    void prepareForReconnect(std::uint32_t snapshotFrame, bool paused = false);
    void setRejoinCommitFrame(std::uint32_t rejoinFrame);
    std::optional<std::uint32_t> rejoinCommitFrame() const { return rejoinCommitFrame_; }
    bool shouldSendFramePacketFor(std::uint32_t currentFrame) const;

    // Records local PRNG word (rngA ^ rngB) for sampledFrame so opcode 3 can
    // validate remote peers when targetFrame = sampledFrame + delayFrames runs.
    void recordLocalPrngWord(std::uint32_t sampledFrame, std::uint32_t prngWord);
    std::optional<std::uint32_t> localPrngWord(std::uint32_t sampledFrame) const;

    // Buffers a local battle event (opcodes 4..14, 25..27) for the next outgoing frame.
    bool queueLocalEvent(Pe32LockstepEvent event);

    // Produces the outgoing client lockstep frame packet (opcode 1) targeting
    // currentFrame + delayFrames, attaching opcode 3 PRNG validation when enabled.
    Pe32LockstepPacket buildClientFramePacket(std::uint32_t currentFrame,
                                              std::uint32_t localPrngWord);

    // Dispatches a host-to-client packet (opcodes 0, 1, 2, 16..18, 23..24).
    // Returns true if handled by client receive, false if ignored.
    bool ingestHostPacket(const Pe32LockstepPacket& packet);

    // Phase 1 World::Update gate: returns true iff the authoritative frame for
    // currentFrame is buffered and the client has not aborted.
    bool canAdvanceFrame(std::uint32_t currentFrame) const;

    // Issues an opcode 19 resend request once elapsedStallMs crosses
    // messageResendDelay (500 ms default) intervals while stalled on currentFrame.
    std::optional<Pe32LockstepPacket> pollResendRequest(std::uint32_t currentFrame,
                                                        std::uint32_t elapsedStallMs);

    // Consumes and executes authoritative frame currentFrame (opcodes 3..27).
    Pe32FrameExecuteReport executeFrame(std::uint32_t currentFrame,
                                        const EventCallback& callback = {});

private:
    std::uint8_t peerSlot_ = 1;
    Pe32LockstepTransport transport_ = Pe32LockstepTransport::IpxLan;
    Pe32NetworkConfig config_;
    std::int32_t delayFrames_ = kPe32DefaultLanDelayFrames;
    std::uint32_t nextSequence_ = 1;
    std::uint32_t ignoredOpcodes_ = 0;
    std::uint32_t resendRequests_ = 0;
    std::uint32_t lastResendFrame_ = 0xffffffffu;
    std::uint32_t lastResendBucket_ = 0;
    bool sessionStarted_ = false;
    bool paused_ = false;
    bool desynced_ = false;
    bool quitPosted_ = false;
    std::string lastDiagnostic_;
    std::vector<std::string> chatLog_;
    std::set<std::uint8_t> droppedPeers_;
    std::vector<Pe32LockstepEvent> outgoingEvents_;
    std::map<std::uint32_t, std::uint32_t> localPrngRing_;
    std::map<std::uint32_t, Pe32LockstepPacket> turnBuffer_;
    std::optional<std::uint32_t> rejoinCommitFrame_;
};

// Battle-log record matching 20-byte (0x14) header + <= 1024-byte (0x400) payload.
struct Pe32BattleLogRecord {
    std::uint32_t recordedFrame = 0;
    std::uint32_t prngWord = 0;
    std::uint32_t flags = 0;
    Pe32LockstepPacket framePacket;
};

bool encodeBattleLogRecord(const Pe32BattleLogRecord& record,
                           std::vector<std::uint8_t>& outBytes,
                           std::string* error = nullptr);
bool decodeBattleLogRecord(const std::uint8_t* data,
                           std::size_t size,
                           Pe32BattleLogRecord& outRecord,
                           std::size_t* bytesConsumed = nullptr,
                           std::string* error = nullptr);

// Deterministic battle-log playback driver implementing 0x005383c0..0x00538488.
class Pe32BattleLogPlayer {
public:
    bool loadStream(const std::vector<std::uint8_t>& streamBytes,
                    std::string* error = nullptr);
    void appendRecord(Pe32BattleLogRecord record);
    bool empty() const { return cursor_ >= records_.size(); }
    bool desynced() const { return desynced_; }
    bool quitPosted() const { return quitPosted_; }
    const std::string& lastDiagnostic() const { return lastDiagnostic_; }

    Pe32PlaybackFrameState stepPlayback(std::uint32_t currentFrame,
                                        Pe32BattleLogRecord* outRecord = nullptr,
                                        std::string* diagnostic = nullptr);

private:
    std::vector<Pe32BattleLogRecord> records_;
    std::size_t cursor_ = 0;
    bool desynced_ = false;
    bool quitPosted_ = false;
    std::string lastDiagnostic_;
};

} // namespace mnm::game
