#pragma once

#include "simulation/pe32_lockstep.hpp"
#include "tls_config.hpp"

#include <QByteArray>
#include <QElapsedTimer>
#include <QHostAddress>
#include <QObject>
#include <QString>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUdpSocket>

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace mnm::net {

// Cross-platform Qt6::Network transport mode over versioned MNL1 packets
// (strictly <= mnm::game::kPe32LockstepFrameBufferBytes = 1024 bytes).
// Zero POSIX/Win32 socket headers, zero Qt Widgets, zero Wine dependencies.
enum class LockstepNetMode : std::uint8_t {
    Udp = 0,    // 1 UDP datagram = 1 encoded MNL1 packet (<= 1024 B)
    Tcp = 1,    // 2-byte big-endian length prefix + encoded MNL1 packet (<= 1024 B)
    Hybrid = 2, // TCP control + automatic token-authenticated UDP battle fast-path with TCP fallback
};

// Length-prefixed TCP stream framing helpers (fail-closed on > 1024 B frames).
bool appendTcpFramedLockstepPacket(const mnm::game::Pe32LockstepPacket& packet,
                                   QByteArray& outStream,
                                   std::string* error = nullptr);

enum class TcpPopStatus : std::uint8_t {
    NeedMoreBytes,
    Decoded,
    ProtocolError,
};

TcpPopStatus tryPopTcpFramedLockstepPacket(QByteArray& rxBuffer,
                                           mnm::game::Pe32LockstepPacket& outPacket,
                                           std::string* error = nullptr);

inline constexpr std::size_t kMaxTcpRxBufferBytes = 16384u;
inline constexpr std::size_t kMaxTcpConnections = 24u;
inline constexpr std::size_t kMaxSpectators = 8u;
inline constexpr std::uint8_t kSpectatorSnapshotFlag = 0x80u;
inline constexpr std::size_t kMaxReconnectSnapshotBytes = 4u * 1024u * 1024u;
inline constexpr std::size_t kReconnectSnapshotChunkBytes = 900u;
inline constexpr std::uint32_t kDefaultHeartbeatIntervalMs = 2000u;
inline constexpr std::uint32_t kDefaultPeerInactivityTimeoutMs = 15000u;
inline constexpr std::uint32_t kDefaultHybridUdpFallbackMs = 1500u;

// Computes recommended lockstep lookahead delay frames (2..10) from max peer RTT.
std::int32_t recommendedLockstepDelayFramesForRttMs(std::uint32_t maxRttMs);

struct LockstepTransportStats {
    std::uint64_t rxPackets = 0;
    std::uint64_t txPackets = 0;
    std::uint64_t udpTxPackets = 0;
    std::uint64_t tcpTxPackets = 0;
    std::uint64_t rejectedPackets = 0;
    std::uint64_t droppedInjectedPackets = 0;
};

struct LockstepHostFaultConfig {
    // Optional deterministic packet-drop injection: drops the FIRST authoritative
    // LockstepFrame broadcast of `dropFrame` to `dropPeerSlot` (resend replies
    // triggered by opcode 19 are never dropped so recovery is verifiable).
    std::optional<std::uint32_t> dropFrame;
    std::uint8_t dropPeerSlot = 0;
    // Optional multi-drop schedule of (targetFrame, peerSlot) pairs, each dropped once.
    std::vector<std::pair<std::uint32_t, std::uint8_t>> dropSchedule;
};

// Deterministic WAN network impairment simulator (latency, jitter, UDP loss & reorder)
// applied inside QtLockstepHostServer for reproducible WAN testing without root/tc.
struct LockstepWanImpairmentConfig {
    bool enabled = false;
    std::uint32_t baseLatencyMs = 0;  // one-way propagation delay (2x for RTT)
    std::uint32_t jitterMs = 0;       // +/- uniform jitter per packet
    double udpPacketLossPct = 0.0;    // % of UDP datagrams randomly dropped (0..100)
    double udpReorderPct = 0.0;       // % of UDP datagrams delayed extra to arrive out-of-order
    std::uint32_t seed = 20261228u;   // deterministic PRNG seed
};

// Cross-platform Qt6::Network authoritative lockstep host wrapping Pe32LockstepHost.
class QtLockstepHostServer final : public QObject {
    Q_OBJECT

public:
    explicit QtLockstepHostServer(LockstepNetMode mode = LockstepNetMode::Udp,
                                  QObject* parent = nullptr);
    ~QtLockstepHostServer() override;

    LockstepNetMode mode() const { return mode_; }

    // Pre-register expected peer slots so SessionStart (opcode 2) only fires
    // once all expected peers have connected and sent HostLobbyReady (opcode 20).
    bool expectPeerSlot(std::uint8_t peerSlot, std::string name = {});
    // Enable dynamic slot assignment (for unbound peers sending SessionSetup with senderSlot == 0).
    void setDynamicSlotRange(std::uint8_t minSlot, std::uint8_t maxSlot);
    bool kickPeer(std::uint8_t peerSlot, std::string_view reason = "Removed by Host");
    bool kickSpectator(std::uint8_t spectatorId, std::string_view reason = "Removed by Host");
    bool broadcastServerChat(std::string_view message);
    void setSpectatorChatMuted(bool muted) { spectatorChatMuted_ = muted; }
    bool isSpectatorChatMuted() const { return spectatorChatMuted_; }
    void setRoomPassword(const QString& password) { roomPassword_ = password.trimmed(); }
    const QString& roomPassword() const { return roomPassword_; }
    bool isPasswordRequired() const { return !roomPassword_.isEmpty(); }
    void setTlsConfig(const TlsServerConfig& cfg) { tlsConfig_ = cfg; }
    bool isTlsEnabled() const { return tcpServer_ && tcpServer_->isTlsEnabled(); }
    std::optional<QHostAddress> peerAddress(std::uint8_t peerSlot) const;
    bool banAddress(const QHostAddress& address);
    bool unbanAddress(const QHostAddress& address);
    bool isAddressBanned(const QHostAddress& address) const;
    std::vector<QString> bannedAddresses() const;
    std::map<std::uint8_t, QString> spectatorNames() const;
    void resetForNewMatch();
    void setFaultConfig(const LockstepHostFaultConfig& faults);
    void setWanImpairment(const LockstepWanImpairmentConfig& wan);
    const LockstepWanImpairmentConfig& wanImpairment() const { return wanImpairment_; }
    void setPeerInactivityTimeoutMs(std::uint32_t timeoutMs);
    std::uint32_t peerInactivityTimeoutMs() const { return inactivityTimeoutMs_; }

    bool startListening(const QHostAddress& address = QHostAddress::LocalHost,
                        std::uint16_t port = 0,
                        std::string* error = nullptr);
    void stop();

    bool isListening() const;
    bool isHybridUdpListening() const { return hybridUdpListening_; }
    bool isPeerUsingUdpFastPath(std::uint8_t peerSlot) const;
    void setHybridUdpDropAllForTests(bool dropAll) { hybridUdpDropAll_ = dropAll; }
    std::uint16_t listenPort() const;
    QHostAddress listenAddress() const;

    bool broadcastSessionControl(std::string_view text);
    bool sendSessionControlToPeer(std::uint8_t peerSlot, std::string_view text);
    bool sendSessionControlToSpectator(std::uint8_t spectatorId, std::string_view text);
    void setPeerTeam(std::uint8_t peerSlot, std::int8_t team);
    void clearPeerTeams();
    std::size_t spectatorCount() const { return spectatorSockets_.size(); }

    std::optional<std::uint32_t> peerRttMs(std::uint8_t peerSlot) const;
    std::uint32_t maxPeerRttMs() const;

    const mnm::game::Pe32LockstepHost& host() const { return host_; }
    const LockstepTransportStats& stats() const { return stats_; }

Q_SIGNALS:
    void peerEndpointBound(quint8 peerSlot);
    void peerSessionSetup(quint8 peerSlot, const QString& peerName);
    void peerSessionControl(quint8 peerSlot, const QString& text);
    void peerLobbyReady(quint8 peerSlot, const QString& peerName);
    void peerDisconnected(quint8 peerSlot);
    void peerTimedOut(quint8 peerSlot);
    void peerReconnecting(quint8 peerSlot, const QString& peerName);
    void peerRejoined(quint8 peerSlot, const QString& peerName, quint32 rejoinFrame);
    void spectatorJoining(quint8 spectatorId, const QString& spectatorName);
    void spectatorConnected(quint8 spectatorId, const QString& spectatorName);
    void spectatorDisconnected(quint8 spectatorId);
    void peerRttUpdated(quint8 peerSlot, quint32 rttMs);
    void peerUdpFastPathChanged(quint8 peerSlot, bool active);
    void aboutToStartSession();
    void sessionStarted();
    void authoritativeFrameBroadcast(quint32 targetFrame);
    void resendReplySent(quint8 peerSlot, quint32 targetFrame);
    void packetRejected(const QString& reason);
    void errorOccurred(const QString& reason);

private Q_SLOTS:
    void onUdpReadyRead();
    void onTcpNewConnection();
    void onTcpClientReadyRead();
    void onTcpClientDisconnected();
    void onInactivityWatchdogTick();

private:
    struct UdpEndpoint {
        QHostAddress address;
        std::uint16_t port = 0;

        bool operator==(const UdpEndpoint& other) const {
            return port == other.port && address == other.address;
        }
    };

    void handleIncomingPacket(const mnm::game::Pe32LockstepPacket& packet,
                              const std::optional<UdpEndpoint>& udpFrom,
                              QTcpSocket* tcpFrom);
    void synthesizePeerDisconnect(std::uint8_t slot, bool timedOut);
    void sendDirectRejectAndClose(const std::optional<UdpEndpoint>& udpFrom,
                                  QTcpSocket* tcpFrom,
                                  std::string_view reason);
    void sendHybridUdpTokenToPeer(std::uint8_t peerSlot);
    std::uint64_t nextWanPrng();
    double nextWanUnit();
    std::uint32_t sampleWanDelayMs(bool allowReorder);
    bool sendTcpPacketToSocket(QTcpSocket* rawSock,
                               std::uint8_t wanQueueKey,
                               const mnm::game::Pe32LockstepPacket& packet);
    bool sendTcpPacketToPeer(std::uint8_t peerSlot, const mnm::game::Pe32LockstepPacket& packet);
    bool sendUdpPacketToEndpoint(const UdpEndpoint& ep,
                                 const mnm::game::Pe32LockstepPacket& packet);
    bool sendPacketToPeer(std::uint8_t peerSlot,
                          const mnm::game::Pe32LockstepPacket& packet,
                          bool isResendReply);
    void broadcastPacket(const mnm::game::Pe32LockstepPacket& packet);

    LockstepNetMode mode_ = LockstepNetMode::Udp;
    mnm::game::Pe32LockstepHost host_;
    std::uint8_t dynamicMinSlot_ = 0;
    std::uint8_t dynamicMaxSlot_ = 0;
    bool hybridUdpListening_ = false;
    bool hybridUdpDropAll_ = false;
    LockstepHostFaultConfig faults_;
    LockstepWanImpairmentConfig wanImpairment_;
    std::uint64_t wanPrngState_ = 0x9e3779b97f4a7c15ULL;
    std::uint64_t wanGeneration_ = 1u;
    std::map<std::uint8_t, qint64> wanTcpNextDeliverMs_;
    bool faultAlreadyDropped_ = false;
    std::set<std::pair<std::uint32_t, std::uint8_t>> droppedScheduledKeys_;
    LockstepTransportStats stats_;
    std::uint32_t inactivityTimeoutMs_ = kDefaultPeerInactivityTimeoutMs;
    QElapsedTimer serverClock_;
    QTimer inactivityTimer_;
    std::map<std::uint8_t, qint64> peerLastSeenMs_;
    std::map<std::uint8_t, std::uint32_t> peerRttMs_;
    std::map<std::uint8_t, std::int8_t> peerTeams_;
    std::map<std::uint8_t, std::string> peerUdpTokens_;
    std::map<std::uint8_t, bool> peerUdpReady_;

    struct PendingRejoin {
        std::uint8_t targetSlot = 0;
        std::uint8_t donorSlot = 0;
        std::string peerName;
        std::uint32_t snapshotFrame = 0;
    };

    struct PendingSpectatorSync {
        std::uint8_t specId = 0;
        std::uint8_t donorSlot = 0;
        std::string spectatorName;
        std::uint32_t snapshotFrame = 0;
    };

    std::unique_ptr<QUdpSocket> udpSocket_;
    TlsServerConfig tlsConfig_;
    std::unique_ptr<TlsTcpServer> tcpServer_;
    std::map<std::uint8_t, UdpEndpoint> udpPeers_;
    std::map<std::uint8_t, QTcpSocket*> tcpPeers_;
    std::map<std::uint8_t, QTcpSocket*> reconnectingTcpPeers_;
    std::optional<PendingRejoin> activeRejoin_;
    std::map<std::uint8_t, QTcpSocket*> spectatorSockets_;
    std::map<QTcpSocket*, std::uint8_t> tcpSpectatorIds_;
    std::map<std::uint8_t, std::string> spectatorNames_;
    std::set<std::uint8_t> liveSpectatorIds_;
    bool spectatorChatMuted_ = false;
    QString roomPassword_;
    std::set<QTcpSocket*> authenticatedTcpSockets_;
    std::set<QString> bannedIps_;
    std::optional<PendingSpectatorSync> activeSpectatorSync_;
    std::map<QTcpSocket*, std::uint8_t> tcpSocketSlots_;
    std::map<QTcpSocket*, QByteArray> tcpRxBuffers_;
};

// Cross-platform Qt6::Network lockstep peer client wrapping Pe32LockstepClient.
class QtLockstepPeerClient final : public QObject {
    Q_OBJECT

public:
    QtLockstepPeerClient(std::uint8_t peerSlot,
                         LockstepNetMode mode,
                         mnm::game::Pe32LockstepTransport pe32Transport,
                         mnm::game::Pe32NetworkConfig config = {},
                         QObject* parent = nullptr);
    ~QtLockstepPeerClient() override;

    LockstepNetMode mode() const { return mode_; }
    LockstepNetMode activeDataMode() const;
    bool isUdpFastPathActive() const;
    void setTlsConfig(const TlsClientConfig& cfg) { tlsConfig_ = cfg; }
    bool isTlsEncrypted() const { return isSocketEncrypted(tcpSocket_.get()); }
    std::uint8_t peerSlot() const { return client_.peerSlot(); }

    bool connectToHost(const QHostAddress& hostAddress,
                       std::uint16_t hostPort,
                       std::string* error = nullptr);
    void disconnectFromHost();
    bool isConnected() const;

    // Lobby / session control helpers (encode & transmit over Qt6::Network).
    void setJoinPassword(const QString& password) { joinPassword_ = password.trimmed(); }
    const QString& joinPassword() const { return joinPassword_; }
    bool sendSessionSetup(std::string_view peerName);
    bool sendSpectateSetup(std::string_view spectatorName);
    bool sendSessionControl(std::string_view text);
    bool sendLobbyReady();
    bool sendChatMessage(std::string_view message);
    bool sendTeamChatMessage(std::string_view message);
    bool sendAlliedMinimapPing(std::int32_t x, std::int32_t y, std::int32_t z = 0);
    bool sendDisconnect(std::uint32_t currentFrame);
    bool sendPing();

    // Heartbeat & RTT telemetry.
    void setHeartbeatIntervalMs(std::uint32_t intervalMs);
    void setHybridUdpFallbackMs(std::uint32_t fallbackMs);
    bool sendUdpProbe();
    std::optional<std::uint32_t> lastRttMs() const { return lastRttMs_; }
    std::uint32_t waitingPeerMask() const { return waitingPeerMask_; }

    // Lockstep frame helpers.
    bool setDelayFrames(std::int32_t frames) { return client_.setDelayFrames(frames); }
    void resetForNewMatch();
    void primeInitialLookahead() { client_.primeInitialLookahead(); }
    bool isMidGameReconnecting() const { return reconnectingMidGame_; }
    bool isSpectator() const { return spectatorMode_; }
    std::uint8_t spectatorId() const { return spectatorId_; }
    std::optional<std::uint32_t> rejoinCommitFrame() const {
        return client_.rejoinCommitFrame();
    }
    struct PendingReconnectSnapshot {
        std::uint32_t snapshotFrame = 0;
        QByteArray rawSnapshotBytes;
        bool paused = false;
    };

    bool sendReconnectSnapshot(std::uint8_t targetSlot,
                               std::uint32_t snapshotFrame,
                               const QByteArray& rawSnapshotBytes,
                               bool paused = false);
    bool confirmReconnectSnapshotApplied(std::uint32_t snapshotFrame, bool paused = false);
    bool confirmSpectatorSnapshotApplied(std::uint32_t snapshotFrame, bool paused = false);
    std::optional<PendingReconnectSnapshot> takePendingReconnectSnapshot();
    bool queueLocalEvent(mnm::game::Pe32LockstepEvent event) {
        if (reconnectingMidGame_ || spectatorMode_) {
            return false;
        }
        return client_.queueLocalEvent(std::move(event));
    }
    bool sendFramePacket(std::uint32_t currentFrame, std::uint32_t localPrngWord);
    bool canAdvanceFrame(std::uint32_t currentFrame) const {
        return client_.canAdvanceFrame(currentFrame);
    }
    mnm::game::Pe32FrameExecuteReport executeFrame(
        std::uint32_t currentFrame,
        const mnm::game::Pe32LockstepClient::EventCallback& callback = {});

    // Stall-triggered opcode 19 resend polling (driven by elapsed stall ms or timer).
    bool pollAndSendResendIfStalled(std::uint32_t currentFrame, std::uint32_t elapsedStallMs);

    // Optional automatic stall-resend watcher using QTimer (cross-platform).
    void startStallResendWatcher(std::uint32_t waitingFrame, std::uint32_t pollIntervalMs = 25);
    void stopStallResendWatcher();

    // Direct raw packet transmit (primarily for negative-control / custom tests).
    bool sendPacket(const mnm::game::Pe32LockstepPacket& packet);

    const mnm::game::Pe32LockstepClient& client() const { return client_; }
    mnm::game::Pe32LockstepClient& client() { return client_; }
    const LockstepTransportStats& stats() const { return stats_; }

Q_SIGNALS:
    void connected();
    void disconnected();
    void slotAssigned(quint8 peerSlot);
    void midGameReconnectAccepted(quint8 peerSlot);
    void spectateAccepted(quint8 spectatorId);
    void spectateLive(quint32 latestFrame);
    void snapshotRequestedForReconnect(quint8 targetSlot);
    void reconnectSnapshotReceived(quint32 snapshotFrame,
                                   const QByteArray& rawSnapshotBytes,
                                   bool paused);
    void reconnectCompleted(quint32 rejoinFrame);
    void sessionStarted();
    void sessionControlReceived(const QString& text);
    void peerDropped(quint8 peerSlot);
    void frameBuffered(quint32 targetFrame);
    void chatReceived(const QString& formattedLine);
    void resendRequested(quint32 targetFrame);
    void rttUpdated(quint32 rttMs);
    void activeTransportChanged(mnm::net::LockstepNetMode activeMode);
    void waitingOnPeersChanged(quint32 peerMask);
    void desyncDetected(const QString& diagnostic);
    void packetRejected(const QString& reason);
    void errorOccurred(const QString& reason);

private Q_SLOTS:
    void onUdpReadyRead();
    void onTcpConnected();
    void onTcpDisconnected();
    void onTcpReadyRead();
    void onTcpErrorOccurred(QAbstractSocket::SocketError socketError);
    void onResendTimerTick();
    void onHeartbeatTimerTick();
    void onUdpProbeRetryTick();

private:
    bool sendPacketOverTcp(const mnm::game::Pe32LockstepPacket& packet);
    bool sendPacketOverUdp(const mnm::game::Pe32LockstepPacket& packet);
    void fallbackHybridToTcp(std::optional<std::uint32_t> stalledFrame = std::nullopt);
    void handleIncomingPacket(const mnm::game::Pe32LockstepPacket& packet, bool fromUdp);
    void startHeartbeatIfEnabled();

    LockstepNetMode mode_ = LockstepNetMode::Udp;
    mnm::game::Pe32LockstepClient client_;
    LockstepTransportStats stats_;

    QHostAddress hostAddress_;
    std::uint16_t hostPort_ = 0;
    std::uint16_t udpHostPort_ = 0;
    bool udpConnected_ = false;
    bool udpFastPathActive_ = false;
    std::string udpSessionToken_;
    std::uint32_t udpFallbackMs_ = kDefaultHybridUdpFallbackMs;
    qint64 lastUdpRxMs_ = 0;
    int udpProbeAttempts_ = 0;
    QTimer udpProbeRetryTimer_;
    std::vector<mnm::game::Pe32LockstepPacket> recentSentFrames_;

    std::unique_ptr<QUdpSocket> udpSocket_;
    TlsClientConfig tlsConfig_;
    std::unique_ptr<QTcpSocket> tcpSocket_;
    QByteArray tcpRxBuffer_;

    QTimer resendTimer_;
    QElapsedTimer stallElapsed_;
    std::optional<std::uint32_t> watchedFrame_;
    QTimer heartbeatTimer_;
    QElapsedTimer clientClock_;
    std::uint32_t heartbeatIntervalMs_ = kDefaultHeartbeatIntervalMs;
    std::uint32_t nextPingSequence_ = 1u;
    std::map<std::uint32_t, qint64> pendingPingsMs_;
    std::optional<std::uint32_t> lastRttMs_;
    std::uint32_t waitingPeerMask_ = 0u;
    std::size_t lastChatCount_ = 0;

    struct IncomingSnapshotBuffer {
        bool active = false;
        std::uint32_t snapshotFrame = 0;
        std::size_t totalCompressedBytes = 0;
        std::size_t totalChunks = 0;
        std::size_t rawBytes = 0;
        bool paused = false;
        std::uint64_t expectedHash = 0;
        std::vector<QByteArray> chunks;
        std::size_t receivedChunks = 0;
    };
    bool reconnectingMidGame_ = false;
    bool spectatorMode_ = false;
    std::uint8_t spectatorId_ = 0;
    QString joinPassword_;
    IncomingSnapshotBuffer incomingSnapshot_;
    std::optional<PendingReconnectSnapshot> pendingReconnectSnapshot_;
};

} // namespace mnm::net
