#pragma once

#include "lan_discovery.hpp"
#include "lockstep_transport.hpp"
#include "nat_port_mapper.hpp"
#include "relay_server.hpp"

#include <QElapsedTimer>
#include <QHostAddress>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QTcpServer>

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>

namespace mnm::net {

inline constexpr int kDedicatedLobbyProtocolVersion = 3;
inline constexpr int kDedicatedLobbyMaxSlots = 8;

struct DedicatedServerConfig {
    QHostAddress bindAddress = QHostAddress::AnyIPv4;
    std::uint16_t port = 27960u;
    std::uint8_t maxPlayers = 8u; // 2..8
    QString gameName = QStringLiteral("Magic & Mayhem Dedicated");
    QString mapId = QStringLiteral("celtic-forest");
    QString mapName = QStringLiteral("Celtic Forest");
    QString mapChecksum; // Optional precomputed 16-hex checksum (empty skips mismatch check)
    bool sp1Balance = false;
    int aiFillers = 0; // 0..7
    int teamMode = 0;  // 0 = Free-For-All, 1 = Two Teams (even/odd slots)
    std::uint32_t initialSeed = 2026u;
    std::uint16_t lanDiscoveryPort = kDefaultLanDiscoveryPort; // 0 disables LAN beacon
    std::uint32_t inactivityTimeoutMs = kDefaultPeerInactivityTimeoutMs;
    bool allowSpectators = true;
    bool enableUpnp = false;
    QString relayHost;
    std::uint16_t relayPort = kDefaultRelayPort;
    QString preferredRoomCode;
    TlsServerConfig tlsServer{};
    TlsClientConfig relayTls{};
    QString password;
    QString bansFilePath;
    std::optional<std::uint16_t> statusHttpPort; // nullopt=disabled, 0=ephemeral, >0=exact port
    QHostAddress statusHttpBindAddress = QHostAddress::LocalHost;
    LockstepNetMode netMode = LockstepNetMode::Hybrid;
    LockstepWanImpairmentConfig wanImpairment{};
    std::array<int, 13> ruleValues{150, 400, 8, 30, 3, 3, 3, 0, 1, 4, 5, 5, 12};
};

// Loads dedicated-server settings from a JSON file into `cfg` (preserving unset defaults).
bool loadDedicatedServerConfigFromJson(const QString& path,
                                       DedicatedServerConfig& cfg,
                                       QString* error = nullptr);

// Persistent headless authoritative lobby + lockstep server compatible with
// mnm-native GUI clients ("Join Multiplayer Game") and headless peers.
class QtDedicatedLobbyServer final : public QObject {
    Q_OBJECT

public:
    explicit QtDedicatedLobbyServer(DedicatedServerConfig config = {},
                                    QObject* parent = nullptr);
    ~QtDedicatedLobbyServer() override;

    bool start(std::string* error = nullptr);
    void stop();

    bool isListening() const { return server_.isListening(); }
    bool isTlsEnabled() const { return server_.isTlsEnabled(); }
    std::uint16_t listenPort() const { return server_.listenPort(); }
    std::uint16_t statusHttpPort() const;
    bool isHybridUdpListening() const { return server_.isHybridUdpListening(); }
    std::uint32_t currentSeed() const { return seed_; }
    std::uint64_t matchesStarted() const { return matchesStarted_; }
    std::int32_t currentDelayFrames() const { return delayFrames_; }
    int connectedHumanCount() const;
    int spectatorCount() const { return server_.spectatorCount(); }
    const QString& relayRoomCode() const { return relayBridge_.roomCode(); }
    const NatPortMapResult& natPortMapResult() const { return natMapper_.result(); }
    QJsonObject buildStatusJson() const;
    QString executeAdminCommand(const QString& commandLine);

    void setWanImpairment(const LockstepWanImpairmentConfig& wan) {
        server_.setWanImpairment(wan);
    }
    void setFaultConfig(const LockstepHostFaultConfig& faults) {
        server_.setFaultConfig(faults);
    }

    QtLockstepHostServer& transport() { return server_; }
    const QtLockstepHostServer& transport() const { return server_; }

Q_SIGNALS:
    void playerJoined(quint8 peerSlot, const QString& name);
    void playerLeft(quint8 peerSlot);
    void matchStarted(quint64 matchNumber, quint32 seed, qint32 delayFrames);
    void lobbyResetForRematch(quint32 nextSeed);
    void logMessage(const QString& line);

private Q_SLOTS:
    void onPeerSessionSetup(quint8 peerSlot, const QString& peerName);
    void onPeerSessionControl(quint8 peerSlot, const QString& jsonText);
    void onPeerRttUpdated(quint8 peerSlot, quint32 rttMs);
    void onPeerLobbyReady(quint8 peerSlot, const QString& peerName);
    void onPeerDisconnected(quint8 peerSlot);
    void onPeerReconnecting(quint8 peerSlot, const QString& peerName);
    void onPeerRejoined(quint8 peerSlot, const QString& peerName, quint32 rejoinFrame);
    void onSpectatorJoining(quint8 spectatorId, const QString& name);
    void onSpectatorConnected(quint8 spectatorId, const QString& name);
    void onSpectatorDisconnected(quint8 spectatorId);
    void onAboutToStartSession();
    void onSessionStarted();
    void onStatusHttpNewConnection();
    void onStatusHttpReadyRead();
    void onStatusHttpDisconnected();

private:
    struct SlotState {
        bool active = false;
        bool human = false;
        QString name;
        int portraitIndex = 0;
        int colourIndex = 0;
        int handicap = 0;
        int team = 0;
        std::optional<std::array<int, 63>> loadout;
    };

    void syncAiFillers();
    QByteArray buildLobbyStateJson(const QString& kind,
                                   bool rejoin = false,
                                   bool spectate = false) const;
    void broadcastLobbyState(const QString& kind);
    void sendLoadoutToPeer(std::uint8_t peerSlot, int slotIdx);
    void sendLoadoutToSpectator(std::uint8_t spectatorId, int slotIdx);
    void broadcastLoadout(int slotIdx);
    void refreshLanBeacon();
    void resetLobbyForNextMatch(bool notifyPeers);
    bool loadBansFromFile();
    bool saveBansToFile() const;
    void handleStatusHttpRequest(QTcpSocket* sock, const QByteArray& rawRequest);

    DedicatedServerConfig config_;
    QtLockstepHostServer server_;
    QtLanDiscoveryBroadcaster lanBeacon_;
    QtNatPortMapper natMapper_;
    QtRelayHostBridge relayBridge_;
    std::unique_ptr<QTcpServer> statusHttpServer_;
    std::map<QTcpSocket*, QByteArray> statusHttpBuffers_;
    QElapsedTimer uptimeClock_;
    std::array<SlotState, kDedicatedLobbyMaxSlots> slots_{};
    std::set<std::uint8_t> readyPeers_;
    std::uint32_t seed_ = 2026u;
    std::int32_t delayFrames_ = 3;
    std::uint64_t matchesStarted_ = 0;
    bool inMatch_ = false;
};

} // namespace mnm::net
